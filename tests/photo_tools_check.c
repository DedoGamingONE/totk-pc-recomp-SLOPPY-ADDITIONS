// The photo tools' parts that need no game: the free camera's arithmetic (runtime/freecam_math.h) and the screenshot's
// steps and crop (runtime/screenshot.c, included below with a clock and settings of its own). tests/photo_tools_check.py
// builds and runs this file.
#include <assert.h>
#include <stdarg.h>
#include "../runtime/screenshot.c"
#include "../runtime/freecam_math.h"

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

int main(void) {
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
