// clang -Iruntime tests/first_person_check.c runtime/first_person.c -o build/first_person_check.exe
// Run once per layout with -DTEST_VERSION=121 and -DTEST_VERSION=143.
#include <assert.h>
#include <math.h>
#include <stdint.h>
#include <string.h>
#include "first_person.h"
#include "input.h"

#ifndef TEST_VERSION
#define TEST_VERSION 143
#endif
const int rt_game_version = TEST_VERSION;
static unsigned version;
static const char *view = "camera";
static int ctx = INPUT_CAM_FREE_ROAM;
static uint64_t now_ns = 1;
static unsigned char actor[0x300], components[16], component[48], model[48], list[8], entry[8], unit[384];
static unsigned char skel[40], res[16], dict[160], cam[0x210];
static float bones[8][16];
static unsigned char root[8] = {4,0,'R','o','o','t'}, head[8] = {4,0,'H','e','a','d'};
static void ptr(unsigned char *dst, void *p) { memcpy(dst, &p, sizeof p); }

uint64_t frame_player_actor(void) { return (uintptr_t)actor; }
int frame_step_player_pos(float p[3]) { memset(p, 0, 12); return 1; }
int mem_guest_readable(uint64_t a, uint64_t n) { return a != 0; }
int plat_mem_read(uint64_t a, void *p, size_t n) { memcpy(p, (void *)a, n); return 1; }
unsigned cfg_version(void) { return version; }
int cfg_bool(const char *s) { return 1; }
const char *cfg_value(const char *s) { return !strcmp(s, "TOTK_FIRST_PERSON_VIEW") ? view : "0"; }
uint64_t plat_now_ns(void) { return now_ns; }
double cfg_double(const char *s) { return 0; }
int input_camera_context(void) { return ctx; }
int rt_patch_set(const char *s) { return -1; }
int rt_patch_enabled(int i) { return 0; }
void rt_patch_switch(int i, int on) {}
void rt_log(const char *fmt, ...) {}

static void check(double x, double y, double z, float up_x) {
    version++;
    first_person_camera_hook((uintptr_t)cam);
    double eye[3], at[3];
    float offset[3];
    memcpy(eye, cam + 0x180, sizeof eye);
    memcpy(at, cam + 0x198, sizeof at);
    memcpy(offset, cam + 0x200, sizeof offset);
    assert(fabs(at[0]-eye[0]-10*x) < 1e-5 && fabs(at[1]-eye[1]-10*y) < 1e-5);
    assert(fabs(at[2]-eye[2]-10*z) < 1e-5 && fabs(offset[0]-up_x) < 1e-5);
}

// The facing follow: Link facing +X while the view looks along +Z is to the view's left (the left of a heading (x, z)
// is (z, -x)), so the yaw turns left (positive); facing -X turns right. Steps 33 ms apart, Link at 3 m/s.
static float follow_run(float face_x, int turned, int steps) {
    float rot[9] = {0, 0, face_x, 0, 1, 0, -face_x, 0, 0}, pos[3] = {0, 0, 0}, yaw = 0;
    memcpy(actor + 0x2c0, rot, sizeof rot);
    for (int i = 0; i < steps; i++) {
        now_ns += 33000000;
        pos[0] += 0.1f * face_x;
        memcpy(actor + 0x2b4, pos, sizeof pos);
        yaw = first_person_follow_yaw(turned, 0);
    }
    return yaw;
}

static void follow_checks(void) {
    view = "facing";
    check(0,0,1,0.25f);
    assert(follow_run(1, 0, 20) > 1.0f);
    assert(follow_run(-1, 0, 20) < -1.0f);
    assert(follow_run(1, 1, 20) == 0.0f);    // the player turned the camera: the follow waits
    now_ns += 2000000000;
    assert(follow_run(1, 0, 20) > 1.0f);     // and resumes after FOLLOW_HOLD_S
    view = "head";
    version++;
    assert(follow_run(1, 0, 20) == 0.0f);    // the head lock owns the view: the orbit is left alone
    view = "camera";
    version++;
    assert(follow_run(1, 0, 20) == 0.0f);
    view = "head";
}

int main(void) {
    ptr(actor+0x228, components); ptr(components+8, component); ptr(component+40, model);
    model[32] = 1; ptr(model+40, list); ptr(list, entry); ptr(entry, unit);
    ptr(unit + (TEST_VERSION == 143 ? 0x110 : 0x170), skel);
    ptr(skel, res); ptr(res+8, dict); ptr(skel+32, bones);
    dict[4] = 8; ptr(dict+32, root); ptr(dict+48, head);
    memcpy(cam+0xe8, (double[]){0,0,-3}, 24);
    memcpy(cam+0x128, (float[]){0,1,0}, 12);
    memcpy(cam+0x200, (float[]){0.25f,0,0}, 12);
    bones[1][13] = 1.5f;
    bones[1][1] = 2; bones[1][4] = 3;
    check(0,0,1,0.25f);
    view = "head";
    check(1,0,0,0);
    bones[1][0] = 1; bones[1][1] = bones[1][4] = 0;
    bones[1][5] = -3; bones[1][6] = 4;
    check(0,-0.6,0.8,1);
    view = "camera";
    check(0,0,1,0.25f);
    view = "head";
    check(0,-0.6,0.8,1);
    bones[1][5] = NAN;
    check(0,0,1,0.25f);
    bones[1][5] = -3;
    check(0,-0.6,0.8,1);
    model[32] = 0;
    check(0,0,1,0.25f);
    model[32] = 1;
    check(0,-0.6,0.8,1);
    follow_checks();
    ctx = INPUT_CAM_AIM;
    check(0,0,0,0.25f);
    assert(!first_person_active());
}
