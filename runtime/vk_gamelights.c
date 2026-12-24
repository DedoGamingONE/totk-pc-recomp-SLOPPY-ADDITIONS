// The game's own lamps as data. After its half-size lighting pass the game draws a sphere for each torch, lantern, fire
// and glowing thing in view, which adds that light to the pass's light image (17 in one frame at Hateno's campfire at
// night), and the block bound to that draw says where the light stands, how far it reaches and what colour it has. This file reads those blocks at the draws, so an
// effect can use the lights (the volumetric fog does, vk_vfog.c); nothing of the game's drawing changes.
//
// The block is cGamePointLight of the game's AglLightShader file (fragment uniform slot 1; the file is byte-identical in
// 1.2.1 and 1.4.3). Rows:
//   0  x the drawn sphere's radius (m, 1.05 times the reach), y 1 / reach squared, z and w: metres and strength of the wall check below
//   3  rgb colour times strength, w the light's size: nearer than this (m) it grows no further. A street lamp has a
//      size of 1 cm and a colour of some 70000, so its light one metre off, colour * size^2, is 7; a torch has 100
//   1, 2  xyz two corners of a box in the world around a light with a wall check; not read here
//   4  xyz the light's world position
//   5  xyz the same in view space, w: bias (m) of the wall check
//   6  w: width (m) of the wall check's soft edge
// The game's own falloff at distance d: colour * min(row3.w / d, 1)^2 * (1 - (d / reach)^4)^2.
// Lights with a wall check come with a cube texture that holds, for each direction in the world (scaled so that its
// longest axis is 1), how far the light gets before it meets a wall. It is coarse, 3x3 values a side, and the game lets
// the light on for 4 m past the wall. Lamps further off are drawn without it.
//
// Other kinds of light share the pass and the slot with blocks of their own (spot, line, circle, search lights, and the
// light the game puts around Link). A block counts as a point light only when its rows agree with each other: row 0.y
// with row 0.x, and row 5 with row 4 through the frame's camera. No shader hash or address is involved.
//
// The lights handed out are the CHOSEN nearest. A light's weight falls to 0 toward the distance of the first one that is
// left out, and follows changes over FADE_S, so a light neither appears nor goes at once when the choice changes.
#include "vk_gamelights.h"

#include <math.h>
#include <string.h>

#include "gfx.h"
#include "host.h"
#include "platform/platform.h"
#include "vk_exec.h"
#include "vk_frame.h"
#include "vk_pass.h"
#include "vk_vfog.h"

enum { MAX_SEEN = 256, MAX_TRACK = 64, CHOSEN = 12, GL_RING = 8, ROWS = 8 };
#define FADE_S 0.25f
#define SAME_M 0.75f   // a light found this near to one of the frame before is that one, moved

typedef struct { float r[ROWS][4]; int tex; uint64_t addr; } Seen;
typedef struct { float pos[3], reach, col[3], size, wall[4], w; int tex, on; } Track;

// Written by the thread that replays or scans, which also plans: no lock
static Seen seen[MAX_SEEN];
static int nseen;
static uint64_t seen_frame;
static Track track[MAX_TRACK];
static int ntrack;
static VkGameLights ring[GL_RING];
static int ring_at;

// The cube texture the draw's fragment shader samples (type 5, 0x100 would be an array), as a texture slot number, or -1
static int cube_of(const VkExec *ex, const GfxShader *fs) {
    const GfxShaderRes *r;
    int n = fs ? gfx_shader_resources(fs, GFX_RES_TEX, &r) : 0;
    for (int i = 0; i < n; i++)
        if ((r[i].type & 0x1ff) == 5 && !r[i].separate && r[i].slot >= 0 && r[i].slot < 128)
            return (int)(ex->tex[1][r[i].slot] & 0xfffff);   // 1: NVN's fragment stage
    return -1;
}

static void look(const VkExec *ex, const GfxShader *fs) {
    if (ex->pass_ncolor != 3 || !vk_vfog_lamps_wanted()) return;
    // The lamps' pass by its targets: diffuse and reflected light, layers 0 and 1 of one image, and an RGBA8. The size is
    // left open: the blocks prove themselves
    const VkExecTarget *a = &ex->color[0], *b = &ex->color[1];
    if (a->format != VK_FORMAT_B10G11R11_UFLOAT_PACK32 || !a->image || a->image != b->image ||
        a->base_layer || b->base_layer != 1 || ex->color[2].format != VK_FORMAT_R8G8B8A8_UNORM)
        return;
    uint64_t frame = __atomic_load_n(&gfx_counters.frames, __ATOMIC_RELAXED);
    if (frame != seen_frame) seen_frame = frame, nseen = 0;   // a frame without the late stage left its lights
    const p_bind_buf *u = &ex->ubo[1][1];
    if (!u->addr || u->size < sizeof seen[0].r || nseen == MAX_SEEN || !mem_guest_readable(u->addr, sizeof seen[0].r)) return;
    Seen *s = &seen[nseen];
    memcpy(s->r, (const void *)(uintptr_t)u->addr, sizeof s->r);
    float reach = s->r[0][0], k = s->r[0][1] * reach * reach;
    if (!(reach > 0.05f && reach < 1000.0f && k > 0.5f && k < 2.0f)) return;
    for (int i = 0; i < 3; i++)
        if (!(s->r[3][i] >= 0 && s->r[3][i] < 1e6f) || !(fabsf(s->r[4][i]) < 1e5f) || !(fabsf(s->r[5][i]) < 1e5f)) return;
    for (int i = 0; i < nseen; i++)   // the same light drawn again (its reflections, its mask)
        if (seen[i].addr == u->addr) return;
    s->addr = u->addr;
    s->tex = cube_of(ex, fs);
    nseen++;
}

int vk_gamelights_draw(VkExec *ex, VkFxDraw *d) {
    if (!ex->chunked) look(ex, d->has_fs ? d->fs : NULL);   // chunks record out of order: their scan looks instead
    return 0;
}

void vk_gamelights_scan_draw(VkExec *ex, const GfxShader *fs) { look(ex, fs); }

static void to_view(const VkFrame *f, const float w[3], float v[3]) {
    for (int i = 0; i < 3; i++)
        v[i] = f->view[i * 4] * w[0] + f->view[i * 4 + 1] * w[1] + f->view[i * 4 + 2] * w[2] + f->view[i * 4 + 3];
}

static float dist3(const float a[3], const float b[3]) {
    float x = a[0] - b[0], y = a[1] - b[1], z = a[2] - b[2];
    return sqrtf(x * x + y * y + z * z);
}

// The light of the frame before that this one is, or a new one
static Track *track_of(const float pos[3]) {
    Track *best = NULL;
    float d = SAME_M;
    for (int i = 0; i < ntrack; i++) {
        float e = dist3(track[i].pos, pos);
        if (!track[i].on && e < d) d = e, best = &track[i];
    }
    if (best || ntrack == MAX_TRACK) return best;
    best = &track[ntrack++];
    memset(best, 0, sizeof *best);
    return best;
}

int vk_gamelights_plan(const VkFrame *f) {
    static uint64_t last;
    uint64_t now = plat_now_ns();
    float dt = fminf((float)(now - last) * 1e-9f, 0.1f);
    int cut = now - last > 1000000000ull;   // the first frame after a pause or a load: no fade
    last = now;
    for (int i = 0; i < ntrack; i++) track[i].on = 0;
    int n = 0;
    for (int i = 0; i < nseen; i++) {
        const Seen *s = &seen[i];
        float v[3];
        to_view(f, s->r[4], v);
        if (dist3(v, s->r[5]) > 0.05f + 0.01f * dist3(s->r[4], f->cam_world)) continue;   // another kind of block
        if (s->r[3][0] + s->r[3][1] + s->r[3][2] <= 0) continue;
        n++;
        Track *t = track_of(s->r[4]);
        if (!t) continue;
        t->on = 1, t->reach = 1.0f / sqrtf(s->r[0][1]), t->size = s->r[3][3], t->tex = s->tex;
        memcpy(t->pos, s->r[4], sizeof t->pos), memcpy(t->col, s->r[3], sizeof t->col);
        t->wall[0] = s->r[0][3], t->wall[1] = s->r[0][2], t->wall[2] = s->r[5][3], t->wall[3] = s->r[6][3];
    }
    nseen = 0;

    // The distance of the first light left out, by insertion into the CHOSEN + 1 nearest
    float near[CHOSEN + 1];
    int m = 0;
    for (int i = 0; i < ntrack; i++) {
        if (!track[i].on) continue;
        float d = dist3(track[i].pos, f->cam_world);
        int k = m < CHOSEN + 1 ? m++ : CHOSEN + 1;
        if (k == CHOSEN + 1 && d >= near[CHOSEN]) continue;
        if (k == CHOSEN + 1) k = CHOSEN;
        for (; k > 0 && near[k - 1] > d; k--) near[k] = near[k - 1];
        near[k] = d;
    }
    float edge = m == CHOSEN + 1 ? near[CHOSEN] : 1e9f;

    VkGameLights *g = &ring[ring_at = (ring_at + 1) % GL_RING];
    g->n = 0, g->seen = n;
    for (int i = 0; i < ntrack; i++) {
        Track *t = &track[i];
        float d = dist3(t->pos, f->cam_world);
        float to = t->on ? fminf(fmaxf((edge - d) / (0.15f * edge + 0.5f), 0.0f), 1.0f) : 0.0f;
        t->w = cut ? to : t->w + fminf(fmaxf(to - t->w, -dt / FADE_S), dt / FADE_S);
        if (t->w <= 0 && !t->on) {
            track[i--] = track[--ntrack];
            continue;
        }
        if (t->w <= 0 || g->n == VK_GAMELIGHTS_MAX) continue;
        VkGameLight *o = &g->l[g->n++];
        to_view(f, t->pos, o->pos);
        o->reach = t->reach, o->size = t->size, o->fade = t->w, o->tex = t->tex;
        memcpy(o->col, t->col, sizeof o->col), memcpy(o->wall, t->wall, sizeof o->wall);
    }
    return g->n ? ring_at + 1 : 0;
}

const VkGameLights *vk_gamelights_get(int plan) { return plan > 0 ? &ring[plan - 1] : NULL; }
