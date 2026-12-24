// The "game" of tests/replace_test.py: plain C compiled for ARM64, lifted by recomp/gen.py. Made up for the test.
typedef unsigned char u8;
typedef unsigned short u16;
typedef unsigned int u32;
typedef unsigned long long u64;
typedef signed char i8;
typedef short i16;
typedef int i32;
typedef long long i64;
typedef float v4 __attribute__((vector_size(16)));
typedef struct { float x, y, z; } f3;
typedef struct { float x, y, z, w; } f4;
typedef struct { double x, y; } d2;
typedef struct { u64 lo, hi; } u2;
typedef struct { u64 a[5]; } big;
#define GAME __attribute__((noinline, used, section(".text.game")))

u32 g_state[64];                      // .bss: the game's own memory
u64 (*g_table[4])(u64);               // filled by the harness: indirect calls
volatile u32 g_ticker;                // another thread changes it
u32 g_lock;

GAME i64 t_ints(i32 a, u64 b, u8 c, i16 d, _Bool e) { return a * 3ll - (i64)(b >> 3) + c * d + (e ? 1000 : -7); }
GAME float t_floats(float a, double b, float c) { return (float)(a * b) - c; }
GAME u64 t_stack(u64 a, u64 b, u64 c, u64 d, u64 e, u64 f, u64 g, u64 h, u8 i, u64 j, float k0, float k1, float k2,
                 float k3, float k4, float k5, float k6, float k7, float k8, i32 l) {
    return a + b * 2 + c * 3 + d * 4 + e * 5 + f * 6 + g * 7 + h * 8 + i * 9 + j * 10
        + (u64)(i64)((k0 + k1 + k2 + k3 + k4 + k5 + k6 + k7) * 4 - k8) + (u64)(i64)l;
}
GAME f3 t_cross(f3 a, f3 b) {
    return (f3){a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}
GAME f4 t_hfa4(f4 a, float s) { return (f4){a.x * s, a.y + s, a.z - s, a.w / 2}; }
GAME d2 t_doubles(d2 a, double b) { return (d2){a.x + b, a.y * b}; }
GAME v4 t_vector(v4 a, v4 b) { return a * b + a; }
// Aggregates that do not fit the registers left, which closes those for the arguments after them
GAME u64 t_spill(u64 a, u64 b, u64 c, u64 d, u64 e, u64 f, u64 g, u2 p, u64 q, float k0, float k1, float k2, float k3,
                 float k4, float k5, f3 v, float w, u8 r, v4 z, u16 last) {
    return a ^ b ^ c ^ d ^ e ^ f ^ g ^ p.lo * 3 ^ p.hi * 5 ^ q * 7
        ^ (u64)(i64)(k0 + k1 + k2 + k3 + k4 + k5 + v.x * 2 + v.y * 4 + v.z * 8 + w * 16) ^ r * 11u ^ (u64)(i64)(z[0] + z[3] * 2) ^ last * 13u;
}
GAME u64 t_spill_from(const u64 *p, const float *k) {
    return t_spill(p[0], p[1], p[2], p[3], p[4], p[5], p[6], (u2){p[7], p[8]}, p[9], k[0], k[1], k[2], k[3], k[4], k[5],
                   (f3){k[6], k[7], k[8]}, k[9], (u8)p[10], (v4){k[10], k[11], k[12], k[13]}, (u16)p[11]);
}
GAME u2 t_pair(u2 a, u64 b) { return (u2){a.lo ^ b, a.hi + b}; }
GAME big t_sret(u64 a, u32 b) { big r; for (int i = 0; i < 5; i++) r.a[i] = a * (u64)(i + 1) + b; return r; }
GAME i8 t_i8(i32 a) { return (i8)(a >> 1); }
GAME _Bool t_bool(u64 a, u64 b) { return a < b; }

// Memory: words, single bytes, a block copy, the game's globals
GAME void t_write(u32 *dst, u32 n, u32 seed) {
    u32 last = 0;
    for (u32 i = 0; i < n; i++) last = dst[i] = seed * (i + 1) ^ (seed >> 7);
    ((u8 *)dst)[n * 4 + 1] = (u8)seed;
    __builtin_memcpy((u8 *)dst + n * 4 + 5, &g_state[3], 7);
    g_state[seed % 64] += last;
}

GAME u64 t_inner(u64 a) { g_state[1]++; return a * 5 + 1; }
GAME u64 t_outer(u64 a) { return t_inner(a) + t_inner(a + 1); }           // direct calls of a replaced function
GAME u64 t_through(u32 i, u64 a) { return g_table[i & 3](a) ^ 0xFF; }     // indirect ones
GAME u64 t_tail(u64 a) { return t_inner(a + 9); }

GAME u64 t_square(u64 a) { g_state[2]++; return a * a; }                  // called back by the replacements
GAME u64 t_apply(u64 *p, u32 n, u64 (*fn)(u64)) {
    u64 sum = 0;
    for (u32 i = 0; i < n; i++) sum += p[i] = fn(p[i]);
    return sum;
}

GAME u32 t_atomic(u32 *p) { return __atomic_fetch_add(p, 1, __ATOMIC_SEQ_CST); }
GAME u32 t_sometimes(u32 *p, u32 lock) { p[1] += 3; if (lock) p[2] = t_atomic(&p[0]); p[3] = p[1] ^ 5; return p[3]; }

GAME u32 t_wrong(u32 *p, u32 how) { p[0] = 17; p[1] = how; ((u8 *)p)[11] = 9; return how + 1; }
GAME u32 t_shared(u32 *p) { u32 s = 0; for (int i = 0; i < 4000; i++) s += g_ticker; p[0] = s; return s; }

// The port's memcpy through a pointer, as the GOT holds it
GAME u64 t_copies(u8 *d, const u8 *s, u64 n, void *(*copy)(void *, const void *, u64)) {
    d[0] = 1;
    u8 *r = copy(d + 1, s, n);
    r[n] = 2;
    return r[0] + 3ull;
}

GAME u64 t_deep(u64 a) { return a + 100; }
GAME u64 t_middle(u64 a) { return t_deep(a) * 2; }
GAME u64 t_modded(u64 a) { return t_middle(a) + 3; }                      // a mod patches t_deep
GAME u64 t_entry(u64 a) { return a * 7; }                                 // a mod patches its first word
GAME u64 t_hook(u64 a) { return 0x77; }                                   // what a mod's hook goes to
GAME u64 t_calls_modded(u64 a) { return t_modded(a) + t_entry(a); }
