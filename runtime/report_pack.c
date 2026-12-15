// MJPEG AVI and zip writers (report_pack.h). The AVI is the classic RIFF layout: hdrl (avih, one video strl with an
// MJPG strh and a BITMAPINFOHEADER), movi with one '00dc' chunk per frame, idx1 marking every frame a key frame. The zip
// is version 2.0 with stored or deflated entries (deflate_fixed.c), names in UTF-8.
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "deflate_fixed.h"
#include "report_pack.h"

typedef struct { uint8_t *p; size_t n, cap; int fail; } Buf;

static void b_need(Buf *b, size_t more) {
    if (b->fail || b->n + more <= b->cap) return;
    size_t cap = b->cap ? b->cap : 65536;
    while (cap < b->n + more) cap *= 2;
    uint8_t *p = realloc(b->p, cap);
    if (!p) { b->fail = 1; return; }
    b->p = p, b->cap = cap;
}
static void b_put(Buf *b, const void *d, size_t n) {
    b_need(b, n);
    if (b->fail) return;
    memcpy(b->p + b->n, d, n);
    b->n += n;
}
static void b_u16(Buf *b, uint32_t v) { uint8_t t[2] = {(uint8_t)v, (uint8_t)(v >> 8)}; b_put(b, t, 2); }
static void b_u32(Buf *b, uint32_t v) {
    uint8_t t[4] = {(uint8_t)v, (uint8_t)(v >> 8), (uint8_t)(v >> 16), (uint8_t)(v >> 24)};
    b_put(b, t, 4);
}
static void b_cc(Buf *b, const char *fourcc) { b_put(b, fourcc, 4); }
static void b_set32(Buf *b, size_t at, uint32_t v) {
    if (b->fail) return;
    b->p[at] = (uint8_t)v, b->p[at + 1] = (uint8_t)(v >> 8), b->p[at + 2] = (uint8_t)(v >> 16), b->p[at + 3] = (uint8_t)(v >> 24);
}
static size_t b_open(Buf *b, const char *list, const char *type) {   // "RIFF"/"LIST" <size> <type>; returns the size field
    b_cc(b, list);
    size_t at = b->n;
    b_u32(b, 0);
    b_cc(b, type);
    return at;
}
static void b_close(Buf *b, size_t at) { b_set32(b, at, (uint32_t)(b->n - at - 4)); }

uint8_t *pack_avi_mjpeg(const PackBlob *f, int n, int w, int h, uint32_t usec, size_t *out_n) {
    *out_n = 0;
    if (n <= 0 || w <= 0 || h <= 0) return NULL;
    uint32_t biggest = 0;
    uint64_t total = 0;
    for (int i = 0; i < n; i++) {
        if (f[i].n > biggest) biggest = (uint32_t)f[i].n;
        total += f[i].n;
    }
    if (!usec) usec = 66667;
    Buf b = {0};
    size_t riff = b_open(&b, "RIFF", "AVI ");
    size_t hdrl = b_open(&b, "LIST", "hdrl");
    b_cc(&b, "avih");
    b_u32(&b, 56);
    b_u32(&b, usec);
    b_u32(&b, (uint32_t)(total * 1000000ull / ((uint64_t)usec * (uint64_t)n) + 1));   // bytes per second
    b_u32(&b, 0);
    b_u32(&b, 0x10);   // AVIF_HASINDEX
    b_u32(&b, (uint32_t)n);
    b_u32(&b, 0);
    b_u32(&b, 1);
    b_u32(&b, biggest);
    b_u32(&b, (uint32_t)w);
    b_u32(&b, (uint32_t)h);
    for (int i = 0; i < 4; i++) b_u32(&b, 0);
    size_t strl = b_open(&b, "LIST", "strl");
    b_cc(&b, "strh");
    b_u32(&b, 56);
    b_cc(&b, "vids");
    b_cc(&b, "MJPG");
    b_u32(&b, 0);
    b_u16(&b, 0), b_u16(&b, 0);
    b_u32(&b, 0);
    b_u32(&b, usec);      // dwScale / dwRate = seconds per frame
    b_u32(&b, 1000000);
    b_u32(&b, 0);
    b_u32(&b, (uint32_t)n);
    b_u32(&b, biggest);
    b_u32(&b, 0xFFFFFFFFu);
    b_u32(&b, 0);
    b_u16(&b, 0), b_u16(&b, 0), b_u16(&b, (uint32_t)w), b_u16(&b, (uint32_t)h);
    b_cc(&b, "strf");
    b_u32(&b, 40);
    b_u32(&b, 40);
    b_u32(&b, (uint32_t)w);
    b_u32(&b, (uint32_t)h);
    b_u16(&b, 1);
    b_u16(&b, 24);
    b_cc(&b, "MJPG");
    b_u32(&b, (uint32_t)w * (uint32_t)h * 3);
    for (int i = 0; i < 4; i++) b_u32(&b, 0);
    b_close(&b, strl);
    b_close(&b, hdrl);
    size_t movi = b_open(&b, "LIST", "movi");
    size_t movi_cc = movi + 4;   // idx1 offsets count from the 'movi' fourcc
    size_t *at = malloc(sizeof *at * (size_t)n);
    if (!at) b.fail = 1;
    for (int i = 0; i < n && !b.fail; i++) {
        at[i] = b.n - movi_cc;
        b_cc(&b, "00dc");
        b_u32(&b, (uint32_t)f[i].n);
        b_put(&b, f[i].data, f[i].n);
        if (f[i].n & 1) b_put(&b, "", 1);
    }
    b_close(&b, movi);
    b_cc(&b, "idx1");
    b_u32(&b, (uint32_t)(16 * n));
    for (int i = 0; i < n && !b.fail; i++) {
        b_cc(&b, "00dc");
        b_u32(&b, 0x10);   // AVIIF_KEYFRAME
        b_u32(&b, (uint32_t)at[i]);
        b_u32(&b, (uint32_t)f[i].n);
    }
    free(at);
    b_close(&b, riff);
    if (b.fail) {
        free(b.p);
        return NULL;
    }
    *out_n = b.n;
    return b.p;
}

uint8_t *pack_zip(const PackEntry *e, int n, const struct tm *t, size_t *out_n) {
    *out_n = 0;
    uint32_t dos_time = (uint32_t)(t->tm_hour << 11 | t->tm_min << 5 | t->tm_sec / 2);
    uint32_t dos_date = (uint32_t)((t->tm_year > 80 ? t->tm_year - 80 : 0) << 9 | (t->tm_mon + 1) << 5 | t->tm_mday);
    Buf b = {0}, cd = {0};
    int32_t *head = malloc(DEFLATE_FIXED_HEAD_BYTES);
    if (!head) return NULL;
    for (int i = 0; i < n && !b.fail && !cd.fail; i++) {
        uint32_t crc = crc32_update(0, e[i].data, e[i].n);
        uint8_t *z = NULL;
        size_t zn = 0;
        if (e[i].compress && e[i].n > 64 && (z = malloc(DEFLATE_FIXED_BOUND(e[i].n)))) {
            zn = deflate_fixed(e[i].data, e[i].n, z, head);
            if (zn >= e[i].n) free(z), z = NULL;
        }
        uint32_t method = z ? 8 : 0;
        size_t csize = z ? zn : e[i].n, name_n = strlen(e[i].name), local = b.n;
        b_u32(&b, 0x04034b50);
        b_u16(&b, 20);
        b_u16(&b, 0x0800);   // UTF-8 names
        b_u16(&b, method);
        b_u16(&b, dos_time);
        b_u16(&b, dos_date);
        b_u32(&b, crc);
        b_u32(&b, (uint32_t)csize);
        b_u32(&b, (uint32_t)e[i].n);
        b_u16(&b, (uint32_t)name_n);
        b_u16(&b, 0);
        b_put(&b, e[i].name, name_n);
        b_put(&b, z ? z : e[i].data, csize);
        free(z);
        b_u32(&cd, 0x02014b50);
        b_u16(&cd, 20);
        b_u16(&cd, 20);
        b_u16(&cd, 0x0800);
        b_u16(&cd, method);
        b_u16(&cd, dos_time);
        b_u16(&cd, dos_date);
        b_u32(&cd, crc);
        b_u32(&cd, (uint32_t)csize);
        b_u32(&cd, (uint32_t)e[i].n);
        b_u16(&cd, (uint32_t)name_n);
        b_u16(&cd, 0), b_u16(&cd, 0), b_u16(&cd, 0), b_u16(&cd, 0);
        b_u32(&cd, 0);
        b_u32(&cd, (uint32_t)local);
        b_put(&cd, e[i].name, name_n);
    }
    free(head);
    size_t cd_at = b.n;
    if (!cd.fail) b_put(&b, cd.p, cd.n);
    b_u32(&b, 0x06054b50);
    b_u16(&b, 0), b_u16(&b, 0);
    b_u16(&b, (uint32_t)n), b_u16(&b, (uint32_t)n);
    b_u32(&b, (uint32_t)cd.n);
    b_u32(&b, (uint32_t)cd_at);
    b_u16(&b, 0);
    int fail = b.fail || cd.fail;
    free(cd.p);
    if (fail) {
        free(b.p);
        return NULL;
    }
    *out_n = b.n;
    return b.p;
}
