// The pass layer between the replay and the effects added to TotK's frame.
//
// Recognition: what one of the game's render passes is, from its targets alone (formats, sizes, slots). Every effect
// asks these functions instead of keeping its own copy of the rules, so a fix to a rule reaches them all. What an
// effect remembers across passes (this frame's scene colour, its lighting target) stays the effect's own: the rules
// take it as an argument.
//
// Hooks: every effect that records work at a pass start or at a flush point (a dispatch, a copy, a clear), or that acts
// on one of the game's draws and then at the end of that draw's pass, is a row of vk_fx_hooks. The sequential replay (vk_fx_pass_begin, vk_fx_flush), the chunked replay's scan (vk_exec.c
// scan_fx) and the job runner (vk_exec.c run_job) walk that table, so a new effect is one row and its
// plan and exec functions, and the three paths stay in the same order.
#pragma once
#include <stdint.h>
#include "vk.h"

typedef struct VkExec VkExec;
typedef struct VkExecJob VkExecJob;
typedef struct VkExecTarget VkExecTarget;

// ---- Recognition

// The targets of a G-buffer pass of TotK: full size, mip 0, at least 640 wide, a D32F depth. Any of them may be
// missing; each caller decides which it needs (vk_scene.c wants six slots and either the linear depth or albedo and
// normal; vk_contact.c the linear depth and a storage-capable scene colour).
typedef struct VkPassGbuf {
    const VkExecTarget *scene;    // the first B10G11R11 target: the scene colour the lighting composites into
    const VkExecTarget *lin_depth;// the first R32F target: linear depth (eight-slot passes)
    const VkExecTarget *albedo;   // slot 1, RGBA8 sRGB
    const VkExecTarget *normal;   // slot 3, RGBA8: packed normal and smoothness
    const VkExecTarget *obj_id;   // slot 0, RGBA8: object class ids
} VkPassGbuf;

// 1 when the pass has the G-buffer's depth and size (g filled with the targets found); 0 with g cleared.
int vk_pass_gbuffer(const VkExec *ex, VkPassGbuf *g);
// The half-resolution lighting pass after the G-buffer: eight targets at half scene's size, the first RGBA8.
int vk_pass_is_lighting(const VkExec *ex, const VkExecTarget *scene);
// The lighting composite: scene as the first target, with a D16 depth of its size.
int vk_pass_is_composite(const VkExec *ex, const VkExecTarget *scene);
// A full-size R32F pass with no depth into a target of scene's size: the linearised depth after a six-slot G-buffer.
int vk_pass_is_linear_depth(const VkExec *ex, const VkExecTarget *scene);
// A shadow cascade: depth only, D16, square, at least 256.
int vk_pass_is_shadow_cascade(const VkExec *ex);
// The live sky cube: one target, a face of a six-layer 16..128 square B10G11R11 or RGBA16F image.
int vk_pass_is_sky_cube(const VkExec *ex);
// The game's enclosure cube: one 16x16 R16F target, a layer of a six-layer image.
int vk_pass_is_enclosure(const VkExec *ex);

// ---- Hooks

typedef struct VkFxHook {
    const char *name;
    // Optional. Replay order, on the replay thread or the scan: pass 1 at a pass start, 0 at a flush point. 1 with work
    // due (j). Asked again for the same point it gives the same answer.
    int (*plan)(const VkExec *ex, int pass, VkExecJob *j);
    void (*exec)(VkExec *ex, const VkExecJob *j);   // records the work j describes, outside a render pass
    // Optional. At each of the game's draws once its fragment shader is known, before its pipeline is chosen, on the
    // context that records the draw (vk_exec_draw.c): may end and begin the pass to change its targets. 1 asks for
    // pass_end when this draw's pass ends (VkExec.fx_end).
    int (*draw)(VkExec *ex, const GfxShader *fs);
    void (*pass_end)(VkExec *ex);   // after vkCmdEndRendering of a pass a draw asked it for (vk_exec_pass_end)
    void (*pass_prep)(VkExec *ex);    // optional: at every pass start of the replay before the plan, chunked or not
    void (*flush_prep)(VkExec *ex);   // optional: likewise at every flush point
    uint8_t at_flush;                 // asked at flush points too, not only at pass starts
    uint8_t revive;                   // run_job resolves j's targets from their texture records (vk_fx_revive)
} VkFxHook;

extern const VkFxHook vk_fx_hooks[];
// The rows a caller names: DLSS's also takes frame generation's HUD copy, which the scan plans at each draw
// (vk_dlaa_hud_plan) and its exec records.
enum { VK_FX_HOOK_CONTACT, VK_FX_HOOK_SCENE, VK_FX_HOOK_DLSS, VK_FX_HOOK_COLOR_GRADE };
extern const int vk_fx_nhooks;

// The sequential replay's calls: every hook in order at a pass start (vk_exec_pass_begin), the at_flush ones at a
// flush point (vk_exec_op_xfer, op_dispatch).
void vk_fx_pass_begin(VkExec *ex);
void vk_fx_flush(VkExec *ex);
// A draw's turn for the draw hooks (vk_exec_draw.c prepare_draw), and the pass_end of those that asked for it
// (vk_exec_pass_end). vk_fx_end_due: 1 while the given row waits for the end of the open pass.
void vk_fx_draw(VkExec *ex, const GfxShader *fs);
void vk_fx_pass_end(VkExec *ex);
int vk_fx_end_due(const VkExec *ex, int hook);
// A planned job's targets as of now: the scan resolved them without creating entries (vk_texture_revive), so the
// images come from the texture records. 0 when the scene colour or the depth has none: the job is dropped.
int vk_fx_revive(VkExecJob *j);
