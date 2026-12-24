// ZGW's colours of what this game's Link wears, for the other players (coop_zgw.c).
#pragma once
#include <stddef.h>
#include <stdint.h>

enum { ZGW_KINDS = 5 };   // skin, hair, eye, nail, pubes
typedef struct { uint32_t piece, own[ZGW_KINDS], value[ZGW_KINDS]; } ZgwFamily;   // hashes of a piece's name and of its flags, 0 none

// worn: head, upper, lower as the bag names them, "" for bare. out: head skin hair eye, upper skin hair nail, lower skin hair nail
// pubes. 0 when there is no ZGW or a value makes no sense. Any thread; the first call starts reading ZGW's list in the background.
int coop_zgw_look(const char worn[3][48], uint8_t out[10]);
// From GameDataList, unpacked: every piece, sorted by its hash. malloc'd; the count, 0 and NULL without ZGW.
size_t coop_zgw_families(const uint8_t *file, size_t n, ZgwFamily **out);
