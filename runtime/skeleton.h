// Bone positions of a live actor's model (runtime/skeleton.c).
//
// Walks actor + 0x228 (component array) -> [+8] model component -> [+0x28] model -> ModelUnit list -> skeleton
// (ModelUnit +0x170 on 1.2.1, +0x110 on 1.4.3) -> ResSkeleton bone-name dictionary and the 64-byte bone matrices
// ([skel + 0x20]); the same walk runtime/first_person.c and runtime/garments.c use for the player.
#pragma once
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// Translation of each named bone of the actor's first model unit that has all of them, in the model's world space.
// names: up to SKEL_MAX_BONES bone names (exact, case-sensitive). out[i] is written only when found[i] is 1.
// Returns how many of the names were found (0: no skeleton readable). Bone indices are cached per skeleton dictionary
// and name list in the caller's cache, so a steady actor costs one dictionary check and n matrix reads per call.
#define SKEL_MAX_BONES 16
typedef struct {
    uint64_t dict;
    uint32_t count;
    const char *const *names;
    int n;
    int32_t idx[SKEL_MAX_BONES];
} SkelCache;
int skel_bones(uint64_t actor, const char *const *names, int n, SkelCache *cache, float out[][3], int *found);

#ifdef __cplusplus
}
#endif
