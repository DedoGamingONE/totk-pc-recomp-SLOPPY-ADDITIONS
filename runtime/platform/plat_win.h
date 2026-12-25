// Shared by the platform layer's Windows files only (*_win.c).
#pragma once
#include <windows.h>

#include "platform.h"

// Per-thread handles, made on first use, that a thread of ours gives back when it ends (plat_thread_win.c).
void plat_win_time_thread_end(void);
void plat_win_file_thread_end(void);
// Keeps enough of the calling thread's or fiber's stack back for the crash report of a stack overflow (plat_fault_win.c).
void plat_win_stack_guarantee(void);

static inline uint64_t plat_win_u64(FILETIME t) { return (uint64_t)t.dwHighDateTime << 32 | t.dwLowDateTime; }
static inline int64_t plat_win_unix_seconds(FILETIME t) { return (int64_t)(plat_win_u64(t) / 10000000u) - 11644473600; }
