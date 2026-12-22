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
