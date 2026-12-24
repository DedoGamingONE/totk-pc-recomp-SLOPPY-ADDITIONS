// Shared progress: how many of each enemy fell (the Compendium's medals, Hestu's and others' counts). The session's sum: every
// game says what its own player beat, "N <count's flag> <more>", and the others add it. The copy of another player's enemy falls
// here too, and the game counts it; that one is taken off again, as the player whose enemy it was says it.
#include <stdio.h>
#include <string.h>

#include "coop_actors.h"
#include "coop_known.h"
#include "coop_progress.h"
#include "coop_share.h"
#include "game_flags.h"
#include "host.h"

enum { COUNTS = COOP_COUNT(kKills), COPY_MS = 10000, MOST_AT_ONCE = 999 };
static struct { int32_t known; int copies; uint64_t until; } count[COUNTS];   // copies: that many more until then are not this player's
static int have;

void coop_progress_copy_defeated(const char *enemy) {
    for (int i = 0; i < COUNTS; i++)
        if (!strcmp(kKills[i].enemy, enemy)) count[i].copies++, count[i].until = plat_now_ms() + COPY_MS;
}
void tallies_look(int loaded) {
    uint64_t now = plat_now_ms();
    for (int i = 0; i < COUNTS; i++) {
        uint64_t at = game_flag_value_at(kKills[i].flag, 'I');
        int32_t v;
        if (now > count[i].until) count[i].copies = 0;
        if (!at || !coop_get(at, &v, 4) || v == count[i].known) continue;
        if (!have || !share_synced() || (loaded && v > count[i].known)) { count[i].known = v; continue; }
        if (v < count[i].known) {   // an older save; in play they only grow
            if (loaded) game_flag_write_at(at, 'I', count[i].known); else count[i].known = v;
            continue;
        }
        int more = v - count[i].known, copies = more < count[i].copies ? more : count[i].copies;
        if (copies) game_flag_write_at(at, 'I', v -= copies), count[i].copies -= copies, more -= copies;
        count[i].known = v;
        if (!more) continue;
        char line[48];
        snprintf(line, sizeof line, "N %08x %d\n", kKills[i].flag, more < MOST_AT_ONCE ? more : MOST_AT_ONCE);
        coop_say(line);
    }
    have = 1;
}
void tallies_line(const char *line) {
    unsigned flag;
    int more;
    int32_t v;
    if (!have || !share_synced() || sscanf(line, "N %x %d", &flag, &more) != 2 || more < 1 || more > MOST_AT_ONCE) return;
    for (int i = 0; i < COUNTS; i++) {
        if (kKills[i].flag != flag) continue;
        uint64_t at = game_flag_value_at(flag, 'I');
        if (at && coop_get(at, &v, 4)) game_flag_write_at(at, 'I', v + more), count[i].known += more;
    }
}
