// The world a co-op server keeps (coop_world.h). Everything in it is a fact: a kind, a key that says what it is about, and the
// line that says it (a flag only has its number). One list holds the facts in the order they were first told, an index finds
// one by kind and key.
#include "coop_world.h"

#include "coop_net.h"
#include <dirent.h>
#include <sys/stat.h>

#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-const-variable"
#include "coop_known.h"            // enemies of shrines; which flag is the step of which quest
#include "coop_reset.h"            // which broken things the game brings back
#pragma GCC diagnostic pop

enum Kind { FLAG, WILL, ITEM, STAMP, PIN, BEATEN, BROKEN, KEYLESS, REWARD, HELD, KINDS, GONE };
static const int kMost[KINDS] = {[FLAG] = 32768, [WILL] = 64, [ITEM] = 512, [STAMP] = 600, [PIN] = 16, [BEATEN] = 4096,
                                 [BROKEN] = 1024, [KEYLESS] = 256, [REWARD] = 2048, [HELD] = 2048};
enum { INDEX = 1 << 17, TIDY_AT = 90000, BACKUPS = 100, LINE_ROOM = 8192 };
#define QUEST_COMPLETE 0x4c0a63f4u   // the value of a quest's step once it is done: murmur3("Complete")

typedef struct { uint64_t key; int32_t value; enum Kind kind; char *text; } Fact;
struct CoopWorld {
    Fact *fact;
    int n, room, count[KINDS];
    uint32_t *index;     // 1 + the fact's place; 0: free
    uint32_t id;
    int whole, changed;
    char dir[512];       // "": nothing is written
    uint64_t last_copy;  // what the last backup held
    CoopWorldSay say;
};

// ---- the facts
static uint64_t hash_of(const char *s, size_t n) {
    uint64_t h = 14695981039346656037ull;
    while (n--) h = (h ^ (unsigned char)*s++) * 1099511628211ull;
    return h;
}
static uint32_t *place_of(const CoopWorld *w, enum Kind kind, uint64_t key) {   // its place in the index, or the free one for it
    uint64_t h = (key + kind) * 0x9e3779b97f4a7c15ull;
    for (uint32_t i = (uint32_t)(h >> 40);; i++) {
        uint32_t *p = &w->index[i % INDEX];
        if (!*p || (w->fact[*p - 1].kind == kind && w->fact[*p - 1].key == key)) return p;
    }
}
static Fact *find(const CoopWorld *w, enum Kind kind, uint64_t key) {
    uint32_t p = *place_of(w, kind, key);
    return p ? &w->fact[p - 1] : NULL;
}
static void tidy(CoopWorld *w) {   // forgotten facts leave the list, and the index is made again
    int n = 0;
    for (int i = 0; i < w->n; i++)
        if (w->fact[i].kind != GONE) w->fact[n++] = w->fact[i];
    w->n = n;
    memset(w->index, 0, INDEX * sizeof *w->index);
    for (int i = 0; i < n; i++) *place_of(w, w->fact[i].kind, w->fact[i].key) = (uint32_t)i + 1;
}
static void forget(CoopWorld *w, Fact *f) {
    if (!f) return;
    w->count[f->kind]--, w->changed = 1;
    free(f->text), f->text = NULL, f->kind = GONE;
}
static Fact *remember(CoopWorld *w, enum Kind kind, uint64_t key, int32_t value, const char *text) {   // NULL: no room for more
    uint32_t *p = place_of(w, kind, key);
    char *copy = text ? strdup(text) : NULL;
    if (text && !copy) return NULL;
    if (!*p) {
        if (w->count[kind] >= kMost[kind]) { free(copy); return NULL; }
        if (w->n >= TIDY_AT) tidy(w), p = place_of(w, kind, key);
        if (w->n == w->room) {
            int room = w->room ? w->room * 2 : 1024;
            Fact *more = realloc(w->fact, (size_t)room * sizeof *more);
            if (!more) { free(copy); return NULL; }
            w->fact = more, w->room = room;
        }
        w->fact[w->n] = (Fact){.key = key, .kind = kind};
        *p = (uint32_t)++w->n, w->count[kind]++;
    }
    Fact *f = &w->fact[*p - 1];
    free(f->text);
    f->value = value, f->text = copy, w->changed = 1;
    return f;
}
static void say_kind(const CoopWorld *w, enum Kind kind, CoopText *out) {   // the lines of one kind
    for (const Fact *f = w->fact, *end = f + w->n; f < end; f++) {
        if (f->kind != kind) continue;
        if (kind == FLAG) text_add(out, "G %x %d\n", (unsigned)f->key, f->value);
        else if (kind == BEATEN) text_add(out, "D %llx r\n", (unsigned long long)f->key);   // r: beaten before, not right now
        else text_add(out, "%s\n", f->text);
    }
}

uint32_t world_id(const CoopWorld *w) { return w->id; }
int world_whole(const CoopWorld *w) { return w->whole; }
void world_set_whole(CoopWorld *w) { w->whole = w->changed = 1; }
void world_counts(const CoopWorld *w, int *flags, int *beaten) { *flags = w->count[FLAG], *beaten = w->count[BEATEN]; }
int world_never_beaten(uint64_t enemy) { return coop_shrine_enemy(enemy); }
void world_beaten(const CoopWorld *w, CoopText *out) { say_kind(w, BEATEN, out); }

void world_catch_up(const CoopWorld *w, CoopText *out) {   // a game drops stamps and pins that come before "G!"
    static const enum Kind after[] = {ITEM, STAMP, PIN, BEATEN, BROKEN, KEYLESS, REWARD};
    say_kind(w, FLAG, out), say_kind(w, WILL, out);
    text_add(out, "G!\n");
    for (size_t i = 0; i < sizeof after / sizeof *after; i++) say_kind(w, after[i], out);
}

// ---- the files. beaten.txt: a beaten enemy's key a line. catchup.txt and the backups: the lines of the world as the games send
// them, "~world <id>" first and "G!" last when the world is whole; '#' starts a comment.
static void path_in(const CoopWorld *w, char out[700], const char *name) { snprintf(out, 700, "%s/%s", w->dir, name); }

static int write_file(const CoopWorld *w, const char *name, const CoopText *t) {   // whole or not at all
    char path[700], fresh[710];
    path_in(w, path, name);
    snprintf(fresh, sizeof fresh, "%s.new", path);
    FILE *f = t->failed ? NULL : fopen(fresh, "w");
    int ok = f && fwrite(t->b ? t->b : "", 1, t->n, f) == t->n;
    if (f) ok &= !fclose(f);
    ok = ok && !coop_rename_over(fresh, path);
    if (!ok) w->say.log("coop: cannot write %s", path);
    return ok;
}
static void write_beaten(const CoopWorld *w) {
    if (!w->dir[0]) return;
    CoopText t = {0};
    for (int i = 0; i < w->n; i++)
        if (w->fact[i].kind == BEATEN) text_add(&t, "%llx\n", (unsigned long long)w->fact[i].key);
    write_file(w, "beaten.txt", &t);
    text_free(&t);
}
static void add_beaten(const CoopWorld *w, uint64_t key) {
    char path[700];
    if (!w->dir[0]) return;
    path_in(w, path, "beaten.txt");
    FILE *f = fopen(path, "a");
    if (!f) return;
    fprintf(f, "%llx\n", (unsigned long long)key);
    fclose(f);
}
static void world_text(const CoopWorld *w, CoopText *out, int with_beaten) {
    static const enum Kind order[] = {FLAG, WILL, ITEM, STAMP, PIN, BROKEN, KEYLESS, REWARD};
    text_add(out, "~world %08x\n", w->id);
    for (size_t i = 0; i < sizeof order / sizeof *order; i++) say_kind(w, order[i], out);
    if (with_beaten) say_kind(w, BEATEN, out);
    if (w->whole) text_add(out, "G!\n");
}

void world_save(CoopWorld *w, const char *why) {
    if (!w->dir[0] || !w->changed) return;
    CoopText t = {0};
    text_add(&t, "# The world this co-op server keeps. To start a new one use the server's window, or delete this file with the server stopped.\n");
    world_text(w, &t, 0);
    if (write_file(w, "catchup.txt", &t)) {
        w->changed = 0;
        w->say.log("coop: world saved (%s): %d progress values, %d items, %d rewards, %d stamps, %d pins, %d broken things", why,
                   w->count[FLAG], w->count[ITEM] + w->count[WILL], w->count[REWARD], w->count[STAMP], w->count[PIN],
                   w->count[BROKEN] + w->count[KEYLESS]);
    }
    text_free(&t);
}

// ---- what a line says
static uint32_t reward_flag(const char *line) {   // the step flag a reward line waits for
    unsigned quest;
    return sscanf(line, "q %x", &quest) == 1 ? coop_step_flag(quest) : 0;
}

// A game keeps its rewards over sessions and sends them all at each join, also those of another world. So one whose quest is
// not done in this world is held back until it is.
static int take_reward(CoopWorld *w, const char *line) {
    uint64_t key = hash_of(line, strlen(line));
    if (find(w, REWARD, key)) return WORLD_QUIET;
    uint32_t flag = reward_flag(line);
    const Fact *step = flag ? find(w, FLAG, flag) : NULL;
    if (!flag || (step && (uint32_t)step->value == QUEST_COMPLETE)) {
        remember(w, REWARD, key, 0, line);
        return WORLD_KEPT;
    }
    if (!find(w, HELD, key) && remember(w, HELD, key, 0, line)) w->say.log("coop: held back, its quest is not done in this world: %s", line);
    return WORLD_QUIET;
}
static void free_rewards(CoopWorld *w, uint32_t flag, CoopText *freed) {
    int end = w->count[HELD] ? w->n : 0;
    for (int i = 0; i < end; i++) {
        if (w->fact[i].kind != HELD || reward_flag(w->fact[i].text) != flag) continue;
        char *line = w->fact[i].text;
        uint64_t key = w->fact[i].key;
        w->fact[i].text = NULL;
        forget(w, &w->fact[i]);
        if (freed) text_add(freed, "%s\n", line);
        w->say.log("coop: its quest is done now: %s", line);
        remember(w, REWARD, key, 0, line);
        free(line);
        if (w->n < end) end = w->n, i = -1;   // the list was tidied: look again
    }
}

static int take_break(CoopWorld *w, const char *line) {   // "b <key> <reason> p [type]", "b k <key> ..", "b g <key>", "b r <key>"
    unsigned long long key;
    char what, stays;
    if (sscanf(line, "b %c %llx", &what, &key) == 2 && line[3] == ' ' && key) {
        if (what == 'k') { remember(w, KEYLESS, key, 0, line); return WORLD_KEPT; }
        if (what == 'g') { forget(w, find(w, KEYLESS, key)); return WORLD_KEPT; }
        if (what == 'r') { forget(w, find(w, BROKEN, key)); return WORLD_KEPT; }
    }
    if (sscanf(line, "b %llx %*d %c", &key, &stays) != 2 || stays != 'p' || !key) return WORLD_NOT_MINE;   // it does not stay broken
    remember(w, BROKEN, key, 0, line);
    return WORLD_KEPT;
}
static int take_stamp(CoopWorld *w, const char *line) {   // "M + <layer> <type> <x> <z>", "M - <type> <x> <z>": told apart by the last three
    char t[3][24], what[81];
    int add = sscanf(line, "M + %*x %23s %23s %23s", t[0], t[1], t[2]) == 3;
    if (!add && sscanf(line, "M - %23s %23s %23s", t[0], t[1], t[2]) != 3) return WORLD_NOT_MINE;
    uint64_t key = hash_of(what, (size_t)snprintf(what, sizeof what, "%s %s %s", t[0], t[1], t[2]));
    if (add) remember(w, STAMP, key, 0, line);
    else forget(w, find(w, STAMP, key));
    return WORLD_KEPT;
}

int world_take(CoopWorld *w, const char *line, CoopText *freed) {
    unsigned long long key = 0;
    unsigned flag;
    int number, at = 0;
    switch (*line) {
    case 'G':
        if (sscanf(line, "G %x %d", &flag, &number) != 2) return WORLD_NOT_MINE;
        remember(w, FLAG, flag, number, NULL);
        if ((uint32_t)number == QUEST_COMPLETE) free_rewards(w, flag, freed);
        return WORLD_KEPT;
    case 'S':   // a Sage's Will, by the chest it came from
        if (sscanf(line, "S %*s %d %llx", &number, &key) != 2) return WORLD_NOT_MINE;
        remember(w, WILL, key ? key : hash_of(line, strlen(line)), 0, line);
        return WORLD_KEPT;
    case 'A':
        if (strlen(line) < 3) return WORLD_NOT_MINE;
        remember(w, ITEM, hash_of(line, strlen(line)), 0, line);
        return WORLD_KEPT;
    case 'Q':
        if (sscanf(line, "Q %d %n", &number, &at) != 1) return WORLD_NOT_MINE;
        if (at && !strcmp(line + at, "-")) forget(w, find(w, PIN, (uint32_t)number));
        else remember(w, PIN, (uint32_t)number, 0, line);
        return WORLD_KEPT;
    case 'D':
        if (sscanf(line, "D %llx", &key) != 1 || !key) return WORLD_NOT_MINE;
        if (coop_shrine_enemy(key)) return WORLD_QUIET;
        if (!find(w, BEATEN, key) && remember(w, BEATEN, key, 0, NULL)) add_beaten(w, key);
        return WORLD_KEPT;
    case 'M': return take_stamp(w, line);
    case 'b': return take_break(w, line);
    case 'q': return strlen(line) < 4 ? WORLD_NOT_MINE : take_reward(w, line);
    }
    return WORLD_NOT_MINE;
}

void world_blood_moon(CoopWorld *w, int count) {
    int beaten = w->count[BEATEN], broken = w->count[BROKEN] + w->count[KEYLESS];
    for (int i = 0; i < w->n; i++) {
        Fact *f = &w->fact[i];
        unsigned type;
        if (f->kind == BEATEN || f->kind == KEYLESS ||
            (f->kind == BROKEN && sscanf(f->text, "b %*x %*d p %u", &type) == 1 && coop_comes_back(type)))
            forget(w, f);
    }
    write_beaten(w);
    broken -= w->count[BROKEN];
    w->changed = 1;
    w->say.news("coop: Blood Moon %d: %d beaten enemies and %d broken things are back; %d things stay broken", count, beaten, broken, w->count[BROKEN]);
}

// ---- opening, backups, starting again
static int read_world(CoopWorld *w, const char *path) {   // the lines understood; -1: no such file
    FILE *f = fopen(path, "r");
    if (!f) return -1;
    static char line[LINE_ROOM];
    int n = 0;
    unsigned id;
    while (fgets(line, sizeof line, f)) {
        line[strcspn(line, "\r\n")] = 0;
        if (!strcmp(line, "G!")) w->whole = 1;
        else if (sscanf(line, "~world %x", &id) == 1 && id) w->id = id;
        else if (*line != '#') n += world_take(w, line, NULL) != WORLD_NOT_MINE;
    }
    fclose(f);
    return n;
}
static void read_beaten(CoopWorld *w) {
    char path[700];
    unsigned long long key;
    int dropped = 0;
    path_in(w, path, "beaten.txt");
    FILE *f = fopen(path, "r");
    if (!f) return;
    while (fscanf(f, "%llx%*[^\n]", &key) == 1)
        if (key && !coop_shrine_enemy(key)) remember(w, BEATEN, key, 0, NULL);
        else dropped++;
    fclose(f);
    if (dropped) write_beaten(w);
}

CoopWorld *world_open(const char *dir, CoopWorldSay say) {
    CoopWorld *w = calloc(1, sizeof *w);
    if (!w || !(w->index = calloc(INDEX, sizeof *w->index))) { free(w); return NULL; }
    w->say = say, w->id = coop_random_id();
    if (!dir || !*dir) return w;
    char path[700];
    uint32_t fresh = w->id;
    snprintf(w->dir, sizeof w->dir, "%s", dir);
    read_beaten(w);
    char keep[sizeof w->dir];   // reading writes nothing
    memcpy(keep, w->dir, sizeof keep);
    path_in(w, path, "catchup.txt");
    w->dir[0] = 0;
    int n = read_world(w, path);
    memcpy(w->dir, keep, sizeof keep);
    w->changed = w->id == fresh;   // a new world's id is written with the next save
    say.news("coop: %s world %08x in %s: %d lines, %d progress values, %d beaten enemies%s", n < 0 ? "a new" : "the", w->id, dir, n < 0 ? 0 : n,
             w->count[FLAG], w->count[BEATEN], w->whole ? "" : "; the first player's progress starts it");
    return w;
}

static int by_name(const void *a, const void *b) { return strcmp(*(char *const *)a, *(char *const *)b); }
static int backup_names(const CoopWorld *w, char ***names) {   // oldest first; the caller frees them (free_names)
    char path[700];
    int n = 0;
    *names = NULL;
    path_in(w, path, "backups");
    DIR *d = w->dir[0] ? opendir(path) : NULL;
    for (struct dirent *e; d && (e = readdir(d));) {
        const char *dot = strrchr(e->d_name, '.');
        if (!dot || strcmp(dot, ".txt")) continue;
        char **more = realloc(*names, (size_t)(n + 1) * sizeof *more), *name = more ? strdup(e->d_name) : NULL;
        if (more) *names = more;
        if (name) (*names)[n++] = name;
    }
    if (d) closedir(d);
    if (n) qsort(*names, (size_t)n, sizeof **names, by_name);
    return n;
}
static void free_names(char **names, int n) {
    while (n) free(names[--n]);
    free(names);
}
static void backup_path(const CoopWorld *w, char out[700], const char *name) { snprintf(out, 700, "%s/backups/%s", w->dir, name); }

void world_backup(CoopWorld *w, const char *why) {
    int facts = 0;
    for (int k = 0; k < KINDS; k++) facts += w->count[k];
    if (!w->dir[0] || !facts) return;
    CoopText t = {0};
    world_text(w, &t, 1);
    uint64_t now = hash_of(t.b ? t.b : "", t.n);
    if (t.failed || now == w->last_copy) { text_free(&t); return; }
    char stamp[24], name[160], path[700];
    path_in(w, path, "backups");
    coop_mkdir(path);
    coop_stamp(stamp);
    int n = snprintf(name, sizeof name, "backups/%s-%.100s", stamp, why);
    for (char *c = name + strlen("backups/"); *c; c++)
        if (!strchr("0123456789abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ-.", *c)) *c = '_';
    snprintf(name + n, sizeof name - (size_t)n, ".txt");
    if (write_file(w, name, &t)) {
        w->last_copy = now;
        w->say.news("coop: world backed up: %s", name + strlen("backups/"));
        char **old;
        int have = backup_names(w, &old);
        for (int i = 0; i < have - BACKUPS; i++) backup_path(w, path, old[i]), remove(path);
        free_names(old, have);
    }
    text_free(&t);
}
void world_backup_list(const CoopWorld *w, CoopText *out) {   // newest first
    char **names, path[700];
    int n = backup_names(w, &names);
    for (int i = n - 1; i >= 0; i--) {
        struct stat st;
        backup_path(w, path, names[i]);
        text_add(out, "b\t%s\t%lld\n", names[i], stat(path, &st) ? -1ll : (long long)st.st_size);
    }
    free_names(names, n);
    text_add(out, "k\t%d\t%d\t%d\n", w->count[FLAG], w->count[BEATEN], BACKUPS);
}
int world_has_backup(const CoopWorld *w, const char *name) {   // only a name from the list, so never a path out of the folder
    char **names;
    int n = backup_names(w, &names), found = 0;
    for (int i = 0; i < n; i++) found |= !strcmp(names[i], name);
    free_names(names, n);
    return found;
}

void world_restore(CoopWorld *w, const char *name, CoopText *reply) {
    char dir[sizeof w->dir], path[700];
    for (int i = 0; i < w->n; i++) free(w->fact[i].text);
    w->n = 0, w->whole = 0, w->id = coop_random_id();
    memset(w->count, 0, sizeof w->count);
    memset(w->index, 0, INDEX * sizeof *w->index);
    if (name) {
        backup_path(w, path, name);
        memcpy(dir, w->dir, sizeof dir), w->dir[0] = 0;   // the beaten enemies are written once, below
        read_world(w, path);
        memcpy(w->dir, dir, sizeof dir);
    }
    write_beaten(w);
    w->changed = 1;
    world_save(w, name ? "rollback" : "reset");
    if (name) {
        w->say.news("coop: the world is again as in %s: %d progress values, %d beaten enemies", name, w->count[FLAG], w->count[BEATEN]);
        text_add(reply, "ok rolled back to %s: %d progress values, %d beaten enemies\n", name, w->count[FLAG], w->count[BEATEN]);
    } else {
        w->say.news("coop: the world is empty; the next first player's progress starts it (world %08x)", w->id);
        text_add(reply, "ok reset: the world is empty\n");
    }
}
