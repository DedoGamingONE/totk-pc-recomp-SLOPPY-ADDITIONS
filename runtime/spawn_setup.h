// One setup of the actor spawner (spawner.c), and the text file that keeps it ("Saved setups" in the menu's Spawn
// group; spawn_setups.c has the folder). This header holds what needs no game: the file's format and the check of the
// custom values (tests/spawn_setup.c).
#pragma once
#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { SPAWN_ACTOR = 64, SPAWN_PROPS = 512, SPAWN_PROP_MAX = 12, SPAWN_COUNT_MAX = 100, SPAWN_TEXT = 4096, SPAWN_FILE_NAME = 48 };
enum { SPAWN_AT_LINK, SPAWN_AT_CAMERA, SPAWN_AT_SPOT };
#define SPAWN_HEALTH_MAX 99999
#define SPAWN_SPOT_MAX 20000.0f
#define SPAWN_OFFSET_MAX 100.0f

// Names are actor names, empty for the actor's own
typedef struct SpawnSetup {
    char actor[SPAWN_ACTOR], weapon[SPAWN_ACTOR], shield[SPAWN_ACTOR], bow[SPAWN_ACTOR], fuse[SPAWN_ACTOR];
    char drop[SPAWN_ACTOR];      // what an enemy leaves behind
    char props[SPAWN_PROPS];     // more property overrides: "Key=Value Key=Value"
    int count, size;             // actors per spawn, percent of the actor's own size
    int place, distance;         // SPAWN_AT_*; metres in front of Link or the camera
    int health;                  // 0 the actor's own
    float spot[3];               // SPAWN_AT_SPOT: x, y, height as the game's map shows them
    float offset[3];             // right, up, forward in metres (at a spot: east, up, north)
} SpawnSetup;

static inline void spawn_setup_init(SpawnSetup *s) {
    memset(s, 0, sizeof *s);
    s->count = 1, s->size = 100, s->distance = 4;
}

// - and . are in some mods' names
static inline int spawn_name_ok(const char *s) {
    size_t n = strlen(s);
    if (!n || n >= SPAWN_ACTOR) return 0;
    for (size_t i = 0; i < n; i++)
        if (!isalnum((unsigned char)s[i]) && !strchr("_-.", s[i])) return 0;
    return 1;
}

// A setup's file name without ".txt": letters, digits, space, - and _, so it never names another folder
static inline int spawn_file_name_ok(const char *s) {
    size_t n = strlen(s);
    if (!n || n >= SPAWN_FILE_NAME || s[0] == ' ' || s[n - 1] == ' ') return 0;
    for (; *s; s++)
        if (!((*s >= 'a' && *s <= 'z') || (*s >= 'A' && *s <= 'Z') || (*s >= '0' && *s <= '9') || strchr("_- ", *s))) return 0;
    return 1;
}

// One custom value. The type is the one the game's own map files would use for such a text: true / false a switch, a
// whole number a number, a number with a point a decimal, all else a name.
enum { SPAWN_PROP_STRING = 1, SPAWN_PROP_INT, SPAWN_PROP_FLOAT, SPAWN_PROP_BOOL };   // the game's type numbers
typedef struct { char key[64], text[64]; int type, i; float f; } SpawnProp;

// Reads the next "Key=Value" of *at and moves *at behind it: 1 one read, 0 the end, -1 not valid
static inline int spawn_prop_next(const char **at, SpawnProp *p) {
    while (**at == ' ') ++*at;
    if (!**at) return 0;
    size_t len = strcspn(*at, " "), k = strcspn(*at, "= ");
    if (k == len || !k || k >= sizeof p->key || len - k - 1 >= sizeof p->text) return -1;
    memcpy(p->key, *at, k), p->key[k] = 0;
    memcpy(p->text, *at + k + 1, len - k - 1), p->text[len - k - 1] = 0;
    *at += len;
    if (!isalpha((unsigned char)p->key[0]) || !spawn_name_ok(p->key) || (p->text[0] && !spawn_name_ok(p->text))) return -1;
    p->type = SPAWN_PROP_STRING, p->i = 0, p->f = 0;
    if (!strcmp(p->text, "true") || !strcmp(p->text, "false")) p->type = SPAWN_PROP_BOOL, p->i = p->text[0] == 't';
    else if (p->text[0] && !p->text[strspn(p->text, "0123456789.-")]) {
        char *end;
        double v = strtod(p->text, &end);
        if (*end || end == p->text || !isfinite(v) || fabs(v) > 2147483647.0) return -1;
        p->type = strchr(p->text, '.') ? SPAWN_PROP_FLOAT : SPAWN_PROP_INT, p->i = (int)v, p->f = (float)v;
    }
    return 1;
}

// How many custom values the text holds, or -1 when one is not valid or there are too many
static inline int spawn_props_count(const char *props) {
    SpawnProp p;
    int n = 0, r;
    while ((r = spawn_prop_next(&props, &p)) > 0) n++;
    return r < 0 || n > SPAWN_PROP_MAX ? -1 : n;
}

// Adds one "Key=Value", in place of the key's old value; "Key=" takes the key out. 0 when not valid or full.
static inline int spawn_props_put(char props[SPAWN_PROPS], const char *one) {
    SpawnProp p, q;
    const char *at = one, *from = props;
    if (spawn_prop_next(&at, &p) != 1 || *at) return 0;
    char out[SPAWN_PROPS] = "";
    size_t n = 0;
    while (spawn_prop_next(&from, &q) > 0)
        if (strcmp(q.key, p.key)) n += (size_t)snprintf(out + n, sizeof out - n, "%s%s=%s", n ? " " : "", q.key, q.text);
    if (p.text[0]) {
        if (n + strlen(one) + 2 > sizeof out) return 0;
        snprintf(out + n, sizeof out - n, "%s%s=%s", n ? " " : "", p.key, p.text);
    }
    if (spawn_props_count(out) < 0) return 0;
    memcpy(props, out, sizeof out);
    return 1;
}

static inline int spawn_floats(const char *s, float *v, int n, float max) {
    for (int i = 0; i < n; i++) {
        char *end;
        v[i] = strtof(s, &end);
        if (end == s || !isfinite(v[i]) || fabsf(v[i]) > max) return 0;
        s = end;
    }
    return !s[strspn(s, " \t")];
}

static inline int spawn_int(const char *s, int lo, int hi, int *v) {
    char *end;
    long n = strtol(s, &end, 10);
    if (end == s || *end || n < lo || n > hi) return 0;
    *v = (int)n;
    return 1;
}

// One "key = value" of a setup's file or of the input script's SPAWN line. 0 for an unknown key or a bad value.
static inline int spawn_setup_field(SpawnSetup *s, const char *key, const char *v) {
    static const char *const names[] = {"actor", "weapon", "shield", "bow", "fuse", "drop"};
    char *to[] = {s->actor, s->weapon, s->shield, s->bow, s->fuse, s->drop};
    for (int i = 0; i < 6; i++)
        if (!strcmp(key, names[i])) {
            if (!spawn_name_ok(v)) return 0;
            strcpy(to[i], v);
            return 1;
        }
    if (!strcmp(key, "count")) return spawn_int(v, 1, SPAWN_COUNT_MAX, &s->count);
    if (!strcmp(key, "size")) return spawn_int(v, 10, 1000, &s->size);
    if (!strcmp(key, "distance")) return spawn_int(v, 1, 30, &s->distance);
    if (!strcmp(key, "health")) return spawn_int(v, 0, SPAWN_HEALTH_MAX, &s->health);
    if (!strcmp(key, "place")) {
        s->place = !strcmp(v, "link") ? SPAWN_AT_LINK : !strcmp(v, "camera") ? SPAWN_AT_CAMERA
                 : !strcmp(v, "spot") ? SPAWN_AT_SPOT : -1;
        return s->place >= 0;
    }
    if (!strcmp(key, "spot")) return spawn_floats(v, s->spot, 3, SPAWN_SPOT_MAX);
    if (!strcmp(key, "offset")) return spawn_floats(v, s->offset, 3, SPAWN_OFFSET_MAX);
    if (!strcmp(key, "value")) return spawn_props_put(s->props, v);
    return 0;
}

#define SPAWN_HEAD "totk-spawn 1"

// Reads a setup's file:
//   totk-spawn 1
//   # a comment
//   actor = Enemy_Bokoblin_Junior
//   count = 3
//   value = Drop__DropTable=NoDrop
// 0 when all of it was read, else the number of the first bad line; *out is then the plain setup without an actor, so a
// damaged file never spawns half of what it said.
static inline int spawn_setup_read(const char *text, SpawnSetup *out) {
    char line[256];
    int head = 0, no = 0;
    spawn_setup_init(out);
    while (*text) {
        size_t len = strcspn(text, "\n");
        const char *at = text;
        text += len + (text[len] == '\n');
        no++;
        while (len && strchr("\r \t", at[len - 1])) len--;
        while (len && (*at == ' ' || *at == '\t')) at++, len--;
        if (len >= sizeof line) goto bad;
        memcpy(line, at, len);
        line[len] = 0;
        if (!len || line[0] == '#') continue;
        if (!head) {
            if (strcmp(line, SPAWN_HEAD)) goto bad;
            head = 1;
            continue;
        }
        char *eq = strchr(line, '='), *v = eq + 1;
        if (!eq) goto bad;
        while (eq > line && (eq[-1] == ' ' || eq[-1] == '\t')) eq--;
        *eq = 0;
        while (*v == ' ' || *v == '\t') v++;
        if (!spawn_setup_field(out, line, v)) goto bad;
    }
    if (head && out->actor[0]) return 0;
bad:
    spawn_setup_init(out);
    return no ? no : 1;
}

// Writes the same format, what is not set left out. The length, or -1 when it does not fit.
static inline int spawn_setup_write(const SpawnSetup *s, char *out, size_t cap) {
    static const char *const names[] = {"weapon", "shield", "bow", "fuse", "drop"};
    static const char *const places[] = {"link", "camera", "spot"};
    const char *v[] = {s->weapon, s->shield, s->bow, s->fuse, s->drop};
    size_t n = (size_t)snprintf(out, cap, "%s\nactor = %s\ncount = %d\nsize = %d\nplace = %s\ndistance = %d\n", SPAWN_HEAD,
                                s->actor, s->count, s->size, places[s->place], s->distance);
#define PUT(...) do { if (n >= cap) return -1; n += (size_t)snprintf(out + n, cap - n, __VA_ARGS__); } while (0)
    if (s->place == SPAWN_AT_SPOT) PUT("spot = %.9g %.9g %.9g\n", s->spot[0], s->spot[1], s->spot[2]);
    if (s->offset[0] != 0 || s->offset[1] != 0 || s->offset[2] != 0)
        PUT("offset = %.9g %.9g %.9g\n", s->offset[0], s->offset[1], s->offset[2]);
    if (s->health) PUT("health = %d\n", s->health);
    for (int i = 0; i < 5; i++)
        if (*v[i]) PUT("%s = %s\n", names[i], v[i]);
    const char *at = s->props;
    SpawnProp p;
    while (spawn_prop_next(&at, &p) > 0) PUT("value = %s=%s\n", p.key, p.text);
#undef PUT
    return n >= cap ? -1 : (int)n;
}

// ---- where the actors go. basis: right, up and forward at the place (level: forward has no height)
static inline void spawn_basis(float fx, float fz, float right[3], float fwd[3]) {
    float len = sqrtf(fx * fx + fz * fz);
    if (!(len > 1e-3f)) fx = 0, fz = -1, len = 1;   // straight up or down: north
    fwd[0] = fx / len, fwd[1] = 0, fwd[2] = fz / len;
    right[0] = -fwd[2], right[1] = 0, right[2] = fwd[0];
}

// Actor k of count from the middle of the group's front row: rows of ten, each row further away. big: the actors' size, 1
// their own. *side to the right, *away forward.
static inline void spawn_grid(int k, int count, float big, float *side, float *away) {
    int row = k / 10, in_row = count - row * 10;
    if (in_row > 10) in_row = 10;
    float gap = 1.5f * (big > 1 ? big : 1);
    *side = ((float)(k % 10) - (float)(in_row - 1) * 0.5f) * gap;
    *away = (float)row * gap;
}
