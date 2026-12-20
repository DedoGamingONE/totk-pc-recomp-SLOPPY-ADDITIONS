// Decompressing the gzip stream inside a build site's ".txt" blueprint export (blueprint_txt.c). Our own small inflate
// (RFC 1951) with the gzip wrapper (RFC 1952) checked, so the port needs no zlib: the output never passes the caller's
// buffer, a stream that wants more room is refused, and the gzip trailer's CRC-32 and length must match.
#pragma once

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

enum BpiResult {
    BPI_OK = 0,
    BPI_DAMAGED,     // not a gzip/deflate stream, or one that breaks the format
    BPI_TOO_LARGE,   // the stream decompresses to more than the buffer holds
    BPI_BAD_CHECK,   // the gzip trailer's CRC-32 or length does not match what was decoded
};

// Inflates a gzip stream, or a bare deflate stream (no wrapper, so nothing to check against), into out (cap bytes).
enum BpiResult bpi_gunzip(const uint8_t *in, size_t n, uint8_t *out, size_t cap, size_t *out_size);
uint32_t bpi_crc32(const uint8_t *p, size_t n);

#ifdef __cplusplus
}
#endif
