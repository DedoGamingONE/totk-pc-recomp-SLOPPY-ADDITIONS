#include "coop_track.h"
#include <math.h>
#include <string.h>
#include "coop_math.h"

enum { GAP_MS = 1000, JUMP_M = 50 };          // after either the motion starts over
enum { AHEAD_MS = 200, PACE_MS = 60 };        // how far a motion is carried on past the newest pose, and what its speed is taken from
enum { SNAP_MS = 250 };                       // the shown moment this far off jumps; closer, it catches up unseen
static const double kCatchUp = 0.08;          // that much faster or slower than real time

static const Pose *at(const Track *t, int i) { return &t->kept[(t->last + TRACK_KEPT - t->n + 1 + i) % TRACK_KEPT]; }   // 0 the oldest
const Pose *track_newest(const Track *t) { return t->n ? &t->kept[t->last] : NULL; }
void track_clear(Track *t) { t->n = 0; }

static void count(Track *t, double now, int first) {
    if (now - t->sec >= 1000) {
        t->seen.updates = now - t->sec < 2000 ? t->updates : 0, t->seen.gap_ms = t->gap;
        t->sec = now, t->updates = t->gap = 0;
    }
    int gap = first ? 0 : (int)fmin(now - t->heard, 99999);
    t->updates++;
    if (gap > t->gap) t->gap = gap;
}

void track_add(Track *t, const Pose *p, double now) {
    const Pose *old = track_newest(t);
    int first = !t->heard, over = !old || p->t <= old->t || p->t - old->t > GAP_MS || fabsf(p->pos[1] - old->pos[1]) + hypotf(p->pos[0] - old->pos[0], p->pos[2] - old->pos[2]) > JUMP_M;
    double diff = now - (double)p->t;
    coop_arrival(&t->timing, over ? 0 : p->t - old->t, (int64_t)(now - t->heard), over);
    count(t, now, first);
    if (over) t->n = 0, t->play_at = 0;
    if (over || now - t->clock_at >= GAP_MS) {   // a pose that came fast tells the clocks' difference; those of the last second or two count
        t->clock[1] = over ? diff : t->clock[0];
        t->clock[0] = diff, t->clock_at = now;
    } else if (diff < t->clock[0]) t->clock[0] = diff;
    if (first || diff < t->best || (old && p->t < old->t)) t->best = diff;
    t->seen.late_ms = (int)fmin(diff - t->best, 99999);
    t->heard = now;
    t->last = (t->last + 1) % TRACK_KEPT, t->kept[t->last] = *p;
    if (t->n < TRACK_KEPT) t->n++;
}

// The moment shown runs with real time; what the clocks and the delay ask for only makes it a little faster or slower, so a
// pose that came late or early is not seen as a stutter.
static double play(Track *t, double now) {
    double want = now - fmin(t->clock[0], t->clock[1]) - t->timing.delay, step = now - t->play_at;
    double off = want - (t->play + step);
    if (!t->play_at || fabs(off) > SNAP_MS) t->play = want;
    else t->play += step + fmax(-kCatchUp * step, fmin(kCatchUp * step, off));
    t->play_at = now;
    return t->play;
}

int track_view(Track *t, double now, TrackView *v) {
    if (!t->n) return 0;
    double m = play(t, now);
    int i = t->n - 1;
    while (i > 0 && (double)at(t, i)->t > m) i--;           // the newest at or before that moment, else the oldest
    int j = i + 1;
    if (j == t->n) {                                        // past the newest: on as fast as it was going
        j = i;
        while (i > 0 && at(t, j)->t - at(t, i)->t < PACE_MS) i--;
    }
    v->a = at(t, i), v->b = at(t, j);
    double span = (double)(v->b->t - v->a->t);
    v->u = span > 0 ? (float)fmax(0, fmin(m - (double)v->a->t, span + AHEAD_MS) / span) : 0;
    v->shown = v->u >= 1 ? v->b : v->a;
    return 1;
}

void track_place(const TrackView *v, float pos[3], float rot[4]) {
    for (int i = 0; i < 3; i++) pos[i] = v->a->pos[i] + (v->b->pos[i] - v->a->pos[i]) * v->u;
    if (rot) quat_mix(v->a->rot, v->b->rot, fminf(v->u, 1), rot);
}

int track_part(const Track *t, int part, TrackView *v) {
    if (part != POSE_LINK && v->shown->part[part].state == PART_NONE) return 0;
    const Pose *a = NULL, *b = NULL;
    for (int i = t->n - 1; i >= 0; i--) {
        const Pose *p = at(t, i);
        if (p->part[part].state != PART_HERE) continue;
        if ((double)p->t > t->play) { b = p; continue; }
        a = p;
        break;
    }
    if (!a) a = b;
    if (!b) b = a;
    if (!a) return 0;
    v->a = a, v->b = b;
    v->u = b->t > a->t ? (float)fmax(0, fmin(1, (t->play - (double)a->t) / (double)(b->t - a->t))) : 0;
    return 1;
}
