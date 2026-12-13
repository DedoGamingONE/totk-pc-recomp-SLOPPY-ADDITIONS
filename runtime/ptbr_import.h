// In-game import of 1.4.3 Brazilian Portuguese text (Mals/USpt) into a 1.2.1 install (ptbr_import.c), for the F1
// menu's General tab (ui/menu.cpp row_pt_br_import). Runs tools/import_ptbr.py via the build kit's Python without a
// console window and polls build-cache/ptbr-import-status.json.
#pragma once
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    PTBR_IDLE,
    PTBR_PICKING,
    PTBR_PICKING_KEYS,
    PTBR_IMPORTING,
    PTBR_DONE,
    PTBR_FAILED,
} PtBrImportState;

// 1 when this build can run tools/import_ptbr.py (pre-1.4.3 build with the setup's build kit).
int ptbr_import_supported(void);

// Opens the file dialog for USpt.Product.*.sarc.zs, a 1.4.3 romfs.bin, or a 1.4.3 update NSP/XCI/NSZ. If an update
// file is chosen and prod.keys is not found nearby, opens a second dialog for prod.keys before running import_ptbr.py.
void ptbr_import_start(const char *source_type_name, const char *keys_type_name);

// Direct non-dialog import (for automated tests). keys may be NULL.
void ptbr_import_file(const char *source_path, const char *keys_path);

// Removes <exe_dir>/romfs-pt-br/Mals/EUen.Product.121.sarc.zs and cleans up empty parent folders. 1 if removed.
int ptbr_import_remove(void);

// Current import state; text (may be NULL) gets the file name (IMPORTING), summary (DONE) or error (FAILED);
// seconds (may be NULL) gets elapsed seconds.
PtBrImportState ptbr_import_state(char *text, size_t cap, uint64_t *seconds);

#ifdef __cplusplus
}
#endif
