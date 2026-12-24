#include "coop_pose.h"
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "coop_math.h"

#define SAME "~"                      // a horse or glider that is still there; its bones come with a later pose
enum { WHOLE_MS = 2000, STILL = 3 };  // whole bones at least this often; a rotation this close (of 32767) has not moved
static const struct { int first, most; } kPart[POSE_PARTS] = {{0, LINK_BONES}, {LINK_BONES, HORSE_BONES}, {LINK_BONES + HORSE_BONES, GLIDER_BONES}};
_Static_assert(sizeof(PoseBone) == 14, "sent as it is");

int pose_first(int part) { return kPart[part].first; }
int pose_most(int part) { return kPart[part].most; }

void pose_clean(char *s) {
    for (; *s; s++)
        if ((unsigned char)*s < ' ' || *s == 0x7f) *s = ' ';
}

int pose_character_known(const char *name) {   // those the CoopPeer mod has a body for (tools/coop/characters.py, MODELS)
    static const char kNames[] = "|zelda|zelda_dress|riju|tulin|purah|teba|yona|mineru|";
    char key[40];
    if (!name || !*name || strchr(name, '|') || snprintf(key, sizeof key, "|%s|", name) >= (int)sizeof key) return 0;
    return strstr(kNames, key) != NULL;
}

// ---- bones

void pose_bone_pack(const uint8_t *entry, PoseBone *b) {   // the axes are columns of four floats at 0x20, the place is at 0x50
    float axis[3][4], place[3], m[9], q[4];
    memcpy(axis, entry + 0x20, sizeof axis), memcpy(place, entry + 0x50, sizeof place);
    for (int i = 0; i < 9; i++) m[i] = axis[i % 3][i / 3];
    quat_from_matrix(m, q);
    for (int i = 0; i < 4; i++) b->q[i] = (int16_t)lrintf(q[i] * 32767);
    for (int i = 0; i < 3; i++) {
        float mm = place[i] * 1000;
        b->t[i] = (int16_t)(isfinite(mm) ? lrintf(fmaxf(-32767, fminf(32767, mm))) : 0);
    }
}

void pose_bone_mix(const PoseBone *a, const PoseBone *b, float u, float out[7]) {
    float qa[4], qb[4];
    for (int i = 0; i < 4; i++) qa[i] = a->q[i] / 32767.0f, qb[i] = b->q[i] / 32767.0f;
    quat_mix(qa, qb, u, out);
    for (int i = 0; i < 3; i++) out[4 + i] = (a->t[i] + (b->t[i] - a->t[i]) * u) / 1000;
}

static const char kDigits[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
static size_t text64(const uint8_t *in, size_t n, char *out) {   // base64
    char *o = out;
    while (n) {
        size_t k = n < 3 ? n : 3;
        uint32_t v = 0;
        for (size_t i = 0; i < 3; i++) v = v << 8 | (i < k ? in[i] : 0);
        for (size_t i = 0; i < 4; i++) *o++ = i <= k ? kDigits[v >> (18 - 6 * i) & 63] : '=';
        in += k, n -= k;
    }
    *o = 0;
    return (size_t)(o - out);
}
static size_t bytes64(const char *in, uint8_t *out, size_t cap) {   // 0 when it is not that, or longer than cap
    static int8_t value[256];
    static int ready;
    if (!__atomic_load_n(&ready, __ATOMIC_ACQUIRE)) {
        for (int i = 0; i < 256; i++) {
            const char *d = i ? strchr(kDigits, i) : NULL;
            value[i] = d ? (int8_t)(d - kDigits) : -1;
        }
        __atomic_store_n(&ready, 1, __ATOMIC_RELEASE);
    }
    size_t n = 0;
    uint32_t v = 0;
    for (int bits = 0; *in && *in != '='; in++) {
        int d = value[(uint8_t)*in];
        if (d < 0) return 0;
        v = v << 6 | (uint32_t)d, bits += 6;
        if (bits < 8) continue;
        if (n == cap) return 0;
        bits -= 8, out[n++] = (uint8_t)(v >> bits);
    }
    return n;
}

static uint16_t bones_id(const PoseBone *b, int n) {
    uint32_t h = 2166136261u;
    for (const uint8_t *p = (const uint8_t *)b, *e = p + (size_t)n * sizeof *b; p < e; p++) h = (h ^ *p) * 16777619u;
    return (uint16_t)(h ^ h >> 16);
}

// Packed: '*', then base64 of: the id of the whole bones it starts from, a bit per bone that turned, a bit per bone that moved,
// each turned one's rotation in six bytes, each moved one's place in six. Rotation: which of the four parts is largest (it
// follows from the others) and the other three, 15 bits each. In play a third of Link's bones turn and a few move.
static const float kQuatPart = 16383 * 1.41421356f;   // the others are at most 1/sqrt(2)
static void turn_pack(const int16_t q[4], uint8_t out[6]) {
    int big = 0;
    for (int i = 1; i < 4; i++)
        if (abs(q[i]) > abs(q[big])) big = i;
    uint64_t v = (uint64_t)big;
    for (int i = 0; i < 4; i++)
        if (i != big) {
            long n = lrintf(q[i] / 32767.0f * (q[big] < 0 ? -kQuatPart : kQuatPart));
            v = v << 15 | (uint64_t)((n < -16383 ? -16383 : n > 16383 ? 16383 : n) + 16383);
        }
    for (int i = 0; i < 6; i++) out[i] = (uint8_t)(v >> 8 * i);
}
static void turn_unpack(const uint8_t in[6], int16_t q[4]) {
    uint64_t v = 0;
    for (int i = 0; i < 6; i++) v |= (uint64_t)in[i] << 8 * i;
    int big = (int)(v >> 45 & 3);
    float rest = 1;
    for (int i = 3; i >= 0; i--)
        if (i != big) {
            float f = ((int)(v & 0x7fff) - 16383) / kQuatPart;
            q[i] = (int16_t)lrintf(f * 32767), rest -= f * f, v >>= 15;
        }
    q[big] = (int16_t)lrintf(sqrtf(fmaxf(rest, 0)) * 32767);
}

enum { MASK_MOST = (LINK_BONES + 7) / 8, PACKED_MOST = 2 + 2 * MASK_MOST + 12 * LINK_BONES };
static void bones_text(char *out, const PoseBone *b, int n, WholeBones *whole, uint64_t *at, int packed, uint64_t now) {
    if (packed && whole->bones == n && now - *at < WHOLE_MS) {
        uint8_t buf[PACKED_MOST] = {(uint8_t)whole->id, (uint8_t)(whole->id >> 8)}, *turned = buf + 2, *moved = turned + (n + 7) / 8,
                *o = moved + (n + 7) / 8;
        for (int i = 0; i < n; i++)
            for (int c = 0; c < 4; c++)
                if (abs(b[i].q[c] - whole->bone[i].q[c]) > STILL) {
                    turned[i / 8] |= (uint8_t)(1 << i % 8), turn_pack(b[i].q, o), o += 6;
                    break;
                }
        for (int i = 0; i < n; i++)
            if (memcmp(b[i].t, whole->bone[i].t, sizeof b[i].t)) moved[i / 8] |= (uint8_t)(1 << i % 8), memcpy(o, b[i].t, 6), o += 6;
        if ((size_t)(o - buf) < (size_t)n * sizeof *b) {
            *out = '*', text64(buf, (size_t)(o - buf), out + 1);
            return;
        }
    }
    text64((const uint8_t *)b, (size_t)n * sizeof *b, out);
    memcpy(whole->bone, b, (size_t)n * sizeof *b), whole->bones = n, whole->id = bones_id(b, n), *at = now;
}
static int bones_from(const char *text, PoseBone *b, int n, PoseHeard *heard, int part) {
    if (*text != '*') {
        if (bytes64(text, (uint8_t *)b, (size_t)n * sizeof *b) != (size_t)n * sizeof *b) return 0;
        WholeBones *w = &heard->last[part][heard->next[part]];
        heard->next[part] ^= 1;
        memcpy(w->bone, b, (size_t)n * sizeof *b), w->bones = n, w->id = bones_id(b, n);
        return 1;
    }
    uint8_t buf[PACKED_MOST];
    size_t have = bytes64(text + 1, buf, sizeof buf), mask = (size_t)(n + 7) / 8, need = 2 + 2 * mask;
    if (have < need) return 0;
    const uint8_t *turned = buf + 2, *moved = turned + mask, *in = moved + mask;
    for (int i = 0; i < n; i++) need += 6u * ((turned[i / 8] >> i % 8 & 1) + (moved[i / 8] >> i % 8 & 1));
    if (have != need) return 0;
    const WholeBones *w = heard->last[part];
    int id = buf[0] | buf[1] << 8;
    if (w->bones != n || w->id != id) w++;
    if (w->bones != n || w->id != id) return 0;   // what it starts from never came: the next whole one is at most WHOLE_MS away
    memcpy(b, w->bone, (size_t)n * sizeof *b);
    for (int i = 0; i < n; i++)
        if (turned[i / 8] >> i % 8 & 1) turn_unpack(in, b[i].q), in += 6;
    for (int i = 0; i < n; i++)
        if (moved[i / 8] >> i % 8 & 1) memcpy(b[i].t, in, 6), in += 6;
    return 1;
}

// ---- writing: text put after text, `full` once something did not fit

typedef struct { char *s; size_t n, cap; int full; } Out;
static void __attribute__((format(printf, 2, 3))) put(Out *o, const char *f, ...) {
    va_list a;
    va_start(a, f);
    int k = o->full ? 0 : vsnprintf(o->s + o->n, o->cap - o->n, f, a);
    va_end(a);
    if (k < 0 || (size_t)k >= o->cap - o->n) o->full = 1;
    else o->n += (size_t)k;
}
static void put_place(Out *o, const PosePart *p) {
    put(o, "%.3f,%.3f,%.3f,%.4f,%.4f,%.4f,%.4f", p->pos[0], p->pos[1], p->pos[2], p->rot[0], p->rot[1], p->rot[2], p->rot[3]);
}
static void put_bind(Out *o, const float bind[12]) {
    for (int i = 0; i < 12; i++) put(o, "%s%.4f", i ? ";" : "", bind[i]);
}

size_t pose_write(char *out, size_t cap, int id, const Pose *p, PoseSent *sent, int packed, uint64_t now) {
    Out o = {out, 0, cap, 0};
    char bones[POSE_PARTS][LINK_BONES * 14 * 4 / 3 + 8];
    for (int k = 0; k < POSE_PARTS; k++) {
        bones[k][0] = 0;
        if (p->part[k].state == PART_HERE) bones_text(bones[k], p->bone + kPart[k].first, p->part[k].bones, &sent->last[k], &sent->at[k], packed, now);
    }
    put(&o, "P\t%d\t%lld\t%.3f\t%.3f\t%.3f\t%.4f,%.4f,%.4f,%.4f\t%s", id, (long long)p->t, p->pos[0], p->pos[1], p->pos[2],
        p->rot[0], p->rot[1], p->rot[2], p->rot[3], p->anim);
    if (p->anim[0] && isfinite(p->frame)) put(&o, ":%.2f", p->frame);
    put(&o, "\t");
    if (p->stamina) put(&o, "%d", p->stamina);
    put(&o, "\t");
    if (p->rescue) put(&o, "R%08x", p->down);
    put(&o, "\t");
    if (p->rescue && !id && (p->approval[0] | p->approval[1] | p->approval[2] | p->approval[3]))
        for (int i = 0; i < 4; i++) put(&o, "%08x", p->approval[i]);
    put(&o, "\t%s\t", bones[POSE_LINK]);
    const PoseGear *g = &p->gear;
    if (g->known)
        put(&o, "%d,%d,%d,%.3f,%d,%d,%d,%.0f,%.0f", g->weapon, g->bow, g->shield, g->charge, g->arrow, g->zonai[0], g->zonai[1], g->battery[0], g->battery[1]);
    put(&o, "\t");
    const PosePart *h = &p->part[POSE_HORSE], *w = &p->part[POSE_GLIDER];
    if (h->state == PART_LATER) put(&o, SAME);
    if (h->state == PART_HERE) {
        const CoopHorseLook *l = &p->horse;
        put(&o, "%s,%d,%d,%d,%s,%s,%s,%d,", l->name, l->color, l->foot, l->nature, l->tack[0], l->tack[1], l->tack[2], l->ridden);
        put_place(&o, h), put(&o, ",%d,%s,", h->bones, bones[POSE_HORSE]);
        if (l->has_bind) put_bind(&o, l->bind);
        put(&o, ",%d", l->hands);
    }
    put(&o, "\t");
    if (w->state == PART_LATER) put(&o, SAME);
    if (w->state == PART_HERE) {
        put_place(&o, w), put(&o, ",%d,%s,%s,", w->bones, bones[POSE_GLIDER], p->hung);
        if (p->hung[0]) put_bind(&o, p->hang);
    }
    put(&o, "\t");
    if (p->vitals.life >= 0) put(&o, "%d,%d,%d", p->vitals.life, p->vitals.maximum, p->vitals.dying);
    char net[24];
    coop_netstat_write(&p->net, net, sizeof net);
    put(&o, "\t%s\t%s\t%d,%d,%d,%d,%d\n", p->teleport ? "1" : "", net, p->fps, p->wait_kb, p->pass_ms, p->menu, p->level);
    return o.full ? 0 : o.n;
}

// ---- reading: another game's text, so nothing in it is trusted

static int split(char *s, char sep, char **part, int most) {
    int n = 1;
    for (part[0] = s; *s && n < most; s++)
        if (*s == sep) *s = 0, part[n++] = s + 1;
    return n;
}
static int number(const char *s, float limit, float *v) {
    char *end;
    float f = strtof(s, &end);
    if (end == s || !(fabsf(f) <= limit)) return 0;
    *v = f;
    return 1;
}
static int place_from(char *const *f, float pos[3], float rot[4]) {
    for (int i = 0; i < 3; i++)
        if (!number(f[i], 1e5f, &pos[i])) return 0;
    float l = 0;
    for (int i = 0; i < 4; i++) {
        if (!number(f[3 + i], 2, &rot[i])) return 0;
        l += rot[i] * rot[i];
    }
    return l > 0.25f && l < 2.25f && quat_unit(rot);
}
static int bind_from(char *s, float bind[12]) {
    char *v[13];
    if (split(s, ';', v, 13) != 12) return 0;
    for (int i = 0; i < 12; i++)
        if (!number(v[i], 1e5f, &bind[i])) return 0;
    return 1;
}
static int only(const char *s, const char *digits, size_t n) { return strlen(s) == n && strspn(s, digits) == n; }
static const char kDec[] = "0123456789", kHex[] = "0123456789abcdef";
static void copy(char *to, size_t cap, const char *s) { snprintf(to, cap, "%s", s), pose_clean(to); }

static void horse_from(char *field, Pose *p, PoseHeard *heard) {
    char *f[19];
    PosePart *h = &p->part[POSE_HORSE];
    CoopHorseLook l = {0};
    if (split(field, ',', f, 19) != 19 || !*f[0] || !place_from(f + 8, h->pos, h->rot) || atoi(f[15]) != HORSE_BONES ||
        !bones_from(f[16], p->bone + kPart[POSE_HORSE].first, HORSE_BONES, heard, POSE_HORSE)) return;
    copy(l.name, sizeof l.name, f[0]);
    l.color = atoi(f[1]), l.foot = atoi(f[2]), l.nature = atoi(f[3]), l.ridden = atoi(f[7]);
    for (int i = 0; i < 3; i++) copy(l.tack[i], sizeof l.tack[i], f[4 + i]);
    l.has_bind = bind_from(f[17], l.bind);
    l.hands = *f[18] ? atoi(f[18]) : -1;
    p->horse = l, h->bones = HORSE_BONES, h->state = PART_HERE;
}
static void glider_from(char *field, Pose *p, PoseHeard *heard) {
    char *f[11];
    PosePart *w = &p->part[POSE_GLIDER];
    int n = split(field, ',', f, 11), bones = n >= 9 ? atoi(f[7]) : 0;
    if (bones < 1 || bones > GLIDER_BONES || !place_from(f, w->pos, w->rot) || !bones_from(f[8], p->bone + kPart[POSE_GLIDER].first, bones, heard, POSE_GLIDER))
        return;
    if (n == 11 && *f[9] && strlen(f[9]) < sizeof p->hung && bind_from(f[10], p->hang)) copy(p->hung, sizeof p->hung, f[9]);
    w->bones = bones, w->state = PART_HERE;
}

int pose_read(char *line, Pose *p, PoseHeard *heard) {
    char none[1] = "", *f[20], *place[7];
    int n = split(line, '\t', f, 20);
    if (n < 10 || strcmp(f[0], "P")) return 0;
    while (n < 20) f[n++] = none;
    memset(p, 0, sizeof *p);
    p->t = strtoll(f[2], NULL, 10);
    for (int i = 0; i < 3; i++) place[i] = f[3 + i];
    if (p->t < 0 || p->t > INT64_MAX / 2 || split(f[6], ',', place + 3, 4) != 4 || !place_from(place, p->pos, p->rot)) return 0;
    char *frame = strchr(f[7], ':');
    if (frame) *frame++ = 0;
    p->frame = NAN;
    if (frame && number(frame, 1e5f, &p->frame) && p->frame < 0) p->frame = NAN;
    copy(p->anim, sizeof p->anim, f[7]);
    int stamina = only(f[8], kDec, 4) ? atoi(f[8]) : 0;
    p->stamina = stamina >= 1000 && stamina <= 3000 ? stamina : 0;
    if (*f[9] == 'R' && only(f[9] + 1, kHex, 8)) {
        p->rescue = 1, p->down = (unsigned)strtoul(f[9] + 1, NULL, 16);
        for (int i = 0; i < 4 && only(f[10] + 8 * i, kHex, 32u - 8u * (unsigned)i); i++) {
            char one[9] = "";
            memcpy(one, f[10] + 8 * i, 8);
            p->approval[i] = (unsigned)strtoul(one, NULL, 16);
        }
    }
    if (*f[11] && bones_from(f[11], p->bone, LINK_BONES, heard, POSE_LINK)) p->part[POSE_LINK] = (PosePart){.state = PART_HERE, .bones = LINK_BONES};
    PoseGear g = {0};
    if (sscanf(f[12], "%d,%d,%d,%f,%d,%d,%d,%f,%f", &g.weapon, &g.bow, &g.shield, &g.charge, &g.arrow, &g.zonai[0], &g.zonai[1], &g.battery[0],
               &g.battery[1]) >= 5 && isfinite(g.charge) && isfinite(g.battery[0]) && isfinite(g.battery[1])) g.known = 1, p->gear = g;
    if (!strcmp(f[13], SAME)) p->part[POSE_HORSE].state = PART_LATER;
    else if (*f[13]) horse_from(f[13], p, heard);
    if (!strcmp(f[14], SAME)) p->part[POSE_GLIDER].state = PART_LATER;
    else if (*f[14]) glider_from(f[14], p, heard);
    p->vitals = coop_vitals_read(f[15]);
    p->teleport = *f[16] == '1';
    p->net = coop_netstat_read(f[17]);
    if (sscanf(f[18], "%4d,%5d,%5d,%1d,%1d", &p->fps, &p->wait_kb, &p->pass_ms, &p->menu, &p->level) < 4 || p->fps < 0 || p->wait_kb < 0)
        p->fps = p->wait_kb = p->pass_ms = -1, p->menu = 0;
    return 1;
}

// ---- looks

// ZGW's ten numbers go as letters, a = 0, in two fields; each letter's place in zgw[] and its last value.
static const struct { uint8_t at; char last; } kZgw[10] = {{0, 'r'}, {1, 'v'}, {3, 'r'}, {4, 'v'}, {6, 'r'}, {7, 'v'}, {2, 'u'},
                                                           {5, 'r'}, {8, 'r'}, {9, 'v'}};
static int zgw_from(const char *s, int first, int n, uint8_t zgw[10]) {
    uint8_t v[10];
    if (strlen(s) != (size_t)n) return 0;
    for (int i = 0; i < n; i++) {
        if (s[i] < 'a' || s[i] > kZgw[first + i].last) return 0;
        v[i] = (uint8_t)(s[i] - 'a');
    }
    for (int i = 0; i < n; i++) zgw[kZgw[first + i].at] = v[i];
    return 1;
}

size_t looks_write(char *out, size_t cap, int id, const CoopLooks *l) {
    Out o = {out, 0, cap, 0};
    char zgw[11] = "", color[8] = "", team[4] = "";
    int say = l->has_zgw;
    for (int i = 0; i < 10; i++) say = say && 'a' + l->zgw[kZgw[i].at] <= kZgw[i].last;
    for (int i = 0; say && i < 10; i++) zgw[i] = (char)('a' + l->zgw[kZgw[i].at]);
    if (l->has_color) snprintf(color, sizeof color, "%06x", (unsigned)(l->color & 0xffffff));
    if (l->team > 0 && l->team <= COOP_TEAMS) snprintf(team, sizeof team, "\t%d", l->team);
    put(&o, "W\t%d\t%s\t%s\t%s\t%s\t%s\t%s\t%x%x%x\t%.7s\t%s\t%02x\t%08x\t%s%s\n", id, l->name, l->worn[0], l->worn[1], l->worn[2], l->character,
        l->equip, l->dye[0] & 15, l->dye[1] & 15, l->dye[2] & 15, zgw, color, l->options & 0xff, (unsigned)l->patches, say ? zgw + 7 : "", team);
    return o.full ? 0 : o.n;
}

int looks_read(char *line, CoopLooks *l) {
    char none[1] = "", *f[16];   // one more than is read: what a later version adds ends up there
    int n = split(line, '\t', f, 16);
    if (n < 6 || strcmp(f[0], "W")) return 0;
    while (n < 16) f[n++] = none;
    memset(l, 0, sizeof *l);
    copy(l->name, sizeof l->name, f[2]);
    for (int i = 0; i < 3; i++) copy(l->worn[i], sizeof l->worn[i], f[3 + i]);
    if (pose_character_known(f[6])) copy(l->character, sizeof l->character, f[6]);
    copy(l->equip, sizeof l->equip, f[7]);
    if (only(f[8], kHex, 3))
        for (int i = 0; i < 3; i++) l->dye[i] = (uint8_t)(strchr(kHex, f[8][i]) - kHex);
    l->has_zgw = (uint8_t)zgw_from(f[9], 0, 7, l->zgw);
    if (l->has_zgw) zgw_from(f[13], 7, 3, l->zgw);
    if (only(f[10], kHex, 6)) l->has_color = 1, l->color = (uint32_t)strtoul(f[10], NULL, 16);
    if (only(f[11], kHex, 2) && f[11][0] <= '7') l->options = (unsigned)strtoul(f[11], NULL, 16);
    if (only(f[12], kHex, 8)) l->has_patches = 1, l->patches = (uint32_t)strtoul(f[12], NULL, 16);
    if (f[14][0] >= '1' && f[14][0] <= '0' + COOP_TEAMS && !f[14][1]) l->team = f[14][0] - '0';
    return 1;
}
