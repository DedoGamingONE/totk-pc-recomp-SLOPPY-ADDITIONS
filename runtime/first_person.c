// First-person mode mounted on Link's Head/Neck bone (G12).
//
// How orbit drift is eliminated:
//   TotK's FreeOrbit reads last frame's final sead::LookAtCamera (eye/at) relative to the orbit pivot to compute its
//   lazy-follow direction. If an override places the final eye at Link's head, the next frame's FreeOrbit interprets
//   that offset as "the camera moved above Link" and marches the orbit straight to the pole.
//   To prevent this without adding binary patch sites:
//     1. In CameraComponent::update (first_person_camera_hook, via freecam.c HOST_FREECAM), we save the game's true
//        3rd-person eye (+0xe8), target (+0x110), and sead::LookAtCamera pointer ([[cam+0x18]+8]), then write our
//        head-bone eye/target into the one-shot overrides (+0x180/+0x198) so the renderer draws from Link's eyes.
//     2. At the start of the next camera step (first_person_before_camera_step, via mouse_direct.c camera_input),
//        we restore sead::LookAtCamera back to the saved 3rd-person eye/at before FreeOrbit reads it. Stick and
//        direct mouse look then tilt and turn natively with zero drift.
#include "first_person.h"

#include <math.h>
#include <stdatomic.h>
#include <stdint.h>
#include <string.h>

#include "cfg.h"
#include "garments.h"
#include "host.h"
#include "input.h"
#include "platform/platform.h"

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

// CameraComponent offsets (verified identical on 1.2.1 & 1.4.3 in docs/notes/first-person-anchors.md and freecam.c).
enum {
    FP_OFF_LINK = 0x18,
    FP_OFF_EYE = 0xe8,
    FP_OFF_TARGET = 0x110,
    FP_OFF_ZNEAR = 0x134,
    FP_OFF_FOV = 0x13c,
    FP_OFF_EYE_OVERRIDE = 0x180,
    FP_OFF_TARGET_OVERRIDE = 0x198,
    FP_CAM_SPAN = FP_OFF_TARGET_OVERRIDE + 24 - FP_OFF_EYE,
    // sead::LookAtCamera offsets written by CameraComponent::update (1.2.1 0xcb4390..0xcb43fc, 1.4.3 identical)
    FP_LOOKAT_EYE_F = 0x38,
    FP_LOOKAT_AT_F = 0x44,
    FP_LOOKAT_EYE_D = 0x60,
    FP_LOOKAT_AT_D = 0x78,
    FP_LOOKAT_SPAN = FP_LOOKAT_AT_D + 24 - FP_LOOKAT_EYE_F,
    // PlayerCamera native first-person/telescope hide fields (1.2.1 & 1.4.3)
    FP_PCAM_ALPHA_OVR = 0x5a0,   // float: -1.0f = off, 0.0f = fully hidden
    FP_PCAM_HIDE_CNT = 0x5cf,    // u8: AimingTelescope counter (>= 4 triggers hide branch)
};

#define FP_TARGET_M 10.0
// Extra forward eye offset at a straight-down look (scaled by how far the view points down), in metres.
#define FP_DOWN_CLEAR_M 0.15
// Near clip while looking straight down: the body is then right below the eye, and a larger near clip cuts the chest
// open and shows the inside of the mesh.
#define FP_DOWN_ZNEAR 0.05f

static int read_guest(uint64_t a, void *out, size_t n) { return a && plat_mem_read(a, out, n); }
static uint64_t read_ptr(uint64_t a) {
    uint64_t p = 0;
    return read_guest(a, &p, 8) ? p : 0;
}

typedef struct {
    int enabled;
    int hide_player;
    double fov_deg;      // 0 = keep game FOV, else 50..110 deg
    double height_m;     // cm -> m vertical offset from Head bone
    double forward_m;    // cm -> m forward offset along view direction
} FpCfg;

static FpCfg read_fp_cfg(void) {
    static _Atomic unsigned seen = ~0u;
    static FpCfg cached;
    unsigned v = cfg_version();
    if (atomic_load_explicit(&seen, memory_order_relaxed) != v) {
        FpCfg c;
        c.enabled = cfg_bool("TOTK_FIRST_PERSON") != 0;
        c.hide_player = cfg_bool("TOTK_FIRST_PERSON_HIDE_PLAYER") != 0;
        double fov = cfg_double("TOTK_FIRST_PERSON_FOV");
        c.fov_deg = (fov >= 45.0 && fov <= 115.0) ? fov : 0.0;
        double h = cfg_double("TOTK_FIRST_PERSON_HEIGHT");
        if (h < -40.0) h = -40.0;
        if (h > 40.0) h = 40.0;
        c.height_m = h * 0.01;
        double f = cfg_double("TOTK_FIRST_PERSON_FORWARD");
        if (f < -25.0) f = -25.0;
        if (f > 40.0) f = 40.0;
        c.forward_m = f * 0.01;
        cached = c;
        atomic_store_explicit(&seen, v, memory_order_release);
    }
    return cached;
}

// Walk Player -> ModelComponent -> skeleton dictionary to find the world-space position of "Head" (or "Neck").
// Mirrors runtime/garments.c cloth_bones / garment_legs, caching only the bone indices per dictionary pointer.
static int fp_head_bone_pos(double out[3], int *used_bone) {
    static _Thread_local struct {
        uint64_t dict;
        uint32_t count;
        int32_t head_idx;
        int32_t neck_idx;
        int32_t root_idx;
    } cache = {0, 0, -1, -1, -1};

    float feet[3] = {0};
    int has_feet = frame_step_player_pos(feet);

    uint64_t actor = frame_player_actor();
    uint64_t components = actor ? read_ptr(actor + 0x228) : 0;
    uint64_t component = components >= 0x100000000ull ? read_ptr(components + 8) : 0;
    uint64_t model = component >= 0x100000000ull ? read_ptr(component + 0x28) : 0;
    uint32_t mcount = 0;
    if (model >= 0x100000000ull && read_guest(model + 0x20, &mcount, 4) && mcount > 0 && mcount <= 128) {
        uint64_t list = read_ptr(model + 0x28);
        // ModelUnit::skel is at +0x110 on 1.4.3 (garments.c) and +0x170 on 1.2.1 (main+0x2a411d4).
        // [skel + 0] is ResSkeleton (+8 = bone name dictionary), [skel + 0x20] is the 64-byte bone matrix array.
        const uint32_t skel_off = (rt_game_version == 143) ? 0x110u : 0x170u;
        for (uint32_t m = 0; list >= 0x100000000ull && m < mcount; m++) {
            uint64_t entry = read_ptr(list + 8ull * m);
            uint64_t unit = entry >= 0x100000000ull ? read_ptr(entry) : 0;
            uint64_t skel = unit >= 0x100000000ull ? read_ptr(unit + skel_off) : 0;
            uint64_t res_skel = skel >= 0x100000000ull ? read_ptr(skel) : 0;
            uint64_t dict = res_skel >= 0x100000000ull ? read_ptr(res_skel + 8) : 0;
            uint32_t bcount = 0;
            if (dict < 0x100000000ull || !read_guest(dict + 4, &bcount, 4) || bcount < 8 || bcount > 1024) continue;
            if (cache.dict != dict || cache.count != bcount) {
                int32_t hi = -1, ni = -1, ri = -1;
                if (mem_guest_readable(dict + 32, (size_t)bcount * 16u)) {
                    for (uint32_t i = 0; i < bcount && (hi < 0 || ni < 0 || ri < 0); i++) {
                        uint64_t key = 0;
                        memcpy(&key, (const void *)(uintptr_t)(dict + 32 + 16ull * i), 8);
                        if (key < 0x100000000ull || !mem_guest_readable(key, 8)) continue;
                        uint16_t len = 0;
                        memcpy(&len, (const void *)(uintptr_t)key, 2);
                        if (len == 4) {
                            const char *s = (const char *)(uintptr_t)(key + 2);
                            if (hi < 0 && !memcmp(s, "Head", 4)) hi = (int32_t)i;
                            else if (ni < 0 && !memcmp(s, "Neck", 4)) ni = (int32_t)i;
                            else if (ri < 0 && !memcmp(s, "Root", 4)) ri = (int32_t)i;
                        }
                    }
                }
                if (hi < 0 && ni < 0) continue;
                cache.dict = dict;
                cache.count = bcount;
                cache.head_idx = hi;
                cache.neck_idx = ni;
                cache.root_idx = ri >= 0 ? ri : 0;
            }
            int32_t idx = cache.head_idx >= 0 ? cache.head_idx : cache.neck_idx;
            if (idx < 0 || (uint32_t)idx >= bcount || (uint32_t)cache.root_idx >= bcount) continue;
            uint64_t matrices = read_ptr(skel + 0x20);
            float hcol[4], rcol[4];
            if (matrices < 0x100000000ull ||
                !read_guest(matrices + 64ull * (uint64_t)idx + 48ull, hcol, 16) ||
                !read_guest(matrices + 64ull * (uint64_t)cache.root_idx + 48ull, rcol, 16))
                continue;
            if (!isfinite(hcol[0]) || !isfinite(hcol[1]) || !isfinite(hcol[2]) ||
                !isfinite(rcol[0]) || !isfinite(rcol[1]) || !isfinite(rcol[2]))
                continue;
            // Express Head relative to Root so any world-origin rebasing in the skeleton cancels cleanly.
            double dx = (double)hcol[0] - (double)rcol[0];
            double dy = (double)hcol[1] - (double)rcol[1];
            double dz = (double)hcol[2] - (double)rcol[2];
            if (dx * dx + dy * dy + dz * dz > 9.0) continue;
            if (has_feet) {
                out[0] = (double)feet[0] + dx;
                out[1] = (double)feet[1] + dy;
                out[2] = (double)feet[2] + dz;
            } else {
                out[0] = hcol[0];
                out[1] = hcol[1];
                out[2] = hcol[2];
            }
            if (used_bone) *used_bone = (cache.head_idx >= 0) ? 1 : 2;
            return 1;
        }
    }

    // Fallback when skeleton is briefly unloaded (e.g. first frame after teleport/load): approximate eye height above feet.
    if (has_feet) {
        out[0] = feet[0];
        out[1] = feet[1] + 1.55;
        out[2] = feet[2];
        if (used_bone) *used_bone = 0;
        return 1;
    }
    return 0;
}

static int fp_context_allows(int ctx) {
    switch (ctx) {
    case INPUT_CAM_FREE_ROAM:
    case INPUT_CAM_VEHICLE:
    case INPUT_CAM_LOCK_ON:
    case INPUT_CAM_ABILITY:
        return 1;
    default:
        // Auto-yield on SCOPE (Purah Pad), AIM (bow), DISABLED (dialogue), MENU_WHEEL, UNCLASSIFIED (cutscenes).
        return 0;
    }
}

// Runtime state (accessed on the game camera thread).
static struct {
    int active;
    int logged_bone;
    uint64_t cam;
    uint64_t lookat;
    double saved_eye[3];
    double saved_target[3];
    int lookat_dirty;
    float saved_fov;
    int has_fov;
    float saved_znear;
    int has_znear;
    uint64_t hidden_pcam;
    double heading[2];   // last horizontal view direction (x, z), for a straight-up or straight-down look
    int has_heading;
} fp;

static _Atomic int fp_active_flag;

int first_person_available(void) {
    return (rt_game_version == 121 || rt_game_version == 143) && rt_patch_set("freecam") >= 0;
}
int first_person_active(void) { return atomic_load_explicit(&fp_active_flag, memory_order_relaxed); }

static void ensure_camera_hook(int enabled) {
    if (!enabled) return;
    static int freecam_set = -2;
    if (freecam_set == -2) freecam_set = rt_patch_set("freecam");
    if (freecam_set >= 0 && !rt_patch_enabled(freecam_set)) rt_patch_switch(freecam_set, 1);
}

static void restore_lookat(void) {
    if (!fp.lookat_dirty || !fp.lookat) return;
    if (mem_guest_readable(fp.lookat + FP_LOOKAT_EYE_F, FP_LOOKAT_SPAN)) {
        float ef[3] = {(float)fp.saved_eye[0], (float)fp.saved_eye[1], (float)fp.saved_eye[2]};
        float af[3] = {(float)fp.saved_target[0], (float)fp.saved_target[1], (float)fp.saved_target[2]};
        memcpy((void *)(uintptr_t)(fp.lookat + FP_LOOKAT_EYE_F), ef, sizeof ef);
        memcpy((void *)(uintptr_t)(fp.lookat + FP_LOOKAT_AT_F), af, sizeof af);
        memcpy((void *)(uintptr_t)(fp.lookat + FP_LOOKAT_EYE_D), fp.saved_eye, sizeof fp.saved_eye);
        memcpy((void *)(uintptr_t)(fp.lookat + FP_LOOKAT_AT_D), fp.saved_target, sizeof fp.saved_target);
    }
    fp.lookat_dirty = 0;
}

static void restore_player_alpha(void) {
    if (!fp.hidden_pcam) return;
    if (mem_guest_readable(fp.hidden_pcam + FP_PCAM_ALPHA_OVR, 0x34)) {
        float off = -1.0f;
        uint8_t zero = 0;
        memcpy((void *)(uintptr_t)(fp.hidden_pcam + FP_PCAM_ALPHA_OVR), &off, sizeof off);
        memcpy((void *)(uintptr_t)(fp.hidden_pcam + FP_PCAM_HIDE_CNT), &zero, sizeof zero);
    }
    fp.hidden_pcam = 0;
}

static void restore_cam(uint64_t cam) {
    if (cam && fp.cam == cam && mem_guest_readable(cam + FP_OFF_EYE, FP_CAM_SPAN)) {
        double zeros[3] = {0.0, 0.0, 0.0};
        memcpy((void *)(uintptr_t)(cam + FP_OFF_EYE_OVERRIDE), zeros, sizeof zeros);
        memcpy((void *)(uintptr_t)(cam + FP_OFF_TARGET_OVERRIDE), zeros, sizeof zeros);
        if (fp.has_fov) memcpy((void *)(uintptr_t)(cam + FP_OFF_FOV), &fp.saved_fov, sizeof fp.saved_fov);
        if (fp.has_znear) memcpy((void *)(uintptr_t)(cam + FP_OFF_ZNEAR), &fp.saved_znear, sizeof fp.saved_znear);
    }
    restore_lookat();
    restore_player_alpha();
    fp.active = 0;
    fp.cam = 0;
    fp.has_fov = 0;
    fp.has_znear = 0;
    fp.has_heading = 0;
    atomic_store_explicit(&fp_active_flag, 0, memory_order_relaxed);
}

void first_person_before_camera_step(void) {
    FpCfg cfg = read_fp_cfg();
    ensure_camera_hook(cfg.enabled);
    restore_lookat();
}

void first_person_on_orbit(uint64_t player_cam) {
    restore_lookat();
    FpCfg cfg = read_fp_cfg();
    if (cfg.enabled && cfg.hide_player && fp.active && player_cam &&
        mem_guest_readable(player_cam + FP_PCAM_ALPHA_OVR, 0x34)) {
        float zero_alpha = 0.0f;
        uint8_t hide_cnt = 4;
        memcpy((void *)(uintptr_t)(player_cam + FP_PCAM_ALPHA_OVR), &zero_alpha, sizeof zero_alpha);
        memcpy((void *)(uintptr_t)(player_cam + FP_PCAM_HIDE_CNT), &hide_cnt, sizeof hide_cnt);
        fp.hidden_pcam = player_cam;
    } else if (fp.hidden_pcam) {
        restore_player_alpha();
    }
}

void first_person_yield(uint64_t cam) {
    if (fp.active || fp.cam || fp.lookat_dirty || fp.hidden_pcam) {
        restore_cam(cam ? cam : fp.cam);
    }
}

void first_person_camera_hook(uint64_t cam) {
    FpCfg cfg = read_fp_cfg();
    int ctx = input_camera_context();
    if (!cfg.enabled || !fp_context_allows(ctx)) {
        if (fp.active || fp.cam || fp.lookat_dirty || fp.hidden_pcam) restore_cam(cam);
        return;
    }
    if (!mem_guest_readable(cam + FP_OFF_EYE, FP_CAM_SPAN)) return;

    double game_eye[3], game_target[3];
    memcpy(game_eye, (const void *)(uintptr_t)(cam + FP_OFF_EYE), sizeof game_eye);
    memcpy(game_target, (const void *)(uintptr_t)(cam + FP_OFF_TARGET), sizeof game_target);
    // Skip uninitialized default camera (0,0,10 -> 0,0,0) and non-player cameras far from Link.
    if (game_eye[0] == 0.0 && game_eye[1] == 0.0 && game_eye[2] == 10.0 &&
        game_target[0] == 0.0 && game_target[1] == 0.0 && game_target[2] == 0.0)
        return;

    double head[3];
    int used_bone = 0;
    if (!fp_head_bone_pos(head, &used_bone)) {
        if (fp.active) restore_cam(cam);
        return;
    }

    // Only drive the main player camera (whose target is within 12 m of Link's head).
    double tdx = game_target[0] - head[0], tdy = game_target[1] - head[1], tdz = game_target[2] - head[2];
    if (tdx * tdx + tdy * tdy + tdz * tdz > 144.0) return;

    double dx = game_target[0] - game_eye[0];
    double dy = game_target[1] - game_eye[1];
    double dz = game_target[2] - game_eye[2];
    double len = sqrt(dx * dx + dy * dy + dz * dz);
    if (len < 1e-4 || !isfinite(len)) return;
    double dir[3] = {dx / len, dy / len, dz / len};

    // Save camera baseline on first activation or camera-component switch.
    if (!fp.active || fp.cam != cam) {
        if (fp.active && fp.cam != cam) restore_cam(fp.cam);
        fp.cam = cam;
        float fov_rad = 0.0f, znear = 0.0f;
        memcpy(&fov_rad, (const void *)(uintptr_t)(cam + FP_OFF_FOV), sizeof fov_rad);
        memcpy(&znear, (const void *)(uintptr_t)(cam + FP_OFF_ZNEAR), sizeof znear);
        fp.saved_fov = fov_rad;
        fp.has_fov = (fov_rad > 0.1f && fov_rad < 2.8f);
        fp.saved_znear = znear;
        fp.has_znear = (znear > 0.001f && znear < 10.0f);
        fp.active = 1;
        atomic_store_explicit(&fp_active_flag, 1, memory_order_relaxed);
    }

    if (!fp.logged_bone && used_bone) {
        fp.logged_bone = 1;
        double pitch_deg = asin(fmax(-1.0, fmin(1.0, dir[1]))) * 180.0 / M_PI;
        rt_log("first_person: mounted on Link's %s bone (%.2f %.2f %.2f) pitch=%.1f deg ctx=%d",
               used_bone == 1 ? "Head" : "Neck", head[0], head[1], head[2], pitch_deg, ctx);
    }

    // Save true 3rd-person eye/target + LookAtCamera pointer so first_person_before_camera_step() restores them
    // before next frame's FreeOrbit reads the camera.
    uint64_t link = read_ptr(cam + FP_OFF_LINK);
    uint64_t lookat = link ? read_ptr(link + 8) : 0;
    memcpy(fp.saved_eye, game_eye, sizeof fp.saved_eye);
    memcpy(fp.saved_target, game_target, sizeof fp.saved_target);
    fp.lookat = lookat;
    fp.lookat_dirty = (lookat != 0);

    // Place the eye from the heading (yaw) only, never along the full view direction: moving it along a pitched-down
    // view direction turns the forward offset into a downward one, and at a steep downward look the eye sinks below
    // the Head bone into Link's neck and chest (the camera then shows the inside of the body).
    // The eye also moves further forward the further the camera looks down (FP_DOWN_CLEAR_M at straight down) so the
    // view clears the chin, collar and chest instead of starting inside them.
    double down = dir[1] < 0.0 ? -dir[1] : 0.0;
    double hx = dir[0], hz = dir[2];
    double hlen = sqrt(hx * hx + hz * hz);
    if (hlen > 1e-3) {
        hx /= hlen;
        hz /= hlen;
    } else if (fp.has_heading) {
        // Looking straight up or down the heading is undefined: keep last frame's.
        hx = fp.heading[0];
        hz = fp.heading[1];
    } else {
        hx = 0.0;
        hz = 0.0;
    }
    fp.heading[0] = hx;
    fp.heading[1] = hz;
    fp.has_heading = (hx != 0.0 || hz != 0.0);
    double fwd = cfg.forward_m + FP_DOWN_CLEAR_M * down;
    double up = cfg.height_m;
    // A negative height offset puts the eye in the neck: while looking down, raise it back towards the Head bone so a
    // low eye still looks over the chest instead of from inside it.
    if (up < 0.0) up *= 1.0 - down;
    double fp_eye[3] = {
        head[0] + hx * fwd,
        head[1] + up,
        head[2] + hz * fwd,
    };
    double fp_target[3] = {
        fp_eye[0] + dir[0] * FP_TARGET_M,
        fp_eye[1] + dir[1] * FP_TARGET_M,
        fp_eye[2] + dir[2] * FP_TARGET_M,
    };

    memcpy((void *)(uintptr_t)(cam + FP_OFF_EYE_OVERRIDE), fp_eye, sizeof fp_eye);
    memcpy((void *)(uintptr_t)(cam + FP_OFF_TARGET_OVERRIDE), fp_target, sizeof fp_target);

    if (cfg.fov_deg > 1.0) {
        float rad = (float)(cfg.fov_deg * M_PI / 180.0);
        memcpy((void *)(uintptr_t)(cam + FP_OFF_FOV), &rad, sizeof rad);
    } else if (fp.has_fov) {
        memcpy((void *)(uintptr_t)(cam + FP_OFF_FOV), &fp.saved_fov, sizeof fp.saved_fov);
    }

    if (fp.has_znear) {
        float zn = cfg.hide_player ? 0.08f : 0.25f;
        // Without the hide the larger near clip keeps Link's own face out of view; looking down the face is behind
        // the eye, so blend towards a small near clip that does not cut into the chest.
        zn += (FP_DOWN_ZNEAR - zn) * (float)down;
        memcpy((void *)(uintptr_t)(cam + FP_OFF_ZNEAR), &zn, sizeof zn);
    }
}
