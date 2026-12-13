// In-game import of 1.4.3 Brazilian Portuguese text (Mals/USpt) into a 1.2.1 install (ptbr_import.h).
// Runs tools/import_ptbr.py with the setup's Python named by build-cache/rebuild.txt (same kit_tools pattern as
// update.c) and polls build-cache/ptbr-import-status.json so no console window opens and the UI never blocks.
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "folder_pick.h"
#include "host.h"
#include "ov.h"
#include "platform/platform.h"
#include "ptbr_import.h"

#define STATUS_REL "build-cache/ptbr-import-status.json"
#define IMPORT_TIMEOUT_S 180u

static PlatMutex g_lock = PLAT_MUTEX_INIT;
static PtBrImportState g_state = PTBR_IDLE;
static char g_text[1024];
static char g_pending_source[2048];
static char g_keys_type[128];
static uint64_t g_started_ms, g_done_secs, g_next_poll_ms;

static int install_dir(char *out, size_t cap) {
    if (!plat_exe_path(out, cap)) return 0;
    char *cut = plat_last_sep(out);
    if (!cut) return 0;
    cut[1] = 0;
    return 1;
}

static int kit_import_tools(const char *dir, char *python, size_t pcap, char *script, size_t scap) {
    char path[PLAT_PATH_MAX + 64];
    snprintf(path, sizeof path, "%sbuild-cache/rebuild.txt", dir);
    uint64_t n = 0;
    char *text = (char *)plat_file_read(path, &n);
    if (!text) return 0;
    char *lines[5] = {0};
    int k = 0;
    for (char *p = text; k < 5 && p < text + n;) {
        char *e = memchr(p, '\n', (size_t)(text + n - p));
        if (!e) e = text + n;
        if (e > p && e[-1] == '\r') e[-1] = 0;
        *e = 0;
        lines[k++] = p;
        p = e + 1;
    }
    int ok = k >= 4 && !strcmp(lines[1], "-c");
    char root[PLAT_PATH_MAX] = "";
    if (ok) {
        const char *at0 = plat_path_absolute(lines[0]) ? "" : dir;
        ok = snprintf(python, pcap, "%s%s", at0, lines[0]) < (int)pcap &&
             snprintf(root, sizeof root, "%s", lines[3]) < (int)sizeof root;
    }
    free(text);
    if (!ok || !plat_file_exists(python)) return 0;
    const char *at = plat_path_absolute(root) ? "" : dir;
    if (snprintf(script, scap, "%s%s/tools/import_ptbr.py", at, root) >= (int)scap) return 0;
    return plat_file_exists(script);
}

int ptbr_import_supported(void) {
    if (RT_V143) return 0;
    static int known = -1;
    if (known < 0) {
        char dir[PLAT_PATH_MAX], python[PLAT_PATH_MAX + 64], script[PLAT_PATH_MAX + 64];
        known = install_dir(dir, sizeof dir) && kit_import_tools(dir, python, sizeof python, script, sizeof script);
    }
    return known;
}

static const char *base_name(const char *p) {
    const char *b = p;
    for (const char *q = p; *q; q++)
        if (*q == '/' || *q == '\\') b = q + 1;
    return b;
}

static int ends_ci(const char *s, const char *suf) {
    size_t ns = strlen(s), nf = strlen(suf);
    return ns >= nf && !strcasecmp(s + ns - nf, suf);
}

static int is_switch_update(const char *path) {
    return ends_ci(path, ".nsp") || ends_ci(path, ".xci") || ends_ci(path, ".nsz");
}

static int find_nearby_keys(const char *source, const char *dir) {
    char p[2200];
    // Same directory as source
    snprintf(p, sizeof p, "%s", source);
    char *sep = plat_last_sep(p);
    if (sep) {
        *sep = 0;
        char k[2250];
        if (snprintf(k, sizeof k, "%s/prod.keys", p) < (int)sizeof k && plat_file_exists(k)) return 1;
        char *sep2 = plat_last_sep(p);
        if (sep2) {
            *sep2 = 0;
            if (snprintf(k, sizeof k, "%s/prod.keys", p) < (int)sizeof k && plat_file_exists(k)) return 1;
        }
    }
    if (dir && snprintf(p, sizeof p, "%sprod.keys", dir) < (int)sizeof p && plat_file_exists(p)) return 1;
    const char *home = getenv("USERPROFILE");
    if (!home || !*home) home = getenv("HOME");
    if (home && *home && snprintf(p, sizeof p, "%s/.switch/prod.keys", home) < (int)sizeof p && plat_file_exists(p))
        return 1;
    return 0;
}

static void set_state(PtBrImportState s, const char *msg) {
    plat_mutex_lock(&g_lock);
    g_state = s;
    snprintf(g_text, sizeof g_text, "%s", msg ? msg : "");
    if (s != PTBR_IMPORTING) g_done_secs = (plat_now_ms() - g_started_ms) / 1000;
    plat_mutex_unlock(&g_lock);
}

// Parse a simple JSON string field from status JSON written by tools/import_ptbr.py (ensure_ascii=True).
static int json_str(const char *doc, const char *key, char *out, size_t cap) {
    char pat[64];
    snprintf(pat, sizeof pat, "\"%s\"", key);
    const char *p = strstr(doc, pat);
    if (!p) return 0;
    p = strchr(p + strlen(pat), ':');
    if (!p) return 0;
    while (*++p == ' ' || *p == '\t') {}
    if (*p != '"') return 0;
    p++;
    size_t i = 0;
    while (*p && *p != '"' && i + 1 < cap) {
        if (*p == '\\' && p[1]) {
            p++;
            out[i++] = (*p == 'n' || *p == 'r') ? ' ' : *p;
        } else {
            out[i++] = *p;
        }
        p++;
    }
    out[i] = 0;
    return 1;
}

static void launch_import(const char *source, const char *keys) {
    char dir[PLAT_PATH_MAX], python[PLAT_PATH_MAX + 64], script[PLAT_PATH_MAX + 64], status_path[PLAT_PATH_MAX + 64];
    if (!install_dir(dir, sizeof dir) || !kit_import_tools(dir, python, sizeof python, script, sizeof script)) {
        set_state(PTBR_FAILED, "the setup's build kit is missing next to totk.exe");
        return;
    }
    // Strip trailing separator for --dest
    char dest[PLAT_PATH_MAX];
    snprintf(dest, sizeof dest, "%s", dir);
    size_t dl = strlen(dest);
    if (dl > 1 && (dest[dl - 1] == '/' || dest[dl - 1] == '\\')) dest[dl - 1] = 0;

    snprintf(status_path, sizeof status_path, "%s" STATUS_REL, dir);
    plat_file_delete(status_path);

    const char *argv[12];
    int n = 0;
    argv[n++] = python;
    argv[n++] = script;
    argv[n++] = "--dest";
    argv[n++] = dest;
    argv[n++] = "--source";
    argv[n++] = source;
    if (keys && *keys) {
        argv[n++] = "--keys";
        argv[n++] = keys;
    }
    argv[n++] = "--status";
    argv[n++] = status_path;
    argv[n] = NULL;

    plat_mutex_lock(&g_lock);
    g_started_ms = plat_now_ms();
    g_next_poll_ms = g_started_ms + 200;
    g_state = PTBR_IMPORTING;
    snprintf(g_text, sizeof g_text, "%s", base_name(source));
    plat_mutex_unlock(&g_lock);

    rt_log("ptbr: starting import from %s", source);
    if (!plat_spawn(argv, dest)) {
        rt_log("ptbr: failed to launch %s %s", python, script);
        set_state(PTBR_FAILED, "cannot start the importer process");
    }
}

static void on_keys_picked(const char *path, void *ctx) {
    (void)ctx;
    char source[2048];
    plat_mutex_lock(&g_lock);
    snprintf(source, sizeof source, "%s", g_pending_source);
    g_pending_source[0] = 0;
    plat_mutex_unlock(&g_lock);
    if (!path) {
        set_state(PTBR_IDLE, "");
        return;
    }
    launch_import(source, path);
}

static void on_source_picked(const char *path, void *ctx) {
    (void)ctx;
    if (!path) {
        set_state(PTBR_IDLE, "");
        return;
    }
    char dir[PLAT_PATH_MAX] = "";
    install_dir(dir, sizeof dir);
    if (is_switch_update(path) && !find_nearby_keys(path, dir)) {
        char keys_type[128];
        plat_mutex_lock(&g_lock);
        snprintf(g_pending_source, sizeof g_pending_source, "%s", path);
        snprintf(keys_type, sizeof keys_type, "%s", g_keys_type);
        g_state = PTBR_PICKING_KEYS;
        snprintf(g_text, sizeof g_text, "%s", base_name(path));
        plat_mutex_unlock(&g_lock);
        file_pick(path, *keys_type ? keys_type : "prod.keys", "keys", on_keys_picked, NULL);
        return;
    }
    launch_import(path, NULL);
}

void ptbr_import_start(const char *source_type_name, const char *keys_type_name) {
    if (!ptbr_import_supported()) return;
    plat_mutex_lock(&g_lock);
    if (g_state == PTBR_PICKING || g_state == PTBR_PICKING_KEYS || g_state == PTBR_IMPORTING) {
        plat_mutex_unlock(&g_lock);
        return;
    }
    g_state = PTBR_PICKING;
    g_text[0] = 0;
    snprintf(g_keys_type, sizeof g_keys_type, "%s", keys_type_name ? keys_type_name : "prod.keys");
    plat_mutex_unlock(&g_lock);
    file_pick("", source_type_name ? source_type_name : "1.4.3 Portuguese text", "zs;bin;nsp;xci;nsz",
              on_source_picked, NULL);
}

void ptbr_import_file(const char *source_path, const char *keys_path) {
    if (!source_path || !*source_path || !ptbr_import_supported()) return;
    plat_mutex_lock(&g_lock);
    if (g_state == PTBR_PICKING || g_state == PTBR_PICKING_KEYS || g_state == PTBR_IMPORTING) {
        plat_mutex_unlock(&g_lock);
        return;
    }
    plat_mutex_unlock(&g_lock);
    launch_import(source_path, keys_path);
}

int ptbr_import_remove(void) {
    char file[2100];
    if (!ov_pt_br_pack_path(file, sizeof file)) return 0;
    plat_file_delete(file);
    char dir[PLAT_PATH_MAX];
    if (install_dir(dir, sizeof dir)) {
        char p[PLAT_PATH_MAX + 64];
        if (snprintf(p, sizeof p, "%sromfs-pt-br/Mals", dir) < (int)sizeof p) plat_fs_rmdir(p);
        if (snprintf(p, sizeof p, "%sromfs-pt-br", dir) < (int)sizeof p) plat_fs_rmdir(p);
    }
    rt_log("ptbr: removed %s", file);
    set_state(PTBR_IDLE, "");
    return 1;
}

static void poll_status(void) {
    uint64_t now = plat_now_ms();
    plat_mutex_lock(&g_lock);
    if (g_state != PTBR_IMPORTING || now < g_next_poll_ms) {
        plat_mutex_unlock(&g_lock);
        return;
    }
    g_next_poll_ms = now + 200;
    uint64_t elapsed_s = (now - g_started_ms) / 1000;
    plat_mutex_unlock(&g_lock);

    char dir[PLAT_PATH_MAX], status_path[PLAT_PATH_MAX + 64];
    if (!install_dir(dir, sizeof dir)) return;
    snprintf(status_path, sizeof status_path, "%s" STATUS_REL, dir);
    uint64_t n = 0;
    char *doc = (char *)plat_file_read(status_path, &n);
    if (doc) {
        char st[32] = "", msg[512] = "";
        json_str(doc, "state", st, sizeof st);
        json_str(doc, "message", msg, sizeof msg);
        free(doc);
        if (!strcmp(st, "done")) {
            rt_log("ptbr: import succeeded (%s)", msg);
            set_state(PTBR_DONE, msg);
            return;
        }
        if (!strcmp(st, "failed")) {
            rt_log("ptbr: import failed: %s", msg);
            set_state(PTBR_FAILED, *msg ? msg : "import failed");
            return;
        }
    }
    if (elapsed_s > IMPORT_TIMEOUT_S) {
        rt_log("ptbr: import timed out after %llu s", (unsigned long long)elapsed_s);
        set_state(PTBR_FAILED, "importer timed out");
    }
}

PtBrImportState ptbr_import_state(char *out, size_t cap, uint64_t *seconds) {
    poll_status();
    plat_mutex_lock(&g_lock);
    PtBrImportState s = g_state;
    if (out && cap) snprintf(out, cap, "%s", g_text);
    if (seconds) *seconds = s == PTBR_IMPORTING ? (plat_now_ms() - g_started_ms) / 1000 : g_done_secs;
    plat_mutex_unlock(&g_lock);
    return s;
}
