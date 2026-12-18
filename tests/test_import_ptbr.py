"""Unit tests for tools/import_ptbr.py and installer/merge.py PT-BR cache invalidation."""
from __future__ import annotations

import json
import struct
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT))
sys.path.insert(0, str(ROOT / 'tools'))

import import_ptbr  # noqa: E402
from installer import merge  # noqa: E402


def _zstd_compress(data: bytes) -> bytes:
    try:
        from compression import zstd
        return zstd.compress(data)
    except ImportError:
        import zstandard
        return zstandard.ZstdCompressor().compress(data)


def _build_sarc(members: dict[str, bytes]) -> bytes:
    """Minimal valid little-endian SARC builder for tests."""
    items = sorted(members.items())
    # SFNT string table (4-byte aligned, null-terminated UTF-8)
    sfnt = bytearray()
    name_offs: list[int] = []
    for name, _ in items:
        assert len(sfnt) % 4 == 0
        name_offs.append(len(sfnt) // 4)
        sfnt.extend(name.encode('utf-8') + b'\x00')
        while len(sfnt) % 4:
            sfnt.append(0)

    # Data block (4-byte aligned entries)
    data_blob = bytearray()
    ranges: list[tuple[int, int]] = []
    for _, content in items:
        while len(data_blob) % 4:
            data_blob.append(0)
        start = len(data_blob)
        data_blob.extend(content)
        ranges.append((start, len(data_blob)))

    sfat_size = 12 + 16 * len(items)
    sfnt_size = 8 + len(sfnt)
    data_off = 20 + sfat_size + sfnt_size
    while data_off % 4:
        data_off += 1
    total_size = data_off + len(data_blob)

    out = bytearray()
    out.extend(b'SARC')
    out.extend(struct.pack('<HHIIHH', 20, 0xFEFF, total_size, data_off, 0x0100, 0))
    out.extend(b'SFAT')
    out.extend(struct.pack('<HHI', 12, len(items), 0x65))
    for i, (name, _) in enumerate(items):
        h = 0
        for ch in name.encode('utf-8'):
            h = (h * 0x65 + ch) & 0xFFFFFFFF
        flags_off = (1 << 24) | name_offs[i]
        start, end = ranges[i]
        out.extend(struct.pack('<IIII', h, flags_off, start, end))
    out.extend(b'SFNT')
    out.extend(struct.pack('<HH', 8, 0))
    out.extend(sfnt)
    while len(out) < data_off:
        out.append(0)
    out.extend(data_blob)
    return bytes(out)


def _make_fake_install(root: Path, files: dict[str, bytes]) -> None:
    romfs_dir = root / 'romfs'
    romfs_dir.mkdir(parents=True, exist_ok=True)
    blob = bytearray()
    entries = []
    for path, content in sorted(files.items()):
        off = len(blob)
        blob.extend(content)
        entries.append({'path': path, 'offset': off, 'size': len(content)})
    (romfs_dir / 'romfs.bin').write_bytes(blob)
    (romfs_dir / 'index.json').write_text(json.dumps({'files': entries}), encoding='utf-8')


class ImportPtBrTests(unittest.TestCase):
    def _sample_zsdic(self) -> bytes:
        return _zstd_compress(_build_sarc({'zs.zsdic': b'dummy'}))

    def _sample_mals(self, extra: dict[str, bytes] | None = None) -> bytes:
        members = {
            'LayoutMsg/DoCommand_00.msbt': b'MsgStdBn' + b'\x00' * 24,
            'ActorMsg/PouchContent.msbt': b'MsgStdBn' + b'\x00' * 24,
            'LocationMsg/Location.msbt': b'MsgStdBn' + b'\x00' * 24,
        }
        if extra:
            members.update(extra)
        return _zstd_compress(_build_sarc(members))

    def test_import_from_143_install_and_remove(self) -> None:
        with tempfile.TemporaryDirectory() as tmp_str:
            tmp = Path(tmp_str)
            inst121 = tmp / 'inst121'
            inst143 = tmp / 'inst143'
            euen_121 = self._sample_mals()
            uspt_143 = self._sample_mals({'LayoutMsg/AppLoadingMessage_00.msbt': b'MsgStdBn' + b'\x00' * 24})
            _make_fake_install(inst121, {
                'Pack/ZsDic.pack.zs': self._sample_zsdic(),
                'Mals/EUen.Product.121.sarc.zs': euen_121,
            })
            _make_fake_install(inst143, {
                'Pack/ZsDic.pack.zs': self._sample_zsdic(),
                'Mals/USpt.Product.142.sarc.zs': uspt_143,
            })

            info = import_ptbr.import_ptbr(inst121, inst143)
            out = import_ptbr.ptbr_pack_path(inst121)
            self.assertTrue(out.is_file())
            self.assertEqual(out.read_bytes(), uspt_143)
            self.assertEqual(info['files'], 4)
            self.assertEqual(info['shared_with_121'], 3)

            # Removing cleans up file and empty directories
            self.assertTrue(import_ptbr.remove_ptbr(inst121))
            self.assertFalse(out.exists())
            self.assertFalse((inst121 / 'romfs-pt-br').exists())
            self.assertFalse(import_ptbr.remove_ptbr(inst121))

            # Direct romfs.bin file source + --status JSON output (used by F1 menu button)
            status_path = tmp / 'status.json'
            rc = import_ptbr.main([
                '--dest', str(inst121),
                '--source', str(inst143 / 'romfs' / 'romfs.bin'),
                '--status', str(status_path),
            ])
            self.assertEqual(rc, 0)
            self.assertTrue(out.is_file())
            st = json.loads(status_path.read_text(encoding='utf-8'))
            self.assertEqual(st['state'], 'done')
            self.assertIn('4 MSBT files', st['message'])

    def test_rejects_143_destination_and_incomplete_archive(self) -> None:
        with tempfile.TemporaryDirectory() as tmp_str:
            tmp = Path(tmp_str)
            inst143 = tmp / 'inst143'
            _make_fake_install(inst143, {
                'Pack/ZsDic.pack.zs': self._sample_zsdic(),
                'Mals/USpt.Product.142.sarc.zs': self._sample_mals(),
            })
            with self.assertRaisesRegex(ValueError, 'already ships Mals/USpt'):
                import_ptbr.import_ptbr(inst143, inst143)

            inst121 = tmp / 'inst121'
            _make_fake_install(inst121, {
                'Pack/ZsDic.pack.zs': self._sample_zsdic(),
                'Mals/EUen.Product.121.sarc.zs': self._sample_mals({'StaticMsg/Extra.msbt': b'MsgStdBn' + b'\x00' * 24}),
            })
            bad_file = tmp / 'USpt.Product.142.sarc.zs'
            bad_file.write_bytes(self._sample_mals())
            with self.assertRaisesRegex(ValueError, 'missing 1 files present in 1.2.1'):
                import_ptbr.import_ptbr(inst121, bad_file)

    def test_merge_keys_change_with_ptbr_pack(self) -> None:
        with tempfile.TemporaryDirectory() as tmp_str:
            dest = Path(tmp_str)
            (dest / 'romfs').mkdir()
            (dest / 'romfs' / 'romfs.bin').write_bytes(b'romfs-placeholder')
            inp = [merge.TkclInput('ZGW.tkcl', dest / 'mods' / 'ZGW.tkcl', 12345, 999)]

            key_plain = merge.mods_key(inp)
            key_no_ptbr = merge.mods_key(inp, dest)
            self.assertEqual(key_plain, key_no_ptbr)
            gkey_no_ptbr = merge.game_key(dest)

            pt = merge.ptbr_pack_path(dest)
            pt.parent.mkdir(parents=True, exist_ok=True)
            pt.write_bytes(b'0123456789')
            # the pack is the mods' base only while the player reads Portuguese (merge.ptbr_base)
            self.assertEqual(merge.mods_key(inp, dest), key_no_ptbr)
            self.assertEqual(merge.game_key(dest), gkey_no_ptbr)
            (dest / 'totk.ini').write_text('[language]\nlang = pt-BR\n', encoding='utf-8')

            key_with_ptbr = merge.mods_key(inp, dest)
            gkey_with_ptbr = merge.game_key(dest)
            self.assertNotEqual(key_no_ptbr, key_with_ptbr)
            self.assertNotEqual(gkey_no_ptbr, gkey_with_ptbr)
            self.assertIn('|ptbr=10:', gkey_with_ptbr)

            # Verify exact FNV-1a parity with runtime/mods.c
            h = int(key_no_ptbr, 16)
            for b in b'ptbr\x0010\x00':
                h = ((h ^ b) * 0x01000193) & 0xFFFFFFFF
            self.assertEqual(key_with_ptbr, f'{h:08X}')

    def test_update_import_calls_only_real_extract_exefs_functions(self) -> None:
        """Every extract_exefs.<name> called by tools/import_ptbr.py must exist in the vendored module."""
        import ast
        called = {n.attr for n in ast.walk(ast.parse((ROOT / 'tools' / 'import_ptbr.py').read_text(encoding='utf-8')))
                  if isinstance(n, ast.Attribute) and isinstance(n.value, ast.Name) and n.value.id == 'extract_exefs'}
        defined = {n.name for n in ast.walk(ast.parse(
            (ROOT / 'tools' / 'vendor' / 'macnativegames' / 'extract_exefs.py').read_text(encoding='utf-8')))
            if isinstance(n, ast.FunctionDef)}
        self.assertTrue(called)
        self.assertEqual(called - defined, set(),
                         f'import_ptbr.py calls extract_exefs functions that do not exist: {sorted(called - defined)}')

    def _fake_extract_modules(self, *, ncz_kind: str | None = None):
        import types
        rec = {'name': 'update.nca', 'nca_offset': 0x200, 'size': 0x400,
               'content_type': 0, 'title_id': '0100F2C0115B6000'}
        hdr = bytearray(0xC00)
        hdr[0x205] = 0
        struct.pack_into('<Q', hdr, 0x210, 0x0100F2C0115B6000)
        struct.pack_into('<I', hdr, 0x404, 4)  # section 0 is BKTR
        hdr = bytes(hdr)
        called: list[str] = []
        opened_sources: list[Path] = []

        def require(cond, msg):
            if not cond:
                raise ValueError(msg)

        xe = types.ModuleType('extract_exefs')
        xe.load_keys = lambda p: (called.append('load_keys'), {})[1]
        xe.require = require
        xe.container_entries = lambda f, size: (called.append('container_entries'),
                                                ('nsp', [('update.nca', 0x200, 0x400)]))[1]
        xe.common_tickets = lambda f, entries: (called.append('common_tickets'), {})[1]
        xe.nca_inventory = lambda f, entries, keys: (called.append('nca_inventory'), [(rec, hdr)])[1]
        xe.program_nca = lambda records, update=False: (called.append('program_nca'), (rec, hdr))[1]

        ext = types.ModuleType('extract')
        ext.VENDOR = Path('vendor')
        ext.hactool_prod_keys = lambda src, dst: None
        ext.record_offset = lambda r: r['nca_offset']

        def copy_range(src, off, size, dst):
            opened_sources.append(Path(src))
            dst.write_bytes(b'\0' * 16)

        ext.copy_range = copy_range

        def run_hactool(cmd, env):
            called.append('run_hactool')
            for a in cmd:
                if a.startswith('--section0dir='):
                    (Path(a[len('--section0dir='):]) / 'USpt.Product.143.sarc.zs').write_bytes(b'USPT')
                    break
            return 0, ''

        ext.run_hactool = run_hactool

        fake_ncz = types.ModuleType('ncz')
        if ncz_kind is None:
            fake_ncz.compressed = lambda p: (called.append('ncz.compressed'), None)[1]
        else:
            fake_ncz.compressed = lambda p: (called.append('ncz.compressed'),
                                             (ncz_kind, [('update.ncz', 0x100, 0x200)]))[1]

            def unpack(src, dst):
                called.append('ncz.unpack')
                Path(dst).write_bytes(b'unpacked-nsp')
                return ncz_kind

            fake_ncz.unpack = unpack

        return {'extract': ext, 'extract_exefs': xe, 'ncz': fake_ncz}, called, opened_sources

    def test_no_base_update_extracts_via_container_entries(self) -> None:
        """Without --base (as launched from F1), _extract_uspt_from_update uses the real extract_exefs API."""
        from unittest import mock

        mods, called, opened = self._fake_extract_modules(ncz_kind=None)
        with tempfile.TemporaryDirectory() as tmp_str:
            tmp = Path(tmp_str)
            update = tmp / 'update.nsp'
            update.write_bytes(b'fake-nsp')
            keys = tmp / 'prod.keys'
            keys.write_text('header_key = 00\n', encoding='utf-8')
            with mock.patch.dict(sys.modules, mods):
                out = import_ptbr._extract_uspt_from_update(update, keys, None, tmp / 'hactool.exe')
        self.assertEqual(out, b'USPT')
        self.assertEqual(opened, [update])
        for name in ('ncz.compressed', 'load_keys', 'container_entries', 'common_tickets',
                     'nca_inventory', 'program_nca', 'run_hactool'):
            self.assertIn(name, called)

    def test_nsz_update_unpacks_before_extracting(self) -> None:
        """Compressed .nsz updates are unpacked via tools/ncz.py before reading; .xcz updates are rejected."""
        from unittest import mock

        mods, called, opened = self._fake_extract_modules(ncz_kind='nsz')
        with tempfile.TemporaryDirectory() as tmp_str:
            tmp = Path(tmp_str)
            update = tmp / 'update.nsz'
            update.write_bytes(b'fake-nsz')
            keys = tmp / 'prod.keys'
            keys.write_text('header_key = 00\n', encoding='utf-8')
            with mock.patch.dict(sys.modules, mods):
                out = import_ptbr._extract_uspt_from_update(update, keys, None, tmp / 'hactool.exe')
        self.assertEqual(out, b'USPT')
        self.assertIn('ncz.unpack', called)
        self.assertEqual(len(opened), 1)
        self.assertEqual(opened[0].name, 'update.nsp')

        xcz_mods, _, _ = self._fake_extract_modules(ncz_kind='xcz')
        with tempfile.TemporaryDirectory() as tmp_str:
            tmp = Path(tmp_str)
            update = tmp / 'update.xcz'
            update.write_bytes(b'fake-xcz')
            keys = tmp / 'prod.keys'
            keys.write_text('header_key = 00\n', encoding='utf-8')
            with mock.patch.dict(sys.modules, xcz_mods):
                with self.assertRaisesRegex(ValueError, 'is an XCZ'):
                    import_ptbr._extract_uspt_from_update(update, keys, None, tmp / 'hactool.exe')


if __name__ == '__main__':
    unittest.main()
