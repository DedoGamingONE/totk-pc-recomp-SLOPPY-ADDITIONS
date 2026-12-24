// The checked copies of lifted functions (recomp/replace.py checked_copy, runtime/replace_check.c): where their calls and
// jumps go. A copy reaches other copies by name; every other target goes through rt_replace_dispatch.
#pragma once
#include "cpu.h"

void RT_LIFTED rt_replace_dispatch(CpuB *cb);   // the copy of the function at c->pc, else the end of the check

// A bound PLT stub (runtime/pltdirect.h) in a copy: f is the copy of its function
#define RT_REPLACE_PLT(c, f, t)                                                        \
    do {                                                                               \
        if (__builtin_expect((c)->pc == (t), 1)) __attribute__((musttail)) return f(CPUB(c)); \
        __attribute__((musttail)) return rt_replace_dispatch(CPUB(c));                       \
    } while (0)
