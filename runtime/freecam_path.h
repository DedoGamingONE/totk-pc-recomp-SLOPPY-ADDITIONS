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
    double seconds;          // how long the camera takes from here to the next key, 0 = what the whole path's time gives
    int curve;               // FCP_*: how it travels there
} FcKey;

// The way from a key to the next. Smooth keeps the speed even through the keys, the next four are the usual curves
// between two standing starts, and hold stays at the key and then cuts to the next.
enum { FCP_SMOOTH, FCP_LINEAR, FCP_EASE_IN, FCP_EASE_OUT, FCP_EASE_BOTH, FCP_HOLD, FCP_CURVES };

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
    double metres[FCP_MAX_KEYS - 1];                      // that length
    // The rest is fcp_sequence's:
    double seconds;                                       // the whole path's time
    int timed;                                            // a key has a time or a curve of its own
    int even, ease;                                       // the settings the plan was made for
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
    double need[FCP_MAX_KEYS - 1], *metres = out->metres, all = 0.0, sum = 0.0, gap[3];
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

// The stretch the camera is on at the share t (0..1) of the path's time, and how much of its time (x) has passed.
static inline int fcp_stretch(const FcPlan *plan, double t, double *x) {
    int s = 0;
    t = fcp_clamp(t, 0.0, 1.0);
    while (s < plan->n - 2 && t >= plan->start[s + 1]) s++;
    double len = plan->start[s + 1] - plan->start[s];
    *x = len > 1e-12 ? fcp_clamp((t - plan->start[s]) / len, 0.0, 1.0) : 1.0;
    return s;
}

// The slopes at the two ends of stretch s whose value changes at the rates d[1] on it, d[0] before it and d[2] after it,
// over the times w. Next to a cut (FCP_HOLD) nothing carries over: the camera starts at speed and stops where it holds.
static inline void fcp_ends(const FcKey *keys, const FcPlan *plan, int s, const double d[3], const double w[3], double m[2]) {
    int n = plan->n, before = s > 0 && !(plan->timed && keys[s - 1].curve == FCP_HOLD), after = s + 2 < n;
    m[0] = before ? fcp_slope(d[0], w[0], d[1], w[1]) : d[1];
    m[1] = after ? fcp_slope(d[1], w[1], d[2], w[2]) : d[1];
    if (!plan->timed) return;
    if (after && keys[s + 1].curve == FCP_HOLD) m[1] = 0.0;
    if (plan->ease && !s) m[0] = 0.0;
    if (plan->ease && !after) m[1] = 0.0;
}

static inline double fcp_hermite(double x, double m1, double d, double m2) {
    double x2 = x * x, x3 = x2 * x;
    return (x3 - 2 * x2 + x) * m1 + (3 * x2 - 2 * x3) * d + (x3 - x2) * m2;
}

// The pose on stretch s with the share xp of its length behind it and its turn and zoom at xr; straight: those run
// straight from key to key, for a curve that has its own easing in xr.
static inline void fcp_even_at(const FcKey *keys, const FcPlan *plan, int s, double xp, double xr, int straight, FcKey *out) {
    int n = plan->n;
    double x = xp;
    const double *arc = plan->arc[s];
    int lo = 0, hi = FCP_PARTS;
    while (hi - lo > 1) {
        int mid = (lo + hi) / 2;
        if (arc[mid] <= x) lo = mid;
        else hi = mid;
    }
    double piece = arc[hi] - arc[lo];
    fcp_even_pos(keys, n, s, (lo + (piece > 1e-12 ? fcp_clamp((x - arc[lo]) / piece, 0.0, 1.0) : 1.0)) / (double)FCP_PARTS, out->pos);

    double v[4];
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
        double m[2] = {d[1], d[1]};
        if (!straight) fcp_ends(keys, plan, s, d, w, m);
        v[c] = from + w[1] * fcp_hermite(xr, m[0], d[1], m[1]);
    }
    out->yaw = remainder(v[0], 2.0 * FCP_PI);
    out->pitch = fcp_clamp(v[1], -FCP_PITCH_MAX, FCP_PITCH_MAX);
    out->roll = remainder(v[2], 2.0 * FCP_PI);
    out->fov_deg = keys[s].fov_deg <= 0.5 && keys[s + 1].fov_deg <= 0.5 ? 0.0 : fcp_clamp(v[3], FCP_FOV_MIN, FCP_FOV_MAX);
}

// The pose at the share t (0..1) of an even path's time.
static inline void fcp_even_eval(const FcKey *keys, const FcPlan *plan, double t, FcKey *out) {
    double x;
    if (!plan->n) return;
    int s = fcp_stretch(plan, t, &x);
    fcp_even_at(keys, plan, s, x, x, 0, out);
}

// ---- Sequences: a path whose keys may have a time and a curve of their own.
//
// Without either, playback is what it always was: the plan above when the path is even, equal shares otherwise, and ease
// bends the time of the whole path. As soon as one key has a time or a curve, every key is passed at its own second:
// stretches without a time keep the seconds the whole path's time gives them, and ease only starts the first stretch and
// ends the last one softly.
static inline void fcp_sequence(const FcKey *keys, int n, double seconds, int even, int ease, FcPlan *out) {
    out->timed = 0;
    fcp_plan(keys, n, seconds, out);
    out->seconds = seconds, out->even = even, out->ease = ease;
    if (!out->n) return;
    if (!even) for (int s = 0; s < n; s++) out->start[s] = s / (double)(n - 1);
    for (int s = 0; s < n - 1; s++) out->timed |= keys[s].seconds > 0.0 || keys[s].curve != FCP_SMOOTH;
    if (!out->timed) return;
    double len[FCP_MAX_KEYS - 1], all = 0.0;
    for (int s = 0; s < n - 1; s++) {
        len[s] = keys[s].seconds > 0.0 ? keys[s].seconds : (out->start[s + 1] - out->start[s]) * seconds;
        all += len[s];
    }
    out->seconds = all, out->start[0] = 0.0;
    for (int s = 0; s < n - 1; s++) out->start[s + 1] = out->start[s] + len[s] / all;
    out->start[n - 1] = 1.0;
}

// The pose at a second of the sequence.
static inline void fcp_sequence_at(const FcKey *keys, const FcPlan *plan, double second, FcKey *out) {
    if (!plan->n) return;
    double t = fcp_clamp(second / plan->seconds, 0.0, 1.0), x;
    if (!plan->timed) {
        if (plan->ease) t = t * t * (3.0 - 2.0 * t);
        if (plan->even) fcp_even_eval(keys, plan, t, out);
        else fcp_eval(keys, plan->n, t, out);
        return;
    }
    int s = fcp_stretch(plan, t, &x), curve = keys[s].curve;
    double xp = x;
    if (curve == FCP_SMOOTH) {
        double d[3] = {0}, w[3] = {1, 1, 1}, m[2];
        for (int i = 0; i < 3; i++) {
            int k = s - 1 + i;
            if (k < 0 || k + 1 >= plan->n) continue;
            w[i] = fmax(plan->start[k + 1] - plan->start[k], 1e-9);
            d[i] = (plan->even ? plan->metres[k] : 1.0) / w[i];
        }
        fcp_ends(keys, plan, s, d, w, m);
        if (d[1] * w[1] > 1e-6) xp = fcp_clamp(fcp_hermite(x, m[0], d[1], m[1]) / d[1], 0.0, 1.0);
    } else {
        xp = curve == FCP_EASE_IN ? x * x : curve == FCP_EASE_OUT ? x * (2.0 - x) : curve == FCP_EASE_BOTH ? x * x * (3.0 - 2.0 * x)
           : curve == FCP_HOLD ? (x >= 1.0 ? 1.0 : 0.0) : x;
    }
    if (plan->even) fcp_even_at(keys, plan, s, xp, curve == FCP_SMOOTH ? x : xp, curve != FCP_SMOOTH, out);
    else fcp_eval(keys, plan->n, (s + xp) / (plan->n - 1), out);
}

// The second at which the camera passes key i.
static inline double fcp_key_second(const FcPlan *plan, int i) {
    if (!plan->n) return 0.0;
    double u = plan->start[i < 0 ? 0 : i >= plan->n ? plan->n - 1 : i];
    if (!plan->timed && plan->ease) u = 0.5 - sin(asin(fcp_clamp(1.0 - 2.0 * u, -1.0, 1.0)) / 3.0);   // where the bent time is u
    return u * plan->seconds;
}

// A whole path moved by move metres and turned by turn radians about its root point: every key keeps its place among the
// others, and its view turns along. The root moves too.
static inline void fcp_move_path(FcKey *keys, int n, double root[3], const double move[3], double turn) {
    double c = cos(turn), s = sin(turn);
    for (int i = 0; i < n; i++) {
        double x = keys[i].pos[0] - root[0], z = keys[i].pos[2] - root[2];   // yaw grows from +z toward +x
        keys[i].pos[0] = root[0] + x * c + z * s + move[0];
        keys[i].pos[1] += move[1];
        keys[i].pos[2] = root[2] + z * c - x * s + move[2];
        keys[i].yaw = remainder(keys[i].yaw + turn, 2.0 * FCP_PI);
    }
    for (int k = 0; k < 3; k++) root[k] += move[k];
}
