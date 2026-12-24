// OKLCh, the polar form of Björn Ottosson's OKLab: lightness 0..1, chroma, hue in degrees. Equal steps look equally
// large, so a hue change keeps the brightness, which HSV does not. Constants from bottosson.github.io/posts/oklab.
#pragma once
#include <math.h>
#include <stdint.h>

typedef struct { float l, c, h; } Oklch;

static inline float oklch_encode_(float v) { return v <= 0.0031308f ? 12.92f * v : 1.055f * powf(v, 1 / 2.4f) - 0.055f; }
static inline float oklch_decode_(float v) { return v <= 0.04045f ? v / 12.92f : powf((v + 0.055f) / 1.055f, 2.4f); }

// Linear sRGB of a colour; 1 when it is inside the sRGB gamut. The slack covers the slight dent in the gamut's edge at
// pure blue, where the search in oklch_max_chroma would stop early.
static inline int oklch_linear(Oklch v, float rgb[3]) {
    float a = v.c * cosf(v.h * 0.017453293f), b = v.c * sinf(v.h * 0.017453293f);
    float l = v.l + 0.3963377774f * a + 0.2158037573f * b;
    float m = v.l - 0.1055613458f * a - 0.0638541728f * b;
    float s = v.l - 0.0894841775f * a - 1.2914855480f * b;
    l = l * l * l, m = m * m * m, s = s * s * s;
    rgb[0] = 4.0767416621f * l - 3.3077115913f * m + 0.2309699292f * s;
    rgb[1] = -1.2684380046f * l + 2.6097574011f * m - 0.3413193965f * s;
    rgb[2] = -0.0041960863f * l - 0.7034186147f * m + 1.7076147010f * s;
    for (int i = 0; i < 3; i++) if (!(rgb[i] >= -0.001f && rgb[i] <= 1.001f)) return 0;
    return 1;
}

static inline uint32_t oklch_to_rgb(Oklch v) {   // 0xRRGGBB, clipped
    float f[3];
    uint32_t out = 0;
    oklch_linear(v, f);
    for (int i = 0; i < 3; i++) {
        float e = oklch_encode_(f[i] < 0 ? 0 : f[i] > 1 ? 1 : f[i]);
        out = out << 8 | (uint32_t)(e * 255 + 0.5f);
    }
    return out;
}

static inline Oklch oklch_from_rgb(uint32_t rgb) {
    float r = oklch_decode_((float)(rgb >> 16 & 255) / 255), g = oklch_decode_((float)(rgb >> 8 & 255) / 255),
          b = oklch_decode_((float)(rgb & 255) / 255);
    float l = cbrtf(0.4122214708f * r + 0.5363325363f * g + 0.0514459929f * b);
    float m = cbrtf(0.2119034982f * r + 0.6806995451f * g + 0.1073969566f * b);
    float s = cbrtf(0.0883024619f * r + 0.2817188376f * g + 0.6299787005f * b);
    float x = 1.9779984951f * l - 2.4285922050f * m + 0.4505937099f * s;
    float y = 0.0259040371f * l + 0.7827717662f * m - 0.8086757660f * s;
    Oklch v = {0.2104542553f * l + 0.7936177850f * m - 0.0040720468f * s, sqrtf(x * x + y * y), 0};
    if (v.c < 0.0005f) v.c = 0;   // a grey has no hue
    else if ((v.h = atan2f(y, x) * 57.29577951f) < 0) v.h += 360;
    return v;
}

// The strongest chroma sRGB can show at this lightness and hue.
static inline float oklch_max_chroma(float l, float h) {
    float lo = 0, hi = 0.4f, rgb[3];
    for (int i = 0; i < 14; i++) {
        float mid = (lo + hi) / 2;
        Oklch v = {l, mid, h};
        if (oklch_linear(v, rgb)) lo = mid;
        else hi = mid;
    }
    return lo;
}
