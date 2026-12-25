// Room messages and 20 ms mono Opus frames. The render thread owns SDL devices,
// the network threads only move bounded packets. Never persist chat or audio.
#include <SDL3/SDL.h>
#include <opus/opus.h>
#include <math.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
int game_player_pos(float xyz[3]);
int game_player_life(int *quarters, int *maximum);
int coop_death_active(void);
void rt_log(const char *fmt, ...);
#include "cfg.h"
#include "coop_chat.h"
#include "coop_player.h"
#include "platform/platform.h"
#include "input.h"
#include "input_wsys.h"
#include "ui/menu.h"

enum { RATE = 16000, SAMPLES = 320, MAX_BYTES = 100, QUEUE = 6 };
typedef struct { unsigned char data[MAX_BYTES]; int n; char to; } Packet;
typedef struct { Packet frames[QUEUE]; int n; } AudioQueue;
static PlatMutex lk = PLAT_MUTEX_INIT;
static AudioQueue incoming[COOP_PLAYERS], outgoing;
static char pending[128], pending_to = CHAT_ALL, channel = CHAT_ALL;
static uint64_t channel_shown;   // until when a change of channel is worth a line
static int ready, typing, quick;   // quick: the chosen ready-made message + 1 while their list is open
static CoopChat history;
static uint64_t until;
static SDL_AudioStream *mic, *speaker[COOP_PLAYERS];
static OpusEncoder *encoder;
static OpusDecoder *decoder[COOP_PLAYERS];
static const char hex[] = "0123456789abcdef";

const char *const coop_quick_message[QUICK_MESSAGES] = {"Help!", "Come here", "Follow me", "Wait", "Look at this", "Yes", "No", "Thanks"};

static void append(AudioQueue *q, Packet p) {
    if (q->n == QUEUE) {
        memmove(q->frames, q->frames + 1, (QUEUE - 1) * sizeof p);
        q->n--;
    }
    q->frames[q->n++] = p;
}
static void message(const char *name, const char *msg) {
    if (history.count == 5) {
        memmove(history.text, history.text + 1, 4 * sizeof history.text[0]);
        history.count--;
    }
    snprintf(history.text[history.count++], sizeof history.text[0], "%.63s%s%.127s", name, *name ? "  " : "", msg);
    until = plat_now_ms() + 10000;
    if (cfg_get("TOTK_COOP_CHAT_TEST")) rt_log("test: chat shows '%s'", history.text[history.count - 1]);   // only then: nothing said is kept
}
void coop_message(const char *from, const char *text) {
    plat_mutex_lock(&lk);
    message(from, text);
    plat_mutex_unlock(&lk);
}
static void leave_channel(int id) {   // that player is gone: nothing said to them goes to whoever takes the place
    if (channel == '0' + id) channel = CHAT_ALL, channel_shown = plat_now_ms() + 4000;
    if (pending_to == '0' + id) pending[0] = 0;
    for (int i = 0; i < outgoing.n; i++)
        if (outgoing.frames[i].to == '0' + id) outgoing.frames[i].n = 0;
}
#include "coop_social.inc"
void coop_chat_reset(void) {
    plat_mutex_lock(&lk);
    reset_social();
    pending[0] = 0;
    channel = CHAT_ALL;
    history.count = outgoing.n = 0;
    memset(incoming, 0, sizeof incoming);
    plat_mutex_unlock(&lk);
}
int coop_social_send(const char *cmd) {
    if (!cmd || !*cmd || strlen(cmd) >= sizeof command || strpbrk(cmd, "\r\n\t")) return 0;
    plat_mutex_lock(&lk);
    int ok = !command[0];
    if (ok) snprintf(command, sizeof command, "%s", cmd);
    plat_mutex_unlock(&lk);
    return ok;
}
static void name_of(int id, char name[COOP_NAME], int *near) {   // near: could something said there be heard here?
    CoopTag tags[COOP_PLAYERS];
    int n = coop_player_tags(tags, COOP_PLAYERS);
    snprintf(name, COOP_NAME, "Player %d", id);
    *near = 0;
    for (int i = 0; i < n; i++)
        if (tags[i].id == id) snprintf(name, COOP_NAME, "%s", tags[i].name), *near = tags[i].dist >= 0 && tags[i].dist < CHAT_HEAR_M;
}
static int team(void) { return coop_player_team(coop_self()); }
int coop_chat_ready(void) { return __atomic_load_n(&ready, __ATOMIC_RELAXED); }
int coop_chat_typing(void) { return __atomic_load_n(&typing, __ATOMIC_ACQUIRE); }
void coop_chat_close(void) {
    int line = __atomic_exchange_n(&typing, 0, __ATOMIC_ACQ_REL), list = __atomic_exchange_n(&quick, 0, __ATOMIC_ACQ_REL);
    if (line || list) input_block(0);
}
int coop_chat_quick(void) { return __atomic_load_n(&quick, __ATOMIC_ACQUIRE); }
void coop_chat_quick_keys(int down) {
    static int held;
    int press = down & ~held, now = coop_chat_quick();
    held = down;
    if (!now) return;
    if (press & (QUICK_SEND | QUICK_LEAVE)) {
        if (press & QUICK_SEND) coop_chat_send(coop_quick_message[now - 1]);
        coop_chat_close();
        return;
    }
    int step = !!(press & QUICK_DOWN) - !!(press & QUICK_UP);   // the exchange fails when the list was closed meanwhile
    if (step) __atomic_compare_exchange_n(&quick, &now, (now - 1 + step + QUICK_MESSAGES) % QUICK_MESSAGES + 1, 0, __ATOMIC_ACQ_REL, __ATOMIC_RELAXED);
}
char coop_chat_channel(void) {
    plat_mutex_lock(&lk);
    char to = channel;
    plat_mutex_unlock(&lk);
    return to;
}
void coop_chat_set_channel(char to) {
    plat_mutex_lock(&lk);
    channel = to, channel_shown = plat_now_ms() + 4000;
    plat_mutex_unlock(&lk);
}
// The private key goes through the others one by one, and then back to everyone.
static char next_private(char now) {
    CoopTag tags[COOP_PLAYERS];
    int n = coop_player_tags(tags, COOP_PLAYERS), after = now >= '0' && now <= '4' ? now - '0' : -1, next = COOP_PLAYERS;
    for (int i = 0; i < n; i++)
        if (tags[i].id > after && tags[i].id < next) next = tags[i].id;
    return next < COOP_PLAYERS ? (char)('0' + next) : CHAT_ALL;
}
static uint32_t pressed;
void coop_chat_press(int key) { __atomic_or_fetch(&pressed, 1u << key, __ATOMIC_RELAXED); }
void coop_chat_keys(const uint8_t down[CHAT_KEYS], int act) {
    static uint8_t held[CHAT_KEYS];
    uint8_t press[CHAT_KEYS];
    uint32_t test = __atomic_exchange_n(&pressed, 0, __ATOMIC_RELAXED);
    for (int i = 0; i < CHAT_KEYS; i++) press[i] = act && ((down[i] && !held[i]) || test >> i & 1), held[i] = down[i];
    int waits = 1;   // the key that opened the line is still down: neither it nor its repeats belong to the message
    if (!down[CHAT_KEY_OPEN]) __atomic_compare_exchange_n(&typing, &waits, 2, 0, __ATOMIC_ACQ_REL, __ATOMIC_RELAXED);
    if (!coop_chat_ready()) return;
    if (press[CHAT_KEY_LOCAL]) coop_chat_set_channel(coop_chat_channel() == CHAT_LOCAL ? CHAT_ALL : CHAT_LOCAL);
    if (press[CHAT_KEY_PRIVATE]) coop_chat_set_channel(next_private(coop_chat_channel()));
    if (press[CHAT_KEY_TEAM]) {
        if (team()) coop_chat_set_channel(coop_chat_channel() == CHAT_TEAM ? CHAT_ALL : CHAT_TEAM);
        else coop_message("", "You are in no team. Pick one in the menu: Online, Playing together.");
    }
    if (press[CHAT_KEY_QUICK] && !coop_chat_typing() && !coop_chat_quick()) input_block(1), __atomic_store_n(&quick, 1, __ATOMIC_RELEASE);
    if (press[CHAT_KEY_OPEN] && !coop_chat_typing() && !coop_chat_quick()) input_block(1), __atomic_store_n(&typing, 1, __ATOMIC_RELEASE);
}
void coop_chat_send(const char *msg) {
    int players;
    if (coop_net_state(&players) != COOP_NET_ONLINE || players < 2) return;
    if (!msg || !*msg || strlen(msg) >= sizeof pending || strpbrk(msg, "\r\n\t")) return;
    char to = coop_chat_channel(), name[COOP_NAME], who[COOP_NAME + 16] = "You";
    int near;
    if (to == CHAT_LOCAL) snprintf(who, sizeof who, "You (local)");
    else if (to == CHAT_TEAM) snprintf(who, sizeof who, "You (team)");
    else if (to != CHAT_ALL) name_of(to - '0', name, &near), snprintf(who, sizeof who, "You to %s", name);
    plat_mutex_lock(&lk);
    if (!pending[0] && channel == to) {
        snprintf(pending, sizeof pending, "%s", msg);
        pending_to = to;
        message(who, msg);
    }
    plat_mutex_unlock(&lk);
}
void coop_chat_receive(const char *line) {
    if (strlen(line) < 4 || line[1] < '0' || line[1] > '4') return;
    int id = line[1] - '0', near;
    char to = line[2], name[COOP_NAME], who[COOP_NAME + 16];
    if (to != CHAT_ALL && (*line == '%' || (to != CHAT_LOCAL && to != CHAT_TEAM && to != '0' + coop_self()))) return;
    if (to == CHAT_TEAM && !coop_team_mate(id)) return;
    const char *s = line + 3;
    if (*line == '!' || *line == '%') {
        if (strlen(s) >= sizeof pending || strpbrk(s, "\t\r\n")) return;
        name_of(id, name, &near);
        if (to == CHAT_LOCAL && !near) return;
        snprintf(who, sizeof who, "%s%s", name, to == CHAT_ALL ? "" : to == CHAT_LOCAL ? " (local)" : to == CHAT_TEAM ? " (team)" : " (to you)");
        plat_mutex_lock(&lk);
        if (*line == '%') social_receive(id, name, s);
        else message(who, s);
        plat_mutex_unlock(&lk);
    } else if (*line == '@' && cfg_bool("TOTK_COOP_VOICE")) {
        size_t len = strlen(s);
        if (len > 2 * MAX_BYTES || len % 2) return;
        Packet p = {.n = (int)len / 2, .to = to};
        for (int j = 0; j < p.n; j++) {
            const char *a = strchr(hex, s[j*2]), *b = strchr(hex, s[j*2+1]);
            if (!a || !b) return;
            p.data[j] = (unsigned char)((a-hex)*16 + (b-hex));
        }
        plat_mutex_lock(&lk);
        append(&incoming[id], p);
        plat_mutex_unlock(&lk);
    }
}
size_t coop_chat_take(char *out, size_t cap, int id) {
    if (cap < 140 || id < 0 || id >= COOP_PLAYERS) return 0;
    plat_mutex_lock(&lk);
    size_t n = 0;
    if (command[0]) {
        n = (size_t)snprintf(out, cap, "%%%d %s\n", id, command);
        command[0] = 0;
    }
    if (emote_cmd[0] && n + 40 < cap) {
        n += (size_t)snprintf(out+n, cap-n, "%%%d %s\n", id, emote_cmd);
        emote_cmd[0] = 0;
    }
    if (pending[0] && n + 132 < cap) {
        n += (size_t)snprintf(out+n, cap-n, "!%d%c%s\n", id, pending_to, pending);
        pending[0] = 0;
    }
    for (int i = 0; i < outgoing.n && n + 2 * MAX_BYTES + 4 < cap; i++) {
        Packet *p = &outgoing.frames[i];
        if (!p->n) continue;
        out[n++] = '@'; out[n++] = '0' + id; out[n++] = p->to;
        for (int j = 0; j < p->n; j++) {
            out[n++] = hex[p->data[j] >> 4];
            out[n++] = hex[p->data[j] & 15];
        }
        out[n++] = '\n';
    }
    outgoing.n = 0;
    plat_mutex_unlock(&lk);
    return n;
}
// SDL IDs change across launches and hotplug. Save the friendly name and
// resolve it again before opening a stream. Never substitute a different mic.
static SDL_AudioDeviceID devices(int recording, char names[][256], int max, const char *want, int *listed) {
    int n = 0, count = 0;
    SDL_AudioDeviceID found = 0;
    SDL_AudioDeviceID *ids = recording ? SDL_GetAudioRecordingDevices(&n) : SDL_GetAudioPlaybackDevices(&n);
    for (int i = 0; ids && i < n; i++) {
        const char *name = SDL_GetAudioDeviceName(ids[i]);
        if (!name || !*name || strlen(name) >= 256) continue;
        if (want && !strcmp(want, name)) { found = ids[i]; break; }
        if (count < max) snprintf(names[count++], 256, "%s", name);
    }
    SDL_free(ids);
    if (listed) *listed = count;
    return found;
}
int coop_devices(int recording, char names[][256], int max) {
    int n;
    devices(recording, names, max, NULL, &n);
    return n;
}
static SDL_AudioDeviceID selected(int recording) {
    const char *name = cfg_value(recording ? "TOTK_COOP_MIC" : "TOTK_COOP_OUTPUT");
    if (name && *name) return devices(recording, NULL, 0, name, NULL);
    return recording ? SDL_AUDIO_DEVICE_DEFAULT_RECORDING : SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK;
}
static SDL_AudioStream *device(SDL_AudioDeviceID id, int channels) {
    if (!id) return NULL;
    SDL_AudioSpec spec = {SDL_AUDIO_S16, (Uint8)(channels > 0 ? channels : 1), RATE};
    SDL_AudioStream *s = SDL_OpenAudioDeviceStream(id, &spec, NULL, NULL);
    if (s && !SDL_ResumeAudioStreamDevice(s)) { SDL_DestroyAudioStream(s); return NULL; }
    return s;
}
static int device_channels(SDL_AudioDeviceID id) {
    SDL_AudioSpec spec = {0};
    int frames = 0;
    if (!id || !SDL_GetAudioDeviceFormat(id, &spec, &frames) || spec.channels < 1 || spec.channels > 8) return 1;
    return spec.channels;
}
static float gain[COOP_PLAYERS] = {1,1,1,1,1}, peak;
static uint64_t speaking[COOP_PLAYERS], monitor_end;
void coop_monitor(int active) { monitor_end = active ? plat_now_ms() + 15000 : 0; }
float coop_peak(void) { return monitor_end ? peak : -1; }
void coop_mix(int id, float value) { gain[id] = value; }
int coop_speaking(int id) { return speaking[id] > plat_now_ms(); }
typedef struct { float agc, comp; } MicProc;   // auto gain and compressor envelope, one 20 ms frame each
static MicProc mic_proc = {1, 0};
static void mic_proc_reset(void) { mic_proc.agc = 1; mic_proc.comp = 0; }
static float level(const opus_int16 *pcm) {
    int max = 0;
    for (int i = 0; i < SAMPLES; i++) if (abs(pcm[i]) > max) max = abs(pcm[i]);
    return max / 32768.0f;
}
// SDL averages channels when it converts stereo to mono, so a mono mic on one channel of a
// stereo Windows interface would top out at 50%. Take the strongest channel instead.
static void mic_downmix(const opus_int16 *in, int channels, opus_int16 *out) {
    if (channels <= 1) { memcpy(out, in, SAMPLES * sizeof *out); return; }
    int pick = 0;
    long long best = -1;
    for (int c = 0; c < channels; c++) {
        long long energy = 0;
        for (int i = 0; i < SAMPLES; i++) {
            int v = in[i * channels + c];
            energy += (long long)v * v;
        }
        if (energy > best) best = energy, pick = c;
    }
    for (int i = 0; i < SAMPLES; i++) out[i] = in[i * channels + pick];
}
static void mic_gain(float *pcm, int manual_pct) {
    float g = manual_pct / 100.0f;
    if (g < 0) g = 0;
    if (g > 4) g = 4;
    for (int i = 0; i < SAMPLES; i++) pcm[i] *= g;
}
// Evaluate one 20 ms frame. A quiet tail keeps short gaps between words intact.
static int voice_gate(float *pcm, int threshold, int *tail, int filter) {
    double energy = 0;
    for (int i = 0; i < SAMPLES; i++) energy += (double)pcm[i] * pcm[i];
    double limit = threshold / 100.0;
    if (energy >= SAMPLES * limit * limit) *tail = 15;
    else if (*tail) (*tail)--;
    if (filter && energy < SAMPLES * limit * limit * .16)
        for (int i = 0; i < SAMPLES; i++) pcm[i] /= 8.0f;
    return *tail > 0;
}
// Auto gain, optional 3:1 compressor and an always-on limiter on one 20 ms frame.
// Returns the frame's peak after limiting (0.95 or less).
static float mic_process(float *pcm, int auto_gain, int compressor, MicProc *st) {
    if (auto_gain) {
        double energy = 0;
        for (int i = 0; i < SAMPLES; i++) energy += (double)pcm[i] * pcm[i];
        float rms = (float)sqrt(energy / SAMPLES);
        if (rms >= .004f) {   // ignore silence/room noise so the gain does not pump
            float want = .10f / rms;   // target speech RMS, about -20 dBFS
            if (want < .1f) want = .1f;
            if (want > 12.0f) want = 12.0f;
            float a = want < st->agc ? .25f : .02f;   // attenuate quickly, lift slowly
            st->agc += (want - st->agc) * a;
        }
        for (int i = 0; i < SAMPLES; i++) pcm[i] *= st->agc;
    } else {
        st->agc = 1;
    }
    if (compressor) {
        const float threshold = .25f, slope = 1.0f - 1.0f / 3.0f;   // 3:1 above -12 dBFS peak
        float env = st->comp;
        for (int i = 0; i < SAMPLES; i++) {
            float a = fabsf(pcm[i]);
            env += (a - env) * (a > env ? .25f : .002f);
            if (env > threshold) pcm[i] *= powf(threshold / env, slope);
        }
        st->comp = env;
    } else {
        st->comp = 0;
    }
    float pk = 0;
    for (int i = 0; i < SAMPLES; i++) {
        float a = fabsf(pcm[i]);
        if (a > pk) pk = a;
    }
    if (pk > .95f) {
        float s = .95f / pk;
        for (int i = 0; i < SAMPLES; i++) pcm[i] *= s;
        pk = .95f;
    }
    return pk;
}

static void emote_wheel_poll(void) {
    int players = 0;
    int show = ikb_foreground() && !menu_is_open() && !coop_chat_typing() && coop_net_state(&players) == COOP_NET_ONLINE && players > 1 &&
               SDL_GetKeyboardState(NULL)[SDL_SCANCODE_RALT];
    static int last;
    if (!show) {
        last = 0;
        __atomic_store_n(&emote_wheel_open, 0, __ATOMIC_RELEASE);
        return;
    }
    __atomic_store_n(&emote_wheel_open, 1, __ATOMIC_RELEASE);
    static const SDL_Scancode keys[] = {SDL_SCANCODE_1, SDL_SCANCODE_2, SDL_SCANCODE_3, SDL_SCANCODE_4,
                                        SDL_SCANCODE_5, SDL_SCANCODE_KP_1, SDL_SCANCODE_KP_2, SDL_SCANCODE_KP_3,
                                        SDL_SCANCODE_KP_4, SDL_SCANCODE_KP_5};
    int pick = 0;
    for (int i = 0; i < 10; i++)
        if (SDL_GetKeyboardState(NULL)[keys[i]]) pick = i % 5 + 1;
    if (pick && pick != last) coop_emote_request(pick);
    last = pick;
}

int coop_chat_frame(CoopChat *view) {
    emote_wheel_poll();
    if (!ikb_foreground() || !menu_is_open() || plat_now_ms() >= monitor_end) monitor_end = 0;
    int test = monitor_end != 0;
    static int monitored;
    if (monitored != test) {
        if (mic) SDL_DestroyAudioStream(mic), mic = NULL;
        mic_proc_reset();
        monitored = test;
    }
    peak = test ? peak * .92f : 0;
    int players = 0, online = coop_net_state(&players) == COOP_NET_ONLINE;
    __atomic_store_n(&ready, online && players > 1, __ATOMIC_RELAXED);
    if (!coop_chat_ready() || menu_is_open()) coop_chat_close();
    if (coop_chat_channel() == CHAT_TEAM && !team()) coop_chat_set_channel(CHAT_ALL);   // left the team
    char to = coop_chat_channel(), to_name[COOP_NAME] = "";
    int near_them;
    if (to >= '0' && to <= '4') name_of(to - '0', to_name, &near_them);
    int enabled = online && players > 1 && cfg_bool("TOTK_COOP_VOICE");
    static SDL_AudioDeviceID input, output;
    static int input_channels = 1;
    static uint64_t refresh;
    static unsigned version;
    if (!enabled && !test) refresh = 0;
    else if (plat_now_ms() >= refresh || version != cfg_version()) {
        version = cfg_version();
        refresh = plat_now_ms() + 1000;
        SDL_AudioDeviceID in = selected(1), out = selected(0);
        int in_ch = device_channels(in);
        if (in != input || in_ch != input_channels) {
            if (mic) SDL_DestroyAudioStream(mic), mic = NULL;
            mic_proc_reset();
            input_channels = in_ch;
        }
        if (out != output)
            for (int i = 0; i < COOP_PLAYERS; i++)
                if (speaker[i]) SDL_DestroyAudioStream(speaker[i]), speaker[i] = NULL;
        input = in;
        output = out;
    }
    static int tail;
    int automatic = cfg_bool("TOTK_COOP_ACTIVATION");
    int manual = SDL_GetKeyboardState(NULL)[SDL_SCANCODE_RCTRL];
    int talk = enabled && ikb_foreground() && !menu_is_open() && !coop_chat_typing() && (automatic || manual);
    if (!talk || !mic || !automatic) tail = 0;
    AudioQueue rx[COOP_PLAYERS];
    plat_mutex_lock(&lk);
    if (!online || players < 2) pending[0] = 0;
    *view = history;
    if (!online || (plat_now_ms() > until && !menu_is_open())) view->count = 0;
    view->typing = coop_chat_typing();
    view->quick = coop_chat_quick();
    view->to[0] = 0;
    if (!coop_chat_ready()) ;
    else if (channel == CHAT_LOCAL) snprintf(view->to, sizeof view->to, "Talking to players within %d m", CHAT_HEAR_M);
    else if (channel == CHAT_TEAM) snprintf(view->to, sizeof view->to, "Talking to team %s", coop_team_name(team()));
    else if (channel != CHAT_ALL && channel == to) snprintf(view->to, sizeof view->to, "Talking only to %s", to_name);
    else if (view->typing || view->quick || plat_now_ms() < channel_shown) snprintf(view->to, sizeof view->to, "Talking to everyone");
    if (!talk) outgoing.n = 0;
    if (enabled) memcpy(rx, incoming, sizeof rx);
    for (int i = 0; i < COOP_PLAYERS; i++) incoming[i].n = 0;
    plat_mutex_unlock(&lk);
    int err;
    opus_int16 raw[SAMPLES * 8], pcm[SAMPLES];
    if (!talk && !test) {
        if (mic) SDL_DestroyAudioStream(mic), mic = NULL, mic_proc_reset();
        if (encoder) opus_encoder_destroy(encoder), encoder = NULL;
    } else {
        static uint64_t retry;
        if (input && !mic && plat_now_ms() >= retry) {
            mic = device(input, input_channels);
            if (!mic) retry = plat_now_ms() + 3000;
        }
        if (mic && !encoder) {
            encoder = opus_encoder_create(RATE, 1, OPUS_APPLICATION_VOIP, &err);
            if (encoder) opus_encoder_ctl(encoder, OPUS_SET_BITRATE(20000));
        }
        view->mic = mic && encoder ? (test ? 0 : automatic && !manual && !tail ? 2 : 1) : -1;
        int ch = input_channels > 0 && input_channels <= 8 ? input_channels : 1;
        int frame_bytes = SAMPLES * ch * (int)sizeof(opus_int16);
        if (mic && SDL_GetAudioStreamAvailable(mic) > 12 * frame_bytes) SDL_ClearAudioStream(mic);
        for (int j = 0; mic && encoder && j < QUEUE && SDL_GetAudioStreamAvailable(mic) >= frame_bytes &&
             SDL_GetAudioStreamData(mic, raw, frame_bytes) == frame_bytes; j++) {
            mic_downmix(raw, ch, pcm);
            if (test) {
                float v = level(pcm);
                if (v > peak) peak = v;
                continue;
            }
            float f[SAMPLES];
            for (int i = 0; i < SAMPLES; i++) f[i] = pcm[i] / 32768.0f;
            mic_gain(f, cfg_int("TOTK_COOP_MIC_GAIN"));
            int active = voice_gate(f, cfg_int("TOTK_COOP_THRESHOLD"), &tail, cfg_bool("TOTK_COOP_GATE"));
            if (automatic && !manual && !active) continue;
            view->mic = 1;
            (void)mic_process(f, cfg_bool("TOTK_COOP_AGC"), cfg_bool("TOTK_COOP_COMPRESSOR"), &mic_proc);
            for (int i = 0; i < SAMPLES; i++) {
                float v = f[i] * 32768.0f;
                int s = (int)(v + (v >= 0 ? .5f : -.5f));
                if (s > 32767) s = 32767;
                else if (s < -32768) s = -32768;
                pcm[i] = (opus_int16)s;
            }
            Packet p = {.to = to};
            p.n = opus_encode(encoder, pcm, SAMPLES, p.data, MAX_BYTES);
            if (p.n > 0) {
                plat_mutex_lock(&lk);
                append(&outgoing, p);
                plat_mutex_unlock(&lk);
            }
        }
    }
    CoopTag tags[COOP_PLAYERS];
    static char spoke[COOP_PLAYERS];   // the channel of the last thing each said
    int proximity = cfg_bool("TOTK_COOP_PROXIMITY"), n = enabled ? coop_player_tags(tags, COOP_PLAYERS) : 0;
    for (int i = 0; i < COOP_PLAYERS; i++) {
        if (enabled && rx[i].n) spoke[i] = rx[i].frames[rx[i].n - 1].to;
        int near = spoke[i] == CHAT_LOCAL || (proximity && (!spoke[i] || spoke[i] == CHAT_ALL));   // a private word carries any way
        float volume = near ? 0 : gain[i];
        for (int j = 0; j < n; j++) if (tags[j].id == i) {
            float d = tags[j].dist;
            if (d >= 0 && d < CHAT_HEAR_M) volume = gain[i] * (d <= 10 ? 1 : (CHAT_HEAR_M-d)/(CHAT_HEAR_M-10));
        }
        if (!enabled || volume <= 0) {
            speaking[i] = 0;
            if (speaker[i]) SDL_DestroyAudioStream(speaker[i]), speaker[i] = NULL;
            if (decoder[i]) opus_decoder_destroy(decoder[i]), decoder[i] = NULL;
            continue;
        }
        if (speaker[i]) SDL_SetAudioStreamGain(speaker[i], volume);
        if (!rx[i].n) continue;
        if (!decoder[i]) decoder[i] = opus_decoder_create(RATE, 1, &err);
        if (!speaker[i]) speaker[i] = device(output, 1);
        if (!decoder[i] || !speaker[i]) continue;
        SDL_SetAudioStreamGain(speaker[i], volume);
        for (int j = 0; j < rx[i].n; j++) {
            Packet *p = &rx[i].frames[j];
            if (opus_decode(decoder[i], p->data, p->n, pcm, SAMPLES, 0) != SAMPLES) continue;
            if (level(pcm) > .015f) speaking[i] = plat_now_ms() + 300;
            if (SDL_GetAudioStreamQueued(speaker[i]) > 10 * (int)sizeof pcm) SDL_ClearAudioStream(speaker[i]);
            SDL_PutAudioStreamData(speaker[i], pcm, sizeof pcm);
        }
    }
    return view->count || view->mic || view->to[0];
}
