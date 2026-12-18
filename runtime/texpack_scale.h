// Smaller copies of a texture pack's TexToGo textures (texpack_scale.c): a texture over a size limit loses its
// largest mip levels, so the next level down becomes its full size. No pixel is decoded or encoded again: each mip of
// a .txtg file is a zstd frame of its own, and the frames that stay are copied byte for byte.
#pragma once
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// The longest texture side the 1440p copy keeps (the menu's "Make a 1440p copy", texpacks.c).
#define TEXPACK_LIMIT_1440P 1440u

typedef enum {
    TXTG_SCALED = 1,      // *out holds the smaller file (malloc'd, the caller frees it)
    TXTG_KEEP = 0,        // already within the limit: use the file as it is
    TXTG_UNSAFE = -1,     // dropping its top mips could change how the game lays out the mips that stay: keep it
    TXTG_MALFORMED = -2,  // not a TexToGo file this code understands: keep it
} TxtgScaleResult;

// The .txtg file in (n bytes) with the mip levels removed whose longest side is over limit pixels. *out_n gets the
// new size. Reads nothing outside in.
TxtgScaleResult txtg_scale(const uint8_t *in, size_t n, unsigned limit, uint8_t **out, size_t *out_n);

// The longest side of the .txtg file's top mip from its first n bytes (16 are enough), 0 when they are not a TexToGo
// header: the cheap test before reading a whole file.
unsigned txtg_longest_side(const uint8_t *head, size_t n);

#ifdef __cplusplus
}
#endif
