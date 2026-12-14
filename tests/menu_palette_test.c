// Exercises runtime/menu_palette.c: the ten-slot TOTK_MENU_COLORS string (parse, format, round trip) and the
// menu-presets/ files (save, load, delete, list). Run with the working directory set to a fresh folder: the preset
// calls make menu-presets/ there. tests/menu_palette_test.py compiles and runs it.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "menu_palette.h"

static int failures;

#define CHECK(cond)                                                          \
    do {                                                                     \
        if (!(cond)) {                                                       \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);           \
            failures++;                                                      \
        }                                                                    \
    } while (0)

static void test_parse_one(void) {
    uint32_t v = 0;
    CHECK(menu_palette_parse_one("#1a2b3c", &v) && v == 0x1A2B3Cu);
    CHECK(menu_palette_parse_one("1A2B3C", &v) && v == 0x1A2B3Cu);
    CHECK(menu_palette_parse_one("  #ff8800  ", &v) && v == 0xFF8800u);
    CHECK(menu_palette_parse_one("000000", &v) && v == 0);
    CHECK(menu_palette_parse_one("ffffff", &v) && v == 0xFFFFFFu);
    CHECK(!menu_palette_parse_one("#12345", &v));      // five digits
    CHECK(!menu_palette_parse_one("#1234567", &v));    // seven digits
    CHECK(!menu_palette_parse_one("#12345g", &v));     // not a hex digit
    CHECK(!menu_palette_parse_one("", &v));
    CHECK(!menu_palette_parse_one("#", &v));
    CHECK(!menu_palette_parse_one(NULL, &v));
    CHECK(!menu_palette_parse_one("#123456", NULL));
}

static const uint32_t kPal[MENU_PALETTE_SLOTS] = {
    0x0E1116u, 0x1A2129u, 0x232D38u, 0x2C3A47u, 0x3D4E5Fu,
    0xE8EAF0u, 0x9AA3B2u, 0xC9A86Au, 0x39424Eu, 0xF2A361u,
};

static void test_parse(void) {
    uint32_t pal[MENU_PALETTE_SLOTS];
    char text[128];
    // The format form round trips.
    CHECK(menu_palette_format(text, sizeof text, kPal));
    CHECK(menu_palette_parse(text, pal) == MENU_PALETTE_SLOTS);
    CHECK(!memcmp(pal, kPal, sizeof pal));
    // Spaces around the entries and one trailing comma are fine.
    const char *spaced = " #0e1116 , 1a2129 , 232d38 , 2c3a47 , 3d4e5f , e8eaf0 , 9aa3b2 , c9a86a , 39424e , "
                         "f2a361 ,";
    CHECK(menu_palette_parse(spaced, pal) == MENU_PALETTE_SLOTS);
    CHECK(!memcmp(pal, kPal, sizeof pal));
    // Malformed and wrong-count text parses to 0 or to its own count; the slots hold what was parsed.
    CHECK(menu_palette_parse("", pal) == 0);
    CHECK(menu_palette_parse(NULL, pal) == 0);
    CHECK(menu_palette_parse("0e1116", pal) == 1);          // one slot, not ten
    CHECK(pal[0] == 0x0E1116u);
    CHECK(menu_palette_parse("0e1116,1a2129", pal) == 2);
    CHECK(pal[0] == 0x0E1116u && pal[1] == 0x1A2129u);
    CHECK(menu_palette_parse("0e1116,", pal) == 1);         // the trailing comma changes nothing
    CHECK(menu_palette_parse("0e1116,,1a2129", pal) == 0);  // an empty entry between two colours
    CHECK(menu_palette_parse(",0e1116", pal) == 0);
    CHECK(menu_palette_parse("0e1116,zzzzzz", pal) == 0);   // not a colour
    CHECK(menu_palette_parse("0e111,1a2129,232d38,2c3a47,3d4e5f,e8eaf0,9aa3b2,c9a86a,39424e,f2a361",
                             pal) == 0);                    // a five-digit entry
    const char *eleven = "0e1116,1a2129,232d38,2c3a47,3d4e5f,e8eaf0,9aa3b2,c9a86a,39424e,f2a361,112233";
    CHECK(menu_palette_parse(eleven, pal) == 0);            // more than ten
}

static void test_format(void) {
    char out[70] = "untouched";
    CHECK(!menu_palette_format(out, 69, kPal));   // one byte short
    CHECK(!strcmp(out, "untouched"));
    CHECK(menu_palette_format(out, sizeof out, kPal));
    CHECK(strlen(out) == MENU_PALETTE_SLOTS * 7 - 1);   // 60 digits + 9 commas
    CHECK(!strchr(out, '#'));
    CHECK(!strchr(out, ' '));
    const char *p = out;
    for (int i = 0; i < MENU_PALETTE_SLOTS; i++) {
        CHECK(p[0] >= '0' && p[0] <= '9' || (p[0] >= 'a' && p[0] <= 'f'));   // lowercase hex only
        p += 6;
        if (i < MENU_PALETTE_SLOTS - 1) CHECK(*p++ == ',');
    }
    CHECK(!menu_palette_format(NULL, sizeof out, kPal));
    CHECK(!menu_palette_format(out, sizeof out, NULL));
}

static void test_names(void) {
    CHECK(menu_preset_name_ok("a"));
    CHECK(menu_preset_name_ok("palette_01.ini"));
    CHECK(!menu_preset_name_ok(""));
    CHECK(!menu_preset_name_ok(NULL));
    CHECK(!menu_preset_name_ok("."));
    CHECK(!menu_preset_name_ok(".."));
    CHECK(!menu_preset_name_ok("a/b"));
    CHECK(!menu_preset_name_ok("a\\b"));
    CHECK(!menu_preset_name_ok("a:b"));
    CHECK(!menu_preset_name_ok("a*b"));
    char long_name[101];
    memset(long_name, 'x', 100);
    long_name[100] = 0;
    CHECK(!menu_preset_name_ok(long_name));
}

static int file_text(const char *path, char *out, size_t cap) {
    FILE *f = fopen(path, "rb");
    if (!f) return 0;
    size_t n = fread(out, 1, cap - 1, f);
    fclose(f);
    out[n] = 0;
    // A file written in Windows text mode holds CRLF; drop the \r so the checks are about the content, not the
    // platform's line ending.
    char *w = out;
    for (char *p = out; *p; p++)
        if (*p != '\r') *w++ = *p;
    *w = 0;
    return 1;
}

static void test_presets(void) {
    uint32_t pal[MENU_PALETTE_SLOTS];
    char colors[96];
    CHECK(menu_palette_format(colors, sizeof colors, kPal));

    // The folder does not exist yet: an empty listing.
    char names[8][128];
    CHECK(menu_preset_list(names, 8) == 0);
    CHECK(!menu_preset_load_colors("missing", pal));

    // Save makes the folder and writes the colours; the .ini comes along when the name lacks it.
    CHECK(menu_preset_save("alpha", colors));
    char text[256];
    CHECK(file_text("menu-presets/alpha.ini", text, sizeof text));
    CHECK(!strcmp(text, "colors = 0e1116,1a2129,232d38,2c3a47,3d4e5f,e8eaf0,9aa3b2,c9a86a,39424e,f2a361\n"));
    CHECK(menu_preset_save("beta.ini", colors));   // the extension already there: not doubled
    CHECK(file_text("menu-presets/beta.ini", text, sizeof text));

    // A second save of the same name replaces the file.
    uint32_t pal2[MENU_PALETTE_SLOTS];
    memcpy(pal2, kPal, sizeof pal2);
    pal2[9] = 0x112233u;
    char colors2[96];
    CHECK(menu_palette_format(colors2, sizeof colors2, pal2));
    CHECK(menu_preset_save("alpha", colors2));
    CHECK(menu_preset_load_colors("alpha.ini", pal));
    CHECK(!memcmp(pal, pal2, sizeof pal));
    CHECK(menu_preset_load_colors("beta", pal));
    CHECK(!memcmp(pal, kPal, sizeof pal));

    // Bad saves and loads.
    CHECK(!menu_preset_save("", colors));
    CHECK(!menu_preset_save("../escape", colors));
    CHECK(!menu_preset_save("alpha", ""));
    CHECK(!menu_preset_load_colors("../alpha", pal));
    FILE *f = fopen("menu-presets/gamma.ini", "w");
    CHECK(f != NULL);
    if (f) fprintf(f, "colors = not a palette\n"), fclose(f);
    CHECK(!menu_preset_load_colors("gamma", pal));
    f = fopen("menu-presets/delta.ini", "w");
    CHECK(f != NULL);
    if (f) fprintf(f, "# a comment\nother = 1\ncolors = %s   \n", colors), fclose(f);
    CHECK(menu_preset_load_colors("delta", pal));   // the key is found past the comment and other lines
    CHECK(!memcmp(pal, kPal, sizeof pal));

    // The listing is sorted and holds the .ini names; a delete takes the file.
    int n = menu_preset_list(names, 8);
    CHECK(n == 4);
    CHECK(!strcmp(names[0], "alpha.ini") && !strcmp(names[1], "beta.ini") && !strcmp(names[2], "delta.ini") &&
          !strcmp(names[3], "gamma.ini"));
    CHECK(menu_preset_delete("gamma"));
    CHECK(!menu_preset_delete("gamma"));
    CHECK(!menu_preset_delete("../alpha"));
    n = menu_preset_list(names, 8);
    CHECK(n == 3);
    CHECK(menu_preset_load_colors("gamma", pal) == 0);
}

int main(void) {
    setvbuf(stdout, NULL, _IONBF, 0);   // a crash must not swallow the checks already run
    test_parse_one();
    test_parse();
    test_format();
    test_names();
    test_presets();
    if (failures) {
        printf("%d failure(s)\n", failures);
        return 1;
    }
    printf("menu_palette: all checks passed\n");
    return 0;
}
