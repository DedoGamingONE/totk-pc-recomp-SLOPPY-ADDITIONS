// A recorded flight without any game state: the camera's poses as it was flown, a sample for each step, and the pose at
// any second of it, smoothed or not (freecam_more.inc; tests/photo_tools_check.c runs it on its own).
#pragma once
#include <math.h>
#include <string.h>

#include "freecam_path.h"

#define FCF_SECONDS 300.0     // the longest flight
#define FCF_STEP (1.0 / 65)   // samples come no closer than this, so a high frame rate does not shorten it
enum { FCF_MAX = 20000 };

typedef struct {
    double t, pos[3];
    double yaw, pitch, roll;   // radians; yaw and roll run on past a full turn, so two samples can be averaged
    double fov_deg;
} FcfSample;

// The pose k at second t, added at the end. 0 when the flight is full; a sample that comes too soon is left out.
static inline int fcf_add(FcfSample *s, int *n, double t, const FcKey *k) {
    if (*n >= FCF_MAX || t > FCF_SECONDS) return 0;
    if (*n && t - s[*n - 1].t < FCF_STEP) return 1;
    FcfSample *o = &s[*n];
    *o = (FcfSample){t, {k->pos[0], k->pos[1], k->pos[2]}, k->yaw, k->pitch, k->roll, k->fov_deg};
    if (*n) {
        o->yaw = o[-1].yaw + fcp_wrap(k->yaw, o[-1].yaw);
        o->roll = o[-1].roll + fcp_wrap(k->roll, o[-1].roll);
    }
    ++*n;
    return 1;
}

static inline int fcf_same(const FcfSample *a, const FcfSample *b) {
    double d = fabs(a->pos[0] - b->pos[0]) + fabs(a->pos[1] - b->pos[1]) + fabs(a->pos[2] - b->pos[2]);
    return d < 0.002 && fabs(a->yaw - b->yaw) + fabs(a->pitch - b->pitch) + fabs(a->roll - b->roll) < 0.0005 &&
           fabs(a->fov_deg - b->fov_deg) < 0.02;
}

// Takes away the standstill at both ends (opening and closing the menu, reaching for the button) and starts at 0.
// Returns how many samples are left: 0 when the camera never moved.
static inline int fcf_trim(FcfSample *s, int n) {
    int a = 0, b = n - 1;
    while (a < b && fcf_same(&s[a + 1], &s[0])) a++;
    while (b > a && fcf_same(&s[b - 1], &s[n - 1])) b--;
    if (b - a < 1 || (fcf_same(&s[a], &s[b]) && b - a < 2)) return 0;
    int left = b - a + 1;
    double t0 = s[a].t;
    memmove(s, s + a, (size_t)left * sizeof *s);
    for (int i = 0; i < left; i++) s[i].t -= t0;
    return left;
}

static inline void fcf_line(const FcfSample *s, int n, double t, double v[7]) {   // between the two samples around t
    int lo = 0, hi = n - 1;
    while (hi - lo > 1) {
        int mid = (lo + hi) / 2;
        if (s[mid].t <= t) lo = mid;
        else hi = mid;
    }
    double span = s[hi].t - s[lo].t, u = span > 0 ? fcp_clamp((t - s[lo].t) / span, 0, 1) : 0;
    const double *a = s[lo].pos, *b = s[hi].pos;   // pos, yaw, pitch, roll and fov_deg lie one after the other
    for (int k = 0; k < 7; k++) v[k] = a[k] + (b[k] - a[k]) * u;
}

// The pose at second t. smooth: seconds each way that are averaged, most in the middle. The stretch shrinks toward both
// ends, so the flight still starts and ends exactly where it was flown.
static inline void fcf_eval(const FcfSample *s, int n, double t, double smooth, FcKey *out) {
    enum { HALF = 40 };
    memset(out, 0, sizeof *out);
    if (n < 1) return;
    double end = s[n - 1].t, v[7], sum[7] = {0}, weight = 0;
    t = fcp_clamp(t, 0, end);
    double half = fmin(smooth, fmin(t, end - t));
    if (half < 0.01) {
        fcf_line(s, n, t, sum);
    } else {
        for (int i = -HALF; i <= HALF; i++) {
            double x = i / (double)(HALF + 1), w = 0.5 + 0.5 * cos(FCP_PI * x);
            fcf_line(s, n, t + x * half, v);
            for (int k = 0; k < 7; k++) sum[k] += v[k] * w;
            weight += w;
        }
        for (int k = 0; k < 7; k++) sum[k] /= weight;
    }
    memcpy(out->pos, sum, sizeof out->pos);
    out->yaw = remainder(sum[3], 2 * FCP_PI), out->pitch = sum[4], out->roll = remainder(sum[5], 2 * FCP_PI);
    out->fov_deg = sum[6];
}
