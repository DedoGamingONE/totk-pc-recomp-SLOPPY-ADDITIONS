// The game's saved state (GameData) while it runs, 1.4.3: every flag is found by the hash of its name and read or
// written in place. game_flags.c explains the tables. All functions may be called from any thread; they return 1 when
// the value was there and 0 (nothing changed) before a save runs, on another game version, or for an unknown name.
#ifndef GAME_FLAGS_H
#define GAME_FLAGS_H
#include <stdint.h>

uint32_t game_flag_hash(const char *name);   // how the game hashes a flag's name and an enum value's name

// One value. An enum's value is the hash of the value's name.
int game_flag_get(uint32_t hash);   // a bool: 0 or 1, -1 when it can't be read
int game_int_get(uint32_t hash, int32_t *value);
int game_float_get(uint32_t hash, float *value);
int game_vec3_get(uint32_t hash, float out[3]);
int game_str64_get(uint32_t hash, char out[64]);
int game_flag_set(uint32_t hash, int value);          // the running value only: a save keeps the older one
int game_enum_set(uint32_t hash, uint32_t value);     // the same
int game_int_set(uint32_t hash, int32_t value);       // this and the ones below: the running value and the one a save keeps
int game_vec3_set(uint32_t hash, const float value[3]);
int game_str64_set(uint32_t hash, const char *text);

// Element i of an array (the pouch: names and counts by slot); 0 also past its end.
int game_int_array_get(uint32_t hash, int i, int32_t *value);
int game_int_array_set(uint32_t hash, int i, int32_t value);
int game_str_array_get(uint32_t hash, int i, char out[64]);
int game_str_array_set(uint32_t hash, int i, const char *text);

// Where the elements of an enum, 2D point or 3D point array are: running and saved, how many, bytes each (4, 8, 12).
int game_array_elems(uint32_t hash, uint64_t *live, uint64_t *saved, uint32_t *count, int *size);

// For shared progress, which follows thousands of flags: the address of a value, by type ('B' bool, 'E' enum, 'I' int,
// 'A' an int array's first element), a write there with the copy a save keeps ('A': that copy has its own address), and
// the bool, enum and int tables to copy whole.
uint64_t game_flag_value_at(uint32_t hash, char type);
uint64_t game_flag_copy_at(uint32_t hash, char type);
int game_flag_write_at(uint64_t at, char type, int32_t value);
int game_flag_tables(uint64_t base[3], uint64_t size[3]);

void game_flags_test(void);   // the test switch TOTK_FLAGS
#endif
