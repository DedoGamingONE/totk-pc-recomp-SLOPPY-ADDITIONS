// ZGW's colours of what this game's Link wears (coop_zgw.h).
//
// ZGW keeps each colour once for everything (ZGW.ArmorDye.Customization.Global) and, for a family of armour that wants its own,
// there: the switch Override<kind> and the number <kind>. All ranks of a piece are one family, named after the first rank, and
// the ranks are not numbered in a row, so a flag's name cannot be made from the name of an upgraded piece. The struct
// ZGW.ArmorDye.Customization.Families in GameDataList says which piece belongs to which: rows of the hash of a piece's name and the
// hash of its family's struct, whose rows are the hashes of a member's name and of the flag itself. A bare head, chest or
// legs are pieces there too.
//
// The list is 9.5 MB unpacked, so it is read once, on a thread of its own, when a game with ZGW has begun. Until then the colours
// for everything count.
#include "coop_zgw.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "fs.h"
#include "game_flags.h"
#include "gamefile.h"
#include "host.h"
#include "platform/platform.h"

static const char *const kKind[ZGW_KINDS] = {"Skin", "Hair", "Eye", "Nail", "Pubes"};
static const uint8_t kMost[ZGW_KINDS] = {17, 21, 20, 17, 21};
static const char *const kBare[3] = {"Armor_999_Head", "Armor_Default_Upper", "Armor_Default_Lower"};
static ZgwFamily *families;
static size_t families_n;
static int state;   // 0 not read, 1 being read, 2 read

typedef struct { uint32_t hash, at; } Struct;
static int by_first(const void *a, const void *b) {   // of a Struct, a ZgwFamily: the hash comes first in both
    uint32_t x = *(const uint32_t *)a, y = *(const uint32_t *)b;
    return x < y ? -1 : x > y;
}
static uint32_t rows_of(const Byml *b, const Struct *s, size_t n, uint32_t hash) {   // where a struct's rows are, 0 none
    const Struct *is = bsearch(&hash, s, n, sizeof *s, by_first);
    uint8_t type;
    uint32_t rows;
    return is && byml_get(b, is->at, "DefaultValue", &type, &rows) && type == BY_ARRAY ? rows : 0;
}
static int row(const Byml *b, uint32_t rows, uint32_t i, uint32_t *hash, uint32_t *value) {   // 0 past the last
    uint8_t type;
    uint32_t at;
    *hash = *value = 0;
    if (!byml_at(b, rows, i, &type, &at)) return 0;
    if (type == BY_DICT && !(byml_get(b, at, "Hash", &type, hash) && type == BY_UINT && byml_get(b, at, "Value", &type, value) && type == BY_UINT)) *hash = 0;
    return 1;
}

size_t coop_zgw_families(const uint8_t *file, size_t n, ZgwFamily **out) {
    Byml b;
    uint8_t type;
    uint32_t data, list, at, hash, value, member[2][ZGW_KINDS];
    size_t structs = 0, found = 0;
    *out = NULL;
    if (!byml_open(&b, file, n) || !byml_get(&b, b.root, "Data", &type, &data) || type != BY_DICT || !byml_get(&b, data, "Struct", &type, &list) ||
        type != BY_ARRAY || list > n - 4) return 0;
    Struct *s = malloc((byml_u24(&b, file + list + 1) + 1) * sizeof *s);
    for (uint32_t i = 0; s && byml_at(&b, list, i, &type, &at); i++)
        if (type == BY_DICT && byml_get(&b, at, "Hash", &type, &hash) && type == BY_UINT) s[structs++] = (Struct){hash, at};
    if (s) qsort(s, structs, sizeof *s, by_first);
    uint32_t rows = s ? rows_of(&b, s, structs, game_flag_hash("ZGW.ArmorDye.Customization.Families")) : 0;
    ZgwFamily *f = rows ? calloc(byml_u24(&b, file + rows + 1) + 1, sizeof *f) : NULL;
    for (int k = 0; k < ZGW_KINDS; k++) {
        char name[32];
        snprintf(name, sizeof name, "Override%s", kKind[k]);
        member[0][k] = game_flag_hash(name), member[1][k] = game_flag_hash(kKind[k]);
    }
    for (uint32_t i = 0; f && row(&b, rows, i, &hash, &value); i++) {
        uint32_t own = hash ? rows_of(&b, s, structs, value) : 0, flag;
        if (!own) continue;
        ZgwFamily *z = &f[found++];
        z->piece = hash;
        for (uint32_t j = 0; row(&b, own, j, &hash, &flag); j++)
            for (int k = 0; k < ZGW_KINDS; k++) {
                if (hash == member[0][k]) z->own[k] = flag;
                if (hash == member[1][k]) z->value[k] = flag;
            }
    }
    free(s);
    if (!found) { free(f); return 0; }
    qsort(f, found, sizeof *f, by_first);
    *out = f;
    return found;
}

static void read_list(void *arg) {
    (void)arg;
    uint64_t began = plat_now_ms();
    size_t n = 0;
    uint8_t *file = romfs_read_plain("GameData/GameDataList.Product.140.byml.zs", &n);
    if (file) families_n = coop_zgw_families(file, n, &families);
    free(file);
    if (families_n) rt_log("coop: ZGW: %zu pieces of armour can have colours of their own (read in %d ms)", families_n, (int)(plat_now_ms() - began));
    else rt_log("coop: ZGW: its list of armour was not found: the others see the colours for everything");
    __atomic_store_n(&state, 2, __ATOMIC_RELEASE);
}
static const ZgwFamily *family_of(const char *piece) {
    int is = __atomic_load_n(&state, __ATOMIC_ACQUIRE), none = 0;
    if (!is && __atomic_compare_exchange_n(&state, &none, 1, 0, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE) && !plat_thread_spawn(read_list, NULL, "coop zgw list", 0))
        __atomic_store_n(&state, 2, __ATOMIC_RELEASE);
    uint32_t hash = game_flag_hash(piece);
    return is == 2 && families_n ? bsearch(&hash, families, families_n, sizeof *families, by_first) : NULL;
}

int coop_zgw_look(const char worn[3][48], uint8_t out[10]) {
    static const struct { uint8_t slot, kind; } kValue[10] = {{0, 0}, {0, 1}, {0, 2}, {1, 0}, {1, 1}, {1, 3}, {2, 0}, {2, 1}, {2, 3}, {2, 4}};
    int32_t all[ZGW_KINDS];
    for (int k = 0; k < ZGW_KINDS; k++) {
        char key[64];
        snprintf(key, sizeof key, "ZGW.ArmorDye.Customization.Global.%s", kKind[k]);
        if (game_int_get(game_flag_hash(key), &all[k])) continue;
        if (k < 3) return 0;
        all[k] = 0;   // an older ZGW has the first three
    }
    const ZgwFamily *family[3];
    for (int i = 0; i < 3; i++) family[i] = family_of(*worn[i] ? worn[i] : kBare[i]);
    for (int i = 0; i < 10; i++) {
        const ZgwFamily *f = family[kValue[i].slot];
        int kind = kValue[i].kind;
        int32_t v = all[kind];
        if (f && f->own[kind] && f->value[kind] && game_flag_get(f->own[kind]) == 1 && !game_int_get(f->value[kind], &v)) return 0;
        if (v < 0 || v > kMost[kind]) return 0;
        out[i] = (uint8_t)v;
    }
    return 1;
}
