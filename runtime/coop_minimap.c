// The session on the game's own map and minimap, 1.4.3: a dot for every friend, and the connection's state above the minimap
// ("● Online · 2"). coop_hooks.c calls it when the game builds the map layout and once a frame for the map or minimap shown.
//
// Both are the game's own interface parts, copied with its own copy function and hung into its layout, so they move, scale, fade
// and hide with the map in every menu, cutscene and screen shape. A layout's heap gives memory only while the layout is built,
// so the copies are made then, once per layout; a solo game makes none.
//   Dot: two copies of the treasure marker (Pa_TargetTreasure_00) under N_SageRoot_00: above shrines and towers, below pins
//   and Link's arrow. Only its soft circle P_Attention_00 is shown: dark and a bit bigger behind, the player's colour before it.
//   State: a copy of the time readout (Pa_Time_00) under N_Cut_02, the pane the minimap's disc is centred on. Only its text is
//   shown. The text's own parent draws into a picture that only the hidden box displays, so the text moves out of it.
//
// A dot is placed like the marker of Link's horse: its pane at three times the map's (x, -z), scaled against the zoom. On the
// minimap one that is too far for the disc waits, smaller, at its rim, in the friend's direction. Whether a place belongs to the
// map layer shown (sky, surface, depths) is the game's own answer (main+0x401ad0), the one it uses for its markers.
#include <math.h>
#include <stdio.h>
#include <string.h>
#include <uchar.h>

#include "cfg.h"
#include "coop_chat.h"
#include "coop_game.h"
#include "coop_player.h"
#include "cpu.h"
#include "host.h"
#include "platform/platform.h"

// ---- the game's interface parts
typedef struct { uint64_t next, prev; } Link;
typedef struct {
    uint64_t vtable;
    Link link;             // in its parent's list, whose last entry is the list's own head
    uint64_t parent;
    Link children;         // last in the file first
    float pos[3], turn[3], scale[2], size[2];
    uint8_t flags, alpha, a[0x56];
    char name[24];
} Pane;
_Static_assert(offsetof(Pane, pos) == 0x30 && offsetof(Pane, scale) == 0x48 && offsetof(Pane, flags) == 0x58 &&
                   offsetof(Pane, name) == 0xb0, "the game's pane");
enum { SHOWN = 1, MOVED = 0x10 };   // flags; MOVED: its matrix is worked out again
typedef struct { uint64_t vtable, b, c, pane; uint8_t d[0x78]; } Part;
_Static_assert(sizeof(Part) == 0x98 && offsetof(Part, pane) == 0x18, "the game's part");

#define FIND_PART 0x7000406accull       // (layout, name) -> the part
#define FIND_COPY 0x7000401920ull       // (layout, name) -> the entry of a part made since, its Part at +0xe8; or 0
#define GAME_ALLOC 0x700006a920ull      // (size, heap, align)
#define COPY_PART 0x7000402848ull       // (memory, part, name, 0)
#define APPEND 0x7000406094ull          // (parent pane, pane)
#define LAYER_AT 0x7000401ad0ull        // (place, 0) -> the map layer it belongs to
#define SET_MESSAGE 0x700074a328ull     // (text pane, message, 0)
#define SET_STRING 0x700074a390ull      // at vtable+0x1a0 of the text pane this was written for
#define GRAPHICS_DEVICE 0x700395ec38ull // [[[here]]+0x170]

static int is_ptr(uint64_t p) { return p >= 0x10000000ull && p < RT_ADDRESS_LIMIT && !(p & 7); }
static uint64_t at(uint64_t p) { return is_ptr(p) ? LD64(p) : 0; }
static Pane *pane(uint64_t p) { return is_ptr(p) ? (Pane *)(uintptr_t)p : NULL; }
static uint64_t addr(const void *p) { return (uint64_t)(uintptr_t)p; }

static void show(Pane *p, int on) {
    uint8_t f = (uint8_t)(on ? p->flags | SHOWN : p->flags & ~SHOWN);
    if (f != p->flags) p->flags = f;
}

static int children(Pane *p, Pane **out, int max) {
    int n = 0;
    for (uint64_t l = p->children.next; n < max && is_ptr(l) && l != addr(&p->children); l = LD64(l))
        out[n++] = (Pane *)(uintptr_t)(l - offsetof(Pane, link));
    return n;
}

static Pane *named(Pane *p, const char *name, int depth) {
    Pane *kid[32], *found = !strncmp(p->name, name, sizeof p->name) ? p : NULL;
    int n = found || !depth ? 0 : children(p, kid, 32);
    for (int i = 0; i < n && !found; i++) found = named(kid[i], name, depth - 1);
    return found;
}

// A copy of a layout's part under a pane; the one that is there when the game builds the same layout again.
static Pane *copy_part(Cpu *c, uint64_t layout, uint64_t heap, const char *of, const char *as, Pane *under) {
    uint64_t sp = c->sp, part = 0;
    c->sp = (sp - 0x40) & ~15ull;   // the names, on the game's stack below everything it uses
    char *name = (char *)(uintptr_t)c->sp;
    snprintf(name, 32, "%s", as);
    uint64_t made = rt_call(c, FIND_COPY, 2, layout, c->sp);
    if (made) part = at(made + 0xe8);
    else {
        snprintf(name, 32, "%s", of);
        uint64_t from = rt_call(c, FIND_PART, 2, layout, c->sp);
        uint64_t mem = at(from + offsetof(Part, pane)) ? rt_call(c, GAME_ALLOC, 3, (uint64_t)sizeof(Part), heap, (uint64_t)8) : 0;
        if (mem) {   // 0: the interface's heap is full, so no copy
            snprintf(name, 32, "%s", as);
            rt_call(c, COPY_PART, 4, mem, from, c->sp, (uint64_t)0);
            part = mem;
            if (is_ptr(at(part + offsetof(Part, pane)))) rt_call(c, APPEND, 2, addr(under), at(part + offsetof(Part, pane)));
        }
    }
    c->sp = sp;
    Pane *p = is_ptr(part) ? pane(at(part + offsetof(Part, pane))) : NULL;
    if (p) show(p, 0);
    return p;
}

// ---- the map as the game holds it: the icon builder, and what it hands every marker, at +0x1030
typedef struct { uint64_t a, zoom, scale, layer, b, centre, c, radius; uint8_t d[0x11], minimap; } View;
_Static_assert(offsetof(View, centre) == 0x28 && offsetof(View, radius) == 0x38 && offsetof(View, minimap) == 0x51, "the map's view");
static const View *view_of(uint64_t icons) { return (const View *)(uintptr_t)(icons + 0x1030); }

enum { FRIENDS = COOP_MAX_PLAYERS - 1, NEW_TEXT = -1 };
typedef struct { Pane *marker, *circle; } Dot;
static struct {
    uint64_t icons;                 // of the layout these belong to
    Dot dot[FRIENDS][2];            // behind, before
    int dots;                       // all of them were made
    Pane *state, *text;
    int state_shown, players_shown;
} ui;                               // the game's interface thread only

static PlatMutex label_lock = PLAT_MUTEX_INIT;
static struct { CoopMapLabel label[FRIENDS + COOP_PLAYERS]; int n; uint64_t at; } labels;

int coop_map_labels(CoopMapLabel *out, int max) {
    int n = 0;
    plat_mutex_lock(&label_lock);
    if (labels.n && plat_now_ms() - labels.at <= 150) {   // older: the map was closed
        n = labels.n < max ? labels.n : max;
        memcpy(out, labels.label, (size_t)n * sizeof *out);
    }
    plat_mutex_unlock(&label_lock);
    return n;
}

// ---- made with the layout
// The marker's circle, everything beside it hidden: the marker > one pane > { stamp 61x84, loop > { effect 96x96, glow 144x144,
// circle 144x144 } }. NULL when it is built another way.
static Pane *only_circle(Pane *marker) {
    static const char *const hide[] = {"P_Stamp_00", "P_Effect_00", "P_AttentionAdd_00"};
    Pane *circle = named(marker, "P_Attention_00", 4);
    for (int i = 0; circle && i < 3; i++) {
        Pane *p = named(marker, hide[i], 4);
        if (p) show(p, 0);
        else circle = NULL;
    }
    return circle;
}

static int make_dots(Cpu *c, uint64_t icons, uint64_t heap) {
    uint64_t layout = at(icons + 0x20);
    Pane *under = pane(at(icons + 0xbd8));   // N_SageRoot_00
    if (!is_ptr(layout) || !under) return 0;
    for (int i = 0; i < 2 * FRIENDS; i++) {
        char name[32];
        snprintf(name, sizeof name, "Pa_CoopDot_%02d", i);
        Dot *d = &ui.dot[i / 2][i % 2];
        d->marker = copy_part(c, layout, heap, "Pa_TargetTreasure_00", name, under);
        if (!d->marker || !(d->circle = only_circle(d->marker))) return 0;
    }
    return 1;
}

enum { TEXT_WIDTH = 400, TEXT_HEIGHT = 36, TEXT_CHARS = 32, DISC_RADIUS = 125, GAP = 6 };

// screen: the map screen (its layout at +0x28, the icon builder it owns at +0x210)
static int make_state(Cpu *c, uint64_t icons, uint64_t heap, uint64_t screen) {
    static const char *const hide[] = {"P_Time_00", "P_Sh_00", "N_ReCapTime_00"};
    if (at(screen + 0x210) != icons) return 0;
    uint64_t layout = at(screen + 0x28), icon_layout = at(icons + 0x20);
    Pane *cut = is_ptr(icon_layout) ? pane(at(icon_layout + 0x18)) : NULL;
    for (int up = 0; cut && up < 2; up++) cut = pane(cut->parent);   // Pa_MapIcon_00 > N_MapIcon_00 > N_Cut_02
    if (!is_ptr(layout) || !cut || strncmp(cut->name, "N_Cut_02", sizeof cut->name)) return 0;
    Pane *p = copy_part(c, layout, heap, "Pa_Time_00", "Pa_CoopNet_00", cut), *text = p ? named(p, "T_Time_00", 8) : NULL;
    uint64_t device = at(at(at(GRAPHICS_DEVICE)) + 0x170);
    if (!text || !is_ptr(text->vtable) || at(text->vtable + 0x1a0) != SET_STRING || !is_ptr(device)) return 0;
    // room for the text: the readout's holds 8 characters
    rt_call(c, at(text->vtable + 0x138), 4, addr(text), device, (uint64_t)TEXT_CHARS, (uint64_t)TEXT_CHARS);
    for (int i = 0; i < 3; i++) {
        Pane *box = named(p, hide[i], 8);
        if (box) show(box, 0);
    }
    if (text->parent != addr(p)) {   // out of the pane it is in, into the copy itself
        Link *l = &text->link;
        ((Link *)(uintptr_t)l->prev)->next = l->next;
        ((Link *)(uintptr_t)l->next)->prev = l->prev;
        l->next = l->prev = addr(l);
        rt_call(c, APPEND, 2, addr(p), addr(text));
    }
    text->pos[0] = TEXT_WIDTH / 2, text->pos[1] = 0;   // a text pane's place is its right edge
    text->size[0] = TEXT_WIDTH;
    ((uint8_t *)text)[0x116] &= (uint8_t)~3;           // the text in its middle
    p->pos[0] = p->pos[2] = 0, p->pos[1] = DISC_RADIUS + GAP + TEXT_HEIGHT / 2;
    p->alpha = text->alpha = 255;                      // the readout fades in by an animation, which copies do not get
    p->flags |= MOVED, text->flags |= MOVED;
    ui.state = p, ui.text = text, ui.state_shown = NEW_TEXT;
    return 1;
}

void coop_minimap_made(Cpu *c, uint64_t icons, uint64_t heap, uint64_t screen) {
    memset(&ui, 0, sizeof ui);   // the old layout took its copies along
    const char *session = cfg_get("TOTK_COOP");
    if (!session || !*session || !is_ptr(icons) || !is_ptr(heap)) return;
    ui.dots = make_dots(c, icons, heap);
    int state = is_ptr(screen) && make_state(c, icons, heap, screen);
    ui.icons = icons;
    rt_log("coop: map: friends' dots %s, connection state %s", ui.dots ? "made" : "not possible", state ? "made" : "not possible");
}

// ---- every frame
static void put_dot(const Dot *d, float x, float y, float unzoom, float pixels, uint32_t color) {
    d->marker->pos[0] = x, d->marker->pos[1] = y, d->marker->pos[2] = 0;
    d->marker->scale[0] = d->marker->scale[1] = unzoom;
    d->circle->scale[0] = d->circle->scale[1] = pixels / (144 * 1.5f);   // its size, and the scale of the pane it is in
    d->circle->alpha = 255;
    d->marker->flags |= MOVED | SHOWN, d->circle->flags |= MOVED;
    uint64_t material = at(addr(d->circle) + 0xd8);
    if (is_ptr(material)) ST32(material + 0xc, color);
}

// For a friend who chose no colour: far apart from each other, the same in every game.
static uint32_t color_of(const CoopTag *t) {
    static const uint32_t by_player[COOP_PLAYERS] = {0xffffc24d, 0xff4da6ff, 0xff7be06a, 0xffd98cff, 0xff5ce1ff};
    return t->color ? t->color : by_player[(unsigned)t->id % COOP_PLAYERS];
}

static int on_layer(Cpu *c, const float place[3], float up, int layer) {
    uint64_t sp = c->sp;
    c->sp = (sp - 0x20) & ~15ull;
    float *p = (float *)(uintptr_t)c->sp;
    p[0] = place[0], p[1] = place[1] + up, p[2] = place[2];
    int is = (int32_t)rt_call(c, LAYER_AT, 2, c->sp, (uint64_t)0) == layer;
    c->sp = sp;
    return is;
}

static void frame_dots(Cpu *c, const View *v) {
    CoopTag tag[COOP_PLAYERS];
    CoopMapLabel label[FRIENDS + COOP_PLAYERS];
    int n = coop_player_tags(tag, COOP_PLAYERS), minimap = v->minimap & 1, used = 0, nlabels = 0;
    int layer = *(const int32_t *)(uintptr_t)v->layer;
    float zoom = *(const float *)(uintptr_t)v->scale, unzoom = zoom > 0 ? 1 / zoom : 1;
    const float *centre = (const float *)(uintptr_t)v->centre;
    float disc = *(const float *)(uintptr_t)v->radius / 3 * unzoom;   // in map metres
    for (int i = 0; i < n && used < FRIENDS; i++) {
        const CoopTag *t = &tag[i];
        // The minimap tests Link's own place this much higher up; so the friends' too.
        if (!t->on_map || !on_layer(c, t->map_pos, 105.5f, layer)) continue;
        float dx = t->map_pos[0] - centre[0], dy = -t->map_pos[2] - centre[1], far = hypotf(dx, dy), size = 1;
        if (minimap && far > disc * .92f) dx *= disc * .92f / far, dy *= disc * .92f / far, size = .7f;
        uint32_t color = color_of(t);
        float x = 3 * (centre[0] + dx), y = 3 * (centre[1] + dy);
        int shrine = (t->place & 255) == COOP_PLACE_SHRINE;
        put_dot(&ui.dot[used][0], x, y, unzoom, 24 * size, 0xff141414);
        put_dot(&ui.dot[used][1], x, y, unzoom, 18 * size, color);
        if (shrine && !minimap) show(ui.dot[used][0].marker, 0), show(ui.dot[used][1].marker, 0);   // a shrine sign with the label instead
        used++;
        if (minimap) continue;
        CoopMapLabel *l = &label[nlabels++];
        const char *where = coop_place_text(t->place);
        *l = (CoopMapLabel){.dx_ui = 3 * dx * zoom, .dy_ui = 3 * dy * zoom, .rgba = color, .color = t->color, .shrine = shrine};
        snprintf(l->name, sizeof l->name, *where ? "%s (%s)" : "%s", t->name, where);
    }
    for (int i = used; i < FRIENDS; i++) show(ui.dot[i][0].marker, 0), show(ui.dot[i][1].marker, 0);
    if (!minimap) {   // pings and waypoints: text only
        float place[COOP_PLAYERS][3];
        int owner[COOP_PLAYERS], kind[COOP_PLAYERS], marks = coop_marks(place, owner, kind);
        for (int i = 0; i < marks; i++) {
            if (!on_layer(c, place[i], 0, layer)) continue;
            const char *whose = owner[i] == coop_self() ? "You" : "Player";
            for (int k = 0; k < n; k++)
                if (tag[k].id == owner[i]) whose = tag[k].name;
            uint32_t color = kind[i] == 1 ? 0xff65dfff : 0xff8aff89;
            CoopMapLabel *l = &label[nlabels++];
            *l = (CoopMapLabel){.dx_ui = 3 * (place[i][0] - centre[0]) * zoom, .dy_ui = 3 * (-place[i][2] - centre[1]) * zoom,
                                .rgba = color, .color = color, .marker = 1};
            snprintf(l->name, sizeof l->name, "%s %.20s", kind[i] == 1 ? "Ping" : "Waypoint", whose);
        }
    }
    plat_mutex_lock(&label_lock);
    memcpy(labels.label, label, (size_t)nlabels * sizeof *label);
    labels.n = nlabels, labels.at = plat_now_ms();
    plat_mutex_unlock(&label_lock);
}

static void set_state(Cpu *c, int state, int players) {
    static const struct { const char16_t *text; const char *log; uint8_t r, g, b; } says[] = {
        [COOP_NET_OFFLINE] = {u"● Offline", "offline", 255, 90, 80},
        [COOP_NET_CONNECTING] = {u"● Connecting…", "connecting", 255, 210, 60},
        [COOP_NET_ONLINE] = {u"● Online", "online", 110, 225, 95},
    };
    uint64_t text = addr(ui.text), material = at(text + 0x140), sp = c->sp;
    uint32_t color = 0xff000000u | (uint32_t)says[state].b << 16 | (uint32_t)says[state].g << 8 | says[state].r;
    ST32(text + 0xe8, color), ST32(text + 0xec, color);              // its top and bottom
    if (is_ptr(material)) ST32(material + 0xc, 0xffffffffu);         // else the map's pale blue goes over it
    c->sp = (sp - 0x80) & ~15ull;
    struct { uint64_t text; uint32_t length, a; uint64_t tag; char16_t chars[TEXT_CHARS]; } *m = (void *)(uintptr_t)c->sp;
    int n = 0;
    for (const char16_t *s = says[state].text; *s; s++) m->chars[n++] = *s;
    if (state == COOP_NET_ONLINE && players > 0 && players < 10)
        m->chars[n++] = ' ', m->chars[n++] = u'·', m->chars[n++] = ' ', m->chars[n++] = (char16_t)('0' + players);
    m->chars[n] = 0;
    m->text = addr(m->chars), m->length = (uint32_t)n, m->a = 0, m->tag = LD64(text + 0x160);
    rt_call(c, SET_MESSAGE, 3, text, c->sp, (uint64_t)0);
    c->sp = sp;
    ui.state_shown = state, ui.players_shown = players;
    rt_log("coop: map: %s, %d players", says[state].log, players);
}

void coop_minimap_frame(Cpu *c, uint64_t icons) {
    if (!icons || ui.icons != icons) return;
    const View *v = view_of(icons);
    if (ui.dots && v->layer > 0xffff && v->scale > 0xffff && v->centre > 0xffff && v->radius > 0xffff) frame_dots(c, v);
    if (!ui.state) return;
    int players, state = coop_net_state(&players), on = (v->minimap & 1) && state != COOP_NET_NONE;
    if (on && (state != ui.state_shown || players != ui.players_shown)) set_state(c, state, players);
    show(ui.state, on);
}
