// Small deflate (RFC 1951) and CRC-32 for the files the runtime writes itself: the flight recorder's PNG thumbnails
// (flight.c) and the problem report's zip (report_pack.c). One fixed-Huffman block with greedy matches: about half the
// size of stored data for text and screenshots, at a few tens of MB per second, with no library.
#pragma once
#include <stddef.h>
#include <stdint.h>

#define DEFLATE_FIXED_HBITS 15
#define DEFLATE_FIXED_HEAD_BYTES (sizeof(int32_t) << DEFLATE_FIXED_HBITS)   // the match table a caller lends
#define DEFLATE_FIXED_BOUND(n) ((n) * 9 / 8 + 64)                          // worst case output of n input bytes

// A raw deflate stream of src[0..n) into out (DEFLATE_FIXED_BOUND(n) bytes); head is DEFLATE_FIXED_HEAD_BYTES of scratch.
// Returns the length written.
size_t deflate_fixed(const uint8_t *src, size_t n, uint8_t *out, int32_t *head);
// The same as a zlib stream (RFC 1950 header and Adler-32), as PNG's IDAT wants it.
size_t zlib_fixed(const uint8_t *src, size_t n, uint8_t *out, int32_t *head);
// CRC-32 (zip, PNG) of p[0..n) continued from crc; start with 0.
uint32_t crc32_update(uint32_t crc, const void *p, size_t n);
