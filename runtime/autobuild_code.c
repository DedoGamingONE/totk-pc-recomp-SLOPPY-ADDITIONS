// Autobuild share codes and blueprint files (autobuild_code.h).
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <zstd.h>

#include "autobuild_code.h"
#include "blueprint_cai.h"
#include "blueprint_inflate.h"
#include "platform/platform.h"

// ---- Base64 (the standard alphabet; '=' padding optional; spaces, line breaks and backticks skipped)

static const char kB64[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

static int b64_value(uint8_t c) {
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a' + 26;
    if (c >= '0' && c <= '9') return c - '0' + 52;
    if (c == '+') return 62;
    if (c == '/') return 63;
    return -1;
}

static int skippable(uint8_t c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '`'; }

// Decodes text[0..n) into out (cap bytes). 0 for a character outside the alphabet, data after padding, a length that
// leaves a single dangling character, or output that does not fit.
static int b64_decode(const uint8_t *text, size_t n, uint8_t *out, size_t cap, size_t *out_n) {
    uint32_t acc = 0;
    int have = 0, padded = 0;
    size_t o = 0;
    for (size_t i = 0; i < n; i++) {
        uint8_t c = text[i];
        if (skippable(c)) continue;
        if (c == '=') {
            padded = 1;
            continue;
        }
        if (padded) return 0;
        int v = b64_value(c);
        if (v < 0) return 0;
        acc = acc << 6 | (uint32_t)v;
        if (++have == 4) {
            if (o + 3 > cap) return 0;
            out[o++] = (uint8_t)(acc >> 16);
            out[o++] = (uint8_t)(acc >> 8);
            out[o++] = (uint8_t)acc;
            acc = 0;
            have = 0;
        }
    }
    if (have == 1) return 0;
    if (have == 2) {
        if (o + 1 > cap) return 0;
        out[o++] = (uint8_t)(acc >> 4);
    } else if (have == 3) {
        if (o + 2 > cap) return 0;
        out[o++] = (uint8_t)(acc >> 10);
        out[o++] = (uint8_t)(acc >> 2);
    }
    *out_n = o;
    return 1;
}

static size_t b64_encode(const uint8_t *in, size_t n, char *out, size_t cap) {
    size_t need = (n + 2) / 3 * 4;
    if (need + 1 > cap) return 0;
    size_t o = 0;
    for (size_t i = 0; i < n; i += 3) {
        uint32_t v = (uint32_t)in[i] << 16;
        if (i + 1 < n) v |= (uint32_t)in[i + 1] << 8;
        if (i + 2 < n) v |= in[i + 2];
        out[o++] = kB64[v >> 18 & 63];
        out[o++] = kB64[v >> 12 & 63];
        out[o++] = i + 1 < n ? kB64[v >> 6 & 63] : '=';
        out[o++] = i + 2 < n ? kB64[v & 63] : '=';
    }
    out[o] = 0;
    return o;
}

// ---- the share code

// The compressed form of a blob is never larger than this: zstd's bound for 6688 bytes plus its frame header.
enum { PACKED_MAX = 8192 };

static int decode_code(const uint8_t *text, size_t n, uint8_t full[AB_FULL_SIZE], size_t *got_n, const char **why) {
    static uint8_t packed[PACKED_MAX];
    size_t packed_n = 0;
    if (!b64_decode(text, n, packed, sizeof packed, &packed_n)) {
        *why = "the code is cut off or has characters a code does not use";
        return 0;
    }
    // The frame must say it holds exactly one blob and carry its checksum, so a code cut short or altered is caught
    // by zstd itself, not by the game.
    // A zstd frame starts with the magic 0xFD2FB528 and then its descriptor byte, whose bit 2 says a checksum follows
    // the data (RFC 8878, 3.1.1.1.1).
    static const uint8_t magic[4] = {0x28, 0xb5, 0x2f, 0xfd};
    if (packed_n < 6 || memcmp(packed, magic, 4) || !(packed[4] & 4) ||
        (ZSTD_getFrameContentSize(packed, packed_n) != BPC_BLOB_SIZE &&
         ZSTD_getFrameContentSize(packed, packed_n) != AB_FULL_SIZE) ||
        ZSTD_findFrameCompressedSize(packed, packed_n) != packed_n) {
        *why = "the code does not hold one Autobuild blueprint";
        return 0;
    }
    size_t got = ZSTD_decompress(full, AB_FULL_SIZE, packed, packed_n);
    if (ZSTD_isError(got) || (got != BPC_BLOB_SIZE && got != AB_FULL_SIZE)) {
        *why = "the code is damaged (its checksum does not match)";
        return 0;
    }
    *got_n = got;
    return 1;
}

size_t ab_encode(const uint8_t full[AB_FULL_SIZE], char *out, size_t cap) {
    static uint8_t packed[PACKED_MAX];
    ZSTD_CCtx *cx = ZSTD_createCCtx();
    if (!cx) return 0;
    ZSTD_CCtx_setParameter(cx, ZSTD_c_compressionLevel, 19);
    ZSTD_CCtx_setParameter(cx, ZSTD_c_checksumFlag, 1);
    ZSTD_CCtx_setParameter(cx, ZSTD_c_contentSizeFlag, 1);
    size_t n = ZSTD_compress2(cx, packed, sizeof packed, full, AB_FULL_SIZE);
    ZSTD_freeCCtx(cx);
    if (ZSTD_isError(n)) return 0;
    size_t pre = sizeof AB_CODE_PREFIX - 1;
    if (cap < pre + 1) return 0;
    memcpy(out, AB_CODE_PREFIX, pre);
    size_t m = b64_encode(packed, n, out + pre, cap - pre);
    return m ? pre + m : 0;
}

// ---- a build site's .txt export (the member scan follows upstream #1228's runtime/blueprint_txt.c)

#define TXT_MEMBER "\"combinedActorInfoBase64\""

static int decode_txt(const uint8_t *d, size_t n, uint8_t blob[BPC_BLOB_SIZE], const char **why) {
    const size_t name_len = sizeof TXT_MEMBER - 1;
    size_t i = 0;
    int found = 0;
    for (; i + name_len <= n; i++)
        if (d[i] == '"' && !memcmp(d + i, TXT_MEMBER, name_len)) {
            found = 1;
            break;
        }
    if (!found) {
        *why = "the JSON has no combinedActorInfoBase64 member";
        return 0;
    }
    i += name_len;
    while (i < n && (d[i] == ' ' || d[i] == '\t' || d[i] == '\r' || d[i] == '\n')) i++;
    if (i >= n || d[i] != ':') goto bad;
    i++;
    while (i < n && (d[i] == ' ' || d[i] == '\t' || d[i] == '\r' || d[i] == '\n')) i++;
    if (i >= n || d[i] != '"') goto bad;
    size_t start = ++i;
    while (i < n && d[i] != '"') {
        if (d[i] == '\\') goto bad;   // Base64 has no escapes
        i++;
    }
    if (i >= n) goto bad;
    {
        // The gzip stream of a 6688-byte blob is at most the blob in stored blocks plus 5 bytes a block and the
        // 18-byte gzip wrapper; PACKED_MAX is above that.
        static uint8_t packed[PACKED_MAX];
        size_t packed_n = 0, got = 0;
        if (!b64_decode(d + start, i - start, packed, sizeof packed, &packed_n)) goto bad;
        enum BpiResult r = bpi_gunzip(packed, packed_n, blob, BPC_BLOB_SIZE, &got);
        if (r != BPI_OK || got != BPC_BLOB_SIZE) {
            *why = r == BPI_TOO_LARGE ? "the JSON member unpacks to more than one blueprint"
                   : r == BPI_BAD_CHECK ? "the JSON member is damaged (its checksum does not match)"
                                        : "the JSON member is not one compressed blueprint";
            return 0;
        }
        return 1;
    }
bad:
    *why = "the combinedActorInfoBase64 member is not a Base64 string";
    return 0;
}

// ---- the three inputs

// The camera after a blob: two finite vectors, not both at the origin (an empty history entry's camera is all zero).
static int camera_ok(const uint8_t *cam) {
    float v[6];
    memcpy(v, cam, sizeof v);
    int nonzero = 0;
    for (int i = 0; i < 6; i++) {
        if (!(v[i] == v[i] && v[i] > -1e6f && v[i] < 1e6f)) return 0;
        nonzero |= v[i] != 0.0f;
    }
    return nonzero;
}

int ab_decode(const void *text, size_t n, uint8_t full[AB_FULL_SIZE], int *has_camera, const char **why) {
    static const char *dummy;
    int cam_dummy;
    if (!why) why = &dummy;
    if (!has_camera) has_camera = &cam_dummy;
    *why = "empty";
    *has_camera = 0;
    memset(full, 0, AB_FULL_SIZE);
    if (!text || !n) return 0;
    const uint8_t *d = text;
    size_t got = 0;
    if (n >= 6 && !memcmp(d, "CmbAct", 6)) {
        if (n < BPC_BLOB_SIZE) {
            *why = "shorter than a blueprint";
            return 0;
        }
        // Only a file of exactly 6712 bytes ends in the camera; a 7840-byte draft carries another block there.
        got = n == AB_FULL_SIZE ? AB_FULL_SIZE : BPC_BLOB_SIZE;
        memcpy(full, d, got);
    } else {
        size_t i = 0;
        if (n >= 3 && d[0] == 0xef && d[1] == 0xbb && d[2] == 0xbf) i = 3;   // a UTF-8 byte order mark
        while (i < n && skippable(d[i])) i++;
        const size_t pre = sizeof AB_CODE_PREFIX - 1;
        // The prefix is matched without regard to case: a chat or a phone keyboard may change it.
        int is_code = n - i >= pre;
        for (size_t k = 0; is_code && k < pre; k++) {
            uint8_t c = d[i + k];
            if (c >= 'a' && c <= 'z') c = (uint8_t)(c - 32);
            if (c != (uint8_t)AB_CODE_PREFIX[k]) is_code = 0;
        }
        if (is_code) {
            if (n - i - pre > AB_CODE_MAX) {
                *why = "longer than any code";
                return 0;
            }
            if (!decode_code(d + i + pre, n - i - pre, full, &got, why)) return 0;
        } else if (i < n && d[i] == '{') {
            if (!decode_txt(d + i, n - i, full, why)) return 0;
            got = BPC_BLOB_SIZE;
        } else {
            *why = "not a share code, a .txt export or a .cai file";
            return 0;
        }
    }
    BpcBlueprint bp;
    enum BpcResult r = bpc_parse(full, BPC_BLOB_SIZE, &bp);
    if (r != BPC_OK) {
        *why = bpc_result_text(r);
        return 0;
    }
    if (got == AB_FULL_SIZE && camera_ok(full + BPC_BLOB_SIZE)) *has_camera = 1;
    else memset(full + BPC_BLOB_SIZE, 0, AB_CAMERA_BYTES);
    return 1;
}

int ab_read_file(const char *path, uint8_t full[AB_FULL_SIZE], int *has_camera, const char **why) {
    static const char *dummy;
    if (!why) why = &dummy;
    int64_t size = plat_file_size(path);
    if (size <= 0) {
        *why = "the file cannot be read";
        return 0;
    }
    if (size > AB_FILE_MAX) {
        *why = "the file is too large to be a blueprint";
        return 0;
    }
    uint64_t got = 0;
    uint8_t *d = plat_file_read(path, &got);
    if (!d) {
        *why = "the file cannot be read";
        return 0;
    }
    int ok = got <= AB_FILE_MAX && ab_decode(d, (size_t)got, full, has_camera, why);
    if (got > AB_FILE_MAX) *why = "the file is too large to be a blueprint";
    free(d);
    return ok;
}

int ab_write_cai(const char *path, const uint8_t full[AB_FULL_SIZE]) {
    return plat_file_write_atomic(path, full, AB_FULL_SIZE);
}

// ---- the history rules autobuild.c applies (pure, so tests/autobuild_code_check.py runs them)

int autobuild_rotate_ages(const int32_t ages[AB_SLOTS], uint32_t fav_bits, int32_t rotated[AB_SLOTS]) {
    uint32_t seen = 0;
    for (int i = 0; i < AB_SLOTS; i++) {
        if (ages[i] < 0 || ages[i] >= AB_SLOTS || (seen >> ages[i] & 1u)) return -1;
        seen |= 1u << ages[i];
    }
    int victim = -1, oldest = -1;
    for (int i = 0; i < AB_SLOTS; i++)
        if (!(fav_bits >> i & 1u) && ages[i] > oldest) oldest = ages[i], victim = i;
    if (victim < 0) return -1;
    for (int i = 0; i < AB_SLOTS; i++) rotated[i] = i == victim ? 0 : ages[i] < oldest ? ages[i] + 1 : ages[i];
    return victim;
}

int autobuild_fill_ages(const int32_t ages[AB_SLOTS], int32_t rotated[AB_SLOTS]) {
    int k = 0, target = -1;
    uint32_t seen = 0;
    for (int i = 0; i < AB_SLOTS; i++) {
        if (ages[i] == -1) {
            if (target < 0) target = i;
            continue;
        }
        if (ages[i] < 0 || ages[i] >= AB_SLOTS || (seen >> ages[i] & 1u)) return -1;
        seen |= 1u << ages[i];
        k++;
    }
    if (target < 0 || (k && seen != (1u << k) - 1u)) return -1;   // the filled ages must be exactly 0..k-1
    for (int i = 0; i < AB_SLOTS; i++) rotated[i] = i == target ? 0 : ages[i] < 0 ? -1 : ages[i] + 1;
    return target;
}

// ---- the part check

int autobuild_parts_ok(const BpcBlueprint *bp, int any_parts, int (*exists)(const char *rel), const char **bad) {
    // Parts the Autobuild never records on its own: a character in a blueprint (an enemy, an NPC, an animal, the
    // player) only comes from an edited file, and building one has crashed the game (upstream issue #571).
    static const char *const characters[] = {"Enemy_", "Npc_", "Animal_", "Player", "Horse_", "GameRomHorse"};
    for (int k = 0; k < bp->actors; k++) {
        const char *names[2] = {bp->names[k], bp->fused[k]};
        for (int j = 0; j < 2; j++) {
            const char *nm = names[j];
            if (!nm) continue;
            if (!any_parts)
                for (size_t c = 0; c < sizeof characters / sizeof characters[0]; c++)
                    if (!strncmp(nm, characters[c], strlen(characters[c]))) {
                        *bad = nm;
                        return 0;
                    }
            // The game spawns each part by its actor name: a name this game's files lack (another mod's part, a
            // newer game version's) has no pack to spawn from.
            char rel[160];
            snprintf(rel, sizeof rel, "Pack/Actor/%s.pack.zs", nm);
            if (exists && !exists(rel)) {
                *bad = nm;
                return 0;
            }
        }
    }
    return 1;
}
