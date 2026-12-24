// Standalone. No game files or GPU required: cc -O2 tests/spawn_setup.c -lm
// A spawn setup reads back what it wrote, damaged files are refused as a whole, custom values get the right type, and a
// group stands in rows around its place.
#undef NDEBUG
#include "../runtime/spawn_setup.h"
#include <assert.h>

static int bad(const char *t) {
    SpawnSetup s;
    int line = spawn_setup_read(t, &s);
    assert(!line || !s.actor[0]);
    return line;
}

int main(void) {
    SpawnSetup a, b;
    char text[SPAWN_TEXT], long_line[400];
    assert(!spawn_setup_read(SPAWN_HEAD "\r\n# note\r\n\r\n actor = Enemy_Bokoblin_Junior\r\ncount=100\nsize = 250\nplace = spot\n"
                             "spot = 12.5 -300 20\noffset = 1 2 -3.25\nhealth = 500\nweapon = Weapon_Sword_024\n"
                             "value = Drop__DropTable=NoDrop\nvalue = IsLevelSensorTarget=true\nvalue = A=-4\nvalue = B=0.5", &a));
    assert(a.count == 100 && a.size == 250 && a.place == SPAWN_AT_SPOT && a.spot[1] == -300 && a.offset[2] == -3.25f && a.health == 500);
    assert(spawn_props_count(a.props) == 4);
    int n = spawn_setup_write(&a, text, sizeof text);
    assert(n > 0 && (size_t)n == strlen(text) && !spawn_setup_read(text, &b) && !memcmp(&a, &b, sizeof a));
    assert(spawn_setup_write(&a, text, 60) == -1);

    // the types
    const char *at = a.props;
    SpawnProp p;
    assert(spawn_prop_next(&at, &p) == 1 && p.type == SPAWN_PROP_STRING && !strcmp(p.text, "NoDrop"));
    assert(spawn_prop_next(&at, &p) == 1 && p.type == SPAWN_PROP_BOOL && p.i == 1);
    assert(spawn_prop_next(&at, &p) == 1 && p.type == SPAWN_PROP_INT && p.i == -4);
    assert(spawn_prop_next(&at, &p) == 1 && p.type == SPAWN_PROP_FLOAT && p.f == 0.5f);
    assert(!spawn_prop_next(&at, &p));
    assert(spawn_props_put(a.props, "A=7") && strstr(a.props, "A=7") && !strstr(a.props, "-4") && spawn_props_count(a.props) == 4);
    assert(spawn_props_put(a.props, "A=") && spawn_props_count(a.props) == 3);
    assert(!spawn_props_put(a.props, "A") && !spawn_props_put(a.props, "=3") && !spawn_props_put(a.props, "A=1.2.3"));
    assert(!spawn_props_put(a.props, "A=b/c") && !spawn_props_put(a.props, "A=1 B=2") && !spawn_props_put(a.props, "A=99999999999"));
    for (int i = 0; i < 30; i++) {
        snprintf(text, sizeof text, "Key%d=1", i);
        assert(spawn_props_put(a.props, text) == (i < SPAWN_PROP_MAX - 3));
    }

    // damaged files
    assert(bad("") == 1 && bad("something else") == 1 && bad(SPAWN_HEAD "\n") && bad(SPAWN_HEAD "\ncount = 2\n"));
    assert(bad(SPAWN_HEAD "\nactor = ../x\n") == 2 && bad(SPAWN_HEAD "\nactor = A\ncount = 101\n") == 3);
    assert(bad(SPAWN_HEAD "\nactor = A\ncount = 2x\n") == 3 && bad(SPAWN_HEAD "\nactor = A\nsize = 0\n") == 3);
    assert(bad(SPAWN_HEAD "\nactor = A\nspot = 1 2\n") == 3 && bad(SPAWN_HEAD "\nactor = A\nspot = 1 2 nan\n") == 3);
    assert(bad(SPAWN_HEAD "\nactor = A\nspot = 1 2 1e30\n") == 3 && bad(SPAWN_HEAD "\nactor = A\nplace = moon\n") == 3);
    assert(bad(SPAWN_HEAD "\nactor = A\nnonsense\n") == 3 && bad(SPAWN_HEAD "\nactor = A\nother = 1\n") == 3);
    memset(long_line, 'A', sizeof long_line - 1), long_line[sizeof long_line - 1] = 0;
    snprintf(text, sizeof text, SPAWN_HEAD "\nactor = %s\n", long_line);
    assert(bad(text) == 2);

    assert(spawn_file_name_ok("setup 01") && !spawn_file_name_ok("../a") && !spawn_file_name_ok("") && !spawn_file_name_ok(" a"));
    assert(!spawn_file_name_ok("a.b") && !spawn_file_name_ok("C:x"));

    // looking north: right is east; the rows of a group are centred and go away from the place
    float right[3], fwd[3], side, away, sum = 0;
    spawn_basis(0, -2, right, fwd);
    assert(fwd[2] == -1 && right[0] == 1 && right[2] == 0);
    spawn_basis(0, 0, right, fwd);
    assert(fwd[2] == -1);
    for (int k = 0; k < 15; k++) {
        spawn_grid(k, 15, 2, &side, &away);
        sum += side;
        assert(away == (k < 10 ? 0 : 3) && fabsf(side) <= 13.5f);
    }
    assert(fabsf(sum) < 1e-4f);
    spawn_grid(0, 1, 1, &side, &away);
    assert(side == 0 && away == 0);
    puts("spawn_setup: ok");
    return 0;
}
