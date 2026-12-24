// The co-op's room (coop_relay.h).
#include "coop_relay.h"

#include "coop_areas.h"
#include "coop_net.h"
#include "coop_outq.h"
#include "coop_world.h"
#include <sys/stat.h>

enum { SEATS = 8, IN_ROOM = 65536, LINE_MOST = 8190, NEWS = 20, PARTINGS = 16, ASKING = 4 };
enum { HELLO_S = 5, PARTING_S = 2, SAVE_S = 30, AREAS_S = 2, MAP_KNOWN_S = 10 };
enum { LINES_A_S = 3000, LINES_AT_ONCE = 30000 };   // what piled up while a connection hung comes at once
enum { PINGS_A_S = 8, TEXTS_A_S = 4, VOICES_A_S = 65, TEXT_MOST = 130, VOICE_MOST = 203 };

// What the room does with a line, by its first character; a character that is not here is not passed on at all.
enum {
    TO_ALL = 1,       // to every other player and to the hosting game
    OWN = 2,          // only when its second field is the sender's own number
    BY_MAP = 4,       // only to players on the line's map
    KEEP = 8,         // a server's world may keep it
    TALK = 16,        // chat, voice, gestures: "!<own number> ..", limited
    FROM_REF = 32,    // the clock and the weather: from the reference only
    TO_REF = 64,      // a rest: to the reference only
    HIT = 128,        // damage: to the enemy's owner only
};
static const uint8_t kRule[128] = {
    ['P'] = TO_ALL | OWN, ['W'] = TO_ALL | OWN, ['B'] = TO_ALL | OWN, ['f'] = TO_ALL | OWN,                    // the player
    ['x'] = TO_ALL | OWN, ['h'] = TO_ALL | OWN,                                                                 // what is seen and heard of them
    ['E'] = TO_ALL, ['F'] = TO_ALL, ['L'] = TO_ALL, ['H'] = HIT,                                               // enemies
    ['O'] = TO_ALL | BY_MAP, ['U'] = TO_ALL | BY_MAP, ['R'] = TO_ALL | BY_MAP, ['J'] = TO_ALL | BY_MAP, ['i'] = TO_ALL | BY_MAP,   // objects
    ['y'] = TO_ALL, ['z'] = TO_ALL, ['w'] = TO_ALL, ['g'] = TO_ALL, ['v'] = TO_ALL, ['V'] = TO_ALL,            // physics, building
    ['G'] = TO_ALL | KEEP, ['S'] = TO_ALL | KEEP, ['A'] = TO_ALL | KEEP, ['M'] = TO_ALL | KEEP, ['Q'] = TO_ALL | KEEP,   // progress
    ['D'] = TO_ALL | KEEP, ['b'] = TO_ALL | KEEP, ['q'] = TO_ALL | KEEP, ['N'] = TO_ALL, ['T'] = TO_ALL,
    ['C'] = FROM_REF, ['K'] = FROM_REF, ['r'] = TO_REF,                                                        // time, weather
    ['!'] = TALK, ['@'] = TALK, ['%'] = TALK,
};

typedef enum { EMPTY, HELLO, HERE } Stage;
typedef struct {
    Stage stage;                  // EMPTY; HELLO: connected, has not said who it is; HERE: let in
    int id;
    coop_sock sock;
    CoopOutq *out;                // what waits for it
    char *wire;                   // taken from out, wire[at..n) not sent yet
    size_t at, n;
    char *in;                     // received, not used yet
    size_t nin;
    int drowned;                  // more waits than a working connection leaves behind
    uint64_t sent, received;
    char address[48], name[32], figure[32], map[64], refused_map[64];
    double map_at, connected;
    long long since;              // the time of day it came, for the window
    unsigned turn;                // the lowest has been here longest
    int caught_up;                // it has the server's world, so changes to it go there at once
    double allowance, allowed_at; // lines it may still send
    long long second;             // the one these are counted in
    int pings, texts, voices;
    int hits_numbered;
    uint32_t last_hit;
} Seat;

static struct {
    RelayOptions o;
    uint64_t password;
    char mods[16];                // what a player must have; "": the next one decides
    Seat seat[SEATS];
    int ref, moons, rests;        // whose clock and weather count (-1: nobody's), its Blood Moons and rests so far
    unsigned turns;
    struct { long long at; char text[160]; } news[NEWS];
    int nnews;
    // the loop's alone, no lock
    CoopWorld *world;             // NULL in a hosting game
    int asked;                    // the player whose progress starts the world; -1
    CoopText areas;               // as sent; empty: none
    long long areas_time, areas_size, started;
    struct { coop_sock sock; CoopText text; size_t at; int finished; double until; } part[PARTINGS];
    struct { coop_sock sock; char said[256]; size_t n; double until; } ask[ASKING];
} room = {.ref = -1, .asked = -1};
static coop_mutex room_lock = COOP_MUTEX_INIT;
static volatile int stopping;

#define LOCKED(...) do { coop_mutex_lock(&room_lock); __VA_ARGS__; coop_mutex_unlock(&room_lock); } while (0)
#define EACH_SEAT(s) for (Seat *s = room.seat; s < room.seat + SEATS; s++)
#define SAY(...) room.o.hooks.log(__VA_ARGS__)

uint64_t coop_password_hash(const char *password) {
    if (!password || !*password) return 0;
    uint64_t h = 0xcbf29ce484222325ull;   // FNV-1a over a fixed salt and the password
    for (const char *part[] = {"totk-coop-pw:", password}, **p = part; p < part + 2; p++)
        for (const char *c = *p; *c; c++) h ^= (unsigned char)*c, h *= 0x100000001b3ull;
    return h ? h : 1;
}
void relay_stop(void) { stopping = 1; }

static void news(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void news(const char *fmt, ...) {   // to the log and to the server's window
    char text[160];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(text, sizeof text, fmt, ap);
    va_end(ap);
    SAY("%s", text);
    const char *shown = strncmp(text, "coop: ", 6) ? text : text + 6;
    int i = room.nnews++ % NEWS;
    room.news[i].at = (long long)time(NULL);
    snprintf(room.news[i].text, sizeof room.news[i].text, "%s", shown);
}

// ---- who is here, and lines to them (room_lock held)
static Seat *here(int id) {
    EACH_SEAT(s) if (s->stage == HERE && s->id == id) return s;
    return NULL;
}
static int here_count(void) {
    int n = 0;
    EACH_SEAT(s) n += s->stage == HERE;
    return n;
}
static void put(Seat *s, const char *b, size_t n) {
    if (!s->drowned && !coop_outq_put(s->out, b, n)) s->drowned = 1;
}
static void put_all(const char *b, size_t n, int except, int only_caught_up) {
    EACH_SEAT(s) if (s->stage == HERE && s->id != except && (s->caught_up || !only_caught_up)) put(s, b, n);
}
static const char *known_map(const Seat *s, double now) { return now - s->map_at < MAP_KNOWN_S ? s->map : ""; }

static void put_by_map(const char *line, size_t n, int except, double now) {
    char map[64] = "";
    const char *at = memchr(line, '@', n);
    if (at) {
        size_t k = 0;
        for (at++; at < line + n && *at > ' ' && k + 1 < sizeof map; at++) map[k++] = *at;
        map[k] = 0;
    }
    EACH_SEAT(s) {
        if (s->stage != HERE || s->id == except) continue;
        const char *there = known_map(s, now);
        if (room.o.all_maps || !*map || !*there || !strcmp(map, there)) put(s, line, n);
        else if (strcmp(s->refused_map, map)) {
            snprintf(s->refused_map, sizeof s->refused_map, "%s", map);
            SAY("coop: player %d is on '%s' and does not get the objects of '%s'", s->id, there, map);
        }
    }
}

void relay_broadcast(const char *b, size_t n, int except) { if (n) LOCKED(put_all(b, n, except, 0)); }
void relay_to(int id, const char *b, size_t n) { LOCKED(Seat *s = here(id); if (s) put(s, b, n)); }
static int private_to(const char *line) {   // the only player a message or a spoken word is for; -1: not private
    return (*line == '!' || *line == '@') && line[2] >= '0' && line[2] < '0' + COOP_OUTQ_POSES ? line[2] - '0' : -1;
}
void relay_say(char *b, size_t n) {
    char *kept = b, *end = b + n, *nl;
    for (char *s = b; s < end && (nl = memchr(s, '\n', (size_t)(end - s))); s = nl + 1) {
        size_t len = (size_t)(nl + 1 - s);
        int to = len > 3 ? private_to(s) : -1;
        if (to >= 0) { relay_to(to, s, len); continue; }
        if (kept != s) memmove(kept, s, len);
        kept += len;
    }
    relay_broadcast(b, (size_t)(kept - b), -1);
}
int relay_live(int id) { int is; LOCKED(is = here(id) != NULL); return is; }
int relay_count(void) { int n; LOCKED(n = here_count()); return n; }
int relay_players(void) { int n; LOCKED(n = here_count() + room.o.hosted); return n; }
int relay_flow(int id, CoopFlow *out) {
    Seat *s;
    LOCKED(if ((s = here(id))) {
        *out = (CoopFlow){.sent = s->sent, .received = s->received, .waiting = (unsigned)(coop_outq_waiting(s->out) + s->n - s->at),
                          .replaced = s->out->replaced, .voice = s->out->voice};
        coop_tcp_info(s->sock, &out->tcp);
    });
    return s != NULL;
}

// ---- goodbyes: the text still goes out and the other side can read it before the connection ends
static void part_with(coop_sock sock, const char *text, size_t n) {
    int free_one = -1;
    for (int i = 0; i < PARTINGS; i++)
        if (!room.part[i].until) free_one = i;
    if (free_one < 0) { coop_sock_close(sock); return; }
    coop_nonblocking(sock);
    room.part[free_one].sock = sock, room.part[free_one].at = 0, room.part[free_one].finished = 0;
    room.part[free_one].until = coop_mono_s() + PARTING_S;
    room.part[free_one].text = (CoopText){0};
    text_bytes(&room.part[free_one].text, text, n);
}
static void part_step(int i, int readable, double now) {
    CoopText *t = &room.part[i].text;
    coop_sock sock = room.part[i].sock;
    char rest[4096];
    int over = now > room.part[i].until || !coop_send_some(sock, t->b, t->n, &room.part[i].at);
    if (!over && room.part[i].at == t->n && !room.part[i].finished) coop_sock_finish(sock), room.part[i].finished = 1;
    if (readable) {   // what it still sends is not looked at; its end is ours
        coop_ssize k = coop_recv(sock, rest, sizeof rest);
        over |= k == 0 || (k < 0 && !coop_would_block());
    }
    if (!over) return;
    coop_sock_close(sock);
    text_free(t);
    room.part[i].until = 0;
}

// ---- the reference: the player whose clock, weather and Blood Moons count for everyone
static void choose_reference(void) {   // room_lock held: whoever has been here longest, when there is none
    if (room.o.hosted) { room.ref = 0; return; }
    if (room.ref >= 0) return;
    Seat *first = NULL;
    EACH_SEAT(s) if (s->stage == HERE && (!first || s->turn < first->turn)) first = s;
    if (first) room.ref = first->id;
    else room.moons = room.rests = 0;
}
static void announce_reference(void) {
    char line[64];
    LOCKED(int n = snprintf(line, sizeof line, "c %d %d %d %d\n", room.ref, room.moons, room.rests, here_count() + room.o.hosted);
           put_all(line, (size_t)n, -1, 0));
}

// ---- a server's world and the players
static void ask_for_progress(Seat *s) {   // it starts the world; the beaten enemies the server knows go to it first
    CoopText t = {0};
    room.asked = s->id;
    world_beaten(room.world, &t);
    text_add(&t, "G?\n");
    LOCKED(put(s, t.b, t.n));
    text_free(&t);
    SAY("coop: player %d is the first: its progress starts the world", s->id);
}
static void give_world(Seat *s) {
    CoopText t = {0};
    world_catch_up(room.world, &t);
    LOCKED(if (t.failed) s->drowned = 1; else put(s, t.b, t.n); s->caught_up = 1);
    SAY("coop: player %d got the world (%zu KB)", s->id, t.n >> 10);
    text_free(&t);
}
static void world_joined(Seat *s) {
    char line[80];
    if (!room.world) return;
    snprintf(line, sizeof line, "p%d-%s", s->id, s->address);
    world_backup(room.world, line);   // as it is before this player's lines can change it
    int n = snprintf(line, sizeof line, COOP_WORLD_LINE "%08x\n", world_id(room.world));
    LOCKED(put(s, line, (size_t)n));
    if (world_whole(room.world)) give_world(s);
    else if (room.asked < 0) ask_for_progress(s);
    else SAY("coop: player %d waits for the progress of player %d", s->id, room.asked);
}
static void world_started(Seat *s) {   // "G!": that was all of the first player's progress
    if (s->id != room.asked) return;
    room.asked = -1, s->caught_up = 1;
    world_set_whole(room.world);
    EACH_SEAT(other) if (other->stage == HERE && !other->caught_up) give_world(other);
}
static void world_left(int id) {
    if (!room.world) return;
    if (room.asked == id) {
        Seat *next = NULL;
        room.asked = -1;
        EACH_SEAT(s) if (s->stage == HERE && !s->caught_up && (!next || s->turn < next->turn)) next = s;
        if (next) ask_for_progress(next);
    }
    if (!here_count()) world_save(room.world, "nobody left");
}

// ---- coming and going
static void leave(Seat *s, const char *why) {   // why: a last line for the player, or NULL
    int was_here = s->stage == HERE, id = s->id, remaining, ref_was = room.ref;
    unsigned replaced = s->out->replaced;
    size_t waited = coop_outq_waiting(s->out) + s->n - s->at;
    LOCKED(s->stage = EMPTY, s->caught_up = 0;
           remaining = here_count();
           if (was_here && !room.o.hosted && room.ref == id) room.ref = -1, choose_reference();
           if (!remaining && !(room.o.mods && *room.o.mods)) room.mods[0] = 0);
    if (why) part_with(s->sock, why, strlen(why));
    else coop_sock_close(s->sock);
    if (!was_here) return;
    news("coop: player %d gone (%d left; %llu KB sent, %llu KB received, %zu KB still waited, %u old updates left out)", id, remaining,
         (unsigned long long)(s->sent >> 10), (unsigned long long)(s->received >> 10), waited >> 10, replaced);
    if (ref_was == id && room.ref >= 0) news("coop: player %d's clock and weather count now", room.ref);
    announce_reference();
    world_left(id);
    if (room.o.hooks.left) room.o.hooks.left(id, remaining);
}

static int seat_send(Seat *s);
static void arrive(coop_sock sock) {
    Seat *s = NULL;
    for (int i = 0; i < room.o.players && !s; i++)
        if (room.seat[i].stage == EMPTY) s = &room.seat[i];
    if (!s) {
        news("coop: a player was turned away: all %d places are taken", room.o.players);
        part_with(sock, "X full\n", 7);
        return;
    }
    char hello[32];
    int n = snprintf(hello, sizeof hello, "I %d - v%d\n", s->id, COOP_PROTO);
    coop_sock_session(sock);
    double now = coop_mono_s();
    LOCKED(*s = (Seat){.stage = HELLO, .id = s->id, .sock = sock, .out = s->out, .wire = s->wire, .in = s->in, .connected = now,
                       .since = (long long)time(NULL), .allowance = LINES_AT_ONCE, .allowed_at = now, .map_at = -1e9};
           coop_peer_name(sock, s->address, sizeof s->address);
           coop_outq_reset(s->out);
           put(s, hello, (size_t)n));
    seat_send(s);   // now, so that it also comes before a refusal
    news("coop: player %d connected from %s", s->id, s->address);
}

// The first line: is this the same co-op, with the room's password and mods? 0: turned away.
static int introduce(Seat *s, char *line) {
    char mods[16] = "00000000", answer[48];
    uint64_t password = 0;
    int version = -1;
    if (!strncmp(line, COOP_PROTO_LINE, strlen(COOP_PROTO_LINE))) {
        char *word = strtok(line + strlen(COOP_PROTO_LINE), " \t");
        version = word ? atoi(word) : -1;
        while ((word = strtok(NULL, " \t")))
            if (!strncmp(word, "m=", 2)) snprintf(mods, sizeof mods, "%.15s", word + 2);
            else if (!strncmp(word, "p=", 2)) password = strtoull(word + 2, NULL, 16);
    }
    if (version != COOP_PROTO) {
        news("coop: player %d turned away: co-op version %d, this room has %d; everyone needs the same release", s->id, version, COOP_PROTO);
        snprintf(answer, sizeof answer, "X version %d\n", COOP_PROTO);
    } else if (room.password && password != room.password) {
        news("coop: player %d turned away: wrong password", s->id);
        snprintf(answer, sizeof answer, "X password\n");
    } else if (strcmp(room.mods, "any") && *room.mods && strcmp(room.mods, mods)) {
        news("coop: player %d turned away: other mods (%s) than the room's (%s)", s->id, mods, room.mods);
        snprintf(answer, sizeof answer, "X mods %s\n", room.mods);
    } else {
        int ref_was = room.ref;
        LOCKED(if (!*room.mods) memcpy(room.mods, mods, sizeof mods);
               s->stage = HERE, s->turn = ++room.turns;
               choose_reference());
        if (room.ref != ref_was) news("coop: player %d is the first: its clock and weather count for everyone", room.ref);
        if (room.o.hooks.joined) room.o.hooks.joined(s->id);
        announce_reference();
        world_joined(s);
        if (room.areas.n) LOCKED(put(s, room.areas.b, room.areas.n));
        return 1;
    }
    leave(s, answer);
    return 0;
}

// ---- a player's lines. line[len] is 0 while it is read and the newline while it is passed on.
static void to_host(const Seat *s, char *line, size_t len) { if (room.o.hooks.line) room.o.hooks.line(s->id, line, len); }
static int is_own(const Seat *s, const char *line) {   // "<type> <own number>", between them a space or a tab
    return line[1] && line[2] == '0' + s->id && (!line[3] || line[3] == ' ' || line[3] == '\t');
}

static void take_hit(Seat *s, char *line, size_t len) {   // "H <enemy> <damage> [<owner> [<number>]]"
    unsigned long long enemy;
    unsigned number;
    int damage, owner = 0, fields = sscanf(line, "H %llx %d %d %u", &enemy, &damage, &owner, &number);
    if (fields < 2 || damage <= 0 || damage > room.o.most_damage) return;
    if (s->hits_numbered && (fields < 4 || (int32_t)(number - s->last_hit) <= 0)) return;   // said before
    if (owner < 0 || owner >= COOP_OUTQ_POSES) return;
    if (fields == 4) s->hits_numbered = 1, s->last_hit = number;
    if (!owner) { to_host(s, line, len); return; }
    if (owner == s->id) return;
    line[len] = '\n';
    relay_to(owner, line, len + 1);
}
static void take_talk(Seat *s, char *line, size_t len) {
    int voice = *line == '@';
    if (len < 4 || len > (voice ? VOICE_MOST : TEXT_MOST) || line[1] != '0' + s->id || memchr(line, '\t', len)) return;
    if (voice ? ++s->voices > VOICES_A_S : ++s->texts > TEXTS_A_S) return;
    int to = private_to(line);
    if (to < 0 && line[2] != ' ' && (*line == '%' || (line[2] != 'l' && line[2] != 't'))) return;   // local, team: the others leave out what is not for them
    line[len] = '\n';
    if (to > 0 || (!to && !room.o.hosted)) relay_to(to, line, len + 1);
    else if (to < 0) relay_broadcast(line, len + 1, s->id);
    line[len] = 0;
    if (to <= 0 && room.o.hosted) to_host(s, line, len);
}
static void take_reference(Seat *s, char *line, size_t len) {
    int moons, rests, moon = 0;
    if (room.o.hosted || s->id != room.ref || line[1] != ' ') return;
    if (*line == 'C' && sscanf(line, "C %*f %*d %*f %*x %d %d", &moons, &rests) == 2) {
        moon = moons > room.moons;
        LOCKED(room.moons = moons, room.rests = rests);
    }
    if (moon && room.world) world_blood_moon(room.world, room.moons);
    line[len] = '\n';
    relay_broadcast(line, len + 1, s->id);
}
static void take_rest(Seat *s, char *line, size_t len) {
    if (line[1] != ' ') return;
    if (room.o.hosted) { to_host(s, line, len); return; }
    line[len] = '\n';
    if (room.ref != s->id) relay_to(room.ref, line, len + 1);
}
static void note_player(Seat *s, const char *line, double now) {   // where it is, and what the window shows of it
    if (*line == 'B') {
        char map[64];
        if (sscanf(line, "B %*d %63s", map) == 1) LOCKED(memcpy(s->map, map, sizeof map), s->map_at = now);
    } else if (*line == 'W') {   // tabs between: W, number, name, three pieces of clothing, figure
        const char *f = line;
        char *into[] = {[2] = s->name, [6] = s->figure};
        s->figure[0] = 0;
        for (int i = 0; f && i < 7; i++, f = strchr(f, '\t'), f = f ? f + 1 : NULL)
            if (into[i]) snprintf(into[i], sizeof s->name, "%.*s", (int)strcspn(f, "\t"), f);
    }
}
static void take_shared(Seat *s, char *line, size_t len, int rule, double now) {
    if ((rule & OWN) && !is_own(s, line)) return;
    int kept = WORLD_NOT_MINE;
    unsigned long long key;
    if ((rule & KEEP) && room.world) {
        if (!strcmp(line, "G!")) { world_started(s); return; }
        CoopText freed = {0};
        kept = world_take(room.world, line, &freed);
        if (freed.n) LOCKED(put_all(freed.b, freed.n, -1, 1));
        text_free(&freed);
    } else if (*line == 'D' && sscanf(line, "D %llx", &key) == 1 && world_never_beaten(key)) return;
    if (kept == WORLD_QUIET) return;
    line[len] = '\n';
    if (rule & BY_MAP) LOCKED(put_by_map(line, len + 1, s->id, now));
    else LOCKED(put_all(line, len + 1, s->id, kept == WORLD_KEPT));
    line[len] = 0;
    note_player(s, line, now);
    to_host(s, line, len);
}

// One line of a player; 0: the player is gone.
static int take_line(Seat *s, char *line, size_t len, double now) {
    for (size_t i = 0; i < len; i++)
        if ((unsigned char)line[i] < ' ' && line[i] != '\t') len = LINE_MOST;
    if (len >= LINE_MOST) {
        news("coop: player %d dropped: it sent a line no game sends", s->id);
        leave(s, NULL);
        return 0;
    }
    if (s->stage == HELLO) return introduce(s, line);
    int rule = (unsigned char)*line < 128 ? kRule[(unsigned char)*line] : 0;
    if (rule & TO_ALL) take_shared(s, line, len, rule, now);
    else if (rule & HIT) take_hit(s, line, len);
    else if (rule & TALK) take_talk(s, line, len);
    else if (rule & FROM_REF) take_reference(s, line, len);
    else if (rule & TO_REF) take_rest(s, line, len);
    return 1;
}

static int seat_send(Seat *s) {   // 0: the connection is gone
    for (int round = 0; round < 4; round++) {   // then the others have their turn
        if (s->at == s->n) LOCKED(s->at = 0, s->n = coop_outq_take(s->out, s->wire));
        if (!s->n) return 1;
        size_t was = s->at;
        if (!coop_send_some(s->sock, s->wire, s->n, &s->at)) return 0;
        LOCKED(s->sent += s->at - was);
        if (s->at < s->n) return 1;
    }
    return 1;
}
static void answer_pings(Seat *s) {   // before the lines around them, which may wait for the hosting game
    char ping[COOP_PROBES][16];
    int answered = 0;
    for (int i = 0, n = coop_take_probes(s->in, &s->nin, ping); i < n; i++) {
        if (++s->pings > PINGS_A_S) continue;
        if (*ping[i] == '=') { to_host(s, ping[i], 9); continue; }   // the answer to one of the hosting game's
        *ping[i] = '=', ping[i][9] = '\n', answered = 1;
        LOCKED(put(s, ping[i], 10));
    }
    if (answered) seat_send(s);   // a broken connection shows at the next send
}
static void seat_receive(Seat *s, double now) {
    coop_ssize k = coop_recv(s->sock, s->in + s->nin, IN_ROOM - 1 - s->nin);
    if (k < 0 && coop_would_block()) return;
    if (k <= 0) { leave(s, NULL); return; }
    s->nin += (size_t)k;
    LOCKED(s->received += (uint64_t)k);
    if (s->second != (long long)time(NULL)) s->second = (long long)time(NULL), s->pings = s->texts = s->voices = 0;
    if (s->stage == HERE) answer_pings(s);
    s->allowance += (now - s->allowed_at) * LINES_A_S, s->allowed_at = now;
    if (s->allowance > LINES_AT_ONCE) s->allowance = LINES_AT_ONCE;
    char *line = s->in, *end = s->in + s->nin, *nl;
    for (; (nl = memchr(line, '\n', (size_t)(end - line))); line = nl + 1) {
        size_t len = (size_t)(nl - line);
        if (len && line[len - 1] == '\r') len--;
        line[len] = 0;
        if (--s->allowance < 0) {
            news("coop: player %d dropped: too many lines at once", s->id);
            leave(s, NULL);
            return;
        }
        if (!take_line(s, line, len, now)) return;
    }
    s->nin = (size_t)(end - line);
    memmove(s->in, line, s->nin);
    if (s->nin > LINE_MOST) {
        news("coop: player %d dropped: a line without an end", s->id);
        leave(s, NULL);
    }
}
static void seat_step(Seat *s, const CoopWait *w, double now) {
    if (coop_can_read(w)) seat_receive(s, now);
    if (s->stage != EMPTY && !seat_send(s)) leave(s, NULL);
    if (s->stage == HELLO && now - s->connected > HELLO_S) {
        news("coop: player %d dropped: it did not say who it is", s->id);
        leave(s, NULL);
    }
    if (s->stage != EMPTY && s->drowned) {
        news("coop: player %d: %d KB waited for a slow connection; dropped, so that its game joins again and catches up", s->id, COOP_OUTQ_LIMIT >> 10);
        leave(s, NULL);
    }
}

// ---- the server's window: a status for everyone who asks, and orders from this computer
static void send_status(coop_sock sock) {
    CoopText t = {0};
    double now = coop_mono_s();
    int flags, beaten;
    text_add(&t, "S\t%d\t%d\t%lld\t%lld\n", COOP_PROTO, room.o.players, room.started, (long long)time(NULL));
    EACH_SEAT(s) if (s->stage == HERE)
        text_add(&t, "p\t%d\t%lld\t%s\t%s\t%s\t%s\n", s->id, s->since, s->address, known_map(s, now), s->name, s->figure);
    text_add(&t, "r\t%d\t%d\t%d\n", room.ref, room.moons, room.rests);
    if (room.world) world_counts(room.world, &flags, &beaten), text_add(&t, "k\t%d\t%d\t%d\n", flags, beaten, world_whole(room.world));
    for (int i = room.nnews > NEWS ? room.nnews - NEWS : 0; i < room.nnews; i++)
        text_add(&t, "e\t%lld\t%s\n", room.news[i % NEWS].at, room.news[i % NEWS].text);
    part_with(sock, t.b, t.n);
    text_free(&t);
}
static void obey(coop_sock sock, const char *order) {
    CoopText t = {0};
    const char *name = strncmp(order, "rollback ", 9) ? NULL : order + 9;
    if (!strcmp(order, "list")) world_backup_list(room.world, &t);
    else if (name && !world_has_backup(room.world, name)) text_add(&t, "error no such backup: %s\n", name);
    else if (name || !strcmp(order, "reset")) {   // everyone goes first: their games would bring the old world back
        world_backup(room.world, name ? "before-rollback" : "before-reset");
        EACH_SEAT(s) if (s->stage != EMPTY) leave(s, NULL);
        world_restore(room.world, name, &t);
        room.asked = -1;
    } else text_add(&t, "error commands: list | reset | rollback <backup>\n");
    part_with(sock, t.b, t.n);
    text_free(&t);
}
static void ask_step(int i, int readable, double now) {
    coop_ssize k = 0;
    size_t *n = &room.ask[i].n;
    char *said = room.ask[i].said;
    if (readable) {
        k = coop_recv(room.ask[i].sock, said + *n, sizeof room.ask[i].said - 1 - *n);
        if (k < 0 && coop_would_block()) return;
        if (k > 0) *n += (size_t)k;
        said[*n] = 0;
    }
    char *end = strpbrk(said, "\r\n");
    if (!end && k >= 0 && now < room.ask[i].until && (!readable || k > 0) && *n + 1 < sizeof room.ask[i].said) return;
    if (end) *end = 0;
    room.ask[i].until = 0;
    obey(room.ask[i].sock, end ? said : "");
}

static void look_at_areas(int first) {
    struct stat st;
    long long when = -1, size = -1;
    if (!room.o.areas) return;
    if (!stat(room.o.areas, &st)) when = (long long)st.st_mtime, size = (long long)st.st_size;
    if (!first && when == room.areas_time && size == room.areas_size) return;
    room.areas_time = when, room.areas_size = size;
    CoopText t = {0};
    int n = areas_read(room.o.areas, &t, room.o.hooks.log);
    int same = n ? t.n == room.areas.n && !memcmp(t.b, room.areas.b, t.n) : !room.areas.n;
    if (same || t.failed) { text_free(&t); return; }
    SAY("coop: %d areas where everyone plays alone, from %s", n, room.o.areas);
    relay_broadcast(t.b, t.n, -1);
    text_free(&room.areas);
    if (n) text_bytes(&room.areas, t.b, t.n);
    for (char *line = t.b, *nl; room.o.hooks.line && (nl = strchr(line, '\n')); line = nl + 1) *nl = 0, room.o.hooks.line(0, line, (size_t)(nl - line));
    text_free(&t);
}

// ---- the loop
static int set_up(const RelayOptions *o) {
    room.o = *o, room.ref = o->hosted ? 0 : -1, room.started = (long long)time(NULL);
    if (room.o.players > SEATS) room.o.players = SEATS;
    room.password = coop_password_hash(o->password);
    snprintf(room.mods, sizeof room.mods, "%.15s", o->mods ? o->mods : "");
    for (int i = 0; i < room.o.players; i++) {
        Seat *s = &room.seat[i];
        s->id = o->first_id + i;
        s->in = malloc(IN_ROOM), s->wire = malloc(COOP_OUTQ_TAKE), s->out = calloc(1, sizeof *s->out);
        if (!s->in || !s->wire || !s->out || !coop_outq_init(s->out)) return 0;
    }
    if (!o->hosted && !(room.world = world_open(o->state_dir, (CoopWorldSay){o->hooks.log, news}))) return 0;
    look_at_areas(1);
    return 1;
}

int relay_run(const RelayOptions *o) {
    enum { GAME, STATUS, CONTROL, DOORS };
    coop_sock door[DOORS] = {coop_listen_tcp(o->port, o->local_only), COOP_SOCK_BAD, COOP_SOCK_BAD};
    if (!coop_sock_ok(door[GAME])) return 0;
    if (!set_up(o)) { o->hooks.log("coop: not enough memory for the room"); return 0; }
    if (o->status_port && !coop_sock_ok(door[STATUS] = coop_listen_tcp(o->status_port, 0)))
        SAY("coop: cannot listen on port %d: the server's window cannot show this room", o->status_port);
    if (o->control_port && room.world && !coop_sock_ok(door[CONTROL] = coop_listen_tcp(o->control_port, 1)))
        SAY("coop: cannot listen on port %d: no reset or rollback from the server's window", o->control_port);

    double next_save = coop_mono_s() + SAVE_S, next_areas = coop_mono_s() + AREAS_S;
    while (!stopping) {
        CoopWait w[DOORS + SEATS + PARTINGS + ASKING];
        int n = 0, at_door[DOORS], at_seat[SEATS], at_part[PARTINGS], at_ask[ASKING], players = 0, more = 0;
        for (int i = 0; i < DOORS; i++) at_door[i] = coop_sock_ok(door[i]) ? (w[n] = coop_wait_for(door[i], 0), n++) : -1;
        for (int i = 0; i < SEATS; i++) {
            Seat *s = &room.seat[i];
            at_seat[i] = s->stage != EMPTY ? (w[n] = coop_wait_for(s->sock, s->at < s->n), n++) : -1;
            players += s->stage != EMPTY;
            if (s->stage != EMPTY && s->at == s->n) LOCKED(more |= coop_outq_waiting(s->out) != 0);
        }
        for (int i = 0; i < PARTINGS; i++)
            at_part[i] = room.part[i].until ? (w[n] = coop_wait_for(room.part[i].sock, room.part[i].at < room.part[i].text.n), n++) : -1;
        for (int i = 0; i < ASKING; i++) at_ask[i] = room.ask[i].until ? (w[n] = coop_wait_for(room.ask[i].sock, 0), n++) : -1;
        // What a hosting game's own threads say waits no longer than this; with nobody here nothing does.
        coop_wait(w, n, more ? 0 : players ? 4 : 100);

        double now = coop_mono_s();
        for (int i = 0; i < SEATS; i++)
            if (at_seat[i] >= 0 && room.seat[i].stage != EMPTY) seat_step(&room.seat[i], &w[at_seat[i]], now);
        for (int i = 0; i < PARTINGS; i++)
            if (at_part[i] >= 0) part_step(i, coop_can_read(&w[at_part[i]]), now);
        for (int i = 0; i < ASKING; i++)
            if (at_ask[i] >= 0) ask_step(i, coop_can_read(&w[at_ask[i]]), now);
        for (int d = 0; d < DOORS; d++) {
            coop_sock sock;
            while (at_door[d] >= 0 && coop_can_read(&w[at_door[d]]) && coop_sock_ok(sock = accept(door[d], NULL, NULL))) {
                int i = 0;
                if (d == GAME) { arrive(sock); continue; }
                if (d == STATUS) { send_status(sock); continue; }
                while (i < ASKING && room.ask[i].until) i++;
                if (i == ASKING) { coop_sock_close(sock); continue; }
                coop_nonblocking(sock);
                room.ask[i].sock = sock, room.ask[i].n = 0, room.ask[i].said[0] = 0, room.ask[i].until = now + PARTING_S;
            }
        }
        if (now > next_areas) look_at_areas(0), next_areas = now + AREAS_S;
        if (now > next_save && room.world) world_save(room.world, "changed"), next_save = now + SAVE_S;
    }
    EACH_SEAT(s) if (s->stage != EMPTY) leave(s, NULL);
    if (room.world) world_save(room.world, "stopping");
    for (int d = 0; d < DOORS; d++)
        if (coop_sock_ok(door[d])) coop_sock_close(door[d]);
    return 1;
}
