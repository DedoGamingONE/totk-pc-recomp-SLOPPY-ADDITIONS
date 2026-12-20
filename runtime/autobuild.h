// Autobuild share codes in the game (autobuild.c): adding a shared blueprint to the loaded save's Autobuild history and
// copying a history entry out as a share code or a .cai file. The menu's Autobuild tab (ui/autobuild_page.cpp) drives
// it; autobuild_code.h reads and writes the codes and files.
//
// Every call that touches the game's memory runs on the worker thread this file owns, because finding the history
// walks the guest heap (about 0.3 s). The page asks with autobuild_request_* and reads the answer with
// autobuild_status / autobuild_history_copy.
#pragma once

#include <stddef.h>
#include <stdint.h>

#include "autobuild_code.h"
#include "blueprint_cai.h"

#ifdef __cplusplus
extern "C" {
#endif

// What the last request ended in. The page shows its own text for each.
enum AbStatus {
    AB_IDLE = 0,
    AB_BUSY,
    AB_IMPORTED,        // added as the newest card
    AB_EXPORTED,        // the code is on the clipboard (and the file written, when asked)
    AB_LISTED,          // the history was read
    AB_ERR_INPUT,       // the code, text or file is not a blueprint (detail: why)
    AB_ERR_PARTS,       // a part is not in this game's files, or is a character (detail: the part)
    AB_ERR_NO_SAVE,     // no save loaded, or its history is not in memory yet
    AB_ERR_EMPTY,       // the history has no entry at all: the game has not made its arrays recognisable yet
    AB_ERR_ALL_FAVS,    // the history is full and every entry is a favourite
    AB_ERR_NEEDS_SAVE,  // the history is full and its favourites cannot be read: save the game, then try again
    AB_ERR_WRITE,       // the memory could not be written; nothing was changed
};

typedef struct {
    int filled;             // 0 for an empty entry
    int age;                // 0 is the card drawn first
    int entry;              // its index in the save's arrays
    int parts;
    int favourite;          // -1 unknown
    char first[64];         // the first part's actor name
    char summary[160];      // "SpObj_Fan_A_01 x3, SpObj_Wheel..." for the list
} AbEntry;

// Requests, answered on the worker thread. Each returns 0 when one is already running.
int autobuild_request_import_text(const char *text, size_t n);   // a code or a .txt export (the clipboard's text)
int autobuild_request_import_file(const char *path);
int autobuild_request_export(int entry, const char *cai_path);   // cai_path NULL: the code goes to the clipboard only
int autobuild_request_list(void);

// The last request's result: the status and, for errors, a detail line in English (an actor name, a reason).
enum AbStatus autobuild_status(char *detail, size_t cap);
// The history as last read (autobuild_request_list, and after every import), in display order: filled entries first.
// Returns how many entries were copied.
int autobuild_history_copy(AbEntry out[AB_SLOTS]);

// Per presented frame (ui/menu.cpp): the test hooks TOTK_TEST_AUTOBUILD / TOTK_TEST_AUTOBUILD_EXPORT.
void autobuild_tick(void);

#ifdef __cplusplus
}
#endif
