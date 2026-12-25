// The single-player areas' file (coop_areas.h).
#include "coop_areas.h"

enum { AREAS_MOST = 100 };

// One line's words: "circle" or "box", the map, 3 or 4 numbers, perhaps 2 for the height, perhaps a name. 0: it is none.
static int area_line(char *s, int number, CoopText *out) {
    char *shape = strtok(s, " \t\r\n"), *map = strtok(NULL, " \t\r\n"), *word, *name = NULL;
    if (!shape || !map || (strcmp(map, "surface") && strcmp(map, "depths"))) return 0;
    int box = !strcmp(shape, "box"), need = box ? 4 : 3, n = 0;
    if (!box && strcmp(shape, "circle")) return 0;
    float v[6];
    while ((word = strtok(NULL, " \t\r\n"))) {
        char *end = word;
        if (name) return 0;   // only the last word can be a name
        if (n < need + 2) v[n] = strtof(word, &end);
        if (end != word && !*end) n++;
        else name = word;
    }
    if (n == need) v[n] = -10000, v[n + 1] = 10000;   // any height
    else if (n != need + 2) return 0;
    if (!box && !(v[2] > 0)) return 0;
    text_add(out, "a %c %s", box ? 'b' : 'c', map);
    for (int i = 0; i < need + 2; i++) text_add(out, " %.2f", v[i]);
    if (name) text_add(out, " %.39s\n", name);
    else text_add(out, " line%d\n", number);
    return 1;
}

int areas_read(const char *path, CoopText *out, void (*log)(const char *fmt, ...) __attribute__((format(printf, 1, 2)))) {
    FILE *f = fopen(path, "r");
    char line[256];
    int n = 0;
    text_add(out, "a [\n");
    for (int number = 1; f && fgets(line, sizeof line, f); number++) {
        line[strcspn(line, "#")] = 0;
        if (!line[strspn(line, " \t\r\n")]) continue;
        if (n == AREAS_MOST) { log("coop: areas: only the first %d count", AREAS_MOST); break; }
        if (area_line(line, number, out)) n++;
        else log("coop: areas: line %d of %s is not \"circle|box surface|depths <numbers> [name]\"", number, path);
    }
    if (f) fclose(f);
    text_add(out, "a ]\n");
    return n;
}
