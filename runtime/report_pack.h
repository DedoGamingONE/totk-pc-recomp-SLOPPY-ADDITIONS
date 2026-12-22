// Containers the problem report writes (runtime/report_pack.c), built in memory: an MJPEG AVI of the recorder's frames
// (plays in Windows' Media Player, VLC, browsers' players through ffmpeg-based tools, and ffmpeg itself) and a zip of
// the report's files.
#pragma once
#include <stddef.h>
#include <stdint.h>

typedef struct { const uint8_t *data; size_t n; } PackBlob;

typedef struct {
    const int16_t *pcm;   // interleaved 16-bit signed PCM samples
    size_t frames;        // sample frames (total samples = frames * channels)
    int sample_rate;      // Hz (e.g. 24000)
    int channels;         // 1 (mono) or 2 (stereo)
} PackAudio;

// An AVI of n JPEG frames of w x h at usec_per_frame, with an optional interleaved PCM audio stream (NULL: video only).
// Returns a malloc'd buffer and its length in *out_n, NULL on failure.
uint8_t *pack_avi_mjpeg(const PackBlob *frames, int n, int w, int h, uint32_t usec_per_frame,
                        const PackAudio *audio, size_t *out_n);

typedef struct {
    const char *name;   // path inside the zip, '/' separated
    const void *data;
    size_t n;
    int compress;       // 1: deflate when that is smaller (text), 0: stored (JPEG, AVI)
} PackEntry;

// A zip of n entries, every one stamped with the local time tm (struct tm fields). NULL on failure.
struct tm;
uint8_t *pack_zip(const PackEntry *e, int n, const struct tm *when, size_t *out_n);
