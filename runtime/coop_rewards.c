// Quest rewards for every player.
//
// The session shares every quest's step, so a quest one player finishes is finished in every game, but only that player's
// game ran the event that hands out the reward. The game has no list of rewards: each event gives its own, sometimes
// depending on what the player has or chose. So the game that finishes a quest notes what the event gives, and tells the others:
//   q <quest> <source> <kind> <name> <count> <record>
// source: e what the event gave; t the fixed rewards of the list in coop_lists.h, for a quest finished without an event
//   or before co-op; a an armour piece from an event that finished no quest (quest 0)
// kind: i item, r rupees, p stable points, - it gave nothing
// record: whose game noted it (a random number per profile; 0 for the list)
//
// The others pay a line once, between their own events, and only when that quest is finished in their world. Not paid:
//   - a quest this player finished themselves, also when their event found it finished already, but still gave its reward;
//   - a second record of a quest: two players may have finished it apart, one for rupees and one for a weapon;
//   - what the shared progress brings by itself (blessings, seeds, vessels, story items, stable points);
//   - an ability, story item or piece of gear this player has.
// When the pouch is full, or the quest is not finished here yet, the line waits. A payment is kept only by the game's save, so it
// is written down when the game saves, and is paid again when a save is loaded before that.
//
// The ledger, <profile>/coop-quest-rewards.txt, only grows:
//   me <record>            this profile          world <id>     the server world the lines below belong to
//   own <quest>            finished here         other <quest>  finished by another player
//   rec <quest> <source> <kind> <name> <count> <record>         a line known here
//   paid|skip <quest> <source> <kind> <name> <record>           and what became of it
// Rewards belong to one world. When a server names another one, only `me` and `own` stay.
#include "coop_rewards.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "coop_game.h"
#include "coop_known.h"
#include "cpu.h"
#include "host.h"
#include "platform/platform.h"

enum { LINES = 2048, QUESTS = 512, GIVEN = 64, ENDED = 16, LINE_TEXT = 96,
       PAY_GAP_MS = 1500, UNREADABLE_MS = 3000, NOT_FINISHED_MS = 10000, FULL_MS = 30000, LOADED_MS = 5000 };
typedef enum { OPEN, PAID, SKIPPED, NO_ROOM, NOT_FINISHED, UNREADABLE } State;   // the last three: open, and why it waits

typedef struct {
    uint32_t quest, record;
    char source, kind, name[48];
    int n;
    State state;
    int unsaved;                // paid, but the game has not saved since: these are its counts of saves and loads then
    uint32_t saves, loads;
    uint64_t again_at;
} Line;

static PlatMutex lock = PLAT_MUTEX_INIT;   // everything below
static struct {
    int on, server;
    char path[1024];
    uint32_t me, world;
    Line line[LINES];
    int nlines, nunsaved;
    uint32_t own[QUESTS], other[QUESTS];
    int nown, nother;
    uint64_t pay_at, look_at;   // no payment before; no line is due before
    // the event the game plays now, what it gave and which quests it ended (took 0: that one was finished already)
    uint64_t event;
    int32_t points_before;
    struct { char kind, name[48]; int n, category, own_only; } given[GIVEN];
    struct { uint32_t quest; int took; } ended[ENDED];
    int ngiven, nended;
    char out[8192];
    size_t nout;
    int join;                   // the others need to hear everything:
    char *all;                  // that, sent piece by piece
    size_t nall, all_sent;
} R;

static int in(const uint32_t *set, int n, uint32_t quest) {
    while (n--) if (set[n] == quest) return 1;
    return 0;
}
static int put_in(uint32_t *set, int *n, uint32_t quest) {   // 1: it is new
    if (*n == QUESTS || in(set, *n, quest)) return 0;
    set[(*n)++] = quest;
    return 1;
}

static Line *find(uint32_t quest, char source, uint32_t record, char kind, const char *name) {
    for (Line *l = R.line; l < R.line + R.nlines; l++)
        if (l->quest == quest && l->record == record && l->source == source && l->kind == kind && !strcmp(l->name, name)) return l;
    return NULL;
}
static Line *add(uint32_t quest, char source, uint32_t record, char kind, const char *name, int n) {   // NULL: known, or no room
    if (R.nlines == LINES || find(quest, source, record, kind, name)) return NULL;
    Line *l = &R.line[R.nlines++];
    *l = (Line){.quest = quest, .source = source, .record = record, .kind = kind, .n = n};
    snprintf(l->name, sizeof l->name, "%s", name);
    R.look_at = 0;
    return l;
}
static int text_of(char *out, size_t cap, const char *before, const Line *l) {
    return snprintf(out, cap, "%s %08x %c %c %s %d %08x\n", before, l->quest, l->source, l->kind, l->name, l->n, l->record);
}

// ---- the ledger
__attribute__((format(printf, 1, 2))) static void write_down(const char *fmt, ...) {
    FILE *f = R.path[0] ? fopen(R.path, "a") : NULL;
    if (!f) return;
    va_list args;
    va_start(args, fmt);
    vfprintf(f, fmt, args);
    va_end(args);
    fclose(f);
}
static void write_known(const Line *l) {
    char text[LINE_TEXT + 32];
    text_of(text, sizeof text, "rec", l);
    write_down("%s", text);
}
static void write_state(const Line *l) {
    write_down("%s %08x %c %c %s %08x\n", l->state == PAID ? "paid" : "skip", l->quest, l->source, l->kind, l->name, l->record);
}

static void read_ledger(void) {
    FILE *f = fopen(R.path, "r");
    char text[256], what[8], source, kind, name[48];
    while (f && fgets(text, sizeof text, f)) {
        unsigned id = 0, record = 0;
        int n = 0, at = 0;
        if (sscanf(text, "%7s %x %n", what, &id, &at) != 2) continue;
        if (!strcmp(what, "me")) R.me = id;
        else if (!strcmp(what, "world")) R.world = id;
        else if (!strcmp(what, "own")) put_in(R.own, &R.nown, id);
        else if (!strcmp(what, "other")) put_in(R.other, &R.nother, id);
        else if (!strcmp(what, "rec")) {   // the oldest ledgers have no record number
            if (sscanf(text + at, "%c %c %47s %d %x", &source, &kind, name, &n, &record) >= 4) add(id, source, record, kind, name, n);
        } else if (sscanf(text + at, "%c %c %47s %x", &source, &kind, name, &record) >= 3) {
            Line *l = find(id, source, record, kind, name);
            if (l) l->state = !strcmp(what, "paid") ? PAID : SKIPPED;
        }
    }
    if (f) fclose(f);
    for (Line *l = R.line; l < R.line + R.nlines; l++)
        if (l->state == OPEN && l->source != 't' && l->record == R.me) l->state = SKIPPED;   // what this player's own events gave
}

void coop_rewards_start(int on) {
    plat_mutex_lock(&lock);
    R.on = on;
    if (on) {
        snprintf(R.path, sizeof R.path, "%s/coop-quest-rewards.txt", rt_config()->profile);
        read_ledger();
        if (!R.me) {
            if (!plat_random(&R.me, sizeof R.me)) R.me = (uint32_t)(plat_now_ms() * 2654435761u);
            R.me |= !R.me;
            write_down("me %08x\n", R.me);
        }
        int open = 0;
        for (int i = 0; i < R.nlines; i++) open += R.line[i].state == OPEN && R.line[i].kind != '-';
        rt_log("coop: rewards: record %08x, world %08x: %d lines (%d open), %d quests finished here, %d by others", R.me, R.world,
               R.nlines, open, R.nown, R.nother);
    }
    plat_mutex_unlock(&lock);
}

uint32_t coop_rewards_world_id(void) { return R.world; }

void coop_rewards_world(uint32_t id) {
    if (!R.on || !id) return;
    plat_mutex_lock(&lock);
    R.server = 1;
    int other = id != R.world, dropped = R.nlines, ok = 1;
    if (other) {
        R.world = id, R.nlines = R.nother = R.nunsaved = 0;
        free(R.all), R.all = NULL;
        char next[1040];
        snprintf(next, sizeof next, "%s.new", R.path);
        FILE *f = fopen(next, "w");
        if (f) {
            fprintf(f, "me %08x\nworld %08x\n", R.me, id);
            for (int i = 0; i < R.nown; i++) fprintf(f, "own %08x\n", R.own[i]);
            ok = !ferror(f);
        }
        ok = f && !fclose(f) && ok && plat_file_replace(next, R.path);
    }
    plat_mutex_unlock(&lock);
    if (other) rt_log("coop: rewards: the server's world is now %08x: %d lines of another world left out%s", id, dropped,
                      ok ? "" : "; the ledger could not be written");
}

// ---- which rewards are the quests' own
static int starts(const char *s, const char *with) { return !strncmp(s, with, strlen(with)); }

static const char *shared_already(char kind, const char *name) {   // how, NULL: it is not
    static const char *const by_flag[] = {"Obj_DungeonClearSeal", "Obj_KorokNuts", "CaveMasterMedal", "Obj_SageWill"};
    if (kind == 'p') return coop_progress_shared_flag(game_flag_hash(name)) ? "the session shares the points" : NULL;
    if (kind != 'i') return NULL;
    if (starts(name, "Obj_HeartUtuwa") || starts(name, "Obj_StaminaUtuwa")) return "every player buys their own vessels";
    for (int i = 0; i < 4; i++)
        if (!strcmp(name, by_flag[i])) return "the session shares it";
    return NULL;
}
static const char *not_sent(char kind, const char *name) {
    const char *why = shared_already(kind, name);
    return why ? why : kind == 'i' && coop_progress_has_item(name) == 1 ? "the session shares story items" : NULL;
}

// ---- the game that earns them
static uint64_t event_now(void) {   // [[main+0x3ada558] + 0x58]
    uint64_t p = 0;
    return plat_mem_read(0x7003ada558ull, &p, 8) && p && plat_mem_read(p + 0x58, &p, 8) ? p : 0;
}
int coop_rewards_event_running(void) { return event_now() != 0; }

static void tell(uint32_t quest, char source, char kind, const char *name, int n) {
    Line *l = add(quest, source, source == 't' ? 0 : R.me, kind, name, n);
    if (!l) return;
    l->state = SKIPPED;   // this player has it
    write_known(l);
    char text[LINE_TEXT + 32];
    int len = text_of(text, sizeof text, "q", l);
    if (R.nout + (size_t)len > sizeof R.out) {   // the others get it at the next join
        rt_log("coop: rewards: no room to send %s", name);
        return;
    }
    memcpy(R.out + R.nout, text, (size_t)len), R.nout += (size_t)len;
}

static int tell_unless_shared(uint32_t quest, char source, char kind, const char *name, int n) {
    const char *why = not_sent(kind, name);
    rt_log("coop: rewards: quest %08x gave %s x%d here: %s", quest, name, n, why ? why : "to the others");
    if (!why) tell(quest, source, kind, name, n);
    return !why;
}

static void finished(uint32_t quest) {
    if (put_in(R.own, &R.nown, quest)) write_down("own %08x\n", quest);
}

static void finished_without_event(uint32_t quest) {
    int told = 0;
    finished(quest);
    for (size_t i = 0; i < sizeof kQuestRewards / sizeof *kQuestRewards; i++)
        if (kQuestRewards[i].quest == quest)
            told += tell_unless_shared(quest, 't', kQuestRewards[i].kind, kQuestRewards[i].name, kQuestRewards[i].n);
    if (!told) tell(quest, 't', '-', "-", 0);
}

static void tell_given(uint32_t quest) {   // all that the event gave, each thing once with its count
    int told = 0;
    int32_t points = 0;
    for (int i = 0; i < R.ngiven; i++) {
        if (R.given[i].own_only || !R.given[i].n) continue;
        for (int k = i + 1; k < R.ngiven; k++)
            if (!R.given[k].own_only && R.given[k].kind == R.given[i].kind && !strcmp(R.given[k].name, R.given[i].name))
                R.given[i].n += R.given[k].n, R.given[k].n = 0;
        told += tell_unless_shared(quest, 'e', R.given[i].kind, R.given[i].name, R.given[i].n);
    }
    if (game_int_get(game_flag_hash("HorseInnMemberPoint"), &points) && points > R.points_before)
        told += tell_unless_shared(quest, 'e', 'p', "HorseInnMemberPoint", points - R.points_before);
    if (!told) tell(quest, 'e', '-', "-", 0);
}

// Under the lock, before anything about events is used: settles the event that ended since.
static void follow_event(void) {
    uint64_t now = event_now();
    if (now == R.event) return;
    int told = 0;
    for (int i = 0; i < R.nended; i++) {
        // Refused, and nothing given: an old quest was only passed by. Refused, but it gave something: this player handed the
        // quest in while another was doing the same.
        if (!R.ended[i].took && !R.ngiven) continue;
        finished(R.ended[i].quest);
        if (told++) tell(R.ended[i].quest, 'e', '-', "-", 0);   // one event, two quests: its gifts count once
        else tell_given(R.ended[i].quest);
    }
    for (int i = 0; i < R.ngiven && !told; i++)
        if (R.given[i].category == 4 && !R.given[i].own_only) tell_unless_shared(0, 'a', 'i', R.given[i].name, 1);
    R.event = now, R.ngiven = R.nended = 0, R.points_before = 0;
    if (now) game_int_get(game_flag_hash("HorseInnMemberPoint"), &R.points_before);
}

static void gave(char kind, const char *name, int n, int category, int own_only) {
    if (!R.on || n < 1) return;
    plat_mutex_lock(&lock);
    follow_event();
    if (R.event && R.ngiven < GIVEN) {
        int i = R.ngiven++;
        R.given[i].kind = kind, R.given[i].n = n, R.given[i].category = category, R.given[i].own_only = own_only;
        snprintf(R.given[i].name, sizeof R.given[i].name, "%s", name);
    }
    plat_mutex_unlock(&lock);
}
void coop_rewards_pouch_add(const char *item, int n, int category, int own_only) { gave('i', item, n, category, own_only); }
void coop_rewards_rupee_add(int n) { gave('r', "rupee", n, 0, 0); }

static void event_ends(uint32_t quest, int took) {
    int i = 0;
    while (i < R.nended && R.ended[i].quest != quest) i++;
    if (i == ENDED) return;
    if (i == R.nended) R.ended[R.nended++].quest = quest, R.ended[i].took = 0;
    R.ended[i].took |= took;
}

void coop_rewards_step(uint32_t quest, uint32_t step, int in_event, int took) {
    if (!R.on || step != COMPLETE_STEP) return;
    plat_mutex_lock(&lock);
    follow_event();
    if (in_event && R.event) event_ends(quest, took);
    else if (took) finished_without_event(quest);
    plat_mutex_unlock(&lock);
}

void coop_rewards_attempt(uint32_t quest) {
    if (!R.on) return;
    plat_mutex_lock(&lock);
    follow_event();
    if (R.event) event_ends(quest, 0);
    plat_mutex_unlock(&lock);
}

// ---- lines
void coop_rewards_other(uint32_t quest) {
    if (!R.on) return;
    plat_mutex_lock(&lock);
    if (!in(R.own, R.nown, quest) && put_in(R.other, &R.nother, quest)) write_down("other %08x\n", quest);
    R.look_at = 0;   // its reward may have been waiting for this
    plat_mutex_unlock(&lock);
}

void coop_rewards_line(const char *line) {
    unsigned quest, record = 0;
    char source, kind, name[48];
    int n;
    if (!R.on || sscanf(line, "q %x %c %c %47s %d %x", &quest, &source, &kind, name, &n, &record) < 5 || !strchr("eta", source)) return;
    plat_mutex_lock(&lock);
    Line *l = add(quest, source, source == 't' ? 0 : record, kind, name, n);
    if (l) write_known(l);
    plat_mutex_unlock(&lock);
}

void coop_rewards_connected(void) {
    plat_mutex_lock(&lock);
    R.join = 1, R.server = 0;
    plat_mutex_unlock(&lock);
}

int coop_rewards_wants_all(void) { return R.on && R.join; }

// To a host: every line known here, since nobody else keeps an absent player's. To a server, which does: this profile's own. And
// for the quests finished in this world without any record, the list's.
static void write_all(const uint32_t *done, int ndone) {
    const size_t listed = sizeof kQuestRewards / sizeof *kQuestRewards, cap = ((size_t)R.nlines + listed + 1) * (LINE_TEXT + 32);
    if (!(R.all = malloc(cap))) return;
    R.join = 0, R.nall = R.all_sent = 0;
    for (const Line *l = R.line; l < R.line + R.nlines; l++)
        if ((l->kind == '-' || !not_sent(l->kind, l->name)) && (!R.server || (l->source != 't' && l->record == R.me)))
            R.nall += (size_t)text_of(R.all + R.nall, cap - R.nall, "q", l);
    for (size_t i = 0; i < listed; i++) {
        uint32_t quest = kQuestRewards[i].quest;
        int known = !in(done, ndone, quest) || not_sent(kQuestRewards[i].kind, kQuestRewards[i].name);
        for (int k = 0; k < R.nlines && !known; k++) known = R.line[k].quest == quest;
        if (!known)
            R.nall += (size_t)snprintf(R.all + R.nall, cap - R.nall, "q %08x t %c %s %d 00000000\n", quest, kQuestRewards[i].kind,
                                       kQuestRewards[i].name, kQuestRewards[i].n);
    }
    rt_log("coop: rewards: joined: %zu bytes of rewards for the others", R.nall);
}

size_t coop_rewards_lines(char *out, size_t cap, int ready, const uint32_t *done, int ndone) {
    size_t n = 0;
    if (!R.on) return 0;
    plat_mutex_lock(&lock);
    if (R.join && ready && !R.all) write_all(done, ndone);
    if (R.all) {
        size_t left = R.nall - R.all_sent;
        n = left < cap ? left : cap - 1;
        while (n < left && n && R.all[R.all_sent + n - 1] != '\n') n--;
        memcpy(out, R.all + R.all_sent, n);
        R.all_sent += n;
        if (R.all_sent == R.nall) free(R.all), R.all = NULL;
    }
    if (R.nout && n + R.nout < cap) memcpy(out + n, R.out, R.nout), n += R.nout, R.nout = 0;
    plat_mutex_unlock(&lock);
    return n;
}

// ---- the pouch
int coop_rewards_pouch_room(Cpu *c, const char *item, int n) {   // main+0x20ae25c(pouch manager, &name, count, 0, 0)
    uint64_t pouch = 0;
    if (!plat_mem_read(0x70039601e8ull, &pouch, 8) || !pouch || !plat_mem_read(pouch, &pouch, 8) || !pouch) return 0;
    coop_unbundle(&item, &n);   // a bundle is given as what is in it
    return (int)rt_call(c, 0x70020ae25cull, 5, pouch, (uint64_t)(uintptr_t)&item, (uint64_t)(uint32_t)n, (uint64_t)0, (uint64_t)0) & 1;
}

void coop_rewards_rupees(Cpu *c, int n) { rt_call(c, 0x70021960a0ull, 1, (uint64_t)(int64_t)n); }

static uint32_t had_flag(const char *item) {   // the game sets it with the first one, and keeps it when that is sold or upgraded
    char name[96];
    snprintf(name, sizeof name, "IsGet.%s", item);
    return game_flag_hash(name);
}
int coop_rewards_had(const char *item) {
    int had = game_flag_get(had_flag(item));
    if (had || !starts(item, "Armor_")) return had < 0 ? -1 : had != 0;
    char worn[64];
    uint32_t names = game_flag_hash("Pouch.Armor.Content.Name");
    for (int i = 0; i < 512 && game_str_array_get(names, i, worn); i++)
        if (!strcmp(worn, item)) return 1;
    return 0;
}
void coop_rewards_mark_had(const char *item) { game_flag_set(had_flag(item), 1); }

// ---- paying
// Whether and how a line is paid now. own, other: who finished its quest; paid: another record of it was paid here.
static State pay(Cpu *c, const Line *l, int own, int other, int paid) {
    if (l->kind == '-') return SKIPPED;
    if (l->source != 'a') {
        int here = coop_progress_quest_state(l->quest);
        if (here == -1) return UNREADABLE;
        if (!here && !own) return NOT_FINISHED;
        if (own || (here == 1 && !other)) return SKIPPED;
    }
    if (paid || shared_already(l->kind, l->name)) return SKIPPED;
    if (l->kind == 'r') coop_rewards_rupees(c, l->n);
    else if (l->kind == 'p') {
        int32_t points;
        uint32_t flag = game_flag_hash(l->name);
        if (!game_int_get(flag, &points)) return UNREADABLE;
        game_int_set(flag, points + l->n);
    } else if (l->kind == 'i') {
        int gear = starts(l->name, "Armor_") || starts(l->name, "GameRomHorse");
        int story = coop_progress_has_item(l->name), had = gear ? coop_rewards_had(l->name) : 0;
        if (story < 0 || had < 0) return UNREADABLE;
        if (story || had) return SKIPPED;
        if (!coop_rewards_pouch_room(c, l->name, l->n)) return NO_ROOM;
        coop_progress_give(c, l->name, l->n);
        if (gear) coop_rewards_mark_had(l->name);
    } else return SKIPPED;
    return PAID;
}

static void follow_saves(uint64_t now) {
    uint32_t saves = fs_save_commit_count(), loads = fs_save_load_count();
    for (Line *l = R.line; R.nunsaved && l < R.line + R.nlines; l++) {
        if (!l->unsaved || (saves == l->saves && loads == l->loads)) continue;
        l->unsaved = 0, R.nunsaved--;
        if (saves != l->saves) write_state(l);
        else {
            l->state = OPEN, l->again_at = now + LOADED_MS, R.look_at = 0;
            rt_log("coop: rewards: %s x%d went with the save that was loaded: paid again", l->name, l->n);
        }
    }
}

static Line *next_due(uint64_t now) {
    if (now < R.look_at) return NULL;
    uint64_t soonest = UINT64_MAX;
    for (Line *l = R.line; l < R.line + R.nlines; l++) {
        if (l->state == PAID || l->state == SKIPPED) continue;
        if (l->again_at <= now) return l;
        if (l->again_at < soonest) soonest = l->again_at;
    }
    R.look_at = soonest;
    return NULL;
}

void coop_rewards_tick(Cpu *c, int ready) {
    if (!R.on) return;
    uint64_t now = plat_now_ms();
    plat_mutex_lock(&lock);
    follow_saves(now);
    follow_event();
    int quiet = ready && !R.event;   // never during an event: it may be about to give this player the same
    int may_pay = quiet && now >= R.pay_at;
    plat_mutex_unlock(&lock);
    if (!quiet) return;
    int gave_prize = coop_prizes_tick(c);   // these have their own pace
    plat_mutex_lock(&lock);
    if (gave_prize) R.pay_at = now + PAY_GAP_MS;
    Line *due = may_pay && !gave_prize ? next_due(now) : NULL, l;
    int own = 0, other = 0, paid = 0;
    if (due) {
        l = *due;
        own = in(R.own, R.nown, l.quest), other = in(R.other, R.nother, l.quest);
        for (const Line *o = R.line; l.source != 'a' && o < R.line + R.nlines; o++)
            paid |= o->quest == l.quest && o->state == PAID && (o->source != l.source || o->record != l.record);
    }
    plat_mutex_unlock(&lock);
    if (!due) return;
    State state = pay(c, &l, own, other, paid);   // calls the game, and the shared progress with its own lock
    plat_mutex_lock(&lock);
    due = find(l.quest, l.source, l.record, l.kind, l.name);   // the lines may have changed meanwhile
    if (due) {
        if (state != due->state)
            rt_log("coop: rewards: quest %08x, %s x%d: %s", l.quest, l.name, l.n,
                   state == PAID ? "paid here" : state == SKIPPED ? "not needed here" : state == NO_ROOM ? "waits for room in the pouch" :
                   state == NOT_FINISHED ? "waits until the quest is finished here" : "waits for the game");
        due->state = state;
        due->again_at = now + (state == NO_ROOM ? FULL_MS : state == NOT_FINISHED ? NOT_FINISHED_MS : UNREADABLE_MS);
        if (state == PAID) R.pay_at = now + PAY_GAP_MS;   // so that each notice is seen
        if (state == PAID && l.kind != 'p') due->unsaved = 1, due->saves = fs_save_commit_count(), due->loads = fs_save_load_count(), R.nunsaved++;
        else if (state == PAID || state == SKIPPED) write_state(due);
    }
    plat_mutex_unlock(&lock);
}
