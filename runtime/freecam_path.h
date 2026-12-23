// The free camera's recorded paths without any game state: a key's pose, the curve through the keys and the even
// path, which the camera travels at one speed (freecam.c; tests/photo_tools_check.c runs it on its own).
#pragma once
#include <math.h>

#define FCP_PI 3.14159265358979323846
enum { FCP_MAX_KEYS = 64, FCP_PARTS = 256 };   // FCP_PARTS: pieces a stretch between two keys is measured in
#define FCP_PITCH_MAX (85.0 * FCP_PI / 180.0)
#define FCP_FOV_MIN 15.0
#define FCP_FOV_MAX 120.0
#define FCP_TURN_RAD_S (40.0 * FCP_PI / 180.0)   // an even path slows down where the view would turn or roll faster
#define FCP_ZOOM_DEG_S 40.0                      // or zoom faster than this

typedef struct {
    double pos[3];
    double yaw, pitch, roll; // radians
    double fov_deg;          // 0 = game default, else 15..120
} FcKey;

static inline double fcp_clamp(double v, double lo, double hi) { return v < lo ? lo : v > hi ? hi : v; }
static inline double fcp_wrap(double target, double current) { return remainder(target - current, 2.0 * FCP_PI); }

static inline double fcp_catmull(double p0, double p1, double p2, double p3, double t) {
    double t2 = t * t, t3 = t2 * t;
    return 0.5 * ((2.0 * p1) + (-p0 + p2) * t +
                  (2.0 * p0 - 5.0 * p1 + 4.0 * p2 - p3) * t2 +
                  (-p0 + 3.0 * p1 - 3.0 * p2 + p3) * t3);
}

// The pose at u (0..1) of the Catmull-Rom curve through n keys; every stretch between two keys takes the same share of u.
static inline void fcp_eval(const FcKey *keys, int n, double u, FcKey *out) {
    if (n <= 0) return;
    if (n == 1) {
        *out = keys[0];
        return;
    }
    double segf = fcp_clamp(u, 0.0, 1.0) * (double)(n - 1);
    int i1 = (int)floor(segf);
    if (i1 >= n - 1) i1 = n - 2;
    double t = segf - (double)i1;
    int i0 = i1 > 0 ? i1 - 1 : 0, i2 = i1 + 1, i3 = i2 + 1 < n ? i2 + 1 : n - 1;

    const FcKey *k0 = &keys[i0], *k1 = &keys[i1], *k2 = &keys[i2], *k3 = &keys[i3];
    for (int k = 0; k < 3; k++) out->pos[k] = fcp_catmull(k0->pos[k], k1->pos[k], k2->pos[k], k3->pos[k], t);

    // Unwrap consecutive yaws & rolls so spline never spins 360 degrees across +/-pi
    double y1 = k1->yaw;
    double y0 = y1 + fcp_wrap(k0->yaw, y1);
    double y2 = y1 + fcp_wrap(k2->yaw, y1);
    double y3 = y2 + fcp_wrap(k3->yaw, y2);
    out->yaw = remainder(fcp_catmull(y0, y1, y2, y3, t), 2.0 * FCP_PI);

    double r1 = k1->roll;
    double r0 = r1 + fcp_wrap(k0->roll, r1);
    double r2 = r1 + fcp_wrap(k2->roll, r1);
    double r3 = r2 + fcp_wrap(k3->roll, r2);
    out->roll = remainder(fcp_catmull(r0, r1, r2, r3, t), 2.0 * FCP_PI);

    out->pitch = fcp_clamp(fcp_catmull(k0->pitch, k1->pitch, k2->pitch, k3->pitch, t), -FCP_PITCH_MAX, FCP_PITCH_MAX);

    // FOV: if all keys are 0 (game default), keep 0; otherwise substitute 50 deg for any 0 key
    if (k1->fov_deg <= 0.5 && k2->fov_deg <= 0.5) {
        out->fov_deg = 0.0;
    } else {
        double f0 = k0->fov_deg > 0.5 ? k0->fov_deg : 50.0;
        double f1 = k1->fov_deg > 0.5 ? k1->fov_deg : 50.0;
        double f2 = k2->fov_deg > 0.5 ? k2->fov_deg : 50.0;
        double f3 = k3->fov_deg > 0.5 ? k3->fov_deg : 50.0;
        out->fov_deg = fcp_clamp(fcp_catmull(f0, f1, f2, f3, t), FCP_FOV_MIN, FCP_FOV_MAX);
    }
}

// What lies between two poses: metres moved, radians turned (with the roll) and degrees zoomed.
static inline void fcp_gap(const FcKey *a, const FcKey *b, double out[3]) {
    double d = 0.0, dyaw = fcp_wrap(b->yaw, a->yaw) * cos(0.5 * (a->pitch + b->pitch));
    double dpitch = b->pitch - a->pitch, droll = fcp_wrap(b->roll, a->roll);
    for (int k = 0; k < 3; k++) d += (b->pos[k] - a->pos[k]) * (b->pos[k] - a->pos[k]);
    out[0] = sqrt(d);
    out[1] = sqrt(dyaw * dyaw + dpitch * dpitch + droll * droll);
    out[2] = fabs((b->fov_deg > 0.5 ? b->fov_deg : 50.0) - (a->fov_deg > 0.5 ? a->fov_deg : 50.0));
}

// ---- Even paths: the camera keeps its metres a second all along, however far apart the keys are.
//
// The curve through the positions is a centripetal Catmull-Rom one: where keys lie at very different distances the
// uniform one above runs past a key and comes back. A stretch between two keys takes the time its length needs at the
// path's speed, and longer when the view turns or zooms so far on it that it would whip round. Turning, rolling and
// zooming then run on that time, eased from key to key and never past a key's own angle.
typedef struct {
    int n;                                                // keys, 0 when there is no path
    double start[FCP_MAX_KEYS];                           // when the camera is at each key, 0..1
    double arc[FCP_MAX_KEYS - 1][FCP_PARTS + 1];          // share of a stretch's length reached after each piece of it
} FcPlan;

static inline void fcp_even_pos(const FcKey *keys, int n, int s, double t, double out[3]) {
    const double *p[4] = {keys[s > 0 ? s - 1 : 0].pos, keys[s].pos, keys[s + 1].pos, keys[s + 2 < n ? s + 2 : n - 1].pos};
    double w[3], t2 = t * t, t3 = t2 * t;   // the square root of each distance is what the curve counts in
    for (int i = 0; i < 3; i++) {
        double d = 0.0;
        for (int k = 0; k < 3; k++) d += (p[i + 1][k] - p[i][k]) * (p[i + 1][k] - p[i][k]);
        w[i] = fmax(sqrt(sqrt(d)), 1e-4);
    }
    for (int k = 0; k < 3; k++) {
        double line = p[2][k] - p[1][k], m1 = line, m2 = line;   // at the path's ends it leaves and arrives straight
        if (s > 0) m1 = w[1] * ((p[1][k] - p[0][k]) / w[0] - (p[2][k] - p[0][k]) / (w[0] + w[1]) + line / w[1]);
        if (s + 2 < n) m2 = w[1] * (line / w[1] - (p[3][k] - p[1][k]) / (w[1] + w[2]) + (p[3][k] - p[2][k]) / w[2]);
        out[k] = (2 * t3 - 3 * t2 + 1) * p[1][k] + (t3 - 2 * t2 + t) * m1 + (3 * t2 - 2 * t3) * p[2][k] + (t3 - t2) * m2;
    }
}

static inline void fcp_plan(const FcKey *keys, int n, double seconds, FcPlan *out) {
    double metres[FCP_MAX_KEYS - 1], need[FCP_MAX_KEYS - 1], all = 0.0, sum = 0.0, gap[3];
    int pauses = 0;
    out->n = n >= 2 && n <= FCP_MAX_KEYS ? n : 0;
    if (!out->n) return;
    for (int s = 0; s < n - 1; s++) {
        double a[3], b[3], *arc = out->arc[s];
        arc[0] = 0.0;
        fcp_even_pos(keys, n, s, 0.0, a);
        for (int i = 1; i <= FCP_PARTS; i++) {
            double d = 0.0;
            fcp_even_pos(keys, n, s, i / (double)FCP_PARTS, b);
            for (int k = 0; k < 3; k++) d += (b[k] - a[k]) * (b[k] - a[k]), a[k] = b[k];
            arc[i] = arc[i - 1] + sqrt(d);
        }
        metres[s] = arc[FCP_PARTS];
        for (int i = 1; i <= FCP_PARTS; i++) arc[i] = metres[s] > 1e-6 ? arc[i] / metres[s] : i / (double)FCP_PARTS;
        fcp_gap(&keys[s], &keys[s + 1], gap);
        need[s] = fmax(gap[1] / FCP_TURN_RAD_S, gap[2] / FCP_ZOOM_DEG_S);
        // two keys at the same pose are a pause; it keeps the share of the time an uneven path gives it
        if (metres[s] < 0.05 && gap[1] < 0.01 && gap[2] < 0.5) need[s] = -1.0, pauses++;
        else all += metres[s];
    }
    double share = 1.0 / (n - 1), moving = 1.0 - pauses * share;
    for (int s = 0; s < n - 1; s++) {
        if (need[s] < 0.0) continue;
        if (all > 1e-6) need[s] = fmax(need[s], metres[s] / all * moving * seconds);
        sum += need[s];
    }
    out->start[0] = 0.0;
    for (int s = 0; s < n - 1; s++)
        out->start[s + 1] = out->start[s] + (need[s] < 0.0 ? share : need[s] / sum * moving);
    for (int s = 1; s < n; s++) out->start[s] /= out->start[n - 1];
}

// The slope at a key between two stretches of slopes a and b that take ta and tb: 0 where the value turns back, and never
// so steep that the curve would run past a key.
static inline double fcp_slope(double a, double ta, double b, double tb) {
    if (a * b <= 0.0) return 0.0;
    double m = (a * tb + b * ta) / (ta + tb), most = 3.0 * fmin(fabs(a), fabs(b));
    return fabs(m) > most ? copysign(most, a) : m;
}

// The pose at the share t (0..1) of an even path's time.
static inline void fcp_even_eval(const FcKey *keys, const FcPlan *plan, double t, FcKey *out) {
    int n = plan->n, s = 0;
    if (!n) return;
    t = fcp_clamp(t, 0.0, 1.0);
    while (s < n - 2 && t >= plan->start[s + 1]) s++;
    double len = plan->start[s + 1] - plan->start[s], x = len > 1e-12 ? fcp_clamp((t - plan->start[s]) / len, 0.0, 1.0) : 1.0;

    const double *arc = plan->arc[s];
    int lo = 0, hi = FCP_PARTS;
    while (hi - lo > 1) {
        int mid = (lo + hi) / 2;
        if (arc[mid] <= x) lo = mid;
        else hi = mid;
    }
    double piece = arc[hi] - arc[lo];
    fcp_even_pos(keys, n, s, (lo + (piece > 1e-12 ? fcp_clamp((x - arc[lo]) / piece, 0.0, 1.0) : 1.0)) / FCP_PARTS, out->pos);

    double x2 = x * x, x3 = x2 * x, v[4];
    for (int c = 0; c < 4; c++) {   // yaw, pitch, roll, zoom
        double d[3] = {0}, w[3] = {1, 1, 1}, from = 0.0;
        for (int i = 0; i < 3; i++) {
            int k = s - 1 + i;
            if (k < 0 || k + 1 >= n) continue;
            const FcKey *a = &keys[k], *b = &keys[k + 1];
            double fa = a->fov_deg > 0.5 ? a->fov_deg : 50.0, fb = b->fov_deg > 0.5 ? b->fov_deg : 50.0;
            d[i] = c == 0 ? fcp_wrap(b->yaw, a->yaw) : c == 1 ? b->pitch - a->pitch : c == 2 ? fcp_wrap(b->roll, a->roll) : fb - fa;
            w[i] = fmax(plan->start[k + 1] - plan->start[k], 1e-9);
            d[i] /= w[i];
            if (i == 1) from = c == 0 ? a->yaw : c == 1 ? a->pitch : c == 2 ? a->roll : fa;
        }
        double m1 = s > 0 ? fcp_slope(d[0], w[0], d[1], w[1]) : d[1], m2 = s + 2 < n ? fcp_slope(d[1], w[1], d[2], w[2]) : d[1];
        v[c] = from + w[1] * ((x3 - 2 * x2 + x) * m1 + (3 * x2 - 2 * x3) * d[1] + (x3 - x2) * m2);
    }
    out->yaw = remainder(v[0], 2.0 * FCP_PI);
    out->pitch = fcp_clamp(v[1], -FCP_PITCH_MAX, FCP_PITCH_MAX);
    out->roll = remainder(v[2], 2.0 * FCP_PI);
    out->fov_deg = keys[s].fov_deg <= 0.5 && keys[s + 1].fov_deg <= 0.5 ? 0.0 : fcp_clamp(v[3], FCP_FOV_MIN, FCP_FOV_MAX);
}
