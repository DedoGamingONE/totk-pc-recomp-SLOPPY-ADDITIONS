// The photo tools' parts that need no game: the free camera's arithmetic (runtime/freecam_math.h, freecam_path.h) and the screenshot's
// steps and crop (runtime/screenshot.c, included below with a clock and settings of its own). tests/photo_tools_check.py
// builds and runs this file.
#include <assert.h>
#include <stdarg.h>
#include <string.h>
#include "../runtime/screenshot.c"
#include "../runtime/freecam_math.h"
#include "../runtime/freecam_path.h"

static const char *crop = "off";
static double timer;
static int hide, clean = 1, toasts, last_count;
static uint64_t now = 5000000000ull;

const char *cfg_value(const char *k) { return strstr(k, "CROP") ? crop : "window"; }
double cfg_double(const char *k) { (void)k; return timer; }
int cfg_bool(const char *k) { return strstr(k, "HIDE_HUD") ? hide : clean; }
uint64_t plat_now_ns(void) { return now; }
uint64_t plat_unix_time_ns(void) { return now; }
int plat_localtime(int64_t s, struct tm *t) { (void)s; memset(t, 0, sizeof *t); return 1; }
void plat_local_time(struct tm *t) { memset(t, 0, sizeof *t); }
int plat_exe_path(char *out, size_t cap) { snprintf(out, cap, "game/totk.exe"); return 1; }
void plat_file_mkdir_p(const char *p) { (void)p; }
int plat_open_folder(const char *p) { (void)p; return 1; }
void rt_log(const char *f, ...) { (void)f; }
void menu_toast(int id, int ms) { (void)id, (void)ms; }
void menu_toast_value(int id, double v, int ms) { assert(id == UI_SCREENSHOT_COUNTDOWN), (void)ms, last_count = (int)v, toasts++; }

static void crop_is(const char *name, int w, int h, int x, int y, int cw, int ch) {
    int r[4];
    crop = name;
    int cuts = screenshot_crop(w, h, r);
    assert(r[0] == x && r[1] == y && r[2] == cw && r[3] == ch);
    assert(cuts == (cw != w || ch != h));
}

// Presents at 60 a second until one is saved; how many that took, and how many of them left the HUD out.
static int presents(int *without_hud) {
    char path[512];
    for (int n = 1; n < 2000; n++) {
        now += 16666667;
        if (screenshot_pending(path, sizeof path)) {
            assert(!strncmp(path, "game/screenshots/", 17) && screenshot_taking() && !screenshot_hides_hud());
            screenshot_request();   // a press while a picture is being saved asks for the next one
            screenshot_saved(1, path);
            assert(!screenshot_taking());
            g_state = SHOT_IDLE;
            return n;
        }
        *without_hud += screenshot_hides_hud();
    }
    return -1;
}

// Plays an even path: its slowest and fastest metres a second go to speed, and when it passes key number `key` (0..1)
// comes back. Every key is passed at its own pose, no angle runs past a key's, and nothing jumps.
static double path_run(const FcKey *k, int n, double seconds, double speed[2], int key) {
    static FcPlan plan;
    fcp_plan(k, n, seconds, &plan);
    assert(plan.n == n && plan.start[0] == 0 && fabs(plan.start[n - 1] - 1) < 1e-12);
    enum { FRAMES = 4000 };
    FcKey a, b;
    double gap[3];
    for (int i = 0; i < n; i++) {
        fcp_even_eval(k, &plan, plan.start[i], &a);
        fcp_gap(&a, &k[i], gap);
        assert(gap[0] < 1e-6 && gap[1] < 1e-6 && gap[2] < 1e-6 && (!i || plan.start[i] > plan.start[i - 1]));
    }
    fcp_even_eval(k, &plan, 0, &a);
    speed[0] = 1e9, speed[1] = 0;
    for (int f = 1; f <= FRAMES; f++) {
        fcp_even_eval(k, &plan, f / (double)FRAMES, &b);
        fcp_gap(&a, &b, gap);
        a = b;
        double v = gap[0] * FRAMES / seconds;
        speed[0] = fmin(speed[0], v), speed[1] = fmax(speed[1], v);
        assert(gap[1] < 0.02 && gap[2] < 0.5);
    }
    return plan.start[key];
}

static void path_checks(void) {
    double v[2];
    // keys 2, 40 and 6 metres apart round a corner: one speed all along and no way back
    FcKey far_apart[4] = {{{0, 0, 0}, 0, 0, 0, 0}, {{0, 0, 2}, 0, 0, 0, 0}, {{0, 3, 42}, 0.3, 0, 0, 0}, {{5, 3, 45}, 0.6, 0.1, 0, 0}};
    double before = path_run(far_apart, 4, 20, v, 1);
    assert(v[1] / v[0] < 1.05 && before > 0.02 && before < 0.08);
    FcPlan plan;
    fcp_plan(far_apart, 4, 20, &plan);
    double z = 0;
    for (int f = 0; f <= 1000; f++) {
        FcKey at;
        fcp_even_eval(far_apart, &plan, f / 1000.0, &at);
        assert(at.pos[2] >= z - 1e-9 && at.yaw > -1e-9 && at.yaw < 0.6 + 1e-9);
        z = at.pos[2];
    }
    // every stretch the same: even and uneven are the same path
    FcKey line[4] = {{{0, 0, 0}, 0, 0, 0, 0}, {{0, 0, 9}, 0, 0, 0, 0}, {{0, 0, 18}, 0, 0, 0, 0}, {{0, 0, 27}, 0, 0, 0, 0}};
    before = path_run(line, 4, 10, v, 1);
    assert(fabs(before - 1 / 3.0) < 0.01 && v[1] / v[0] < 1.02);
    // a turn on the spot between two flights gets time of its own
    FcKey turn[4] = {{{0, 0, 0}, 0, 0, 0, 0}, {{0, 0, 30}, 0, 0, 0, 0}, {{0, 0, 30}, 2, 0, 0, 0}, {{30, 0, 30}, 2, 0, 0, 0}};
    path_run(turn, 4, 12, v, 1);
    // the same pose twice is a pause of an equal share
    FcKey stop[4] = {{{0, 0, 0}, 0, 0, 0, 0}, {{0, 0, 30}, 0, 0, 0, 0}, {{0, 0, 30}, 0, 0, 0, 0}, {{0, 0, 40}, 0, 0, 0, 0}};
    double share = path_run(stop, 4, 12, v, 2) - path_run(stop, 4, 12, v, 1);
    assert(fabs(share - 1 / 3.0) < 1e-6);
    // turning alone, zooming alone, and nothing at all still play over the whole time
    FcKey pan[2] = {{{1, 1, 1}, 3, 0, 0, 0}, {{1, 1, 1}, -3, 0, 0, 0}}, zoom[2] = {{{1, 1, 1}, 0, 0, 0, 20}, {{1, 1, 1}, 0, 0, 0, 90}};
    FcKey still[2] = {{{1, 1, 1}, 0, 0, 0, 0}, {{1, 1, 1}, 0, 0, 0, 0}};
    path_run(pan, 2, 5, v, 1), path_run(zoom, 2, 5, v, 1), path_run(still, 2, 5, v, 1);
    FcPlan none;
    fcp_plan(pan, 1, 5, &none);
    assert(!none.n);
    // the longest path a player can record
    FcKey many[FCP_MAX_KEYS];
    for (int i = 0; i < FCP_MAX_KEYS; i++) many[i] = (FcKey){{40 * sin(i * 0.4), i * 0.5, 40 * cos(i * 0.4)}, i * 0.4, 0, 0, 50};
    path_run(many, FCP_MAX_KEYS, 120, v, 30);
    assert(v[1] / v[0] < 1.1);
}

// Keys with a time and a curve of their own (fcp_sequence)
static void sequence_checks(void) {
    static FcPlan plan;
    FcKey k[5] = {{{0, 0, 0}, 0, 0, 0, 0, 0, 0}, {{0, 0, 10}, 0.5, 0.1, 0, 40, 0, 0}, {{8, 2, 30}, 1.2, 0, 0.2, 60, 0, 0},
                  {{30, 2, 30}, 3, 0, 0, 0, 0, 0}, {{40, 0, 20}, -3, 0, 0, 0, 0, 0}}, a, b;
    double gap[3];
    // no time, no curve: playback as it was before keys had them, for each of the four setting pairs
    for (int mode = 0; mode < 4; mode++) {
        static FcPlan old;
        int even = mode & 1, ease = mode >> 1;
        fcp_sequence(k, 5, 10, even, ease, &plan), fcp_plan(k, 5, 10, &old);
        assert(!plan.timed && plan.seconds == 10);
        for (int f = 0; f <= 500; f++) {
            double u = f / 500.0;
            fcp_sequence_at(k, &plan, u * 10, &a);
            if (ease) u = u * u * (3.0 - 2.0 * u);
            if (even) fcp_even_eval(k, &old, u, &b);
            else fcp_eval(k, 5, u, &b);
            fcp_gap(&a, &b, gap);
            assert(gap[0] < 1e-9 && gap[1] < 1e-9 && gap[2] < 1e-9);
        }
        for (int i = 0; i < 5; i++) {
            fcp_sequence_at(k, &plan, fcp_key_second(&plan, i), &a), fcp_gap(&a, &k[i], gap);
            assert(gap[0] < 1e-5 && gap[1] < 1e-5);
        }
    }
    // every curve on every stretch: each key at its own second, no jump except at a cut, the view never past a key's
    const double secs[5] = {2, 5, 0, 1.5, 0};
    for (int i = 0; i < 5; i++) k[i].seconds = secs[i];
    for (int mode = 0; mode < 4; mode++) for (int curve = 0; curve < FCP_CURVES; curve++) for (int at = 0; at < 5; at++) {
        for (int i = 0; i < 5; i++) k[i].curve = i == at || at == 4 ? curve : FCP_SMOOTH;
        fcp_sequence(k, 5, 8, mode & 1, mode >> 1, &plan);
        assert(plan.timed && fabs(fcp_key_second(&plan, 1) - 2) < 1e-9 && fabs(fcp_key_second(&plan, 2) - 7) < 1e-9);
        assert(fabs(plan.seconds - fcp_key_second(&plan, 3) - 1.5) < 1e-9);
        for (int i = 0; i < 5; i++) {
            fcp_sequence_at(k, &plan, fcp_key_second(&plan, i), &a), fcp_gap(&a, &k[i], gap);
            assert(gap[0] < 1e-5 && gap[1] < 1e-5);
        }
        enum { N = 4000 };
        fcp_sequence_at(k, &plan, 0, &a);
        for (int f = 1; f <= N; f++) {
            double now = plan.seconds * f / N;
            fcp_sequence_at(k, &plan, now, &b), fcp_gap(&a, &b, gap);
            int cut = 0;
            for (int i = 1; i < 5; i++) cut |= k[i - 1].curve == FCP_HOLD && fabs(now - fcp_key_second(&plan, i)) < 2 * plan.seconds / N;
            assert(cut || (gap[0] < 0.2 && gap[1] < 0.03));
            a = b;
        }
    }
    // smooth: the speed goes on through a key between a slow and a fast stretch, and eased ends start and stop softly
    for (int i = 0; i < 5; i++) k[i].curve = FCP_SMOOTH;
    fcp_sequence(k, 5, 8, 1, 1, &plan);
    const double h = 1e-3;
    for (int i = 0; i < 5; i++) {
        double v[2] = {0};
        for (int side = 0; side < 2; side++) {
            double t = fcp_key_second(&plan, i) + (side ? 0 : -h);
            fcp_sequence_at(k, &plan, t, &a), fcp_sequence_at(k, &plan, t + h, &b), fcp_gap(&a, &b, gap);
            v[side] = gap[0] / h;
        }
        if (i == 0 || i == 4) assert(v[i == 0] < 0.1);
        else assert(fabs(v[0] - v[1]) < 0.15 && v[0] > 0.5);
    }
    // hold stands still until the cut
    k[1].curve = FCP_HOLD;
    fcp_sequence(k, 5, 8, 1, 0, &plan);
    fcp_sequence_at(k, &plan, 6.99, &a), fcp_gap(&a, &k[1], gap);
    assert(gap[0] < 1e-9 && gap[1] < 1e-9);
    // a path moved and turned as a whole: distances and what each key looks at relative to the others stay
    FcKey m[5];
    memcpy(m, k, sizeof m);
    double root[3] = {5, 1, 5}, move[3] = {100, -3, 40};
    m[0].pos[0] = 5, m[0].pos[1] = 1, m[0].pos[2] = 7, m[0].yaw = 0;   // two metres along +z from the root, looking away from it
    fcp_move_path(m, 5, root, move, FCP_PI / 2);
    assert(root[0] == 105 && root[1] == -2 && root[2] == 45);
    assert(fabs(m[0].pos[0] - 107) < 1e-9 && fabs(m[0].pos[2] - 45) < 1e-9 && fabs(m[0].yaw - FCP_PI / 2) < 1e-9);
    for (int i = 2; i < 5; i++) {
        double was[3], is[3];
        fcp_gap(&k[1], &k[i], was), fcp_gap(&m[1], &m[i], is);
        assert(fabs(was[0] - is[0]) < 1e-9 && fabs(was[1] - is[1]) < 1e-9);
    }
}

int main(void) {
    path_checks();
    sequence_checks();
    crop_is("off", 1920, 1080, 0, 0, 1920, 1080);
    crop_is("square", 1920, 1080, 420, 0, 1080, 1080);
    crop_is("4x5", 1920, 1080, 528, 0, 864, 1080);
    crop_is("9x16", 3840, 2160, 1312, 0, 1215, 2160);
    crop_is("21x9", 1920, 1080, 0, 129, 1920, 822);
    crop_is("21x9", 2100, 900, 0, 0, 2100, 900);
    crop_is("4x3", 1280, 800, 107, 0, 1066, 800);
    crop_is("square", 7680, 4320, 1680, 0, 4320, 4320);
    crop_is("9x16", 1, 1, 0, 0, 1, 1);

    char path[512];
    int out = 0;
    assert(!screenshot_pending(path, sizeof path));   // nothing asked, nothing saved
    screenshot_request();
    assert(presents(&out) == 1 && !out && !toasts);   // plain: the next present
    hide = 1;
    screenshot_request();
    assert(presents(&out) == HUD_PRESENTS + 1 && out == HUD_PRESENTS);
    hide = 0, out = 0, timer = 3;
    screenshot_request();
    int n = presents(&out);
    assert(n >= 180 && n <= 183 && !out && toasts == 3 && last_count == 1);   // "3", "2", "1"
    timer = 1e9;
    screenshot_request();
    n = presents(&out);
    assert(n >= 600 && n <= 603);                     // ten seconds at most

    double yaw = 9, pitch = 9;
    assert(!fcm_look((double[]){1, 2, 3}, (double[]){1, 2, 3}, &yaw, &pitch) && yaw == 9 && pitch == 9);
    assert(fcm_look((double[]){0, 0, 0}, (double[]){0, 0, 5}, &yaw, &pitch) && fabs(yaw) < 1e-12 && fabs(pitch) < 1e-12);
    for (int i = 0; i < 400; i++) {   // the direction of yaw and pitch, as freecam.c dir_from makes it, points at the target
        double at[3] = {sin(i * 1.3) * 9, cos(i * 0.7) * 6, sin(i * 2.1 + 1) * 11}, from[3] = {3, -2, 4};
        assert(fcm_look(from, at, &yaw, &pitch));
        double d[3] = {sin(yaw) * cos(pitch), sin(pitch), cos(yaw) * cos(pitch)}, len = 0;
        for (int k = 0; k < 3; k++) len += (at[k] - from[k]) * (at[k] - from[k]);
        for (int k = 0; k < 3; k++) assert(fabs(from[k] + d[k] * sqrt(len) - at[k]) < 1e-9);
    }
    double near_at[3] = {0, 0, 5}, eye[3] = {0, 0, 0};   // flying at the subject stops a metre before it, back is free
    for (int i = 0; i < 100; i++) eye[2] += fcm_near_step(eye, near_at, 1.0, 0.3);
    assert(fabs(eye[2] - 4) < 1e-9 && fcm_near_step(eye, near_at, 1.0, 50) < 1e-9);
    assert(fcm_near_step(eye, near_at, 1.0, -0.3) == -0.3);
    eye[2] = 4.8;   // already nearer, as when he walked up to it
    assert(fcm_near_step(eye, near_at, 1.0, 0.3) == 0 && fcm_near_step(eye, near_at, 1.0, -0.3) == -0.3);
    const double r = 3.14159265358979323846 / 360;
    for (double f = 20; f <= 110; f += 5) {   // the subject's share of the picture height stays
        double d = fcm_dolly_dist(6, 50, f);
        assert(fabs(1 / (d * tan(f * r)) - 1 / (6 * tan(50 * r))) < 1e-9);
        assert(fabs(fcm_dolly_dist(d, f, 50) - 6) < 1e-9);   // zooming back returns
    }
    assert(fcm_dolly_dist(1, 15, 120) == 0.5);
    for (double t = 0; t < 600; t += 0.01) {
        double s[6], s2[6];
        fcm_sway(t, 1, s), fcm_sway(t + 1 / 60.0, 1, s2);
        for (int k = 0; k < 6; k++) {
            assert(fabs(s[k]) <= (k < 2 ? 0.02095 : k == 2 ? 0.0105 : 0.03));
            assert(fabs(s2[k] - s[k]) < 0.004);   // no jump from one frame to the next
        }
    }
    puts("photo_tools_check: ok");
    return 0;
}
