// Checks an Autobuild share code, .cai or .txt file outside the game with the game's own rules, for tools that handle
// shared builds (the Discord channel's checker, scripts): runtime/autobuild_code.c reads it and autobuild_parts_ok
// checks its parts against actor name lists.
//
//   autobuild_check <file> [--actors <list>]...
//
// <file> holds a share code (chat formatting around it is fine), a .txt build export or a .cai file. Each --actors
// list is a text file with one actor name per line (the Pack/Actor/<name>.pack.zs files of a game or a mod); a part
// must be in one of them. Without a list the parts are not looked up and only characters are refused.
//
// Prints one line of JSON: {"ok", "why", "bad", "parts", "names", "fused", "camera", "code"}. "code" is the build's
// share code as the game's Copy share code makes it. Exit status 0 when ok, 1 when refused, 2 on a usage error.
//
// Build: clang -O2 -I runtime tools/autobuild_check.c runtime/autobuild_code.c runtime/blueprint_cai.c
//        runtime/blueprint_inflate.c -lzstd -o autobuild_check  (plus a platform/platform.h providing the three
//        file calls; tests/autobuild_code_check.py shows the stand-in).
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "autobuild_code.h"

static char **g_names;
static size_t g_n, g_cap;

static int cmp_str(const void *a, const void *b) { return strcmp(*(char *const *)a, *(char *const *)b); }

static int load_list(const char *path) {
    FILE *f = fopen(path, "rb");
    if (!f) return 0;
    char line[256];
    while (fgets(line, sizeof line, f)) {
        size_t n = strcspn(line, "\r\n");
        line[n] = 0;
        if (!n) continue;
        if (g_n == g_cap) {
            g_cap = g_cap ? g_cap * 2 : 4096;
            char **grown = realloc(g_names, g_cap * sizeof *g_names);
            if (!grown) {
                fclose(f);
                return 0;
            }
            g_names = grown;
        }
        g_names[g_n] = malloc(n + 1);
        if (!g_names[g_n]) break;
        memcpy(g_names[g_n++], line, n + 1);
    }
    fclose(f);
    return 1;
}

// The RomFS lookup autobuild_parts_ok asks: "Pack/Actor/<name>.pack.zs" is in a list.
static int exists(const char *rel) {
    static const char pre[] = "Pack/Actor/", suf[] = ".pack.zs";
    size_t n = strlen(rel), lp = sizeof pre - 1, ls = sizeof suf - 1;
    if (n <= lp + ls || strncmp(rel, pre, lp) || strcmp(rel + n - ls, suf)) return 0;
    char name[160];
    snprintf(name, sizeof name, "%.*s", (int)(n - lp - ls), rel + lp);
    const char *key = name;
    return bsearch(&key, g_names, g_n, sizeof *g_names, cmp_str) != NULL;
}

// Names are printable ASCII (blueprint_cai.c refuses anything else); only quotes and backslashes need escaping.
static void put_str(const char *s) {
    putchar('"');
    for (; s && *s; s++) {
        if (*s == '"' || *s == '\\') putchar('\\');
        putchar(*s);
    }
    putchar('"');
}

int main(int argc, char **argv) {
    const char *file = NULL;
    int lists = 0;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--actors") && i + 1 < argc) {
            if (!load_list(argv[++i])) {
                fprintf(stderr, "autobuild_check: cannot read %s\n", argv[i]);
                return 2;
            }
            lists++;
        } else if (!file) {
            file = argv[i];
        } else {
            fprintf(stderr, "usage: autobuild_check <file> [--actors <list>]...\n");
            return 2;
        }
    }
    if (!file) {
        fprintf(stderr, "usage: autobuild_check <file> [--actors <list>]...\n");
        return 2;
    }
    if (g_n) qsort(g_names, g_n, sizeof *g_names, cmp_str);

    static uint8_t full[AB_FULL_SIZE];
    int camera = 0;
    const char *why = "";
    BpcBlueprint bp;
    const char *bad = "";
    int ok = ab_read_file(file, full, &camera, &why) && bpc_parse(full, BPC_BLOB_SIZE, &bp) == BPC_OK;
    if (ok) why = "";
    if (ok && !autobuild_parts_ok(&bp, 0, lists ? exists : NULL, &bad)) {
        ok = 0;
        // the part check names the part, not the rule: a part found in the lists was refused as a character
        char rel[160];
        snprintf(rel, sizeof rel, "Pack/Actor/%s.pack.zs", bad);
        why = !lists || exists(rel) ? "character" : "missing part";
    }
    printf("{\"ok\": %s, \"why\": ", ok ? "true" : "false");
    put_str(why);
    printf(", \"bad\": ");
    put_str(bad);
    if (ok || !strcmp(why, "character") || !strcmp(why, "missing part")) {
        printf(", \"parts\": %d, \"names\": [", bp.actors);
        for (int k = 0; k < bp.actors; k++) {
            if (k) printf(", ");
            put_str(bp.names[k]);
        }
        printf("], \"fused\": [");
        for (int k = 0; k < bp.actors; k++) {
            if (k) printf(", ");
            put_str(bp.fused[k] ? bp.fused[k] : "");
        }
        printf("], \"camera\": %s", camera ? "true" : "false");
        static char code[AB_CODE_MAX];
        if (ok && ab_encode(full, code, sizeof code)) {
            printf(", \"code\": ");
            put_str(code);
        }
    }
    printf("}\n");
    return ok ? 0 : 1;
}
