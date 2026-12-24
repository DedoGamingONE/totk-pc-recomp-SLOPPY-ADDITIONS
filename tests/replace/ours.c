// The "native repository" of tests/replace_test.py: our versions of game.c's functions, some wrong on purpose.
#include "ours.h"
#include "addresses.h"   // written by the test: where the game's functions and data are

#define G_STATE ((uint32_t *)(uintptr_t)AT_g_state)
#define G_TICKER (*(volatile uint32_t *)(uintptr_t)AT_g_ticker)

int n_ours_calls;        // our own memory

int64_t n_ints(int32_t a, uint64_t b, uint8_t c, int16_t d, _Bool e) { return a * 3ll - (int64_t)(b >> 3) + c * d + (e ? 1000 : -7); }
float n_floats(float a, double b, float c) { return (float)(a * b) - c; }
uint64_t n_stack(uint64_t a, uint64_t b, uint64_t c, uint64_t d, uint64_t e, uint64_t f, uint64_t g, uint64_t h, uint8_t i,
                 uint64_t j, float k0, float k1, float k2, float k3, float k4, float k5, float k6, float k7, float k8,
                 int32_t l) {
    float k = k0 + k1 + k2 + k3 + k4 + k5 + k6 + k7;
    return a + b * 2 + c * 3 + d * 4 + e * 5 + f * 6 + g * 7 + h * 8 + i * 9 + j * 10 + (uint64_t)(int64_t)(k * 4 - k8) +
           (uint64_t)(int64_t)l;
}
uint64_t n_spill(uint64_t a, uint64_t b, uint64_t c, uint64_t d, uint64_t e, uint64_t f, uint64_t g, nu64x2 p, uint64_t q,
                 float k0, float k1, float k2, float k3, float k4, float k5, nf32x3 v, float w, uint8_t r, nv128 y,
                 uint16_t last) {
    float z[4];
    memcpy(z, &y, sizeof z);
    return a ^ b ^ c ^ d ^ e ^ f ^ g ^ p.lo * 3 ^ p.hi * 5 ^ q * 7 ^
           (uint64_t)(int64_t)(k0 + k1 + k2 + k3 + k4 + k5 + v.x * 2 + v.y * 4 + v.z * 8 + w * 16) ^ r * 11u ^
           (uint64_t)(int64_t)(z[0] + z[3] * 2) ^ last * 13u;
}
nf32x3 n_cross(nf32x3 a, nf32x3 b) {
    return (nf32x3){a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}
nf32x4 n_hfa4(nf32x4 a, float s) { return (nf32x4){a.x * s, a.y + s, a.z - s, a.w / 2}; }
nf64x2 n_doubles(nf64x2 a, double b) { return (nf64x2){a.x + b, a.y * b}; }
nv128 n_vector(nv128 a, nv128 b) {
    typedef float F __attribute__((vector_size(16)));
    return (nv128)((F)a * (F)b + (F)a);
}
nu64x2 n_pair(nu64x2 a, uint64_t b) { return (nu64x2){a.lo ^ b, a.hi + b}; }
void n_sret(void *result, uint64_t a, uint32_t b) {
    Big r;
    for (int i = 0; i < 5; i++) r.a[i] = a * (uint64_t)(i + 1) + b;
    memcpy(result, &r, sizeof r);
}
int8_t n_i8(int32_t a) { return (int8_t)(a >> 1); }
_Bool n_bool(uint64_t a, uint64_t b) { return a < b; }

void n_write(void *dst, uint32_t n, uint32_t seed) {
    uint32_t *d = dst, last = 0;
    for (uint32_t i = 0; i < n; i++) last = d[i] = seed * (i + 1) ^ (seed >> 7);
    ((uint8_t *)dst)[n * 4 + 1] = (uint8_t)seed;
    memcpy((uint8_t *)dst + n * 4 + 5, &G_STATE[3], 7);
    G_STATE[seed % 64] += last;
}

uint64_t n_inner(uint64_t a) { G_STATE[1]++; return a + (a << 2) + 1; }

// Calls a function of the game through the pointer it was given
uint64_t n_apply(Cpu *c, void *items, uint32_t n, uint64_t fn) {
    uint64_t *p = items, sum = 0;
    for (uint32_t i = 0; i < n; i++) sum += p[i] = rt_native_call_x(c, fn, 1, p[i]);
    return sum;
}

uint32_t n_atomic(void *p) { return (*(uint32_t *)p)++; }
uint32_t n_sometimes(void *q, uint32_t lock) {
    uint32_t *p = q;
    p[1] += 3;
    if (lock) p[2] = p[0]++;
    return p[3] = p[1] ^ 5;
}

// how: 0 right, else each a different mistake
uint32_t n_wrong(Cpu *c, void *q, uint32_t how) {
    uint32_t *p = q;
    p[0] = 17;
    p[1] = how;
    if (how != 1) ((uint8_t *)p)[11] = 9;              // 1: a byte it should write
    if (how == 2) p[5] = ~p[5];                        // 2: a word it should not
    if (how == 3) c->x[21] ^= 1;                       // 3: a register it must keep
    if (how == 4) *(volatile uint32_t *)0x10 = 1;      // 4: a write to an address outside the game's memory
    if (how == 5) rt_native_call_x(c, AT_t_calls_modded, 1, 0ull);   // 5: a game function the check has no copy of
    if (how == 7) c->v[9] ^= 1;                        // 7: d9, which it must keep
    if (how == 8) p[0] = 18;                           // 8: another value
    if (how == 9) n_ours_calls++;                       // 9: memory of our own, which outlives the call
    return how == 6 ? 0 : how + 1;                     // 6: another result
}

uint32_t n_shared(void *q) {
    uint32_t s = 0;
    for (int i = 0; i < 4000; i++) s += G_TICKER;
    return *(uint32_t *)q = s;
}

// Odd lengths through the game's own memcpy; 40 and 41 are mistakes
uint64_t n_copies(Cpu *c, void *dst, void *src, uint64_t n, uint64_t copy) {
    uint8_t *d = dst;
    uint64_t take = n == 40 || n == 41 ? n - 1 : n;
    d[0] = 1;
    if (n & 1) rt_native_call_x(c, copy, 3, d + 1, src, take);
    else memcpy(d + 1, src, take);
    d[n + 1] = 2;
    return d[1] + 3ull;
}

uint64_t n_modded(uint64_t a) { return (a + 100) * 2 + 3; }
uint64_t n_entry(uint64_t a) { return a * 7; }
