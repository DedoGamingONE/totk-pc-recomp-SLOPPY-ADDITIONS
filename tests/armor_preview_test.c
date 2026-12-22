// The armour preview's rules (runtime/armor_preview.c) against a fake doll: clang -std=gnu11 -Iruntime
// tests/armor_preview_test.c -o <out> && <out>. Opens no game and reads no game files.
#include "../runtime/armor_preview.c"

#include <stdarg.h>

enum { EQUIP = 1, REREAD = 2 };
static uint64_t now = 1000000000ull;
static int setting = 1, alive = 1, fails, checks;
static int entry = 1;
static char calls[256];
static struct { uint64_t w[0x300 / 8]; } doll, comps;
static struct { uint8_t b[0x4700]; } eu;
static Cpu cpu;

uint64_t plat_now_ns(void) { return now; }
int plat_mem_read(uint64_t a, void *out, size_t n) { return memcpy(out, (void *)(uintptr_t)a, n), 1; }
void plat_mutex_lock(PlatMutex *m) { (void)m; }
void plat_mutex_unlock(PlatMutex *m) { (void)m; }
int cfg_bool(const char *name) { return strcmp(name, "TOTK_ARMOR_PREVIEW") ? 0 : setting; }
void rt_log(const char *f, ...) { (void)f; }
uint64_t inv_doll(void) { return alive ? (uint64_t)(uintptr_t)&doll : 0; }
static _Atomic uint64_t *flags(void) { return (_Atomic uint64_t *)(void *)(eu.b + EU_FLAGS); }

uint64_t rt_call(Cpu *c, uint64_t fn, int n, ...) {
    (void)c;
    va_list a;
    va_start(a, n);
    uint64_t v[8] = {0};
    for (int i = 0; i < n; i++) v[i] = va_arg(a, uint64_t);
    va_end(a);
    size_t at = strlen(calls);
    if (fn == EQUIP) {
        const char *name = *(const char **)(uintptr_t)v[2];
        snprintf(calls + at, sizeof calls - at, "+%d:%s/%d ", (int)v[1], name, (int32_t)v[3]);
        if (strstr(name, "Costume")) atomic_fetch_or(flags(), EU_COSTUME);
    } else {
        snprintf(calls + at, sizeof calls - at, "-%d ", (int)v[1]);
    }
    return 1;
}

static const Names worn = {"Hat_Head", "Shirt_Upper", "Boots_Lower"};
static const ArmorPreviewGame game = {EQUIP, REREAD};

// ms of frames with the inventory open (hover repeated) or closed; the calls made have to be `want`.
static void frames(int ms, int part, const char *name, const Names rows, const char *want, const char *what) {
    calls[0] = 0;
    for (int t = 0; t < ms; t += 10, now += 10000000ull) {
        if (name) armor_preview_hover((uint64_t)(uintptr_t)&doll, part, name, entry);
        if (rows) armor_preview_rows(rows);
        ArmorPick want[ARMOR_PARTS];
        if (!armor_preview_due(want)) continue;
        for (int p = 0; p < ARMOR_PARTS; p++) {   // armor_sets.c preview_step: worn pieces out, dyes in
            if (!strcmp(want[p].actor, worn[p])) memset(&want[p], 0, sizeof want[p]);
            else if (want[p].actor[0]) want[p].dye = want[p].entry == 7 ? 6 : ARMOR_DYE_NONE;
        }
        armor_preview_apply(&cpu, &game, want);
    }
    checks++;
    int ok = !strcmp(calls, want);
    fails += !ok;
    printf("%s %s%s%s\n", ok ? "PASS" : "FAIL", what, ok ? "" : ": got ", ok ? "" : calls);
}

int main(void) {
    doll.w[0x228 / 8] = (uint64_t)(uintptr_t)&comps;
    comps.w[0x230 / 8] = (uint64_t)(uintptr_t)&eu;
    uint64_t owner = (uint64_t)(uintptr_t)&doll;
    memcpy(eu.b + EU_OWNER, &owner, 8);
    const Names set = {"A_Head", "A_Upper", "Boots_Lower"}, none = {{0}};

    frames(1000, 0, "Hat_Head", NULL, "", "a worn piece needs no preview");
    frames(100, 0, "A_Head", NULL, "", "a passing cursor loads nothing");
    frames(1000, 1, "A_Upper", NULL, "+10:A_Upper/-1 ", "a resting cursor shows the piece once");
    frames(1000, 0, "A_Head", NULL, "-10 +9:A_Head/-1 ", "another part puts the first one back");
    frames(1000, 0, "B_Head", NULL, "+9:B_Head/-1 ", "the same part changes directly");
    entry = 7;
    frames(1000, 0, "B_Head", NULL, "+9:B_Head/6 ", "another copy of the piece shows its own dye");
    entry = 1;
    frames(1000, -1, "", NULL, "-9 ", "leaving the tab restores");
    frames(1000, 1, "A_Upper", set, "+9:A_Head/-1 +10:A_Upper/-1 ", "a set shows the parts that differ from the worn ones");
    frames(1000, 1, "A_Upper", none, "-9 -10 ", "rows without a pick show the worn outfit, not the grid's piece");
    frames(1000, 1, "A_Upper", NULL, "+10:A_Upper/-1 ", "back in the grid the cursor counts again");
    frames(1000, -1, NULL, NULL, "-10 ", "closing restores a doll that is still there");
    frames(1000, 0, "Costume_Head", NULL, "+9:Costume_Head/-1 ", "a costume in several parts");
    frames(1000, 1, "A_Upper", NULL, "-9 -10 -11 +10:A_Upper/-1 ", "after a costume all three slots are read again");
    checks++;
    if (atomic_load(flags()) & EU_COSTUME) fails++, puts("FAIL the costume bit is cleared");
    else puts("PASS the costume bit is cleared");
    setting = 0;
    frames(1000, 1, "A_Upper", NULL, "-10 ", "switching the setting off restores");
    checks++;
    if (armor_preview_held()) fails++, puts("FAIL nothing is held after the restore");
    else puts("PASS nothing is held after the restore");
    setting = 1;
    frames(1000, 0, "A_Head", NULL, "+9:A_Head/-1 ", "on again");
    alive = 0;
    frames(1000, -1, NULL, NULL, "", "a doll that is gone is left alone");
    alive = 1;
    owner = 1, memcpy(eu.b + EU_OWNER, &owner, 8);
    frames(1000, 0, "A_Head", NULL, "", "a component that is not the doll's own is left alone");
    printf("%d checks, %d failures\n", checks, fails);
    return fails != 0;
}
