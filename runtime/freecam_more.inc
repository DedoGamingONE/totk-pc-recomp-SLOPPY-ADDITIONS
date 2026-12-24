// The free camera's subject, walls and recorded flight. freecam.c includes this once, below the path state P and
// link_centre; the arithmetic is in freecam_math.h and freecam_flight.h.
//
// Subject: who follow, aim, orbit, the dolly zoom and the focus work on. Link, or a creature or person the player locked
// on to: the one nearest to the middle of the picture that no wall hides. An ActorRef stays safe when the game takes the
// actor away; the camera is Link's again then. Locking on without follow or orbit aims, as it would show nothing else.

#define SUBJECT_FAR_M 150.0
#define SUBJECT_CONE_DEG 15.0
#define SUBJECT_GONE_NS 500000000ull
#define WALL_ROOM_M 0.3        // the camera keeps this far from every face; the game's near plane is nearer than that

static struct {
    PlatMutex lock;
    ActorRef ref;
    char name[64], shown[96];
    double height;             // from its feet to what the camera looks at
    int on;
    uint64_t asked, missing;   // when the player asked for one (0: not); since when the actor cannot be found
    double was[3];             // where it was last seen
} S = {.lock = PLAT_MUTEX_INIT};
static unsigned subject_edits;   // atomic: grows when the subject becomes another one

// How high its chest or head is. The game's own bounds are not known here, so by kind; TOTK_FREECAM_AIM_HEIGHT adds to it.
static double subject_height(const char *name) {
    static const struct { const char *start; double m; } h[] = {
        {"Enemy_Giant", 3.5}, {"Enemy_Golem_Little", 0.4}, {"Enemy_Golem", 3.0}, {"Enemy_Sandworm", 3.0},
        {"Enemy_Lynel", 2.0}, {"Enemy_Chuchu", 0.5}, {"Enemy_Keese", 0.2}, {"Enemy_", 1.1}, {"GameRomHorse", 1.4},
        {"Animal_Horse", 1.4}, {"Npc_", 1.2}, {"UMii_", 1.2}, {"Animal_", 0.5},
    };
    for (size_t i = 0; i < sizeof h / sizeof *h; i++)
        if (!strncmp(name, h[i].start, strlen(h[i].start))) return h[i].m;
    return 1.0;
}

// Fish and insects are left out: too small to see and nearly everywhere, they would be caught in place of the one meant
static int subject_kind(const ActorInfo *a) {
    if (!strncmp(a->name, "Animal_Fish", 11) || !strncmp(a->name, "Animal_Insect", 13)) return 0;
    return a->kind == ACTOR_ENEMY || a->kind == ACTOR_NPC || a->kind == ACTOR_ANIMAL || !strncmp(a->name, "GameRomHorse", 12) ||
           !strncmp(a->name, "UMii_", 5);
}

// The name the game shows for it, from the spawner's list; the actor's own otherwise, such as
// Hateno Village for Npc_HatenoVillage010
static void subject_label(const char *actor, char *out, size_t cap) {
    for (int c = 0; c < spawner_category_count(); c++)
        for (int i = 0; i < spawner_item_count(c); i++)
            if (!strcmp(spawner_item_actor(c, i), actor)) {
                snprintf(out, cap, "%s", spawner_item_names(c)[i]);
                return;
            }
    const char *cut = strchr(actor, '_');
    size_t n = 0;
    for (const char *p = cut ? cut + 1 : actor; *p && n + 2 < cap; p++) {
        if (n && *p >= 'A' && *p <= 'Z' && p[-1] >= 'a' && p[-1] <= 'z') out[n++] = ' ';
        out[n++] = *p == '_' ? ' ' : *p;
    }
    while (n > 1 && (out[n - 1] == ' ' || (out[n - 1] >= '0' && out[n - 1] <= '9'))) n--;
    out[n] = 0;
}

static void subject_drop(void) {   // under S.lock
    if (!S.on) return;
    S.on = 0;
    __atomic_add_fetch(&subject_edits, 1, __ATOMIC_ACQ_REL);
}

int freecam_subject_locked(void) { return __atomic_load_n(&S.on, __ATOMIC_ACQUIRE); }

// What the camera's extras centre on: the locked-on actor, else Link. A short gap (an actor that cannot be read for a
// moment) keeps the last place.
static int subject_centre(double out[3]) {
    double lift = clampd(cfg_double("TOTK_FREECAM_AIM_HEIGHT"), -2.0, 5.0);
    plat_mutex_lock(&S.lock);
    if (S.on) {
        ActorInfo a;
        uint64_t now = plat_now_ns();
        if (actors_find(S.ref, &a) && isfinite(a.pos[0] + a.pos[1] + a.pos[2])) {
            S.missing = 0;
            S.was[0] = a.pos[0], S.was[1] = a.pos[1] + S.height, S.was[2] = a.pos[2];
        } else if (!S.missing) {
            S.missing = now;
        } else if (now - S.missing > SUBJECT_GONE_NS) {
            rt_log("freecam: %s is gone, back to Link", S.name);
            menu_toast(UI_FREECAM_LOCK_GONE, 2000);
            subject_drop();
        }
    }
    int have = S.on;
    if (have) memcpy(out, S.was, sizeof S.was);
    plat_mutex_unlock(&S.lock);
    if (!have && !link_centre(out)) return 0;
    out[1] += lift;
    return 1;
}

int freecam_subject_toggle(void) {
    if (freecam_state() == FREECAM_OFF) return 0;
    plat_mutex_lock(&S.lock);
    S.asked = plat_now_ns();
    plat_mutex_unlock(&S.lock);
    return 1;
}

static int game_ray(void *ctx, const double from[3], const double to[3], double hit[3], double normal[3]) {
    float a[3], b[3], h[3], n[3];
    for (int k = 0; k < 3; k++) a[k] = (float)from[k], b[k] = (float)to[k];
    if (!map_travel_ray_face((Cpu *)ctx, a, b, h, n)) return 0;
    for (int k = 0; k < 3; k++) hit[k] = h[k], normal[k] = n[k];
    return 1;
}

// At the pad read, on the game's thread: looks for the actor the player asked for in a list read after the press.
void freecam_subject_guest(Cpu *c) {
    static ActorInfo list[4096];
    uint64_t asked = __atomic_load_n(&S.asked, __ATOMIC_ACQUIRE);
    if (!asked) return;
    actors_want(ACTORS_LIST);
    if (plat_now_ns() - asked < 150000000ull) return;   // the list is read ten times a second
    FreecamTelemetry tm;
    freecam_get_telemetry(&tm);
    double eye[3] = {tm.pos[0], tm.pos[1], tm.pos[2]}, fwd[3], best = cos(SUBJECT_CONE_DEG * M_PI / 180.0);
    dir_from(tm.yaw_deg * M_PI / 180.0, tm.pitch_deg * M_PI / 180.0, fwd);
    int n = tm.started ? actors_list(list, 4096) : 0, found = -1;
    for (int i = 0; i < n; i++) {
        const ActorInfo *a = &list[i];
        if (!subject_kind(a)) continue;
        double at[3] = {a->pos[0], a->pos[1] + subject_height(a->name), a->pos[2]};
        double d[3] = {at[0] - eye[0], at[1] - eye[1], at[2] - eye[2]}, len = sqrt(fcm_dot(d, d)), hit[3], face[3];
        if (!(len > 0.5 && len < SUBJECT_FAR_M) || fcm_dot(d, fwd) / len <= best) continue;
        if (game_ray(c, eye, at, hit, face)) {   // a wall well before it hides it; its own body may be solid
            double w[3] = {hit[0] - eye[0], hit[1] - eye[1], hit[2] - eye[2]};
            if (sqrt(fcm_dot(w, w)) < len - 2.5) continue;
        }
        best = fcm_dot(d, fwd) / len, found = i;
    }
    char shown[96] = "";
    if (found >= 0) subject_label(list[found].name, shown, sizeof shown);
    plat_mutex_lock(&S.lock);
    S.asked = 0;
    int was = S.on;
    if (found >= 0 && !(was && list[found].ref.slot == S.ref.slot && list[found].ref.id == S.ref.id)) {
        const ActorInfo *a = &list[found];
        S.ref = a->ref, S.height = subject_height(a->name), S.missing = 0, S.on = 1;
        S.was[0] = a->pos[0], S.was[1] = a->pos[1] + S.height, S.was[2] = a->pos[2];
        snprintf(S.name, sizeof S.name, "%s", a->name);
        snprintf(S.shown, sizeof S.shown, "%s", shown);
        __atomic_add_fetch(&subject_edits, 1, __ATOMIC_ACQ_REL);
        rt_log("freecam: locked on to %s (%s) at %.1f %.1f %.1f", a->name, shown, a->pos[0], a->pos[1], a->pos[2]);
        menu_toast_name(UI_FREECAM_LOCKED, S.shown, 1500);
    } else {   // the same one again, or nobody: back to Link
        subject_drop();
        if (was) rt_log("freecam: back to Link");
        menu_toast(was ? UI_FREECAM_LOCK_LINK : UI_FREECAM_LOCK_NONE, 2000);
    }
    plat_mutex_unlock(&S.lock);
}

// ---- walls: the game's own raycast, in the camera's step

static struct { uint64_t since, ns, worst; int steps, met; } walls;

static void walls_keep(Cpu *c, const double was[3], double to[3], const double *around) {
    double wish = fcm_apart(was, to);
    if (!around && wish < 1e-5) return;   // standing still
    uint64_t t0 = plat_now_ns();
    int met = around ? fcm_reach(game_ray, c, around, to, WALL_ROOM_M) : fcm_slide(game_ray, c, was, to, WALL_ROOM_M);
    // Pressed into a corner it would tremble between the faces, a few millimetres each step
    if (met && !around && fcm_apart(was, to) < 0.25 * wish) memcpy(to, was, 3 * sizeof *to);
    uint64_t took = plat_now_ns() - t0;
    walls.ns += took, walls.steps++, walls.met += met;
    if (took > walls.worst) walls.worst = took;
    if (!walls.since) walls.since = t0;
    if (t0 - walls.since > 10000000000ull) {
        rt_log("freecam: walls: %d looks, %d met one, %.1f us each, %.1f us at most", walls.steps, walls.met,
               walls.ns / 1e3 / walls.steps, walls.worst / 1e3);
        memset(&walls, 0, sizeof walls);
    }
}

// ---- the recorded flight: one, kept in freecam-flight.txt

static struct {
    PlatMutex lock;
    FcfSample s[FCF_MAX];
    int n, recording, playing, read;
    double at;       // seconds into the recording or the playback
    uint64_t last;   // the last step's time while recording
} F = {.lock = PLAT_MUTEX_INIT};

static void flight_load(void) {   // under F.lock, once
    if (F.read) return;
    F.read = 1;
    FILE *f = fopen("freecam-flight.txt", "r");
    if (!f) return;
    char line[256];
    while (fgets(line, sizeof line, f)) {
        double t, x, y, z, yaw, pitch, roll, fov;
        if (sscanf(line, "%lf %lf %lf %lf %lf %lf %lf %lf", &t, &x, &y, &z, &yaw, &pitch, &roll, &fov) != 8) continue;
        if (!isfinite(t + x + y + z + yaw + pitch + roll + fov) || (F.n ? t <= F.s[F.n - 1].t : t < 0)) continue;
        FcKey k = {{x, y, z}, yaw * M_PI / 180.0, clampd(pitch, -PITCH_MAX_DEG, PITCH_MAX_DEG) * M_PI / 180.0,
                   roll * M_PI / 180.0, clampd(fov, FOV_MIN_DEG, FOV_MAX_DEG)};
        if (!fcf_add(F.s, &F.n, t, &k)) break;
    }
    fclose(f);
    if (F.n < 2) F.n = 0;
}

static int flight_save(void) {   // under F.lock
    FILE *f = fopen("freecam-flight.txt", "w");
    if (!f) return 0;
    fprintf(f, "# TotK Recomp free camera flight (seconds pos_x pos_y pos_z yaw_deg pitch_deg roll_deg fov_deg)\n");
    for (int i = 0; i < F.n; i++)
        fprintf(f, "%.4f %.4f %.4f %.4f %.4f %.4f %.4f %.3f\n", F.s[i].t, F.s[i].pos[0], F.s[i].pos[1], F.s[i].pos[2],
                F.s[i].yaw * 180.0 / M_PI, F.s[i].pitch * 180.0 / M_PI, F.s[i].roll * 180.0 / M_PI, F.s[i].fov_deg);
    int ok = !ferror(f);
    return !fclose(f) && ok;
}

static void flight_stop(void) {   // the end of a recording, under F.lock
    F.recording = 0;
    F.n = fcf_trim(F.s, F.n);
    if (F.n < 2) {   // nothing flown: the flight on disk stays, and is read again
        F.n = 0, F.read = 0;
        flight_load();
        menu_toast(UI_FREECAM_FLIGHT_EMPTY, 2500);
        return;
    }
    int ok = flight_save();
    rt_log("freecam: flight of %.1f s recorded, %d samples%s", F.s[F.n - 1].t, F.n, ok ? "" : "; could not write freecam-flight.txt");
    menu_toast_value(UI_FREECAM_FLIGHT_DONE, F.s[F.n - 1].t, 2000);
}

int freecam_flight_record(int on) {
    if (on && (!freecam_available() || freecam_state() == FREECAM_OFF)) return 0;
    plat_mutex_lock(&F.lock);
    if (on && !F.recording) {
        F.read = 1, F.n = 0, F.at = 0, F.last = 0, F.playing = 0, F.recording = 1;
        menu_toast(UI_FREECAM_FLIGHT_REC, 1500);
        rt_log("freecam: flight recording");
    } else if (!on && F.recording) {
        flight_stop();
    }
    plat_mutex_unlock(&F.lock);
    return 1;
}

int freecam_flight_play(int on) {
    if (on && !freecam_available()) return 0;
    if (on) freecam_path_play(0);
    FreecamFlightInfo have;
    freecam_flight_info(&have);
    if (on && (have.seconds > 0 || have.recording) && freecam_state() == FREECAM_OFF)
        freecam_set_state(FREECAM_MOVE);   // before the flight plays: more_end stops one while the camera is off
    plat_mutex_lock(&F.lock);
    if (F.recording) flight_stop();
    flight_load();
    int ok = !on || F.n >= 2;
    F.playing = on && ok, F.at = 0;
    if (F.playing) rt_log("freecam: flight plays, %.1f s", F.s[F.n - 1].t);
    plat_mutex_unlock(&F.lock);
    return ok;
}

void freecam_flight_info(FreecamFlightInfo *out) {
    plat_mutex_lock(&F.lock);
    flight_load();
    *out = (FreecamFlightInfo){F.recording, F.playing, F.at, F.n >= 2 ? F.s[F.n - 1].t : 0.0};
    plat_mutex_unlock(&F.lock);
}

// The flight's next pose dt seconds on; 0 when it does not play
static int flight_step(double dt, FcKey *out) {
    if (!__atomic_load_n(&F.playing, __ATOMIC_ACQUIRE)) return 0;
    double smooth = clampd(cfg_double("TOTK_FREECAM_FLIGHT_SMOOTH"), 0.0, 2.0);
    plat_mutex_lock(&F.lock);
    int ok = F.playing && F.n >= 2;
    if (ok) {
        fcf_eval(F.s, F.n, F.at, smooth, out);
        if (F.at >= F.s[F.n - 1].t) F.playing = 0;
        F.at += dt;
    }
    plat_mutex_unlock(&F.lock);
    return ok;
}

// After each step: the pose goes into the recording. Time does not run while the game stands still (a load, a hitch).
static void flight_take(uint64_t now) {
    if (!__atomic_load_n(&F.recording, __ATOMIC_ACQUIRE)) return;
    FcKey k = {{fc.pos[0], fc.pos[1], fc.pos[2]}, fc.yaw, fc.pitch, fc.roll, fc.fov_deg > 0.5 ? fc.fov_deg : fc.game_fov_deg};
    plat_mutex_lock(&F.lock);
    if (F.recording) {
        if (F.last) F.at += fmin((now - F.last) / 1e9, STEP_MAX_S);
        F.last = now;
        if (!fcf_add(F.s, &F.n, F.at, &k)) flight_stop();   // the longest flight
    }
    plat_mutex_unlock(&F.lock);
}

// The free camera is off: a lock ends with the flight it was made in, and so does a recording
static void more_end(void) {
    plat_mutex_lock(&S.lock);
    S.asked = 0;
    subject_drop();
    plat_mutex_unlock(&S.lock);
    plat_mutex_lock(&F.lock);
    if (F.recording) flight_stop();
    F.playing = 0;
    plat_mutex_unlock(&F.lock);
}

void freecam_readout(FreecamReadout *out) {
    memset(out, 0, sizeof *out);
    double at[3];
    freecam_get_telemetry(&out->tm);
    if (!out->tm.started) return;
    out->has_subject = subject_centre(at);
    for (int k = 0; k < 3; k++) at[k] -= out->tm.pos[k];
    if (out->has_subject) out->distance = sqrt(fcm_dot(at, at));
    plat_mutex_lock(&S.lock);
    if (S.on) snprintf(out->subject, sizeof out->subject, "%s", S.shown);
    plat_mutex_unlock(&S.lock);
}

// The rest of the input script's PATH line, for tests
static int more_command(const char *what, double a) {
    char v[32];
    snprintf(v, sizeof v, "%g", a);
    if (!strcmp(what, "lock")) return freecam_subject_toggle();
    if (!strcmp(what, "record")) return freecam_flight_record(a != 0);
    if (!strcmp(what, "replay")) return freecam_flight_play(a != 0);
    static const char *const set[][2] = {{"walls", "TOTK_FREECAM_WALLS"}, {"smooth", "TOTK_FREECAM_FLIGHT_SMOOTH"},
                                         {"readout", "TOTK_FREECAM_READOUT"}, {"orbit", "TOTK_FREECAM_ORBIT"},
                                         {"follow", "TOTK_FREECAM_FOLLOW"}, {"aim", "TOTK_FREECAM_LOOK_AT"}};
    for (size_t i = 0; i < sizeof set / sizeof *set; i++)
        if (!strcmp(what, set[i][0])) return cfg_set(set[i][1], v), 1;
    if (strcmp(what, "status")) return 0;
    FreecamReadout r;
    FreecamFlightInfo f;
    freecam_readout(&r), freecam_flight_info(&f);
    rt_log("freecam: camera %.2f %.2f %.2f yaw %.1f pitch %.1f, %s %.2f m away, focus %.2f m, flight %s %.2f of %.2f s",
           r.tm.pos[0], r.tm.pos[1], r.tm.pos[2], r.tm.yaw_deg, r.tm.pitch_deg, *r.subject ? r.subject : "Link", r.distance,
           freecam_link_depth(), f.recording ? "recording" : f.playing ? "playing" : "not playing", f.at, f.seconds);
    return 1;
}
