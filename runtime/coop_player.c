// The players of a co-op session. This game's Link goes out as P and W lines (coop_pose.c); of each other player it keeps the
// last poses and what they look like, and gives their bodies as they are shown at this moment (coop_track.c).
//
// A pose carries the time the game finished it, not the time it was sent: the others move it at the pace it had here. A frame
// that was not finished yet is not sent twice.
//
// A player who says nothing (a loading screen, a lost connection, dead) stands still and is gone after HIDE_MS.
//
// Test switches: TOTK_COOP_ECHO=1 gives this game, and nobody else, its own Link back as the last player, TOTK_COOP_ECHO_DX metres to the east
// (2 without it).
#include "coop_player.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cfg.h"
#include "char_model.h"
#include "coop_chat.h"
#include "coop_death.h"
#include "coop_actors.h"
#include "coop_game.h"
#include "coop_math.h"
#include "coop_menus.h"
#include "coop_track.h"
#include "coop_zgw.h"
#include "host.h"
#include "menu_palette.h"
#include "platform/platform.h"


enum { HIDE_MS = 3000, STALE_MS = 1000, DUEL_MS = 300, NET_MS = 10000 };   // silence: gone; marked; no strikes; no connection shown
enum { BONES_MS = 28, QUIET_MS = 100, LOOKS_MS = 1000, LOOKS_AGAIN_MS = 5000 };
enum { ECHO = COOP_PLAYERS - 1 };

static PlatMutex g_lock = PLAT_MUTEX_INIT;
static struct Player {
    CoopLooks looks;
    int other_mods, said;
    Track track;
    PoseHeard heard;
    uint64_t heard_ms, travel_ms;                // the newest pose; the travel effect's start, 0 none
    int shown;
    float feet[3];                               // where they are shown
    int on_map;                                  // field: where they last stood in the open, a second or two old, as a pose from
    float field[3], field_next[3];               // inside a shrine may come before the line that says so; field_next is next at
    uint64_t field_ms;                           // field_ms
} g_player[COOP_PLAYERS];                        // under g_lock
static struct { int has; CoopHorseLook look; float pos[3], rot[9]; uint8_t bone[HORSE_BONES][0x60]; } g_horse;                    // under g_lock
static struct { int has, bones; float pos[3], rot[9], hang[12]; char hung[32]; uint8_t bone[GLIDER_BONES][0x60]; } g_glider;       // under g_lock
static volatile int g_fps, g_wait_kb, g_pass_ms, g_menu;
static volatile int g_say_all = 1;               // the next lines say everything
static int g_echo;
static float g_echo_dx = 2;

static int known(int id) { return id >= 0 && id < COOP_PLAYERS; }
// Under g_lock: heard from within that time. A line may come after the caller looked at the clock: then it was just now.
static uint64_t since(uint64_t then, uint64_t now) { return now > then ? now - then : 0; }
static int alive(const struct Player *p, uint64_t now, uint64_t ms) { return p->track.n && since(p->heard_ms, now) <= ms; }
static double clock_ms(void) { return (double)plat_now_ns() / 1e6; }

// ---- this game's Link

static void own_name(char out[32]) {   // only the name chosen for this: the computer's own user name is often a real one
    const char *name = cfg_get("TOTK_COOP_NAME");
    snprintf(out, 32, "%s", name && *name ? name : "Player");
    pose_clean(out);
}

// What he has on can differ from what his bag says he wears: a mimic of ZGW's strips him, and its chuchu head changes with the
// weather. While he changes a piece neither is there: so only what stays for two readings counts.
static void really_worn(char worn[3][48]) {
    static char was[3][48];
    char now[3][48];
    if (!coop_clothes_of(game_player_actor(), now)) { memset(was, 0, sizeof was); return; }
    for (int k = 0; k < 3; k++)
        if (*now[k] && !strcmp(now[k], was[k])) memset(worn[k], 0, 48), snprintf(worn[k], 48, "%s", now[k]);
    memcpy(was, now, sizeof was);
}

// What he looks like now, over what was read before: what cannot be read this time stays.
static void read_looks(CoopLooks *l) {
    char worn[3][48], gear[5][64];
    uint8_t dye[3];
    memset(l->name, 0, sizeof l->name), own_name(l->name);
    if (game_player_armor(worn, dye)) {
        really_worn(worn);
        memcpy(l->worn, worn, sizeof worn), memcpy(l->dye, dye, sizeof dye);
        memset(l->zgw, 0, sizeof l->zgw);
        l->has_zgw = (uint8_t)coop_zgw_look(worn, l->zgw);
    }
    if (game_player_equip(gear)) {
        memset(l->equip, 0, sizeof l->equip);
        snprintf(l->equip, sizeof l->equip, "%s%s%s|%s%s%s|%s", gear[0], *gear[3] ? "+" : "", gear[3], gear[1], *gear[4] ? "+" : "", gear[4], gear[2]);
    }
    const char *who = char_model_drawn();   // drawn as someone else here: so there too
    memset(l->character, 0, sizeof l->character);
    if (pose_character_known(who)) snprintf(l->character, sizeof l->character, "%s", who);
    l->has_color = menu_palette_parse_one(cfg_get("TOTK_COOP_NAME_COLOR"), &l->color) != 0;
    if (!l->has_color) l->color = 0;
    l->team = coop_player_team(coop_self());
    l->options = plugins_pose_options();
    l->has_patches = 1, l->patches = coop_patch_signature();
}

static size_t looks_line(char *out, size_t cap, int id, uint64_t now, int all) {
    static CoopLooks said, l;
    static uint64_t read_at, said_at;
    static unsigned options;
    if (!all && plugins_pose_options() == options && now - read_at < LOOKS_MS) return 0;
    read_at = now, options = plugins_pose_options();
    read_looks(&l);
    if (!all && now - said_at < LOOKS_AGAIN_MS && !memcmp(&l, &said, sizeof l)) return 0;
    size_t n = looks_write(out, cap, id, &l);
    if (!n) return 0;
    if (all || memcmp(l.worn, said.worn, sizeof l.worn)) rt_log("coop: wearing head '%s' upper '%s' lower '%s'", l.worn[0], l.worn[1], l.worn[2]);
    if (all || strcmp(l.equip, said.equip)) rt_log("coop: armed with %s", l.equip);
    if (all || strcmp(l.character, said.character)) rt_log("coop: drawn in the others' games as %s", *l.character ? l.character : "Link");
    said = l, said_at = now;
    return n;
}

static int stamina_most(uint64_t now) {   // asked once a second
    static uint64_t at;
    static int most;
    if (now >= at) {
        float v;
        at = now + 1000;
        most = game_float_get(game_flag_hash("PlayerStatus.MaxStamina"), &v) && v >= 1000 && v <= 3000 ? (int)v : 0;
    }
    return most;
}

static void pack(Pose *p, int part, const uint8_t (*bone)[0x60], int n) {
    for (int i = 0; i < n; i++) pose_bone_pack(bone[i], &p->bone[pose_first(part) + i]);
    p->part[part].state = PART_HERE, p->part[part].bones = n;
}
// What every other game understands (a game that does not say is of the first version), and how many there are.
static int common_level(int me, uint64_t now, int *others) {
    int level = POSE_LEVEL;
    *others = 0;
    for (int id = 0; id < COOP_PLAYERS; id++) {
        const struct Player *p = &g_player[id];
        if (id == me || !alive(p, now, HIDE_MS)) continue;
        *others |= 1 << id;
        level = track_newest(&p->track)->level < level ? track_newest(&p->track)->level : level;
    }
    return level;
}

// The horse and the glider go with every pose; their bones with those that have Link's too, once all the others know that.
static void companions(Pose *p, int thin) {
    static int had[POSE_PARTS];
    for (int part = POSE_HORSE; part <= POSE_GLIDER; part++) {
        int horse = part == POSE_HORSE, has = horse ? g_horse.has : g_glider.has;
        PosePart *b = &p->part[part];
        if (has && thin && had[part]) b->state = PART_LATER;
        else if (has) {
            memcpy(b->pos, horse ? g_horse.pos : g_glider.pos, sizeof b->pos);
            quat_from_matrix(horse ? g_horse.rot : g_glider.rot, b->rot);
            if (horse) pack(p, part, g_horse.bone, HORSE_BONES), p->horse = g_horse.look;
            else pack(p, part, g_glider.bone, g_glider.bones), memcpy(p->hung, g_glider.hung, sizeof p->hung), memcpy(p->hang, g_glider.hang, sizeof p->hang);
        }
        had[part] = has;
    }
}

size_t coop_player_lines(char *out, size_t cap, int id) {
    static GamePose game;
    static Pose p;
    static PoseSent sent;
    static uint32_t number, from_frame, direct;
    static uint64_t sent_at, bones_at, told_at;
    static int64_t last_t;
    static float bones_pos[3];
    static int others_before;
    if (g_echo && id != ECHO) return 0;   // one receiver at a time: what was sent before is in the statics
    uint64_t now = plat_now_ms();
    int life = 0, most = 0, has_life = game_player_life(&life, &most), falling = coop_death_active();
    if (has_life && life <= 0 && !falling) return 0;
    int fresh = game_player_finished(&game);
    if (fresh && game.number == number && now - sent_at < QUIET_MS && !g_say_all) return 0;
    fresh = fresh && game.number != number;
    memset(&p, 0, sizeof p);
    if (!fresh && !game_player_place(game.pos, game.rot)) return 0;   // no world yet, or not any more
    int all = g_say_all;
    g_say_all = 0;
    size_t len = looks_line(out, cap, id, now, all);

    p.t = (int64_t)(fresh ? game.at : now);
    if (p.t <= last_t) p.t = last_t + 1;   // for the others his time only goes on
    memcpy(p.pos, game.pos, sizeof p.pos), quat_from_matrix(game.rot, p.rot);
    // A duel looks at the attacks alone, so nothing else is told.
    if (!game_player_anim(p.anim, sizeof p.anim, &p.frame) || !strstr(p.anim, "Attack")) p.anim[0] = 0, p.frame = NAN;
    p.stamina = stamina_most(now);
    p.rescue = cfg_bool("TOTK_COOP_RESCUE");
    if (p.rescue) p.down = coop_down_token();
    for (int i = 0; p.rescue && !id && i < 4; i++) p.approval[i] = coop_rescue_approval(i + 1);
    p.vitals = (CoopVitals){-1, 0, 0};
    if (has_life && life >= 0 && life <= 400) p.vitals = (CoopVitals){life, most > 0 && most <= 400 ? most : 0, falling};
    p.teleport = coop_teleport_flag();
    p.net = coop_net_own();
    p.fps = g_fps, p.wait_kb = g_wait_kb, p.pass_ms = g_pass_ms, p.menu = coop_world_held() ? 2 : g_menu, p.level = POSE_LEVEL;
    PoseGear *g = &p.gear;
    int state[3];
    if (game_player_gear_state(state, &g->charge, &g->arrow)) {
        g->known = 1, g->weapon = state[0], g->bow = state[1], g->shield = state[2];
        if (!game_player_zonai(g->zonai)) g->zonai[0] = g->zonai[1] = 0;
        if (!coop_battery_own(g->battery)) g->battery[0] = g->battery[1] = 0;
    }

    // Bones with every second pose: they are most of what is sent, and the others blend between two. At once after a jump.
    float moved = fabsf(p.pos[0] - bones_pos[0]) + fabsf(p.pos[1] - bones_pos[1]) + fabsf(p.pos[2] - bones_pos[2]);
    int bones = now - bones_at >= BONES_MS || moved > 25;
    if (bones && (fresh || game_player_skeleton(game.bone))) {   // none finished lately (he is not drawn): as they are now
        pack(&p, POSE_LINK, game.bone, LINK_BONES);
        bones_at = now, memcpy(bones_pos, p.pos, sizeof bones_pos);
        ++*(fresh ? &from_frame : &direct);
    }
    plat_mutex_lock(&g_lock);
    int others, level = common_level(id, now, &others);
    companions(&p, !bones && level >= POSE_LEVEL_LATER);
    plat_mutex_unlock(&g_lock);
    if (all || others & ~others_before) memset(&sent, 0, sizeof sent);   // someone new: whole bones first
    others_before = others;
    size_t n = pose_write(out + len, cap - len, id, &p, &sent, level >= POSE_LEVEL_PACKED, now);
    if (n) number = game.number, sent_at = now, last_t = p.t;
    if (now - told_at >= 60000) {
        if (told_at) rt_log("coop: poses sent: %u as the game finished them, %u read in between (%u finished in all)", from_frame, direct, game.number);
        told_at = now, from_frame = direct = 0;
    }
    return len + n;
}

void coop_player_connected(void) { g_say_all = 1; }
int coop_player_fps(void) { return g_fps; }
void coop_player_own_state(int kb, int pass_ms, int menu) { g_wait_kb = kb, g_pass_ms = pass_ms, g_menu = menu != 0; }

void coop_player_set_horse(const CoopHorseLook *look, const float pos[3], const float rot[9], const uint8_t *skeleton) {
    plat_mutex_lock(&g_lock);
    g_horse.has = look != NULL;
    if (look) g_horse.look = *look, memcpy(g_horse.pos, pos, 12), memcpy(g_horse.rot, rot, 36), memcpy(g_horse.bone, skeleton, sizeof g_horse.bone);
    plat_mutex_unlock(&g_lock);
}
void coop_player_set_glider(const float pos[3], const float rot[9], const uint8_t *skeleton, int bones, const char *hung, const float hang[12]) {
    plat_mutex_lock(&g_lock);
    g_glider.has = pos && bones > 0 && bones <= GLIDER_BONES;
    if (g_glider.has) {
        g_glider.bones = bones;
        memcpy(g_glider.pos, pos, 12), memcpy(g_glider.rot, rot, 36), memcpy(g_glider.bone, skeleton, (size_t)bones * 0x60);
        snprintf(g_glider.hung, sizeof g_glider.hung, "%s", hung && hang ? hung : "");
        if (hang) memcpy(g_glider.hang, hang, sizeof g_glider.hang);
    }
    plat_mutex_unlock(&g_lock);
}

// ---- the others

static void looks_heard(int id, const CoopLooks *l) {   // under g_lock
    struct Player *p = &g_player[id];
    if (l->has_zgw && memcmp(l->zgw, p->looks.zgw, sizeof l->zgw))
        rt_log("coop: player %d's ZGW look: head %d %d %d, upper %d %d %d, lower %d %d %d %d", id, l->zgw[0], l->zgw[1], l->zgw[2], l->zgw[3], l->zgw[4],
               l->zgw[5], l->zgw[6], l->zgw[7], l->zgw[8], l->zgw[9]);
    if (l->team != p->looks.team) rt_log("coop: player %d is in %s%s", id, l->team ? "team " : "no team", coop_team_name(l->team));
    p->looks = *l;
    p->other_mods = l->has_patches && l->patches != coop_patch_signature();
}
static void pose_heard(int id, Pose *pose) {   // under g_lock
    struct Player *p = &g_player[id];
    uint64_t now = plat_now_ms();
    if (!p->said || since(p->heard_ms, now) > HIDE_MS)
        rt_log("coop: player %d (%s) at %.1f %.1f %.1f, %s", id, p->looks.name, pose->pos[0], pose->pos[1], pose->pos[2],
               pose->part[POSE_LINK].state == PART_HERE ? "with bones" : "without bones");
    p->said = 1;
    if (id) pose->net.known = pose->net.known && !pose->net.host, memset(pose->approval, 0, sizeof pose->approval);   // the host is player 0
    if (!pose->teleport) p->travel_ms = 0;
    else if (!p->travel_ms) p->travel_ms = now;
    p->heard_ms = now;
    track_add(&p->track, pose, clock_ms());
}
void coop_player_line(char *line) {
    if ((*line != 'P' && *line != 'W') || line[1] != '\t' || line[2] < '0' || line[2] >= '0' + COOP_PLAYERS || line[3] != '\t') return;
    int id = line[2] - '0';
    plat_mutex_lock(&g_lock);   // the reading too: it needs the bones that came before
    static Pose pose;
    CoopLooks looks;
    if (*line == 'W') {
        if (looks_read(line, &looks)) looks_heard(id, &looks);
    } else if (pose_read(line, &pose, &g_player[id].heard)) pose_heard(id, &pose);
    plat_mutex_unlock(&g_lock);
}

static void echo(void) {
    static uint64_t next;
    static char line[2 * POSE_TEXT];
    uint64_t now = plat_now_ms();
    if (now < next) return;
    next = now + 16;
    line[coop_player_lines(line, sizeof line - 1, ECHO)] = 0;
    for (char *s = line, *end; (end = strchr(s, '\n')); s = end + 1) *end = 0, coop_player_line(s);
}
static void count_frame(uint64_t now) {
    static uint64_t since;
    static int frames;
    frames++;
    if (now - since < 1000) return;
    g_fps = now - since < 60000 ? (int)((uint64_t)frames * 1000 / (now - since)) : 0;
    since = now, frames = 0;
}

// Under g_lock: what is shown of a player at this moment.
static int view(int id, TrackView *v) { return track_view(&g_player[id].track, clock_ms(), v); }
static float beside(int id) { return g_echo && id == ECHO ? g_echo_dx : 0; }

void coop_player_present(void) {
    uint64_t now = plat_now_ms();
    count_frame(now);
    if (g_echo) echo();
    plat_mutex_lock(&g_lock);
    for (int id = 0; id < COOP_PLAYERS; id++) {
        struct Player *p = &g_player[id];
        TrackView v;
        int shown = alive(p, now, HIDE_MS) && view(id, &v);
        if (shown) track_place(&v, p->feet, NULL), p->feet[0] += beside(id);
        else if (p->shown) rt_log("coop: player %d (%s) hidden: nothing from them for %d s", id, p->looks.name, HIDE_MS / 1000), track_clear(&p->track);
        p->shown = shown;
    }
    plat_mutex_unlock(&g_lock);
}

void coop_player_start(void) {
    const char *dx = cfg_get("TOTK_COOP_ECHO_DX");
    { const char *on = cfg_get("TOTK_COOP_ECHO"); g_echo = on && *on == '1'; }
    if (dx && *dx) g_echo_dx = strtof(dx, NULL);
}

// A body at this moment: its bones between the two poses that have them; the place too, except Link's own (every pose has it).
static int body(int id, int part, CoopBody *out, const Pose **from) {   // under g_lock
    TrackView v;
    if (!alive(&g_player[id], plat_now_ms(), HIDE_MS) || !view(id, &v)) return 0;
    if (part == POSE_LINK) track_place(&v, out->pos, out->rot);
    if (from) *from = v.shown;
    if (!track_part(&g_player[id].track, part, &v)) return 0;
    const PosePart *a = &v.a->part[part], *b = &v.b->part[part];
    if (a->bones != b->bones || (part == POSE_HORSE && strcmp(v.a->horse.name, v.b->horse.name))) v.a = v.b, a = b;   // another one now
    if (part != POSE_LINK) {
        for (int i = 0; i < 3; i++) out->pos[i] = a->pos[i] + (b->pos[i] - a->pos[i]) * v.u;
        quat_mix(a->rot, b->rot, v.u, out->rot);
        if (from) *from = v.b;
    }
    out->pos[0] += beside(id);
    out->bones = b->bones;
    for (int i = 0, first = pose_first(part); i < b->bones; i++) pose_bone_mix(&v.a->bone[first + i], &v.b->bone[first + i], v.u, out->bone[i]);
    return 1;
}
int coop_player_figure(int id, CoopFigure *out) {
    if (!known(id)) return 0;
    const Pose *p;
    plat_mutex_lock(&g_lock);
    int ok = body(id, POSE_LINK, &out->body, &p);
    if (ok) out->looks = g_player[id].looks, out->gear = p->gear;
    plat_mutex_unlock(&g_lock);
    return ok;
}
int coop_player_horse(int id, CoopHorse *out) {
    if (!known(id)) return 0;
    const Pose *p;
    plat_mutex_lock(&g_lock);
    int ok = body(id, POSE_HORSE, &out->body, &p);
    if (ok) out->look = p->horse;
    plat_mutex_unlock(&g_lock);
    return ok;
}
int coop_player_glider(int id, CoopGlider *out) {
    if (!known(id)) return 0;
    const Pose *p;
    plat_mutex_lock(&g_lock);
    int ok = body(id, POSE_GLIDER, &out->body, &p);
    if (ok) memcpy(out->hung, p->hung, sizeof out->hung), memcpy(out->hang, p->hang, sizeof out->hang);
    plat_mutex_unlock(&g_lock);
    return ok;
}

int coop_player_peer(int id, char name[COOP_NAME], float pos[3], float rot[4], char anim[64], float *frame) {
    if (!known(id)) return 0;
    TrackView v;
    plat_mutex_lock(&g_lock);
    int ok = alive(&g_player[id], plat_now_ms(), DUEL_MS) && view(id, &v);
    if (ok) {
        track_place(&v, pos, rot);
        snprintf(name, COOP_NAME, "%s", g_player[id].looks.name), snprintf(anim, 64, "%s", v.shown->anim);
        *frame = v.shown->frame;
    }
    plat_mutex_unlock(&g_lock);
    return ok;
}
int coop_player_seen(int id) {
    if (!known(id)) return 0;
    plat_mutex_lock(&g_lock);
    int ok = alive(&g_player[id], plat_now_ms(), HIDE_MS);
    plat_mutex_unlock(&g_lock);
    return ok;
}
int coop_player_seen_stats(int id, CoopSeen *out) {
    if (!known(id)) return 0;
    plat_mutex_lock(&g_lock);
    const struct Player *p = &g_player[id];
    const Pose *last = track_newest(&p->track);
    uint64_t silent = plat_now_ms() - p->heard_ms;
    int ok = p->said && silent <= NET_MS;
    if (ok) {
        *out = (CoopSeen){.updates = p->track.seen.updates, .gap_ms = p->track.seen.gap_ms, .late_ms = p->track.seen.late_ms, .delay_ms = p->track.timing.delay,
                          .fps = -1, .wait_kb = -1, .pass_ms = -1};
        if (last) out->fps = last->fps, out->wait_kb = last->wait_kb, out->pass_ms = last->pass_ms, out->menu = last->menu == 1;
        if (silent >= 1000) out->updates = 0, out->gap_ms = (int)silent;   // nothing now
    }
    plat_mutex_unlock(&g_lock);
    return ok;
}

static const struct { const char *name; uint32_t color; } kTeam[COOP_TEAMS + 1] = {{"", 0}, {"Red", 0xff5a55ff}, {"Blue", 0xffffa64d}, {"Green", 0xff6fe06a}, {"Yellow", 0xff3cd6ff}};
const char *coop_team_name(int team) { return kTeam[team > 0 && team <= COOP_TEAMS ? team : 0].name; }
uint32_t coop_team_color(int team) { return kTeam[team > 0 && team <= COOP_TEAMS ? team : 0].color; }
int coop_player_team(int id) {
    if (id == coop_self()) {
        const char *is = cfg_get("TOTK_COOP_TEAM");
        for (int t = COOP_TEAMS; is && t; t--) if (!strcasecmp(is, kTeam[t].name)) return t;
        return 0;
    }
    if (!known(id)) return 0;
    plat_mutex_lock(&g_lock);
    int team = g_player[id].looks.team;
    plat_mutex_unlock(&g_lock);
    return team;
}
int coop_team_mate(int id) {
    int own = coop_player_team(coop_self());
    return own && id != coop_self() && coop_player_team(id) == own;
}

static CoopNet net_of(int id) {   // under g_lock: the host's own measurement, else what they say
    CoopNet v = coop_net_guest(id);
    const Pose *last = track_newest(&g_player[id].track);
    return v.known || !last ? v : last->net;
}
int coop_player_net(int id, char name[COOP_NAME], CoopNet *net) {
    if (!known(id) || id == coop_self()) return 0;
    plat_mutex_lock(&g_lock);
    int ok = alive(&g_player[id], plat_now_ms(), NET_MS);
    if (ok) snprintf(name, COOP_NAME, "%s", g_player[id].looks.name), *net = net_of(id);
    plat_mutex_unlock(&g_lock);
    return ok;
}

static void note_field(struct Player *p, int open, uint64_t now) {   // under g_lock: see on_map
    if (!open) { p->field_ms = 0; return; }
    if (p->field_ms && now < p->field_ms) return;
    if (p->field_ms) memcpy(p->field, p->field_next, sizeof p->field), p->on_map = 1;
    memcpy(p->field_next, p->feet, sizeof p->feet), p->field_ms = now + 1000;
}
int coop_player_tags(CoopTag *out, int max) {
    float me[3];
    int here = game_player_pos(me), mine = coop_place(coop_self()), n = 0;
    uint64_t now = plat_now_ms();
    plat_mutex_lock(&g_lock);
    for (int id = 0; id < COOP_PLAYERS && n < max; id++) {
        struct Player *p = &g_player[id];
        const Pose *last = track_newest(&p->track);
        if (!p->shown || !last) continue;
        int place = coop_place(id), open = !place || coop_place_overworld(place), self = coop_self();
        note_field(p, open, now);
        float in[3];
        int entered = !open && coop_place_entrance(id, in);   // they say it themselves; else what was seen of them
        CoopTag *t = &out[n++];
        *t = (CoopTag){.id = id, .dist = -1, .team = p->looks.team, .place = place, .same_map = coop_place_same(place, mine), .on_map = open || entered || p->on_map,
                       .life = last->vitals.life, .maximum = last->vitals.maximum, .dying = last->vitals.dying, .stamina_cap = last->stamina, .held = last->menu == 2,
                       .stale = since(p->heard_ms, now) >= STALE_MS, .mod_diff = p->other_mods, .rescue = last->rescue, .down = last->down,
                       .approval = self >= 1 && self <= 4 ? last->approval[self - 1] : 0, .emote = coop_emote_state(id), .net = net_of(id),
                       .teleport = last->teleport, .teleport_t = p->travel_ms ? (float)since(p->travel_ms, now) / 1000 : 0};
        snprintf(t->name, sizeof t->name, "%s", p->looks.name);
        uint32_t c = p->looks.color;
        t->color = p->looks.team ? coop_team_color(p->looks.team) : p->looks.has_color ? 0xff000000u | (c & 0xff) << 16 | (c & 0xff00) | (c >> 16 & 0xff) : 0;   // as the overlay draws
        memcpy(t->feet, p->feet, sizeof t->feet), memcpy(t->map_pos, open ? p->feet : entered ? in : p->field, sizeof t->map_pos);
        if (here && t->same_map) t->dist = hypotf(hypotf(p->feet[0] - me[0], p->feet[1] - me[1]), p->feet[2] - me[2]);
    }
    plat_mutex_unlock(&g_lock);
    return n;
}
