// The free camera's arithmetic that needs no game state (freecam.c; tests/photo_tools_check.c runs it on its own).
// Angles are radians unless a name says deg; yaw 0 looks along +z and grows toward +x, pitch grows upward.
#pragma once
#include <math.h>

// The yaw and pitch that look from one point at another. 0, and neither is written, when the two points coincide.
static inline int fcm_look(const double from[3], const double at[3], double *yaw, double *pitch) {
    double d[3] = {at[0] - from[0], at[1] - from[1], at[2] - from[2]};
    double len = sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
    if (!(len > 1e-3)) return 0;
    *yaw = atan2(d[0], d[2]);
    *pitch = asin(fmax(-1.0, fmin(1.0, d[1] / len)));
    return 1;
}

// How far a camera that keeps aiming at a subject may fly forward: step, but never nearer to it than keep metres. Past
// the subject it would have to turn right round. A step back (negative) is always whole.
static inline double fcm_near_step(const double from[3], const double at[3], double keep, double step) {
    double d[3] = {at[0] - from[0], at[1] - from[1], at[2] - from[2]};
    double room = sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]) - keep;
    return step <= 0.0 || step <= room ? step : fmax(0.0, room);
}

// Dolly zoom: the distance at which a subject dist metres away keeps its size in the picture when the vertical field
// of view goes from fov0 to fov1 degrees. Never nearer than half a metre.
static inline double fcm_dolly_dist(double dist, double fov0_deg, double fov1_deg) {
    const double half_rad = 3.14159265358979323846 / 360.0;
    return fmax(0.5, dist * tan(fov0_deg * half_rad) / tan(fov1_deg * half_rad));
}

// The sway of a hand-held camera at time t (seconds) and strength amount (0..1): yaw, pitch, roll in out[0..2] and
// metres in x, y, z in out[3..5]. Each is three sines whose rates share no common period, so it does not repeat
// visibly; at full strength the view moves by at most 1.2 degrees and the camera by at most 3 cm along an axis.
static inline void fcm_sway(double t, double amount, double out[6]) {
    static const double rate[6] = {0.61, 0.73, 0.47, 0.53, 0.67, 0.43};   // Hz of the slowest sine of each
    static const double size[6] = {0.0209, 0.0209, 0.0105, 0.03, 0.03, 0.02};
    for (int k = 0; k < 6; k++) {
        double w = 6.283185307179586 * rate[k] * t, p = 1.7 * k;
        out[k] = amount * size[k] * (0.6 * sin(w + p) + 0.28 * sin(2.17 * w + 2.0 * p) + 0.12 * sin(4.39 * w + 3.0 * p));
    }
}

// ---- walls (freecam_more.inc). ray: the first solid face between two points, where and which way it faces; 0 for none.
typedef int (*FcmRay)(void *ctx, const double from[3], const double to[3], double hit[3], double normal[3]);

static inline double fcm_dot(const double a[3], const double b[3]) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }
static inline double fcm_apart(const double a[3], const double b[3]) {
    double d[3] = {a[0] - b[0], a[1] - b[1], a[2] - b[2]};
    return sqrt(fcm_dot(d, d));
}

// The way from one point to another for a camera that keeps r metres from every face: at a face it goes on along it.
// to becomes where it ends up. Returns 1 when something was in the way.
static inline int fcm_slide(FcmRay ray, void *ctx, const double from[3], double to[3], double r) {
    double p[3] = {from[0], from[1], from[2]}, left[3] = {to[0] - from[0], to[1] - from[1], to[2] - from[2]};
    double hit[3], n[3];
    int met = 0;
    for (int turn = 0; turn < 4; turn++) {   // a floor, a wall and a corner, and one more
        double len = sqrt(fcm_dot(left, left));
        if (len < 1e-7) break;
        double d[3] = {left[0] / len, left[1] / len, left[2] / len}, reach = len + r;
        double far_end[3] = {p[0] + d[0] * reach, p[1] + d[1] * reach, p[2] + d[2] * reach};
        if (!ray(ctx, p, far_end, hit, n)) {
            for (int k = 0; k < 3; k++) p[k] += left[k];
            break;
        }
        met = 1;
        double c = fcm_dot(n, d);
        if (c > 0) n[0] = -n[0], n[1] = -n[1], n[2] = -n[2], c = -c;
        double off[3] = {hit[0] - p[0], hit[1] - p[1], hit[2] - p[2]}, at = sqrt(fcm_dot(off, off));
        double go = fmin(len, fmax(0.0, at - r / fmax(-c, 0.05)));   // where the face is r away, measured straight at it
        for (int k = 0; k < 3; k++) p[k] += d[k] * go, left[k] = d[k] * (len - go);
        double into = fcm_dot(left, n);
        for (int k = 0; k < 3; k++) left[k] -= n[k] * into;
    }
    // Room on all sides: a face the way ran along, or an edge it passed, may still be nearer than r
    for (int k = 0; k < 6; k++) {
        double at[3] = {p[0], p[1], p[2]}, sign = k & 1 ? -1 : 1;
        at[k / 2] += sign * r;
        if (!ray(ctx, p, at, hit, n)) continue;
        double room = fabs(hit[k / 2] - p[k / 2]);
        if (room < r) p[k / 2] -= sign * (r - room), met = 1;
    }
    for (int k = 0; k < 3; k++) to[k] = p[k];
    return met;
}

// For a camera that turns round a subject: to, or the last place before the first face between the two.
static inline int fcm_reach(FcmRay ray, void *ctx, const double subject[3], double to[3], double r) {
    double d[3] = {to[0] - subject[0], to[1] - subject[1], to[2] - subject[2]}, len = sqrt(fcm_dot(d, d)), hit[3], n[3];
    if (len < 1e-6) return 0;
    double far_end[3];
    for (int k = 0; k < 3; k++) d[k] /= len, far_end[k] = subject[k] + d[k] * (len + r);
    if (!ray(ctx, subject, far_end, hit, n)) return 0;
    double off[3] = {hit[0] - subject[0], hit[1] - subject[1], hit[2] - subject[2]};
    double keep = fmax(fmin(0.3, len), fmin(len, sqrt(fcm_dot(off, off)) - r));
    for (int k = 0; k < 3; k++) to[k] = subject[k] + d[k] * keep;
    return 1;
}
