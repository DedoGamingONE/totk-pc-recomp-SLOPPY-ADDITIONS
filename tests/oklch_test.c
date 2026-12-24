// The name colour picker's colour maths (runtime/ui/oklch.h).
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include "ui/oklch.h"

static int near_rgb(uint32_t a, uint32_t b, int d) {
    for (int s = 0; s < 24; s += 8) if (abs((int)(a >> s & 255) - (int)(b >> s & 255)) > d) return 0;
    return 1;
}

int main(void) {
    for (uint32_t r = 0; r < 256; r += 15)
        for (uint32_t g = 0; g < 256; g += 15)
            for (uint32_t b = 0; b < 256; b += 15) {
                uint32_t c = r << 16 | g << 8 | b;
                Oklch v = oklch_from_rgb(c);
                assert(near_rgb(oklch_to_rgb(v), c, 1));
                assert(v.h >= 0 && v.h <= 360 && v.c <= oklch_max_chroma(v.l, v.h) + 0.004f);
            }
    Oklch red = oklch_from_rgb(0xff0000), white = oklch_from_rgb(0xffffff);   // published reference values
    assert(fabsf(red.l - 0.62796f) < 0.001f && fabsf(red.c - 0.25768f) < 0.001f && fabsf(red.h - 29.234f) < 0.1f);
    assert(fabsf(white.l - 1) < 0.001f && white.c == 0);
    float rgb[3];
    for (int h = 0; h < 360; h += 5)
        for (int l = 25; l < 100; l += 5) {
            Oklch v = {(float)l / 100, oklch_max_chroma((float)l / 100, (float)h), (float)h};
            assert(oklch_linear(v, rgb));
            Oklch back = oklch_from_rgb(oklch_to_rgb(v));   // every choice of the field keeps its lightness
            assert(fabsf(back.l - v.l) < 0.006f);
        }
    puts("OKLCh round trip, reference colours and gamut passed");
}
