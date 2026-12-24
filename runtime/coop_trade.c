// Material trades, game-thread side: durable ledger, inventory changes and
// outbox. Network lines arrive through coop_trade_receive on a socket thread;
// the menu calls coop_trade_offer / coop_trade_action on the render thread.
// All trade state and the outbox are guarded by tr_lock. coop_social_send is
// always called after dropping that lock, never while holding it.
#include "coop_trade.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cfg.h"
#include "coop_actors.h"
#include "coop_chat.h"
#include "coop_game.h"
#include "coop_player.h"
#include "host.h"

static PlatMutex tr_lock = PLAT_MUTEX_INIT;
static struct {
    int ready, n, nout;
    char path[1024];
    Trade t[TRADE_MAX];
    char outbox[8][128];
} tr;

static int trade_find_locked(unsigned txid) {
    for (int i = 0; i < tr.n; i++)
        if (tr.t[i].txid == txid) return i;
    return -1;
}

static void trade_remove_locked(int i) {
    if (i < 0 || i >= tr.n) return;
    memmove(&tr.t[i], &tr.t[i + 1], (size_t)(tr.n - i - 1) * sizeof tr.t[0]);
    tr.n--;
}

static void trade_save_locked(void) {
    if (!tr.path[0]) return;
    FILE *f = fopen(tr.path, "w");
    if (!f) return;
    for (int i = 0; i < tr.n; i++) {
        const Trade *t = &tr.t[i];
        if (t->state == TRADE_OUT_DEDUCTED || t->state == TRADE_OUT_DONE || t->state == TRADE_IN_DONE)
            fprintf(f, "tx %08x %d %d %d %s\n", t->txid, t->peer, t->state, t->qty, t->item);
    }
    fclose(f);
}

static void trade_ensure_locked(void) {
    if (tr.ready) return;
    tr.ready = 1;
    snprintf(tr.path, sizeof tr.path, "%s/coop-trades.txt", rt_config()->profile);
    FILE *f = fopen(tr.path, "r");
    if (!f) return;
    char line[160];
    while (fgets(line, sizeof line, f) && tr.n < TRADE_MAX) {
        unsigned txid = 0;
        int peer = -1, state = 0, qty = 0;
        char item[TRADE_NAME] = "";
        if (sscanf(line, "tx %x %d %d %d %47s", &txid, &peer, &state, &qty, item) != 5) continue;
        if (!trade_txid_valid(txid) || peer < 0 || peer > 4 || !trade_qty_valid(qty) || !trade_item_valid(item)) continue;
        if (state != TRADE_OUT_DEDUCTED && state != TRADE_OUT_DONE && state != TRADE_IN_DONE) continue;
        Trade *t = &tr.t[tr.n++];
        memset(t, 0, sizeof *t);
        t->txid = txid, t->peer = peer, t->state = state, t->qty = qty;
        snprintf(t->item, sizeof t->item, "%s", item);
    }
    fclose(f);
    if (tr.n) rt_log("coop: trades: loaded %d pending or completed records", tr.n);
}

static void trade_trim_locked(void) {
    while (tr.n >= TRADE_MAX) {
        int oldest = -1;
        for (int i = 0; i < tr.n; i++) {
            int s = tr.t[i].state;
            if (s == TRADE_OUT_DEDUCTED || s == TRADE_OUT_REFUND || s == TRADE_IN_COMMIT || s == TRADE_IN_VERIFY) continue;
            if (oldest < 0 || tr.t[i].at < tr.t[oldest].at) oldest = i;
        }
        if (oldest < 0) break;
        trade_remove_locked(oldest);
    }
}

static int trade_active_count_locked(void) {
    int n = 0;
    for (int i = 0; i < tr.n; i++) {
        int s = tr.t[i].state;
        if (s != TRADE_OUT_DONE && s != TRADE_IN_DONE) n++;
    }
    return n;
}

static void trade_outbox_locked(const char *line) {
    if (!line || !*line) return;
    if (tr.nout >= (int)(sizeof tr.outbox / sizeof tr.outbox[0])) {
        rt_log("coop: trades: outbox full, dropping '%s'", line);
        return;
    }
    snprintf(tr.outbox[tr.nout++], sizeof tr.outbox[0], "%s", line);
}

static int trade_send_locked(int peer, char op, unsigned txid, int qty, const char *item) {
    char line[128];
    if (!trade_format(line, sizeof line, peer, op, txid, qty, item)) return 0;
    trade_outbox_locked(line);
    return 1;
}

// Stackable materials live in the pouch material arrays (name and StockNum).
// Returns the total count, -1 when the material arrays are unreadable.
static int trade_material_count(const char *item) {
    uint32_t names = game_flag_hash("Pouch.Material.Content.Name");
    uint32_t counts = game_flag_hash("Pouch.Material.Content.StockNum");
    char nm[64];
    int seen = 0, total = 0;
    for (int i = 0; i < 400; i++) {
        if (!game_str_array_get(names, i, nm)) break;
        seen = 1;
        if (strcmp(nm, item)) continue;
        int32_t c = 0;
        if (!game_int_array_get(counts, i, &c)) return -1;
        if (c > 0) total += c;
    }
    return seen ? total : -1;
}

static int trade_take_material(const char *item, int qty) {
    uint32_t names = game_flag_hash("Pouch.Material.Content.Name");
    uint32_t counts = game_flag_hash("Pouch.Material.Content.StockNum");
    char nm[64];
    for (int i = 0; i < 400; i++) {
        if (!game_str_array_get(names, i, nm)) break;
        if (strcmp(nm, item)) continue;
        int32_t c = 0;
        if (!game_int_array_get(counts, i, &c) || c < qty) return 0;
        int32_t left = c - qty;
        if (!game_int_array_set(counts, i, left)) return 0;
        if (!left && !game_str_array_set(names, i, "")) rt_log("coop: trades: could not clear empty material slot %d", i);
        return 1;
    }
    return 0;
}

int coop_trade_list(CoopMaterial *out, int max) {
    uint32_t names = game_flag_hash("Pouch.Material.Content.Name");
    uint32_t counts = game_flag_hash("Pouch.Material.Content.StockNum");
    int n = 0;
    for (int i = 0; i < 400 && n < max; i++) {
        int32_t c = 0;
        if (!game_str_array_get(names, i, out[n].name)) break;
        if (!out[n].name[0] || !trade_item_valid(out[n].name) || !game_int_array_get(counts, i, &c) || c <= 0) continue;
        out[n++].count = c;
    }
    return n;
}

int coop_trade_materials(int index, char name[64], int *count) {
    if (index < 0 || !name || !count) return 0;
    uint32_t names = game_flag_hash("Pouch.Material.Content.Name");
    uint32_t counts = game_flag_hash("Pouch.Material.Content.StockNum");
    char nm[64];
    int seen = 0;
    for (int i = 0; i < 400; i++) {
        if (!game_str_array_get(names, i, nm)) break;
        int32_t c = 0;
        if (!nm[0] || !trade_item_valid(nm) || !game_int_array_get(counts, i, &c) || c <= 0) continue;
        if (seen++ == index) {
            snprintf(name, 64, "%s", nm);
            *count = c;
            return 1;
        }
    }
    return 0;
}

int coop_trade_offer(int peer, const char *item, int qty) {
    if (!cfg_bool("TOTK_COOP_TRADING") || peer < 0 || peer > 4 || peer == coop_self() || !trade_item_valid(item) ||
        !trade_qty_valid(qty))
        return 0;
    int players = 0, me = coop_self();
    if (coop_net_state(&players) != COOP_NET_ONLINE || players < 2 || me < 0 || !coop_player_seen(peer)) {
        rt_log("coop: trade offer refused: offline or player %d not seen (players %d, me %d, seen %d)", peer, players, me,
               coop_player_seen(peer));
        return 0;
    }
    int have = trade_material_count(item);
    if (have < qty) {
        rt_log("coop: trade offer refused: only %d of %s", have, item);
        return 0;
    }
    uint64_t now = plat_now_ms();
    plat_mutex_lock(&tr_lock);
    trade_ensure_locked();
    if (trade_active_count_locked() >= TRADE_ACTIVE_MAX) {
        rt_log("coop: trade offer refused: too many active trades");
        plat_mutex_unlock(&tr_lock);
        return 0;
    }
    trade_trim_locked();
    unsigned txid = 0;
    for (unsigned tries = 0; tries < 32 && !txid; tries++) {
        uint32_t r = 0;
        if (!plat_random(&r, sizeof r)) r = (uint32_t)(now * 2654435761u);
        unsigned cand = trade_new_txid(r, now, tries + 1);
        if (trade_find_locked(cand) < 0) txid = cand;
    }
    if (!txid || tr.n >= TRADE_MAX) {
        rt_log("coop: trade offer refused: txid %08x, journal entries %d", txid, tr.n);
        plat_mutex_unlock(&tr_lock);
        return 0;
    }
    Trade *t = &tr.t[tr.n++];
    memset(t, 0, sizeof *t);
    t->txid = txid, t->peer = peer, t->state = TRADE_OUT_OFFERED, t->qty = qty, t->at = now;
    snprintf(t->item, sizeof t->item, "%s", item);
    trade_send_locked(peer, 'O', txid, qty, item);
    rt_log("coop: trade %08x: offering %s x%d to player %d", txid, item, qty, peer);
    plat_mutex_unlock(&tr_lock);
    return 1;
}

int coop_trade_action(unsigned txid, char action) {
    if (!cfg_bool("TOTK_COOP_TRADING") || !trade_txid_valid(txid)) return 0;
    int ok = 0;
    uint64_t now = plat_now_ms();
    plat_mutex_lock(&tr_lock);
    trade_ensure_locked();
    int i = trade_find_locked(txid);
    if (i >= 0) {
        Trade *t = &tr.t[i];
        if (action == 'A' && t->state == TRADE_IN_OFFERED) {
            t->state = TRADE_IN_ACCEPTED, t->at = now;
            trade_send_locked(t->peer, 'A', txid, 0, NULL);
            ok = 1;
        } else if (action == 'C' && t->state == TRADE_OUT_ACCEPTED) {
            t->state = TRADE_OUT_CONFIRM, t->at = now;
            ok = 1;
        } else if (action == 'D' &&
                   (t->state == TRADE_OUT_OFFERED || t->state == TRADE_OUT_ACCEPTED || t->state == TRADE_IN_OFFERED ||
                    t->state == TRADE_IN_ACCEPTED)) {
            trade_send_locked(t->peer, 'D', txid, 0, NULL);
            trade_remove_locked(i);
            ok = 1;
        }
    }
    plat_mutex_unlock(&tr_lock);
    return ok;
}

int coop_trade_views(CoopTradeView *out, int max) {
    if (!out || max <= 0) return 0;
    int n = 0;
    plat_mutex_lock(&tr_lock);
    trade_ensure_locked();
    for (int i = 0; i < tr.n && n < max; i++) {
        const Trade *t = &tr.t[i];
        if (t->state == TRADE_OUT_DONE || t->state == TRADE_IN_DONE) continue;
        out[n].txid = t->txid, out[n].peer = t->peer, out[n].state = t->state, out[n].qty = t->qty;
        snprintf(out[n].item, sizeof out[n].item, "%s", t->item);
        n++;
    }
    plat_mutex_unlock(&tr_lock);
    return n;
}

void coop_trade_receive(int id, const char *s) {
    if (!cfg_bool("TOTK_COOP_TRADING")) return;
    int to = -1, qty = 0;
    char op = 0, item[TRADE_NAME] = "";
    unsigned txid = 0;
    if (!trade_parse(s, id, &to, &op, &txid, &qty, item)) return;
    uint64_t now = plat_now_ms();
    plat_mutex_lock(&tr_lock);
    trade_ensure_locked();
    int i = trade_find_locked(txid);
    if (op == 'O') {
        if (i < 0 && trade_active_count_locked() < TRADE_ACTIVE_MAX) {
            trade_trim_locked();
            if (tr.n < TRADE_MAX) {
                Trade *t = &tr.t[tr.n++];
                memset(t, 0, sizeof *t);
                t->txid = txid, t->peer = id, t->state = TRADE_IN_OFFERED, t->qty = qty, t->at = now;
                snprintf(t->item, sizeof t->item, "%s", item);
                rt_log("coop: trade %08x: player %d offers %s x%d", txid, id, item, qty);
            }
        }
    } else if (op == 'A') {
        if (i >= 0 && tr.t[i].peer == id && tr.t[i].state == TRADE_OUT_OFFERED) {
            tr.t[i].state = TRADE_OUT_ACCEPTED, tr.t[i].at = now;
            rt_log("coop: trade %08x: player %d accepted the offer (confirm to send)", txid, id);
        }
    } else if (op == 'D') {
        if (i >= 0 && tr.t[i].peer == id &&
            (tr.t[i].state == TRADE_OUT_OFFERED || tr.t[i].state == TRADE_OUT_ACCEPTED ||
             tr.t[i].state == TRADE_IN_OFFERED || tr.t[i].state == TRADE_IN_ACCEPTED)) {
            rt_log("coop: trade %08x: declined or withdrawn by player %d", txid, id);
            trade_remove_locked(i);
        }
    } else if (op == 'C') {
        if (i >= 0 && tr.t[i].peer == id) {
            if (tr.t[i].state == TRADE_IN_ACCEPTED) {
                tr.t[i].state = TRADE_IN_COMMIT, tr.t[i].at = now;
                rt_log("coop: trade %08x: player %d confirmed, adding %s x%d", txid, id, tr.t[i].item, tr.t[i].qty);
            } else if (tr.t[i].state == TRADE_IN_DONE) {
                trade_send_locked(id, 'R', txid, 0, NULL);
            } else if (tr.t[i].state == TRADE_IN_OFFERED) {
                trade_send_locked(id, 'F', txid, 0, NULL);
            }
        } else {
            trade_send_locked(id, 'F', txid, 0, NULL);
        }
    } else if (op == 'R') {
        if (i >= 0 && tr.t[i].peer == id && tr.t[i].state == TRADE_OUT_DEDUCTED) {
            tr.t[i].state = TRADE_OUT_DONE, tr.t[i].at = now;
            rt_log("coop: trade %08x with player %d complete", txid, id);
            trade_save_locked();
        }
    } else if (op == 'F') {
        if (i >= 0 && tr.t[i].peer == id) {
            if (tr.t[i].state == TRADE_OUT_DEDUCTED) {
                tr.t[i].state = TRADE_OUT_REFUND, tr.t[i].at = now, tr.t[i].before = -2, tr.t[i].next_query = now;
                rt_log("coop: trade %08x: player %d could not take the items, returning them", txid, id);
            } else if (tr.t[i].state == TRADE_OUT_OFFERED || tr.t[i].state == TRADE_OUT_ACCEPTED) {
                trade_remove_locked(i);
            }
        }
    } else if (op == 'Q') {
        if (i >= 0 && tr.t[i].peer == id && tr.t[i].state == TRADE_IN_DONE)
            trade_send_locked(id, 'R', txid, 0, NULL);
        else if (i >= 0 && tr.t[i].peer == id && tr.t[i].state == TRADE_IN_COMMIT) {
            // still being applied on the game thread; the sender asks again later
        } else {
            trade_send_locked(id, 'F', txid, 0, NULL);
        }
    }
    plat_mutex_unlock(&tr_lock);
}

void coop_trade_tick(Cpu *c) {
    int enabled = cfg_bool("TOTK_COOP_TRADING");
    int players = 0;
    int online = coop_net_state(&players) == COOP_NET_ONLINE && players > 1;
    uint64_t now = plat_now_ms();
    char cmd[128] = "";
    plat_mutex_lock(&tr_lock);
    trade_ensure_locked();
    if (!enabled) {
        int changed = 0;
        for (int i = 0; i < tr.n;) {
            int s = tr.t[i].state;
            if (s != TRADE_OUT_DEDUCTED && s != TRADE_OUT_DONE && s != TRADE_IN_DONE) {
                trade_remove_locked(i);
                changed = 1;
            } else i++;
        }
        tr.nout = 0;
        if (changed) trade_save_locked();
        plat_mutex_unlock(&tr_lock);
        return;
    }
    int save = 0;
    for (int i = 0; i < tr.n;) {
        Trade *t = &tr.t[i];
        if (t->state == TRADE_OUT_OFFERED || t->state == TRADE_OUT_ACCEPTED || t->state == TRADE_IN_OFFERED ||
            t->state == TRADE_IN_ACCEPTED) {
            if (!online || now - t->at > TRADE_EXPIRE_MS) {
                rt_log("coop: trade %08x: offer expired (%s)", t->txid, online ? "timeout" : "offline");
                trade_remove_locked(i);
                continue;
            }
        } else if (t->state == TRADE_OUT_CONFIRM) {
            int have = trade_material_count(t->item);
            if (have < t->qty || !trade_take_material(t->item, t->qty)) {
                rt_log("coop: trade %08x: cannot deduct %s x%d now (have %d): not sent", t->txid, t->item, t->qty, have);
                t->state = TRADE_OUT_ACCEPTED, t->at = now;
            } else {
                int after = trade_material_count(t->item);
                rt_log("coop: trade %08x: deducted %s x%d for player %d (count %d -> %d), awaiting receipt", t->txid, t->item,
                       t->qty, t->peer, have, after);
                t->state = TRADE_OUT_DEDUCTED, t->at = now, t->next_query = now + TRADE_QUERY_MS;
                trade_send_locked(t->peer, 'C', t->txid, 0, NULL);
                save = 1;
            }
        } else if (t->state == TRADE_IN_COMMIT) {
            int before = trade_material_count(t->item);
            int room = coop_rewards_pouch_room(c, t->item, t->qty);
            if (!room || before < 0) {
                rt_log("coop: trade %08x: cannot add %s x%d (room %d, count %d): rejected", t->txid, t->item, t->qty, room,
                       before);
                trade_send_locked(t->peer, 'F', t->txid, 0, NULL);
                trade_remove_locked(i);
                continue;
            }
            coop_progress_give(c, t->item, t->qty);
            // The game's pouch add can settle on a later frame; check the count before acknowledging.
            t->state = TRADE_IN_VERIFY, t->before = before, t->verify_at = now + 500;
            rt_log("coop: trade %08x: adding %s x%d (count %d), checking the pouch", t->txid, t->item, t->qty, before);
        } else if (t->state == TRADE_IN_VERIFY) {
            if (now < t->verify_at) {
                i++;
                continue;
            }
            int after = trade_material_count(t->item);
            if (after >= t->before + t->qty) {
                rt_log("coop: trade %08x: received %s x%d from player %d (count %d -> %d)", t->txid, t->item, t->qty,
                       t->peer, t->before, after);
                t->state = TRADE_IN_DONE, t->at = now;
                trade_send_locked(t->peer, 'R', t->txid, 0, NULL);
                save = 1;
            } else if (now >= t->at + 5000) {
                rt_log("coop: trade %08x: pouch count did not rise for %s x%d (stayed %d): rejected", t->txid, t->item,
                       t->qty, after);
                trade_send_locked(t->peer, 'F', t->txid, 0, NULL);
                trade_remove_locked(i);
                continue;
            } else {
                t->verify_at = now + 250;
            }
        } else if (t->state == TRADE_OUT_REFUND) {
            if (t->before == -2) {
                if (now >= t->next_query) {
                    int before = trade_material_count(t->item);
                    int room = coop_rewards_pouch_room(c, t->item, t->qty);
                    if (room && before >= 0) {
                        coop_progress_give(c, t->item, t->qty);
                        t->before = before, t->verify_at = now + 500;
                        rt_log("coop: trade %08x: returning %s x%d after rejection (count %d), checking the pouch", t->txid,
                               t->item, t->qty, before);
                    } else if (now >= t->next_query) {
                        rt_log("coop: trade %08x: refund of %s x%d waits for pouch room (room %d)", t->txid, t->item,
                               t->qty, room);
                        t->next_query = now + TRADE_QUERY_MS;
                    }
                }
            } else if (now >= t->verify_at) {
                int after = trade_material_count(t->item);
                if (after >= t->before + t->qty) {
                    rt_log("coop: trade %08x: returned %s x%d after rejection (count %d -> %d)", t->txid, t->item, t->qty,
                           t->before, after);
                    trade_remove_locked(i);
                    save = 1;
                    continue;
                } else if (now >= t->verify_at + 4000) {
                    rt_log("coop: trade %08x: refund of %s x%d still not in the pouch (count %d)", t->txid, t->item,
                           t->qty, after);
                    t->verify_at = now + 4000;
                }
            }
        } else if (t->state == TRADE_OUT_DEDUCTED) {
            if (now >= t->next_query) {
                trade_send_locked(t->peer, 'Q', t->txid, 0, NULL);
                t->next_query = now + TRADE_QUERY_MS;
            }
        }
        i++;
    }
    if (save) trade_save_locked();
    if (tr.nout > 0) snprintf(cmd, sizeof cmd, "%s", tr.outbox[0]);
    plat_mutex_unlock(&tr_lock);
    if (cmd[0] && coop_social_send(cmd)) {
        plat_mutex_lock(&tr_lock);
        if (tr.nout > 0 && !strcmp(tr.outbox[0], cmd)) {
            memmove(tr.outbox[0], tr.outbox[1], (size_t)(tr.nout - 1) * sizeof tr.outbox[0]);
            tr.nout--;
        }
        plat_mutex_unlock(&tr_lock);
    }
}
