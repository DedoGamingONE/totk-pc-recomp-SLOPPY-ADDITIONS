// The game's per-frame uniform blocks under names (vk_frame.h).
#include "vk_frame.h"

#include <math.h>
#include <string.h>

#include "cfg.h"
#include "host.h"

void vk_frame_view_to_world(const VkFrame *f, const float v[3], float out[3]) {
    // The view rows are a rotation R and a translation: a direction goes back through R's transpose
    const float *m = f->view;
    out[0] = m[0] * v[0] + m[4] * v[1] + m[8] * v[2];
    out[1] = m[1] * v[0] + m[5] * v[1] + m[9] * v[2];
    out[2] = m[2] * v[0] + m[6] * v[1] + m[10] * v[2];
}

float vk_depth_near(float znear) {
    static int mode = -1;
    int m = __atomic_load_n(&mode, __ATOMIC_RELAXED);
    if (m < 0) m = rt_knob("DEPTH_NEAR", "1"), __atomic_store_n(&mode, m, __ATOMIC_RELAXED);
    return RT_KNOB_ON(m) && znear > 0.0f ? znear : 0.0f;
}

static void read_fog(const float *u, float o[6][4]) {
    double v = cfg_double("TOTK_FOG");   // the edit below is made in the snapshot, not in the guest memory read here
    float k = (float)((v < 0 ? 0 : v > 400 ? 400 : v) / 100.0);
    static const uint8_t row[3] = {VK_C9_FOG_NEAR, VK_C9_FOG_FAR, VK_C9_FOG_HEIGHT};
    for (int i = 0; i < 3; i++) {
        memcpy(o[2 * i], u + row[i] * 4, sizeof o[0]);
        o[2 * i][3] = fminf(o[2 * i][3] * k, 1.0f);
        const float *r = u + (row[i] + 1) * 4, *h = u + 28 * 4;
        if (i < 2) o[2 * i + 1][0] = r[4] * k, o[2 * i + 1][1] = r[3], o[2 * i + 1][2] = r[5];
        else o[5][0] = h[0], o[5][1] = -h[1], o[5][2] = h[4];
    }
}

int vk_frame_read(uint64_t c4, uint64_t c9, VkFrame *f) {
    memset(f, 0, sizeof *f);
    if (!c4 || !mem_guest_readable(c4, VK_C4_BYTES)) return 0;
    const float *u = (const float *)(uintptr_t)c4;
    f->px = u[VK_C4_PROJ * 4], f->py = u[(VK_C4_PROJ + 1) * 4 + 1];
    float znear = u[VK_C4_NEAR_FAR * 4];
    f->zfar = u[VK_C4_NEAR_FAR * 4 + 1];
    if (!(f->px > 0) || !(f->py > 0) || !(f->zfar > 1)) return 0;
    f->znear = znear > 0.001f ? znear : 0.1f;
    memcpy(f->view, u + VK_C4_VIEW * 4, sizeof f->view);
    memcpy(f->view_proj, u + VK_C4_VIEW_PROJ * 4, sizeof f->view_proj);
    memcpy(f->proj, u + VK_C4_PROJ * 4, sizeof f->proj);
    memcpy(f->shadow_m, u + VK_C4_SHADOW * 4, sizeof f->shadow_m);
    memcpy(f->shadow_split, u + VK_C4_SHADOW_SPLIT * 4, sizeof f->shadow_split);
    // The camera's place is -R^T t, its forward direction R^T (0, 0, -1)
    const float *m = f->view;
    f->cam_world[0] = -(m[0] * m[3] + m[4] * m[7] + m[8] * m[11]);
    f->cam_world[1] = -(m[1] * m[3] + m[5] * m[7] + m[9] * m[11]);
    f->cam_world[2] = -(m[2] * m[3] + m[6] * m[7] + m[10] * m[11]);
    f->cam_fwd[0] = -m[8], f->cam_fwd[1] = -m[9], f->cam_fwd[2] = -m[10];
    // The first cascade's depth row points from the sun into the scene
    const float *d = f->shadow_m + 8;
    float l = sqrtf(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
    if (l > 1e-6f) {
        f->sun_view[0] = -d[0] / l, f->sun_view[1] = -d[1] / l, f->sun_view[2] = -d[2] / l;
        f->sun_ok = 1;
    } else {
        f->sun_view[1] = 1;
    }
    vk_frame_view_to_world(f, f->sun_view, f->sun_world);
    l = sqrtf(f->sun_world[0] * f->sun_world[0] + f->sun_world[1] * f->sun_world[1] +
              f->sun_world[2] * f->sun_world[2]);
    if (l > 1e-6f) f->sun_world[0] /= l, f->sun_world[1] /= l, f->sun_world[2] /= l;
    f->sun_cube[0] = f->sun_world[0], f->sun_cube[1] = f->sun_world[1], f->sun_cube[2] = -f->sun_world[2];
    if (c9 && mem_guest_readable(c9, VK_C9_BYTES)) {
        memcpy(f->sun_color, (const float *)(uintptr_t)c9 + VK_C9_SUN_COLOR * 4, sizeof f->sun_color);
        read_fog((const float *)(uintptr_t)c9, f->fog);
        f->light_ok = 1;
    }
    return f->ok = 1;
}

uint32_t vk_frame_env_bytes(void) { return RT_V143 ? VK_C13_BYTES_143 : VK_C13_BYTES; }

void vk_frame_read_env(uint64_t c13, VkFrame *f) {
    // Read in a village by day (2026-12-17); the Lightning Temple has 0.86 for the first
    static const float day[4] = {0.05f, 1.75f, 2.0f, 0.0f};
    memcpy(f->occ_curve, day, sizeof day);
    if (c13 && mem_guest_readable(c13, vk_frame_env_bytes())) {
        const float *e = (const float *)(uintptr_t)c13;
        memcpy(f->occ_curve, e + (RT_V143 ? VK_C13_OCC_CURVE_143 : VK_C13_OCC_CURVE) * 4, sizeof f->occ_curve);
        f->rain = fminf(fmaxf(e[VK_C13_RAIN * 4 + 3], 0.0f) / 0.8f, 1.0f);
        f->wet = fminf(fmaxf(e[VK_C13_WET * 4 + 3], 0.0f), 1.0f);
    }
}

// ---- Live edits of the light block
//
// A setting that changes what the game's own shaders compute changes the numbers they read. The replay binds uniform
// blocks from a copy taken when a submission starts (vk_usnap.c vk_usnap_begin), so the edit is made in that copy:
// guest memory stays the game's, every draw of the submission that binds the block reads the edited rows (the
// lighting passes and the forward passes alike), and a setting moved in the menu shows in the next frame.
//
// The light blocks of a submission are the ones its own bind list names: every uniform binding the snapshot collects
// passes vk_usnap.c bind_ranges, which reports a slot 6 binding of the block's size here (vk_frame_light_bound). The
// game binds one block at slot 6 of every stage (vertex shaders fog forward-drawn things from the same rows) and at
// other slots of a few passes, all at one address, so the edit by address reaches every reader. It keeps one or two
// such blocks a frame and moves them between frames, so nothing is remembered from one submission to the next. With TOTK_UBO_SNAPSHOT=0 there is no copy and no edit.
// All three functions run on the thread that builds the snapshot, one submission at a time.

enum { SUB_LIGHTS = 64 };
static uint64_t sub_light[SUB_LIGHTS];
static int sub_nlight;

void vk_frame_edit_begin(void) { sub_nlight = 0; }

void vk_frame_light_bound(uint64_t addr) {
    for (int i = 0; i < sub_nlight; i++)
        if (sub_light[i] == addr) return;   // a block is edited once however many draws bind it
    if (sub_nlight < SUB_LIGHTS) sub_light[sub_nlight++] = addr;
}

// The edits: a float of the block times a setting's factor. cap: the result is held at or below it (a fog layer's
// opacity above 1 would overshoot the fog colour); 0: none.
enum { EDIT_FOG, EDIT_COUNT };
static const struct { uint16_t row; uint8_t col; uint8_t what; float cap; } edits[] = {
    // Fog (TOTK_FOG): each term's opacity, and for the two distance layers and the sky haze the slope of the distance
    // ramp, so more fog also starts nearer (the ramps' offsets stay as they are). Without the sky haze 0 % left the
    // land hazy under an overcast sky, where that term is most of what shows.
    {VK_C9_FOG_FAR, 3, EDIT_FOG, 1},      {VK_C9_FOG_FAR + 2, 0, EDIT_FOG, 0},
    {VK_C9_FOG_NEAR, 3, EDIT_FOG, 1},     {VK_C9_FOG_NEAR + 2, 0, EDIT_FOG, 0},
    {VK_C9_FOG_SKY + 1, 2, EDIT_FOG, 1},  {VK_C9_FOG_SKY, 0, EDIT_FOG, 0},
    {VK_C9_FOG_HEIGHT, 3, EDIT_FOG, 1},   {VK_C9_FOG_LOW, 3, EDIT_FOG, 1},
};

static struct {
    unsigned seen;
    float k[EDIT_COUNT];
    int any, logged;
} E = {.seen = ~0u};

static void edits_cfg(void) {
    unsigned v = cfg_version();
    if (__atomic_load_n(&E.seen, __ATOMIC_ACQUIRE) == v) return;
    double fog = cfg_double("TOTK_FOG");
    float k = (float)((fog < 0 ? 0 : fog > 400 ? 400 : fog) / 100.0);
    __atomic_store_n(&E.k[EDIT_FOG], k, __ATOMIC_RELAXED);
    __atomic_store_n(&E.any, k != 1.0f, __ATOMIC_RELAXED);
    __atomic_store_n(&E.seen, v, __ATOMIC_RELEASE);
}

void vk_frame_edit(uint64_t lo, uint64_t hi, uint8_t *bytes) {
    if (!sub_nlight) return;
    edits_cfg();
    if (!__atomic_load_n(&E.any, __ATOMIC_RELAXED)) return;
    for (int i = 0; i < sub_nlight; i++) {
        uint64_t a = sub_light[i];
        if (a < lo || a + VK_C9_BYTES > hi) continue;
        uint8_t *blk = bytes + (a - lo);
        for (size_t e = 0; e < sizeof edits / sizeof edits[0]; e++) {
            float v;
            uint8_t *at = blk + (edits[e].row * 4 + edits[e].col) * sizeof(float);
            memcpy(&v, at, sizeof v);
            v *= __atomic_load_n(&E.k[edits[e].what], __ATOMIC_RELAXED);
            if (edits[e].cap > 0 && v > edits[e].cap) v = edits[e].cap;
            memcpy(at, &v, sizeof v);
        }
        if (!__atomic_exchange_n(&E.logged, 1, __ATOMIC_RELAXED))
            rt_log("vk_frame: the game's fog is scaled to %.0f%% in its light blocks",
                   (double)__atomic_load_n(&E.k[EDIT_FOG], __ATOMIC_RELAXED) * 100.0);
    }
}
