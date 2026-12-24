// Low-memory guard for the extra texture heap (heap_guard.c).
#pragma once
#include <stdint.h>

// The texture heap growth, in KiB, this PC can spare out of want_kib. need_kib of it (packs and mod patches) is never
// cut; *low is 1 when even that does not fit. share_pct is what a mod adds to the growth (ZGW: 13). The system is read
// once per start.
uint64_t heap_guard_tex_kib(uint64_t want_kib, uint64_t need_kib, unsigned share_pct, int *low);
// The rule alone: room and ram in bytes, UINT64_MAX when unknown.
uint64_t heap_guard_fit(uint64_t want_kib, uint64_t need_kib, unsigned share_pct, uint64_t room, uint64_t ram, int *low);
