// A text that grows as it is written to. When memory runs out it stops growing and says so in failed.
#pragma once
#include <stdarg.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct { char *b; size_t n, cap; int failed; } CoopText;   // b[n] is 0 once anything was written

static inline int text_room(CoopText *t, size_t more) {
    if (t->failed) return 0;
    if (t->n + more < t->cap) return 1;
    size_t cap = t->cap ? t->cap : 256;
    while (cap <= t->n + more) cap *= 2;
    char *b = realloc(t->b, cap);
    if (!b) { t->failed = 1; return 0; }
    t->b = b, t->cap = cap;
    return 1;
}
static inline void text_bytes(CoopText *t, const char *s, size_t n) {
    if (!text_room(t, n)) return;
    memcpy(t->b + t->n, s, n), t->n += n, t->b[t->n] = 0;
}
__attribute__((format(printf, 2, 3))) static inline void text_add(CoopText *t, const char *fmt, ...) {
    for (int again = 0; again < 2; again++) {
        size_t room = t->cap - t->n;
        va_list ap;
        va_start(ap, fmt);
        int k = vsnprintf(t->b ? t->b + t->n : NULL, t->b ? room : 0, fmt, ap);
        va_end(ap);
        if (k < 0) { t->failed = 1; return; }
        if (t->b && (size_t)k < room) { t->n += (size_t)k; return; }
        if (!text_room(t, (size_t)k + 1)) return;
    }
}
static inline void text_free(CoopText *t) { free(t->b), *t = (CoopText){0}; }
