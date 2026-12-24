#pragma once
#include <stdio.h>
#include <string.h>

// The optional last pose field is in quarter hearts. Temporary hearts can
// exceed the permanent maximum. Never use peer telemetry to change game life.
typedef struct { int life, maximum, dying; } CoopVitals;

static inline CoopVitals coop_vitals_read(const char *s) {
    CoopVitals v = {-1, 0, 0};
    if (!s || !*s || strlen(s) > 9 || s[strspn(s, "0123456789,")]) return v;
    int q, m, d;
    char extra;
    if (sscanf(s, "%3d,%3d,%1d%c", &q, &m, &d, &extra) == 3 && q <= 400 && m <= 400 && d <= 1)
        v = (CoopVitals){q, m, d};
    return v;
}
