"""Check the Autobuild share code, .txt and .cai readers and the history rules (runtime/autobuild_code.c, blueprint_cai.c,
blueprint_inflate.c).

python tests/autobuild_code_check.py [--cc clang] [--zstd <folder with include/zstd.h and lib/libzstd.a>]

Compiles the three production files into a small harness and feeds it synthetic blueprints: no game data or save is
read. Covers the round trip of a share code, a code pasted with chat formatting around it, a build site's .txt export,
a bare .cai, and every refusal: a cut-off or altered code, a gzip stream that unpacks to too much, a CRC mismatch, a
bad part count, an unprintable name, a NaN, and a glue record that names a part the build does not have.
"""
import argparse
import base64
import gzip
import json
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import zlib

ROOT = Path(__file__).resolve().parents[1]
BLOB = 6688

HARNESS = r"""
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "autobuild_code.h"

static int fails;
#define CHECK(cond, what) do { if (!(cond)) { printf("FAIL %s\n", what); fails++; } else printf("ok   %s\n", what); } while (0)

static int exists(const char *rel) { return !strstr(rel, "Missing"); }

static int parts(const char *a, const char *fa, const char *b, int any, const char **bad) {
    BpcBlueprint bp = {0};
    bp.actors = 2;
    bp.names[0] = a; bp.fused[0] = fa; bp.names[1] = b;
    *bad = "";
    return autobuild_parts_ok(&bp, any, exists, bad);
}

// The history rules autobuild.c applies when it adds a card, and the part check.
static int rules(void) {
    int32_t ages[AB_SLOTS], out[AB_SLOTS];
    // Free entries: the user's 1.2.1 save shape, eight cards with ages 0..7 in entries 0..7.
    for (int i = 0; i < AB_SLOTS; i++) ages[i] = i < 8 ? 7 - i : -1;
    int t = autobuild_fill_ages(ages, out);
    int good = t == 8 && out[8] == 0 && out[9] == -1;
    for (int i = 0; i < 8; i++) good &= out[i] == ages[i] + 1;
    CHECK(good, "fill: the lowest free entry takes age 0, the rest move down");
    ages[3] = -1;
    t = autobuild_fill_ages(ages, out);
    CHECK(t == -1, "fill: ages with a gap are refused");
    for (int i = 0; i < AB_SLOTS; i++) ages[i] = -1;
    t = autobuild_fill_ages(ages, out);
    CHECK(t == 0 && out[0] == 0 && out[1] == -1, "fill: an empty history takes entry 0");
    for (int i = 0; i < AB_SLOTS; i++) ages[i] = i < 2 ? 0 : -1;
    CHECK(autobuild_fill_ages(ages, out) == -1, "fill: a repeated age is refused");
    for (int i = 0; i < AB_SLOTS; i++) ages[i] = i;
    CHECK(autobuild_fill_ages(ages, out) == -1, "fill: a full history is refused");

    // Full history: the oldest card that is not a favourite is replaced.
    t = autobuild_rotate_ages(ages, 0, out);
    good = t == 29 && out[29] == 0;
    for (int i = 0; i < 29; i++) good &= out[i] == i + 1;
    CHECK(good, "rotate: the oldest card is replaced and every other card moves down");
    t = autobuild_rotate_ages(ages, 1u << 29, out);
    good = t == 28 && out[28] == 0 && out[29] == 29;
    for (int i = 0; i < 28; i++) good &= out[i] == i + 1;
    CHECK(good, "rotate: an oldest favourite stays, the next oldest card is replaced");
    CHECK(autobuild_rotate_ages(ages, 0x3fffffffu, out) == -1, "rotate: all favourites is refused");
    ages[5] = 4;
    CHECK(autobuild_rotate_ages(ages, 0, out) == -1, "rotate: a repeated age is refused");

    // Parts.
    const char *bad;
    CHECK(parts("Test_PartA", NULL, "Test_PartB", 0, &bad), "parts: every part present");
    CHECK(!parts("Test_PartA", NULL, "Test_Missing", 1, &bad) && !strcmp(bad, "Test_Missing"),
          "parts: a part this game lacks is refused, even with any parts allowed");
    CHECK(!parts("Test_PartA", "Test_MissingStone", "Test_PartB", 0, &bad), "parts: a missing fused material is refused");
    CHECK(!parts("Enemy_Bokoblin", NULL, "Test_PartB", 0, &bad) && !strcmp(bad, "Enemy_Bokoblin"),
          "parts: a character is refused");
    CHECK(!parts("Test_PartA", "Npc_Somebody", "Test_PartB", 0, &bad), "parts: a fused character is refused");
    CHECK(parts("Enemy_Bokoblin", NULL, "Test_PartB", 1, &bad), "parts: a character with AUTOBUILD_ANY_PARTS = 1");
    return fails ? 1 : 0;
}

int main(int argc, char **argv) {
    if (argc != 3) return 2;
    static uint8_t full[AB_FULL_SIZE];
    const char *why = "";
    int cam = 0;
    if (!strcmp(argv[1], "read")) {
        if (!ab_read_file(argv[2], full, &cam, &why)) { printf("REFUSED %s\n", why); return 0; }
        BpcBlueprint bp;
        bpc_parse(full, BPC_BLOB_SIZE, &bp);
        printf("OK %d %s camera=%d\n", bp.actors, bp.names[0], cam);
        FILE *f = fopen("out.cai", "wb"); fwrite(full, 1, sizeof full, f); fclose(f);
        return 0;
    }
    if (!strcmp(argv[1], "encode")) {
        if (!ab_read_file(argv[2], full, &cam, &why)) { printf("REFUSED %s\n", why); return 1; }
        static char code[AB_CODE_MAX];
        size_t n = ab_encode(full, code, sizeof code);
        if (!n || strlen(code) != n) return 1;
        printf("%s\n", code);
        return 0;
    }
    if (!strcmp(argv[1], "rules")) return rules();
    return 2;
}
"""

# A minimal platform layer for the harness: the two file calls autobuild_code.c makes.
PLATFORM = r"""
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
int64_t plat_file_size(const char *path) {
    FILE *f = fopen(path, "rb"); if (!f) return -1;
    fseek(f, 0, SEEK_END); long n = ftell(f); fclose(f); return n;
}
uint8_t *plat_file_read(const char *path, uint64_t *size) {
    FILE *f = fopen(path, "rb"); if (!f) return NULL;
    fseek(f, 0, SEEK_END); long n = ftell(f); fseek(f, 0, SEEK_SET);
    uint8_t *d = malloc((size_t)n + 1); if (fread(d, 1, (size_t)n, f) != (size_t)n) { free(d); fclose(f); return NULL; }
    fclose(f); d[n] = 0; *size = (uint64_t)n; return d;
}
int plat_file_write_atomic(const char *path, const void *data, size_t n) {
    FILE *f = fopen(path, "wb"); if (!f) return 0;
    size_t w = fwrite(data, 1, n, f); fclose(f); return w == n;
}
"""


def blueprint(names, bonds=((0, 1),), count=None, bbox_nan=False, name_bytes=None):
    """A synthetic CAI blob: identity matrices at spread-out positions, the given names and glue records."""
    b = bytearray(BLOB)
    n = len(names)
    b[0:6] = b'CmbAct'
    b[8] = 2
    b[9] = n if count is None else count
    b[10] = ((n if count is None else count) - 1) & 0xff
    for k, name in enumerate(names):
        a = 12 + k * 280
        m = [1, 0, 0, k * 2.0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1]
        struct.pack_into('<16f', b, a, *m)
        struct.pack_into('<16f', b, a + 64, *m)
        struct.pack_into('<6f', b, a + 128, 1, 0, 0, 0, 1, 0)
        raw = name_bytes if (name_bytes is not None and k == 0) else name.encode()
        b[a + 152:a + 152 + len(raw)] = raw
    for k, (s, t) in enumerate(bonds):
        struct.pack_into('<IIBB', b, 5892 + k * 12, 0, 0, s, t)
    struct.pack_into('<6f', b, 6144, -1, -1, -1, n * 2.0, 1, 1)
    if bbox_nan:
        struct.pack_into('<f', b, 6144, float('nan'))
    return bytes(b)


def txt_export(blob):
    return json.dumps({'combinedActorInfoBase64': base64.b64encode(gzip.compress(blob)).decode(),
                       'parts': ['ignored']}, indent=2).encode()


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument('--cc', default='clang')
    ap.add_argument('--zstd', type=Path, help='folder with include/zstd.h and lib/libzstd.a (default: the compiler\'s)')
    args = ap.parse_args()
    good = blueprint(['Test_PartAlpha', 'Test_PartBeta', 'Test_PartGamma'], bonds=((0, 1), (1, 2)))
    failures = []
    with tempfile.TemporaryDirectory(prefix='totk-autobuild-code-') as tmp:
        d = Path(tmp)
        (d / 'main.c').write_text(HARNESS)
        (d / 'plat.c').write_text(PLATFORM)
        exe = d / 'check.exe'
        cmd = [args.cc, '-std=c11', '-O1', '-Wall', '-Wextra', '-I', str(ROOT / 'runtime'),
               str(d / 'main.c'), str(d / 'plat.c'),
               str(ROOT / 'runtime/autobuild_code.c'), str(ROOT / 'runtime/blueprint_cai.c'),
               str(ROOT / 'runtime/blueprint_inflate.c')]
        if args.zstd:
            cmd += ['-I', str(args.zstd / 'include'), str(args.zstd / 'lib' / 'libzstd.a')]
        else:
            cmd += ['-lzstd']
        # A stand-in platform/platform.h, found before the runtime's, so the production file needs nothing else.
        (d / 'platform').mkdir()
        (d / 'platform' / 'platform.h').write_text(
            '#include <stddef.h>\n#include <stdint.h>\nint64_t plat_file_size(const char *);\n'
            'uint8_t *plat_file_read(const char *, uint64_t *);\n'
            'int plat_file_write_atomic(const char *, const void *, size_t);\n')
        cmd.insert(1, '-I' + str(d))
        cmd += ['-o', str(exe)]
        subprocess.run(cmd, check=True)

        r = subprocess.run([str(exe), 'rules', '-'], cwd=d, capture_output=True, text=True, timeout=20)
        print(r.stdout.strip(), flush=True)
        if r.returncode:
            failures.append('history rules')

        # tools/autobuild_check.c, the standalone checker the Discord channel's bot runs: the same files, its own main.
        chk = d / 'autobuild_check.exe'
        ccmd = [c for c in cmd if not c.endswith(('main.c',))]
        ccmd[ccmd.index('-o') + 1] = str(chk)
        ccmd.insert(-2, str(ROOT / 'tools/autobuild_check.c'))
        subprocess.run(ccmd, check=True)
        (d / 'good.cai').write_bytes(good)
        (d / 'actors.txt').write_text('Test_PartAlpha\nTest_PartBeta\nTest_PartGamma\n')
        (d / 'few.txt').write_text('Test_PartAlpha\n')
        for label, lists, want in (('checker: parts listed', ['actors.txt'], (0, True, '')),
                                   ('checker: a part not listed', ['few.txt'], (1, False, 'missing part')),
                                   ('checker: no lists', [], (0, True, ''))):
            args = [str(chk), str(d / 'good.cai')]
            for x in lists:
                args += ['--actors', str(d / x)]
            r = subprocess.run(args, capture_output=True, text=True, timeout=20)
            j = json.loads(r.stdout)
            got = (r.returncode, j['ok'], j['why'])
            passed = got == want and (not j['ok'] or j['code'].startswith('AUTOBUILD1:')) and j['parts'] == 3
            print(('ok   ' if passed else 'FAIL ') + label + ': ' + str(got), flush=True)
            if not passed:
                failures.append(label)

        def run(verb, data, name='in.bin'):
            p = d / name
            p.write_bytes(data)
            r = subprocess.run([str(exe), verb, str(p)], cwd=d, capture_output=True, text=True, timeout=20)
            return r.returncode, r.stdout.strip()

        def expect(label, data, ok, contains=''):
            rc, out = run('read', data)
            passed = rc == 0 and (out.startswith('OK') if ok else out.startswith('REFUSED')) and contains in out
            if ok and passed:
                passed = (d / 'out.cai').read_bytes()[:BLOB] == good[:BLOB] or label.startswith('other')
            print(('ok   ' if passed else 'FAIL ') + label + ': ' + out, flush=True)
            if not passed:
                failures.append(label)

        # The three forms of one blueprint.
        expect('.cai', good, True)
        camera = struct.pack('<6f', 0, 14.1, 28.7, 0, 11.4, 23.2)
        expect('.cai with the 24-byte camera tail', good + camera, True, 'camera=1')
        if (d / 'out.cai').read_bytes()[BLOB:] != camera:
            failures.append('camera kept')
        expect('.cai with a zero camera tail', good + bytes(24), True, 'camera=0')
        expect('7840-byte draft (no camera there)', good + camera + bytes(1128), True, 'camera=0')
        expect('.txt export', txt_export(good), True)
        rc, code = run('encode', good)
        if rc or not code.startswith('AUTOBUILD1:'):
            failures.append('encode')
        print(f'code: {len(code)} characters', flush=True)
        expect('share code', code.encode(), True, 'camera=0')
        rc, code_cam = run('encode', good + camera)
        expect('share code with a camera', code_cam.encode(), True, 'camera=1')
        if (d / 'out.cai').read_bytes()[BLOB:] != camera:
            failures.append('camera through a code')
        expect('share code in a chat code block, wrapped', ('```\n' + '\n'.join(
            code[i:i + 60] for i in range(0, len(code), 60)) + '\n```\n').encode(), True)
        expect('share code, lower-case prefix', ('autobuild1:' + code[11:]).encode(), True)
        expect('share code with a byte order mark', b'\xef\xbb\xbf' + code.encode(), True)

        # Refusals of the code itself.
        expect('code cut short', code[:-12].encode(), False)
        flip = code[:40] + ('A' if code[40] != 'A' else 'B') + code[41:]
        expect('code with one character changed', flip.encode(), False)
        expect('code with a foreign character', (code[:30] + '!' + code[31:]).encode(), False)
        expect('prefix and nothing', b'AUTOBUILD1:', False)
        expect('text that is no code', b'hello there', False)

        # Refusals of the .txt export.
        expect('.txt without the member', b'{"parts": []}', False, 'no combinedActorInfoBase64')
        bomb = base64.b64encode(gzip.compress(bytes(1 << 20))).decode()
        expect('.txt that unpacks to a megabyte', json.dumps({'combinedActorInfoBase64': bomb}).encode(), False)
        gz = bytearray(gzip.compress(good))
        gz[-8] ^= 1
        expect('.txt with a CRC mismatch', json.dumps(
            {'combinedActorInfoBase64': base64.b64encode(bytes(gz)).decode()}).encode(), False, 'checksum')
        exp = txt_export(good)
        expect('.txt cut inside the Base64', exp[:exp.index(b'H4sI') + 40], False)
        raw = zlib.compressobj(9, zlib.DEFLATED, -15)
        bare = raw.compress(good) + raw.flush()
        expect('other: .txt with a bare deflate stream', json.dumps(
            {'combinedActorInfoBase64': base64.b64encode(bare).decode()}).encode(), True)
        stored = zlib.compressobj(0, zlib.DEFLATED, -15)
        st = stored.compress(good) + stored.flush()
        expect('other: .txt with stored blocks', json.dumps(
            {'combinedActorInfoBase64': base64.b64encode(st).decode()}).encode(), True)

        # Refusals of the blueprint inside an otherwise good container.
        expect('part count 0', blueprint(['Test_PartAlpha'], bonds=(), count=0), False, 'part count')
        expect('part count 22', blueprint(['Test_PartAlpha'], bonds=(), count=22), False, 'part count')
        bad_copy = bytearray(good)
        bad_copy[10] = 7
        expect('part count copies disagree', bytes(bad_copy), False, 'part count')
        expect('unprintable name', blueprint(['x', 'Test_PartBeta'], name_bytes=b'Bad\x01Name'), False, 'name')
        expect('empty name', blueprint(['x', 'Test_PartBeta'], name_bytes=b''), False, 'name')
        expect('NaN in the bounding box', blueprint(['Test_PartAlpha', 'Test_PartBeta'], bbox_nan=True), False)
        expect('glue to part 5 of a 2-part build', blueprint(['Test_PartAlpha', 'Test_PartBeta'], bonds=((0, 5),)),
               False, 'glue')
        nan_matrix = bytearray(good)
        struct.pack_into('<f', nan_matrix, 12 + 280 + 8, float('inf'))
        expect('infinity in a part matrix', bytes(nan_matrix), False)
        expect('short .cai', good[:4000], False)
        expect('magic and nothing else', b'CmbAct' + bytes(10), False)
    if failures:
        raise SystemExit('Failed: ' + ', '.join(failures))
    print('all passed')


if __name__ == '__main__':
    main()
