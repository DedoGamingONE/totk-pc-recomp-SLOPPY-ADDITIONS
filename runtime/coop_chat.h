#pragma once
#include <stddef.h>
#include <stdint.h>
void coop_forget(int id);
void coop_monitor(int active);
float coop_peak(void);
int coop_speaking(int id);
void coop_mix(int id, float gain);
int coop_self(void);
int coop_mark(int kind);
int coop_marks(float xyz[][3], int *owners, int *kind);
int coop_request(int id, char action);
int coop_requested(int id);
int coop_destination(void);
int coop_graph(int id, float *out);
int coop_retrying(void);
int coop_devices(int recording, char names[][256], int max);
// Who a message or a spoken word goes to, the third character of its line: everyone (a space), those near enough to hear it
// (CHAT_LOCAL; the receiver leaves out what is said too far away), the speaker's team (CHAT_TEAM; so do the other teams' games),
// or one player ('0' to '4', which nobody else is sent).
enum { CHAT_ALL = ' ', CHAT_LOCAL = 'l', CHAT_TEAM = 't', CHAT_HEAR_M = 60 };
enum { QUICK_UP = 1, QUICK_DOWN = 2, QUICK_SEND = 4, QUICK_LEAVE = 8, QUICK_MESSAGES = 8 };
extern const char *const coop_quick_message[QUICK_MESSAGES];
enum { CHAT_KEY_OPEN, CHAT_KEY_LOCAL, CHAT_KEY_PRIVATE, CHAT_KEY_TEAM, CHAT_KEY_QUICK, CHAT_KEYS };   // quick: the list of ready-made messages
typedef struct { char text[5][176], to[80]; int count, mic, typing, quick; } CoopChat;   // to: who is spoken to, "" where that is not worth a line
int coop_chat_ready(void);                               // somebody is there to talk to
void coop_chat_keys(const uint8_t down[CHAT_KEYS], int act);   // the input thread, each poll
void coop_chat_press(int key);                           // for tests: as if that key went down
int coop_chat_typing(void);                              // 1: a message is being typed over the game; 2: and takes keys
int coop_chat_quick(void);                               // the list is open: the chosen message + 1; else 0
void coop_chat_quick_keys(int down);                     // the input thread, each poll: what is held of QUICK_*
void coop_chat_close(void);
char coop_chat_channel(void);
void coop_chat_set_channel(char to);
void coop_chat_send(const char *msg);
void coop_chat_receive(const char *line);
size_t coop_chat_take(char *out, size_t cap, int id);
int coop_chat_frame(CoopChat *view);
void coop_chat_reset(void);
void coop_message(const char *from, const char *text);   // only shown here
int coop_emote_request(int gesture);
int coop_emote_state(int id);
int coop_emote_wheel_active(void);
const char *coop_emote_name(int gesture);
void coop_emote_tick(void);
#include "coop_trade.h"
struct Cpu;
typedef struct { unsigned txid; int peer, state, qty; char item[TRADE_NAME]; } CoopTradeView;
int coop_social_send(const char *command);
void coop_trade_receive(int id, const char *s);
int coop_trade_materials(int index, char name[64], int *count);   // one; walks the pouch up to it
typedef struct { char name[64]; int count; } CoopMaterial;
int coop_trade_list(CoopMaterial *out, int max);   // all of them in one walk (each entry takes the game data's lock twice)
int coop_trade_offer(int peer, const char *item, int qty);
int coop_trade_action(unsigned txid, char action);
void coop_trade_tick(struct Cpu *c);   // the game thread
int coop_trade_views(CoopTradeView *out, int max);
