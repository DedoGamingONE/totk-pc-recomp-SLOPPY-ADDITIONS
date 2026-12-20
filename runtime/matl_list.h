// Optional UTF-8 glossy.txt beside totk.ini. Each line is a texture name (without .txtg) or a 16-digit hex id,
// a material kind from vk_matlayer.h and gloss 0..31 (matte 1, satin 12, polished 24, mirror 31). # starts a comment.
#pragma once
#include <stdint.h>

// Read material-maps/*.marks in every folder of mod-patches/ and beside totk.ini (each line a 16-digit hex id, a kind
// and gloss 0..31), then glossy.txt beside totk.ini. Call add once per id, in file order; the last line for an id wins,
// including "keep 0" in glossy.txt to clear a patch mark. Only names in glossy.txt need matl-index.tsv.
void matl_list_load(void (*add)(uint64_t id, uint8_t mark));

// Every material-maps/<name>.tga beside totk.ini: add_map(id, path) once per file whose name is a texture name in
// matl-index.tsv or a 16-digit hex id. Then the map lists, material-maps/*.maps beside totk.ini and in every folder of
// mod-patches/ (the setup writes one with the ZGW patch): each line a 16-digit hex id and a .tga in the list's
// folder, so one map serves several textures (ZGW's skin tones share one layout). A list in a patch that is off does
// no harm: the ids are those of the patch's own textures, which are then not loaded. path is the file's full path,
// valid during the call; the same path can come several times.
void matl_list_maps(void (*add_map)(uint64_t id, const char *path));
