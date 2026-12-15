// Baseline JPEG encoder (runtime/jpeg_enc.c) for the problem recorder's video frames and the problem report's
// screenshot: 8-bit YCbCr, 4:2:0, the example tables of ITU-T T.81 Annex K. Written for this project from the standard.
#pragma once
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// Encodes w x h pixels of RGBA bytes (stride bytes per row; alpha ignored) at quality 1..100 (the IJG scale of the
// Annex K tables). *out is malloc'd and the caller frees it. Returns the byte count, 0 on failure.
size_t jpeg_encode_rgba(const uint8_t *rgba, int w, int h, size_t stride, int quality, uint8_t **out);

#ifdef __cplusplus
}
#endif
