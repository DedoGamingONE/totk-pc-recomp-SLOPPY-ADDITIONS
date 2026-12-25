// Our own functions in place of lifted ones (recomp/patches.py `replace`): which version runs, and calls between them.
//
// Each replacement belongs to a patch set. rt_replace_on[i] is what f_<addr> tests at every call: ours runs while the set
// is on, unless another set that is on patches a word our function would drop (RtReplace.conflicts: the function itself or
// one it calls). Then the lifted function runs, with the patch, so a mod or cheat always wins; patches.c reports each
// switch, so this follows a cheat turned on during play. TOTK_REPLACE_CHECK names the sets, or all, whose functions run
// in both versions (replace_check.c).
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>

#include "cfg.h"
#include "host.h"
#include "replace.h"

// Without replace lines there is no generated replace.c: an empty table, and nothing below runs.
__attribute__((weak)) const RtReplace *rt_replace_table(int *n, uint8_t **on) { *n = 0; *on = NULL; return NULL; }
__attribute__((weak)) const char *rt_replace_unseen(int i) { (void)i; return NULL; }

void (*rt_replace_check)(Cpu *c, int n);
LiftedFn rt_replace_call = rt_dispatch;
void (*rt_replace_check_start)(void);

static const RtReplace *R;
static uint8_t *on;           // rt_replace_on
static int nr, ready;
static uint8_t *checked;      // 1: TOTK_REPLACE_CHECK covers it

// name is in the comma-separated list
static int listed(const char *list, const char *name) {
    size_t n = strlen(name);
    for (const char *p = list; p; p = strchr(p, ',') ? strchr(p, ',') + 1 : NULL)
        if (!strncmp(p, name, n) && (p[n] == ',' || !p[n])) return 1;
    return 0;
}

static int wanted(int i, int *other) {
    *other = -1;
    if (!checked[i] && !rt_patch_enabled(R[i].set)) return RT_REPLACE_LIFTED;
    for (int k = 0; k < R[i].nconflicts; k++)
        if (rt_patch_enabled(R[i].conflicts[k])) {
            *other = R[i].conflicts[k];
            return RT_REPLACE_LIFTED;
        }
    return checked[i] ? RT_REPLACE_BOTH : RT_REPLACE_OURS;
}

void rt_replace_update(void) {
    if (!ready) return;
    for (int i = 0; i < nr; i++) {
        int other, now = wanted(i, &other);
        if (__atomic_exchange_n(&on[i], (uint8_t)now, __ATOMIC_RELAXED) == now) continue;
        if (other >= 0)
            rt_log("replace: %s+%#llx %s steps aside: %s patches it", R[i].module, (unsigned long long)R[i].offset, R[i].name,
                   rt_patch_name(other));
        else
            rt_log("replace: %s+%#llx %s: %s", R[i].module, (unsigned long long)R[i].offset, R[i].name,
                   now == RT_REPLACE_BOTH ? "both versions, compared" : now ? "ours" : "lifted");
    }
}

void rt_replace_init(void) {
    static uint8_t few[64];
    R = rt_replace_table(&nr, &on);
    if (!nr) return;
    checked = nr <= (int)sizeof few ? few : calloc((size_t)nr, 1);
    if (!checked) rt_fatal("replace: out of memory");
    const char *list = cfg_get("TOTK_REPLACE_CHECK");
    int all = list && (!strcmp(list, "1") || !strcmp(list, "all"));
    if (list && *list && strcmp(list, "0")) {
        for (int i = 0; i < nr; i++) {
            if (!all && !listed(list, rt_patch_name(R[i].set))) continue;
            const char *why = R[i].unchecked ? R[i].unchecked : rt_replace_check ? rt_replace_unseen(i) : "no checker";
            if (why) rt_log("replace: %s+%#llx %s is not checked: %s", R[i].module, (unsigned long long)R[i].offset, R[i].name, why);
            else checked[i] = 1;
        }
        if (rt_replace_check_start) rt_replace_check_start();
    }
    ready = 1;
    int before = nr;
    for (int i = 0; i < nr; i++) {
        int other;
        before -= wanted(i, &other) != RT_REPLACE_LIFTED;
        if (other >= 0)   // rt_replace_update logs changes only, and this one starts lifted
            rt_log("replace: %s+%#llx %s steps aside: %s patches it", R[i].module, (unsigned long long)R[i].offset, R[i].name,
                   rt_patch_name(other));
    }
    rt_log("replace: %d of %d functions run lifted", before, nr);
    rt_replace_update();
}

// The bridge's way out: the check, or the lifted function (the set was switched off after f_<addr> read its byte, or
// rt_replace_lifted is below on the stack).
void rt_replace_other(Cpu *c, int n) {
    if (!RT_REPLACE_DEPTH(c) && on[n] == RT_REPLACE_BOTH) rt_replace_check(c, n);
    else R[n].lifted(CPUB(c));   // R is set: no byte of rt_replace_on was before rt_replace_init
}

// Guest code from our C function: as rt_call (hostfn.c), but for the checker, which keeps such calls inside the check.
static void enter(Cpu *c, uint64_t fn) {
    uint64_t lr = c->x[30], pc = c->pc;
    c->x[30] = RT_RET_HOST;
    c->pc = fn;
    rt_replace_call(CPUB(c));
    c->x[30] = lr;
    c->pc = pc;
}

void rt_native_call(Cpu *c, uint64_t fn) { enter(c, fn); }

#define TAKE_ARGS(c, n, last)                                                              \
    do {                                                                                   \
        if ((n) < 0 || (n) > 8) rt_fatal("a call into the game with %d arguments", n);     \
        va_list ap;                                                                        \
        va_start(ap, last);                                                                \
        for (int i = 0; i < (n); i++) (c)->x[i] = va_arg(ap, uint64_t);                    \
        va_end(ap);                                                                        \
    } while (0)

uint64_t rt_native_call_x(Cpu *c, uint64_t fn, int n, ...) {
    TAKE_ARGS(c, n, n);
    enter(c, fn);
    return c->x[0];
}

void rt_replace_lifted(Cpu *c, uint64_t fn) {
    uint64_t lr = c->x[30], pc = c->pc;
    c->x[30] = RT_RET_HOST;
    c->pc = fn;
    RT_REPLACE_DEPTH(c)++;
    rt_replace_call(CPUB(c));   // f_<addr> may send it to the bridge, which sees the depth
    RT_REPLACE_DEPTH(c)--;
    c->x[30] = lr;
    c->pc = pc;
}

uint64_t rt_replace_lifted_x(Cpu *c, uint64_t fn, int n, ...) {
    TAKE_ARGS(c, n, n);
    rt_replace_lifted(c, fn);
    return c->x[0];
}
