// What the shared-object modules have to say, whole lines in their order, until the network thread sends its next lot.
#include <stdio.h>
#include <string.h>

#include "coop_actors.h"
#include "host.h"

static PlatMutex lock = PLAT_MUTEX_INIT;
static char waiting[32768];
static size_t used;

void coop_say(const char *line) {
    size_t n = strlen(line);
    if (!coop_world_role()) return;
    plat_mutex_lock(&lock);
    int fits = used + n <= sizeof waiting;
    if (fits) memcpy(waiting + used, line, n), used += n;
    plat_mutex_unlock(&lock);
    static int told;
    if (!fits && !told++) rt_log("coop: more to say than is sent (%zu bytes wait): lines are left out", used);
}
size_t coop_say_take(char *out, size_t cap) {
    plat_mutex_lock(&lock);
    size_t n = used <= cap ? used : cap;
    if (n < used) while (n && waiting[n - 1] != '\n') n--;
    memcpy(out, waiting, n);
    memmove(waiting, waiting + n, used -= n);
    plat_mutex_unlock(&lock);
    return n;
}
