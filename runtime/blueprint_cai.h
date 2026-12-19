// Based on runtime/blueprint_cai.h of upstream pull request #1228 (valentderah/totk-pc-recomp, "Add in-game .cai and
// .txt Autobuild blueprint import", by kaiyao7), MIT. Trimmed to what the import and export need (the 3D preview's
// fields are gone) and made stricter: a glue record that names a part outside the build is refused.
//
// A CAI blob is the game's CombinedActorInfo, one Autobuild creation: 6688 bytes holding up to 21 parts. The layout is
// the community research (TotkMods/Research ".imhex/cai.hexpat", McSpazzy/cai2json), checked against the drafts in
// game 1.2.1 save files:
//
//   0x0000  header, 12 bytes: "CmbAct", 2 pad bytes, version (2), part count, part count - 1, pad
//   0x000c  21 part records of 280 bytes: three matrices (152 bytes of floats), the part's actor name (64 bytes) and
//           the name of the material fused onto it (64 bytes, empty when none)
//   0x1704  21 glue records of 12 bytes: two u32 matrix numbers, then the two joined parts' indices; unused records are
//           all zero (both indices 0)
//   0x1800  the bounding box the game frames the draft with: six floats (min x, y, z, max x, y, z)
//   0x1818  520 bytes this parser does not interpret
//
// Three file sizes turn up and only the first 6688 bytes are the blob: 6688 (the blob alone, what the save holds),
// 6712 (plus two camera vectors, what save editors and build sites distribute) and 7840 (a draft the game saved
// mid-build). Anything past 6688 is ignored.
#pragma once

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define BPC_BLOB_SIZE 6688
#define BPC_MAX_ACTORS 21
#define BPC_NAME_FIELD 64
#define BPC_VERSION 2

enum BpcResult {
    BPC_OK = 0,
    BPC_TOO_SHORT,      // fewer than 6688 bytes
    BPC_BAD_MAGIC,      // does not start with "CmbAct"
    BPC_BAD_VERSION,    // the version byte is not 2
    BPC_BAD_COUNT,      // part count outside 1..21, or its second copy does not match
    BPC_BAD_ACTOR,      // a part's name is empty or not printable, or a number in the blob is not finite
    BPC_BAD_BOND,       // a glue record joins a part the build does not have
    BPC_UNSUPPORTED,    // a container this port knows but does not read (.totkab's "TOTKAuto")
};

// A parsed blueprint. The pointers borrow from the parsed buffer, which must stay alive.
typedef struct {
    const uint8_t *blob;                    // the first 6688 bytes of the input
    int actors;                             // 1..21
    const char *names[BPC_MAX_ACTORS];      // each part's actor name, NUL-terminated inside the blob
    const char *fused[BPC_MAX_ACTORS];      // the material fused onto the part, or NULL
} BpcBlueprint;

// Checks data (size bytes) and fills out on BPC_OK only.
enum BpcResult bpc_parse(const void *data, size_t size, BpcBlueprint *out);
const char *bpc_result_text(enum BpcResult result);

#ifdef __cplusplus
}
#endif
