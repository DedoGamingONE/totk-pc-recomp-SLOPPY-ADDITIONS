// Smaller copies of TexToGo textures (texpack_scale.h).
//
// A .txtg file (version 0x11) is a 0x50-byte header, a table and the mips' zstd frames:
//   0x00 u16 header size (0x50), 0x02 u16 version (0x11), 0x04 "6PK0",
//   0x08 u16 width, 0x0A u16 height, 0x0C u16 layers, 0x0E u8 mip count (the other header bytes are kept as they are),
//   0x50 one u32 per surface: layer in bits 0-15, mip in bits 16-23, a flag byte above,
//   then one (i32 frame size, u32 flags) pair per surface, then the frames in table order.
// The surfaces run mip by mip, every layer of mip 0 first. Each frame holds one surface in the Tegra block-linear
// layout. Behaviour read from TKVSC's TxtgSharp (TxtgFile.FromBytes, TxtgSwizzle.Geometry; AGPL, no code taken).
//
// Mip k of the copy is mip k + drop of the pack, so its frame can be copied unchanged only if the game lays the
// surface out the same way for both. The layout's one input that changes is the block height, in GOBs of 8 block
// rows: the GPU takes one from the top mip's height and shrinks it to fit each smaller mip. With a smaller top mip
// the starting value can be smaller too, and then a mip that stays would be read with another layout. txtg_scale
// checks the block heights the texture's format may have and keeps a texture whose layout could change.
#include "texpack_scale.h"

#include <stdlib.h>
#include <string.h>

#define HEADER 0x50u

static unsigned rd16(const uint8_t *p) { return (unsigned)p[0] | (unsigned)p[1] << 8; }
static uint32_t rd32(const uint8_t *p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }
static void wr16(uint8_t *p, unsigned v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }
static void wr32(uint8_t *p, uint32_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24); }

// The first 16 bytes name a version 0x11 TexToGo file (they hold the size fields too).
static int header_ok(const uint8_t *in, size_t n) {
    return n >= 16 && rd16(in) == HEADER && rd16(in + 2) == 0x11 && !memcmp(in + 4, "6PK0", 4);
}

unsigned txtg_longest_side(const uint8_t *head, size_t n) {
    if (!header_ok(head, n)) return 0;
    unsigned w = rd16(head + 8), h = rd16(head + 10);
    return w > h ? w : h;
}

// The block height in GOBs the GPU picks for a top mip of rows block rows: thresholds on one and a half times the
// height (the Tegra X1 rule; rounding the height up to a power of two gives other answers for heights such as 42).
static unsigned gobs_top(unsigned rows) {
    unsigned r = rows + rows / 2;
    return r >= 128 ? 16 : r >= 64 ? 8 : r >= 32 ? 4 : r >= 16 ? 2 : 1;
}

// The block height in GOBs of a mip rows block rows high whose top mip is top_rows high: the top mip's value, shrunk
// to the smallest power of two that still covers the mip.
static unsigned gobs_mip(unsigned rows, unsigned top_rows) {
    unsigned need = (rows + 7) / 8, fit = 1;
    while (fit < need && fit < 16) fit <<= 1;
    unsigned top = gobs_top(top_rows);
    return fit < top ? fit : top;
}

static unsigned blocks(unsigned px, unsigned block) {
    unsigned b = (px + block - 1) / block;
    return b ? b : 1;
}

static unsigned mip_size(unsigned size, unsigned mip) {
    unsigned s = mip < 16 ? size >> mip : 0;
    return s ? s : 1;
}

// The pixel heights a texture's blocks may have, by the format code at header 0x3C (high byte: the family). BC
// formats have 4x4 blocks and the plain ones (RGBA8, RG8, R8) 1x1. ASTC (family 1) has its footprint in the header
// too, but some pack files' frame sizes do not match the footprint written there, so every ASTC height is tried.
static size_t footprint_heights(unsigned format, const unsigned **out) {
    static const unsigned bc[] = {4}, plain[] = {1}, astc[] = {4, 5, 6, 8, 10, 12},
                          any[] = {1, 4, 5, 6, 8, 10, 12};
    switch (format >> 8) {
    case 1: *out = astc; return sizeof astc / sizeof *astc;
    case 2: case 3: case 5: case 6: case 7: case 9: *out = bc; return 1;
    case 0xA: case 0xB: case 0xC: *out = plain; return 1;
    default: *out = any; return sizeof any / sizeof *any;
    }
}

// 1 when every mip from drop on has the same block height with the pack's top mip and with mip drop on top, for
// every block height the format may have.
static int layout_kept(unsigned format, unsigned height, unsigned mips, unsigned drop) {
    const unsigned *footprint;
    size_t heights = footprint_heights(format, &footprint);
    unsigned new_top = mip_size(height, drop);
    for (size_t f = 0; f < heights; f++) {
        unsigned b = footprint[f], old_rows = blocks(height, b), new_rows = blocks(new_top, b);
        for (unsigned m = drop; m < mips; m++) {
            unsigned rows = blocks(mip_size(height, m), b);
            if (gobs_mip(rows, old_rows) != gobs_mip(rows, new_rows)) return 0;
        }
    }
    return 1;
}

TxtgScaleResult txtg_scale(const uint8_t *in, size_t n, unsigned limit, uint8_t **out, size_t *out_n) {
    *out = NULL;
    *out_n = 0;
    if (n < HEADER || !header_ok(in, n)) return TXTG_MALFORMED;
    unsigned w = rd16(in + 8), h = rd16(in + 10), layers = rd16(in + 12), mips = in[14];
    if (!w || !h || !layers || !mips || mips > 16) return TXTG_MALFORMED;
    size_t count = (size_t)layers * mips, table = HEADER + count * 12;
    if (table > n) return TXTG_MALFORMED;
    const uint8_t *entries = in + HEADER, *sizes = in + HEADER + count * 4;
    // The table has to be in the order described above and its frames have to fill the file exactly.
    size_t total = table;
    for (size_t i = 0; i < count; i++) {
        uint32_t e = rd32(entries + i * 4);
        int32_t s = (int32_t)rd32(sizes + i * 8);
        if ((e & 0xFFFF) != i % layers || (e >> 16 & 0xFF) != i / layers || s <= 0 || (size_t)s > n - total)
            return TXTG_MALFORMED;
        total += (size_t)s;
    }
    if (total != n) return TXTG_MALFORMED;

    unsigned drop = 0;
    while (drop + 1 < mips && (mip_size(w, drop) > limit || mip_size(h, drop) > limit)) drop++;
    if (!drop) return TXTG_KEEP;
    if (!layout_kept(rd16(in + 0x3C), h, mips, drop)) return TXTG_UNSAFE;

    size_t skip = (size_t)layers * drop, kept = count - skip, skipped_bytes = 0;
    for (size_t i = 0; i < skip; i++) skipped_bytes += (size_t)(int32_t)rd32(sizes + i * 8);
    size_t frames = n - table - skipped_bytes, size = HEADER + kept * 12 + frames;
    uint8_t *o = malloc(size);
    if (!o) return TXTG_MALFORMED;
    memcpy(o, in, HEADER);
    wr16(o + 8, mip_size(w, drop));
    wr16(o + 10, mip_size(h, drop));
    o[14] = (uint8_t)(mips - drop);
    uint8_t *oe = o + HEADER, *os = o + HEADER + kept * 4;
    for (size_t i = 0; i < kept; i++) {
        uint32_t e = rd32(entries + (skip + i) * 4);
        wr32(oe + i * 4, (e & 0xFF00FFFFu) | ((e >> 16 & 0xFF) - drop) << 16);
        memcpy(os + i * 8, sizes + (skip + i) * 8, 8);
    }
    memcpy(o + HEADER + kept * 12, in + table + skipped_bytes, frames);
    *out = o;
    *out_n = size;
    return TXTG_SCALED;
}
