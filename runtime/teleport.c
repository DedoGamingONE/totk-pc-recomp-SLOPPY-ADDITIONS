// Teleport by coordinates and named places: the rows of the Teleport page (ui/menu.cpp rows_teleport), and the input
// script's GOTO line for tests. The move itself is map_travel.c's (map_travel_place).
//
// The places are a text file of the player's own, teleports.txt next to totk.exe: "<east> <north> <height> <name>" a
// line, in the numbers the game shows under the minimap, so a list can be written by hand or shared. It is read at the
// first use and written whole at every change, to a second file first, so a full disk never costs the list.
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "garments.h"
#include "host.h"
#include "map_travel.h"
#include "platform/platform.h"
#include "teleport.h"
#include "true_pause.h"
#include "ui_text.h"

#define FILE_NAME "teleports.txt"
#define EDGE 12000.f   // past any place of the maps

static PlatMutex lock = PLAT_MUTEX_INIT;
static TpPlace places[TP_PLACES];
static int count, loaded;
static float back[3];   // the world position before the last teleport
static int have_back;

static int sane(const float at[3]) {
    for (int k = 0; k < 3; k++)
        if (!isfinite(at[k]) || fabsf(at[k]) > EDGE) return 0;
    return 1;
}

// A name fit for one line of the file: no control characters, no spaces at the ends. 0 when nothing is left.
static int name_clean(char out[TP_NAME], const char *in) {
    size_t n = 0;
    while (*in == ' ' || *in == '\t') in++;
    for (; *in && n < TP_NAME - 1; in++)
        if ((unsigned char)*in >= 0x20 && *in != 0x7f) out[n++] = *in;
    if (((unsigned char)*in & 0xc0) == 0x80) {   // cut in the middle of a UTF-8 character: drop its first bytes too
        while (n && ((unsigned char)out[n - 1] & 0xc0) == 0x80) n--;
        if (n && (unsigned char)out[n - 1] >= 0xc0) n--;
    }
    while (n && out[n - 1] == ' ') n--;
    out[n] = 0;
    return n > 0;
}

static void load(void) {   // under lock
    if (loaded) return;
    loaded = 1;
    FILE *f = fopen(FILE_NAME, "r");
    if (!f) return;
    char line[256];
    while (count < TP_PLACES && fgets(line, sizeof line, f)) {
        TpPlace p;
        int off = 0;
        char *s = line;
        if (!strncmp(s, "\xef\xbb\xbf", 3)) s += 3;   // an editor's byte order mark
        s[strcspn(s, "\r\n")] = 0;
        if (*s == '#' || sscanf(s, "%f %f %f %n", &p.at[0], &p.at[1], &p.at[2], &off) < 3 || !off || !sane(p.at)) continue;
        if (!name_clean(p.name, s + off)) snprintf(p.name, sizeof p.name, "Place %d", count + 1);
        places[count++] = p;
    }
    fclose(f);
    rt_log("teleport: %d places in " FILE_NAME, count);
}

static int store(void) {   // under lock
    FILE *f = fopen(FILE_NAME ".new", "w");
    int ok = f != NULL;
    if (f) {
        fprintf(f, "# TotK Recomp teleport places: east north height name (the numbers under the minimap)\n");
        for (int i = 0; i < count; i++)
            fprintf(f, "%.1f %.1f %.1f %s\n", places[i].at[0], places[i].at[1], places[i].at[2], places[i].name);
        ok = !ferror(f);
        if (fclose(f)) ok = 0;
    }
    if (ok) {
        remove(FILE_NAME);
        ok = !rename(FILE_NAME ".new", FILE_NAME);
    }
    if (!ok) rt_log("teleport: " FILE_NAME " could not be written");
    return ok;
}

int teleport_count(void) {
    plat_mutex_lock(&lock);
    load();
    int n = count;
    plat_mutex_unlock(&lock);
    return n;
}

int teleport_get(int i, TpPlace *out) {
    plat_mutex_lock(&lock);
    load();
    int ok = i >= 0 && i < count;
    if (ok) *out = places[i];
    plat_mutex_unlock(&lock);
    return ok;
}

int teleport_add(const float at[3], const char *name) {
    int at_i = -1;
    plat_mutex_lock(&lock);
    load();
    if (count < TP_PLACES && sane(at)) {
        TpPlace *p = &places[count];
        memcpy(p->at, at, sizeof p->at);
        if (!name || !name_clean(p->name, name)) {   // the first "Place N" no other place has
            for (int n = 1, used = 1; used; n++) {
                snprintf(p->name, sizeof p->name, "Place %d", n);
                used = 0;
                for (int i = 0; i < count; i++) used |= !strcmp(places[i].name, p->name);
            }
        }
        at_i = count++;
        if (!store()) count--, at_i = -1;
    }
    plat_mutex_unlock(&lock);
    return at_i;
}

int teleport_rename(int i, const char *name) {
    char clean[TP_NAME];
    if (!name_clean(clean, name)) return 0;
    plat_mutex_lock(&lock);
    load();
    int ok = i >= 0 && i < count;
    if (ok) {
        char old[TP_NAME];
        memcpy(old, places[i].name, sizeof old);
        memcpy(places[i].name, clean, sizeof clean);
        if (!(ok = store())) memcpy(places[i].name, old, sizeof old);
    }
    plat_mutex_unlock(&lock);
    return ok;
}

int teleport_delete(int i) {
    plat_mutex_lock(&lock);
    load();
    int ok = i >= 0 && i < count;
    if (ok) {
        TpPlace gone = places[i];
        memmove(places + i, places + i + 1, (size_t)(count - i - 1) * sizeof *places);
        count--;
        if (!(ok = store())) {
            memmove(places + i + 1, places + i, (size_t)(count - i) * sizeof *places);
            places[i] = gone, count++;
        }
    }
    plat_mutex_unlock(&lock);
    return ok;
}

#ifndef TELEPORT_TEST
// ---- moving Link

int teleport_supported(void) { return map_travel_can_place(); }

static int world_here(float w[3]) {
    return frame_step_world_us() >= 0 && frame_player_actor() && frame_step_player_pos(w) &&
           fabsf(w[0]) + fabsf(w[2]) >= 1.f;
}

int teleport_here(float at[3]) {
    float w[3];
    if (!world_here(w)) return 0;
    at[0] = w[0], at[1] = -w[2], at[2] = w[1] - TP_HEIGHT_ZERO;
    return 1;
}

static int go(const float world[3]) {
    float w[3];
    const char *other = true_pause_other();
    if (!teleport_supported() || !world_here(w) || other) {
        rt_log("teleport: refused: %s", !teleport_supported() ? "not on this game version" : other ? other : "Link is not in the world");
        menu_toast(UI_TELEPORT_NOT_NOW, 2500);
        return 0;
    }
    true_pause_end();   // Link has to land, and a far place has to load
    plat_mutex_lock(&lock);
    memcpy(back, w, sizeof back);
    have_back = 1;
    plat_mutex_unlock(&lock);
    map_travel_place(world);
    return 1;
}

int teleport_to(const float at[3]) {
    if (!sane(at)) return 0;
    float w[3] = {at[0], at[2] + TP_HEIGHT_ZERO, -at[1]};
    return go(w);
}

int teleport_can_go_back(void) { return __atomic_load_n(&have_back, __ATOMIC_ACQUIRE); }

int teleport_back(void) {
    float w[3];
    plat_mutex_lock(&lock);
    int ok = have_back;
    memcpy(w, back, sizeof w);
    plat_mutex_unlock(&lock);
    return ok && go(w);
}
#endif
