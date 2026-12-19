// A small inflate for blueprint_txt.c (blueprint_inflate.h), written for this port from RFC 1951 and RFC 1952. It is
// built for a few kilobytes of input, not for speed: canonical Huffman codes are decoded one bit at a time against the
// count table, which is plenty for a 6688-byte blob. Every read is bounded by the input, every write by the output.
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "blueprint_inflate.h"

typedef struct {
    const uint8_t *in;
    size_t n, pos;
    uint32_t bitbuf;
    int bitcnt;
    uint8_t *out;
    size_t cap, len;
    int err;   // 1 damaged, 2 too large
} Inf;

static int bits(Inf *s, int need) {
    uint32_t v = s->bitbuf;
    while (s->bitcnt < need) {
        if (s->pos >= s->n) {
            s->err = 1;
            return 0;
        }
        v |= (uint32_t)s->in[s->pos++] << s->bitcnt;
        s->bitcnt += 8;
    }
    s->bitbuf = v >> need;
    s->bitcnt -= need;
    return (int)(v & ((1u << need) - 1u));
}

typedef struct {
    short count[16];    // codes of each length
    short symbol[288];  // symbols in canonical order
} Huff;

// Builds h from lengths[0..n). 0 for an over-subscribed set of lengths; an incomplete set is allowed (RFC 1951 lets a
// distance code have a single code) and a code that is not in it reads as damaged.
static int build(Huff *h, const uint8_t *lengths, int n) {
    short offs[16];
    memset(h->count, 0, sizeof h->count);
    for (int i = 0; i < n; i++) h->count[lengths[i]]++;
    if (h->count[0] == n) return 1;
    int left = 1;
    for (int len = 1; len < 16; len++) {
        left <<= 1;
        left -= h->count[len];
        if (left < 0) return 0;
    }
    offs[1] = 0;
    for (int len = 1; len < 15; len++) offs[len + 1] = (short)(offs[len] + h->count[len]);
    for (int i = 0; i < n; i++)
        if (lengths[i]) h->symbol[offs[lengths[i]]++] = (short)i;
    return 1;
}

static int decode(Inf *s, const Huff *h) {
    int code = 0, first = 0, index = 0;
    for (int len = 1; len < 16; len++) {
        code |= bits(s, 1);
        if (s->err) return -1;
        int count = h->count[len];
        if (code - count < first) return h->symbol[index + (code - first)];
        index += count;
        first += count;
        first <<= 1;
        code <<= 1;
    }
    s->err = 1;
    return -1;
}

static const short kLenBase[29] = {3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31,
                                   35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258};
static const short kLenExtra[29] = {0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
static const short kDistBase[30] = {1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193,
                                    257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577};
static const short kDistExtra[30] = {0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6,
                                     7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13};

static int put(Inf *s, uint8_t b) {
    if (s->len >= s->cap) {
        s->err = 2;
        return 0;
    }
    s->out[s->len++] = b;
    return 1;
}

static int codes(Inf *s, const Huff *lit, const Huff *dist) {
    for (;;) {
        int sym = decode(s, lit);
        if (sym < 0) return 0;
        if (sym < 256) {
            if (!put(s, (uint8_t)sym)) return 0;
        } else if (sym == 256) {
            return 1;
        } else {
            sym -= 257;
            if (sym >= 29) {
                s->err = 1;
                return 0;
            }
            int len = kLenBase[sym] + bits(s, kLenExtra[sym]);
            int ds = decode(s, dist);
            if (ds < 0 || ds >= 30) {
                s->err = 1;
                return 0;
            }
            size_t d = (size_t)kDistBase[ds] + (size_t)bits(s, kDistExtra[ds]);
            if (s->err) return 0;
            if (d > s->len) {
                s->err = 1;
                return 0;
            }
            for (int i = 0; i < len; i++)
                if (!put(s, s->out[s->len - d])) return 0;
        }
    }
}

static int stored(Inf *s) {
    s->bitbuf = 0;
    s->bitcnt = 0;
    if (s->pos + 4 > s->n) {
        s->err = 1;
        return 0;
    }
    unsigned len = s->in[s->pos] | s->in[s->pos + 1] << 8;
    unsigned nlen = s->in[s->pos + 2] | s->in[s->pos + 3] << 8;
    s->pos += 4;
    if (len != (~nlen & 0xffffu) || s->pos + len > s->n) {
        s->err = 1;
        return 0;
    }
    for (unsigned i = 0; i < len; i++)
        if (!put(s, s->in[s->pos + i])) return 0;
    s->pos += len;
    return 1;
}

static int fixed(Inf *s) {
    static Huff lit, dist;
    static int ready;
    if (!ready) {
        uint8_t l[288];
        int i = 0;
        for (; i < 144; i++) l[i] = 8;
        for (; i < 256; i++) l[i] = 9;
        for (; i < 280; i++) l[i] = 7;
        for (; i < 288; i++) l[i] = 8;
        build(&lit, l, 288);
        for (i = 0; i < 30; i++) l[i] = 5;
        build(&dist, l, 30);
        ready = 1;
    }
    return codes(s, &lit, &dist);
}

static int dynamic(Inf *s) {
    static const uint8_t order[19] = {16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15};
    uint8_t lengths[320];
    int nlen = bits(s, 5) + 257, ndist = bits(s, 5) + 1, ncode = bits(s, 4) + 4;
    if (s->err || nlen > 286 || ndist > 30) {
        s->err = 1;
        return 0;
    }
    memset(lengths, 0, sizeof lengths);
    for (int i = 0; i < ncode; i++) lengths[order[i]] = (uint8_t)bits(s, 3);
    Huff lencode, lit, dist;
    if (s->err || !build(&lencode, lengths, 19)) {
        s->err = 1;
        return 0;
    }
    int idx = 0;
    while (idx < nlen + ndist) {
        int sym = decode(s, &lencode);
        if (sym < 0) return 0;
        if (sym < 16) {
            lengths[idx++] = (uint8_t)sym;
            continue;
        }
        uint8_t v = 0;
        int rep;
        if (sym == 16) {
            if (idx == 0) {
                s->err = 1;
                return 0;
            }
            v = lengths[idx - 1];
            rep = 3 + bits(s, 2);
        } else if (sym == 17) {
            rep = 3 + bits(s, 3);
        } else {
            rep = 11 + bits(s, 7);
        }
        if (s->err || idx + rep > nlen + ndist) {
            s->err = 1;
            return 0;
        }
        while (rep--) lengths[idx++] = v;
    }
    if (lengths[256] == 0 || !build(&lit, lengths, nlen) || !build(&dist, lengths + nlen, ndist)) {
        s->err = 1;
        return 0;
    }
    return codes(s, &lit, &dist);
}

static int inflate_raw(Inf *s) {
    int last;
    do {
        last = bits(s, 1);
        int type = bits(s, 2);
        if (s->err) return 0;
        int ok = type == 0 ? stored(s) : type == 1 ? fixed(s) : type == 2 ? dynamic(s) : (s->err = 1, 0);
        if (!ok) return 0;
    } while (!last);
    return 1;
}

uint32_t bpi_crc32(const uint8_t *p, size_t n) {
    static uint32_t table[256];
    static int ready;
    if (!ready) {
        for (uint32_t i = 0; i < 256; i++) {
            uint32_t c = i;
            for (int k = 0; k < 8; k++) c = c & 1 ? 0xEDB88320u ^ (c >> 1) : c >> 1;
            table[i] = c;
        }
        ready = 1;
    }
    uint32_t c = 0xFFFFFFFFu;
    for (size_t i = 0; i < n; i++) c = table[(c ^ p[i]) & 0xff] ^ (c >> 8);
    return c ^ 0xFFFFFFFFu;
}

enum BpiResult bpi_gunzip(const uint8_t *in, size_t n, uint8_t *out, size_t cap, size_t *out_size) {
    if (!in || !out) return BPI_DAMAGED;
    Inf s;
    memset(&s, 0, sizeof s);
    s.out = out;
    s.cap = cap;
    int gzip = n >= 18 && in[0] == 0x1f && in[1] == 0x8b;
    size_t start = 0;
    if (gzip) {
        if (in[2] != 8) return BPI_DAMAGED;   // deflate is the only method
        uint8_t flg = in[3];
        size_t p = 10;
        if (flg & 4) {   // FEXTRA
            if (p + 2 > n) return BPI_DAMAGED;
            p += 2 + (size_t)(in[p] | in[p + 1] << 8);
        }
        if (flg & 8)
            while (p < n && in[p++]) {}   // FNAME
        if (flg & 16)
            while (p < n && in[p++]) {}   // FCOMMENT
        if (flg & 2) p += 2;              // FHCRC
        if (p + 8 > n) return BPI_DAMAGED;
        start = p;
        s.in = in + start;
        s.n = n - start - 8;   // the trailer is not part of the deflate stream
    } else {
        s.in = in;
        s.n = n;
    }
    if (!inflate_raw(&s)) return s.err == 2 ? BPI_TOO_LARGE : BPI_DAMAGED;
    if (gzip) {
        const uint8_t *t = in + n - 8;
        uint32_t crc = (uint32_t)t[0] | (uint32_t)t[1] << 8 | (uint32_t)t[2] << 16 | (uint32_t)t[3] << 24;
        uint32_t isize = (uint32_t)t[4] | (uint32_t)t[5] << 8 | (uint32_t)t[6] << 16 | (uint32_t)t[7] << 24;
        if (crc != bpi_crc32(out, s.len) || isize != (uint32_t)s.len) return BPI_BAD_CHECK;
    }
    *out_size = s.len;
    return BPI_OK;
}
