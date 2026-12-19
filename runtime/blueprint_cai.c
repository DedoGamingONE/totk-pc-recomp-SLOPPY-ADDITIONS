// Checks a CAI blob (blueprint_cai.h) before it may reach the save data. Based on upstream pull request #1228's
// runtime/blueprint_cai.c (valentderah/totk-pc-recomp, by kaiyao7), MIT; this port's version keeps only the checks and
// the names and adds the glue-record check. Nothing in the blob is trusted: a damaged or hostile file is refused here.
#include <math.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "blueprint_cai.h"

enum {
    ACTOR_OFFSET = 12,
    ACTOR_BYTES = 280,
    ACTOR_FLOATS = 38,          // the three matrices, (64 + 64 + 24) / 4
    ACTOR_NAME = 152,
    ACTOR_FUSED = 216,
    BOND_OFFSET = 5892,         // 12 + 21 * 280
    BOND_BYTES = 12,
    BBOX_OFFSET = 6144,
    BBOX_FLOATS = 6,
};

static float read_float(const uint8_t *p) {
    float v;
    memcpy(&v, p, sizeof v);
    return v;
}

// A name field: printable ASCII ending in a NUL inside its 64 bytes. *name is NULL for an empty field.
static int name_field(const uint8_t *field, const char **name) {
    const uint8_t *end = memchr(field, 0, BPC_NAME_FIELD);
    if (!end) return 0;
    for (const uint8_t *p = field; p < end; p++)
        if (*p < 0x20 || *p > 0x7e) return 0;
    *name = end == field ? NULL : (const char *)field;
    return 1;
}

enum BpcResult bpc_parse(const void *data, size_t size, BpcBlueprint *out) {
    if (!out) return BPC_TOO_SHORT;
    memset(out, 0, sizeof *out);
    if (!data) return BPC_TOO_SHORT;
    if (size >= 8 && !memcmp(data, "TOTKAuto", 8)) return BPC_UNSUPPORTED;
    if (size < BPC_BLOB_SIZE) return BPC_TOO_SHORT;
    const uint8_t *blob = data;
    if (memcmp(blob, "CmbAct", 6)) return BPC_BAD_MAGIC;
    if (blob[8] != BPC_VERSION) return BPC_BAD_VERSION;
    const int n = blob[9];
    if (n < 1 || n > BPC_MAX_ACTORS || blob[10] != n - 1) return BPC_BAD_COUNT;

    BpcBlueprint bp;
    memset(&bp, 0, sizeof bp);
    for (int k = 0; k < n; k++) {
        const uint8_t *a = blob + ACTOR_OFFSET + (size_t)k * ACTOR_BYTES;
        for (int i = 0; i < ACTOR_FLOATS; i++)
            if (!isfinite(read_float(a + i * 4))) return BPC_BAD_ACTOR;
        if (!name_field(a + ACTOR_NAME, &bp.names[k]) || !bp.names[k]) return BPC_BAD_ACTOR;
        if (!name_field(a + ACTOR_FUSED, &bp.fused[k])) return BPC_BAD_ACTOR;
    }
    // Every glue record, the unused ones too: the game reads them by index, so a record naming part 200 of a 3-part
    // build would send it outside its own arrays. An unused record is all zero in the game's files (both indices 0);
    // 0xFF/0xFF is accepted as unused too, as the community tools write it.
    for (int k = 0; k < BPC_MAX_ACTORS; k++) {
        const uint8_t *b = blob + BOND_OFFSET + (size_t)k * BOND_BYTES;
        const uint8_t src = b[8], tgt = b[9];
        if ((src == 0 && tgt == 0) || (src == 0xFF && tgt == 0xFF)) continue;
        if (src >= n || tgt >= n) return BPC_BAD_BOND;
    }
    for (int i = 0; i < BBOX_FLOATS; i++)
        if (!isfinite(read_float(blob + BBOX_OFFSET + i * 4))) return BPC_BAD_ACTOR;
    bp.blob = blob;
    bp.actors = n;
    *out = bp;
    return BPC_OK;
}

const char *bpc_result_text(enum BpcResult result) {
    switch (result) {
    case BPC_OK: return "ok";
    case BPC_TOO_SHORT: return "shorter than a blueprint (6688 bytes)";
    case BPC_BAD_MAGIC: return "not an Autobuild blueprint (it does not start with CmbAct)";
    case BPC_BAD_VERSION: return "the blueprint version is not 2";
    case BPC_BAD_COUNT: return "the part count is not 1 to 21, or its two copies disagree";
    case BPC_BAD_ACTOR: return "a part name is empty or not printable, or a number is not finite";
    case BPC_BAD_BOND: return "a glue record joins a part the build does not have";
    case BPC_UNSUPPORTED: return ".totkab blueprints are not supported";
    }
    return "unknown result";
}
