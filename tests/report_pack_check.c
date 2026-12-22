// Checks of the problem report's writers (runtime/jpeg_enc.c, report_pack.c, deflate_fixed.c) without the game: a JPEG
// decodes (stb_image) close to its source, deflate output inflates back, and the AVI and zip are written to the folder
// given as the first argument for tests/report_pack_check.py to open with ffprobe and Python's zipfile.
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "deflate_fixed.h"
#include "jpeg_enc.h"
#include "report_pack.h"
#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_JPEG
#define STBI_ONLY_PNG   // brings in its inflater
#include "third_party/stb/stb_image.h"

static int fails;
#define CHECK(c, ...) do { if (!(c)) { fails++; printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

static void scene(uint8_t *px, int w, int h, int t) {   // gradients, a moving box and fine stripes
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            uint8_t *p = px + ((size_t)y * w + x) * 4;
            p[0] = (uint8_t)(x * 255 / w), p[1] = (uint8_t)(y * 255 / h), p[2] = (uint8_t)((x + y + t * 7) & 255), p[3] = 255;
            if (x > 40 + t * 9 && x < 120 + t * 9 && y > 60 && y < 160) p[0] = 250, p[1] = 30, p[2] = 30;
            if (y > h - 40) p[0] = p[1] = p[2] = (x / 2) & 1 ? 230 : 20;
        }
}

static double psnr(const uint8_t *a, const uint8_t *b, size_t px) {   // a RGBA, b RGB
    double se = 0;
    for (size_t i = 0; i < px; i++)
        for (int c = 0; c < 3; c++) {
            double d = (double)a[i * 4 + c] - b[i * 3 + c];
            se += d * d;
        }
    se /= (double)px * 3;
    return se ? 10 * log10(255.0 * 255.0 / se) : 99;
}

static void write_file(const char *dir, const char *name, const void *d, size_t n) {
    char path[1024];
    snprintf(path, sizeof path, "%s/%s", dir, name);
    FILE *f = fopen(path, "wb");
    CHECK(f, "open %s", path);
    if (f) fwrite(d, 1, n, f), fclose(f);
}

int main(int argc, char **argv) {
    const char *dir = argc > 1 ? argv[1] : ".";
    // odd sizes exercise the edge padding of partial MCUs
    const int sizes[][2] = {{854, 480}, {853, 479}, {17, 9}, {1, 1}, {1920, 1080}};
    for (size_t s = 0; s < sizeof sizes / sizeof *sizes; s++) {
        int w = sizes[s][0], h = sizes[s][1];
        uint8_t *px = malloc((size_t)w * h * 4);
        scene(px, w, h, 1);
        for (int q = 50; q <= 90; q += 40) {
            uint8_t *jpg;
            size_t n = jpeg_encode_rgba(px, w, h, (size_t)w * 4, q, &jpg);
            CHECK(n > 0, "encode %dx%d q%d", w, h, q);
            int dw, dh, dc;
            uint8_t *dec = stbi_load_from_memory(jpg, (int)n, &dw, &dh, &dc, 3);
            CHECK(dec && dw == w && dh == h, "decode %dx%d q%d: %s", w, h, q, dec ? "size" : stbi_failure_reason());
            if (dec && dw == w && dh == h) {
                double p = psnr(px, dec, (size_t)w * h);
                double need = w * h < 64 ? 20 : q >= 90 ? 30 : 26;
                CHECK(p >= need, "%dx%d q%d PSNR %.1f dB < %.0f", w, h, q, p, need);
                printf("jpeg %dx%d q%d: %zu bytes, PSNR %.1f dB\n", w, h, q, n, p);
            }
            stbi_image_free(dec);
            free(jpg);
        }
        free(px);
    }

    // deflate round trip through stb_image's inflater
    const char *line = "[host] gfx: present 3840x2160 mailbox, frame 123456 took 16.7 ms; mods: ZGW: on\n";
    size_t tn = 0, tcap = 200000;
    char *text = malloc(tcap);
    for (int i = 0; tn + 120 < tcap; i++) tn += (size_t)snprintf(text + tn, tcap - tn, "%d %s", i, line);
    uint8_t *z = malloc(DEFLATE_FIXED_BOUND(tn));
    int32_t *head = malloc(DEFLATE_FIXED_HEAD_BYTES);
    size_t zn = deflate_fixed((const uint8_t *)text, tn, z, head);
    char *back = malloc(tn + 16);
    int bn = stbi_zlib_decode_noheader_buffer(back, (int)tn + 16, (const char *)z, (int)zn);
    CHECK(bn == (int)tn && !memcmp(back, text, tn), "deflate round trip: %d of %zu", bn, tn);
    printf("deflate: %zu -> %zu bytes\n", tn, zn);
    CHECK(crc32_update(0, "123456789", 9) == 0xCBF43926u, "crc32 check value");

    // AVI of 30 frames, zip of it with text
    enum { W = 320, H = 180, N = 30 };
    PackBlob fr[N];
    uint8_t *px = malloc(W * H * 4);
    for (int i = 0; i < N; i++) {
        scene(px, W, H, i);
        uint8_t *j;
        fr[i].n = jpeg_encode_rgba(px, W, H, W * 4, 70, &j);
        fr[i].data = j;
    }
    size_t an;
    uint8_t *avi = pack_avi_mjpeg(fr, N, W, H, 66667, NULL, &an);
    CHECK(avi && an > 1000, "avi");
    write_file(dir, "check.avi", avi, an);

    // AVI with interleaved 24 kHz mono 16-bit PCM audio (2 seconds = 48000 samples)
    enum { ARATE = 24000, AFRAMES = ARATE * 2 };
    int16_t *pcm = malloc(sizeof(int16_t) * AFRAMES);
    for (int i = 0; i < AFRAMES; i++) pcm[i] = (int16_t)(16000.0 * sin(2.0 * 3.141592653589793 * 440.0 * i / ARATE));
    PackAudio pa = {pcm, AFRAMES, ARATE, 1};
    size_t aan;
    uint8_t *avia = pack_avi_mjpeg(fr, N, W, H, 66667, &pa, &aan);
    CHECK(avia && aan > an + AFRAMES * 2, "avi with audio");
    write_file(dir, "check_audio.avi", avia, aan);
    free(pcm), free(avia);

    struct tm when = {.tm_year = 126, .tm_mon = 11, .tm_mday = 15, .tm_hour = 21, .tm_min = 5, .tm_sec = 30};
    PackEntry e[] = {{"video.avi", avi, an, 0}, {"log.txt", text, tn, 1}, {"empty.txt", "", 0, 1}, {"sub/ünï.txt", "x", 1, 1}};
    size_t zipn;
    uint8_t *zip = pack_zip(e, 4, &when, &zipn);
    CHECK(zip && zipn > an, "zip");
    write_file(dir, "check.zip", zip, zipn);
    write_file(dir, "check.txt", text, tn);
    for (int i = 0; i < N; i++) free((void *)fr[i].data);
    free(avi), free(zip), free(px), free(text), free(z), free(head), free(back);
    printf(fails ? "report_pack_check: %d failures\n" : "report_pack_check: ok\n", fails);
    return fails != 0;
}
