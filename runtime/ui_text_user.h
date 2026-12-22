// Community translation files (docs/translating.md): <exe_dir>/lang/*.txt and the files the release carries (the
// repository's lang/), read at the first menu text and on Reload. A file either adds a menu language the catalog lacks or corrects strings of one it has; its strings win over
// the built-in ones. ui_text.c asks here before its own rows.
#pragma once

#include "ui_text.h"

typedef struct {
    const char *code;         // @language: the menu language code, TOTK_MENU_LANG takes it ("pl", "de")
    const char *name;         // @name: the language in its own words ("Polski"); the code when missing
    const char *translators;  // @translators: who wrote it, as they want to be credited
    const char *discord;      // @discord: their Discord names, "" when not given
    const char *file;         // file name in the lang folder
    int strings;              // ids the file translates
    int skipped;              // lines left out (unknown id, placeholders unlike the English, too long); see the log
    int builtin;              // 1 when the catalog has its own menu text for code: the file corrects that language
    int shipped;              // 1 for a file the release carries (the repository's lang/), not the player's own
} UiUserLang;

// Files read, in file-name order. A second file for the same code is left out (logged).
int ui_text_user_count(void);
const UiUserLang *ui_text_user_at(int i);
const UiUserLang *ui_text_user_find(const char *code);
// The file text for id in lang, NULL when no file gives one.
const char *ui_text_user_get(const char *lang, UiTextId id);
// Calls visit(ctx, text) for every file string of lang and its name and credits (the menu font builder).
void ui_text_user_visit(const char *lang, void (*visit)(void *ctx, const char *text), void *ctx);
// Reads the folder again. The old tables stay allocated: another thread may still hold one of their strings.
void ui_text_user_reload(void);
// Changes each time the folder is read, so menu_text resolves the menu language again.
unsigned ui_text_user_generation(void);
// <exe_dir>/lang into out; 0 when it does not fit.
int ui_text_user_dir(char *out, size_t cap);
// Writes <exe_dir>/lang/template-<lang>.txt: every menu id with its English text as a comment and lang's current text
// (empty when it has none) as the value, so a translator starts from what is there. The path written into out; 0 on
// failure.
int ui_text_user_export(const char *lang, char *out, size_t cap);
// The id of a name ("UI_MENU_TITLE"), -1 when unknown. For the probe.
int ui_text_user_id(const char *name);
// Reads dir in place of <exe_dir>/lang (the test, tests/ui_text_user_check.c).
void ui_text_user_reload_from(const char *dir);
