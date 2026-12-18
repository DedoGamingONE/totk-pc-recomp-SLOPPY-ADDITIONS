"""Checks tools/zgw/linux/zgw_converter.py (the Linux ZGW converter) on fake TKMM merges and fake installs in a temp
folder: the merge of RomfsLiteEX parts, the plugins left out, the build-cache rule (cleared only when the mod's code
changed), the update mismatch warning, the check report and its verdicts, and removal. Runs on any OS.

    python tests/zgw_converter_check.py
"""
import json
import sys
import tempfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'tools' / 'zgw' / 'linux'))
import zgw_converter as z  # noqa: E402

FAILS = []


def expect(cond, what):
    print(('ok   ' if cond else 'FAIL ') + what)
    if not cond:
        FAILS.append(what)


def write(p, data=b'x'):
    p.parent.mkdir(parents=True, exist_ok=True)
    p.write_bytes(data if isinstance(data, bytes) else data.encode())


def fake_merge(root, product='110', build_id='9B4E43650501A4D4', plugin=b'..ZGW..'):
    t = root / 'atmosphere' / 'contents' / z.TITLE_ID
    write(t / 'RomfsLiteEX' / 'TKMM001' / 'Shader' / f'material.Product.{product}.product.Nin_NX_NVN.bfsha.zs')
    write(t / 'RomfsLiteEX' / 'TKMM001' / 'Actor' / 'A.bin', b'part1')
    write(t / 'RomfsLiteEX' / 'TKMM002' / 'Actor' / 'A.bin', b'part2')   # overlaps: part 1 wins
    write(t / 'RomfsLiteEX' / 'TKMM010' / 'UI' / 'B.bin')
    write(t / 'exefs' / 'subsdk9', plugin)
    write(t / 'exefs' / 'subsdk8', b'UltraCam')
    write(t / 'exefs' / 'subsdk7', b'WiiXLaunch')
    write(t / 'exefs' / f'{build_id}000000000000000000000000.ips', b'IPS32')
    write(t / 'cheats' / 'a.txt')
    return t


def fake_game(root, update='1.2.1', release='1.6.0-custom+abcdef1'):
    write(root / 'totk', b'\x7fELF')
    write(root / 'totk-install.json', json.dumps({'format': 1, 'release': release, 'version': update}))
    write(root / 'exefs' / 'subsdk0')
    return root


def status_line(name='subsdk9', kind='plugin', note='plugin0, 103 hooks'):
    return f'{z.fnv1a(f"ZGW/exefs/{name}")}\tc0ffee\t{kind}\t-\t{note}\n'


def main():
    with tempfile.TemporaryDirectory() as tmp:
        tmp = Path(tmp)
        src = tmp / 'export'
        t = fake_merge(src)
        game = fake_game(tmp / 'game')

        expect(z.title_root(src) == t, 'finds the title folder inside atmosphere/contents')
        expect(z.title_root(t / 'RomfsLiteEX' / 'TKMM001') == t, 'a picked part folder leads to its title folder')
        inv = z.source_inventory(src)
        expect(inv['parts'] == ['TKMM001', 'TKMM002', 'TKMM010'], 'parts in number order')
        expect(len(inv['conflicts']) == 1 and inv['conflicts'][0][1] == 'RomfsLiteEX/TKMM001', 'part 1 wins an overlap')
        expect(sorted(n for n, _ in inv['skipped']) == ['subsdk7', 'subsdk8'], 'UltraCam and WiiXLaunch left out')
        expect(inv['merge']['version'] == '1.2.1', 'merge recognised as 1.2.1 by its build id')

        ok, lines = z.check(game)
        expect(not ok and any('mods/ZGW is not there' in l for l in lines), 'check before install: mod missing')

        write(game / 'build-cache' / 'plugins.status', status_line())
        write(game / 'build-cache' / 'rebuild.skip')
        summary, warnings = z.install(src, game)
        mod = game / 'mods' / 'ZGW'
        expect((mod / 'romfs' / 'Actor' / 'A.bin').read_bytes() == b'part1', 'romfs merged, lower part kept')
        expect((mod / 'romfs' / 'UI' / 'B.bin').is_file(), 'later part copied')
        expect(sorted(p.name for p in (mod / 'exefs').iterdir()) ==
               ['9B4E43650501A4D4000000000000000000000000.ips', 'subsdk9'], 'exefs without the left-out plugins')
        expect((mod / 'cheats' / 'a.txt').is_file(), 'cheats copied')
        expect(not (game / 'build-cache' / 'plugins.status').exists(), 'new code clears plugins.status')
        expect(not (game / 'build-cache' / 'rebuild.skip').exists(), 'new code clears rebuild.skip')
        expect(not any(p.name.startswith('.ZGW') for p in (game / 'mods').iterdir()), 'no staging folders left')

        ok, lines = z.check(game)
        expect(not ok and any('Start totk' in l for l in lines), 'after install: start the game to record a verdict')

        write(game / 'build-cache' / 'plugins.status', status_line())
        ok, lines = z.check(game)
        expect(ok and any('103 hooks' in l for l in lines), 'accepted verdict reads as OK with its hooks')

        write(t / 'RomfsLiteEX' / 'TKMM010' / 'UI' / 'C.bin')
        z.install(src, game)
        expect((game / 'build-cache' / 'plugins.status').is_file(), 'romfs-only update keeps the verdict')

        write(t / 'exefs' / 'subsdk9', b'..ZGW v2..')
        z.install(src, game)
        expect(not (game / 'build-cache' / 'plugins.status').exists(), 'changed plugin clears the verdict')

        write(game / 'build-cache' / 'plugins.status', status_line(kind='unsupported', note='svc 0x7f'))
        ok, lines = z.check(game)
        expect(not ok and any('refused: svc 0x7f' in l for l in lines), 'refused verdict is a FAIL')

        game143 = fake_game(tmp / 'game143', update='1.4.3')
        _, warnings = z.install(src, game143)
        expect(any('made for game update 1.2.1' in w for w in warnings), 'warns when the merge is for another update')
        ok, lines = z.check(game143)
        expect(not ok and any('but this install runs 1.4.3' in l for l in lines), 'check flags the update mismatch')

        write(game / 'exefs' / 'subsdk3')
        try:
            z.install(src, game)
            expect(False, 'a mod file in the game exefs blocks the install')
        except z.ZgwError as e:
            expect('exefs' in str(e), 'a mod file in the game exefs blocks the install')
        (game / 'exefs' / 'subsdk3').unlink()

        try:
            z.install(game / 'mods', game)
            expect(False, 'a source inside the game folder is refused')
        except z.ZgwError:
            expect(True, 'a source inside the game folder is refused')

        kit = fake_game(tmp / 'oldkit', release='1.3.5-custom')
        write(kit / 'build-kit' / 'VERSION', '1.3.5-custom')
        _, warnings = z.install(src, kit)
        expect(any('ZGW-GUI.cmd' in w for w in warnings), 'an old Windows kit is sent to the Windows converter')
        newkit = fake_game(tmp / 'newkit')
        write(newkit / 'build-kit' / 'VERSION', '1.6.0-custom')
        expect(z.build_support(z.game_info(newkit))[0] == 'built-in', 'a 1.4+ Windows kit counts as built in')

        z.remove(game)
        expect(not (game / 'mods' / 'ZGW').exists(), 'remove deletes mods/ZGW')
        expect(z.main(['--check', str(game)]) == 1, 'command-line check exits 1 when something is left to do')
        expect(z.main(['--source', str(src), '--detect-only']) == 0, 'detect-only names the update')

    print(f'\n{len(FAILS)} failed' if FAILS else '\nall passed')
    return 1 if FAILS else 0


if __name__ == '__main__':
    sys.exit(main())
