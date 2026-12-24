// Trade protocol validation and transaction-id generation without the game.
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "coop_trade.h"

int main(void) {
    assert(trade_item_valid("Item_Ore_A") && trade_item_valid("Animal_Insect_F") && trade_item_valid("A1"));
    assert(!trade_item_valid("") && !trade_item_valid("a") && !trade_item_valid("Item Ore") &&
           !trade_item_valid("Item\tOre") && !trade_item_valid("Item\nOre"));
    char longname[TRADE_NAME + 2];
    memset(longname, 'A', sizeof longname - 1);
    longname[sizeof longname - 1] = 0;
    assert(!trade_item_valid(longname));
    assert(trade_qty_valid(1) && trade_qty_valid(999) && !trade_qty_valid(0) && !trade_qty_valid(1000) && !trade_qty_valid(-1));
    assert(trade_txid_valid(1) && !trade_txid_valid(0));

    char line[128], item[TRADE_NAME], op = 0;
    int to = -1, qty = 0;
    unsigned txid = 0;
    assert(trade_format(line, sizeof line, 1, 'O', 0x12ab, 5, "Item_Ore_A") > 0);
    assert(!strcmp(line, "T1 O 000012ab 5 Item_Ore_A"));
    assert(trade_parse(line, 0, &to, &op, &txid, &qty, item));
    assert(to == 1 && op == 'O' && txid == 0x12ab && qty == 5 && !strcmp(item, "Item_Ore_A"));
    assert(!trade_parse(line, 1, &to, &op, &txid, &qty, item));   // cannot address oneself
    assert(!trade_parse("T1 O 000012ab 0 Item_Ore_A", 0, &to, &op, &txid, &qty, item));
    assert(!trade_parse("T1 O 000012ab 5 Item_Ore_A extra", 0, &to, &op, &txid, &qty, item));
    assert(!trade_parse("T1 O 0 5 Item_Ore_A", 0, &to, &op, &txid, &qty, item));
    assert(!trade_parse("T1 A 000012ab 5 Item_Ore_A", 0, &to, &op, &txid, &qty, item));
    assert(!trade_parse("T5 A 000012ab", 0, &to, &op, &txid, &qty, item));

    const char ops[] = "ADCRFQ";
    for (const char *p = ops; *p; p++) {
        assert(trade_format(line, sizeof line, 2, *p, 0xdeadbeef, 0, NULL) > 0);
        assert(!strncmp(line, "T2 ", 3) && line[3] == *p);
        assert(trade_parse(line, 0, &to, &op, &txid, &qty, item));
        assert(to == 2 && op == *p && txid == 0xdeadbeef && item[0] == 0);
    }
    assert(!trade_format(line, sizeof line, 1, 'Z', 1, 0, NULL));
    assert(!trade_format(line, sizeof line, 1, 'O', 1, 0, "Item_Ore_A"));
    assert(!trade_format(line, 4, 1, 'A', 1, 0, NULL));
    assert(!trade_format(line, 12, 1, 'A', 1, 0, NULL));

    unsigned a = trade_new_txid(0x12345678, 1000, 1), b = trade_new_txid(0x12345678, 1000, 2);
    assert(a && b && a != b && trade_new_txid(0, 0, 0) != 0);
    puts("Trade codec, bounds and transaction IDs passed");
    return 0;
}
