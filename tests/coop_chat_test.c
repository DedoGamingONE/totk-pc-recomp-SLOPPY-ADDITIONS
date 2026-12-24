// Exercise the room codec and queues without opening a physical audio device.
// Compile against the runtime SDL3 and Opus dependencies with -Iruntime.
#include <assert.h>
#include <SDL3/SDL.h>
static bool keys[SDL_SCANCODE_COUNT];
static const bool *test_keys(int *count) { (void)count; return keys; }
#define SDL_GetKeyboardState test_keys
#include "coop_chat.c"

static float player_pos[3] = {10, 20, 30};
static int player_life = 8;
int game_player_pos(float xyz[3]) { xyz[0]=player_pos[0]; xyz[1]=player_pos[1]; xyz[2]=player_pos[2]; return 1; }
int game_player_life(int *quarters, int *maximum) { *quarters = player_life; if (maximum) *maximum = 8; return 1; }
int coop_death_active(void) { return 0; }
unsigned coop_down_token(void) { return 0; }
void rt_log(const char *fmt, ...) { (void)fmt; }
static int trade_rx;
static char trade_line[128];
void coop_trade_receive(int id, const char *s) { trade_rx = id + 1; snprintf(trade_line, sizeof trade_line, "%s", s); }
int coop_self(void) { return 2; }
int coop_own_map_pos(float xyz[3]) { return game_player_pos(xyz); }
static int own_team, their_team;
int coop_player_team(int id) { return id == coop_self() ? own_team : their_team; }
int coop_team_mate(int id) { return id != coop_self() && own_team && own_team == their_team; }
const char *coop_team_name(int team) { return team ? "Red" : ""; }
static int menu, proximity, blocked;
void input_block(int on) { blocked = on; }
const char *cfg_get(const char *key) { (void)key; return NULL; }
static float distance;
static int enabled, focus = 1, count = 2;
static int threshold = 3, mic_gain_pct = 100, agc = 1, compressor = 1, activation, gate;
static const char *input_name = "", *output_name = "";
static unsigned version;
unsigned cfg_version(void) { return version; }
const char *cfg_value(const char *key) { return !strcmp(key, "TOTK_COOP_MIC") ? input_name : output_name; }
int coop_net_state(int *players) { *players = count; return COOP_NET_ONLINE; }
int cfg_int(const char *key) {
    if (!strcmp(key, "TOTK_COOP_THRESHOLD")) return threshold;
    if (!strcmp(key, "TOTK_COOP_MIC_GAIN")) return mic_gain_pct;
    return 0;
}
int cfg_bool(const char *key) {
    if (!strcmp(key, "TOTK_COOP_VOICE")) return enabled;
    if (!strcmp(key, "TOTK_COOP_PROXIMITY")) return proximity;
    if (!strcmp(key, "TOTK_COOP_AGC")) return agc;
    if (!strcmp(key, "TOTK_COOP_COMPRESSOR")) return compressor;
    if (!strcmp(key, "TOTK_COOP_ACTIVATION")) return activation;
    if (!strcmp(key, "TOTK_COOP_GATE")) return gate;
    return 0;
}
int menu_is_open(void) { return menu; }
int ikb_foreground(void) { return focus; }
int coop_player_tags(CoopTag *tags, int max) { (void)max; if (!proximity) return 0; tags[0] = (CoopTag){.id=2,.dist=distance}; return 1; }
void plat_mutex_lock(PlatMutex *m) { (void)m; }
void plat_mutex_unlock(PlatMutex *m) { (void)m; }
uint64_t plat_now_ns(void) { return SDL_GetTicksNS(); }

int main(void) {
    assert(SDL_SetHintWithPriority(SDL_HINT_AUDIO_DRIVER, "dummy", SDL_HINT_OVERRIDE));
    assert(SDL_Init(SDL_INIT_AUDIO));
    assert(!strcmp(SDL_GetCurrentAudioDriver(), "dummy"));
    // Channel downmix: a mono mic on one channel of a stereo Windows interface keeps full scale.
    opus_int16 raw[SAMPLES * 2], mono[SAMPLES];
    for (int i = 0; i < SAMPLES; i++) raw[2*i] = 32767, raw[2*i+1] = 0;
    mic_downmix(raw, 2, mono);
    assert(mono[0] == 32767 && mono[SAMPLES-1] == 32767);
    for (int i = 0; i < SAMPLES; i++) raw[2*i] = 0, raw[2*i+1] = -20000;
    mic_downmix(raw, 2, mono);
    assert(mono[0] == -20000 && mono[SAMPLES-1] == -20000);
    float samples[SAMPLES];
    int tail = 0;
    for (int i=0; i<SAMPLES; i++) samples[i] = 80 / 32768.0f;
    assert(!voice_gate(samples, 3, &tail, 1) && fabsf(samples[0] - 10 / 32768.0f) < 1e-5f);
    for (int i=0; i<SAMPLES; i++) samples[i] = 2000 / 32768.0f;
    assert(voice_gate(samples, 3, &tail, 1) && fabsf(samples[0] - 2000 / 32768.0f) < 1e-5f);
    memset(samples, 0, sizeof samples);
    for (int i=0; i<14; i++) assert(voice_gate(samples, 3, &tail, 0));
    assert(!voice_gate(samples, 3, &tail, 0));
    // Manual gain, limiter, auto gain and compressor.
    float buf[SAMPLES];
    MicProc st = {1, 0};
    for (int i = 0; i < SAMPLES; i++) buf[i] = .5f;
    mic_gain(buf, 400);
    assert(fabsf(buf[0] - 2.0f) < .001f);
    float pk = mic_process(buf, 0, 0, &st);
    assert(fabsf(pk - .95f) < .001f && fabsf(buf[0] - .95f) < .001f);
    MicProc quiet = {1, 0};
    for (int k = 0; k < 100; k++) {
        for (int i = 0; i < SAMPLES; i++) buf[i] = .01f;
        mic_process(buf, 1, 0, &quiet);
    }
    double e = 0;
    for (int i = 0; i < SAMPLES; i++) e += (double)buf[i] * buf[i];
    assert(sqrt(e / SAMPLES) > .06 && sqrt(e / SAMPLES) < .14);
    MicProc loud = {1, 0};
    for (int k = 0; k < 40; k++) {
        for (int i = 0; i < SAMPLES; i++) buf[i] = .4f;
        mic_process(buf, 1, 0, &loud);
    }
    e = 0;
    for (int i = 0; i < SAMPLES; i++) e += (double)buf[i] * buf[i];
    assert(sqrt(e / SAMPLES) < .15);
    float uncomp[SAMPLES], comp[SAMPLES];
    for (int i = 0; i < SAMPLES; i++) uncomp[i] = comp[i] = .8f;
    MicProc c0 = {1, 0}, c1 = {1, 0};
    mic_process(uncomp, 0, 0, &c0);
    mic_process(comp, 0, 1, &c1);
    assert(fabsf(comp[SAMPLES - 1]) < fabsf(uncomp[SAMPLES - 1]));
    CoopChat view;
    char line[2048];
    coop_chat_send("hello");
    assert(coop_chat_take(line, sizeof line, 2) == 9 && !strcmp(line, "!2 hello\n"));
    coop_chat_send("no\nextra");
    assert(!coop_chat_take(line, sizeof line, 2));
    coop_chat_receive("!3 hello");
    assert(coop_chat_frame(&view) && view.count == 2);
    keys[SDL_SCANCODE_RCTRL] = true;
    coop_chat_frame(&view);
    assert(!mic);
    char inputs[8][256], outputs[8][256];
    assert(coop_devices(1, inputs, 8) > 0 && coop_devices(0, outputs, 8) > 0);
    input_name = "missing microphone";
    output_name = outputs[0];
    enabled = 1;
    coop_chat_frame(&view);
    assert(!mic && view.mic == -1);
    input_name = inputs[0];
    version++;
    coop_chat_frame(&view);
    assert(view.mic == 1 && mic);
    SDL_Delay(100);
    coop_chat_frame(&view);
    size_t n = coop_chat_take(line, sizeof line, 2);
    assert(n && line[0] == '@' && line[1] == '2');
    line[n] = 0;
    *strchr(line, '\n') = 0;
    coop_chat_receive("@2 za");
    assert(!incoming[2].n);
    coop_chat_receive(line);
    assert(incoming[2].n == 1);
    focus = 0;
    coop_chat_frame(&view);
    assert(!mic && !encoder && decoder[2] && speaker[2]);
    coop_mix(2, 0);
    coop_chat_frame(&view);
    assert(!speaker[2]);
    coop_mix(2, 1.5f);
    proximity = 1;
    distance = 35;
    coop_chat_receive(line);
    coop_chat_frame(&view);
    assert(speaker[2] && SDL_GetAudioStreamGain(speaker[2]) == .75f);
    distance = 60;
    coop_chat_frame(&view);
    assert(!speaker[2]);
    proximity = 0;
    coop_chat_receive(line);
    coop_chat_frame(&view);
    assert(speaker[2]);
    output_name = "missing speakers";
    version++;
    coop_chat_frame(&view);
    assert(!speaker[2]);
    menu = 1;
    focus = 1;
    coop_monitor(1);
    coop_chat_frame(&view);
    SDL_Delay(100);
    coop_chat_frame(&view);
    assert(mic && !outgoing.n && coop_peak() >= 0);
    menu = 0;
    focus = 0;
    coop_chat_frame(&view);
    assert(!mic && coop_peak() < 0);
    assert(coop_mark(2));
    assert(coop_chat_take(line, sizeof line, 2) && !strcmp(line,"%2 M2 10.0 20.0 30.0\n"));
    float pts[5][3]; int ids[5], types[5];
    coop_chat_receive("%3 M1 nan 0 0");
    assert(coop_marks(pts,ids,types)==1);
    coop_chat_receive("%3 M1 5 6 7");
    assert(coop_marks(pts,ids,types)==2);
    assert(coop_request(3,'R'));
    assert(coop_chat_take(line,sizeof line,2));
    coop_chat_receive("%4 A2 00000001");
    assert(coop_destination()==-1);
    coop_chat_receive("%3 A2 00000001");
    assert(coop_destination()==3 && coop_destination()==-1);
    coop_chat_receive("%3 R2 0000000a");
    assert(coop_requested(3) && coop_request(3,'D'));
    assert(coop_chat_take(line,sizeof line,2) && !strcmp(line,"%2 D3 0000000a\n"));
    // Emotes: send, receive, cancel on movement and damage.
    assert(coop_emote_request(1));
    coop_emote_tick();
    assert(coop_chat_take(line, sizeof line, 2) && !strcmp(line, "%2 G0 1\n"));
    coop_chat_receive("%3 G0 4");
    assert(coop_emote_state(3) == 4 && coop_emote_state(2) == 0);
    coop_chat_receive("%3 G0 0");
    assert(coop_emote_state(3) == 0);
    assert(coop_emote_request(2));
    coop_emote_tick();
    assert(coop_chat_take(line, sizeof line, 2) && !strcmp(line, "%2 G0 2\n"));
    player_pos[0] = 12;   // more than 1.5 m: the gesture is cancelled
    coop_emote_tick();
    assert(coop_chat_take(line, sizeof line, 2) && !strcmp(line, "%2 G0 0\n"));
    player_pos[0] = 10;
    assert(coop_emote_request(3));
    coop_emote_tick();
    assert(coop_chat_take(line, sizeof line, 2) && !strcmp(line, "%2 G0 3\n"));
    player_life = 7;      // damage cancels too
    coop_emote_tick();
    assert(coop_chat_take(line, sizeof line, 2) && !strcmp(line, "%2 G0 0\n"));
    player_life = 8;
    assert(!coop_emote_request(6) && !strcmp(coop_emote_name(5), "Laugh") && !strcmp(coop_emote_name(0), ""));
    coop_chat_receive("%3 T2 A 0000abcd");
    assert(trade_rx == 4 && !strcmp(trade_line, "T2 A 0000abcd"));
    coop_chat_receive("%3 T2 O 0000abcd 1 Item_Ore_A");
    assert(trade_rx == 4 && !strcmp(trade_line, "T2 O 0000abcd 1 Item_Ore_A"));
    // Channels: local is heard only near its speaker, private goes to one player, and the keys change between them.
    proximity = 1, distance = 10, focus = 1, count = 2;
    coop_chat_frame(&view);
    assert(coop_chat_ready() && coop_chat_channel() == CHAT_ALL && !view.to[0]);
    uint8_t up[CHAT_KEYS] = {0}, local[CHAT_KEYS] = {[CHAT_KEY_LOCAL] = 1}, one[CHAT_KEYS] = {[CHAT_KEY_PRIVATE] = 1}, open[CHAT_KEYS] = {[CHAT_KEY_OPEN] = 1};
    coop_chat_keys(local, 1), coop_chat_keys(local, 1);   // held: one press
    assert(coop_chat_channel() == CHAT_LOCAL);
    coop_chat_send("near");
    assert(coop_chat_take(line, sizeof line, 1) && !strcmp(line, "!1lnear\n"));
    coop_chat_keys(up, 1), coop_chat_keys(local, 1);
    assert(coop_chat_channel() == CHAT_ALL);
    coop_chat_keys(up, 1), coop_chat_keys(one, 1);
    assert(coop_chat_channel() == '2');
    coop_chat_frame(&view);
    assert(strstr(view.to, "Talking only to"));
    coop_chat_send("secret");
    coop_forget(2);                                       // they left: nobody gets it, and the channel is everyone's again
    assert(!coop_chat_take(line, sizeof line, 1) && coop_chat_channel() == CHAT_ALL);
    coop_chat_keys(up, 1), coop_chat_keys(one, 1), coop_chat_keys(up, 1), coop_chat_keys(one, 1);
    assert(coop_chat_channel() == CHAT_ALL);              // after the last player: everyone
    coop_chat_keys(up, 0), coop_chat_keys(local, 0), coop_chat_keys(local, 1);
    assert(coop_chat_channel() == CHAT_ALL);              // pressed in the menu: not a press in play
    int before = history.count = 0;
    distance = 70, coop_chat_receive("!2lfar");
    assert(history.count == before);
    distance = 20, coop_chat_receive("!2lnear");
    assert(history.count == 1 && strstr(history.text[0], "(local)"));
    coop_chat_receive("!24wrong"), coop_chat_receive("!2xwrong"), coop_chat_receive("%2lM0");
    assert(history.count == 1);
    coop_chat_receive("!22mine");                         // this player is number 2 here
    assert(history.count == 2 && strstr(history.text[1], "(to you)"));
    // Team chat: only in a team, only from it, and over with it.
    uint8_t mates[CHAT_KEYS] = {[CHAT_KEY_TEAM] = 1};
    history.count = 0;
    coop_chat_keys(up, 1), coop_chat_keys(mates, 1);
    assert(coop_chat_channel() == CHAT_ALL && history.count == 1 && strstr(history.text[0], "no team"));
    own_team = 1, their_team = 2, coop_chat_receive("!3tnot ours");
    assert(history.count == 1);
    their_team = 1, distance = 500, coop_chat_receive("!3tours"), coop_chat_receive("%3tM0");
    assert(history.count == 2 && strstr(history.text[1], "(team)"));
    coop_chat_keys(up, 1), coop_chat_keys(mates, 1);
    assert(coop_chat_channel() == CHAT_TEAM);
    coop_chat_send("go");
    assert(coop_chat_take(line, sizeof line, 1) && !strcmp(line, "!1tgo\n"));
    own_team = 0, coop_chat_frame(&view);
    assert(coop_chat_channel() == CHAT_ALL);
    coop_chat_keys(up, 1), coop_chat_keys(open, 1);
    assert(coop_chat_typing() == 1 && blocked == 1);
    coop_chat_keys(open, 0);
    assert(coop_chat_typing() == 1);                      // the key is still down: not yet
    coop_chat_keys(up, 0);
    assert(coop_chat_typing() == 2);
    menu = 1, coop_chat_frame(&view);
    assert(!coop_chat_typing() && !blocked);
    menu = 0, coop_chat_frame(&view);
    // The ready-made messages: a direction held since before the list opened, or held on, is one press; both ends wrap.
    uint8_t list[CHAT_KEYS] = {[CHAT_KEY_QUICK] = 1};
    while (coop_chat_take(line, sizeof line, 1)) {}
    coop_chat_quick_keys(QUICK_UP), coop_chat_keys(up, 1), coop_chat_keys(list, 1);
    assert(coop_chat_quick() == 1 && blocked && !coop_chat_typing());
    coop_chat_quick_keys(QUICK_UP);
    assert(coop_chat_quick() == 1);
    coop_chat_quick_keys(0), coop_chat_quick_keys(QUICK_UP), coop_chat_quick_keys(QUICK_UP);
    assert(coop_chat_quick() == QUICK_MESSAGES);
    coop_chat_quick_keys(0), coop_chat_quick_keys(QUICK_DOWN), coop_chat_quick_keys(0), coop_chat_quick_keys(QUICK_DOWN);
    assert(coop_chat_quick() == 2 && coop_chat_frame(&view) && view.quick == 2 && *view.to);
    coop_chat_keys(up, 1), coop_chat_keys(open, 1);
    assert(!coop_chat_typing());                          // not both at once
    coop_chat_quick_keys(QUICK_SEND);
    assert(!coop_chat_quick() && !blocked && coop_chat_take(line, sizeof line, 1) && !strcmp(line, "!1 Come here\n"));
    coop_chat_keys(up, 1), coop_chat_keys(list, 1), coop_chat_quick_keys(0), coop_chat_quick_keys(QUICK_LEAVE);
    assert(!coop_chat_quick() && !blocked && !coop_chat_take(line, sizeof line, 1));
    coop_chat_quick_keys(0), coop_chat_quick_keys(QUICK_SEND);
    assert(!coop_chat_take(line, sizeof line, 1));        // closed: A belongs to the game
    coop_chat_keys(up, 1), coop_chat_keys(list, 1), menu = 1, coop_chat_frame(&view);
    assert(!coop_chat_quick() && !blocked);
    menu = proximity = 0, focus = 0;
    count = 1;
    coop_chat_frame(&view);
    assert(!speaker[2] && !decoder[2]);
    coop_chat_reset();
    SDL_Quit();
    puts("Room chat, dummy microphone, Opus round trip and focus release passed");
}
