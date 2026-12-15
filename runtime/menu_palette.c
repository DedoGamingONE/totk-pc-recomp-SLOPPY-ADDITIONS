// The F1 menu's custom colour palette and its menu-presets/ files (menu_palette.h): the one
// TOTK_MENU_COLORS string parsed and formatted, and the preset files that carry it. Plain C with no
// ImGui and no cfg, so tests/menu_palette_test.py compiles it alone; ui/menu.cpp applies what comes
// out of it and writes the keys.

#include "menu_palette.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <windows.h>
#else
#include <dirent.h>
#include <strings.h>
#include <sys/stat.h>
#include <sys/types.h>
#endif

const char *const menu_palette_slot_names[MENU_PALETTE_SLOTS] = {
    "background", "panel", "panel_hover", "panel_active", "header", "text", "text_muted", "accent",
    "separator", "warn",
};

static const char kPresetDir[] = "menu-presets";

static int hex_digit(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

// One colour inside a slice that is not NUL terminated (a preset file line or a list entry): spaces
// around it are not errors, the six hex digits are.
static int parse_one_n(const char *s, size_t len, uint32_t *out) {
    while (len && (*s == ' ' || *s == '\t')) s++, len--;
    while (len && (s[len - 1] == ' ' || s[len - 1] == '\t')) len--;
    if (len && *s == '#') s++, len--;
    if (len != 6) return 0;
    uint32_t v = 0;
    for (size_t i = 0; i < 6; i++) {
        int d = hex_digit(s[i]);
        if (d < 0) return 0;
        v = (v << 4) | (uint32_t)d;   // four bits per hex digit: six digits make the 24-bit colour
    }
    *out = v;
    return 1;
}

int menu_palette_parse_one(const char *s, uint32_t *out) {
    if (!s || !out) return 0;
    return parse_one_n(s, strlen(s), out);
}

int menu_palette_parse(const char *s, uint32_t out[MENU_PALETTE_SLOTS]) {
    if (!s || !out) return 0;
    int n = 0;
    const char *p = s;
    for (;;) {
        const char *comma = strchr(p, ',');
        size_t len = comma ? (size_t)(comma - p) : strlen(p);
        while (len && (*p == ' ' || *p == '\t')) p++, len--;
        while (len && (p[len - 1] == ' ' || p[len - 1] == '\t')) len--;
        if (len == 0) {
            if (!comma) break;                       // the end of the text
            const char *q = comma + 1;               // an empty entry: fine only after the last comma ("a, ")
            while (*q == ' ' || *q == '\t') q++;
            if (!*q) break;
            return 0;                                // "a,,b": an empty entry between two colours
        }
        if (n >= MENU_PALETTE_SLOTS) return 0;
        uint32_t v;
        if (!parse_one_n(p, len, &v)) return 0;
        out[n++] = v;
        if (!comma) break;
        p = comma + 1;
    }
    return n;
}

int menu_palette_format(char *out, size_t cap, const uint32_t pal[MENU_PALETTE_SLOTS]) {
    static const char hexd[] = "0123456789abcdef";
    if (!out || !pal) return 0;
    if (cap < MENU_PALETTE_SLOTS * 7) return 0;   // 60 digits + 9 commas + the NUL fits in 70
    size_t k = 0;
    for (int i = 0; i < MENU_PALETTE_SLOTS; i++) {
        if (i) out[k++] = ',';
        uint32_t v = pal[i];
        for (int b = 2; b >= 0; b--) {
            unsigned byte = (v >> (b * 8)) & 0xFF;
            out[k++] = hexd[byte >> 4];
            out[k++] = hexd[byte & 15];
        }
    }
    out[k] = 0;
    return 1;
}

// --- the menu-presets/ folder ---

int menu_preset_name_ok(const char *name) {
    if (!name || !*name) return 0;
    size_t n = strlen(name);
    if (n > 99 || !strcmp(name, ".") || !strcmp(name, "..")) return 0;
    return strpbrk(name, "/\\:*?\"<>|") == NULL;
}

static void preset_path(char *out, size_t cap, const char *name) {
    size_t n = strlen(name);
    const char *ini = n >= 4 && !strcasecmp(name + n - 4, ".ini") ? "" : ".ini";
    snprintf(out, cap, "%s/%s%s", kPresetDir, name, ini);
}

// names is an array of inline char[128] strings, not an array of pointers: qsort hands each element's address, so
// cast it to the string it points at (ui/menu_bg.cpp by_name does the same).
static int cmp_names(const void *a, const void *b) {
    return strcmp((const char *)a, (const char *)b);
}

int menu_preset_list(char names[][128], int max) {
    if (!names || max <= 0) return 0;
    int n = 0;
#ifdef _WIN32
    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA("menu-presets\\*.ini", &fd);
    if (h != INVALID_HANDLE_VALUE) {
        do {
            if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
            size_t l = strlen(fd.cFileName);
            if (l > 4 && !strcasecmp(fd.cFileName + l - 4, ".ini") && n < max)
                snprintf(names[n++], 128, "%s", fd.cFileName);
        } while (FindNextFileA(h, &fd));
        FindClose(h);
    }
#else
    DIR *d = opendir(kPresetDir);
    if (d) {
        struct dirent *e;
        while ((e = readdir(d)) && n < max) {
            size_t l = strlen(e->d_name);
            if (l > 4 && !strcasecmp(e->d_name + l - 4, ".ini"))
                snprintf(names[n++], 128, "%s", e->d_name);
        }
        closedir(d);
    }
#endif
    qsort(names, (size_t)n, sizeof names[0], cmp_names);
    return n;
}

int menu_preset_save(const char *name, const char *colors) {
    if (!menu_preset_name_ok(name) || !colors || !*colors) return 0;
#ifdef _WIN32
    CreateDirectoryA(kPresetDir, NULL);   // already there: the error is harmless
#else
    mkdir(kPresetDir, 0755);
#endif
    char path[160];
    preset_path(path, sizeof path, name);
    FILE *f = fopen(path, "w");
    if (!f) return 0;
    fprintf(f, "colors = %s\n", colors);
    fclose(f);
    return 1;
}

int menu_preset_load_colors(const char *name, uint32_t pal[MENU_PALETTE_SLOTS]) {
    if (!menu_preset_name_ok(name) || !pal) return 0;
    char path[160];
    preset_path(path, sizeof path, name);
    FILE *f = fopen(path, "r");
    if (!f) return 0;
    char line[256];
    int ok = 0;
    while (fgets(line, sizeof line, f)) {
        char *eq = strchr(line, '=');
        if (!eq) continue;
        *eq = 0;
        char *k = line, *v = eq + 1;
        while (*k == ' ' || *k == '\t') k++;
        char *ke = k + strlen(k);
        while (ke > k && (ke[-1] == ' ' || ke[-1] == '\t' || ke[-1] == '\r' || ke[-1] == '\n')) *--ke = 0;
        while (*v == ' ' || *v == '\t') v++;
        // The value runs to the end of the line, CRLF included on a file written in Windows text mode: trim its
        // trailing whitespace too, or the last colour keeps a \r and fails the six-digit check.
        char *ve = v + strlen(v);
        while (ve > v && (ve[-1] == ' ' || ve[-1] == '\t' || ve[-1] == '\r' || ve[-1] == '\n')) *--ve = 0;
        if (strcasecmp(k, "colors")) continue;
        uint32_t parsed[MENU_PALETTE_SLOTS];
        if (menu_palette_parse(v, parsed) == MENU_PALETTE_SLOTS) memcpy(pal, parsed, sizeof parsed), ok = 1;
    }
    fclose(f);
    return ok;
}

int menu_preset_delete(const char *name) {
    if (!menu_preset_name_ok(name)) return 0;
    char path[160];
    preset_path(path, sizeof path, name);
    return remove(path) == 0;
}
