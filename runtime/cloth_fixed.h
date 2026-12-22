#pragma once
// Fixed-rate stepping for Havok Cloth, without any game dependency (tests/cloth_fixed.c runs it on a toy cloth).
//
// The solver is plain Verlet with constraints projected a fixed number of times per step, so its stiffness, damping
// and collision response all depend on the length of the step. The game's cloth (and ZGW's body and garments) is
// authored for 1/30 s. Above 30 fps the solver keeps that step here:
//   - state A is the cloth at the last step's instant, state B the solved cloth one step (CF_STEP) later;
//   - B is solved ahead of time against the pins (the particles skinned to the body) and everything else the solver
//     reads of the body (bones, reference meshes), all extrapolated to its instant, so the drawn cloth does not trail
//     the body;
//   - each frame draws a curve from A to B, both carried rigidly from the pins they were solved with to the pins of
//     the frame. The next step starts from B carried the same way, and the curve leaves A at the speed the last one
//     arrived with, so neither the drawn cloth nor its speed jumps at a step.
#include <math.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#define CF_STEP (1.f / 30.f)
#define CF_HISTORY 5          // frames of pins kept for the extrapolation
#define CF_WINDOW .015f       // the extrapolation's speed is measured over at least this long: float32 world positions
                              // are 0.25 to 0.5 mm apart, too coarse for the difference of two 240 fps frames
typedef float CfVec __attribute__((vector_size(16), aligned(4), may_alias));
typedef struct { CfVec r[3], from, to; } CfMove;   // x -> to + R (x - from); r: columns

typedef struct {
    int valid;
    unsigned n, pins, tracks;
    float phase;                    // time since A
    CfVec *a, *b, *b_prev, *shown;  // n each
    CfVec *slope;                   // n: the motion relative to the body over the step before A
    CfVec *pin_a, *pin_b;           // pins each
    CfVec *past;                    // CF_HISTORY * (pins + tracks): the pins, then the tracked vectors
    float past_dt[CF_HISTORY];      // the frame step that followed each row
    unsigned rows, row;             // rows filled, the newest one
    CfVec *lead;                    // pins + tracks: the extrapolated values
    void *memory;
} ClothFixed;

// Runs the solver once over CF_STEP on the now / prev arrays given to cf_frame, with the tracked vectors at `track`.
typedef void (*CfSolve)(void *context, const CfVec *track);

static inline float cf_dot(CfVec a, CfVec b) { return a[0]*b[0] + a[1]*b[1] + a[2]*b[2]; }
static inline CfVec cf_cross(CfVec a, CfVec b) {
    return (CfVec){a[1]*b[2]-a[2]*b[1], a[2]*b[0]-a[0]*b[2], a[0]*b[1]-a[1]*b[0], 0};
}
static inline CfVec cf_turn(const CfVec *r, CfVec v) { return r[0]*v[0] + r[1]*v[1] + r[2]*v[2]; }
static inline CfVec cf_carry(const CfMove *m, CfVec x) {
    CfVec y = m->to + cf_turn(m->r, x - m->from);
    y[3] = x[3];
    return y;
}

// The rigid motion between two sets of pins. The rotation comes from the covariance by the iteration of Mueller et
// al., "A Robust Method to Extract the Rotational Part of Deformations" (2016). The small diagonal term leaves a
// rotation the pins do not determine (one pin, pins in a line, pins a few centimetres apart) at none.
static CfMove cf_fit(const CfVec *from, const CfVec *to, unsigned n) {
    CfMove m = {.r = {{1,0,0,0}, {0,1,0,0}, {0,0,1,0}}};
    if (!n) return m;
    CfVec p = {0}, q = {0};
    for (unsigned i = 0; i < n; i++) { p += from[i] - from[0]; q += to[i] - to[0]; }
    p = from[0] + p / (float)n;
    q = to[0] + q / (float)n;
    p[3] = q[3] = 0.f;
    m.from = p;
    m.to = q;
    float weak = .0002f * (float)n;
    CfVec c[3] = {{weak,0,0,0}, {0,weak,0,0}, {0,0,weak,0}};
    for (unsigned i = 0; i < n; i++) {
        CfVec d = from[i]-p, e = to[i]-q;
        for (int k = 0; k < 3; k++) c[k] += e * d[k];
    }
    for (int pass = 0; pass < 12; pass++) {
        CfVec w = cf_cross(m.r[0],c[0]) + cf_cross(m.r[1],c[1]) + cf_cross(m.r[2],c[2]);
        w /= fabsf(cf_dot(m.r[0],c[0]) + cf_dot(m.r[1],c[1]) + cf_dot(m.r[2],c[2])) + 1.e-9f;
        float angle = sqrtf(cf_dot(w,w));
        if (!(angle > 1.e-6f)) break;
        w /= angle;
        float s = sinf(angle), o = 1.f - cosf(angle);
        for (int k = 0; k < 3; k++) {
            CfVec v = m.r[k];
            m.r[k] = v + cf_cross(w,v)*s + cf_cross(w,cf_cross(w,v))*o;
        }
    }
    return m;
}

static void cf_free(ClothFixed *s) {
    free(s->memory);
    memset(s, 0, sizeof *s);
}

static int cf_size(ClothFixed *s, unsigned n, unsigned pins, unsigned tracks) {
    if (s->memory && s->n == n && s->pins == pins && s->tracks == tracks) return 1;
    cf_free(s);
    size_t row = pins + tracks;
    CfVec *v = s->memory = calloc(5*(size_t)n + 2*(size_t)pins + (CF_HISTORY+1)*row + 1, sizeof *v);
    if (!v) return 0;
    s->n = n;
    s->pins = pins;
    s->tracks = tracks;
    s->a = v;              v += n;
    s->b = v;              v += n;
    s->b_prev = v;         v += n;
    s->shown = v;          v += n;
    s->slope = v;          v += n;
    s->pin_a = v;          v += pins;
    s->pin_b = v;          v += pins;
    s->past = v;           v += CF_HISTORY*row;
    s->lead = v;
    return 1;
}

static void cf_remember(ClothFixed *s, const CfVec *now, const uint16_t *pin, const CfVec *track, float dt) {
    s->row = s->rows ? (s->row + 1) % CF_HISTORY : 0;
    if (s->rows < CF_HISTORY) s->rows++;
    CfVec *row = s->past + (size_t)s->row * (s->pins + s->tracks);
    for (unsigned i = 0; i < s->pins; i++) row[i] = now[pin[i]];
    if (s->tracks) memcpy(row + s->pins, track, s->tracks * sizeof *row);
    s->past_dt[s->row] = dt;
}

// Pins and tracked vectors `ahead` seconds after this frame. The row this frame will add is not there yet: the newest
// row is the last frame's, dt ago.
static void cf_extrapolate(ClothFixed *s, const CfVec *now, const uint16_t *pin, const CfVec *track, float dt,
                           float ahead) {
    unsigned back = 0, row = s->row;
    float span = dt;
    while (span < CF_WINDOW && back + 1 < s->rows) {
        span += s->past_dt[row];
        row = (row + CF_HISTORY - 1) % CF_HISTORY;
        back++;
    }
    const CfVec *old = s->past + (size_t)row * (s->pins + s->tracks);
    float k = s->rows ? ahead / span : 0.f;
    for (unsigned i = 0; i < s->pins; i++) s->lead[i] = now[pin[i]] + (now[pin[i]] - old[i]) * k;
    for (unsigned i = 0; i < s->tracks; i++)
        s->lead[s->pins+i] = track[i] + (track[i] - old[s->pins+i]) * k;
}

static void cf_solve(ClothFixed *s, CfVec *now, CfVec *prev, const uint16_t *pin, CfSolve solve, void *context) {
    for (unsigned i = 0; i < s->n; i++) {
        now[i] = s->a[i];
        prev[i] = s->b_prev[i];
    }
    for (unsigned i = 0; i < s->pins; i++) {
        now[pin[i]] = s->pin_b[i] = s->lead[i];
        prev[pin[i]] = s->pin_a[i];
    }
    solve(context, s->lead + s->pins);
    memcpy(s->b, now, s->n * sizeof *now);
    memcpy(s->b_prev, prev, s->n * sizeof *prev);
}

// One rendered frame of dt seconds (sub: the length of one substep of it, the unit of now - prev). now holds the pins
// of this frame, prev those of the last one. Returns 0 when the caller has to run the solver itself with the frame's
// own step: up to 33 fps, where that is close enough to the fixed one, and over a jump of the body, which no extrapolation can follow.
static int cf_frame(ClothFixed *s, CfVec *now, CfVec *prev, unsigned n, const uint16_t *pin, unsigned pins,
                    const CfVec *track, unsigned tracks, float dt, float sub, CfSolve solve, void *context) {
    if (!(dt > 1.e-5f && dt < CF_STEP * .9f && sub > 0.f) || !cf_size(s, n, pins, tracks)) {
        s->valid = 0;
        return 0;
    }
    float scale = CF_STEP / dt;   // the number of substeps does not change
    // Anything else that writes the particles (a reset, a warp, another operator) starts over from what it wrote.
    if (s->valid) {
        for (unsigned i = 0, k = 0; i < n && s->valid; i++) {
            if (k < pins && pin[k] == i) { k++; continue; }   // the list is ascending; if not, the test below is stricter
            if (memcmp(&now[i], &s->shown[i], 12)) {
                int pinned = 0;
                for (unsigned j = 0; j < pins; j++) pinned |= pin[j] == i;
                if (!pinned) s->valid = 0;
            }
        }
    }
    const float reach = .5f + 60.f*dt;
    for (unsigned i = 0; i < pins; i++) {
        CfVec d = now[pin[i]] - (s->valid ? s->past[(size_t)s->row*(pins+tracks) + i] : prev[pin[i]]);
        if (!(cf_dot(d,d) < reach*reach)) {
            s->valid = 0;
            return 0;
        }
    }

    if (!s->valid) {
        // The arrays hold the last frame's cloth: that is state A, one frame ago.
        for (unsigned i = 0; i < n; i++) {
            s->a[i] = now[i];
            s->b_prev[i] = now[i] - (now[i] - prev[i]) * scale;
        }
        memset(s->slope, 0, n * sizeof *s->slope);
        for (unsigned i = 0; i < pins; i++) s->a[pin[i]] = s->pin_a[i] = prev[pin[i]];
        s->rows = 0;
        s->phase = dt;
        cf_extrapolate(s, now, pin, track, dt, CF_STEP - dt);
        for (unsigned i = 0; i < pins; i++)
            s->lead[i] = now[pin[i]] + (now[pin[i]] - prev[pin[i]]) * ((CF_STEP - dt) / dt);
        CfVec keep[pins + 1];
        for (unsigned i = 0; i < pins; i++) keep[i] = now[pin[i]];
        cf_solve(s, now, prev, pin, solve, context);
        for (unsigned i = 0; i < pins; i++) now[pin[i]] = keep[i];
        s->valid = 1;
    } else {
        s->phase += dt;
        if (s->phase >= CF_STEP) {
            s->phase -= CF_STEP;
            CfVec keep[pins + 1], old_a[pins + 1];
            const CfVec *last = s->past + (size_t)s->row * (pins + tracks);
            float t = 1.f - s->phase / dt;
            for (unsigned i = 0; i < pins; i++) {
                keep[i] = now[pin[i]];
                old_a[i] = s->pin_a[i];
                s->pin_a[i] = last[i] + (keep[i] - last[i]) * t;
            }
            CfMove m = cf_fit(s->pin_b, s->pin_a, pins);
            CfMove step = cf_fit(old_a, s->pin_b, pins);
            for (unsigned i = 0; i < n; i++) {
                s->slope[i] = cf_turn(m.r, s->b[i] - cf_carry(&step, s->a[i]));
                s->a[i] = cf_carry(&m, s->b[i]);
                s->b_prev[i] = s->a[i] - cf_turn(m.r, s->b[i] - s->b_prev[i]);
            }
            for (unsigned i = 0; i < pins; i++) s->a[pin[i]] = s->pin_a[i];
            cf_extrapolate(s, now, pin, track, dt, CF_STEP - s->phase);
            cf_solve(s, now, prev, pin, solve, context);
            for (unsigned i = 0; i < pins; i++) now[pin[i]] = keep[i];
        }
    }

    cf_remember(s, now, pin, track, dt);
    const CfVec *pose = s->past + (size_t)s->row * (pins + tracks);
    CfMove ma = cf_fit(s->pin_a, pose, pins), mb = cf_fit(s->pin_b, pose, pins);
    float t = s->phase / CF_STEP;
    for (unsigned i = 0; i < n; i++) {
        CfVec a = cf_carry(&ma, s->a[i]), b = cf_carry(&mb, s->b[i]);
        now[i] = a + (b - a) * (t*t*(2.f-t)) + cf_turn(ma.r, s->slope[i]) * (t*(1.f-t)*(1.f-t));
        now[i][3] = s->b[i][3];
        prev[i] = now[i] - cf_turn(mb.r, s->b[i] - s->b_prev[i]) / scale;
        prev[i][3] = s->b_prev[i][3];
    }
    for (unsigned i = 0; i < pins; i++) now[pin[i]] = prev[pin[i]] = pose[i];
    memcpy(s->shown, now, n * sizeof *now);
    return 1;
}
