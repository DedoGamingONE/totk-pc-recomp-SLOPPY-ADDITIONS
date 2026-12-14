#pragma once

#include <stdint.h>
#include <string.h>

// The balloon animation switches visibility on, so keep its panes and keyframes but give the two
// pictures zero area. Validate the entire little-endian BFLYT before changing either picture.
static int hide_balloon_hint(uint8_t *p, size_t n) {
    if (n < 20 || memcmp(p, "FLYT\xff\xfe", 6)) return 0;
    uint16_t header, count;
    uint32_t size;
    memcpy(&header, p + 6, 2);
    memcpy(&size, p + 12, 4);
    memcpy(&count, p + 16, 2);
    if (header != 20 || size != n) return 0;
    size_t off = header;
    static const char *const names[] = {"P_ChallengeMark_00", "P_ChallengeMarkSh_00"};
    uint8_t *dims[2] = {NULL, NULL};
    for (unsigned i = 0; i < count; i++) {
        if (n - off < 8) return 0;
        uint8_t *s = p + off;
        uint32_t len;
        memcpy(&len, s + 4, 4);
        if (len < 8 || len > n - off) return 0;
        if (!memcmp(s, "pic1", 4)) {
            if (len < 104) return 0;
            for (int j = 0; j < 2; j++) {
                if (strncmp((const char *)s + 12, names[j], 24)) continue;
                if (dims[j]) return 0;
                dims[j] = s + 76;   // pane width and height, two floats
            }
        }
        off += len;
    }
    if (off != n || !dims[0] || !dims[1]) return 0;
    memset(dims[0], 0, 8);
    memset(dims[1], 0, 8);
    return 1;
}
