// tests/replace_test.py: the lifted game.c with our functions, the runtime's own patches.c, replace.c and
// replace_check.c, and as little else as they need. One mode per process:
//   lifted, ours   every case against the expected result, computed here
//   check          the same with TOTK_REPLACE_CHECK=1, then what the checker counted
//   mods           patch sets switched while it runs
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>

#include "addresses.h"
#include "cfg.h"
#include "dispatch.h"
#include "host.h"
#include "platform/platform.h"
#include "replace.h"

extern const uint64_t main_fn_addrs[], main_fn_count;
extern const LiftedFn main_fn_ptrs[];
extern const unsigned char game_image[];
extern const unsigned game_image_size;

static int failures, mode_check, mode_ours;
#define CHECK(x) do { if (!(x)) failures++, printf("FAILED %s:%d: %s\n", __func__, __LINE__, #x); } while (0)

// ---- what the runtime files need
static const char *setting_check, *setting_ours;
const char *cfg_get(const char *name) {
    if (!strcmp(name, "TOTK_REPLACE_CHECK")) return setting_check;
    if (!strcmp(name, "TEST_OURS")) return setting_ours;
    return NULL;
}
const CfgMeta *cfg_meta(const char *name) { (void)name; return NULL; }
int cfg_bool(const char *name) { (void)name; return 0; }
static char logged[1 << 16];
static size_t nlogged;
void rt_log(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(logged + nlogged, sizeof logged - nlogged, fmt, ap);
    va_end(ap);
    printf("log: %s\n", logged + nlogged);
    fflush(stdout);
    nlogged += (size_t)n + 1;
    if (nlogged > sizeof logged - 2048) nlogged = 0;
}
static int was_logged(const char *text) {
    for (size_t i = 0; i < nlogged; i += strlen(logged + i) + 1)
        if (strstr(logged + i, text)) return 1;
    return 0;
}
void rt_fatal(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    printf("FATAL: ");
    vprintf(fmt, ap);
    printf("\n");
    fflush(stdout);
    _Exit(70);
}
static RtGuestLayout layout_ = {.heap = {0x7200000000, 0x100000}, .stack = {0x7300000000, 0x100000}};
const RtGuestLayout *mem_layout(void) { return &layout_; }
int mem_guest_readable(uint64_t a, uint64_t n) { (void)a; (void)n; return 1; }
static RtLoaded main_module = {.name = "main", .base = GAME_BASE};
int ldr_count(void) { return 1; }
const RtLoaded *ldr_module(int i) { (void)i; return &main_module; }
const char *ldr_describe(uint64_t a, char *buf, int n) { snprintf(buf, (size_t)n, "main+%#llx", (unsigned long long)(a - GAME_BASE)); return buf; }
// The port's memcpy, as hostfn.c registers it: once per call of the game, also under the check
static int host_copies;
const char *hostfn_name(uint64_t a) { return a == RT_HOSTFN_BASE ? "memcpy" : NULL; }
void RT_LIFTED rt_dispatch(CpuB *cb) {
    Cpu *c = rt_cpu(cb);
    if (c->pc == RT_HOSTFN_BASE) {
        host_copies++;
        memmove((void *)(uintptr_t)c->x[0], (const void *)(uintptr_t)c->x[1], c->x[2]);
        return;
    }
    for (uint64_t i = 0; i < main_fn_count; i++)
        if (main_fn_addrs[i] == c->pc) { main_fn_ptrs[i](cb); return; }
    rt_fatal("rt_dispatch to %#llx", (unsigned long long)c->pc);
}
void rt_spin_gate(Cpu *c, uint64_t head) { (void)c; (void)head; }
void rt_svc(Cpu *c, uint32_t imm, uint64_t pc) { (void)c; rt_fatal("svc %u at %#llx", imm, (unsigned long long)pc); }
void rt_brk(Cpu *c, uint32_t imm, uint64_t pc) { (void)c; rt_fatal("brk %u at %#llx", imm, (unsigned long long)pc); }
void rt_udf(Cpu *c, uint64_t pc) { (void)c; rt_fatal("udf at %#llx", (unsigned long long)pc); }
uint64_t rt_ticks(void) { return 0; }
void rt_fpcr_rmode(uint64_t a, uint64_t b) { (void)a; (void)b; }
void (*rt_plugin_cache_sync)(uint64_t);
volatile int g_fnprof;
static uint64_t entry_hits, entry_addr;
void fnprof_hit(uint64_t addr, uint64_t lr, uint64_t x0) { (void)lr; (void)x0; entry_hits++, entry_addr = addr; }

// ---- calls
static uint32_t *const heap = (uint32_t *)0x7200000000;
#define G32(name) ((uint32_t *)(uintptr_t)AT_##name)
static uint32_t rng = 12345;
static uint32_t rnd(void) { rng ^= rng << 13, rng ^= rng >> 17, rng ^= rng << 5; return rng; }
static uint64_t rnd64(void) { return (uint64_t)rnd() << 32 | rnd(); }
static float rndf(void) { return (float)((int32_t)rnd() >> 12) / 256.0f; }

static Cpu cpu, before;
static void fresh(void) {
    for (int i = 0; i < 31; i++) cpu.x[i] = rnd64();
    for (int i = 0; i < 32; i++) cpu.v[i] = (__uint128_t)rnd64() << 64 | rnd64();
    cpu.sp = 0x7300080000;
    cpu.x[30] = RT_RET_HOST;
}
// The call, and what every function must keep
static void call(uint64_t fn) {
    before = cpu;
    cpu.pc = fn;
    rt_dispatch(CPUB(&cpu));
    for (int i = 19; i < 30; i++) CHECK(cpu.x[i] == before.x[i]);
    CHECK(cpu.sp == before.sp);
    for (int i = 8; i < 16; i++) CHECK((uint64_t)cpu.v[i] == (uint64_t)before.v[i]);
    CHECK(RT_REPLACE_DEPTH(&cpu) == 0);
}
static void setf(int n, float f) { memcpy(&cpu.v[n], &f, 4); }   // the lanes above keep their noise
static void setd(int n, double f) { memcpy(&cpu.v[n], &f, 8); }
static float getf(int n) { return ra_f32(&cpu, n); }
static double getd(int n) { return ra_f64(&cpu, n); }
static int same(float a, float b) { return !memcmp(&a, &b, 4); }

static void values(void) {
    for (int round = 0; round < 50; round++) {
        fresh();
        cpu.x[4] = (cpu.x[4] & ~0xFFull) | (rnd() & 1);   // a bool: 0 or 1 in the low byte, noise above
        call(AT_t_ints);
        CHECK((int64_t)cpu.x[0] == (int32_t)before.x[0] * 3ll - (int64_t)(before.x[1] >> 3) +
              (uint8_t)before.x[2] * (int16_t)before.x[3] + ((uint8_t)before.x[4] ? 1000 : -7));

        fresh();
        float a = rndf(), c = rndf(), s = rndf();
        double b = rndf(), e = rndf();
        setf(0, a), setd(1, b), setf(2, c);
        call(AT_t_floats);
        CHECK(same(getf(0), (float)(a * b) - c));

        fresh();
        uint8_t *stack = (uint8_t *)(uintptr_t)(cpu.sp);
        uint64_t extra[4] = {rnd64(), rnd64(), 0, rnd64()};
        float k[9], sum = 0;
        for (int i = 0; i < 9; i++) k[i] = rndf();
        for (int i = 0; i < 8; i++) setf(i, k[i]), sum += k[i];
        memcpy(&extra[2], &k[8], 4);
        memcpy(stack, extra, sizeof extra);
        call(AT_t_stack);
        uint64_t want = (uint8_t)extra[0] * 9 + extra[1] * 10 + (uint64_t)(int64_t)(sum * 4 - k[8]) +
                        (uint64_t)(int64_t)(int32_t)extra[3];
        for (int i = 0; i < 8; i++) want += before.x[i] * (uint64_t)(i + 1);
        CHECK(cpu.x[0] == want);

        uint64_t *words = (uint64_t *)&heap[512];
        float *reals = (float *)&heap[768], v = 0;
        for (int i = 0; i < 12; i++) words[i] = rnd64();
        for (int i = 0; i < 14; i++) reals[i] = rndf();
        for (int i = 0; i < 10; i++) v += reals[i] * (float)(i < 6 ? 1 : 1 << (i - 5));
        want = words[7] * 3 ^ words[8] * 5 ^ words[9] * 7 ^ (uint64_t)(int64_t)v ^ (uint8_t)words[10] * 11u ^
               (uint64_t)(int64_t)(reals[10] + reals[13] * 2) ^ (uint16_t)words[11] * 13u;
        for (int i = 0; i < 7; i++) want ^= words[i];
        fresh();
        cpu.x[0] = (uint64_t)(uintptr_t)words, cpu.x[1] = (uint64_t)(uintptr_t)reals;
        call(AT_t_spill_from);
        CHECK(cpu.x[0] == want);

        fresh();
        float p[6];
        for (int i = 0; i < 6; i++) setf(i, p[i] = rndf());
        call(AT_t_cross);
        CHECK(same(getf(0), p[1] * p[5] - p[2] * p[4]) && same(getf(1), p[2] * p[3] - p[0] * p[5]) &&
              same(getf(2), p[0] * p[4] - p[1] * p[3]));

        fresh();
        for (int i = 0; i < 4; i++) setf(i, p[i]);
        setf(4, s);
        call(AT_t_hfa4);
        CHECK(same(getf(0), p[0] * s) && same(getf(1), p[1] + s) && same(getf(2), p[2] - s) && same(getf(3), p[3] / 2));

        fresh();
        setd(0, b), setd(1, e), setd(2, a);
        call(AT_t_doubles);
        CHECK(getd(0) == b + (double)a && getd(1) == e * (double)a);

        fresh();
        float va[4], vb[4], vr[4];
        for (int i = 0; i < 4; i++) va[i] = rndf(), vb[i] = rndf();
        memcpy(&cpu.v[0], va, 16), memcpy(&cpu.v[1], vb, 16);
        call(AT_t_vector);
        memcpy(vr, &cpu.v[0], 16);
        for (int i = 0; i < 4; i++) CHECK(same(vr[i], va[i] * vb[i] + va[i]));

        fresh();
        call(AT_t_pair);
        CHECK(cpu.x[0] == (before.x[0] ^ before.x[2]) && cpu.x[1] == before.x[1] + before.x[2]);

        fresh();
        cpu.x[8] = (uint64_t)(uintptr_t)&heap[256];
        call(AT_t_sret);
        for (int i = 0; i < 5; i++) CHECK(((uint64_t *)&heap[256])[i] == before.x[0] * (uint64_t)(i + 1) + (uint32_t)before.x[1]);

        fresh();
        call(AT_t_i8);
        CHECK((int8_t)cpu.x[0] == (int8_t)((int32_t)before.x[0] >> 1));
        fresh();
        call(AT_t_bool);
        CHECK((uint8_t)cpu.x[0] == (before.x[0] < before.x[1]));
    }
}

static void memory(void) {
    static uint32_t want[256], state[64];
    for (int round = 0; round < 50; round++) {
        for (int i = 0; i < 256; i++) want[i] = heap[i] = rnd();
        for (int i = 0; i < 64; i++) state[i] = G32(g_state)[i] = rnd();
        uint32_t n = 1 + rnd() % 100, seed = rnd();
        for (uint32_t i = 0; i < n; i++) want[i] = seed * (i + 1) ^ (seed >> 7);
        ((uint8_t *)want)[n * 4 + 1] = (uint8_t)seed;
        memcpy((uint8_t *)want + n * 4 + 5, &state[3], 7);
        state[seed % 64] += want[n - 1];
        fresh();
        cpu.x[0] = (uint64_t)(uintptr_t)heap, cpu.x[1] = n, cpu.x[2] = seed;
        call(AT_t_write);
        CHECK(!memcmp(heap, want, sizeof want));
        CHECK(!memcmp(G32(g_state), state, sizeof state));
    }
}

static void calls(void) {
    uint64_t *table = (uint64_t *)(uintptr_t)AT_g_table, *items = (uint64_t *)heap;
    table[0] = AT_t_inner, table[1] = AT_t_square, table[2] = AT_t_inner, table[3] = AT_t_square;
    for (int round = 0; round < 20; round++) {
        uint64_t a = rnd64();
        uint32_t n1 = G32(g_state)[1], n2 = G32(g_state)[2];
        fresh(), cpu.x[0] = a, call(AT_t_outer);
        CHECK(cpu.x[0] == a * 5 + 1 + (a + 1) * 5 + 1);
        fresh(), cpu.x[0] = 0, cpu.x[1] = a, call(AT_t_through);
        CHECK(cpu.x[0] == ((a * 5 + 1) ^ 0xFF));
        fresh(), cpu.x[0] = a, call(AT_t_tail);
        CHECK(cpu.x[0] == (a + 9) * 5 + 1);
        CHECK(G32(g_state)[1] == n1 + 4);
        uint64_t sum = 0, sq[10];
        for (int i = 0; i < 10; i++) items[i] = rnd64(), sq[i] = items[i] * items[i], sum += sq[i];
        fresh(), cpu.x[0] = (uint64_t)(uintptr_t)items, cpu.x[1] = 10, cpu.x[2] = AT_t_square, call(AT_t_apply);
        CHECK(cpu.x[0] == sum && !memcmp(items, sq, sizeof sq));
        CHECK(G32(g_state)[2] == n2 + 10);
        // the lifted version on request, also below a caller, whatever the switches say
        fresh();
        CHECK(rt_replace_lifted_x(&cpu, AT_t_outer, 1, a) == a * 5 + 1 + (a + 1) * 5 + 1);
        CHECK(G32(g_state)[1] == n1 + 6);
    }
}

static const RtReplace *table_;
static int number(const char *name) {
    int n;
    uint8_t *on;
    table_ = rt_replace_table(&n, &on);
    for (int i = 0; i < n; i++)
        if (!strcmp(table_[i].name, name)) return i;
    rt_fatal("no replacement %s", name);
}

#ifdef CHECKER   // a build with gen.py --replace-check
static uint32_t sometimes(uint32_t lock) {
    heap[0] = 5, heap[1] = 6, heap[2] = 7, heap[3] = 8;
    fresh(), cpu.x[0] = (uint64_t)(uintptr_t)heap, cpu.x[1] = lock, call(AT_t_sometimes);
    CHECK(heap[0] == 5 + lock && heap[1] == 9 && heap[2] == (lock ? 5 : 7) && heap[3] == (9 ^ 5));
    return (uint32_t)cpu.x[0];
}

static void wrong(uint32_t how) {
    for (int i = 0; i < 8; i++) heap[i] = 0x11111111u * (uint32_t)(i + 1);
    fresh(), cpu.x[0] = (uint64_t)(uintptr_t)heap, cpu.x[1] = how, call(AT_t_wrong);
    CHECK(heap[0] == 17 && heap[1] == how && heap[2] == 0x09333333 && heap[5] == 0x66666666 && (uint32_t)cpu.x[0] == how + 1);
}

// Copies the port's memcpy makes are compared too, and it runs once per call whichever versions run
static void copies(uint64_t n) {
    uint8_t *d = (uint8_t *)&heap[1024], *s = (uint8_t *)&heap[2048];
    for (int i = 0; i < 1200; i++) d[i] = (uint8_t)rnd(), s[i] = (uint8_t)rnd();
    uint8_t after = d[n + 2];
    int had = host_copies;
    fresh();
    cpu.x[0] = (uint64_t)(uintptr_t)d, cpu.x[1] = (uint64_t)(uintptr_t)s, cpu.x[2] = n, cpu.x[3] = RT_HOSTFN_BASE;
    call(AT_t_copies);
    CHECK(d[0] == 1 && !memcmp(d + 1, s, n) && d[n + 1] == 2 && d[n + 2] == after && cpu.x[0] == s[0] + 3ull);
    CHECK(host_copies == had + 1);
}

static int ticking = 1;
static void ticker(void *arg) {
    (void)arg;
    while (__atomic_load_n(&ticking, __ATOMIC_RELAXED)) __atomic_add_fetch(G32(g_ticker), 1, __ATOMIC_RELAXED);
}

static void checker(void) {
    RtReplaceStats s;
    static const char *const right[] = {"n_ints", "n_floats", "n_stack", "n_spill", "n_cross", "n_hfa4", "n_doubles", "n_vector", "n_pair",
                                        "n_sret", "n_i8", "n_bool", "n_write", "n_inner", "n_apply", "n_modded", "n_entry"};
    for (int i = 0; i < (int)(sizeof right / sizeof *right); i++) {
        s = rt_replace_stats(number(right[i]));
        printf("%s: calls %llu compared %llu different %llu unstable %llu skipped %llu\n", right[i], (unsigned long long)s.calls,
               (unsigned long long)s.compared, (unsigned long long)s.different, (unsigned long long)s.unstable,
               (unsigned long long)s.skipped);
        CHECK(s.compared > 0 && s.compared == s.calls && !s.different && !s.unstable && !s.skipped);
    }

    // a function that locks is never run twice, one that sometimes does only then not
    CHECK(was_logged("n_atomic is not checked: the game function holds a lock or shared counter"));
    heap[0] = 5;
    fresh(), cpu.x[0] = (uint64_t)(uintptr_t)heap, call(AT_t_atomic);
    CHECK(heap[0] == 6 && (uint32_t)cpu.x[0] == 5 && rt_replace_stats(number("n_atomic")).calls == 0);
    CHECK(sometimes(0) == 12 && sometimes(1) == 12 && sometimes(0) == 12);
    s = rt_replace_stats(number("n_sometimes"));
    CHECK(s.calls == 3 && s.compared == 2 && s.skipped == 1 && !s.different);
    CHECK(was_logged("holds a lock or shared counter"));

    // every mistake is seen, and none reaches the game (wrong() checks memory and registers)
    int w = number("n_wrong");
    wrong(0);
    CHECK(rt_replace_stats(w).different == 0 && rt_replace_stats(w).compared == 1);
    static const char *const texts[] = {"memory: 1 words differ", "memory: 1 words differ", "x21 is", "no memory of the game's",
                                        NULL, "result x0: lifted 0x7, ours 0", "d9 is", "memory: 1 words differ", "no memory of the game's"};
    uint64_t found = 0;
    for (uint32_t how = 1; how <= 9; how++) {
        nlogged = 0;
        wrong(how);
        if (!texts[how - 1]) {
            CHECK(rt_replace_stats(w).skipped == 1 && was_logged("which the check has no copy of"));
            continue;
        }
        CHECK(rt_replace_stats(w).different == ++found);
        CHECK(was_logged(texts[how - 1]));
        CHECK(was_logged("n_wrong DIFFERS"));
    }

    for (uint64_t n = 1; n < 40; n++) copies(n);
    copies(1100);
    s = rt_replace_stats(number("n_copies"));
    CHECK(s.compared == 40 && !s.different && !s.skipped && !s.unstable);
    copies(40), copies(41);
    s = rt_replace_stats(number("n_copies"));
    CHECK(s.compared == 42 && s.different == 2 && !s.skipped);

    // input another thread changes is told from a mistake
    PlatThread *t = plat_thread_new(ticker, NULL, "ticker");
    while (!__atomic_load_n(G32(g_ticker), __ATOMIC_RELAXED)) {}
    for (int i = 0; i < 20; i++) fresh(), cpu.x[0] = (uint64_t)(uintptr_t)heap, call(AT_t_shared);
    __atomic_store_n(&ticking, 0, __ATOMIC_RELAXED);
    plat_thread_join(t);
    s = rt_replace_stats(number("n_shared"));
    printf("n_shared: different %llu unstable %llu\n", (unsigned long long)s.different, (unsigned long long)s.unstable);
    CHECK(s.unstable > 0 && !s.different);
}
#else
static void checker(void) { rt_fatal("no checker"); }
#endif

static uint64_t one(uint64_t fn, uint64_t a) { fresh(), cpu.x[0] = a, call(fn); return cpu.x[0]; }

static void mods(void) {
    int deep = rt_patch_set("mod_deep"), entry = rt_patch_set("mod_entry"), hook = rt_patch_set("mod_hook"), ours = rt_patch_set("ours");
    int modded = number("n_modded"), at_entry = number("n_entry");
    uint8_t *on;
    int n;
    rt_replace_table(&n, &on);
    CHECK(on[modded] == RT_REPLACE_OURS && on[at_entry] == RT_REPLACE_OURS);
    CHECK(one(AT_t_modded, 1) == 205 && one(AT_t_entry, 3) == 21);
    nlogged = 0;
    rt_patch_switch(deep, 1);          // a patch two calls below: 100 becomes 200
    CHECK(on[modded] == RT_REPLACE_LIFTED && on[at_entry] == RT_REPLACE_OURS && was_logged("n_modded steps aside: mod_deep patches it"));
    CHECK(one(AT_t_modded, 1) == 405 && one(AT_t_calls_modded, 1) == 412);
    rt_patch_switch(deep, 0);
    CHECK(on[modded] == RT_REPLACE_OURS && one(AT_t_modded, 1) == 205);
    rt_patch_switch(entry, 1);         // a patch of the first word
    CHECK(on[at_entry] == RT_REPLACE_LIFTED && one(AT_t_entry, 3) != 21);
    rt_patch_disable(entry);
    CHECK(on[at_entry] == RT_REPLACE_OURS && one(AT_t_entry, 3) == 21);
    rt_patch_switch(hook, 1);          // new code at the first word, as a mod plugin's function hook
    CHECK(on[at_entry] == RT_REPLACE_LIFTED && one(AT_t_entry, 3) == 0x77 && one(AT_t_calls_modded, 1) == 205 + 0x77);
    rt_patch_switch(hook, 0);
    CHECK(one(AT_t_entry, 3) == 21);
    rt_patch_switch(ours, 0);          // the set's own switch
    for (int i = 0; i < n; i++) CHECK(on[i] == RT_REPLACE_LIFTED);
    CHECK(one(AT_t_modded, 1) == 205);
    rt_patch_switch(ours, 1);
    CHECK(on[modded] == RT_REPLACE_OURS);
    // the entry watch sees the calls of either version
    g_fnprof = 1;
    one(AT_t_entry, 3);
    CHECK(entry_hits == 1 && entry_addr == AT_t_entry);
    rt_patch_switch(ours, 0);
    one(AT_t_entry, 3);
    CHECK(entry_hits == 2);
    g_fnprof = 0;
}

int main(int argc, char **argv) {
    const char *mode = argc > 1 ? argv[1] : "";
    mode_check = !strcmp(mode, "check"), mode_ours = !strcmp(mode, "ours") || !strcmp(mode, "mods");
    setting_check = mode_check ? "1" : NULL, setting_ours = mode_ours ? "1" : NULL;
    for (int i = 0; i < 3; i++) {
        uint64_t base[] = {GAME_BASE, 0x7200000000, 0x7300000000}, size[] = {(game_image_size + 0xFFFFull) & ~0xFFFFull, 0x100000, 0x100000};
        if (!plat_mem_reserve(base[i], size[i], 0) || !plat_mem_commit(base[i], size[i])) rt_fatal("no memory at %#llx", (unsigned long long)base[i]);
    }
    memcpy((void *)GAME_BASE, game_image, game_image_size);
    main_module.size = game_image_size, main_module.data_off = GAME_DATA;
    rt_fpcr_sync(&cpu);
    rt_patches_init();
    rt_replace_init();
    values();
    memory();
    calls();
    if (!strcmp(mode, "mods")) mods();
    else {
        CHECK(one(AT_t_modded, 1) == 205 && one(AT_t_entry, 3) == 21);
        if (mode_check) checker();
    }
    printf("%s: %d failures\n", mode, failures);
    return failures != 0;
}
