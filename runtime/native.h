// What our own functions see of the runtime when they stand in for game functions (recomp/patches.py `replace`,
// docs/native-functions.md): the types of a signature and calls back into the game.
//
// Guest addresses are host addresses, so a pointer argument can be read and written as it is. The function runs on the
// host's stack. The guest's stack pointer still points at the caller's frame, so guest code it calls gets its frames below.
#pragma once
#include <stdint.h>

#include "cpu.h"

// Aggregates that AAPCS64 passes and returns in consecutive registers: two X registers, or up to four S or D registers
typedef struct { uint64_t lo, hi; } nu64x2;
typedef struct { float x, y; } nf32x2;
typedef struct { float x, y, z; } nf32x3;
typedef struct { float x, y, z, w; } nf32x4;
typedef struct { double x, y; } nf64x2;
typedef struct { double x, y, z; } nf64x3;
typedef struct { double x, y, z, w; } nf64x4;
typedef uint32_t nv128 __attribute__((vector_size(16)));   // one V register; cast to other vector types as needed

// A call of the guest function at the absolute address fn, for a function whose signature starts with cpu. Set the
// arguments in c->x[0..7] and c->v[0..7] first (rt_native_set_f32 for a float), or use rt_native_call_x for whole numbers,
// and read the result from c->x[0] or c->v[0] after it. The call may change every register AAPCS64 lets a function
// change, so save what is needed again in C variables.
void rt_native_call(Cpu *c, uint64_t fn);
uint64_t rt_native_call_x(Cpu *c, uint64_t fn, int n, ...);   // n <= 8 arguments, each cast to uint64_t; returns x0

static inline void rt_native_set_f32(Cpu *c, int n, float f) {
    __uint128_t v = 0;
    memcpy(&v, &f, sizeof f);
    c->v[n] = v;
}
static inline float rt_native_get_f32(const Cpu *c, int n) {
    float f;
    memcpy(&f, &c->v[n], sizeof f);
    return f;
}
