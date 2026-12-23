// Look mode's rules (runtime/inv_look.c) without a game: clang -std=gnu11 -Iruntime tests/inv_look_test.c -o <out> && <out>
#include "../runtime/inv_look.c"

#include <stdarg.h>
#include <stdio.h>

static uint64_t clock_ns = 1000000000ull;
uint64_t plat_now_ns(void) { return clock_ns; }
void rt_log(const char *f, ...) { (void)f; }
void plat_mutex_lock(PlatMutex *m) { (void)m; }
void plat_mutex_unlock(PlatMutex *m) { (void)m; }

static int checks, failures;
#define CHECK(c) (checks++, (c) ? 0 : (failures++, printf("line %d: %s\n", __LINE__, #c)))

static int32_t sl[2], sr[2];
static int allowed = 1;
// One poll of `ms` with these buttons and sticks; what reaches the game.
static uint64_t poll(uint64_t b, int lx, int ly, int rx, int ry, int ms) {
    clock_ns += (uint64_t)ms * 1000000ull;
    sl[0] = lx, sl[1] = ly, sr[0] = rx, sr[1] = ry;
    inv_look_input(&b, sl, sr, allowed);
    return b;
}
static uint64_t press(int button) {
    uint64_t seen = poll(BIT(button), 0, 0, 0, 0, 16);
    poll(0, 0, 0, 0, 0, 16);
    return seen;
}
static void hold(uint64_t b, int lx, int ly, int rx, int ry, int polls) {
    while (polls--) poll(b, lx, ly, rx, ry, 10);
}
static InvLookView view(void) { InvLookView v; inv_look_view(&v); return v; }

int main(void) {
    InvLookView v;
    // closed: nothing is touched, and no opening while something else has the pad
    CHECK(poll(BIT(B_A) | BIT(B_ZL), 5000, 1, 2, 3, 16) == (BIT(B_A) | BIT(B_ZL)) && sl[0] == 5000 && sr[1] == 3);
    poll(0, 0, 0, 0, 0, 16);
    allowed = 0;
    CHECK(press(B_STICK_L) == BIT(B_STICK_L) && !inv_look_open());
    allowed = 1;
    // a pin press that is still going on ends first
    poll(BIT(B_ZR), 0, 0, 0, 0, 16);
    CHECK(poll(BIT(B_ZR) | BIT(B_STICK_L), 0, 0, 0, 0, 16) == (BIT(B_ZR) | BIT(B_STICK_L)) && !inv_look_open());
    poll(0, 0, 0, 0, 0, 16);

    // it opens on what the camera shows, and the opening press is not the game's
    inv_look_camera(0, 4, 1);
    CHECK(inv_look_base() == LOOK_BASE_SHOT);
    CHECK(press(B_STICK_L) == 0 && inv_look_open() && inv_look_base() == LOOK_BASE_ITEM && inv_look_hint());
    press(B_X);
    CHECK(inv_look_base() == LOOK_BASE_WHOLE);
    press(B_X);
    CHECK(inv_look_base() == LOOK_BASE_ITEM);
    // the D-pad, L and R go on, the rest and the sticks do not
    CHECK(press(B_A) == 0 && press(B_ZL) == 0 && press(B_DOWN) == BIT(B_DOWN) && press(B_L) == BIT(B_L));
    poll(0, 9000, 9000, 9000, 9000, 16);
    CHECK(!sl[0] && !sl[1] && !sr[0] && !sr[1]);
    press(B_STICK_R);

    // turning at the promised rate whatever the poll rate; the middle of the stick does nothing
    hold(0, 0, 0, 32767, 0, 100);
    v = view();
    CHECK(fabs(v.yaw + TURN_RATE) < 1e-6 && v.pitch == 0);
    hold(0, 3000, -3000, 3000, -3000, 100);
    InvLookView w = view();
    CHECK(!memcmp(&v, &w, sizeof v));
    hold(0, 0, 0, 0, 32767, 500);
    CHECK(fabs(view().pitch - TILT_HIGH) < 1e-9);
    hold(0, 0, 0, 0, -32767, 500);
    CHECK(fabs(view().pitch - TILT_LOW) < 1e-9);
    // a long pause between polls is no jump
    double yaw = view().yaw;
    poll(0, 0, 0, 32767, 0, 3000);
    CHECK(fabs(view().yaw - yaw) < 0.06 * TURN_RATE);

    // closer and further, within limits
    hold(BIT(B_ZR), 0, 0, 0, 0, 1000);
    CHECK(view().zoom == ZOOM_NEAR);
    hold(BIT(B_ZL), 0, 0, 0, 0, 1000);
    CHECK(view().zoom == ZOOM_FAR);
    inv_look_wheel(2);
    CHECK(fabs(view().zoom - (ZOOM_FAR + 2 * ZOOM_NOTCH)) < 1e-9);

    // the reset ends at the nearest full turn, not back through all of them
    poll(0, 0, 0, 0, 0, 16);
    hold(0, 0, 0, 32767, 0, 500);
    yaw = view().yaw;
    press(B_STICK_R);
    v = view();
    CHECK(fabs(v.yaw - yaw) <= M_PI + 1e-9 && fabs(remainder(v.yaw, 2 * M_PI)) < 1e-9 && !v.zoom && !v.pitch && !v.pan[0]);

    // moving: to the picture's right and up, as seen from where the camera stands, and not without end
    inv_look_camera(M_PI / 2, 4, 1);   // from Link's left: the picture's right is his back to front, -z
    hold(0, 32767, 0, 0, 0, 20);
    v = view();
    CHECK(fabs(v.pan[0]) < 1e-9 && v.pan[1] == 0 && v.pan[2] < -0.1);
    hold(0, 0, 32767, 0, 0, 2000);
    CHECK(view().pan[1] == MOVE_MAX);
    press(B_STICK_R);

    // the pointer: the first poll of a drag only says where it is
    inv_look_camera(0, 4, 1);
    inv_look_pointer(0.2f, 0.2f, 0, 0);
    inv_look_pointer(0.8f, 0.8f, 1, 0);
    v = view();
    CHECK(fabs(remainder(v.yaw, 2 * M_PI)) < 1e-9);
    inv_look_pointer(0.9f, 0.8f, 1, 0);
    CHECK(fabs(view().yaw - v.yaw + 0.1 * DRAG_TURN) < 1e-3);
    inv_look_pointer(0.9f, 0.8f, 0, 0);
    inv_look_pointer(0.9f, 0.8f, 0, 1);
    inv_look_pointer(0.8f, 0.9f, 0, 1);   // left and down: the picture follows, so the camera looks further right and up
    CHECK(fabs(view().pan[0] - 0.1 * VIEW_HEIGHT * 4) < 1e-3 && fabs(view().pan[1] - 0.1 * VIEW_HEIGHT * 4) < 1e-3);
    inv_look_pointer(0, 0, 0, 0);

    // Y held compares; leaving with L3 keeps the view and with B puts back the one before
    poll(BIT(B_Y), 0, 0, 0, 0, 16);
    CHECK(inv_look_compare());
    poll(0, 0, 0, 0, 0, 16);
    CHECK(!inv_look_compare());
    v = view();
    CHECK(press(B_STICK_L) == 0 && !inv_look_open());
    w = view();
    CHECK(!memcmp(&v, &w, sizeof v) && inv_look_base() == LOOK_BASE_ITEM);   // the view and the shot it was made on
    press(B_STICK_L);
    press(B_X);
    CHECK(inv_look_base() == LOOK_BASE_WHOLE);
    hold(0, 0, 0, 32767, 0, 50);
    // B held after leaving must not close the inventory
    CHECK(poll(BIT(B_B), 0, 0, 0, 0, 16) == 0 && !inv_look_open());
    CHECK(poll(BIT(B_B), 0, 0, 0, 0, 16) == 0);
    poll(0, 0, 0, 0, 0, 16);
    CHECK(poll(BIT(B_B), 0, 0, 0, 0, 16) == BIT(B_B));
    w = view();
    CHECK(!memcmp(&v, &w, sizeof v) && inv_look_base() == LOOK_BASE_ITEM);
    poll(0, 0, 0, 0, 0, 16);
    // after a reset nothing is kept and the camera chooses again, but a shot chosen with X stays
    press(B_STICK_L), press(B_STICK_R), press(B_STICK_L);
    CHECK(inv_look_base() == LOOK_BASE_SHOT);
    press(B_STICK_L), press(B_X), press(B_STICK_L);
    CHECK(inv_look_base() == LOOK_BASE_WHOLE);
    press(B_STICK_L), press(B_STICK_R), press(B_STICK_L);
    CHECK(inv_look_base() == LOOK_BASE_SHOT);

    // Plus closes the inventory: it reaches the game, and Look mode ends with it
    press(B_STICK_L);
    CHECK(poll(BIT(B_PLUS), 0, 0, 0, 0, 16) == BIT(B_PLUS) && !inv_look_open());
    poll(0, 0, 0, 0, 0, 16);

    // the inventory closes under it
    press(B_STICK_L);
    poll(BIT(B_Y), 0, 0, 0, 0, 16);
    allowed = 0;
    CHECK(poll(BIT(B_Y), 0, 0, 0, 0, 16) == 0 && !inv_look_open() && !inv_look_compare());
    CHECK(!inv_look_hint());
    printf("%d checks, %d failures\n", checks, failures);
    return failures != 0;
}
