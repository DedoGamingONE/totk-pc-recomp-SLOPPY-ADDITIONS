// Shared progress: the flags.
//
// The game keeps what is done in the world in flags. The lists in coop_lists.h (made by tools/coop/progress_lists.py, which
// explains the choice) name those that belong to the world and not to a character. Every game follows them in its own memory,
// tells the others what changes ("G <flag> <value>", the value of an enum being the hash of its name) and takes over what they
// tell. What becomes of two different values depends on the flag:
//   ONCE   only ever set: set wins, for good
//   RANK   goes through values in the game's own order (a shrine: hidden, there, open, entered, clear): the further one wins
//   STEP   a quest: both ways while playing, some go back a step; the further one when somebody joins; never back once done
//   MOST   a count that only grows: the greater one wins
//   FREE   anything else, a gate or who stands where: the last change counts. Between two at the same moment, and when
//          somebody joins, the game that leads the world decides
//   HESTU  his flags only make sense together: when somebody joins, all of them come from the game where he has got further
//
// Joining. The host says all it has ("G .." for everything that is not at its beginning, then "G!"); a server does the same from
// what it was told, or asks its first player for it ("G?"). The one who joined then settles every flag: what is further here
// goes to the others, what is further there comes here.
//
// Taking over. A value from outside waits (`due`) until this game is free: no event, no loading, no menu, no talk. An event looks
// at flags more than once and is confused when they change meanwhile, and a quest's step can start an event of its own. A quest is
// also moved in the game's own book of quests, which the Adventure Log shows; that walks through the steps before it, which is no
// news for the others (`moving`).
//
// Gifts. Where the game pays once for a flag (a shrine's Light of Blessing, a Korok's seed, a Bubbul gem, a temple's heart), the
// player gets the same the moment the flag is taken over. Both go into the save together, or are both lost with it: loading an
// older save makes the flags due again, and the gifts with them. So nobody has to keep count. A shrine another player clears while
// this one is in it stays open here until they have left it, and so its altar pays them itself.
//
// Loading a save. The game first empties its flags, still with the old Link there, and fills them a moment later. What stands there
// meanwhile is a new game's beginning and must reach nobody: a sample of flags that never go back tells (`emptied`).
//
// All of it runs on the game thread between two frames, a slice of the flags each frame. The network thread only carries text.
#include "coop_progress.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cfg.h"
#include "coop_actors.h"
#include "coop_game.h"
#include "coop_known.h"
#include "coop_rewards.h"
#include "coop_share.h"
#include "cpu.h"
#include "input.h"
#include "coop_session.h"

typedef enum { ONCE, RANK, STEP, MOST, FREE, HESTU } Rule;
typedef struct {
    uint32_t hash;
    char type;                     // as game_flag_value_at takes it
    uint8_t rule, gift;
    uint8_t due, came;             // its value waits to be taken over; the session's value was said while joining
    uint8_t changes, tries;
    uint16_t quest;                // in kQuests
    int32_t known, theirs;         // what the session has; while joining what others said, later what this game had when it became due
    const uint32_t *order;         // RANK, STEP: the values in the game's order
    int orders;
    uint64_t at;                   // where this game has it, 0 nowhere
    uint64_t since;                // of `changes`; of this game's last change
    uint64_t moving;               // STEP: until then the game's book of quests is on its way to `known`
} Flag;

enum { FLAGS = COOP_COUNT(kProgressOnce) + COOP_COUNT(kProgressSeeds) + COOP_COUNT(kProgressGems) + COOP_COUNT(kProgressFree) +
               COOP_COUNT(kProgressShrines) + COOP_COUNT(kProgressRoots) + COOP_COUNT(kProgressPairs) + COOP_COUNT(kProgressCrystals) +
               COOP_COUNT(kProgressMost) + COOP_COUNT(kProgressFreeInts) + COOP_COUNT(kProgressFreeEnums) + COOP_COUNT(kProgressHestu) +
               COOP_COUNT(kProgressHestuArrays) + COOP_COUNT(kQuests),
       SLICES = 16, SETTLE_MS = 2000, SLICE_MOST = 40, LOOK_MS = 1000, SCREENS_MS = 100,
       OFTEN = 6, OFTEN_MS = 60000,        // a flag that changes more often than this says so once a minute
       SAMPLE = 64, SAMPLE_LEAST = 4, EMPTY_MS = 60000,
       CLASH_MS = 2000, MOVE_MS = 10000, MOVE_TRIES = 3, STEPS_A_FRAME = 32, TEXT_MOST = 8 << 20 };

#define TAKE_STEP 0x7001a43d9cull   // (book of quests, quest, step, without a banner, 1, also one that is refused in play)
#define BOOK_OF_QUESTS 0x7003a59c40ull
#define EVENT_CONTROL 0x8c1bbe2fu   // Sequence_ControlInEvent: Idle, or what an event or a change of map does
#define SWORD_PULLED 0x3f48a65fu   // HaveMasterSword

typedef struct { char *text; size_t n, cap; } Text;
static PlatMutex lock = PLAT_MUTEX_INIT;   // for these four
static Text heard, to_say;
static unsigned connections;
static int hosts;

static Flag flag[FLAGS];           // by hash
static struct {
    int on, have, synced, free;
    unsigned seen;                 // of `connections`
    int say_all;                   // the others need everything
    int collecting;                // the session's values come in, until "G!"
    int ndue, slice;
    uint64_t take_at;
    uint64_t base[3];              // the game's flag tables when the addresses were looked up
    uint64_t link, settle_at, look_at;
    uint32_t loads;
    int loaded, looked_loaded;     // a save was loaded: not looked at the flags, at the rest since
    uint32_t sample[SAMPLE];       // some flags of the rule ONCE that are set here
    int samples;
    uint64_t sample_at, empty_link, empty_ms;   // when to choose again; the Link who was there when they were emptied, and when
} S;

// ---- text between the threads
static void add_text(Text *t, const char *s, size_t n) {   // under the lock
    if (t->n + n > TEXT_MOST) return;
    if (t->n + n > t->cap) {
        size_t cap = t->cap ? t->cap * 2 : 65536;
        while (cap < t->n + n) cap *= 2;
        char *more = realloc(t->text, cap);
        if (!more) return;
        t->text = more, t->cap = cap;
    }
    memcpy(t->text + t->n, s, n), t->n += n;
}
__attribute__((format(printf, 1, 2))) static void say(const char *fmt, ...) {
    char line[96];
    va_list args;
    va_start(args, fmt);
    int n = vsnprintf(line, sizeof line, fmt, args);
    va_end(args);
    plat_mutex_lock(&lock);
    add_text(&to_say, line, (size_t)n);
    plat_mutex_unlock(&lock);
}

void coop_progress_line(const char *line) {
    if (!S.on) return;
    if (*line == 'q') { coop_rewards_line(line); return; }
    plat_mutex_lock(&lock);
    add_text(&heard, line, strlen(line)), add_text(&heard, "\n", 1);
    plat_mutex_unlock(&lock);
}
void coop_progress_connected(void) {
    plat_mutex_lock(&lock);
    connections++;
    if (!hosts) heard.n = to_say.n = 0;   // of the connection before
    plat_mutex_unlock(&lock);
    coop_rewards_connected();
}
size_t coop_progress_lines(char *out, size_t cap) {
    if (!S.on) return 0;
    plat_mutex_lock(&lock);
    size_t n = to_say.n < cap ? to_say.n : cap;
    if (n < to_say.n) while (n && to_say.text[n - 1] != '\n') n--;
    if (n) memcpy(out, to_say.text, n), memmove(to_say.text, to_say.text + n, to_say.n -= n);
    int caught_up = S.synced && S.seen == connections;
    plat_mutex_unlock(&lock);
    static uint32_t done[COOP_COUNT(kQuests)];
    int ndone = 0;
    if (caught_up && coop_rewards_wants_all())
        for (int i = 0; i < FLAGS; i++)
            if (flag[i].rule == STEP && (uint32_t)flag[i].known == COMPLETE_STEP) done[ndone++] = kQuests[flag[i].quest].quest;
    return n + 1 < cap ? n + coop_rewards_lines(out + n, cap - n, caught_up, done, ndone) : n;
}

// ---- the flags
static int by_hash(const void *a, const void *b) {
    uint32_t x = ((const Flag *)a)->hash, y = ((const Flag *)b)->hash;
    return (x > y) - (x < y);
}
static Flag *find(uint32_t hash) {
    int from = 0, to = FLAGS;
    while (from < to) {
        int mid = (from + to) / 2;
        if (flag[mid].hash < hash) from = mid + 1; else to = mid;
    }
    return from < FLAGS && flag[from].hash == hash ? &flag[from] : NULL;
}
static void make_list(void) {
    int n = 0;
#define TAKE(list, ...) for (int i = 0; i < COOP_COUNT(list); i++) flag[n++] = (Flag){.hash = list[i], __VA_ARGS__}
#define ORDER(values) .rule = RANK, .type = 'E', .order = values, .orders = COOP_COUNT(values)
    TAKE(kProgressOnce, .type = 'B', .rule = ONCE);
    TAKE(kProgressSeeds, .type = 'B', .rule = ONCE, .gift = GIFT_SEED);
    TAKE(kProgressGems, .type = 'B', .rule = ONCE, .gift = GIFT_GEM);
    TAKE(kProgressFree, .type = 'B', .rule = FREE);
    TAKE(kProgressShrines, ORDER(kShrinesOrder), .gift = GIFT_LIGHT);
    TAKE(kProgressRoots, ORDER(kRootsOrder));
    TAKE(kProgressPairs, ORDER(kPairsOrder), .gift = GIFT_SEED);   // two seeds: a friend carried to his friend
    TAKE(kProgressCrystals, ORDER(kCrystalsOrder));
    TAKE(kProgressMost, .type = 'I', .rule = MOST);
    TAKE(kProgressFreeInts, .type = 'I', .rule = FREE);
    TAKE(kProgressFreeEnums, .type = 'E', .rule = FREE);
    TAKE(kProgressHestu, .type = 'B', .rule = HESTU);
    TAKE(kProgressHestuArrays, .type = 'A', .rule = HESTU);
    for (int i = 0; i < COOP_COUNT(kQuests); i++)
        flag[n++] = (Flag){.hash = kQuests[i].flag, .type = 'E', .rule = STEP, .quest = (uint16_t)i,
                           .order = kQuestSteps + kQuests[i].first, .orders = kQuests[i].count};
    qsort(flag, FLAGS, sizeof *flag, by_hash);
    for (int i = 0; i < COOP_COUNT(kHeartEvents); i++) {
        Flag *f = find(kHeartEvents[i]);
        if (f) f->gift = GIFT_HEART;
    }
}

static int32_t read_here(const Flag *f) {   // f->at must be known
    if (f->type == 'B') return *(volatile uint8_t *)(uintptr_t)f->at != 0;
    if (f->type == 'A') return (int32_t)coop_get32(f->at);   // not in the tables the tick looks after
    return *(volatile int32_t *)(uintptr_t)f->at;
}
static void write_here(const Flag *f, int32_t v) {   // with the copy a save keeps
    game_flag_write_at(f->at, f->type, v);
    uint64_t saved = f->type == 'A' ? game_flag_copy_at(f->hash, 'A') : 0;
    if (saved) game_flag_write_at(saved, 'A', v);
}

static int stage(const Flag *f, int32_t v) {   // how far that is; -1: no value of this flag
    if (f->rule != RANK && f->rule != STEP) return v;
    for (int i = 0; i < f->orders; i++) if (f->order[i] == (uint32_t)v) return i;
    return -1;
}
static int32_t beginning(const Flag *f) { return f->rule == RANK || f->rule == STEP ? (int32_t)f->order[0] : 0; }
static int is_shared(const Flag *f, int32_t v) {   // a value that others are told; the rest is the way of the player who is on it
    if (stage(f, v) < 0) return 0;
    if (f->order == kCrystalsOrder) return stage(f, v) >= CRYSTALS_FROM;   // before that: the crystal in somebody's hands
    if (f->rule == STEP)
        for (int i = 0; i < COOP_COUNT(kOwnSteps); i++) if (kOwnSteps[i].flag == f->hash && kOwnSteps[i].step == (uint32_t)v) return 0;
    return 1;
}
static int replaces(const Flag *f, int32_t v, int32_t old) {   // while playing: does v take the place of the session's value?
    if (v == old || !is_shared(f, v)) return 0;
    if (f->rule == ONCE || f->rule == RANK || f->rule == MOST) return stage(f, v) > stage(f, old);
    return f->rule != STEP || (uint32_t)old != COMPLETE_STEP;
}
static void set_due(Flag *f, int due) { S.ndue += due - f->due, f->due = (uint8_t)due, S.take_at = 0; }
static void differs(Flag *f, int32_t here) { f->theirs = here, set_due(f, f->known != here); }
static void tell(const Flag *f) { say("G %x %d\n", f->hash, f->known); }

static void look_up(void) {   // where this game has them
    int n = 0;
    for (Flag *f = flag; f < flag + FLAGS; f++) n += (f->at = game_flag_value_at(f->hash, f->type)) != 0;
    rt_log("coop: progress: %d of %d shared flags in this game", n, FLAGS);
}

// ---- joining, and coming back from a save
// Two values of one flag, neither known to be newer: the one that stays.
static int32_t settle(const Flag *f, int32_t here, int32_t there, int hestu_here) {
    if (f->rule == HESTU) return hestu_here ? here : there;
    if (f->rule == FREE) return there;
    int a = stage(f, here), b = stage(f, there);
    return a > b || b < 0 ? here : there;
}
static int hestu_stage(int there) {   // where he is, then how much he was given there
    static const char *const places[] = {"OldKorok_Helped", "OldKorok_AtTravel", "OldKorok_AtFinal"};   // freed; at Lookout Landing; at home
    int at = 0;
    for (int i = 0; i < 5; i++) {
        const Flag *f = find(game_flag_hash(i < 3 ? places[i] : i == 3 ? "OldKorok_TravelState" : "OldKorok_ExpandPouchNum"));
        int32_t v = !f || !f->at ? 0 : there ? f->theirs : read_here(f);
        if (i < 3) at = v ? i + 1 : at;
        else at = at * 1000 + (v < 0 ? 0 : v > 999 ? 999 : v);
    }
    return at;
}
static void settle_all(int joined) {   // against `theirs` of a join, or against what the session is known to have
    int sent = 0;
    if (!joined) for (Flag *f = flag; f < flag + FLAGS; f++) f->theirs = f->known, f->came = 1;
    int hestu_here = hestu_stage(0) > hestu_stage(1);
    for (Flag *f = flag; f < flag + FLAGS; f++) {
        if (!f->at) continue;
        int32_t here = read_here(f), there = f->came ? f->theirs : beginning(f);
        int32_t v = f->came || f->rule == STEP || f->rule == RANK ? settle(f, here, there, hestu_here) : here ? here : there;
        f->known = v, f->tries = 0, f->moving = 0;
        differs(f, here);
        if (v != there && is_shared(f, v)) tell(f), sent++;
    }
    rt_log("coop: progress: %s: %d flags to take over, %d to tell the others", joined ? "joined" : "a save was loaded", S.ndue, sent);
}
static void say_all(void) {
    for (const Flag *f = flag; f < flag + FLAGS; f++)
        if (f->at && is_shared(f, f->known) && (f->rule >= FREE || f->known != beginning(f))) tell(f);
    say("G!\n");
    S.say_all = 0;
    rt_log("coop: progress: all of it told");
}
static void new_connection(int hosting) {
    if (hosting) S.say_all = 1;
    else {
        S.synced = 0, S.say_all = 0;
        for (Flag *f = flag; f < flag + FLAGS; f++) f->came = 0;
    }
    if (hosting) story_tell_all(), marks_tell_all();
}
static void caught_up(int first) {   // first: nobody was there before this game
    if (S.synced || hosts) return;
    if (first) {
        for (Flag *f = flag; f < flag + FLAGS; f++) if (f->at) f->known = read_here(f), f->moving = 0, set_due(f, 0);
        S.say_all = 1;
    } else settle_all(1);
    S.synced = 1;
    story_tell_all(), marks_tell_all(), story_sword();
}

// ---- what others say
static void other_says(uint32_t hash, int32_t v, uint64_t now) {
    Flag *f = find(hash);
    if (!f || !is_shared(f, v)) return;
    if (!S.synced) { f->theirs = v, f->came = 1; return; }
    if (!replaces(f, v, f->known)) return;
    if (f->rule >= FREE && coop_world_role() == 1 && f->since && now - f->since < CLASH_MS) { tell(f); return; }
    f->known = v, f->tries = 0, f->moving = 0;
    if (f->at) differs(f, read_here(f));
}
static void listen(uint64_t now) {
    static Text t;
    plat_mutex_lock(&lock);
    Text got = heard;
    heard = t, heard.n = 0, t = got;
    unsigned now_connected = connections;
    int hosting = hosts;
    plat_mutex_unlock(&lock);
    if (now_connected != S.seen) new_connection(hosting), S.seen = now_connected;
    for (char *line = t.text, *end = t.text + t.n; line < end;) {
        char *next = memchr(line, '\n', (size_t)(end - line));
        *next = 0;
        unsigned hash;
        int v;
        if (*line == 'A' || *line == 'S') story_line(line);
        else if (*line == 'M' || *line == 'Q') marks_line(line);
        else if (*line == 'N') tallies_line(line);
        else if (!strcmp(line, "G!") || !strcmp(line, "G?")) caught_up(line[1] == '?');
        else if (sscanf(line, "G %x %d", &hash, &v) == 2) other_says(hash, v, now);
        line = next + 1;
    }
    t.n = 0;
    if (S.say_all && S.synced) say_all();
}

// ---- what changes here
static void changed_here(Flag *f, int32_t v, uint64_t now) {
    if (f->moving) {   // the game's book is on its way to a step from outside: only what goes past that is this player's own
        if (stage(f, v) <= stage(f, f->known)) return;
        f->moving = 0;
    }
    if (!replaces(f, v, f->known)) return;
    if (now - f->since > OFTEN_MS) f->changes = 0;
    if (f->changes >= OFTEN) return;   // it stays different, so a later look says it
    f->changes++, f->since = now;
    f->known = v;
    tell(f);
    static int told;
    if (told < 300) told++, rt_log("coop: progress: %08x is %d here now", f->hash, v);
}
static int look_at(int from, int to, uint64_t now, int only_count) {
    int n = 0;
    for (Flag *f = flag + from; f < flag + to; f++) {
        if (f->moving && now > f->moving) {   // it should have arrived
            if (read_here(f) == f->known) f->moving = 0, f->tries = 0;
            else if (f->tries < MOVE_TRIES) f->tries++, f->moving = 0, set_due(f, 1);
            else f->moving = UINT64_MAX, rt_log("coop: progress: quest %08x does not take step %08x", kQuests[f->quest].quest, (uint32_t)f->known);
        }
        if (!f->at || f->due) continue;
        int32_t v = read_here(f);
        if (v == f->known) continue;
        n += !f->moving;
        if (!only_count) changed_here(f, v, now);
    }
    return n;
}

// ---- the flags of a game that is loading
static void choose_sample(uint64_t now) {
    S.samples = 0, S.sample_at = now + OFTEN_MS;
    for (int i = 0; i < FLAGS && S.samples < SAMPLE; i++)
        if (flag[i].rule == ONCE && flag[i].at && !flag[i].due && flag[i].known && read_here(&flag[i])) S.sample[S.samples++] = (uint32_t)i;
}
static int emptied(void) {
    int gone = 0;
    for (int i = 0; i < S.samples; i++) gone += !read_here(&flag[S.sample[i]]);
    return S.samples >= SAMPLE_LEAST && gone * 2 > S.samples;
}

// ---- taking over
static uint32_t shrine_here(void) {   // the flag of the shrine Link is in, 0 none
    char map[64] = "", name[96];
    if (!game_str64_get(game_flag_hash("Sequence_CurrentBanc"), map) || !*map) return 0;
    snprintf(name, sizeof name, "DungeonState.%s", map);
    return game_flag_hash(name);
}
static void light_the_depths(Cpu *c) {   // the map of the Depths, and its darkness, look at the Lightroots only when told to
    uint64_t at = coop_get64(coop_get64(0x700395dc78ull));
    at = coop_get64(at + 0x128), at = coop_get64(at + 0xa58);
    if (!at) return;
    rt_call(c, 0x7000b54c14ull, 1, at);   // forget the one place it would do
    rt_call(c, 0x7000b54c30ull, 1, at);   // all of them
}
static void take_over(Cpu *c, uint64_t now) {
    if (!S.ndue || now < S.take_at) return;
    uint32_t inside = shrine_here();
    uint64_t book = coop_get64(BOOK_OF_QUESTS);
    int gifts[GIFT_KINDS] = {0}, roots = 0, taken = 0, steps = 0;
    Flag *moved[STEPS_A_FRAME];
    for (Flag *f = flag; f < flag + FLAGS && S.ndue; f++) {
        if (!f->due) continue;
        int32_t here = f->at ? read_here(f) : f->known;
        int further = f->rule <= MOST && is_shared(f, here) && stage(f, here) > stage(f, f->known);
        if (here == f->known || (further && (f->rule != STEP || here != f->theirs))) { set_due(f, 0); continue; }   // this player got there
        int full = f->rule == RANK ? stage(f, f->known) == f->orders - 1 : f->known != 0;   // what a gift is for
        if (f->gift == GIFT_LIGHT && full && f->hash == inside) continue;
        if (f->rule == STEP && (steps == STEPS_A_FRAME || !book)) continue;
        if (f->gift == GIFT_HEART && !gifts_heart()) continue;
        if (!here && f->known) coop_rewards_minigame_won(f->hash);
        write_here(f, f->known);
        set_due(f, 0), taken++;
        if (full && f->gift && f->gift < GIFT_KINDS) gifts[f->gift] += f->rule == RANK && f->gift == GIFT_SEED ? 2 : 1;
        roots |= f->order == kRootsOrder;
        if (f->hash == SWORD_PULLED) story_sword();
        if (f->rule == STEP) moved[steps++] = f;
        if (taken <= 10) rt_log("coop: progress: %08x is %d now, as the others have it", f->hash, f->known);
    }
    if (!taken) S.take_at = now + 500;   // what is left waits for something
    for (int i = 0; i < steps; i++) {
        uint32_t quest = kQuests[moved[i]->quest].quest, step = (uint32_t)moved[i]->known;
        moved[i]->moving = now + MOVE_MS;
        rt_call(c, TAKE_STEP, 6, book, (uint64_t)quest, (uint64_t)step, (uint64_t)(steps > 3), (uint64_t)1, (uint64_t)1);
        if (step == COMPLETE_STEP) coop_rewards_other(quest);
    }
    if (roots) light_the_depths(c);
    gifts_give(c, gifts);
    if (taken > 10) rt_log("coop: progress: %d flags taken over, %d wait", taken, S.ndue);
}

// ---- every frame
static int nothing_open(uint64_t now) {
    static const char *const screens[] = {"PlayerStatus_00", "AppMenuBG_00", "LoadingFade_00", "EventFade_00", "MessageDialog_00"};
    static uint32_t idle;
    static uint64_t at;
    uint32_t control = 0;
    if (!idle) idle = game_flag_hash("Idle");
    if (!at) at = game_flag_value_at(EVENT_CONTROL, 'E');
    if (at && plat_mem_read(at, &control, 4) && control && control != idle) return 0;
    if (coop_rewards_event_running()) return 0;
    static uint64_t next;   // finding the screens takes longer than all the rest here, and none opens and matters within a moment
    static int clear;
    if (now >= next) next = now + SCREENS_MS, clear = menu_ui_open_mask(screens, 5) == 1;   // his hearts are shown, and nothing over them
    return clear;
}
void coop_progress_tick(Cpu *c) {
    uint64_t link = game_player_actor(), now = plat_now_ms();
    if (!S.on || !link) return;
    uint32_t loads = fs_save_load_count();
    if (link != S.link || loads != S.loads) {   // the game reads a save's flags again a moment after Link is back
        S.link = link, S.loads = loads, S.settle_at = now + SETTLE_MS, S.loaded = S.looked_loaded = 1;
    }
    uint64_t base[3], size[3];
    int tables = game_flag_tables(base, size), same = tables && S.have && !memcmp(base, S.base, sizeof base);
    if (same && emptied()) {
        if (!S.empty_ms) S.empty_ms = now, S.empty_link = link, rt_log("coop: progress: the game empties its flags: a save is coming");
        // An older save has not all of the sample: once another Link is there it is what it is.
        if (link == S.empty_link && now - S.empty_ms < EMPTY_MS) S.settle_at = now + SETTLE_MS, S.loaded = S.looked_loaded = 1;
    } else S.empty_ms = 0;
    int settled = now >= S.settle_at;
    S.free = settled && nothing_open(now);
    coop_rewards_tick(c, S.synced && S.free);
    if (!settled || !tables) return;
    if (memcmp(base, S.base, sizeof base) || S.loaded) memcpy(S.base, base, sizeof base), look_up();
    if (!S.have) {   // from here on this game knows what it has
        for (Flag *f = flag; f < flag + FLAGS; f++) f->known = f->at ? read_here(f) : beginning(f);
        S.have = 1, S.synced = hosts;
    } else if (S.loaded && S.synced) settle_all(0);
    if (S.loaded || (S.samples < SAMPLE && now >= S.sample_at)) choose_sample(now), S.empty_ms = 0;
    S.loaded = 0;
    if (now >= S.look_at) {
        S.look_at = now + LOOK_MS;
        story_look(c, S.looked_loaded), marks_look(S.looked_loaded), tallies_look(S.looked_loaded);
        S.looked_loaded = 0;
    }
    listen(now);
    if (!S.synced) return;
    int from = FLAGS * S.slice / SLICES, to = FLAGS * (S.slice + 1) / SLICES;
    S.slice = (S.slice + 1) % SLICES;
    if (look_at(from, to, now, 1) > SLICE_MOST) settle_all(0);   // no play changes that much at once: older values are back
    else look_at(from, to, now, 0);
    if (S.free) take_over(c, now), story_give(c, now);
    gifts_tick(c, now);
}

void coop_progress_start(int hosting) {
    const char *on = cfg_get("TOTK_COOP_PROGRESS");
    S.on = on && !strcmp(on, "1");
    hosts = hosting;   // the session itself begins after this
    if (S.on) make_list(), rt_log("coop: progress is shared (%d flags)", FLAGS);
    coop_rewards_start(S.on);
}

void coop_progress_finish(Cpu *c, uint32_t quest) {
    uint64_t book = coop_get64(BOOK_OF_QUESTS);
    int took = book && rt_call(c, TAKE_STEP, 6, book, (uint64_t)quest, (uint64_t)COMPLETE_STEP, (uint64_t)0, (uint64_t)1, (uint64_t)0) & 1;
    coop_rewards_step(quest, COMPLETE_STEP, 0, took);
}

// ---- for the others
int share_synced(void) { return S.synced; }
int share_free(void) { return S.free; }
int coop_progress_shared_flag(uint32_t hash) { return find(hash) != NULL; }
int coop_progress_quest_state(uint32_t quest) {
    uint32_t step = coop_step_flag(quest);
    const Flag *f = step ? find(step) : NULL;
    if (!f) return -2;
    return !S.have || !f->at ? -1 : !f->due && (uint32_t)f->known == COMPLETE_STEP;
}
