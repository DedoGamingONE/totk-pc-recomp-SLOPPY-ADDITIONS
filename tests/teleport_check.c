// teleport.c's list of places without the game (tests/teleport_check.py).
#include "../runtime/teleport.c"
#include <assert.h>
#include <stdarg.h>
#include <stdlib.h>
void rt_log(const char *fmt, ...) { (void)fmt; }
void plat_mutex_lock(PlatMutex *m) { (void)m; }
void plat_mutex_unlock(PlatMutex *m) { (void)m; }
#define CHECK(x) do { if (!(x)) { printf("FAILED line %d: %s\n", __LINE__, #x); exit(1); } } while (0)
static void again(void) { memset(places, 0, sizeof places); count = loaded = 0; }
int main(void) {
    FILE *f = fopen(FILE_NAME, "wb");
    fputs("\xef\xbb\xbf-254 1087 120.5 Lookout Landing\r\n# a note\r\nnot a place\r\n10 20 nan bad\r\n1 2 3\r\n1 2 3   Zelda\xe2\x80\x99s house  \r\n", f);
    fclose(f);
    TpPlace p;
    CHECK(teleport_count() == 3);
    CHECK(teleport_get(0, &p) && p.at[0] == -254 && p.at[1] == 1087 && p.at[2] == 120.5f && !strcmp(p.name, "Lookout Landing"));
    CHECK(teleport_get(1, &p) && !strcmp(p.name, "Place 2"));
    CHECK(teleport_get(2, &p) && !strcmp(p.name, "Zelda\xe2\x80\x99s house"));
    float a[3] = {5, -6, 7.25f}, bad[3] = {NAN, 0, 0};
    CHECK(teleport_add(bad, "x") == -1);
    CHECK(teleport_add(a, NULL) == 3 && teleport_get(3, &p) && !strcmp(p.name, "Place 1"));
    CHECK(teleport_add(a, "") == 4 && teleport_get(4, &p) && !strcmp(p.name, "Place 3"));
    CHECK(teleport_rename(3, " Akkala\n ") && !teleport_rename(3, "  ") && !teleport_rename(9, "x") && !teleport_rename(-1, "x"));
    CHECK(teleport_delete(0) && !teleport_delete(4));
    char longname[80];
    memset(longname, 'a', 46), strcpy(longname + 46, "\xe2\x82\xac tail");   // the euro sign crosses the cut
    CHECK(teleport_rename(1, longname));
    again();
    CHECK(teleport_count() == 4);
    CHECK(teleport_get(2, &p) && !strcmp(p.name, "Akkala") && p.at[1] == -6 && fabsf(p.at[2] - 7.25f) <= 0.051f);
    CHECK(teleport_get(1, &p) && strlen(p.name) == 46);
    while (teleport_count() < TP_PLACES) CHECK(teleport_add(a, NULL) >= 0);
    CHECK(teleport_add(a, NULL) == -1);
    again();
    CHECK(teleport_count() == TP_PLACES);
    puts("teleport places: ok");
    return 0;
}
