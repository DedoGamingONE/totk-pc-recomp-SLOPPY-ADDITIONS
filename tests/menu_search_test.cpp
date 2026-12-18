// The F1 menu's fuzzy search scoring (runtime/ui/menu_search.cpp): typos, other names, ranking. Built and run by
// tests/menu_search_test.py.
#include <stdio.h>
#include <string.h>

#include "ui/menu_search.h"

static int failures, checks;
static void check(bool ok, const char *name) {
    checks++;
    printf("%s %s\n", ok ? "PASS" : "FAIL", name);
    if (!ok) failures++;
}

struct Row { const char *key, *label, *group, *page, *desc; };
static const Row rows[] = {
    {"TOTK_FPS_LIMIT", "Frame rate limit", "Frame rate", "Performance", "The highest frame rate the game runs at."},
    {"TOTK_HDR", "HDR output", "HDR output", "Color & HDR", "Sends the picture as HDR10."},
    {"TOTK_FREECAM_PATCH", "Free camera", "Free camera", "Camera & photo", "Leaves Link and flies."},
    {"TOTK_DOF_FOCUS_DIST", "Focus distance", "Depth of field", "Camera & photo", "Where the lens focuses."},
    {"QUICKSAVE_KEY#0", "Quick save key", "Port hotkeys", "Keybinds", "The key that starts quick save."},
    {"TOTK_RENDER_SCALE", "Render scale", "Scene upscaling", "Image quality", "The 3D scene's resolution."},
    {"TOTK_VOLUME", "Master volume", "Output", "Sound", "Everything the game plays."},
    {"TOTK_PERF_OVERLAY", "Performance overlay", "Overlay and profiler", "Performance", "Frame times on screen."},
};
enum { N = sizeof rows / sizeof *rows };

static int score(const char *q, int i) {
    const Row &r = rows[i];
    return search_score(q, r.label, search_aliases(r.key), r.key, r.group, r.page, r.desc);
}
static int best(const char *q) {
    int b = -1, bs = 0;
    for (int i = 0; i < N; i++) {
        int s = score(q, i);
        if (s > bs) bs = s, b = i;
    }
    return b;
}
static bool top(const char *q, const char *key) {
    int b = best(q);
    return b >= 0 && !strcmp(rows[b].key, key);
}

int main() {
    check(top("fps", "TOTK_FPS_LIMIT"), "fps finds the frame rate limit through its alias");
    check(top("frame rate", "TOTK_FPS_LIMIT"), "the start of the label ranks first");
    check(top("frmae rate", "TOTK_FPS_LIMIT"), "a swapped pair of letters still matches");
    check(top("hdr", "TOTK_HDR"), "hdr finds HDR output");
    check(top("photo mode", "TOTK_FREECAM_PATCH"), "photo mode finds the free camera, not a lens row");
    check(top("F6", "QUICKSAVE_KEY#0"), "F6 finds the quick save key");
    check(top("rndr scl", "TOTK_RENDER_SCALE"), "letters in order inside the label match");
    check(top("volme", "TOTK_VOLUME"), "a missing letter still matches");
    check(top("perfomance overlay", "TOTK_PERF_OVERLAY"), "a typo in one word of two still matches");
    check(top("FRAME_RATE", "TOTK_FPS_LIMIT"), "case and underscores are ignored");
    check(score("zzzz", 0) == 0, "a word nothing has gives no match");
    check(score("frame xylophone", 0) == 0, "every word of the query must match");
    check(score("", 0) == 0 && score("   ", 0) == 0, "an empty query matches nothing");
    check(score("totk", 0) == 0, "the TOTK_ prefix of a key is not a word of the row");
    check(search_score("Экран", "Экран", nullptr, nullptr, nullptr, nullptr, nullptr) > 0, "UTF-8 labels match as typed");
    printf("%d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
