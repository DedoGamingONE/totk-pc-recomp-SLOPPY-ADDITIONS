// The material layer: what a surface is made of, per pixel, for the shading that replaces the game's (cel_off.frag)
// and for our own passes (reflections).
//
// The game's G-buffer tells little about a surface: a material type per draw (cloth, metals, hair, skin, eyes) and a
// smoothness channel that on characters carries painted highlight strokes. The layer adds a mark of our own: one byte
// per pixel in blue of the object-class target (G-buffer slot 0), a channel the game leaves 0. A G-buffer draw one of
// whose material textures is on the layer's list is recorded with a copy of its fragment shader that also writes the
// list's mark for that texture (vk_matlayer_draw, a row of vk_fx_hooks): the draw itself leaves the mark, on exactly
// the pixels it shades, without redrawing the geometry.
//
// The mark: 0 nothing known (the shading does what it did without the layer). Else bits 5..7 name the kind and bits
// 0..4 the gloss, 1 (matt) to 31 (mirror); gloss 0 leaves the gloss to the kind.
//
// A material map gives the mark per texel instead: material-maps/<texture name>.tga (or <16-digit id>.tga) beside
// totk.ini, uncompressed 24- or 32-bit, laid out like the texture it belongs to (any size). Red is the kind times 255/7,
// green the gloss times 255/31, alpha 0 where the list's mark (or none) stands instead. The marking copy then also
// samples the map where the shader samples that texture, at the same coordinates and with the same sampler.
//
// A texture is named by its content id (VkTexImage.content_id, vk_texture.c content_id_of), which is the same in
// every run.
#pragma once
#include <stdint.h>
#include <vulkan/vulkan.h>

enum {
    VK_MATL_KIND_KEEP = 0,   // the kind the game's G-buffer tells; the mark sets the gloss alone
    VK_MATL_KIND_CLOTH = 1,
    VK_MATL_KIND_LEATHER = 2,
    VK_MATL_KIND_SILK = 3,
    VK_MATL_KIND_METAL = 4,
    VK_MATL_KIND_FUR = 5,    // fur and velvet: a soft sheen toward the edges
    VK_MATL_KIND_SKIN = 6,
    VK_MATL_KIND_THIN_SKIN = 7, // skin thin enough for light to pass (ears, nose wings, fingers): skin that glows red
                                // where the sun is behind it
};
#define VK_MATL_MARK(kind, gloss) ((uint8_t)((kind) << 5 | ((gloss) & 31)))

typedef struct GfxShader GfxShader;
typedef struct VkExec VkExec;
typedef struct VkFxDraw VkFxDraw;

// 1 while the list holds a texture: the G-buffer draws are checked against it.
int vk_matlayer_on(void);
// The draw hook (vk_pass.c vk_fx_hooks): swaps the fragment shader of a listed G-buffer draw for its marking copy.
int vk_matlayer_draw(VkExec *ex, VkFxDraw *d);
void vk_matlayer_scan_draw(VkExec *ex, const GfxShader *fs);
// The mark of the texture with this content id; 0 when it is not on the list.
uint8_t vk_matlayer_mark(uint64_t content_id);
// 1 + the index of the texture's material map, 0 none.
uint8_t vk_matlayer_map(uint64_t content_id);

// Texture handles whose id (low 20 bits) is at least VK_MATL_OWN_ID name material map id - VK_MATL_OWN_ID, not a slot
// of the game's texture pool (vk_exec_draw.c tex_info_full). The map is created and uploaded on its first use.
enum { VK_MATL_OWN_ID = 0xfff00, VK_MATL_MAPS = 128 };
// The view and image of own id; 0 when it has none (not loaded, or failed).
int vk_matlayer_own_view(int id, VkImageView *view, VkImage *image);
