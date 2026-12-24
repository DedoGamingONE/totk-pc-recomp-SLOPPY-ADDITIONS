// One short command queued at a time. Never use a waypoint as a teleport target.
// Approval only releases a locally initiated request for the same player and token.
typedef struct {
    float point[3];
    int kind;
    uint64_t expires, request_until;
    unsigned token;
} Social;
static Social social[COOP_PLAYERS];
static char command[96], emote_cmd[24];
static int target = -1, approved = -1;
static unsigned serial;
static uint64_t deadline;

// Emotes: local gestures are validated on the game thread, expire after three
// seconds and are cancelled by damage, movement or going down.
static unsigned emote_id[COOP_PLAYERS], emote_until[COOP_PLAYERS];
static volatile int emote_req, emote_wheel_open;
static unsigned local_emote, local_emote_until;
static int local_emote_life;
static float local_emote_pos[3];
static const char *const emote_names[] = {"", "Wave", "Cheer", "Bow", "Point", "Laugh"};
static const char *const emote_messages[] = {"", "waves", "cheers", "bows", "points", "laughs"};

static void reset_social(void) {
    memset(social, 0, sizeof social);
    command[0] = emote_cmd[0] = 0;
    target = approved = -1;
    deadline = 0;
    local_emote = local_emote_until = 0;
    __atomic_store_n(&emote_req, 0, __ATOMIC_RELEASE);
    __atomic_store_n(&emote_wheel_open, 0, __ATOMIC_RELEASE);
    for (int i = 0; i < COOP_PLAYERS; i++)
        __atomic_store_n(&emote_id[i], 0, __ATOMIC_RELAXED), __atomic_store_n(&emote_until[i], 0, __ATOMIC_RELEASE);
}

void coop_forget(int id) {
    plat_mutex_lock(&lk);
    memset(&social[id], 0, sizeof social[id]);
    if (target == id || approved == id) approved = target = -1;
    incoming[id].n = 0;
    leave_channel(id);
    plat_mutex_unlock(&lk);
    if (id >= 0 && id < COOP_PLAYERS) {
        __atomic_store_n(&emote_id[id], 0, __ATOMIC_RELAXED);
        __atomic_store_n(&emote_until[id], 0, __ATOMIC_RELEASE);
    }
}

const char *coop_emote_name(int gesture) {
    return gesture >= 1 && gesture <= 5 ? emote_names[gesture] : "";
}

int coop_emote_request(int gesture) {
    if (gesture < 0 || gesture > 5) return 0;
    __atomic_store_n(&emote_req, gesture + 1, __ATOMIC_RELEASE);
    return 1;
}

int coop_emote_state(int id) {
    if (id < 0 || id >= COOP_PLAYERS) return 0;
    uint64_t until = __atomic_load_n(&emote_until[id], __ATOMIC_ACQUIRE);
    return until > plat_now_ms() ? (int)__atomic_load_n(&emote_id[id], __ATOMIC_RELAXED) : 0;
}

int coop_emote_wheel_active(void) { return __atomic_load_n(&emote_wheel_open, __ATOMIC_ACQUIRE); }

static void emote_send(int gesture) {
    plat_mutex_lock(&lk);
    snprintf(emote_cmd, sizeof emote_cmd, "G0 %d", gesture);
    plat_mutex_unlock(&lk);
}

void coop_emote_tick(void) {
    int req = __atomic_exchange_n(&emote_req, 0, __ATOMIC_ACQ_REL);
    uint64_t now = plat_now_ms();
    int players = 0;
    int online = coop_net_state(&players) == COOP_NET_ONLINE && players > 1;
    if (req == 1) {
        if (local_emote && online) emote_send(0);
        local_emote = local_emote_until = 0;
    } else if (req >= 2) {
        int gesture = req - 1;
        float pos[3];
        int life = -1;
        if (online && game_player_pos(pos) && game_player_life(&life, NULL)) {
            emote_send(gesture);
            local_emote = (unsigned)gesture, local_emote_until = now + 3000;
            local_emote_life = life;
            memcpy(local_emote_pos, pos, sizeof local_emote_pos);
        }
    }
    if (!local_emote) return;
    if (!online || now >= local_emote_until) {
        local_emote = local_emote_until = 0;
        return;
    }
    int cancel = coop_down_token() || coop_death_active();
    float pos[3];
    int life = -1;
    if (!cancel && game_player_pos(pos)) {
        float dx = pos[0] - local_emote_pos[0], dy = pos[1] - local_emote_pos[1], dz = pos[2] - local_emote_pos[2];
        if (dx * dx + dy * dy + dz * dz > 2.25f) cancel = 1;
    }
    if (!cancel && game_player_life(&life, NULL) && life >= 0 && life < local_emote_life) cancel = 1;
    if (cancel) {
        emote_send(0);
        local_emote = local_emote_until = 0;
    }
}

static void mark_locked(int id, int kind, const float *pos) {
    Social *p = &social[id];
    memcpy(p->point, pos, sizeof p->point);
    p->kind = kind;
    p->expires = plat_now_ms() + (kind == 1 ? 15000 : 600000);
}

int coop_mark(int kind) {
    float pos[3] = {0};
    int me = coop_self();
    if (me < 0 || me >= COOP_PLAYERS || (kind && !coop_own_map_pos(pos))) return 0;
    plat_mutex_lock(&lk);
    int ok = !command[0];
    if (ok) {
        mark_locked(me, kind, pos);
        snprintf(command, sizeof command, "M%d %.1f %.1f %.1f", kind, pos[0], pos[1], pos[2]);
    }
    plat_mutex_unlock(&lk);
    return ok;
}

int coop_marks(float xyz[][3], int *owners, int *kind) {
    int n = 0;
    plat_mutex_lock(&lk);
    for (int i = 0; i < COOP_PLAYERS; i++) {
        Social *p = &social[i];
        if (!p->kind || plat_now_ms() >= p->expires) continue;
        memcpy(xyz[n], p->point, sizeof p->point);
        owners[n] = i;
        kind[n++] = p->kind;
    }
    plat_mutex_unlock(&lk);
    return n;
}

int coop_requested(int id) {
    plat_mutex_lock(&lk);
    int ok = social[id].request_until > plat_now_ms();
    plat_mutex_unlock(&lk);
    return ok;
}

int coop_request(int id, char action) {
    if (id < 0 || id >= COOP_PLAYERS || id == coop_self()) return 0;
    plat_mutex_lock(&lk);
    Social *p = &social[id];
    uint64_t now = plat_now_ms();
    int ok = !command[0] && (action == 'R' || now < p->request_until);
    if (ok) {
        if (action == 'R') {
            target = id;
            approved = -1;
            deadline = now + 30000;
            serial++;
            message("Travel", "Request sent. Waiting for approval for 30 seconds.");
        } else p->request_until = 0;
        snprintf(command, sizeof command, "%c%d %08x", action, id, action == 'R' ? serial : p->token);
    }
    plat_mutex_unlock(&lk);
    return ok;
}

int coop_destination(void) {
    plat_mutex_lock(&lk);
    int id = plat_now_ms() < deadline ? approved : -1;
    approved = -1;
    plat_mutex_unlock(&lk);
    return id;
}

static void social_receive(int id, const char *name, const char *s) {
    if (strlen(s) < 3 || s[1] < '0' || s[1] > '4' || s[2] != ' ') return;
    int who = s[1] - '0';
    if (*s == 'G') {
        if (who != 0 || strlen(s + 3) != 1 || s[3] < '0' || s[3] > '5') return;
        int gesture = s[3] - '0';
        __atomic_store_n(&emote_id[id], (unsigned)gesture, __ATOMIC_RELAXED);
        __atomic_store_n(&emote_until[id], gesture ? plat_now_ms() + 3000 : 0, __ATOMIC_RELEASE);
        rt_log("coop: emote from player %d: %d (%s)", id, gesture, gesture ? emote_names[gesture] : "cancel");
        if (gesture) message(name, emote_messages[gesture]);
        return;
    }
    if (*s == 'M') {
        float pos[3];
        if (who > 2 || sscanf(s + 3, "%f %f %f", pos, pos+1, pos+2) != 3) return;
        for (int i = 0; i < 3; i++) if (!(pos[i] >= -20000 && pos[i] <= 20000)) return;
        mark_locked(id, who, pos);
        if (who) message(name, who == 1 ? "Pinged the map" : "Shared a waypoint");
        return;
    }
    if (*s == 'T') { coop_trade_receive(id, s); return; }
    if (who != coop_self() || strlen(s+3) != 8 || strspn(s+3, hex) != 8) return;
    unsigned token = (unsigned)strtoul(s+3, NULL, 16);
    uint64_t now = plat_now_ms();
    if (*s == 'R') {
        social[id].request_until = now + 30000;
        social[id].token = token;
        message(name, "Wants to teleport to you. Accept or decline in F1 > Online.");
    } else if ((*s == 'A' || *s == 'D') && id == target && now < deadline && token == serial) {
        target = -1;
        if (*s == 'A') approved = id;
        message(name, *s == 'A' ? "Travel approved" : "Travel declined");
    }
}
