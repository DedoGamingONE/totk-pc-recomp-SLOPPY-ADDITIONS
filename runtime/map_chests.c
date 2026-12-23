// ZGW chests on the game's map (MAP_ZGW_CHESTS, QOL tab): while the Purah Pad's world map is open, a chest is drawn at
// each of ZGW's own chests the save has opened, on the layer the map shows. Nothing is written to the save or the game.
//
// The chest list is build-cache/map-chests.txt next to totk.exe, written by the companion when its map opens with the
// player's ZGW (installer/companion/api_map.py write_game_chests): one line per chest, its actor hash, x, z and layer
// (G surface, S sky, U Depths). It is read again each time the map opens, so a list the companion writes while the game
// runs shows on the next open. Without ZGW on (mods.c mods_zgw_on) or without the list the setting is not offered.
//
// The map screen is the eui::Screen of layout AppMap_00 (runtime/menu_cursor.c menu_ui_open_screen); the full map is
// open when AppMenuOverlay_00 and AppMenuBG_00 are open with it (the Scope has AppMap_00 without AppMenuBG_00). Its
// fields, the same on 1.2.1 and 1.4.3, found by dumping the open map screen while scrolling, zooming and switching layers:
//   +0x2B0 u32  1 while a shrine's or temple's floor map is shown, 0 the world map
//   +0x2BC f32  zoom
//   +0x2C0 u32  layer: 0 Sky, 1 Surface, 2 Depths
//   +0x2C8 f32  x of the world point at the map's centre, +0x2CC the negated z
// A world point (x, z) lies on the map's 1920 x 1080 layout, centred, +y up, at 3 * zoom * (x - cx, -z - cy): all 1013
// icon panes of the map screen agreed with this within one layout unit through scrolling and zooming on 1.2.1.
//
// Opened chests: the actors the save remembers as used for good (opened chests among them) are a GameData list of
// 64-bit actor hashes, the save's bool64key 0xA3DB7114 (installer/companion/map_places.py guids). In the running game
// they are a state byte in GameData's table of 64-bit keys (key_table below), read each second while the map is open.
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cfg.h"
#include "host.h"
#include "input.h"
#include "layout.h"
#include "map_chests.h"
#include "mods.h"
#include "platform/platform.h"

#define MAP_SHRINE 0x2B0
#define MAP_ZOOM 0x2BC
#define MAP_LAYER 0x2C0
#define MAP_CENTRE 0x2C8
#define MAX_CHESTS 4096

typedef struct {
    uint64_t hash;
    float x, z;
    uint8_t layer;   // the map's numbers: 0 sky, 1 surface, 2 Depths
} Chest;

static PlatMutex lock = PLAT_MUTEX_INIT;
static Chest *chests;          // under lock
static int nchests;
static uint8_t *opened;        // per chest: 1 once the save's list holds its hash (under lock)
static uint64_t loaded_ms;     // when the list was last read, 0 never
static volatile uint64_t map_screen;   // the AppMap_00 screen while the world map is open, else 0 (input thread)

static int list_path(char *out, size_t n) {
    if (!plat_exe_path(out, n)) return 0;
    char *cut = strrchr(out, '/'), *back = strrchr(out, '\\');
    if (back > cut) cut = back;
    if (!cut) return 0;
    return snprintf(cut + 1, n - (size_t)(cut + 1 - out), "build-cache/map-chests.txt") < (int)(n - (size_t)(cut + 1 - out));
}

// Reads the list again; a missing or empty file leaves none.
static void load(void) {
    char path[2100];
    uint64_t size = 0;
    uint8_t *text = list_path(path, sizeof path) ? plat_file_read(path, &size) : NULL;
    Chest *list = NULL;
    int n = 0;
    if (text) {
        list = malloc(sizeof *list * MAX_CHESTS);
        char *line = (char *)text, *end = (char *)text + size;
        while (list && line < end && n < MAX_CHESTS) {
            char *next = memchr(line, '\n', (size_t)(end - line));
            if (!next) next = end;
            char buf[160];
            size_t len = (size_t)(next - line) < sizeof buf - 1 ? (size_t)(next - line) : sizeof buf - 1;
            memcpy(buf, line, len);
            buf[len] = 0;
            unsigned long long hash;
            float x, z;
            char layer;
            if (buf[0] != '#' && sscanf(buf, "%llu %f %f %c", &hash, &x, &z, &layer) == 4 && hash && isfinite(x) &&
                isfinite(z) && (layer == 'S' || layer == 'G' || layer == 'U'))
                list[n++] = (Chest){hash, x, z, (uint8_t)(layer == 'S' ? 0 : layer == 'G' ? 1 : 2)};
            line = next + 1;
        }
        free(text);
    }
    uint8_t *flags = n ? calloc((size_t)n, 1) : NULL;
    plat_mutex_lock(&lock);
    free(chests);
    free(opened);
    chests = list, nchests = flags ? n : 0, opened = flags;
    loaded_ms = plat_now_ms();
    plat_mutex_unlock(&lock);
}

int map_chests_available(void) {
    if (!mods_zgw_on()) return 0;
    plat_mutex_lock(&lock);
    int stale = !loaded_ms || plat_now_ms() - loaded_ms > 3000;
    plat_mutex_unlock(&lock);
    if (stale) load();   // the menu asks each frame: the file is looked at again every 3 s
    plat_mutex_lock(&lock);
    int n = nchests;
    plat_mutex_unlock(&lock);
    return n > 0;
}

// The GameData manager (the pointer at main+GMD_SLOT points to the slot holding it, runtime/map_travel.c gmd_slot) and,
// in it, the table of 64-bit keys: GMD_KEYS_COUNT entries at GMD_KEYS of 16 bytes each, the key (an actor hash) and 8
// bytes of state, sorted by key. Found on both versions by scanning the heap for the save's opened-actor hashes: the
// table holds every actor hash the game tracks (130,956), and the state byte at +12 is 1 exactly for those the loaded
// save lists as used (1.2.1, slot of 248 used actors: 247 at 1, the rest of the scanned hashes all at 0).
#define GMD_KEYS_COUNT 0xC58
#define GMD_KEYS 0xC60
#define KEY_USED 12

static uint64_t gmd_slot(void) { return rt_game_version == 121 ? 0x462E3D8 : rt_game_version == 143 ? 0x395DFF0 : 0; }

// The key table, 0 when it cannot be read (no game version mapped, before GameData exists).
static uint64_t key_table(uint64_t *count) {
    uint64_t slot = gmd_slot(), s, mgr, n, t;
    if (!slot || !mem_guest_readable(MOD_MAIN_BASE + slot, 8)) return 0;
    memcpy(&s, (const void *)(uintptr_t)(MOD_MAIN_BASE + slot), 8);
    if (!s || (s & 7) || !mem_guest_readable(s, 8)) return 0;
    memcpy(&mgr, (const void *)(uintptr_t)s, 8);
    if (!mgr || (mgr & 7) || !mem_guest_readable(mgr + GMD_KEYS_COUNT, 16)) return 0;
    memcpy(&n, (const void *)(uintptr_t)(mgr + GMD_KEYS_COUNT), 8);
    memcpy(&t, (const void *)(uintptr_t)(mgr + GMD_KEYS), 8);
    if (!n || n > (1u << 22) || !t || (t & 7) || !mem_guest_readable(t, n * 16)) return 0;
    *count = n;
    return t;
}

// 1 when the key table marks the actor used, 0 when not or when the table does not hold it.
static int used(uint64_t table, uint64_t count, uint64_t key) {
    uint64_t lo = 0, hi = count;
    while (lo < hi) {
        uint64_t mid = lo + (hi - lo) / 2, k;
        memcpy(&k, (const void *)(uintptr_t)(table + mid * 16), 8);
        if (k == key) return ((const volatile uint8_t *)(uintptr_t)table)[mid * 16 + KEY_USED] != 0;
        if (k < key) lo = mid + 1;
        else hi = mid;
    }
    return 0;
}

// Marks the opened chests from the live key table.
static void mark_opened(void) {
    uint64_t count = 0, table = key_table(&count);
    if (!table) return;
    int n = 0, total;
    plat_mutex_lock(&lock);
    total = nchests;
    for (int i = 0; i < nchests; i++) n += opened[i] = (uint8_t)used(table, count, chests[i].hash);
    plat_mutex_unlock(&lock);
    static int logged = -1;
    if (n != logged) rt_log("map chests: %d of %d ZGW chests opened", n, total), logged = n;
}

void map_chests_poll(void) {
    static uint64_t last_ms, marked_ms;
    static int was_open;
    uint64_t now = plat_now_ms();
    if (now - last_ms < 100) return;
    last_ms = now;
    if (!cfg_bool("TOTK_MAP_ZGW_CHESTS") || !mods_zgw_on()) {
        map_screen = 0, was_open = 0;
        return;
    }
    static const char *const full[] = {"AppMenuOverlay_00", "AppMap_00", "AppMenuBG_00"};
    uint64_t scr = menu_ui_open_mask(full, 3) == 7 ? menu_ui_open_screen("AppMap_00") : 0;
    if (scr && !was_open) load(), marked_ms = 0;   // the companion may have written a new list since the last open
    was_open = scr != 0;
    if (scr && now - marked_ms > 1000) mark_opened(), marked_ms = now;
    static uint32_t shown = ~0u;   // the floor-map flag and the layer last logged
    uint32_t view = ~0u;
    if (scr && mem_guest_readable(scr + MAP_SHRINE, MAP_LAYER + 4 - MAP_SHRINE)) {
        uint32_t floor, layer;
        memcpy(&floor, (const void *)(uintptr_t)(scr + MAP_SHRINE), 4);
        memcpy(&layer, (const void *)(uintptr_t)(scr + MAP_LAYER), 4);
        view = (floor ? 0x100u : 0u) | (layer & 0xff);
    }
    if (view != shown && view != ~0u) rt_log("map chests: map open, %s, layer %u", view & 0x100 ? "floor map" : "world map", view & 0xff);
    shown = view;
    map_screen = scr;
}

int map_chests_live(void) { return map_screen != 0; }

int map_chests_dots(MapChestDot *out, int max) {
    uint64_t scr = map_screen;
    if (!scr || !mem_guest_readable(scr + MAP_SHRINE, MAP_CENTRE + 8 - MAP_SHRINE)) return 0;
    uint32_t shrine, layer;
    float zoom, c[2];
    memcpy(&shrine, (const void *)(uintptr_t)(scr + MAP_SHRINE), 4);
    memcpy(&zoom, (const void *)(uintptr_t)(scr + MAP_ZOOM), 4);
    memcpy(&layer, (const void *)(uintptr_t)(scr + MAP_LAYER), 4);
    memcpy(c, (const void *)(uintptr_t)(scr + MAP_CENTRE), 8);
    if (shrine || layer > 2 || !(zoom > 0.05f && zoom < 50.f) || !isfinite(c[0]) || !isfinite(c[1])) return 0;
    int n = 0;
    plat_mutex_lock(&lock);
    for (int i = 0; i < nchests && n < max; i++) {
        if (!opened[i] || chests[i].layer != layer) continue;
        float lx = 3.f * zoom * (chests[i].x - c[0]), ly = 3.f * zoom * (-chests[i].z - c[1]);
        if (fabsf(lx) > 1000.f || fabsf(ly) > 600.f) continue;   // off the screen
        out[n++] = (MapChestDot){lx, ly};
    }
    plat_mutex_unlock(&lock);
    return n;
}
