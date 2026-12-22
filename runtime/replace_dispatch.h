// The checked copies of lifted functions (recomp/replace.py checked_copy, runtime/replace_check.c): where their calls and
// jumps go. A copy reaches other copies by name; every other target goes through rt_replace_dispatch.
#pragma once
#include "cpu.h"

void rt_replace_dispatch(Cpu *c);   // the copy of the function at c->pc, else the end of the check

// A bound PLT stub (runtime/pltdirect.h) in a copy: f is the copy of its function
#define RT_REPLACE_PLT(c, f, t)                                                        \
    do {                                                                               \
        if (__builtin_expect((c)->pc == (t), 1)) __attribute__((musttail)) return f(c); \
        __attribute__((musttail)) return rt_replace_dispatch(c);                       \
    } while (0)
