// Clean-room performance telemetry and frame-time statistics for the in-game overlay (runtime/perfmon.h).
//
// Collects per-present frame intervals into a circular buffer for 1-second FPS/frame-time averages and a 10-second
// bucketed histogram for 1% / 0.1% lows, averages render-thread wait counters every 500 ms, and runs a 2 Hz background
// hardware polling thread (OS counters via platform.h plus dynamic NVML/ADL sensor reads) only while full mode is on.
//
// The Windows AMD Display Library (ADL) ABI declarations (AdapterInfo, ADLSingleSensorData, ADLPMLogDataOutput,
// ADL_PMLOG_* sensor IDs, and ADL2_* signatures) follow AMD's display-library headers
// (https://github.com/GPUOpen-LibrariesAndSDKs/display-library @ 84c881cb2136f04287eb3af12de00a9e2867aa9e, MIT,
// Copyright (c) 2016 - 2022 Advanced Micro Devices, Inc.).
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "host.h"
#include "perfmon.h"
#include "platform/platform.h"
#include "sysinfo.h"

enum {
    HIST_BUCKETS      = 1024,          // 0.25 ms per bucket (0..256 ms)
    HIST_SECONDS      = 10,
    BUCKET_NS         = 250000ull,
    ONE_SEC_NS        = 1000000000ull,
    HALF_SEC_NS       = 500000000ull,
    LOW_MIN_SAMPLES   = 100,
};

typedef struct {
    float ms[PERF_HISTORY];
    uint64_t stamp_ns[PERF_HISTORY];
    int count;
    int head;
} FrameRing;

typedef struct {
    uint16_t buckets[HIST_SECONDS][HIST_BUCKETS];
    int active_slice;
    uint64_t slice_start_ns;
} LowHistogram;

typedef struct {
    uint64_t start_ns;
    uint64_t frame_count;
    uint64_t gpu_busy_base;
    double replay_ms_sum;
    double pipe_ms_sum;
    double xlate_ms_sum;
    double tex_ms_sum;
    int64_t uploads_base;
    int64_t uploads_last;
} CounterWindow;

typedef struct {
    char name[96];
    uint8_t luid[8];
    int has_luid;
    int pci_bus;
    float vram_total_mb;
} GpuIdentity;

static PlatMutex g_mu = PLAT_MUTEX_INIT;
static PlatCond g_cv = PLAT_COND_INIT;
static PerfStats g_snapshot;
static FrameRing g_frames;
static LowHistogram g_lows;
static CounterWindow g_counters;
static GpuIdentity g_gpu = {.pci_bus = -1, .vram_total_mb = -1.0f};
static int g_poll_wanted;
static int g_poll_running;

// ---- Frame ring, percentile histogram, and 500 ms counter window (all called with g_mu held) ----

static void reset_machine_metrics(PerfStats *st) {
    st->cpu_total_pct = -1.0f;
    st->cpu_game_pct = -1.0f;
    st->cpu_temp_c = -1.0f;
    st->ram_used_mb = -1.0f;
    st->ram_total_mb = -1.0f;
    st->ram_game_mb = -1.0f;
    st->gpu_pct = -1.0f;
    st->gpu_temp_c = -1.0f;
    st->gpu_power_w = -1.0f;
    st->gpu_clock_mhz = -1.0f;
    st->vram_used_mb = -1.0f;
    st->vram_total_mb = -1.0f;
}

static void publish_machine_metrics(PerfStats *dst, const PerfStats *src) {
    memcpy(dst->cpu_name, src->cpu_name, sizeof dst->cpu_name);
    memcpy(dst->gpu_name, src->gpu_name, sizeof dst->gpu_name);
    dst->cpu_total_pct = src->cpu_total_pct;
    dst->cpu_game_pct = src->cpu_game_pct;
    dst->cpu_temp_c = src->cpu_temp_c;
    dst->ram_used_mb = src->ram_used_mb;
    dst->ram_total_mb = src->ram_total_mb;
    dst->ram_game_mb = src->ram_game_mb;
    dst->gpu_pct = src->gpu_pct;
    dst->gpu_temp_c = src->gpu_temp_c;
    dst->gpu_power_w = src->gpu_power_w;
    dst->gpu_clock_mhz = src->gpu_clock_mhz;
    dst->vram_used_mb = src->vram_used_mb;
    dst->vram_total_mb = src->vram_total_mb;
}

static void ring_push(uint64_t now_ns, uint64_t delta_ns) {
    g_frames.ms[g_frames.head] = (float)((double)delta_ns * 1e-6);
    g_frames.stamp_ns[g_frames.head] = now_ns;
    g_frames.head = (g_frames.head + 1) % PERF_HISTORY;
    if (g_frames.count < PERF_HISTORY) g_frames.count++;
}

static void histogram_push(uint64_t now_ns, uint64_t delta_ns) {
    if (now_ns - g_lows.slice_start_ns >= ONE_SEC_NS) {
        g_lows.active_slice = (g_lows.active_slice + 1) % HIST_SECONDS;
        memset(g_lows.buckets[g_lows.active_slice], 0, sizeof g_lows.buckets[0]);
        g_lows.slice_start_ns = now_ns;
    }
    uint64_t idx = delta_ns / BUCKET_NS;
    if (idx >= HIST_BUCKETS) idx = HIST_BUCKETS - 1;
    uint16_t *slot = &g_lows.buckets[g_lows.active_slice][idx];
    if (*slot < 65535u) (*slot)++;
}

static void summarize_recent_frames(PerfStats *dst, uint64_t now_ns) {
    double total_ms = 0.0;
    float worst_ms = 0.0f;
    int recent = 0;
    for (int age = 0; age < g_frames.count; age++) {
        int idx = (g_frames.head - 1 - age + PERF_HISTORY) % PERF_HISTORY;
        if (now_ns - g_frames.stamp_ns[idx] > ONE_SEC_NS) break;
        float dt = g_frames.ms[idx];
        total_ms += dt;
        if (dt > worst_ms) worst_ms = dt;
        recent++;
    }
    dst->fps = (recent > 0 && total_ms > 0.0) ? (float)((double)recent * 1000.0 / total_ms) : 0.0f;
    dst->frame_ms_avg = recent > 0 ? (float)(total_ms / (double)recent) : 0.0f;
    dst->frame_ms_max = worst_ms;

    // Emit oldest-to-newest frame intervals; unused leading entries are 0.
    int pad = PERF_HISTORY - g_frames.count;
    for (int i = 0; i < pad; i++) dst->frame_ms[i] = 0.0f;
    int oldest = (g_frames.head - g_frames.count + PERF_HISTORY) % PERF_HISTORY;
    for (int i = 0; i < g_frames.count; i++) dst->frame_ms[pad + i] = g_frames.ms[(oldest + i) % PERF_HISTORY];
}

static void summarize_lows(PerfStats *dst) {
    uint32_t total = 0;
    for (int s = 0; s < HIST_SECONDS; s++)
        for (int b = 0; b < HIST_BUCKETS; b++) total += g_lows.buckets[s][b];
    dst->low1_fps = -1.0f;
    dst->low01_fps = -1.0f;
    if (total < LOW_MIN_SAMPLES) return;

    uint32_t target_1pct = (total + 99u) / 100u;
    uint32_t target_01pct = (total + 999u) / 1000u;
    uint32_t seen = 0;
    for (int b = HIST_BUCKETS - 1; b >= 0; b--) {
        for (int s = 0; s < HIST_SECONDS; s++) seen += g_lows.buckets[s][b];
        float fps = 1000.0f / ((float)(b + 1) * 0.25f);
        if (dst->low01_fps < 0.0f && seen >= target_01pct) dst->low01_fps = fps;
        if (seen >= target_1pct) {
            dst->low1_fps = fps;
            break;
        }
    }
}

static void summarize_counters_if_due(uint64_t now_ns) {
    if (now_ns - g_counters.start_ns < HALF_SEC_NS) return;
    summarize_lows(&g_snapshot);
    uint64_t gpu_busy = perf_gpu_busy_total();
    if (g_counters.start_ns != 0 && g_counters.frame_count > 0) {
        double inv_n = 1.0 / (double)g_counters.frame_count;
        g_snapshot.replay_ms = (float)(g_counters.replay_ms_sum * inv_n);
        g_snapshot.pipe_wait_ms = (float)(g_counters.pipe_ms_sum * inv_n);
        g_snapshot.xlate_ms = (float)(g_counters.xlate_ms_sum * inv_n);
        g_snapshot.tex_ms = (float)(g_counters.tex_ms_sum * inv_n);
        g_snapshot.tex_uploads = (float)((double)(g_counters.uploads_last - g_counters.uploads_base) * inv_n);
        g_snapshot.gpu_ms = gpu_busy > g_counters.gpu_busy_base
                                ? (float)((double)(gpu_busy - g_counters.gpu_busy_base) * 1e-6 * inv_n)
                                : -1.0f;
    }
    g_counters.start_ns = now_ns;
    g_counters.frame_count = 0;
    g_counters.gpu_busy_base = gpu_busy;
    g_counters.replay_ms_sum = 0.0;
    g_counters.pipe_ms_sum = 0.0;
    g_counters.xlate_ms_sum = 0.0;
    g_counters.tex_ms_sum = 0.0;
    g_counters.uploads_base = g_counters.uploads_last;
}

// ---- Dynamic NVIDIA NVML sensor backend ----

typedef struct {
    unsigned gpu_pct;
    unsigned mem_pct;
} NvmlUtilization;

typedef struct {
    unsigned long long total_bytes;
    unsigned long long free_bytes;
    unsigned long long used_bytes;
} NvmlMemory;

static struct {
    int probed;
    int active;
    void *device;
    int (*get_util)(void *, NvmlUtilization *);
    int (*get_temp)(void *, int, unsigned *);
    int (*get_mem)(void *, NvmlMemory *);
    int (*get_power)(void *, unsigned *);
    int (*get_clock)(void *, int, unsigned *);
} g_nvml;

static void nvml_probe(const char *gpu_name) {
    g_nvml.probed = 1;
#ifdef _WIN32
    static const char *const libs[] = {"nvml.dll", "C:\\Program Files\\NVIDIA Corporation\\NVSMI\\nvml.dll"};
#else
    static const char *const libs[] = {"libnvidia-ml.so.1"};
#endif
    void *mod = NULL;
    for (size_t i = 0; !mod && i < sizeof libs / sizeof libs[0]; i++) mod = plat_lib_open(libs[i]);
    if (!mod) return;

    int (*fn_init)(void) = (int (*)(void))plat_lib_sym(mod, "nvmlInit_v2");
    int (*fn_count)(unsigned *) = (int (*)(unsigned *))plat_lib_sym(mod, "nvmlDeviceGetCount_v2");
    int (*fn_by_index)(unsigned, void **) = (int (*)(unsigned, void **))plat_lib_sym(mod, "nvmlDeviceGetHandleByIndex_v2");
    int (*fn_name)(void *, char *, unsigned) = (int (*)(void *, char *, unsigned))plat_lib_sym(mod, "nvmlDeviceGetName");
    g_nvml.get_util = (int (*)(void *, NvmlUtilization *))plat_lib_sym(mod, "nvmlDeviceGetUtilizationRates");
    g_nvml.get_temp = (int (*)(void *, int, unsigned *))plat_lib_sym(mod, "nvmlDeviceGetTemperature");
    g_nvml.get_mem = (int (*)(void *, NvmlMemory *))plat_lib_sym(mod, "nvmlDeviceGetMemoryInfo");
    g_nvml.get_power = (int (*)(void *, unsigned *))plat_lib_sym(mod, "nvmlDeviceGetPowerUsage");
    g_nvml.get_clock = (int (*)(void *, int, unsigned *))plat_lib_sym(mod, "nvmlDeviceGetClockInfo");

    if (!fn_init || !fn_count || !fn_by_index || fn_init() != 0) return;
    unsigned dev_count = 0;
    if (fn_count(&dev_count) != 0 || dev_count == 0) return;

    for (unsigned i = 0; i < dev_count && !g_nvml.device; i++) {
        void *handle = NULL;
        char candidate[96] = "";
        if (fn_by_index(i, &handle) != 0 || !fn_name || fn_name(handle, candidate, sizeof candidate) != 0 || !candidate[0])
            continue;
        if (gpu_name[0] && (strstr(gpu_name, candidate) || strstr(candidate, gpu_name))) g_nvml.device = handle;
    }
    g_nvml.active = g_nvml.device != NULL;
    rt_log("perfmon: NVML %s", g_nvml.active ? "matched rendering GPU" : "no device matched rendering GPU");
}

static void nvml_poll(PerfStats *st) {
    if (!g_nvml.active) return;
    NvmlUtilization util;
    NvmlMemory mem;
    unsigned raw = 0;
    if (st->gpu_pct < 0.0f && g_nvml.get_util && g_nvml.get_util(g_nvml.device, &util) == 0)
        st->gpu_pct = (float)util.gpu_pct;
    if (g_nvml.get_mem && g_nvml.get_mem(g_nvml.device, &mem) == 0) {
        if (st->vram_used_mb < 0.0f) st->vram_used_mb = (float)(mem.used_bytes >> 20);
        st->vram_total_mb = (float)(mem.total_bytes >> 20);
    }
    if (g_nvml.get_temp && g_nvml.get_temp(g_nvml.device, 0, &raw) == 0) st->gpu_temp_c = (float)raw;
    if (g_nvml.get_power && g_nvml.get_power(g_nvml.device, &raw) == 0) st->gpu_power_w = (float)raw * 0.001f;
    if (g_nvml.get_clock && g_nvml.get_clock(g_nvml.device, 0, &raw) == 0) st->gpu_clock_mhz = (float)raw;
}

// ---- Dynamic AMD ADL PM-log sensor backend (Windows) ----

#ifdef _WIN32
#define ADL_MAX_PATH 256
#define ADL_PMLOG_MAX_SENSORS 256
enum {
    ADL_PMLOG_CLK_GFXCLK = 1,
    ADL_PMLOG_TEMPERATURE_EDGE = 8,
    ADL_PMLOG_INFO_ACTIVITY_GFX = 19,
    ADL_PMLOG_ASIC_POWER = 23,
    ADL_PMLOG_TEMPERATURE_HOTSPOT = 27,
    ADL_PMLOG_BOARD_POWER = 73,
};
typedef struct {
    int iSize, iAdapterIndex;
    char strUDID[ADL_MAX_PATH];
    int iBusNumber, iDeviceNumber, iFunctionNumber, iVendorID;
    char strAdapterName[ADL_MAX_PATH], strDisplayName[ADL_MAX_PATH];
    int iPresent, iExist;
    char strDriverPath[ADL_MAX_PATH], strDriverPathExt[ADL_MAX_PATH], strPNPString[ADL_MAX_PATH];
    int iOSDisplayIndex;
} AdlAdapterInfo;
typedef struct { int supported, value; } AdlSensor;
typedef struct { int size; AdlSensor sensors[ADL_PMLOG_MAX_SENSORS]; } AdlPmLog;
typedef void *(__stdcall *AdlAllocFn)(int);

static struct {
    int probed;
    int active;
    int adapter_idx;
    void *context;
    int (*query_pmlog)(void *, int, AdlPmLog *);
    AdlPmLog buf;
} g_adl;

static void *__stdcall adl_malloc_cb(int bytes) { return malloc((size_t)bytes); }

static void adl_probe(const char *gpu_name, int pci_bus) {
    g_adl.probed = 1;
    void *mod = plat_lib_open("atiadlxx.dll");
    if (!mod) return;
    int (*fn_create)(AdlAllocFn, int, void **) =
        (int (*)(AdlAllocFn, int, void **))plat_lib_sym(mod, "ADL2_Main_Control_Create");
    int (*fn_count)(void *, int *) = (int (*)(void *, int *))plat_lib_sym(mod, "ADL2_Adapter_NumberOfAdapters_Get");
    int (*fn_info)(void *, AdlAdapterInfo *, int) =
        (int (*)(void *, AdlAdapterInfo *, int))plat_lib_sym(mod, "ADL2_Adapter_AdapterInfo_Get");
    g_adl.query_pmlog = (int (*)(void *, int, AdlPmLog *))plat_lib_sym(mod, "ADL2_New_QueryPMLogData_Get");

    int count = 0;
    if (!fn_create || !fn_count || !fn_info || !g_adl.query_pmlog || fn_create(adl_malloc_cb, 1, &g_adl.context) != 0 ||
        fn_count(g_adl.context, &count) != 0 || count <= 0 || count > 256)
        return;

    AdlAdapterInfo *list = (AdlAdapterInfo *)calloc((size_t)count, sizeof *list);
    if (list) {
        for (int i = 0; i < count; i++) list[i].iSize = (int)sizeof *list;
        if (fn_info(g_adl.context, list, count * (int)sizeof *list) == 0) {
            for (int i = 0; i < count && !g_adl.active; i++) {
                if (list[i].iVendorID != 1002) continue;
                const char *cand = list[i].strAdapterName;
                if (pci_bus >= 0) {
                    if (list[i].iBusNumber != pci_bus) continue;
                } else if (!gpu_name[0] || !cand[0] || !(strstr(gpu_name, cand) || strstr(cand, gpu_name))) {
                    continue;
                }
                memset(&g_adl.buf, 0, sizeof g_adl.buf);
                g_adl.buf.size = (int)sizeof g_adl.buf;
                if (g_adl.query_pmlog(g_adl.context, list[i].iAdapterIndex, &g_adl.buf) != 0) continue;
                g_adl.adapter_idx = list[i].iAdapterIndex;
                g_adl.active = 1;
            }
        }
        free(list);
    }
    rt_log("perfmon: ADL %s", g_adl.active ? "matched rendering GPU" : "no PM log matched rendering GPU");
}

static void adl_poll(PerfStats *st) {
    if (!g_adl.active) return;
    memset(&g_adl.buf, 0, sizeof g_adl.buf);
    g_adl.buf.size = (int)sizeof g_adl.buf;
    if (g_adl.query_pmlog(g_adl.context, g_adl.adapter_idx, &g_adl.buf) != 0) return;
    const AdlSensor *v = g_adl.buf.sensors;
    if (st->gpu_pct < 0.0f && v[ADL_PMLOG_INFO_ACTIVITY_GFX].supported)
        st->gpu_pct = (float)v[ADL_PMLOG_INFO_ACTIVITY_GFX].value;
    if (v[ADL_PMLOG_TEMPERATURE_EDGE].supported) st->gpu_temp_c = (float)v[ADL_PMLOG_TEMPERATURE_EDGE].value;
    else if (v[ADL_PMLOG_TEMPERATURE_HOTSPOT].supported) st->gpu_temp_c = (float)v[ADL_PMLOG_TEMPERATURE_HOTSPOT].value;
    if (v[ADL_PMLOG_BOARD_POWER].supported) st->gpu_power_w = (float)v[ADL_PMLOG_BOARD_POWER].value;
    else if (v[ADL_PMLOG_ASIC_POWER].supported) st->gpu_power_w = (float)v[ADL_PMLOG_ASIC_POWER].value;
    if (v[ADL_PMLOG_CLK_GFXCLK].supported) st->gpu_clock_mhz = (float)v[ADL_PMLOG_CLK_GFXCLK].value;
}
#else
static struct { int probed; } g_adl;
static void adl_probe(const char *gpu_name, int pci_bus) { (void)gpu_name; (void)pci_bus; g_adl.probed = 1; }
static void adl_poll(PerfStats *st) { (void)st; }
#endif

// ---- Background hardware telemetry thread ----

static void hardware_poll_thread(void *arg) {
    (void)arg;
    PerfStats sample;
    memset(&sample, 0, sizeof sample);

    plat_mutex_lock(&g_mu);
    GpuIdentity id = g_gpu;
    plat_mutex_unlock(&g_mu);

    snprintf(sample.gpu_name, sizeof sample.gpu_name, "%s", id.name);
    sysinfo_cpu_name(sample.cpu_name, sizeof sample.cpu_name);
    if (!g_nvml.probed) nvml_probe(sample.gpu_name);
    if (!g_nvml.active && !g_adl.probed) adl_probe(sample.gpu_name, id.pci_bus);

    PlatLoad *os_load = plat_load_open(id.has_luid ? id.luid : NULL, id.pci_bus);
    plat_mutex_lock(&g_mu);
    while (g_poll_wanted) {
        plat_mutex_unlock(&g_mu);
        reset_machine_metrics(&sample);
        plat_cpu_load(os_load, &sample.cpu_total_pct, &sample.cpu_game_pct, &sample.cpu_temp_c);
        plat_mem_info(&sample.ram_used_mb, &sample.ram_total_mb, &sample.ram_game_mb);
        plat_gpu_load(os_load, &sample.gpu_pct, &sample.vram_used_mb);
        sample.vram_total_mb = id.vram_total_mb;
        nvml_poll(&sample);
        adl_poll(&sample);

        plat_mutex_lock(&g_mu);
        publish_machine_metrics(&g_snapshot, &sample);
        if (g_poll_wanted) plat_cond_wait_ns(&g_cv, &g_mu, HALF_SEC_NS);
    }
    g_poll_running = 0;
    plat_mutex_unlock(&g_mu);
    plat_load_close(os_load);
}

// ---- Public API ----

void perfmon_set_gpu(const char *name, const uint8_t *luid, int pci_bus, float vram_total_mb) {
    plat_mutex_lock(&g_mu);
    snprintf(g_gpu.name, sizeof g_gpu.name, "%s", name ? name : "");
    g_gpu.has_luid = luid != NULL;
    if (luid) memcpy(g_gpu.luid, luid, sizeof g_gpu.luid);
    g_gpu.pci_bus = pci_bus;
    g_gpu.vram_total_mb = vram_total_mb > 0.0f ? vram_total_mb : -1.0f;
    plat_mutex_unlock(&g_mu);
}

void perfmon_frame(uint64_t now_ns, uint64_t interval_ns, const uint64_t *wait_ns, uint64_t replay_ns,
                   int64_t tex_uploads) {
    plat_mutex_lock(&g_mu);
    if (interval_ns > 0) {
        ring_push(now_ns, interval_ns);
        histogram_push(now_ns, interval_ns);
    }
    g_counters.frame_count++;
    g_counters.replay_ms_sum += (double)replay_ns * 1e-6;
    g_counters.pipe_ms_sum += (double)wait_ns[PERF_PIPE] * 1e-6;
    g_counters.xlate_ms_sum += (double)wait_ns[PERF_XLATE] * 1e-6;
    g_counters.tex_ms_sum += (double)wait_ns[PERF_TEX] * 1e-6;
    g_counters.uploads_last = tex_uploads;
    plat_mutex_unlock(&g_mu);
}

void perfmon_mode(int mode) {
    perf_set_overlay(mode);
    plat_mutex_lock(&g_mu);
    if (mode == 2) {
        g_poll_wanted = 1;
        if (!g_poll_running) {
            reset_machine_metrics(&g_snapshot);
            PlatThread *thr = plat_thread_new(hardware_poll_thread, NULL, "perfmon");
            g_poll_running = thr != NULL;
            if (thr) plat_thread_detach(thr);
            else rt_log("perfmon: failed to start hardware telemetry thread");
        }
    } else {
        g_poll_wanted = 0;
        plat_cond_signal(&g_cv);
    }
    if (mode == 0) {
        memset(&g_frames, 0, sizeof g_frames);
        memset(&g_lows, 0, sizeof g_lows);
        memset(&g_counters, 0, sizeof g_counters);
    }
    plat_mutex_unlock(&g_mu);
}

void perfmon_snapshot(PerfStats *out) {
    uint64_t now_ns = plat_now_ns();
    plat_mutex_lock(&g_mu);
    summarize_recent_frames(&g_snapshot, now_ns);
    summarize_counters_if_due(now_ns);
    *out = g_snapshot;
    plat_mutex_unlock(&g_mu);
}
