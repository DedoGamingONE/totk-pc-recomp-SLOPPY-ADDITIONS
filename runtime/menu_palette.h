// The F1 menu's custom colour palette (runtime/menu_palette.c): ten semantic slots held as one
// totk.ini string, and the menu-presets/ files that save and load it.
//
// TOTK_MENU_COLORS holds up to ten #RRGGBB colours comma separated, in menu_palette_slot_names
// order; with TOTK_MENU_THEME=custom the menu draws itself from them (ui/menu.cpp style_init, the
// General tab's colour rows). A preset is one menu-presets/<name>.ini file carrying the same string
// under its "colors" key. Plain C with no ImGui and no cfg, so tests/menu_palette_test.py compiles
// it on its own; the menu applies what these functions parse and formats.
#pragma once
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

enum { MENU_PALETTE_SLOTS = 10 };

// The slots in TOTK_MENU_COLORS order and what each paints (ui/menu.cpp style_init maps them onto
// the ImGui style; ui/option_rows.cpp query_row_theme takes its warning colour from the last one).
extern const char *const menu_palette_slot_names[MENU_PALETTE_SLOTS];

// One colour: "#RRGGBB" or "RRGGBB", any case, exactly six hex digits, spaces around it allowed.
// 1 when *out holds 0xRRGGBB, 0 when the text is not one.
int menu_palette_parse_one(const char *s, uint32_t *out);

// A comma separated list of colours (spaces around them and one trailing comma are fine). The count
// parsed, 0 when the text is malformed, empty or holds more than MENU_PALETTE_SLOTS colours; on 0 the
// out slots hold the first few colours parsed, nothing more.
int menu_palette_parse(const char *s, uint32_t out[MENU_PALETTE_SLOTS]);

// The list form of a palette: "rrggbb,..." lowercase without '#', 69 characters plus the NUL.
// 1 when out holds it, 0 when cap is too small (out is then untouched).
int menu_palette_format(char *out, size_t cap, const uint32_t pal[MENU_PALETTE_SLOTS]);

// --- the menu-presets/ folder ---

// A preset name safe as a file name: 1 to 99 characters, no path separator or glob character, not
// "." or "..". The save row's generated names and the folder listing's names pass; anything else is
// refused before it reaches the file system.
int menu_preset_name_ok(const char *name);

// The .ini file names of menu-presets/, sorted and at most max of them; the count (0 when the
// folder is missing or empty). Each names row holds 128 bytes.
int menu_preset_list(char names[][128], int max);

// Writes menu-presets/<name> holding "colors = <colors>" (.ini appended when name lacks it) and
// returns 1. 0 on a bad name, empty colours or a failed write; the folder is made when missing.
int menu_preset_save(const char *name, const char *colors);

// Reads the "colors" key of menu-presets/<name> into pal (all MENU_PALETTE_SLOTS slots must be
// there and valid) and returns 1; 0 on a bad name, a missing file or malformed colours.
int menu_preset_load_colors(const char *name, uint32_t pal[MENU_PALETTE_SLOTS]);

// Removes menu-presets/<name>; 1 when the file went, 0 otherwise.
int menu_preset_delete(const char *name);

#ifdef __cplusplus
}
#endif
