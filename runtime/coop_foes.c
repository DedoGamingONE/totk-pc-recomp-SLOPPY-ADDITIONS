// The enemies, the same for everyone. Every game has the map's own enemies already, so each is run by one game and shown by the
// others: the game of the player who was nearest when it was first seen, until somebody else has been nearer for a while. In a
// fight that is soon, as an enemy goes for the nearest (coop_target.c) and only in its own game do its blows land where they are
// seen; far from everyone it takes longer. A player whose world stands still, in a cutscene, has none. All games work that out alike from where the players are; should two disagree, the lower player number has it. An
// enemy made in play (out of a nest, summoned) belongs to the game that made it.
//
//   E <id> <name> <place> <turn: 3x3> <life> <ms> o <player> p <map place> [k <key>]     how one is, from the game that runs it
//   H <id> <damage> <player> <number>                                                    a copy of it was hurt
//
// <id> is only a name that its own game knows it by. A copy is this game's own enemy of that map place, or one made for it. Its
// own mind stays at work, so that it moves and strikes as the game would have it, but it is held to the place, the turn and the
// life it has in its own game, a moment late. A boss is fought in every game on its own and only its life is one.
#include "coop_foes.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#include "cfg.h"
#include "coop_clocks.h"
#include "coop_game.h"
#include "coop_load.h"
#include "coop_made.h"
#include "coop_math.h"
#include "coop_menus.h"
#include "coop_pins.h"
#include "coop_player.h"
#include "coop_solo.h"
#include "coop_target.h"
#include "coop_travelers.h"

enum { FOES = 256, SHARED = 96, COPIES = 96, MOMENTS = 12, OWNERS = 256, HITS = 64 };
#define LOOK_S 0.25
#define KEEP_M 60.0f       // an owner this near keeps it when nobody fights it
#define PASS_S 5.0         // farther off, it goes to whoever has been nearer for so long
#define FIGHT_M 25.0f      // with somebody this near it is a fight:
#define FIGHT_PASS_S 2.5   // it goes to whoever has been nearer for so long, a little after it has turned to them,
#define NEARER_M 2.0f      // by this much
#define HELD_PASS_S 0.7    // the owner's world stands still
#define SEND_M 130.0f      // to somebody else: beyond, no other game has it
#define FAR_M 50.0f        // beyond, a third of the lines will do
#define COPY_M 100.0f      // this near one is made for it
#define LEAVE_M 150.0f     // and this far it goes again
#define TARGET_M 60.0f
#define TWIN_M 25.0f
#define JUMP_M 5.0f
enum { MOVING_MS = 28, FAR_MS = 90, STILL_MS = 200 };

static double wall(void) { return (double)plat_now_ns() / 1e9; }
static float apart(const float a[3], const float b[3]) { return hypotf(hypotf(a[0] - b[0], a[1] - b[1]), a[2] - b[2]); }

// ---- bosses

// Every boss begins with one of these; what does and has one of the others in it is a part of one, or comes out of it.
static const char *const kBosses[] = {"Enemy_Army_Manager_", "Enemy_Assassin_Senior", "Enemy_Dragon_Darkness", "Enemy_Drake", "Enemy_DungeonBoss_", "Enemy_Ganondorf",
    "Enemy_Giant_", "Enemy_Golem_", "Enemy_Kohga_Golem", "Enemy_LikeLike_Tar", "Enemy_MiddleBoss_", "Enemy_Mogurudo_", "Enemy_PhantomGanon", "Enemy_Sandworm",
    "Enemy_Zonau_BlockMaster_", "Ganondorf_Miasma_Parturition", "MiasmaSwarm", "Npc_Goron_Yunbo_Sage_Puppet"};
static const char *const kParts[] = {"Bullet", "WeakPoint", "_Arm_", "_Attention", "_Tornado", "_Thorns", "_Chin", "_Rib", "_Baby_", "EventStarter"};
enum { ORDINARY, BOSS, BOSS_PART };
static int boss_kind(const char *name) {
    int family = 0;
    for (size_t i = 0; !family && i < sizeof kBosses / sizeof *kBosses; i++) family = !strncmp(name, kBosses[i], strlen(kBosses[i]));
    if (!family || !strncmp(name, "Enemy_Golem_Little", 18) || !strcmp(name, "Enemy_Army_Manager_007")) return ORDINARY;
    if (!strcmp(name, "Enemy_Dragon_Darkness_WeakPoint")) return BOSS;   // these are what the fight is about
    for (size_t i = 0; i < sizeof kParts / sizeof *kParts; i++) if (strstr(name, kParts[i])) return BOSS_PART;
    return BOSS;
}
int coop_boss_name(const char *name) {
    static int on = -1;
    if (on < 0) { const char *e = cfg_get("TOTK_COOP_BOSS_LOCAL"); on = !(e && *e == '0'); }
    return on && name && boss_kind(name) == BOSS;
}

// ---- who is where

static struct { int id, held; float p[3]; } here[COOP_PLAYERS + 1];   // on this game's map; its own player first, when there is one
static int here_n, own_here, unseen;      // unseen: somebody is on this map whose place is not known yet
static uint8_t present[COOP_PLAYERS];

static void players_look(void) {
    CoopTag tags[COOP_PLAYERS];
    int me = coop_self(), n = coop_player_tags(tags, COOP_PLAYERS);
    here_n = 0, unseen = 0;
    own_here = coop_actor_place(game_player_actor(), here[0].p);
    here[0].held = coop_world_held();
    if (own_here) here[here_n++].id = me;
    for (int id = 0; id < COOP_PLAYERS; id++) present[id] = id == me || (coop_player_seen(id) && coop_same_place(id));
    for (int i = 0; i < n; i++) {
        if (tags[i].id == me || tags[i].id < 0 || tags[i].id >= COOP_PLAYERS || !tags[i].same_map) continue;
        memcpy(here[here_n].p, tags[i].feet, 12), here[here_n].held = tags[i].held, here[here_n++].id = tags[i].id, present[tags[i].id] = 2;
    }
    for (int id = 0; id < COOP_PLAYERS; id++) unseen |= id != me && present[id] == 1;
}
static float from_player(int id, const float p[3]) {
    for (int i = 0; i < here_n; i++) if (here[i].id == id) return apart(here[i].p, p);
    return INFINITY;
}
static float from_others(const float p[3]) {
    float d = unseen ? 0 : INFINITY;
    for (int i = own_here; i < here_n; i++) d = fminf(d, apart(here[i].p, p));
    return d;
}

// ---- whose an enemy of the map is

typedef struct { uint64_t place; int who, next, was; double since, seen; } Owner;   // -1 nobody
static Owner owners[OWNERS];
static double now;   // this frame's, by the wall clock

static Owner *owner_entry(uint64_t place) {
    Owner *o = &owners[0];
    for (int i = 0; i < OWNERS; i++) {
        if (owners[i].place == place) { o = &owners[i]; break; }
        if (owners[i].seen < o->seen) o = &owners[i];
    }
    if (o->place != place) *o = (Owner){.place = place, .who = -1, .next = -1, .was = -1};
    o->seen = now;
    return o;
}
static void owner_now(Owner *o, int who) { o->was = o->who, o->who = who, o->next = -1; }

int coop_foe_owner(uint64_t place, const float p[3]) {
    Owner *o = owner_entry(place);
    int nearest = 0, held = -1;
    float d[COOP_PLAYERS + 1];
    for (int i = 0; i < here_n; i++) {
        d[i] = apart(here[i].p, p);
        if (here[i].id == o->who) held = i;
        float e = d[i] + here[i].held * KEEP_M, best = d[nearest] + here[nearest].held * KEEP_M;   // whose world stands still comes after the others near it
        if (e < best - 0.01f || (e <= best + 0.01f && here[i].id < here[nearest].id)) nearest = i;
    }
    if (held < 0 && o->who >= 0 && o->who < COOP_PLAYERS && present[o->who]) return o->who;   // here, only not seen yet
    if (unseen || !here_n) { o->next = -1; return held >= 0 ? o->who : -1; }
    if (held < 0) { owner_now(o, here[nearest].id), o->was = -1; return o->who; }
    int stands = here[held].held > here[nearest].held && d[nearest] <= KEEP_M, fight = d[nearest] <= FIGHT_M && d[held] > d[nearest] + NEARER_M;
    if (nearest == held || !(stands || fight || d[held] > KEEP_M)) o->next = -1;
    else if (o->next != here[nearest].id) o->next = here[nearest].id, o->since = now;
    else if (now - o->since >= (stands ? HELD_PASS_S : fight ? FIGHT_PASS_S : PASS_S)) {
        rt_log("foes: %016llx goes from player %d, %.0f m off, to player %d", (unsigned long long)place, o->who, d[held], o->next);
        owner_now(o, o->next);
    }
    return o->who;
}
// Another game says it runs that one. It may have passed it on a moment before or after this game did.
static void owner_said(uint64_t place, int by) {
    Owner *o = owner_entry(place);
    if (by == o->who || by == o->was) return;
    if (o->who < 0 || by == o->next || (o->who == coop_self() && by < o->who)) owner_now(o, by);
}

// ---- the look: every enemy in this world

static Foe foes[FOES];
static int foes_n;
const Foe *coop_foes_here(int *n) { *n = foes_n; return foes; }
static Foe *foe_of(uint64_t actor) { for (int i = 0; i < foes_n; i++) if (foes[i].actor == actor) return &foes[i]; return NULL; }

static int look_one(uint64_t actor, const char *name, void *ctx) {
    int *n = ctx;
    Foe *f = &foes[*n];
    if (strncmp(name, "Enemy_", 6) || coop_roaming_dragon(name) || coop_thing_state(actor) < 4 || coop_thing_state(actor) > 6 || !coop_actor_place(actor, f->pos)) return 0;
    f->actor = actor, f->record = coop_record_of(actor), f->place = f->record ? coop_record_place(f->record) : 0;
    f->made = f->place ? 0 : coop_made_enemy_key(actor);
    f->life = coop_life(actor), f->life_was = -1, f->copy = 0;
    memcpy(f->name, name, sizeof f->name);
    return ++*n == FOES;
}
static void look(double t) {
    static struct { uint64_t record; int life; } was[FOES];
    int was_n = foes_n, n = 0;
    for (int i = 0; i < was_n; i++) was[i].record = foes[i].record, was[i].life = foes[i].life;
    coop_actor_each(look_one, &n);
    foes_n = n;
    for (int i = 0; i < n; i++)
        for (int j = 0; j < was_n; j++) if (was[(i + j) % was_n].record == foes[i].record) { foes[i].life_was = was[(i + j) % was_n].life; break; }
    if (!own_here) { coop_target_off(); return; }
    coop_target_begin(here[0].p, t);
    for (int i = 0; i < n; i++) if (apart(here[0].p, foes[i].pos) < TARGET_M) coop_target_enemy(foes[i].actor, foes[i].name, foes[i].pos);
    coop_target_end();
}

// ---- this game's own, for the others

typedef struct { float p[3], turn[9]; int life; uint64_t ms; } How;
typedef struct { uint64_t actor, place, made; char name[48]; How how, said; int far, moved; } Shared;
static PlatMutex lock = PLAT_MUTEX_INIT;   // shared, told, hits
static Shared shared[SHARED];
static int shared_n, sender;

static int is_shared(const Foe *f) {
    if (f->copy || from_others(f->pos) > SEND_M || coop_solo_at(f->pos) >= 0) return 0;
    if (f->place) return coop_foe_owner(f->place, f->pos) == coop_self();
    return boss_kind(f->name) != BOSS_PART && !coop_made_by_boss(f->actor);   // a boss's parts are every game's own, as the boss is
}
int coop_foe_shared(uint64_t actor) {
    for (int i = 0; i < shared_n; i++) if (shared[i].actor == actor) return 1;
    return 0;
}
static void share(int looked) {
    static Shared next[SHARED];
    int n = 0;
    if (looked)
        for (int i = 0; i < foes_n && n < SHARED; i++) {
            const Foe *f = &foes[i];
            if (!is_shared(f)) continue;
            next[n] = (Shared){.actor = f->actor, .place = f->place, .made = f->made};
            memcpy(next[n].name, f->name, sizeof f->name);
            for (int j = 0; j < shared_n; j++) if (shared[j].actor == f->actor) { next[n] = shared[j]; break; }
            next[n].far = from_others(f->pos) > FAR_M;
            n++;
        }
    plat_mutex_lock(&lock);
    if (looked) memcpy(shared, next, sizeof next[0] * (size_t)n), shared_n = n;
    sender = coop_self();
    uint64_t ms = plat_now_ms();
    for (int i = 0; i < shared_n; i++) {
        How h = {.life = coop_life(shared[i].actor), .ms = ms};
        if (coop_actor_place(shared[i].actor, h.p) && coop_actor_turn(shared[i].actor, h.turn)) shared[i].how = h;
    }
    plat_mutex_unlock(&lock);
}
static int due(Shared *s, uint64_t ms) {
    float d = 0;
    if (!s->how.ms || s->how.ms == s->said.ms || ms - s->how.ms > 500 || sender < 0) return 0;   // the game stands still, loading
    if (!s->said.ms || s->how.life != s->said.life) return 1;
    for (int i = 0; i < 3; i++) d += fabsf(s->how.p[i] - s->said.p[i]);
    for (int i = 0; i < 9; i++) d += fabsf(s->how.turn[i] - s->said.turn[i]);
    int moved = d > 0.004f, wait = !moved ? STILL_MS : s->far ? FAR_MS : s->moved ? MOVING_MS : 0;
    if (s->how.ms - s->said.ms < (uint64_t)wait) return 0;
    s->moved = moved;
    return 1;
}
size_t coop_foes_lines(char *out, size_t cap) {
    size_t n = 0;
    uint64_t ms = plat_now_ms();
    plat_mutex_lock(&lock);
    for (int i = 0; i < shared_n && n + 320 < cap; i++) {
        Shared *s = &shared[i];
        const float *p = s->how.p, *t = s->how.turn;
        if (!due(s, ms)) continue;
        n += (size_t)snprintf(out + n, cap - n, "E %llx %s %.3f %.3f %.3f %.4f %.4f %.4f %.4f %.4f %.4f %.4f %.4f %.4f %d %llu o %d p %llx", (unsigned long long)s->actor, s->name,
                              p[0], p[1], p[2], t[0], t[1], t[2], t[3], t[4], t[5], t[6], t[7], t[8], s->how.life, (unsigned long long)s->how.ms, sender, (unsigned long long)s->place);
        n += (size_t)(s->made ? snprintf(out + n, cap - n, " k %llx\n", (unsigned long long)s->made) : snprintf(out + n, cap - n, "\n"));
        s->said = s->how;
    }
    plat_mutex_unlock(&lock);
    return n;
}

// ---- the others' enemies

typedef struct {
    uint64_t id, place, made;
    char name[48];
    CoopSpot at;
    int from, life, fresh, serial;   // serial: another one is in this row now
    double sent, came;
} Told;
typedef struct { double t; CoopSpot at; } Moment;
typedef struct {
    int serial;
    CoopRef it;
    CoopHold hold;
    uint64_t record;                 // of the one asked for, until it is there
    double asked, near, hurt;        // near: since when this player is
    int ours, life, fell;            // ours: made for it; life: as last written or seen, -1 not yet
    Moment pose[MOMENTS];
    int n, last;
} Copy;
static Told told[COPIES];
static Copy copies[COPIES];
static struct { uint64_t id; int damage; } hits[HITS];
static int hits_n;

static void enemy_line(const char *line) {
    Told e = {.life = -1};
    unsigned long long id, ms = 0, place = 0, key = 0;
    float turn[9];
    if (sscanf(line, "E %llx %47s %f %f %f %f %f %f %f %f %f %f %f %f %d %llu", &id, e.name, &e.at.p[0], &e.at.p[1], &e.at.p[2], &turn[0], &turn[1], &turn[2], &turn[3], &turn[4], &turn[5],
               &turn[6], &turn[7], &turn[8], &e.life, &ms) != 16 || !id || strncmp(e.name, "Enemy_", 6) || !quat_from_matrix(turn, e.at.q)) return;
    if (!isfinite(e.at.p[0] + e.at.p[1] + e.at.p[2]) || e.life > COOP_LIFE_MOST) return;
    const char *more = strstr(line, " o ");
    if (more) sscanf(more, " o %d p %llx k %llx", &e.from, &place, &key);
    if (e.from == coop_self() || e.from < 0 || e.from >= COOP_PLAYERS || (!place && boss_kind(e.name) == BOSS_PART)) return;
    e.id = id, e.place = place, e.made = key, e.sent = (double)ms / 1000, e.came = wall(), e.fresh = 1;
    int row = 0;
    plat_mutex_lock(&lock);
    for (int i = 0; i < COPIES; i++) {
        if (told[i].id == id && told[i].from == e.from && !strcmp(told[i].name, e.name)) { row = i; break; }
        if (told[i].came < told[row].came) row = i;
    }
    e.serial = told[row].serial + (told[row].id != id || told[row].from != e.from || strcmp(told[row].name, e.name));
    told[row] = e;
    plat_mutex_unlock(&lock);
}
void coop_foes_line(const char *line) {
    unsigned long long id;
    int damage, owner = -1;
    if (*line == 'E') { enemy_line(line); return; }
    if (sscanf(line, "H %llx %d %d", &id, &damage, &owner) < 2 || damage <= 0 || damage > COOP_LIFE_MOST || (owner >= 0 && owner != coop_self())) return;
    plat_mutex_lock(&lock);
    if (hits_n < HITS) hits[hits_n].id = id, hits[hits_n++].damage = damage;
    plat_mutex_unlock(&lock);
}
void coop_foes_left(void) {
    plat_mutex_lock(&lock);
    for (int i = 0; i < COPIES; i++) told[i] = (Told){.serial = told[i].serial + 1};
    hits_n = 0;
    plat_mutex_unlock(&lock);
}
static void hits_take(void) {
    __typeof__(hits) got;
    plat_mutex_lock(&lock);
    int n = hits_n;
    memcpy(got, hits, sizeof hits), hits_n = 0;
    plat_mutex_unlock(&lock);
    for (int i = 0; i < n; i++) {   // one that has gone to another game since is a copy now, and so passes the blow on
        Foe *f = foe_of(got[i].id);
        int life = f && coop_thing_live(f->actor) && coop_record_of(f->actor) == f->record ? coop_life(f->actor) : -1;
        if (life <= 0) continue;
        int left = life > got[i].damage ? life - got[i].damage : 0;
        coop_life_set(f->actor, left);
        rt_log("foes: %s was hurt in another game: %d -> %d", f->name, life, left);
    }
}

// Where it was at that moment of theirs.
static void pose_at(const Copy *k, double t, CoopSpot *s) {
    const Moment *b = &k->pose[k->last], *a = b;
    for (int i = 1; i < k->n && a->t > t; i++) b = a, a = &k->pose[(k->last + MOMENTS - i) % MOMENTS];
    float u = b->t > a->t ? (float)fmax(0, fmin(1, (t - a->t) / (b->t - a->t))) : 1;
    if (apart(a->at.p, b->at.p) > JUMP_M) u = 1;
    for (int i = 0; i < 3; i++) s->p[i] = a->at.p[i] + u * (b->at.p[i] - a->at.p[i]);
    quat_mix(a->at.q, b->at.q, u, s->q);
}
static void pose_add(Copy *k, const Told *o) {
    const Moment *newest = &k->pose[k->last];
    if (k->n && (o->sent <= newest->t || o->sent - newest->t > 2)) k->n = 0;
    k->last = (k->last + 1) % MOMENTS, k->pose[k->last] = (Moment){o->sent, o->at};
    if (k->n < MOMENTS) k->n++;
}
static void let_go(Cpu *c, Copy *k, const char *name, const char *why) {   // one made for it goes, the map's own is itself again
    uint64_t a = coop_ref(&k->it);
    if (a && k->ours) coop_thing_remove(c, a);
    if (a) rt_log("foes: the copy of %s %s: %s", name, k->ours ? "is taken away" : "is its own again", why);
    k->it = (CoopRef){0}, k->hold = (CoopHold){0}, k->ours = 0, k->record = 0, k->near = 0, k->fell = 0, k->life = -1;
}
static void bind(Copy *k, const Told *o, Foe *f, int ours) {
    coop_ref_set(&k->it, f->actor);
    k->hold = (CoopHold){0}, k->ours = ours, k->record = 0, k->fell = 0, k->life = -1, f->copy = 1;
    rt_log("foes: player %d's %s is %s here (%.1f m off)", o->from, o->name, ours ? "one made for it" : o->place ? "the map's own" : "one of ours", apart(f->pos, o->at.p));
}
// Its twin in this game; -1: none, and none is to be made. What two games have both made is one, that of the lower number.
static Foe *twin(const Told *o, int *make) {
    Foe *best = NULL;
    float far = strstr(o->name, "_Zonau_") ? 3 : TWIN_M;   // of many loose pieces, which stay behind
    int yields = o->from < coop_self();
    *make = 0;
    for (int i = 0; i < foes_n; i++) {
        Foe *f = &foes[i];
        if (f->copy || strcmp(f->name, o->name)) continue;
        if (o->place) { if (f->place == o->place) return f; continue; }
        if (f->place) continue;
        if (o->made && f->made == o->made) return yields ? f : NULL;
        if (f->made || !yields) continue;
        float d = apart(f->pos, o->at.p);
        if (d < far) far = d, best = f;
    }
    *make = !o->place;   // one of the map loads by itself, unless it is beaten here
    return best;
}
static void copy_find(Cpu *c, Copy *k, const Told *o, int looked) {
    float d = own_here ? apart(here[0].p, o->at.p) : INFINITY;
    int make = 0;
    if (d > COPY_M) { k->near = 0; return; }
    if (!k->near) k->near = now;
    if (k->record) {   // asked for: it comes under this record
        for (int i = 0; looked && i < foes_n; i++) if (foes[i].record == k->record) { bind(k, o, &foes[i], 1); return; }
        if (now - k->asked > 5) k->record = 0;
        return;
    }
    if (!looked || !o->life) return;
    Foe *f = twin(o, &make);
    if (f) bind(k, o, f, 0);
    else if (make && now - k->near > 2) k->record = coop_thing_make(c, o->name, &o->at), k->asked = now;   // this world may still be loading its own
}
static void copy_life(Copy *k, const Told *o, uint64_t a) {
    static unsigned number;
    int life = coop_life(a);
    if (life < 0) return;
    if (k->life >= 0 && life < k->life) {
        char line[96];
        snprintf(line, sizeof line, "H %llx %d %d %u\n", (unsigned long long)o->id, k->life - life, o->from, ++number);
        coop_say(line);
        k->hurt = now;
    }
    if (o->life >= 0 && life != o->life && (o->life < life || now - k->hurt > 1)) coop_life_set(a, life = o->life);   // more only when no blow is on its way
    k->life = life;
    if (!life && !k->fell) k->fell = 1, coop_progress_copy_defeated(o->name);
}
static void copy_run(Cpu *c, Copy *k, const Told *o, int looked) {
    if (k->serial != o->serial) {
        let_go(c, k, "another player's enemy", "not heard of any more");
        *k = (Copy){.serial = o->serial, .life = -1};
    }
    if (!o->id) return;
    if (o->fresh) coop_clock_sent(o->from, o->sent, o->came), pose_add(k, o);
    if (o->fresh && o->place) owner_said(o->place, o->from);
    uint64_t a = coop_ref(&k->it);
    if (!a && k->it.actor) let_go(c, k, o->name, "gone");
    if (o->place && coop_foe_owner(o->place, o->at.p) == coop_self()) { if (a) let_go(c, k, o->name, "this game runs it now"); return; }
    if (coop_solo_at(o->at.p) >= 0) { if (a) let_go(c, k, o->name, "in a place each has for himself"); return; }
    double silent = now - o->came;
    if (!a) { if (silent < 1) copy_find(c, k, o, looked); return; }
    if (k->ours && own_here && apart(here[0].p, o->at.p) > LEAVE_M) { let_go(c, k, o->name, "far away"); return; }
    if (k->ours && silent > (from_player(o->from, o->at.p) < KEEP_M - 10 ? 4 : 30)) { let_go(c, k, o->name, "its game has it no more"); return; }
    if (silent > 3) return;
    copy_life(k, o, a);
    if (!k->life || coop_boss_name(o->name) || !k->n) return;
    CoopSpot s;
    float turn[9];
    pose_at(k, coop_clock_shown(o->from, now), &s);
    quat_to_matrix(s.q, turn);
    coop_pin(a, s.p, turn);
    coop_body_hold(&k->hold, coop_body(a), &s, 0);   // so that a blow finds it where it is seen
    coop_actor_write(a, s.p, turn);
}

uint64_t coop_foe_copy(uint64_t id) {
    for (int i = 0; i < COPIES; i++) if (copies[i].it.actor && told[i].id == id) return coop_ref(&copies[i].it);
    return 0;
}
int coop_foe_from(uint64_t id) {
    for (int i = 0; i < COPIES; i++) if (told[i].id == id) return told[i].from;
    return -1;
}

// One of the map that its owner stands near and says nothing of: it may be beaten there since long. Asked once a minute.
static void ask_after(void) {
    static struct { uint64_t place; double since, seen, asked; } quiet[32];
    for (int i = 0; i < foes_n; i++) {
        const Foe *f = &foes[i];
        if (!f->place || f->copy || !f->life || !own_here || apart(here[0].p, f->pos) > COPY_M || coop_beaten(f->place)) continue;
        int who = coop_foe_owner(f->place, f->pos), k = 0;
        if (who < 0 || who == coop_self() || from_player(who, f->pos) > KEEP_M - 10) continue;
        for (int j = 0; j < 32; j++) {
            if (quiet[j].place == f->place) { k = j; break; }
            if (quiet[j].seen < quiet[k].seen) k = j;
        }
        if (quiet[k].place != f->place) quiet[k].place = f->place, quiet[k].asked = 0, quiet[k].seen = 0;
        if (now - quiet[k].seen > 1) quiet[k].since = now;
        quiet[k].seen = now;
        if (now - quiet[k].since < 3 || (quiet[k].asked && now - quiet[k].asked < 60)) continue;
        quiet[k].asked = now;
        coop_beaten_ask(f->place, f->pos);
    }
}

void coop_foes_tick(Cpu *c, double t) {
    static Told news[COPIES];
    static double look_at;
    now = wall();
    int looked = now >= look_at || look_at - now > 1;
    if (looked) look_at = now + LOOK_S;
    players_look();
    plat_mutex_lock(&lock);
    memcpy(news, told, sizeof told);
    for (int i = 0; i < COPIES; i++) told[i].fresh = 0;
    plat_mutex_unlock(&lock);
    if (looked) look(t);
    for (int i = 0; looked && i < COPIES; i++) {   // which of them are copies, before anything asks
        uint64_t a = coop_ref(&copies[i].it);
        for (int j = 0; j < foes_n && (a || copies[i].record); j++) if (foes[j].actor == a || (foes[j].record && foes[j].record == copies[i].record)) foes[j].copy = 1;
    }
    hits_take();
    for (int i = 0; i < COPIES; i++) copy_run(c, &copies[i], &news[i], looked);
    share(looked);
    coop_thrown_tick(c, now, looked);
    if (looked) coop_beaten_tick(c);
    if (looked && here_n > own_here) ask_after();
}
