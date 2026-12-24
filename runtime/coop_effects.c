// The effects and sounds of the other players (docs/online-protocol.md, lines x and h).
//
// Everything an actor shows or plays goes through one function of the game, by the name of the effect or sound (its key) in the
// actor's own lists, one list for effects and one for sounds. A figure has the player's lists (tools/coop/build_mod.py), so a
// key that starts on Link in one game is started on his figure in the others. The few that last are watched here: once Link's is
// over, the figure's is ended too.
//
// The spark and the sound of a hit belong to neither of the two: the game asks for them with the place, the direction and the
// kind of hit, and both sides' values (their material, the weapon's kind). A hit on or by Link is asked for again in the other
// games, with those values put on his figure.
//
// Left out: what the powers do, scenes, and what only the player himself is meant to hear.
//
// TOTK_FX_LOG=1 writes down what is sent and what is played.
#include "coop_effects.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "coop_actors.h"
#include "coop_game.h"
#include "coop_puppet.h"
#include "cpu.h"
#include "host.h"

#define MAIN 0x7000000000ull
#define START 0x7000340980ull          // (list, key, &handle, 0)
#define END_EFFECT 0x70006e367cull     // (&handle)
#define END_SOUND 0x7000ab5b6cull      // (&handle, -1)
#define SHOW_HIT 0x7002b4f008ull       // (the game's hits, &hit)
enum { HITS = 0x395f518, VALUE_IDS = 0x3a20a50 };   // in MAIN: the hits; which of an actor's values say how a hit on or by it is
enum { PART_LINKS = 0x68, PART_VALUES = 0x80, EVENTS = 0x28 };
enum { PLACES = 6, KEY = 48, VALUES = 12, LASTING = 24, WAITING = 64, LINE = 400, A_SECOND = 80 };
#define LASTS 0.5   // seconds: what lives longer than this is ended by its player

static int logs(void) {
    static int on = -1;
    if (on < 0) on = getenv("TOTK_FX_LOG") != NULL;
    return on;
}

// Where on a player: 0 his body, 1.. what he holds.
static uint64_t part_of(uint64_t actor, int place) { return place ? coop_worn(actor, place - 1) : actor; }
static uint64_t list_of(uint64_t actor, int sound) {
    uint64_t links = actor ? coop_actor_part(actor, PART_LINKS) : 0;
    return links ? coop_get64(links + 0x70 + 8 * (uint64_t)sound) : 0;
}
static uint64_t values_of(uint64_t actor) { uint64_t p = actor ? coop_actor_part(actor, PART_VALUES) : 0; return p ? coop_get64(p + 0x20) : 0; }

// ---- this game's own Link

static volatile uint64_t g_list[PLACES][2], g_values[PLACES];

static int left_out(const char *key) {
    static const char *const kNot[] = {"Dm", "Modoreco", "Tooreroof", "toreroof", "WarpHeight", "UltraHand", "AutoBuilder", "ScraBuild", "Assassin_", "Magic",
        "SageRing", "CallSage", "Common_Ready", "FollowSphere", "Item", "TalkHand", "Get", "MaterialEnv", "FieldEnv", "HeatArea", "Miasma_Status", "WindDirect"};
    for (size_t i = 0; i < sizeof kNot / sizeof *kNot; i++) if (!strncmp(key, kNot[i], strlen(kNot[i]))) return 1;
    if (!*key) return 1;
    for (const char *s = key; *s; s++) if (*s <= ' ' || *s > '~') return 1;
    return 0;
}
static int too_many(void) {   // any thread; never more than the others can use
    static uint64_t second;
    static int n;
    uint64_t now = plat_now_ms() / 1000;
    if (__atomic_exchange_n(&second, now, __ATOMIC_RELAXED) != now) __atomic_store_n(&n, 0, __ATOMIC_RELAXED);
    return __atomic_add_fetch(&n, 1, __ATOMIC_RELAXED) > A_SECOND;
}
static void say(const char *line) {
    if (logs()) rt_log("fx: out %.*s", (int)strcspn(line, "\n"), line);
    coop_say(line);
}

void coop_effect_started(uint64_t user, uint64_t call) {
    if (!user) return;
    for (int p = 0; p < PLACES; p++) for (int s = 0; s < 2; s++) {
        if (g_list[p][s] != user) continue;
        char key[KEY] = "", line[96];
        int me = coop_self();
        if (me < 0 || !coop_get(coop_get64(coop_get64(call)), key, KEY - 1) || left_out(key) || too_many()) return;
        snprintf(line, sizeof line, "x %d %d%c+ %s\n", me, p, s ? 's' : 'e', key);
        say(line);
        return;
    }
}

// What plays on Link now: whatever is over after it lasted, the others end too.
static void lasting(double t) {
    static struct { uint32_t id; int place, sound, seen; double since; char key[KEY]; } g[LASTING];
    for (int i = 0; i < LASTING; i++) g[i].seen = 0;
    for (int p = 0; p < PLACES; p++) for (int s = 0; s < 2; s++) {
        uint64_t head = g_list[p][s] ? g_list[p][s] + EVENTS : 0, at = head ? coop_get64(head + 8) : 0;
        int64_t node = (int32_t)coop_get32(head + 0x14);
        for (int n = 0; at && at != head && n < LASTING; n++, at = coop_get64(at + 8)) {
            uint64_t event = at - (uint64_t)node;
            uint32_t id = coop_get32(event + 0x20);
            int i = 0, spare = -1;
            for (; i < LASTING && !(g[i].id == id && g[i].place == p && g[i].sound == s); i++) if (!g[i].id) spare = i;
            if (i == LASTING) {
                if (!id || (i = spare) < 0) continue;
                g[i].id = id, g[i].place = p, g[i].sound = s, g[i].since = t, g[i].key[0] = 0;
                coop_get(coop_get64(coop_get64(event + 0x30)), g[i].key, KEY - 1);
            }
            g[i].seen = 1;
        }
    }
    for (int i = 0; i < LASTING; i++) {
        if (!g[i].id || g[i].seen) continue;
        char line[96];
        int again = 0;   // another of the same still plays
        for (int k = 0; k < LASTING; k++) again |= g[k].seen && g[k].place == g[i].place && g[k].sound == g[i].sound && !strcmp(g[k].key, g[i].key);
        if (!again && t - g[i].since > LASTS && !left_out(g[i].key) && coop_self() >= 0) {
            snprintf(line, sizeof line, "x %d %d%c- %s\n", coop_self(), g[i].place, g[i].sound ? 's' : 'e', g[i].key);
            say(line);
        }
        g[i].id = 0;
    }
}

// ---- a hit

typedef struct {   // as the game's own requests; the rest of it 0
    float at[3], way[3], speed[3];
    uint32_t unknown;
    uint64_t by, on;          // the values of who hits and who is hit, 0 none
    uint32_t kind;
    uint8_t unknown2, flags[3];
    uint32_t more, rest[31];
} Shown;
_Static_assert(sizeof(Shown) == 0xc0 && __builtin_offsetof(Shown, by) == 0x28 && __builtin_offsetof(Shown, kind) == 0x38 && __builtin_offsetof(Shown, more) == 0x40, "the game's hit effect");

static int values_say(uint64_t of, char *out, size_t cap) {
    int n = 0, count = of ? (int)coop_get32(of + 0x110) : 0;
    uint64_t v = of ? coop_get64(of + 0x118) : 0;
    *out = 0;
    for (int i = 0; i < VALUES && of; i++) {
        int at = (int)coop_get32(MAIN + VALUE_IDS + 4 * (uint64_t)i);
        n += snprintf(out + n, cap - (size_t)n, "%s%x", i ? "," : "", at >= 0 && at < count ? coop_get32(v + 4 * (uint64_t)at) : 0);
    }
    return n;
}
static void values_put(uint64_t of, const char *said) {
    int count = of ? (int)coop_get32(of + 0x110) : 0;
    uint64_t v = of ? coop_get64(of + 0x118) : 0;
    for (int i = 0; i < VALUES && v && *said; i++) {
        char *end;
        uint32_t value = (uint32_t)strtoul(said, &end, 16);
        int at = (int)coop_get32(MAIN + VALUE_IDS + 4 * (uint64_t)i);
        if (end == said) return;
        if (at >= 0 && at < count) coop_put(v + 4 * (uint64_t)at, &value, 4);
        said = end + (*end == ',');
    }
}

void coop_hit_shown(uint64_t hit) {
    Shown h;
    int me = coop_self(), on = -1, by = -1;
    if (me < 0 || !coop_get(hit, &h, __builtin_offsetof(Shown, rest))) return;
    for (int p = 0; p < PLACES; p++) {
        if (!g_values[p]) continue;
        if (g_values[p] == h.on) on = p;
        if (g_values[p] == h.by) by = p;
    }
    if (logs()) rt_log("fx: hit by %llx (%d) on %llx (%d), kind %x", (unsigned long long)h.by, by, (unsigned long long)h.on, on, h.kind);
    if ((on < 0 && by < 0) || too_many()) return;
    char line[LINE], v[2][VALUES * 9 + 1];
    values_say(h.by, v[0], sizeof v[0]), values_say(h.on, v[1], sizeof v[1]);
    snprintf(line, sizeof line, "h %d %.2f %.2f %.2f %.3f %.3f %.3f %.2f %.2f %.2f %x %02x%02x%02x %x %s %s\n", me, h.at[0], h.at[1], h.at[2], h.way[0], h.way[1], h.way[2],
             h.speed[0], h.speed[1], h.speed[2], h.kind, h.flags[0], h.flags[1], h.flags[2], h.more, h.by ? v[0] : "-", h.on ? v[1] : "-");
    say(line);
}

// ---- the others

static PlatMutex g_lock = PLAT_MUTEX_INIT;
static char g_waiting[WAITING][LINE];
static int g_waiting_n;

void coop_effects_line(char *line) {
    plat_mutex_lock(&g_lock);
    if (g_waiting_n < WAITING) snprintf(g_waiting[g_waiting_n++], LINE, "%s", line);
    plat_mutex_unlock(&g_lock);
}

typedef union { struct { int8_t a, b; int16_t c; uint32_t id; } is; uint64_t whole; } Handle;
static struct { uint64_t piece; int sound; char key[KEY]; Handle h; } g_playing[SLOTS][LASTING];

static void played(Cpu *c, int id, int place, int sound, int start, const char *key) {
    int slot = slot_of(id);
    uint64_t figure = slot >= 0 ? figure_actor(slot) : 0, piece = figure ? part_of(figure, place) : 0, list = list_of(piece, sound);
    if (!list) return;
    static int next[SLOTS];
    int i = 0;
    for (; i < LASTING; i++) if (g_playing[slot][i].piece == piece && g_playing[slot][i].sound == sound && !strcmp(g_playing[slot][i].key, key)) break;
    if (!start) {
        if (i == LASTING) return;
        if (sound) rt_call(c, END_SOUND, 2, (uint64_t)(uintptr_t)&g_playing[slot][i].h, (uint64_t)0xffffffff);
        else rt_call(c, END_EFFECT, 1, (uint64_t)(uintptr_t)&g_playing[slot][i].h);
        g_playing[slot][i].piece = 0;
        return;
    }
    if (i == LASTING) i = next[slot], next[slot] = (i + 1) % LASTING;
    g_playing[slot][i].piece = piece, g_playing[slot][i].sound = sound;
    snprintf(g_playing[slot][i].key, KEY, "%s", key);
    g_playing[slot][i].h = (Handle){.is = {.a = -1, .c = -1}};
    rt_call(c, START, 4, list, (uint64_t)(uintptr_t)g_playing[slot][i].key, (uint64_t)(uintptr_t)&g_playing[slot][i].h, (uint64_t)0);
    if (logs()) rt_log("fx: player %d %s %s on %d: %x", id, sound ? "sound" : "effect", key, place, g_playing[slot][i].h.is.id);
}
static void hit(Cpu *c, const char *line) {
    static Shown h;
    char by[VALUES * 9 + 1], on[VALUES * 9 + 1];
    unsigned flags;
    int id;
    memset(&h, 0, sizeof h);
    if (sscanf(line, "h %d %f %f %f %f %f %f %f %f %f %x %x %x %108s %108s", &id, &h.at[0], &h.at[1], &h.at[2], &h.way[0], &h.way[1], &h.way[2],
               &h.speed[0], &h.speed[1], &h.speed[2], &h.kind, &flags, &h.more, by, on) != 15) return;
    int slot = slot_of(id);
    uint64_t figure = slot >= 0 ? figure_actor(slot) : 0, body = values_of(figure), other = 0, hits = coop_get64(coop_get64(MAIN + HITS));
    if (!body || !hits) return;
    for (int p = 1; p < PLACES && !other; p++) other = values_of(part_of(figure, p));   // two sides need values of their own
    h.flags[0] = (uint8_t)(flags >> 16), h.flags[1] = (uint8_t)(flags >> 8), h.flags[2] = (uint8_t)flags;
    if (*on != '-') h.on = body, values_put(body, on);
    if (*by != '-' && (other || !h.on)) h.by = h.on ? other : body, values_put(h.by, by);
    rt_call(c, SHOW_HIT, 2, hits + 0x30, (uint64_t)(uintptr_t)&h);
    if (logs()) rt_log("fx: player %d's hit at %.1f %.1f %.1f, kind %x", id, h.at[0], h.at[1], h.at[2], h.kind);
}

void coop_effects_tick(Cpu *c, double t) {
    uint64_t link = t >= 0 && coop_self() >= 0 ? game_player_actor() : 0;
    for (int p = 0; p < PLACES; p++) {
        uint64_t a = link ? part_of(link, p) : 0;
        for (int s = 0; s < 2; s++) g_list[p][s] = list_of(a, s);
        g_values[p] = values_of(a);
    }
    lasting(t);
    static char now[WAITING][LINE];
    plat_mutex_lock(&g_lock);
    int n = g_waiting_n;
    memcpy(now, g_waiting, sizeof *now * (size_t)n), g_waiting_n = 0;
    plat_mutex_unlock(&g_lock);
    if (!link) return;
    int open = n ? coop_links_open() : 0;
    for (int i = 0; i < n; i++) {
        int id, place;
        char what, sign, key[KEY];
        if (sscanf(now[i] + 1, "%d", &id) != 1 || !coop_same_place(id)) continue;
        if (*now[i] == 'h') hit(c, now[i]);
        else if (sscanf(now[i], "x %d %d%c%c %47s", &id, &place, &what, &sign, key) == 5 && place >= 0 && place < PLACES && !left_out(key))
            played(c, id, place, what == 's', sign == '+', key);
    }
    if (n) coop_links_close(open);
}
