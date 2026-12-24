// Material trades: bounded, reviewed offers between online players. The
// helpers here are pure so the protocol and validation can be tested without
// the game. Money, equipment and key items are never accepted.
#pragma once
#include <ctype.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

enum {
    TRADE_MAX = 48,
    TRADE_ACTIVE_MAX = 12,
    TRADE_QTY_MAX = 999,
    TRADE_NAME = 48,
    TRADE_EXPIRE_MS = 60000,
    TRADE_QUERY_MS = 4000
};

enum {
    TRADE_OUT_OFFERED = 1,
    TRADE_OUT_ACCEPTED,
    TRADE_OUT_CONFIRM,
    TRADE_OUT_DEDUCTED,
    TRADE_OUT_DONE,
    TRADE_OUT_REFUND,
    TRADE_IN_OFFERED,
    TRADE_IN_ACCEPTED,
    TRADE_IN_COMMIT,
    TRADE_IN_DONE,
    TRADE_IN_VERIFY
};

typedef struct {
    unsigned txid;
    int peer, state, qty, before;
    char item[TRADE_NAME];
    uint64_t at, next_query, verify_at;
} Trade;

static inline int trade_item_valid(const char *item) {
    if (!item) return 0;
    size_t n = strlen(item);
    if (n < 2 || n >= TRADE_NAME) return 0;
    for (size_t i = 0; i < n; i++)
        if (!isalnum((unsigned char)item[i]) && item[i] != '_') return 0;
    return 1;
}

static inline int trade_qty_valid(int qty) { return qty >= 1 && qty <= TRADE_QTY_MAX; }

static inline int trade_txid_valid(unsigned txid) { return txid != 0; }

// s is "T<to> <op>[ <txid>[ <qty> <item>]]" after the "%<from> " prefix.
// Validates bounds and rejects trailing fields. O carries qty and item.
static inline int trade_parse(const char *s, int from, int *target, char *op, unsigned *txid, int *qty,
                              char item[TRADE_NAME]) {
    if (!s || !*s || from < 0 || from > 4 || strlen(s) < 6 || s[0] != 'T' || s[1] < '0' || s[1] > '4' ||
        s[2] != ' ')
        return 0;
    int to = s[1] - '0';
    if (to == from) return 0;
    char o = s[3], nm[TRADE_NAME] = "";
    unsigned id = 0;
    int q = 0, used = 0;
    if (o == 'O') {
        if (sscanf(s + 3, "O %x %d %47s%n", &id, &q, nm, &used) != 3 || !trade_qty_valid(q) || !trade_item_valid(nm))
            return 0;
    } else {
        if (!strchr("ADCRFQ", o)) return 0;
        char got = 0;
        if (sscanf(s + 3, "%c %x%n", &got, &id, &used) != 2 || got != o) return 0;
    }
    if (!trade_txid_valid(id) || used <= 0) return 0;
    const char *rest = s + 3 + used;
    while (*rest == ' ' || *rest == '\t') rest++;
    if (*rest) return 0;
    *target = to, *op = o, *txid = id;
    if (qty) *qty = q;
    if (item) {
        memset(item, 0, TRADE_NAME);
        if (o == 'O') snprintf(item, TRADE_NAME, "%s", nm);
    }
    return 1;
}

static inline size_t trade_format(char *out, size_t cap, int to, char op, unsigned txid, int qty, const char *item) {
    if (!out || cap < 16 || to < 0 || to > 4 || !trade_txid_valid(txid)) return 0;
    int n;
    if (op == 'O') {
        if (!trade_qty_valid(qty) || !trade_item_valid(item)) return 0;
        n = snprintf(out, cap, "T%d O %08x %d %s", to, txid, qty, item);
    } else if (strchr("ADCRFQ", op)) {
        n = snprintf(out, cap, "T%d %c %08x", to, op, txid);
    } else return 0;
    return n > 0 && (size_t)n < cap ? (size_t)n : 0;
}

static inline unsigned trade_new_txid(uint32_t random, uint64_t now, unsigned salt) {
    unsigned id = random ^ (unsigned)now ^ (salt * 2654435761u);
    return id ? id : 1u;
}
