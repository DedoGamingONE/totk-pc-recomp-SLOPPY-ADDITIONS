// The game's own lamps as data: where each light the game draws stands, how far it reaches and what colour it has. See
// vk_gamelights.c.
#pragma once

#include <stdint.h>

typedef struct VkExec VkExec;
typedef struct VkFrame VkFrame;
typedef struct VkFxDraw VkFxDraw;
typedef struct GfxShader GfxShader;

enum { VK_GAMELIGHTS_MAX = 16 };   // lights a frame hands out, those that are fading out included

typedef struct VkGameLight {
    float pos[3], reach;     // view space (m); no light past the reach (m)
    float col[3], size;      // the game's colour times its strength; the distance (m) the light stops growing at
    float fade;              // 0..1: comes and goes with the choice of the nearest
    float wall[4];           // the game's distance cube (tex >= 0): strength of the shadow, metres a cube value of 1
                             // stands for, bias (m), width of the soft edge (m)
    int tex;                 // the texture slot of that cube, -1: the light has none
} VkGameLight;

typedef struct VkGameLights {
    int n, seen;             // lights in l; lights the game drew this frame
    VkGameLight l[VK_GAMELIGHTS_MAX];
} VkGameLights;

// The rows of vk_pass.c vk_fx_hooks: every draw of the replay (draw) or of a chunked replay's scan (scan_draw).
int  vk_gamelights_draw(VkExec *ex, VkFxDraw *d);
void vk_gamelights_scan_draw(VkExec *ex, const GfxShader *fs);
// Once a frame, on the thread that plans (vk_scene.c vk_scene_plan): chooses the nearest of the lights seen since the
// last call and gives them out in the camera of f. The number is for vk_gamelights_get; 0: no lights.
int  vk_gamelights_plan(const VkFrame *f);
// What a plan chose. Good for the frames in flight (GL_RING plans).
const VkGameLights *vk_gamelights_get(int plan);
