// The port's own Descend, milestone 1 (notes: DESCEND-OWN-PLAN.md): see when Ascend aims, switch Ascend to aim down
// with a left-stick click, and show "Descend" on the A prompt. No travel yet: Ascend itself still goes up.
//
// The setting DESCEND_OWN (TOTK_DESCEND_OWN, off by default) switches the patch set `descend_own`
// (recomp/patches-v121.txt). It replaces the built-in Descend (the set `descend`, recomp/descend): both hook the A
// prompt, so descend_init turns that set off while this one is on. 1.2.1 only for now.
//
// Ascend aiming: the game's CeilingClipper::update (1.2.1 main+0x175C194, x0 the clipper) runs each frame while the
// player has Ascend out and searches the ceiling for a target; its byte +8 is 1 while the player aims. Nothing calls it
// directly: it is entry 0x434E120 of a vtable in main's data. descend_init puts an observer's address there, so every
// call runs clipper_update, which runs the game's function and notes the time it last saw aiming.
//
// The A prompt: the action prompt screen looks its text up by label, and "Ascend" is label "0028" of
// LayoutMsg/DoCommand_00. Two sites of that screen call here after the lookup (set descend_own): setupCommandArg
// (main+0x1AEEE28) with the found message at sp+8 (text pointer +0, UTF-16 length +8, message id +16) and the label
// pointer at [x29+0x18], and updateImpl_ (main+0x1AEF1C8), which checks each frame whether the message id changed, with
// the message at sp+0x10 and the label at [x29-0x20]. The screen redraws the text only when the id differs from the
// one it drew last (kept at screen +0x1F8), so while Descend aims the message gets our own text and an id of its own,
// DESCEND_ID, which no game message has. Each callback then runs the load the patch displaced.
#include <stdint.h>
#include <string.h>

#include "cfg.h"
#include "cpu.h"
#include "descend.h"
#include "host.h"
#include "layout.h"
#include "platform/platform.h"
#include "ui_text.h"
#include "utf16.h"

#if __has_include("patches.h")
#include "patches.h"
#endif

uint64_t hostfn_register_observer(const char *name, GuestFn fn, uint64_t original);   // runtime/hostfn.c

#define AIM_FRESH_NS 100000000ull   // aiming counts as on while the clipper saw it this recently (100 ms)
#define AIM_RESET_NS 500000000ull   // after this long without aiming, the next Ascend aims up again (500 ms)
#define STICK_L (1ull << 4)         // libnx HidNpadButton_StickL
#define DESCEND_ID ((uint64_t)-3)   // the prompt message id while Descend aims (the built-in Descend's choice too)

// The 1.2.1 addresses (main offsets)
#define CLIPPER_UPDATE 0x175C194ull       // CeilingClipper::update
#define CLIPPER_VTABLE_SLOT 0x434E120ull  // the vtable entry that holds it
#define CLIPPER_AIMING 8                  // byte: 1 while the player aims Ascend

static int g_on;                        // set up by descend_init
static uint64_t g_aim_ns;               // last time the clipper reported aiming, 0 never
static int g_down;                      // Ascend aims down
static uint64_t g_up_since;             // input thread: when aiming stopped, for the reset
static uint16_t g_text[32];             // the prompt text, UTF-16
static uint32_t g_text_len;             // its length in UTF-16 units

int descend_own_on(void) { return g_on; }
int descend_aiming_down(void) { return __atomic_load_n(&g_down, __ATOMIC_ACQUIRE); }

static int aiming(uint64_t now) {
    uint64_t t = __atomic_load_n(&g_aim_ns, __ATOMIC_ACQUIRE);
    return t && now - t < AIM_FRESH_NS;
}

static void clipper_update(Cpu *c) {
    uint64_t clipper = c->x[0];
    rt_original(c);
    if (clipper && LD8(clipper + CLIPPER_AIMING) == 1) {
        uint64_t now = plat_now_ns(), was = __atomic_exchange_n(&g_aim_ns, now, __ATOMIC_ACQ_REL);
        if (!was || now - was >= AIM_FRESH_NS) rt_log("descend: Ascend aiming");
    }
}

void descend_input(uint64_t *buttons) {
    if (!g_on) return;
    uint64_t now = plat_now_ns();
    if (!aiming(now)) {
        if (!g_up_since) g_up_since = now;
        if (now - g_up_since >= AIM_RESET_NS && __atomic_exchange_n(&g_down, 0, __ATOMIC_ACQ_REL))
            rt_log("descend: aiming ended, Ascend aims up again");
        return;
    }
    g_up_since = 0;
    static int held;
    int pressed = (*buttons & STICK_L) != 0;
    if (pressed && !held) {
        int down = !__atomic_load_n(&g_down, __ATOMIC_ACQUIRE);
        __atomic_store_n(&g_down, down, __ATOMIC_RELEASE);
        rt_log("descend: aiming %s", down ? "down" : "up");
    }
    held = pressed;
    *buttons &= ~STICK_L;   // the click belongs to Descend while Ascend aims
}

#ifdef RT_PATCH_PAGE

#define HOST_PROMPT_SETUP (RT_PATCH_PAGE + 0xc00)
#define HOST_PROMPT_REFRESH (RT_PATCH_PAGE + 0xc10)

// The label is Ascend's ("0028") and Descend aims: the message at msg takes our text (set_text) and id.
static void prompt_message(uint64_t msg, uint64_t label_slot, int set_text) {
    if (!__atomic_load_n(&g_down, __ATOMIC_ACQUIRE) || !mem_guest_readable(label_slot, 8)) return;
    uint64_t label = LD64(label_slot);
    if (!label || !mem_guest_readable(label, 5) || memcmp((const void *)(uintptr_t)label, "0028", 5)) return;
    if (set_text) {
        ST64(msg, (uint64_t)(uintptr_t)g_text);
        ST32(msg + 8, __atomic_load_n(&g_text_len, __ATOMIC_ACQUIRE));
    }
    ST64(msg + 16, DESCEND_ID);
}

static void prompt_setup(Cpu *c) {   // main+0x1AEEE28, displaced: ldr x9, [x19, #0x1f8]
    prompt_message(c->sp + 8, c->x[29] + 0x18, 1);
    c->x[9] = LD64(c->x[19] + 0x1f8);
}

static void prompt_refresh(Cpu *c) {   // main+0x1AEF1C8, displaced: ldr x8, [sp, #0x20]
    prompt_message(c->sp + 0x10, c->x[29] - 0x20, 0);
    c->x[8] = LD64(c->sp + 0x20);
}

__attribute__((constructor)) static void descend_register(void) {
    rt_register_host(HOST_PROMPT_SETUP, prompt_setup);
    rt_register_host(HOST_PROMPT_REFRESH, prompt_refresh);
}

#endif

void descend_init(void) {
    int set = rt_patch_set("descend_own");
    if (set < 0 || !rt_patch_enabled(set)) return;
    if (rt_game_version != 121) {
        rt_patch_disable(set);
        rt_log("descend: DESCEND_OWN is built for game version 1.2.1 only; it stays off");
        return;
    }
    uint64_t base = ldr_module(0)->base, slot = base + CLIPPER_VTABLE_SLOT;
    if (LD64(slot) != base + CLIPPER_UPDATE) {
        rt_patch_disable(set);
        rt_log("descend: the Ascend search's vtable entry holds %#llx, not main+%#llx; DESCEND_OWN stays off",
               (unsigned long long)LD64(slot), (unsigned long long)CLIPPER_UPDATE);
        return;
    }
    int ua = rt_patch_set("descend");
    if (rt_patch_enabled(ua)) {
        rt_patch_disable(ua);
        rt_log("descend: DESCEND_OWN replaces the built-in Descend, which stays off");
    }
    ST64(slot, hostfn_register_observer("descend: CeilingClipper::update", clipper_update, base + CLIPPER_UPDATE));
    __atomic_store_n(&g_text_len, (uint32_t)utf8_to_utf16(menu_text(UI_DESCEND_PROMPT), g_text, 32), __ATOMIC_RELEASE);
    g_on = 1;
    rt_log("descend: on (left-stick click while aiming Ascend switches to aiming down)");
}
