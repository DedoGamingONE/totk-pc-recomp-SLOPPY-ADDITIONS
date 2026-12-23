// Heap watch: names the game heap that ran out of memory. When one of the game's fixed heaps (the HeapDef table,
// mod_heaps.c) is full, its allocator returns null and the caller usually writes through that null pointer at once: the
// crash report then shows an access violation at a low address and nothing about the heap. Master Sabers crashed every
// start on 1.2.1 that way, writing 0x10 after a 200-byte allocation from RSDB failed.
//
// The game's heaps are sead::ExpHeap and sead::FrameHeap (RSDB is a FrameHeap). Their allocation (vtable slot +0x30)
// leaves every out-of-memory path through one place; the paths for a bad size or alignment leave elsewhere. Found
// from the heap dump strings ("  heap_type: ExpHeap", "  heap_type: FrameHeap": the YAML dump at vtable slot +0xc0,
// which prints the name it reads from heap+0x20):
//   1.2.1 ExpHeap:   vtable main+0x45b7450, allocation main+0xb6e8e4, `mov x19, xzr` at +0xb6e9bc (heap x19, size x23)
//   1.2.1 FrameHeap: vtable main+0x45b7578, allocation main+0x2a29864, `mov x23, xzr` at +0x2a299c0 (heap x21, size x22)
//   1.4.3 ExpHeap:   vtable main+0x3900d18, allocation main+0x43fe0, `mov x19, xzr` at +0x440c8 (heap x19, size x23)
//   1.4.3 FrameHeap: vtable main+0x3900e40, allocation main+0x163538, `cbz x10` at +0x163608 and +0x1636c4 (heap x0,
//                    size x1)
// In each the allocation's frame is x29, the caller's return address at x29+8. The patch set heapwatch
// (recomp/patches-v121.txt, patches-v143.txt) calls the host functions at patch page +0xec0 (ExpHeap), +0xed0 (1.2.1
// FrameHeap) and +0xee0 (1.4.3 FrameHeap) there, before the instruction; they only record, the game goes on as before
// (a caller that copes with a failed allocation keeps working). Some heaps fail now and then in a normal game (the
// terrain's "M_Mt" and "M_Col", "BancModule" while a save loads, measured on 1.2.1): the game falls back, so the crash
// report blames only a heap that failed in the last RECENT_MS before the crash. The crash Master Sabers caused was RSDB's FrameHeap
// (main+0x2a29864 was the last guest pc of the reporter's crash).
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "dispatch.h"
#include "host.h"
#include "platform/platform.h"
#if __has_include("patches.h")
#include "patches.h"
#endif

#define HEAPS 16
#define RECENT_MS 2000
#define NAME 256
typedef struct {
    char name[NAME];
    uint32_t count;
    uint64_t last_size, last_caller, last_ms;
} Ran;
static Ran ran[HEAPS];
static int nran, others;
static volatile int lock_word;
static uint64_t last_heap;   // the heap of the last failure, for heap_meter_tree

static void take(void) {
    while (__atomic_exchange_n(&lock_word, 1, __ATOMIC_ACQUIRE)) {
    }
}
static void give(void) { __atomic_store_n(&lock_word, 0, __ATOMIC_RELEASE); }

// The heap's name (sead::Heap: const char * at +0x20); "?" when it cannot be read.
static void heap_name(uint64_t heap, char *out) {
    strcpy(out, "?");
    if (!heap || !mem_guest_readable(heap + 0x20, 8)) return;
    uint64_t p = LD64(heap + 0x20);
    if (!p || !mem_guest_readable(p, 1)) return;
    size_t i = 0;
    for (; i < NAME - 1 && mem_guest_readable(p + i, 1); i++) {
        char ch = (char)LD8(p + i);
        if (!ch) break;
        out[i] = ch;
    }
    out[i] = 0;
    if (!i) strcpy(out, "?");
}

static void watch(Cpu *c, uint64_t heap, uint64_t size, int align) {
    uint64_t fp = c->x[29];
    uint64_t caller = fp && mem_guest_readable(fp + 8, 8) ? LD64(fp + 8) : 0;
    char name[NAME], where[128];
    heap_name(heap, name);
    __atomic_store_n(&last_heap, heap, __ATOMIC_RELAXED);
    take();
    Ran *r = NULL;
    for (int i = 0; i < nran && !r; i++)
        if (!strcmp(ran[i].name, name)) r = &ran[i];
    if (!r && nran < HEAPS) {
        r = &ran[nran++];
        snprintf(r->name, sizeof r->name, "%s", name);
    }
    uint32_t n = 0;
    if (r) {
        n = ++r->count;
        r->last_size = size;
        r->last_caller = caller;
        r->last_ms = plat_now_ms();
    } else {
        others++;
    }
    give();
    // The first few of each heap and then every 100th: a heap that runs out at play can fail thousands of times.
    if (r && (n <= 3 || n % 100 == 0)) {
        ldr_describe(caller, where, sizeof where);
        rt_log("heap: an allocation of %llu bytes (alignment %d) failed in the game's heap \"%s\", from %s; failure %u "
               "this run (the game may cope with it)", (unsigned long long)size, align, name, where, n);
    }
}

#ifdef RT_PATCH_PAGE
// 1.2.1's patch page is main+0x472b000, 1.4.3's main+0x3adf000.
void f_700472bec0(Cpu *c) { watch(c, c->x[19], c->x[23], (int32_t)c->x[22]); }   // 1.2.1 ExpHeap
void f_700472bed0(Cpu *c) { watch(c, c->x[21], c->x[22], (int32_t)c->x[20]); }   // 1.2.1 FrameHeap
void f_7003adfec0(Cpu *c) { watch(c, c->x[19], c->x[23], (int32_t)c->x[22]); }   // 1.4.3 ExpHeap
void f_7003adfee0(Cpu *c) { watch(c, c->x[0], c->x[1], (int32_t)c->x[2]); }      // 1.4.3 FrameHeap
#endif

void heap_watch_init(void) {
#ifdef RT_PATCH_PAGE
    int set = rt_patch_set("heapwatch");
    if (set < 0) return;
    if (rt_game_version == 121) {
        rt_register_host(RT_PATCH_PAGE + 0xec0, f_700472bec0);
        rt_register_host(RT_PATCH_PAGE + 0xed0, f_700472bed0);
    } else if (rt_game_version == 143) {
        rt_register_host(RT_PATCH_PAGE + 0xec0, f_7003adfec0);
        rt_register_host(RT_PATCH_PAGE + 0xee0, f_7003adfee0);
    }
#endif
}

void heap_watch_crash_report(void) {
    // Read without the lock: the crash report must not wait on a thread that faulted while holding it.
    int n = __atomic_load_n(&nran, __ATOMIC_ACQUIRE), recent = 0;
    if (!n) {
        rt_logf("  game heaps that ran out: none this run\n");
        return;
    }
    heap_meter_tree(__atomic_load_n(&last_heap, __ATOMIC_RELAXED));
    uint64_t now = plat_now_ms();
    char where[128];
    rt_logf("  game heaps where an allocation failed this run:\n");
    for (int i = 0; i < n && i < HEAPS; i++) {
        const Ran *r = &ran[i];
        uint64_t ago = now - r->last_ms;
        int near = ago <= RECENT_MS;
        recent += near;
        ldr_describe(r->last_caller, where, sizeof where);
        rt_logf("    \"%s\": %u failed, the last %llu bytes from %s, %.1f s before this crash%s\n", r->name, r->count,
                (unsigned long long)r->last_size, where, ago / 1000.0,
                near ? ": the null it returned is a likely cause" : "");
        if (near && mod_heaps_learn(r->name))
            rt_logf("    the next start gives it more room (mod_heap_room, %s)\n", mod_heaps_learned_file());
    }
    if (others) rt_logf("    and %d failures in more heaps\n", others);
    if (recent)
        rt_logf("  %s\n", mod_heaps_extra_kib()
                              ? "a mod probably needs more room there than mod_heap_room and the resource size table give it"
                              : "a content mod may need more room there: mod_heap_room = 1 ([mods]) adds some to the "
                                "heaps such mods fill");
}
