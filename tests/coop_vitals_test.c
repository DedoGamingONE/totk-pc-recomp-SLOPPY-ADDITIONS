#include <assert.h>
#include "coop_vitals.h"

int main(void) {
    const char *invalid[] = {NULL, "", "1", "2,3", "-1,4,0", "401,4,0", "4,401,0", "1,4,2", "0,0,0x", "0,0,00", "9999999999999,0,1"};
    for (unsigned i = 0; i < sizeof invalid / sizeof *invalid; i++)
        assert(coop_vitals_read(invalid[i]).life == -1);
    CoopVitals v = coop_vitals_read("17,12,0");
    assert(v.life == 17 && v.maximum == 12 && !v.dying);
    v = coop_vitals_read("0,400,1");
    assert(v.life == 0 && v.maximum == 400 && v.dying);
    assert(coop_vitals_read("5,0,0").life == 5);
    puts("Party health fields passed");
}
