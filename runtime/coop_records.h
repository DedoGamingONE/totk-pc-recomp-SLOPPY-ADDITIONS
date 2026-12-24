// The records of what the map placed in the areas loaded here, found by their place's hash (coop_records.c). Game thread.
#pragma once
#include "coop_body.h"
void coop_records_tick(void);                    // every frame
uint64_t coop_record(uint64_t place);            // 0: none is loaded, or it is not found yet (coop_records_ready)
int coop_records_ready(void);                    // every area loaded now has been looked through (asking starts it; give it a second)
uint64_t coop_record_actor(uint64_t record);     // the thing's actor, 0 while it is only scenery
int coop_record_place_at(uint64_t record, const CoopSpot *s);   // the scenery stands there from its next drawing on; 0: it is being made
int coop_record_get(uint64_t record, float raw[12]);            // where the record says it is, to put back
void coop_record_put(uint64_t record, const float raw[12]);
int coop_record_wake(Cpu *c, uint64_t record);   // the game makes its actor, some frames later
