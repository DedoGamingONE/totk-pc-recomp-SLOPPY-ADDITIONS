// The game's per-frame uniform blocks under names (vk_frame.h).
#include "vk_frame.h"

#include <math.h>
#include <string.h>

#include "host.h"

void vk_frame_view_to_world(const VkFrame *f, const float v[3], float out[3]) {
    // The view rows are a rotation R and a translation: a direction goes back through R's transpose
    const float *m = f->view;
    out[0] = m[0] * v[0] + m[4] * v[1] + m[8] * v[2];
    out[1] = m[1] * v[0] + m[5] * v[1] + m[9] * v[2];
    out[2] = m[2] * v[0] + m[6] * v[1] + m[10] * v[2];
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
        f->light_ok = 1;
    }
    return f->ok = 1;
}
