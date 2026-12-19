// Autobuild share codes and blueprint files: everything that turns text or a file into the 6688-byte CAI blob the
// game stores (blueprint_cai.h), and a blob back into a code a player can paste into a chat.
//
// Three inputs are read, decided by their content:
//   - a share code: "AUTOBUILD1:" and then Base64 of a zstd frame (with its checksum) holding the blob and the 24 bytes
//     of its camera, the 6712-byte form a .cai file distributes (blueprint_cai.h). Spaces, line
//     breaks and the backticks of a chat's code block anywhere in it are skipped, so a code copied out of a message
//     still reads.
//   - a build site's ".txt" export: a JSON object whose "combinedActorInfoBase64" member is the blob, gzip-compressed
//     and Base64-encoded (the member scan comes from upstream pull request #1228's runtime/blueprint_txt.c, by kaiyao7,
//     MIT).
//   - a ".cai" file: the blob itself, 6688 bytes or longer; one of exactly 6712 bytes carries the camera too.
// Every input ends in bpc_parse, so one validator decides whether anything may reach the save data.
#pragma once

#include <stddef.h>
#include <stdint.h>

#include "blueprint_cai.h"

#ifdef __cplusplus
extern "C" {
#endif

#define AB_CODE_PREFIX "AUTOBUILD1:"
#define AB_CODE_MAX 16384      // room for the longest code of a 21-part build, with margin
#define AB_FILE_MAX 262144     // a file larger than this is not a blueprint
#define AB_CAMERA_BYTES 24     // the camera vectors after the blob: the position the draft is pictured from, then the
                               // point it looks at
#define AB_FULL_SIZE (BPC_BLOB_SIZE + AB_CAMERA_BYTES)

// Turns text or file bytes (n bytes, not necessarily NUL-terminated) into full: the blob, then the camera when the
// input carries one (*has_camera 1; the camera bytes are zero otherwise). 1 on success; on failure *why says why in
// English (for the log; the menu shows its own text).
int ab_decode(const void *text, size_t n, uint8_t full[AB_FULL_SIZE], int *has_camera, const char **why);

// Reads the file at path (.cai, .txt or a file holding a share code) the same way. 1 on success.
int ab_read_file(const char *path, uint8_t full[AB_FULL_SIZE], int *has_camera, const char **why);

// The share code of full (blob and camera) into out (cap bytes, NUL-terminated). The length without the NUL, 0 when it
// does not fit or zstd failed.
size_t ab_encode(const uint8_t full[AB_FULL_SIZE], char *out, size_t cap);

// Writes full to path as a 6712-byte .cai file, the form save editors and build sites distribute. 1 on success.
int ab_write_cai(const char *path, const uint8_t full[AB_FULL_SIZE]);

#define AB_SLOTS 30   // entries in the save's Autobuild history

// The part check, also for tests: 0 when every part and fused material exists in the RomFS as served and is not a
// character (unless AUTOBUILD_ANY_PARTS = 1); *bad names the first part that is not. exists is the RomFS lookup.
int autobuild_parts_ok(const BpcBlueprint *bp, int any_parts, int (*exists)(const char *rel), const char **bad);

// The insert a new creation causes in a history that is full (upstream pull request #1228's bp_rotate_ages): the
// oldest entry that is not a favourite is replaced and takes age 0, every newer card moves down by one. -1 when nothing may be written.
int autobuild_rotate_ages(const int32_t ages[AB_SLOTS], uint32_t fav_bits, int32_t rotated[AB_SLOTS]);
// The same for a history with free entries (age -1): the lowest free entry takes age 0 and every filled one rises by
// one. -1 when the ages do not have that shape.
int autobuild_fill_ages(const int32_t ages[AB_SLOTS], int32_t rotated[AB_SLOTS]);

#ifdef __cplusplus
}
#endif
