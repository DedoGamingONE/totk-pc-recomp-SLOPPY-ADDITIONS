// Exercise the same manifest parser and selection changes the Mods tab uses without starting the game.
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include "mods.h"
#include "cfg.h"
#include "platform/platform.h"
#include "mod_options.inc"

static ModInfo *mods;
static int nmods;
ModInfo *mods_at(int index) { return index >= 0 && index < nmods ? &mods[index] : NULL; }

#define A "01ABCDEFGHJKMNPQRSTVWXYZ01"
#define B "01ABCDEFGHJKMNPQRSTVWXYZ02"
#define C "01ABCDEFGHJKMNPQRSTVWXYZ03"
#define D "01ABCDEFGHJKMNPQRSTVWXYZ04"

static char saved[1024] = "Other.tkcl=" D;
const char *cfg_get(const char *key) {
    return !strcmp(key, "TOTK_MODS_OPTIONS") ? saved : NULL;
}
void cfg_set(const char *key, const char *value) {
    assert(!strcmp(key, "TOTK_MODS_OPTIONS"));
    snprintf(saved, sizeof saved, "%s", value);
}
uint8_t *plat_file_read(const char *path, uint64_t *size) {
    assert(!strcmp(path, "test/options.tsv"));
    const char *manifest =
        "G\tg0\tSingleRequired\tColor\nO\tg0\t" A "\t1\tRed\t\nO\tg0\t" B "\t0\tBlue\tSky\n"
        "G\tg1\tMultiRequired\tExtras\nO\tg1\t" C "\t1\tOne\t\nO\tg1\t" D "\t0\tTwo\t\n";
    *size = strlen(manifest);
    return (uint8_t *)strdup(manifest);
}

int main(void) {
    static ModInfo items[2] = {{.name = "A.tkcl", .romfs = "test/romfs"}};
    mods = items;
    nmods = 1;
    initial_options = strdup(saved);
    load_options(mods);
    assert(mods->option_count == 4 && mods->options[0].selected);
    assert(!mods_select_option(0, 0));
    assert(mods_select_option(0, 1) && !mods->options[0].selected);
    assert(!mods_select_option(0, 2));
    assert(mods_select_option(0, 3) && mods_select_option(0, 2));
    assert(!strcmp(saved, "Other.tkcl=" D "|A.tkcl=" B "," D));
    initial_options = strdup(saved);
    nmods = 2;
    strcpy(items[1].name, "A.tkcl");
    strcpy(items[1].romfs, "test/romfs");
    load_options(&items[1]);
    assert(items[1].options[1].selected && items[1].options[3].selected);
    assert(mods_select_option(1, -1) && !strcmp(saved, "Other.tkcl=" D));
    assert(items[1].options[0].selected && !items[1].options[1].selected);
    puts("TKMM options OK");
}
