// What the armor sets show about a piece (armor_sets.h ArmorPiece): its name in the game's language, defense, rank,
// series and effects, read from the game's files as the game reads them (a mod's copy first: romfs_read_plain), so a
// mod that changes armour shows its own values. Nothing here touches the game's memory.
//
// The files (1.2.1 and 1.4.3 alike):
// - Pack/Actor/<actor>.pack.zs member Component/ArmorParam/<actor>.game__component__ArmorParam.bgyml: BaseDefense,
//   Rank (absent: 1), SeriesName and ArmorEffect (a list of {ArmorEffectType}). An upgraded piece is an actor of its
//   own whose table names the one it upgrades as $parent (Work/Component/ArmorParam/<parent>.game__component__
//   ArmorParam.gyml) and holds only what differs; Default is the root every chain ends at.
// - GameParameter/SeriesArmorEffectParamList/Default.game__equipment__SeriesArmorEffectParamList.bgyml: each series'
//   set bonus (SeriesArmorEffectList: {SeriesName, ArmorEffect}). The game grants it when all three pieces are of one
//   series and each has ActivateSetBonus (a bool the data sets from two stars on, rank 3; inherited through $parent).
// - Mals/<locale>.Product.<n>.sarc.zs member ActorMsg/PouchContent.msbt: <actor>_Name, the name the inventory shows.
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "armor_sets.h"
#include "tex.h"
#include "bc3_decode.h"
#include "fs.h"
#include "host.h"
#include "mods.h"
#include "platform/platform.h"
#include "ui_text.h"
#include "utf16.h"

int sarc_member(const uint8_t *p, size_t n, const char *name, size_t *at, size_t *size);   // camera_speed.c

// ---- BYML v7 (both byte orders, since a mod can repack GameData in big endian), only what these tables use: dictionaries, arrays, strings and integers
enum { BY_STR = 0xa0, BY_ARRAY = 0xc0, BY_DICT = 0xc1, BY_TABLE = 0xc2, BY_BOOL = 0xd0, BY_INT = 0xd1, BY_UINT = 0xd3 };

typedef struct {
    const uint8_t *p;
    size_t n;
    uint32_t keys, strings, root;
    int big;
} Byml;

static uint32_t u32le(const uint8_t *p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }
static uint32_t u24le(const uint8_t *p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16; }

static uint32_t byml_u32(const Byml *b, const uint8_t *p) {
    uint32_t v = u32le(p);
    return b->big ? __builtin_bswap32(v) : v;
}

static uint32_t byml_u24(const Byml *b, const uint8_t *p) {
    return b->big ? (uint32_t)p[0] << 16 | (uint32_t)p[1] << 8 | p[2] : u24le(p);
}

static int byml_open(Byml *b, const uint8_t *p, size_t n) {
    if (n < 16) return 0;
    b->big = p[0] == 'B' && p[1] == 'Y';
    if (!b->big && (p[0] != 'Y' || p[1] != 'B')) return 0;
    b->p = p, b->n = n, b->keys = byml_u32(b, p + 4), b->strings = byml_u32(b, p + 8), b->root = byml_u32(b, p + 12);
    return b->root >= 16 && b->root < n - 4;
}

// Entry i of a string table (the key table or the string table) at off.
static const char *byml_table(const Byml *b, uint32_t off, uint32_t i) {
    if (!off || off > b->n - 4 || b->p[off] != BY_TABLE) return NULL;
    uint32_t count = byml_u24(b, b->p + off + 1);
    if (i >= count || off + 4 + (uint64_t)(i + 1) * 4 > b->n) return NULL;
    uint64_t at = (uint64_t)off + byml_u32(b, b->p + off + 4 + i * 4);
    if (at >= b->n || !memchr(b->p + at, 0, b->n - at)) return NULL;
    return (const char *)b->p + at;
}

// The value of key in the dictionary at off: its type and its 32 bits. 0 when the dictionary lacks it.
static int byml_get(const Byml *b, uint32_t off, const char *key, uint8_t *type, uint32_t *v) {
    if (off > b->n - 4 || b->p[off] != BY_DICT) return 0;
    uint32_t count = byml_u24(b, b->p + off + 1);
    if (off + 4 + (uint64_t)count * 8 > b->n) return 0;
    for (uint32_t i = 0; i < count; i++) {
        const uint8_t *e = b->p + off + 4 + i * 8;
        const char *k = byml_table(b, b->keys, byml_u24(b, e));
        if (k && !strcmp(k, key)) {
            *type = e[3], *v = byml_u32(b, e + 4);
            return 1;
        }
    }
    return 0;
}

static const char *byml_str(const Byml *b, uint32_t off, const char *key) {
    uint8_t t;
    uint32_t v;
    return byml_get(b, off, key, &t, &v) && t == BY_STR ? byml_table(b, b->strings, v) : NULL;
}

// Element i of the array at off: its type and 32 bits; 0 past the end.
static int byml_at(const Byml *b, uint32_t off, uint32_t i, uint8_t *type, uint32_t *v) {
    if (off > b->n - 4 || b->p[off] != BY_ARRAY) return 0;
    uint32_t count = byml_u24(b, b->p + off + 1);
    uint64_t values = ((uint64_t)off + 4 + count + 3) & ~3ull;
    if (i >= count || values + (uint64_t)(i + 1) * 4 > b->n) return 0;
    *type = b->p[off + 4 + i], *v = byml_u32(b, b->p + values + i * 4);
    return 1;
}

// One 256-square pouch icon. Follow the first BRTI and mip pointers in the
// served BNTX, then reduce each 4x4 block to four alpha-weighted atlas pixels.
static int decode_icon(const uint8_t *file, size_t n, uint8_t *out, int pitch) {
    if (n < 0x30 || memcmp(file, "BNTX", 4)) return 0;
    uint32_t table = u32le(file + 0x28);
    if (table > n - 8) return 0;
    uint32_t header = u32le(file + table);
    if (n < 0x78 || header > n - 0x78) return 0;
    const uint8_t *h = file + header;
    if (memcmp(h, "BRTI", 4) || u32le(h + 0x24) != 256 || u32le(h + 0x28) != 256) return 0;
    uint32_t mips = u32le(h + 0x70), format = u32le(h + 0x1c) >> 8, th = u32le(h + 0x34) & 7;
    if (mips > n - 8 || th > 3 || (format != 0x2d && format != 0x1c)) return 0;
    uint32_t data = u32le(file + mips);
    if (data > n || n - data < 65536) return 0;
    for (int y = 0; y < 64; y++) {
        for (int x = 0; x < 64; x++) {
            const uint8_t *block = file + data + nvn_bl_offset(x * 16, y, 0, 1024, 64, th, 0);
            uint8_t rgba[16][4], ep[2][3];
            int pos[16];
            if (format == 0x1c) bc3_decode(block, rgba, ep, pos);
            else if (!astc_decode_block(block, 4, 4, h[0x1c] == 6, &rgba[0][0])) memset(rgba, 0, sizeof rgba);
            for (int q = 0; q < 4; q++) {
                unsigned sum[4] = {0};
                for (int j = 0; j < 4; j++) {
                    int i = (q / 2 * 2 + j / 2) * 4 + q % 2 * 2 + j % 2;
                    for (int c = 0; c < 3; c++) sum[c] += rgba[i][c] * rgba[i][3];
                    sum[3] += rgba[i][3];
                }
                uint8_t *pixel = out + (y * 2 + q / 2) * pitch + (x * 2 + q % 2) * 4;
                for (int c = 0; c < 3; c++) pixel[c] = sum[3] ? sum[c] / sum[3] : 0;
                pixel[3] = (sum[3] + 2) / 4;
            }
        }
    }
    return 1;
}

int armor_icon(const char *actor, uint8_t *out, int pitch) {
    char path[128];
    snprintf(path, sizeof path, "UI/Tex/Icon/%s.bntx.zs", actor);
    size_t n = 0;
    uint8_t *file = romfs_read_plain(path, &n);
    int ok = file && decode_icon(file, n, out, pitch);
    free(file);
    return ok;
}

// Read the per-copy Content struct. The backing Name and ColorVariation arrays span
// both pouch copies, so using either array length would read into the other copy.
int armor_pouch_capacity(void) {
    const char *path = rt_game_version == 143 ? "GameData/GameDataList.Product.140.byml.zs"
                                              : "GameData/GameDataList.Product.110.byml.zs";
    size_t n = 0;
    uint8_t *file = romfs_read_plain(path, &n);
    Byml b;
    uint8_t type;
    uint32_t data, structs, item, hash, size;
    int capacity = 150;
    if (file && byml_open(&b, file, n) && byml_get(&b, b.root, "Data", &type, &data) && type == BY_DICT &&
        byml_get(&b, data, "Struct", &type, &structs) && type == BY_ARRAY) {
        for (uint32_t i = 0; byml_at(&b, structs, i, &type, &item); i++) {
            if (type != BY_DICT || !byml_get(&b, item, "Hash", &type, &hash) || type != BY_UINT ||
                hash != 0x1cb951d4u) continue;
            if (byml_get(&b, item, "Size", &type, &size) && type == BY_UINT && size)
                capacity = size > ARMOR_POUCH_SIZE ? ARMOR_POUCH_SIZE : (int)size;
            break;
        }
    }
    free(file);
    rt_log("armor pouch: reading up to %d slots per copy", capacity);
    return capacity;
}

// The ArmorEffectType words of the list key names in the dictionary at off, added to fx after the *n there.
static void byml_effects(const Byml *b, uint32_t off, char fx[ARMOR_FX][48], int *n) {
    uint8_t t;
    uint32_t list, item;
    if (!byml_get(b, off, "ArmorEffect", &t, &list) || t != BY_ARRAY) return;
    for (uint32_t i = 0; *n < ARMOR_FX && byml_at(b, list, i, &t, &item); i++) {
        const char *w = t == BY_DICT ? byml_str(b, item, "ArmorEffectType") : NULL;
        if (w) snprintf(fx[(*n)++], 48, "%s", w);
    }
}

// ---- MSBT: the labels and texts of one message file (UTF-16 little endian)

typedef struct { char actor[ARMOR_ACTOR]; char name[ARMOR_TEXT]; } Label;

// The text of entry index of TXT2 at txt (its size n), tags dropped, as UTF-8.
static void msbt_text(const uint8_t *txt, size_t n, uint32_t index, char *out, size_t cap) {
    out[0] = 0;
    if (n < 4 || index >= u32le(txt) || 4 + (uint64_t)(index + 1) * 4 > n) return;
    size_t at = u32le(txt + 4 + index * 4);
    uint16_t buf[ARMOR_TEXT];
    size_t k = 0;
    while (at + 2 <= n && k + 1 < ARMOR_TEXT) {
        uint16_t c = (uint16_t)(txt[at] | txt[at + 1] << 8);
        at += 2;
        if (!c) break;
        if (c == 0x0e && at + 6 <= n) {   // a tag: group, type, size, then size bytes
            at += 6 + (size_t)(txt[at + 4] | txt[at + 5] << 8);
            continue;
        }
        if (c == 0x0f) {                  // a tag's end: group, type
            at += 4;
            continue;
        }
        buf[k++] = c;
    }
    utf16_to_utf8(buf, k, out, cap);
}

// Every <actor>_Name label of an armour piece (Armor_...) in the message file p: added to *labels.
static int msbt_armor_names(const uint8_t *p, size_t n, Label **labels, int *count) {
    if (n < 0x20 || memcmp(p, "MsgStdBn", 8) || p[8] != 0xff || p[9] != 0xfe) return 0;
    const uint8_t *lbl = NULL, *txt = NULL;
    size_t lbl_n = 0, txt_n = 0;
    unsigned sections = (unsigned)(p[0x0e] | p[0x0f] << 8);
    size_t at = 0x20;
    for (unsigned s = 0; s < sections && at + 16 <= n; s++) {
        size_t size = u32le(p + at + 4);
        if (size > n - at - 16) break;
        if (!memcmp(p + at, "LBL1", 4)) lbl = p + at + 16, lbl_n = size;
        if (!memcmp(p + at, "TXT2", 4)) txt = p + at + 16, txt_n = size;
        at = (at + 16 + size + 15) & ~(size_t)15;
    }
    if (!lbl || !txt || lbl_n < 4) return 0;
    uint32_t slots = u32le(lbl);
    for (uint32_t s = 0; s < slots && 4 + (uint64_t)(s + 1) * 8 <= lbl_n; s++) {
        uint32_t labels_in = u32le(lbl + 4 + s * 8);
        size_t q = u32le(lbl + 8 + s * 8);
        for (uint32_t l = 0; l < labels_in && q < lbl_n; l++) {
            size_t len = lbl[q];
            if (q + 1 + len + 4 > lbl_n) break;
            const char *name = (const char *)lbl + q + 1;
            uint32_t index = u32le(lbl + q + 1 + len);
            q += 1 + len + 4;
            if (len < 11 || len - 5 >= ARMOR_ACTOR || strncmp(name, "Armor_", 6) || memcmp(name + len - 5, "_Name", 5))
                continue;
            Label *grown = realloc(*labels, (size_t)(*count + 1) * sizeof **labels);
            if (!grown) return 0;
            *labels = grown;
            Label *e = &grown[(*count)++];
            memcpy(e->actor, name, len - 5);
            e->actor[len - 5] = 0;
            msbt_text(txt, txt_n, index, e->name, sizeof e->name);
        }
    }
    return 1;
}

// ---- the cache

typedef struct { char actor[ARMOR_ACTOR]; ArmorPiece piece; int found; } Known;

static PlatMutex lock = PLAT_MUTEX_INIT;
static Label *names;
static int nnames, names_read;
static Known *known;
static int nknown;
static uint8_t *series_file;   // the set bonus table, kept whole
static size_t series_n;
static int series_read;

// The message file of the game's language: Mals/<locale>.Product.<n>.sarc.zs, whatever the build's number.
static void names_load(void) {
    names_read = 1;
    char prefix[32];
    snprintf(prefix, sizeof prefix, "Mals/%s.Product.", mods_mals_locale());
    const char *rel = NULL;
    for (uint64_t i = 0, n = romfs_file_count(); i < n && !rel; i++) {
        uint64_t off, size;
        const char *e = romfs_entry(i, &off, &size);
        if (e && !strncmp(e, prefix, strlen(prefix)) && strstr(e, ".sarc.zs")) rel = e;
    }
    size_t n = 0, at, size;
    uint8_t *sarc = rel ? romfs_read_plain(rel, &n) : NULL;
    if (sarc && sarc_member(sarc, n, "ActorMsg/PouchContent.msbt", &at, &size))
        msbt_armor_names(sarc + at, size, &names, &nnames);
    rt_log("armor sets: %d armour names from %s", nnames, rel ? rel : prefix);
    free(sarc);
}

static const char *name_of(const char *actor) {
    for (int i = 0; i < nnames; i++)
        if (!strcmp(names[i].actor, actor)) return names[i].name;
    return NULL;
}

// Whether an actor pack has a member of a component, by the part of its path that names it. A SARC's names stand
// between its header and the start of its data.
static int pack_has(const uint8_t *pack, size_t n, const char *part) {
    size_t len = strlen(part), end = n >= 16 ? u32le(pack + 12) : 0;
    if (end > n) end = n;
    for (size_t i = 0; i + len <= end; i++)
        if (pack[i] == (uint8_t)part[0] && !memcmp(pack + i, part, len)) return 1;
    return 0;
}

// The table of actor (an armour piece or one it upgrades), following $parent until every field is set or Default is
// reached. 0 when the first table is missing.
static int piece_read(const char *actor, ArmorPiece *pc) {
    char cur[ARMOR_ACTOR];
    snprintf(cur, sizeof cur, "%s", actor);
    int have_def = 0, have_rank = 0, have_series = 0, have_fx = 0, have_bonus = 0, found = 0;
    for (int depth = 0; depth < 8 && cur[0] && strcmp(cur, "Default"); depth++) {
        char rel[160], member[200];
        snprintf(rel, sizeof rel, "Pack/Actor/%s.pack.zs", cur);
        snprintf(member, sizeof member, "Component/ArmorParam/%s.game__component__ArmorParam.bgyml", cur);
        size_t n = 0, at, size;
        uint8_t *pack = romfs_read_plain(rel, &n);
        Byml b;
        if (!pack || !sarc_member(pack, n, member, &at, &size) || !byml_open(&b, pack + at, size)) {
            free(pack);
            break;
        }
        found = 1;
        if (!depth) pc->dyeable = pack_has(pack, n, "Component/ColorVariationParam/");
        uint8_t t;
        uint32_t v;
        if (!have_def && byml_get(&b, b.root, "BaseDefense", &t, &v) && (t == BY_INT || t == BY_UINT))
            pc->defense = (int)v, have_def = 1;
        if (!have_rank && byml_get(&b, b.root, "Rank", &t, &v) && (t == BY_INT || t == BY_UINT))
            pc->rank = (int)v, have_rank = 1;
        if (!have_bonus && byml_get(&b, b.root, "ActivateSetBonus", &t, &v) && t == BY_BOOL)
            pc->bonus = v != 0, have_bonus = 1;
        const char *s = byml_str(&b, b.root, "SeriesName");
        if (!have_series && s) snprintf(pc->series, sizeof pc->series, "%s", s), have_series = 1;
        if (!have_fx) {
            byml_effects(&b, b.root, pc->fx, &pc->nfx);
            have_fx = pc->nfx > 0;
        }
        // the next table: Work/Component/ArmorParam/<name>.game__component__ArmorParam.gyml
        const char *parent = byml_str(&b, b.root, "$parent");
        const char *slash = parent ? strrchr(parent, '/') : NULL;
        const char *dot = slash ? strchr(slash, '.') : NULL;
        cur[0] = 0;
        if (dot && dot - slash - 1 < ARMOR_ACTOR) {
            memcpy(cur, slash + 1, (size_t)(dot - slash - 1));
            cur[dot - slash - 1] = 0;
        }
        free(pack);
        if (have_def && have_rank && have_series && have_fx && have_bonus) break;
    }
    if (!have_rank) pc->rank = 1;
    if (!have_def) pc->defense = found ? 0 : -1;
    return found;
}

// RSDB stores three path strings per actor and one bit per tag, packed across
// row boundaries. Keep only the slots needed for equipment. Called under lock.
static int armor_slot_tag(const char *actor) {
    typedef struct { char actor[ARMOR_ACTOR]; int slot; } Entry;
    static Entry *entries;
    static int count, loaded;
    if (!loaded) {
        loaded = 1;
        size_t n = 0;
        uint8_t *file = romfs_read_plain(rt_game_version == 143 ? "RSDB/Tag.Product.143.rstbl.byml.zs"
                                                               : "RSDB/Tag.Product.121.rstbl.byml.zs", &n);
        Byml b;
        uint8_t type;
        uint32_t paths, tags, bits, v;
        if (file && byml_open(&b, file, n) &&
            byml_get(&b,b.root,"PathList",&type,&paths) && type == BY_ARRAY && paths <= n-4 &&
            byml_get(&b,b.root,"TagList",&type,&tags) && type == BY_ARRAY && tags <= n-4 &&
            byml_get(&b,b.root,"BitTable",&type,&bits) && type == 0xa1 && bits <= n-4) {
            uint32_t rows = byml_u24(&b,file+paths+1)/3, cols = byml_u24(&b,file+tags+1);
            uint32_t bytes = byml_u32(&b,file+bits);
            const char *names[] = {"PouchSort_Armor_Head", "PouchSort_Armor_Upper", "PouchSort_Armor_Lower"};
            int index[ARMOR_PARTS] = {-1,-1,-1};
            for (uint32_t j = 0; byml_at(&b,tags,j,&type,&v); j++) {
                const char *tag = type == BY_STR ? byml_table(&b,b.strings,v) : NULL;
                for (int p = 0; tag && p < ARMOR_PARTS; p++)
                    if (!strcmp(tag,names[p])) index[p] = (int)j;
            }
            if (bytes <= n-bits-4 && (uint64_t)rows*cols <= (uint64_t)bytes*8 && rows <= n/12)
                entries = calloc(rows,sizeof *entries);
            for (uint32_t i = 0; entries && i < rows; i++) {
                int slot = 0;
                for (int p = 0; p < ARMOR_PARTS; p++) {
                    if (index[p] < 0) continue;
                    size_t bit = (size_t)i*cols + index[p];
                    if (file[bits+4+bit/8] & (1u << (bit%8))) slot = slot ? -1 : p+1;
                }
                if (slot <= 0 || !byml_at(&b,paths,i*3+1,&type,&v) || type != BY_STR) continue;
                const char *name = byml_table(&b,b.strings,v);
                if (!name || strlen(name) >= ARMOR_ACTOR) continue;
                strcpy(entries[count].actor,name);
                entries[count++].slot = slot;
            }
        }
        free(file);
        rt_log("armor browser: %d tagged pieces", count);
    }
    for (int i = 0; i < count; i++)
        if (!strcmp(entries[i].actor,actor)) return entries[i].slot;
    return 0;
}

int armor_piece(const char *actor, ArmorPiece *out) {
    memset(out, 0, sizeof *out);
    if (!actor || !*actor) return 0;
    if (!romfs_file_count()) {   // asked before the file system is up: nothing is kept, the next ask reads
        snprintf(out->name, sizeof out->name, "%s", actor);
        out->defense = -1, out->rank = 1;
        return 0;
    }
    plat_mutex_lock(&lock);
    if (!names_read) names_load();
    for (int i = 0; i < nknown; i++)
        if (!strcmp(known[i].actor, actor)) {
            *out = known[i].piece;
            int found = known[i].found;
            plat_mutex_unlock(&lock);
            return found;
        }
    ArmorPiece pc = {0};
    int found = piece_read(actor, &pc);
    pc.slot_tag = armor_slot_tag(actor);
    const char *name = name_of(actor);
    snprintf(pc.name, sizeof pc.name, "%s", name && *name ? name : actor);
    Known *grown = realloc(known, (size_t)(nknown + 1) * sizeof *known);
    if (grown) {
        known = grown;
        snprintf(known[nknown].actor, ARMOR_ACTOR, "%s", actor);
        known[nknown].piece = pc, known[nknown].found = found;
        nknown++;
    }
    plat_mutex_unlock(&lock);
    *out = pc;
    return found;
}

int armor_series_bonus(const char *series, char fx[ARMOR_FX][48]) {
    int n = 0;
    if (!series || !*series) return 0;
    plat_mutex_lock(&lock);
    if (!series_read) {
        series_read = 1;
        series_file = romfs_read_plain(
            "GameParameter/SeriesArmorEffectParamList/Default.game__equipment__SeriesArmorEffectParamList.bgyml",
            &series_n);
    }
    Byml b;
    uint8_t t;
    uint32_t list, item;
    if (series_file && byml_open(&b, series_file, series_n) && byml_get(&b, b.root, "SeriesArmorEffectList", &t, &list) &&
        t == BY_ARRAY)
        for (uint32_t i = 0; byml_at(&b, list, i, &t, &item); i++) {
            const char *s = t == BY_DICT ? byml_str(&b, item, "SeriesName") : NULL;
            if (s && !strcmp(s, series)) {
                byml_effects(&b, item, fx, &n);
                break;
            }
        }
    plat_mutex_unlock(&lock);
    return n;
}

void armor_data_forget(void) {
    plat_mutex_lock(&lock);
    free(names), free(known);
    names = NULL, known = NULL;
    nnames = nknown = names_read = 0;
    plat_mutex_unlock(&lock);
}

// ---- effects as words a player reads

static const struct { const char *word; UiTextId text; } fx_texts[] = {
    {"ResistCold", UI_MENU_ARMOR_FX_COLD}, {"ResistHot", UI_MENU_ARMOR_FX_HEAT},
    {"ResistBurn", UI_MENU_ARMOR_FX_FLAME}, {"NoBurning", UI_MENU_ARMOR_FX_FLAME},
    {"ResistElectric", UI_MENU_ARMOR_FX_SHOCK}, {"ResitLightning", UI_MENU_ARMOR_FX_SHOCK},
    {"ResistFreeze", UI_MENU_ARMOR_FX_FREEZE}, {"QuietnessUp", UI_MENU_ARMOR_FX_STEALTH},
    {"AttackUp", UI_MENU_ARMOR_FX_ATTACK}, {"AttackUpHot", UI_MENU_ARMOR_FX_ATTACK_HOT},
    {"ChargePowerUpHot", UI_MENU_ARMOR_FX_ATTACK_HOT}, {"AttackUpCold", UI_MENU_ARMOR_FX_ATTACK_COLD},
    {"ChargePowerUpCold", UI_MENU_ARMOR_FX_ATTACK_COLD}, {"AttackUpThunderstorm", UI_MENU_ARMOR_FX_ATTACK_STORM},
    {"ChargePowerUpThunderstorm", UI_MENU_ARMOR_FX_ATTACK_STORM}, {"AttackUpBone", UI_MENU_ARMOR_FX_ATTACK_BONE},
    {"SwimSpeedUp", UI_MENU_ARMOR_FX_SWIM}, {"DecreaseSwimStamina", UI_MENU_ARMOR_FX_SWIM_DASH},
    {"ClimbSpeedUp", UI_MENU_ARMOR_FX_CLIMB}, {"ClimbSpeedUpOnlyHorizontaly", UI_MENU_ARMOR_FX_CLIMB},
    {"DecreaseWallJumpStamina", UI_MENU_ARMOR_FX_CLIMB_JUMP}, {"MiasmaGuard", UI_MENU_ARMOR_FX_GLOOM},
    {"MiasmaDefenseUp", UI_MENU_ARMOR_FX_GLOOM}, {"NightMoveSpeedUp", UI_MENU_ARMOR_FX_NIGHT_SPEED},
    {"NightGlow", UI_MENU_ARMOR_FX_GLOW}, {"LightEmission", UI_MENU_ARMOR_FX_GLOW},
    {"LightFootprint", UI_MENU_ARMOR_FX_GLOW}, {"StalDisguise", UI_MENU_ARMOR_FX_DISGUISE},
    {"YigaDisguise", UI_MENU_ARMOR_FX_DISGUISE}, {"NotSlippy", UI_MENU_ARMOR_FX_SLIP},
    {"NoSlip", UI_MENU_ARMOR_FX_SLIP}, {"Moisturizing", UI_MENU_ARMOR_FX_SLIP},
    {"SandMoveUp", UI_MENU_ARMOR_FX_SAND}, {"SnowMoveUp", UI_MENU_ARMOR_FX_SNOW},
    {"NoFallDamage", UI_MENU_ARMOR_FX_FALL}, {"EnableUseSwordBeam", UI_MENU_ARMOR_FX_BEAM},
    {"SwordBeamUp", UI_MENU_ARMOR_FX_BEAM}, {"DecreaseChargeAttackStamina", UI_MENU_ARMOR_FX_CHARGE},
    {"DecreaseZonauEnergy", UI_MENU_ARMOR_FX_BATTERY}, {"ZonauEnergyHealUp", UI_MENU_ARMOR_FX_BATTERY},
    {"DivingMobilityUp", UI_MENU_ARMOR_FX_DIVE}, {"RupeeGuard", UI_MENU_ARMOR_FX_RUPEE},
};

const char *armor_fx_text(const char *word, char *buf, size_t cap) {
    for (size_t i = 0; i < sizeof fx_texts / sizeof *fx_texts; i++)
        if (!strcmp(fx_texts[i].word, word)) return menu_text(fx_texts[i].text);
    if (!strncmp(word, "Mask", 4)) return menu_text(UI_MENU_ARMOR_FX_DISGUISE);         // MaskBokoblin, MaskAll, ...
    if (!strncmp(word, "SoulPowerUp", 11)) return menu_text(UI_MENU_ARMOR_FX_SAGE);     // SoulPowerUpFire, ...
    // an effect without a text of ours (SpinAttack, WakeWind): its word with spaces, ClimbWaterfall -> Climb waterfall
    size_t k = 0;
    for (const char *s = word; *s && k + 2 < cap; s++) {
        if (s != word && *s >= 'A' && *s <= 'Z') buf[k++] = ' ', buf[k++] = (char)(*s - 'A' + 'a');
        else buf[k++] = *s;
    }
    buf[k < cap ? k : cap - 1] = 0;
    return buf;
}
