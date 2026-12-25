// One other player's motion: the poses that came lately and the moment of theirs that is shown now. Poses arrive unevenly, so
// they are shown a little late (coop_timing.h says how much) and blended to every frame in between. No clock of its own: the
// caller says what time it is, in ms.
#pragma once
#include "coop_pose.h"
#include "coop_timing.h"

enum { TRACK_KEPT = 24 };
typedef struct {
    Pose kept[TRACK_KEPT];          // a ring; `last` is the newest
    int n, last;
    CoopTiming timing;
    double heard;                   // when the newest came
    double clock[2], clock_at;      // the smallest difference between the clocks in this second and the one before, and its start
    double play, play_at;           // the moment of theirs shown, and when it was; play_at 0: not started
    double best;                    // the smallest difference of all: what the newest pose came later than
    double sec;                     // the second being counted
    int updates, gap;
    struct { int updates, gap_ms, late_ms; } seen;   // the last whole second; the newest pose
} Track;

typedef struct { const Pose *a, *b, *shown; float u; } TrackView;   // between a and b; the one whose state counts

void track_add(Track *t, const Pose *p, double now);
void track_clear(Track *t);                                       // nothing to show until the next pose; the rest stays
const Pose *track_newest(const Track *t);                         // NULL none
int track_view(Track *t, double now, TrackView *v);               // 0 nothing to show
void track_place(const TrackView *v, float pos[3], float rot[4]); // Link's; rot may be NULL
// The two poses around that moment that have the part's bones, for a body that is there now; 0 none.
int track_part(const Track *t, int part, TrackView *v);
