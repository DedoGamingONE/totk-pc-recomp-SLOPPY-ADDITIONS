// Build from the repository root with SDL3 headers available:
// clang -std=gnu11 -Iruntime -ffunction-sections -fdata-sections tests/audio_empty_loop.c -Wl,--gc-sections -lm -o /tmp/empty-loop
// timeout 5 /tmp/empty-loop
// On Windows add -Wl,-Xlink=-force:unresolved: the linker reports what the dropped functions call.
#include <assert.h>
#include <stdarg.h>
#include <stdio.h>
#include "audren.c"
#include "audio_mixer.c"

// The watchdog's lines, kept for the checks and printed.
static char logged[256];
void rt_log(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(logged, sizeof logged, fmt, ap);
    va_end(ap);
    puts(logged);
}

static int16_t pcm[] = {16384, 16384, 16384, 16384};
static float out[6][MAX_FRAME];

static void check(int leading, int kind) {
    ServerVoice v = {0};
    AudioRenderer r = {.voices = &v, .param = {.voice_count = 1, .sample_rate = 48000, .sample_count = 4}};
    v.in.in_use = 1;
    v.state = SV_STARTED;
    v.in.channel_count = 1;
    v.in.sample_format = FMT_PCM16;
    v.in.sample_rate = 48000;
    AudrenWaveBuffer sound = {.address = (uintptr_t)pcm, .size = sizeof pcm, .end = 4};
    if (leading) {
        v.buffers[0] = sound;
        v.buffers[0].end = 1;
        v.valid[0] = 1;
    }
    AudrenWaveBuffer *b = &v.buffers[leading];
    *b = sound;
    b->loop = 1;
    b->loop_count = -1;
    if (kind == 0) b->end = 0;
    if (kind == 1) b->address = 0;
    if (kind == 2) b->size = 0;
    if (kind == 3) b->start = 5;
    v.valid[leading] = 1;
    v.buffers[leading + 1] = sound;
    v.valid[leading + 1] = 1;
    voices_prepare(&r);
    voice_render(&r, &v, out, 4);
    advance_voice(&r, &v);
    for (int i = 0; i < 4; i++) assert(out[0][i] == (i < leading ? 0.5f : 0.0f));
    assert(v.valid[leading] && v.index == leading && v.consumed == leading && v.played == leading);
    v.flush = 1;
    v.flush_from = leading;
    voices_prepare(&r);
    voice_render(&r, &v, out, 4);
    advance_voice(&r, &v);
    assert(v.consumed == leading + 2 && r.flushed == 1 && out[0][0] == 0.5f);
}

static void check_other_loops(void) {
    ServerVoice v = {0};
    AudioRenderer r = {.voices = &v, .param = {.voice_count = 1, .sample_rate = 48000, .sample_count = 4}};
    v.in.in_use = 1;
    v.state = SV_STARTED;
    v.in.channel_count = 1;
    v.in.sample_format = FMT_PCM16;
    v.in.sample_rate = 48000;
    v.valid[0] = v.valid[1] = 1;
    v.buffers[0] = (AudrenWaveBuffer){.loop = 1, .loop_count = 2};
    v.buffers[1] = (AudrenWaveBuffer){.address = (uintptr_t)pcm, .size = sizeof pcm, .end = 2,
                                      .loop = 1, .loop_count = -1};
    voices_prepare(&r);
    voice_render(&r, &v, out, 4);
    advance_voice(&r, &v);
    assert(v.consumed == 1 && r.empty_played == 1 && v.index == 1 && v.loops_done == 2);
    for (int i = 0; i < 4; i++) assert(out[0][i] == 0.5f);
}

// sound_watchdog: which line is due shows in the *_logged_ns fields.
static void check_watchdog(void) {
    const uint64_t s = 1000000000ull;
    ServerVoice v = {0};
    AudioRenderer r = {.voices = &v, .param = {.voice_count = 1, .sample_rate = 48000, .sample_count = 4}};
    v.in.in_use = 1;
    v.state = SV_STARTED;
    r.last_update_ns = 100 * s;
    sound_watchdog(&r, 140 * s);   // no sound yet: the boot is not a failure
    assert(!r.stall_logged_ns && !r.quiet_logged_ns);
    v.buffers[0] = (AudrenWaveBuffer){.address = (uintptr_t)pcm, .size = sizeof pcm, .end = 4, .loop = 1, .loop_count = -1};
    v.pending[0] = 1;
    r.last_update_ns = 200 * s;
    voices_prepare(&r);
    sound_watchdog(&r, 200 * s);
    assert(r.sounds_started == 1 && r.last_sound_ns == 200 * s);
    // updates go on, no buffer follows: the second line after 30 s, again 60 s later
    for (uint64_t t = 201; t <= 290; t++) {
        r.last_update_ns = t * s;
        r.updates_since_sound++;
        sound_watchdog(&r, t * s);
        assert(!r.stall_logged_ns && r.quiet_logged_ns == (t < 230 ? 0 : t < 290 ? 230 * s : 290 * s));
    }
    assert(!strcmp(logged, "audren: no new sound for 90.0 s while the game sent 90 updates; 1 voices started, 1 with a "
                           "buffer, 1 of them endless loops"));
    v.buffers[1] = (AudrenWaveBuffer){0};   // an empty buffer is no sound
    v.pending[1] = 1;
    voices_prepare(&r);
    assert(r.sounds_started == 1);
    v.buffers[1] = v.buffers[0];
    v.pending[1] = 1;
    voices_prepare(&r);
    sound_watchdog(&r, 291 * s);
    assert(!r.quiet_logged_ns && !r.updates_since_sound && r.last_sound_ns == 291 * s);
    // the updates stop: the first line after 5 s, again 30 s later, never the second
    r.last_update_ns = 291 * s;
    for (uint64_t t = 292; t <= 340; t++) {
        sound_watchdog(&r, t * s);
        assert(!r.quiet_logged_ns && r.stall_logged_ns == (t < 296 ? 0 : t < 326 ? 296 * s : 326 * s));
    }
    assert(!strcmp(logged, "audren: no update from the game for 35.0 s; 1 voices started, 1 with a buffer, "
                           "1 of them endless loops"));
}

int main(void) {
    check_watchdog();
    check_other_loops();
    for (int i = 0; i < 4; i++) {
        check(0, i);
        check(1, i);
    }
    return 0;
}
