// Look mode: L3 in the inventory hides the panels and gives the pad to the view of Link. What the player does is kept as
// a change on top of the camera's shot (inv_cam.c), so the D-pad still walks through the items and
// every tab keeps the same side, height and closeness.
//
// L3 leaves with the view kept, as closing the inventory does, B with the view as it was before. R3 puts the camera's
// own view back.
#include "inv_look.h"

#include <math.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>

#include "host.h"
#include "input.h"
#include "input_map.h"
#include "platform/platform.h"

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

#define BIT(b) (1ull << (b))
#define TURN_RATE (170 * M_PI / 180)     // a second, stick all the way
#define TILT_RATE (90 * M_PI / 180)
#define TILT_LOW (-35 * M_PI / 180)
#define TILT_HIGH (80 * M_PI / 180)
#define ZOOM_RATE 1.6
#define ZOOM_NOTCH 0.2
#define ZOOM_FAR (-1.0)
#define ZOOM_NEAR 3.0
#define VIEW_HEIGHT 0.536                // a shot shows this many metres of height for each metre of distance (30 degrees)
#define MOVE_RATE (0.7 * VIEW_HEIGHT)    // seven tenths of the picture's height a second
#define MOVE_MAX 1.2                     // metres from the shot's own middle
#define DRAG_TURN (240 * M_PI / 180)     // dragging over the picture's height
#define STICK_FULL 32767.0
#define STICK_DEAD 0.18
#define HINT_NS 6000000000ull
#define TO_GAME (BIT(B_UP) | BIT(B_DOWN) | BIT(B_LEFT) | BIT(B_RIGHT) | BIT(B_L) | BIT(B_R) | BIT(B_PLUS) | BIT(B_MINUS))

static PlatMutex lock = PLAT_MUTEX_INIT;
static struct {
    InvLookView view, before;   // before: when Look mode opened
    int base, base_before;
    int chosen;                 // X was pressed: the base is part of what the player wants
    double cam_yaw, cam_dist;
    int item_shot;
    float px, py;               // the pointer at the last poll
    int dragging;
} L = {.base = LOOK_BASE_SHOT, .base_before = LOOK_BASE_SHOT, .cam_dist = 4.76};
static atomic_int open_now, compare;
static _Atomic uint64_t hint_until;

int inv_look_open(void) { return atomic_load(&open_now); }
int inv_look_compare(void) { return atomic_load(&open_now) && atomic_load(&compare); }
int inv_look_hint(void) { return atomic_load(&open_now) && plat_now_ns() < atomic_load(&hint_until); }

static int untouched(const InvLookView *v) {
    return !v->pitch && !v->zoom && !v->pan[0] && !v->pan[1] && !v->pan[2] && fabs(remainder(v->yaw, 2 * M_PI)) < 1e-9;
}

// A kept view keeps the shot it was made on: a zoom chosen on the whole of Link would be far too close on a bow. With
// nothing to keep the camera chooses its shots again.
void inv_look_close(void) {
    atomic_store(&compare, 0);
    if (!atomic_exchange(&open_now, 0)) return;
    plat_mutex_lock(&lock);
    if (untouched(&L.view) && !L.chosen) L.base = LOOK_BASE_SHOT;
    plat_mutex_unlock(&lock);
    rt_log("inv_look: closed");
}

void inv_look_view(InvLookView *out) {
    plat_mutex_lock(&lock);
    *out = L.view;
    plat_mutex_unlock(&lock);
}

int inv_look_base(void) {
    plat_mutex_lock(&lock);
    int base = L.base;
    plat_mutex_unlock(&lock);
    return base;
}

void inv_look_camera(double yaw, double dist, int item_shot) {
    plat_mutex_lock(&lock);
    L.cam_yaw = yaw, L.cam_dist = dist, L.item_shot = item_shot;
    plat_mutex_unlock(&lock);
}

static double clamp(double v, double lo, double hi) { return v < lo ? lo : v > hi ? hi : v; }

// The rest of the functions down to inv_look_input work on L under the lock.
static void turn(double yaw, double pitch) {
    L.view.yaw += yaw;
    L.view.pitch = clamp(L.view.pitch + pitch, TILT_LOW, TILT_HIGH);
}
static void zoom(double by) { L.view.zoom = clamp(L.view.zoom + by, ZOOM_FAR, ZOOM_NEAR); }

// Moves the point the camera looks at, right and up in the picture, by parts of the distance. It is kept as a place
// beside Link and not as a place in the picture, so turning goes around the spot that was chosen.
static void move(double right, double up) {
    double d = L.cam_dist, by[3] = {right * d * cos(L.cam_yaw), up * d, -right * d * sin(L.cam_yaw)};
    for (int k = 0; k < 3; k++) L.view.pan[k] = clamp(L.view.pan[k] + by[k], -MOVE_MAX, MOVE_MAX);
}

// The camera's own view, by the shortest way round.
static void reset(void) {
    double turns = round(L.view.yaw / (2 * M_PI));
    memset(&L.view, 0, sizeof L.view);
    L.chosen = 0;
    L.view.yaw = turns * 2 * M_PI;
}

// -1 .. 1 of a stick's axis: nothing near the middle, then slow for exact moves.
static double axis(int32_t v) {
    double x = v / STICK_FULL, a = fabs(x);
    if (a < STICK_DEAD) return 0;
    a = fmin(1, (a - STICK_DEAD) / (1 - STICK_DEAD));
    return copysign(a * a, x);
}

void inv_look_wheel(int notches) {
    plat_mutex_lock(&lock);
    zoom(notches * ZOOM_NOTCH);
    plat_mutex_unlock(&lock);
}

void inv_look_pointer(float x, float y, int left, int right) {
    plat_mutex_lock(&lock);
    if (L.dragging && (left || right)) {
        double dx = x - L.px, dy = y - L.py;
        if (left) turn(-dx * DRAG_TURN, dy * DRAG_TURN);
        else move(-dx * VIEW_HEIGHT, dy * VIEW_HEIGHT);   // what is under the pointer stays there
    }
    L.dragging = left || right, L.px = x, L.py = y;
    plat_mutex_unlock(&lock);
}

int inv_look_input(uint64_t *buttons, int32_t left[2], int32_t right[2], int can_open) {
    static uint64_t previous, held, last;
    const uint64_t now = plat_now_ns(), raw = *buttons, press = raw & ~previous;
    double dt = last ? fmin((now - last) * 1e-9, 0.05) : 0;
    last = now, previous = raw;
    held &= raw;   // a press that was Look mode's stays away from the game until it is let go
    int open = atomic_load(&open_now);
    if (open && !can_open) {
        inv_look_close();
        open = 0;
    }
    if (!open) {
        if ((press & BIT(B_STICK_L)) && can_open && !(raw & (BIT(B_ZL) | BIT(B_ZR)))) {
            plat_mutex_lock(&lock);
            L.before = L.view, L.base_before = L.base, L.dragging = 0;
            if (L.base == LOOK_BASE_SHOT) L.base = L.item_shot ? LOOK_BASE_ITEM : LOOK_BASE_WHOLE;   // what is on screen stays
            plat_mutex_unlock(&lock);
            atomic_store(&hint_until, now + HINT_NS);
            atomic_store(&open_now, 1);
            held |= raw & ~TO_GAME;
            rt_log("inv_look: open");
            open = 1;
        }
    } else {
        if (press) atomic_store(&hint_until, now + HINT_NS);
        held |= raw & ~TO_GAME;
        plat_mutex_lock(&lock);
        turn(-axis(right[0]) * TURN_RATE * dt, axis(right[1]) * TILT_RATE * dt);
        move(axis(left[0]) * MOVE_RATE * dt, axis(left[1]) * MOVE_RATE * dt);
        zoom((!!(raw & BIT(B_ZR)) - !!(raw & BIT(B_ZL))) * ZOOM_RATE * dt);
        if (press & BIT(B_X)) L.base = L.base == LOOK_BASE_ITEM ? LOOK_BASE_WHOLE : LOOK_BASE_ITEM, L.chosen = 1;
        if (press & BIT(B_STICK_R)) reset();
        if (press & BIT(B_B)) L.view = L.before, L.base = L.base_before, L.chosen = L.base != LOOK_BASE_SHOT;
        InvLookView v = L.view;
        plat_mutex_unlock(&lock);
        atomic_store(&compare, (raw & BIT(B_Y)) != 0);
        if (press & (BIT(B_B) | BIT(B_STICK_L))) {
            rt_log("inv_look: %s: turned %.0f, tilted %.0f degrees, zoom %.2f, moved (%.2f %.2f %.2f)",
                   press & BIT(B_B) ? "put back" : "kept", v.yaw * 180 / M_PI, v.pitch * 180 / M_PI, exp2(v.zoom),
                   v.pan[0], v.pan[1], v.pan[2]);
            inv_look_close();
        } else if (press & (BIT(B_PLUS) | BIT(B_MINUS))) {
            inv_look_close();   // on the way out of the inventory: the panels come back while it closes
        }
    }
    *buttons &= ~held;
    if (open) left[0] = left[1] = right[0] = right[1] = 0;
    return open;
}
