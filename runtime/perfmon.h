// Performance telemetry and frame-time statistics for the in-game overlay (runtime/perfmon.c).
// Unavailable hardware metrics are reported as negative values.
#pragma once
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define PERF_HISTORY 120   // Number of recent frame intervals retained for the frame-time plot.

typedef struct {
    // Frame pacing over the last second (presents) and 1% / 0.1% lows over the last 10 seconds (-1 until enough samples).
    float fps, frame_ms_avg, frame_ms_max;
    float low1_fps, low01_fps;
    float frame_ms[PERF_HISTORY];   // Oldest sample first.
    // CPU utilization (total system and current process, % of all logical cores) and temperature.
    char cpu_name[64];
    float cpu_total_pct, cpu_game_pct, cpu_temp_c;
    // System and process memory usage (MiB).
    float ram_used_mb, ram_total_mb, ram_game_mb;
    // GPU utilization, dedicated memory (MiB), and vendor driver telemetry (temperature, power, graphics clock).
    char gpu_name[96];
    float gpu_pct, gpu_temp_c, gpu_power_w, gpu_clock_mhz, vram_used_mb, vram_total_mb;
    // Per-frame render-thread averages over the last 500 ms: replay, GPU busy time (-1 without timestamps), waits, uploads.
    float replay_ms, gpu_ms, pipe_wait_ms, xlate_ms, tex_ms, tex_uploads;
} PerfStats;

// Overlay mode: 0 = off, 1 = fps, 2 = full. Mode 2 runs the background hardware telemetry thread (2 Hz) and enables
// render wait counters and GPU timestamps; mode 0 clears accumulated frame history.
void perfmon_mode(int mode);

// Identify the active Vulkan physical device (name, optional 8-byte LUID, PCI bus or -1, device-local VRAM in MiB).
void perfmon_set_gpu(const char *name, const uint8_t *luid, int pci_bus, float vram_total_mb);

// Record a presented frame (called on the render thread while the overlay is active).
void perfmon_frame(uint64_t now_ns, uint64_t interval_ns, const uint64_t *wait_ns, uint64_t replay_ns,
                   int64_t tex_uploads);

// Copy the latest frame summary and hardware telemetry snapshot for overlay rendering.
void perfmon_snapshot(PerfStats *out);

#ifdef __cplusplus
}
#endif
