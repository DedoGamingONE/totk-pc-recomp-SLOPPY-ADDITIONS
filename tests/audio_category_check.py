"""Check which volume a sound follows: names of files and bank entries, and buffers reused by streams and decoders."""
import argparse
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]
DRIVER = r'''
#include "audio_cat.h"
#include "platform/platform.h"
#include <stdio.h>
#include <string.h>

// Single-threaded fixture. No game memory, device, or configuration is needed.
void plat_mutex_lock(PlatMutex *m) {}
void plat_mutex_unlock(PlatMutex *m) {}
void plat_mutex_lock_shared(PlatMutex *m) {}
void plat_mutex_unlock_shared(PlatMutex *m) {}
unsigned cfg_version(void) { return 0; }
double cfg_double(const char *key) { return 100; }
int mem_guest_readable(uint64_t addr, uint64_t size) { return 0; }
void rt_log(const char *fmt, ...) {}

static int failures;
static void expect(uint64_t addr, int want) {
    int got = audio_cat_lookup(addr);
    if (got != want) {
        fprintf(stderr, "at %llu: expected %d, got %d\n", (unsigned long long)addr, want, got);
        failures++;
    }
}

static void expect_path(const char *path, int want) {
    int got = audio_cat_from_path(path);
    if (got != want) {
        fprintf(stderr, "%s: expected %d, got %d\n", path, want, got);
        failures++;
    }
}

// A bank of PCM entries. Each AMTA block is 0x28 bytes, `gap` bytes of markers and the name; the blocks lie back to
// back as in the game's banks, and the BWAVs follow. Checks the category each entry's samples get.
typedef struct { const char *name; uint32_t gap; int want; } BankEntry;
static void expect_bank(const BankEntry *e, uint32_t count, int bank_cat) {
    static uint8_t banks[4][16384];   // one per call: the ranges of an earlier bank stay in the tables
    static int used;
    uint8_t *b = banks[used++];
    uint32_t at = 0x10 + count * 12, wave = 8192;
    memcpy(b, "BARS", 4);
    memcpy(b + 0x0C, &count, 4);
    for (uint32_t k = 0; k < count; k++) {
        uint32_t w = wave + k * 256, rel = 4 + e[k].gap;
        memcpy(b + 0x10 + count * 4 + k * 8, &at, 4);
        memcpy(b + 0x10 + count * 4 + k * 8 + 4, &w, 4);
        memcpy(b + at, "AMTA", 4);
        memcpy(b + at + 0x24, &rel, 4);
        strcpy((char *)b + at + 0x24 + rel, e[k].name);
        at += 0x24 + rel + (uint32_t)strlen(e[k].name) + 1;
        memcpy(b + w, "BWAV", 4);
        b[w + 0x0E] = 1;   // one channel, codec 0 (PCM16)
    }
    audio_cat_scan_bars((uint64_t)(uintptr_t)b, sizeof banks[0], bank_cat);
    for (uint32_t k = 0; k < count; k++) expect((uint64_t)(uintptr_t)(b + wave + k * 256 + 0x60), e[k].want);
}

int main(void) {
    expect_path("Sound/Resource/Stream/BGM_Camp.bwav", AUDIO_CAT_MUSIC);
    expect_path("Sound/Resource/Cmn_BGM_Geoglyph.bars.zs", AUDIO_CAT_MUSIC);
    expect_path("Sound/Resource/Stream/Epilogue_Bgm.bwav", AUDIO_CAT_MUSIC);
    expect_path("Sound/Resource/Pack_DungeonBoss_Rito_1_VoiceAndBGM.bars.zs", AUDIO_CAT_VOICE);
    expect_path("Sound/Resource/Pack_DungeonBoss_Gerudo_2_BGMAndDemo.bars.zs", AUDIO_CAT_SFX);
    expect_path("Sound/Resource/Stream/NV_Test_Happy00.bwav", AUDIO_CAT_VOICE);
    expect_path("Sound/Resource/UI_Static.bars.zs", AUDIO_CAT_SFX);
    expect_path("Model/BGM_Camp.bfres", AUDIO_CAT_UNKNOWN);

    // An entry goes by its own name: not by the music or voice after it, and also when the name comes late.
    static const BankEntry effects[] = {
        {"Sys_HeartRecovery_00", 16, AUDIO_CAT_SFX}, {"BGM_Boss_Main", 1200, AUDIO_CAT_MUSIC},
        {"Boss_Step_00", 16, AUDIO_CAT_SFX},         {"Boss_Vo_Attack00", 16, AUDIO_CAT_VOICE},
        {"Boss_Land_00", 16, AUDIO_CAT_SFX},         {"Demo_Bgm", 16, AUDIO_CAT_MUSIC},
    };
    expect_bank(effects, 6, AUDIO_CAT_SFX);
    // A voice bank keeps the entries whose names say nothing, but not its music.
    static const BankEntry voices[] = {
        {"Boss_Attack00", 16, AUDIO_CAT_VOICE}, {"BGM_Boss_01", 700, AUDIO_CAT_MUSIC}, {"Boss_Attack01", 16, AUDIO_CAT_VOICE},
    };
    expect_bank(voices, 3, AUDIO_CAT_VOICE);

    // An exact refill covers an earlier subrange. A later partial refill takes only its own bytes.
    audio_cat_tag_range(1000, 400, AUDIO_CAT_SFX);
    audio_cat_tag_range(1100, 100, AUDIO_CAT_VOICE);
    audio_cat_tag_range(1000, 400, AUDIO_CAT_MUSIC);
    expect(1100, AUDIO_CAT_MUSIC);
    audio_cat_tag_range(1100, 100, AUDIO_CAT_VOICE);
    expect(1099, AUDIO_CAT_MUSIC);
    expect(1100, AUDIO_CAT_VOICE);
    expect(1199, AUDIO_CAT_VOICE);
    expect(1200, AUDIO_CAT_MUSIC);
    expect(1400, AUDIO_CAT_UNKNOWN);

    // Alternating decoders overwrite part of a PCM buffer. Its untouched neighbours keep their category.
    audio_cat_tag_range(2000, 32, AUDIO_CAT_MUSIC);
    audio_cat_tag_range(3000, 32, AUDIO_CAT_SFX);
    audio_cat_on_opus_decode(1, 2000, 100000, 200);
    audio_cat_on_opus_decode(2, 3000, 100050, 100);
    audio_cat_on_opus_decode(1, 2000, 100075, 25);
    expect(100074, AUDIO_CAT_SFX);
    expect(100075, AUDIO_CAT_MUSIC);
    expect(100099, AUDIO_CAT_MUSIC);
    expect(100100, AUDIO_CAT_SFX);
    expect(100150, AUDIO_CAT_MUSIC);

    // Nearby output packets must not classify bytes in the gap between them.
    audio_cat_on_opus_decode(1, 2000, 300000, 100);
    audio_cat_on_opus_decode(1, 2000, 300200, 100);
    expect(300150, AUDIO_CAT_UNKNOWN);
    expect(300200, AUDIO_CAT_MUSIC);
    return failures != 0;
}
'''


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--cc', default='clang')
    args = parser.parse_args()
    with tempfile.TemporaryDirectory() as tmp:
        driver = Path(tmp) / 'driver.c'
        exe = Path(tmp) / 'check.exe'
        driver.write_text(DRIVER, encoding='utf-8')
        subprocess.run([args.cc, '-std=gnu11', '-I', ROOT / 'runtime', ROOT / 'runtime/audio_cat.c',
                        driver, '-o', exe], check=True)
        subprocess.run([exe], check=True)


if __name__ == '__main__':
    main()
