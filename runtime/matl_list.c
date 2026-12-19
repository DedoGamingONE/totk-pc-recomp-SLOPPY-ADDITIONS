// The material overrides in glossy.txt, read once at start by vk_matlayer.c init.
#include "matl_list.h"

#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "host.h"
#include "platform/platform.h"
#include "vk_matlayer.h"

typedef struct {
    char *name;   // points into the list buffer
    uint64_t id;
    int line;
    uint8_t mark;
} Rule;

static char *read_text(const char *file) {
    char path[PLAT_PATH_MAX];
    char *cut = plat_exe_path(path, sizeof path) ? plat_last_sep(path) : NULL;
    if (!cut || (size_t)(cut + 1 - path) + strlen(file) >= sizeof path) return NULL;
    strcpy(cut + 1, file);
    uint64_t size;
    return (char *)plat_file_read(path, &size);
}

static char *next_line(char **cursor, int *number) {
    char *s = *cursor;
    if (!s || !*s) return NULL;
    if (++*number == 1 && !strncmp(s, "\xef\xbb\xbf", 3)) s += 3;
    char *end = strchr(s, '\n');
    if (end) *end++ = 0;
    *cursor = end;
    s[strcspn(s, "\r#")] = 0;
    return s + strspn(s, " \t");
}

// Take the kind and gloss from the right so texture names can contain spaces.
static char *last_word(char *s) {
    char *p = s + strlen(s);
    while (p > s && (p[-1] == ' ' || p[-1] == '\t')) *--p = 0;
    while (p > s && p[-1] != ' ' && p[-1] != '\t') p--;
    char *word = p;
    while (p > s && (p[-1] == ' ' || p[-1] == '\t')) *--p = 0;
    return p == s ? NULL : word;
}

static int kind_of(const char *s) {
    static const char *const names[] = {
        [VK_MATL_KIND_KEEP] = "keep",       [VK_MATL_KIND_CLOTH] = "cloth",
        [VK_MATL_KIND_LEATHER] = "leather", [VK_MATL_KIND_SILK] = "silk",
        [VK_MATL_KIND_METAL] = "metal",     [VK_MATL_KIND_FUR] = "fur",
        [VK_MATL_KIND_SKIN] = "skin",       [VK_MATL_KIND_GLASS] = "glass",
    };
    for (int i = 0; i <= VK_MATL_KIND_GLASS; i++)
        if (!strcasecmp(s, names[i])) return i;
    return -1;
}

static int gloss_of(const char *s) {
    if (!strcasecmp(s, "matte")) return 1;
    if (!strcasecmp(s, "satin")) return 12;
    if (!strcasecmp(s, "polished")) return 24;
    if (!strcasecmp(s, "mirror")) return 31;
    if (!*s || s[strspn(s, "0123456789")]) return -1;
    long gloss = strtol(s, NULL, 10);
    return gloss <= 31 ? (int)gloss : -1;
}

static int is_id(const char *s) { return strlen(s) == 16 && strspn(s, "0123456789abcdefABCDEF") == 16; }

static int by_name(const void *a, const void *b) {
    return strcasecmp(((const Rule *)a)->name, ((const Rule *)b)->name);
}

static int by_line(const void *a, const void *b) { return ((const Rule *)a)->line - ((const Rule *)b)->line; }

static int by_id(const void *a, const void *b) {
    uint64_t x = ((const Rule *)a)->id, y = ((const Rule *)b)->id;
    return x == y ? by_line(a, b) : x < y ? -1 : 1;
}

// Search the short list of requests for each row in the index. Its other columns describe the texture.
static void resolve_names(Rule *rules, size_t count) {
    char *index = read_text("matl-index.tsv");
    if (!index) {
        rt_log("glossy.txt: texture names need matl-index.tsv beside totk.ini");
        return;
    }
    qsort(rules, count, sizeof *rules, by_name);
    char *cursor = index, *s;
    int line = 0;
    while ((s = next_line(&cursor, &line))) {
        if (!*s) continue;
        char *name = strchr(s, '\t');
        if (name) *name++ = 0;
        if (!name || !*name || *name == '\t' || !is_id(s) || !strtoull(s, NULL, 16)) {
            rt_log("matl-index.tsv line %d: invalid id or name", line);
            continue;
        }
        name[strcspn(name, "\t")] = 0;
        Rule key = {.name = name};
        Rule *hit = bsearch(&key, rules, count, sizeof *rules, by_name);
        if (!hit) continue;
        while (hit > rules && !by_name(hit - 1, &key)) hit--;
        for (; hit < rules + count && !by_name(hit, &key); hit++)
            if (!hit->id) hit->id = strtoull(s, NULL, 16);
    }
    free(index);
    for (size_t i = 0; i < count; i++)
        if (!rules[i].id) rt_log("glossy.txt line %d: texture '%s' absent from matl-index.tsv", rules[i].line, rules[i].name);
}

void matl_list_load(void (*add)(uint64_t id, uint8_t mark)) {
    char *list = read_text("glossy.txt");
    if (!list) return;
    Rule *rules = NULL;
    size_t count = 0, cap = 0;
    char *cursor = list, *s;
    int line = 0, names = 0;
    while ((s = next_line(&cursor, &line))) {
        if (!*s) continue;
        char *g = last_word(s), *k = last_word(s);
        int kind = k ? kind_of(k) : -1, gloss = g ? gloss_of(g) : -1;
        int hex = is_id(s);
        uint64_t id = hex ? strtoull(s, NULL, 16) : 0;
        if (kind < 0 || gloss < 0 || (hex && !id)) {
            rt_log("glossy.txt line %d: expected texture name or nonzero hex id, material kind and gloss 0..31", line);
            continue;
        }
        if (count == cap) {
            cap = cap ? cap * 2 : 16;
            Rule *more = realloc(rules, cap * sizeof *rules);
            if (!more) {
                rt_log("glossy.txt: out of memory reading line %d", line);
                break;
            }
            rules = more;
        }
        names |= !hex;
        rules[count++] = (Rule){s, id, line, VK_MATL_MARK(kind, gloss)};
    }
    if (names) resolve_names(rules, count);
    // Two names can share one content id, and a direct id can override either. Resolve before calling add,
    // which only stores nonzero marks.
    if (count > 1) {
        qsort(rules, count, sizeof *rules, by_id);
        for (size_t i = 1; i < count; i++)
            if (rules[i - 1].id == rules[i].id) rules[i - 1].mark = 0;
        qsort(rules, count, sizeof *rules, by_line);
    }
    for (size_t i = 0; i < count; i++)
        if (rules[i].id && rules[i].mark) add(rules[i].id, rules[i].mark);
    free(rules);
    free(list);
}
