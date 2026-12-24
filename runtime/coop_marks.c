// Shared progress: the stamps and pins on the map.
//   M + <layer> <kind> <x> <z>, M - <kind> <x> <z>     a stamp put there, taken away
//   Q <slot> <colour> <x> <y> <z>, Q <slot> -          a pin, one of each colour in the world
// A stamp goes into the first free slot here, whatever its slot there, so two players can each put one down at the same moment.
// Two who move the same pin at the same moment would each show the other's: the game that leads repeats what it takes over, so
// its order counts everywhere. An older save has older marks: those of the session are put back.
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "coop_actors.h"
#include "coop_share.h"
#include "game_flags.h"
#include "host.h"

enum { STAMPS = 300, PINS = 6 };
#define NOTHING 0x7e3d1e46u          // Invalid: the slot is free
#define STAMP_LAYER 0xd2025694u      // the arrays of MapData.IconData
#define STAMP_KIND 0x14d7f4c4u
#define STAMP_PLACE 0xf24fc2e7u
#define PIN_COLOUR 0x1b62aa42u
#define PIN_PLACE 0x5f93e70fu
#define SAME_STAMP_M 1.0f            // nobody can put two of a kind that close
#define SAME_PIN_M 0.02f             // rounded on the way

typedef struct { uint32_t layer, kind; float x, z; } Stamp;
typedef struct { uint32_t colour; float p[3]; } Pin;
static struct { Stamp stamp[STAMPS]; Pin pin[PINS]; } known;   // as this game had them at the last look, or the session has them
static int have;

typedef struct { uint64_t live, saved; } Array;
static int array(uint32_t name, uint32_t n, int size, Array *a) {
    uint32_t count;
    int bytes;
    return game_array_elems(name, &a->live, &a->saved, &count, &bytes) && count >= n && bytes == size;
}
static void write_one(const Array *a, int i, const void *v, size_t size) {   // and what a save keeps
    coop_put(a->live + (uint64_t)i * size, v, size);
    if (a->saved) coop_put(a->saved + (uint64_t)i * size, v, size);
}
static int stamp_arrays(Array a[3]) {
    return array(STAMP_LAYER, STAMPS, 4, a) && array(STAMP_KIND, STAMPS, 4, a + 1) && array(STAMP_PLACE, STAMPS, 8, a + 2);
}
static int pin_arrays(Array a[2]) { return array(PIN_COLOUR, PINS, 4, a) && array(PIN_PLACE, PINS, 12, a + 1); }

static void put_stamp(int i, Stamp s) {
    Array a[3];
    known.stamp[i] = s;
    if (!stamp_arrays(a)) return;
    write_one(a, i, &s.layer, 4), write_one(a + 2, i, &s.x, 8), write_one(a + 1, i, &s.kind, 4);
}
static void put_pin(int i, Pin p) {   // its place first: the colour makes it appear
    Array a[2];
    known.pin[i] = p;
    if (pin_arrays(a)) write_one(a + 1, i, p.p, 12), write_one(a, i, &p.colour, 4);
}

static void tell_stamp(const Stamp *s, int there) {
    char line[96];
    if (s->kind == NOTHING) return;
    if (there) snprintf(line, sizeof line, "M + %x %x %.1f %.1f\n", s->layer, s->kind, s->x, s->z);
    else snprintf(line, sizeof line, "M - %x %.1f %.1f\n", s->kind, s->x, s->z);
    coop_say(line);
}
static void tell_pin(int i) {
    char line[96];
    const Pin *p = &known.pin[i];
    if (p->colour == NOTHING) snprintf(line, sizeof line, "Q %d -\n", i);
    else snprintf(line, sizeof line, "Q %d %x %.2f %.2f %.2f\n", i, p->colour, p->p[0], p->p[1], p->p[2]);
    coop_say(line);
}
void marks_tell_all(void) {
    for (int i = 0; have && i < STAMPS; i++) tell_stamp(&known.stamp[i], 1);
    for (int i = 0; have && i < PINS; i++) if (known.pin[i].colour != NOTHING) tell_pin(i);
}

void marks_look(int loaded) {
    static uint32_t layer[STAMPS], kind[STAMPS];
    static float place[STAMPS][2];
    uint32_t colour[PINS];
    float at[PINS][3];
    Array s[3], p[2];
    if (!stamp_arrays(s) || !pin_arrays(p) || !coop_get(s[0].live, layer, sizeof layer) || !coop_get(s[1].live, kind, sizeof kind) ||
        !coop_get(s[2].live, place, sizeof place) || !coop_get(p[0].live, colour, sizeof colour) || !coop_get(p[1].live, at, sizeof at)) return;
    int put_back = loaded && have && share_synced(), news = have && share_synced();
    for (int i = 0; i < STAMPS; i++) {
        Stamp now = {layer[i], kind[i], place[i][0], place[i][1]}, *was = &known.stamp[i];
        if (!memcmp(&now, was, sizeof now) || (have && now.kind == NOTHING && was->kind == NOTHING)) continue;
        if (put_back) { put_stamp(i, *was); continue; }
        if (news) tell_stamp(was, 0), tell_stamp(&now, 1);
        *was = now;
    }
    for (int i = 0; i < PINS; i++) {
        Pin now = {colour[i], {at[i][0], at[i][1], at[i][2]}}, *was = &known.pin[i];
        if (!memcmp(&now, was, sizeof now) || (have && now.colour == NOTHING && was->colour == NOTHING)) continue;
        if (put_back) { put_pin(i, *was); continue; }
        *was = now;
        if (news) tell_pin(i);
    }
    have = 1;
}

static int find_stamp(uint32_t kind, float x, float z) {
    for (int i = 0; i < STAMPS; i++)
        if (known.stamp[i].kind == kind && (kind == NOTHING || hypotf(known.stamp[i].x - x, known.stamp[i].z - z) < SAME_STAMP_M)) return i;
    return -1;
}
void marks_line(const char *line) {
    Stamp s;
    Pin p = {.colour = NOTHING};
    int i;
    if (!have) return;
    if (sscanf(line, "M + %x %x %f %f", &s.layer, &s.kind, &s.x, &s.z) == 4) {
        if (s.kind != NOTHING && find_stamp(s.kind, s.x, s.z) < 0 && (i = find_stamp(NOTHING, 0, 0)) >= 0) put_stamp(i, s);
    } else if (sscanf(line, "M - %x %f %f", &s.kind, &s.x, &s.z) == 3) {
        if (s.kind != NOTHING && (i = find_stamp(s.kind, s.x, s.z)) >= 0) s = known.stamp[i], s.kind = NOTHING, put_stamp(i, s);
    } else if (sscanf(line, "Q %d", &i) == 1 && i >= 0 && i < PINS) {
        const Pin *old = &known.pin[i];
        int placed = sscanf(line, "Q %*d %x %f %f %f", &p.colour, &p.p[0], &p.p[1], &p.p[2]) == 4;
        if (!placed) p = *old, p.colour = NOTHING;
        int same = p.colour == old->colour && (!placed || (fabsf(p.p[0] - old->p[0]) < SAME_PIN_M && fabsf(p.p[1] - old->p[1]) < SAME_PIN_M &&
                                                           fabsf(p.p[2] - old->p[2]) < SAME_PIN_M));
        if (!same) put_pin(i, p);
        if (coop_world_role() == 1) tell_pin(i);
    }
}
