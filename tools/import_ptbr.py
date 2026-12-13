"""Import official 1.4.3 Brazilian Portuguese text (Mals/USpt) into a 1.2.1 TotK Recomp install.

Reads Mals/USpt.Product.*.sarc.zs from the player's own 1.4.3 game files — no game data ships with this tool:
  - an existing 1.4.3 TotK Recomp install folder (reads romfs/romfs.bin directly, < 0.1 s, no keys needed),
  - an unpacked 1.4.3 RomFS folder containing Mals/USpt.Product.*.sarc.zs,
  - a single extracted USpt.Product.*.sarc.zs file, or
  - a 1.4.3 Switch update (.nsp/.xci/.nsz) with --keys <prod.keys> (and optional --base <1.0.0 game>).

Validates the archive against the 1.2.1 install's Pack/ZsDic.pack.zs and Mals/EUen.Product.121.sarc.zs, then writes
<dest>/romfs-pt-br/Mals/EUen.Product.121.sarc.zs. On 1.2.1, the runtime exposes Portuguese (Brazil) in the F1 Game
language menu, mounts this archive when Portuguese is selected (keeping Celsius and English default voices), and
totk_tkmerge uses it as the EUen base so .tkcl mods such as ZGW keep vanilla dialogue in Portuguese while overlaying
only their modified/added lines in English.

Usage:
    python tools/import_ptbr.py --dest "<1.2.1 install>" --source "<1.4.3 install, folder, .sarc.zs, or update NSP>"
                                [--keys "<prod.keys>"] [--base "<1.0.0 base NSP/XCI>"] [--hactool "<hactool>"]
    python tools/import_ptbr.py --dest "<1.2.1 install>" --remove
"""
from __future__ import annotations

import argparse
import json
import os
import re
import shutil
import struct
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
PTBR_REL = Path('romfs-pt-br') / 'Mals' / 'EUen.Product.121.sarc.zs'
TARGET_MALS_121 = 'Mals/EUen.Product.121.sarc.zs'
USPT_RE = re.compile(r'^Mals/USpt\.Product\.(\d+)\.sarc\.zs$', re.IGNORECASE)
REQUIRED_MSBT = ('LayoutMsg/DoCommand_00.msbt', 'ActorMsg/PouchContent.msbt', 'LocationMsg/Location.msbt')


def _zstd_decompress(raw: bytes, zsdic_bytes: dict[str, bytes] | None = None) -> bytes:
    """Decompress a Zstd frame with Python 3.14's stdlib compression.zstd or fallback zstandard."""
    try:
        from compression import zstd as std_zstd
    except ImportError:
        std_zstd = None

    if std_zstd is not None:
        try:
            return std_zstd.decompress(raw)
        except Exception:
            pass
        for dic in (zsdic_bytes or {}).values():
            try:
                return std_zstd.decompress(raw, zstd_dict=std_zstd.ZstdDict(dic))
            except Exception:
                pass
        raise ValueError('could not decompress Zstd archive with plain Zstd or the install ZsDic')

    try:
        import zstandard
    except ImportError as e:
        raise RuntimeError('need Python 3.14 (compression.zstd) or the zstandard package to verify Mals archives') from e

    try:
        return zstandard.ZstdDecompressor().decompress(raw)
    except Exception:
        pass
    for dic in (zsdic_bytes or {}).values():
        try:
            d = zstandard.ZstdCompressionDict(dic)
            return zstandard.ZstdDecompressor(dict_data=d).decompress(raw)
        except Exception:
            pass
    raise ValueError('could not decompress Zstd archive with plain Zstd or the install ZsDic')


def _parse_sarc(data: bytes) -> dict[str, bytes]:
    if len(data) < 20 or data[:4] != b'SARC':
        raise ValueError('not a SARC archive')
    hdr_sz, bom, _fsz, data_off = struct.unpack_from('<HHII', data, 4)
    if bom != 0xFEFF:
        raise ValueError('expected little-endian SARC')
    pos = hdr_sz
    if data[pos:pos + 4] != b'SFAT':
        raise ValueError('missing SFAT section in SARC')
    sfat_hdr, node_cnt, _hash_key = struct.unpack_from('<HHI', data, pos + 4)
    nodes = []
    p = pos + sfat_hdr
    for _ in range(node_cnt):
        _nh, flags_off, start, end = struct.unpack_from('<IIII', data, p)
        p += 16
        nodes.append((flags_off, start, end))
    if data[p:p + 4] != b'SFNT':
        raise ValueError('missing SFNT section in SARC')
    sfnt_hdr = struct.unpack_from('<H', data, p + 4)[0]
    names_base = p + sfnt_hdr
    out: dict[str, bytes] = {}
    for flags_off, start, end in nodes:
        nb = names_base + (flags_off & 0xFFFFFF) * 4
        ne = data.index(b'\x00', nb)
        name = data[nb:ne].decode('utf-8')
        out[name] = data[data_off + start:data_off + end]
    return out


def _resolve_romfs_image(folder: Path) -> tuple[Path, Path | None, Path | None]:
    """Return (romfs.bin, index.json or None, romfs-index.bin or None) for an install or romfs dir."""
    romfs_bin = folder / 'romfs' / 'romfs.bin'
    if romfs_bin.is_file():
        idx_json = folder / 'romfs' / 'index.json'
        idx_bin = folder / 'romfs-index.bin'
        return romfs_bin, (idx_json if idx_json.is_file() else None), (idx_bin if idx_bin.is_file() else None)
    direct = folder / 'romfs.bin'
    if direct.is_file():
        idx_json = folder / 'index.json'
        idx_bin = folder.parent / 'romfs-index.bin'
        return direct, (idx_json if idx_json.is_file() else None), (idx_bin if idx_bin.is_file() else None)
    raise FileNotFoundError(f'No romfs.bin found under {folder}')


def _load_romfs_index(idx_json: Path | None, idx_bin: Path | None) -> dict[str, tuple[int, int]]:
    if idx_json is not None:
        raw = json.loads(idx_json.read_text(encoding='utf-8'))
        return {f['path']: (int(f['offset']), int(f['size'])) for f in raw['files']}
    if idx_bin is not None:
        data = idx_bin.read_bytes()
        if len(data) < 24 or data[:8] != b'TOTKRFS1':
            raise ValueError(f'Invalid romfs-index.bin header in {idx_bin}')
        count, strings_off = struct.unpack_from('<QQ', data, 8)
        out: dict[str, tuple[int, int]] = {}
        pos = 24
        for _ in range(count):
            offset, size, name_off, name_len = struct.unpack_from('<QQII', data, pos)
            pos += 24
            raw_name = data[strings_off + name_off:strings_off + name_off + name_len]
            if raw_name.endswith(b'\x00'):
                raw_name = raw_name[:-1]
            out[raw_name.decode('utf-8')] = (offset, size)
        return out
    raise FileNotFoundError('Neither romfs/index.json nor romfs-index.bin was found beside romfs.bin')


def _read_romfs_entry(romfs_bin: Path, index: dict[str, tuple[int, int]], rel: str) -> bytes:
    off, size = index[rel]
    with romfs_bin.open('rb') as fh:
        fh.seek(off)
        data = fh.read(size)
    if len(data) != size:
        raise IOError(f'Short read for {rel} in {romfs_bin} ({len(data)} of {size} bytes)')
    return data


def _read_zsdic(romfs_bin: Path, index: dict[str, tuple[int, int]]) -> dict[str, bytes]:
    raw = _read_romfs_entry(romfs_bin, index, 'Pack/ZsDic.pack.zs')
    return _parse_sarc(_zstd_decompress(raw))


def _find_uspt_in_romfs_index(index: dict[str, tuple[int, int]]) -> str | None:
    best_ver = -1
    best_path = None
    for path in index:
        m = USPT_RE.match(path)
        if m and int(m.group(1)) > best_ver:
            best_ver = int(m.group(1))
            best_path = path
    return best_path


def _find_uspt_in_dir(folder: Path) -> Path | None:
    candidates: list[tuple[int, Path]] = []
    for base in (folder / 'Mals', folder / 'romfs' / 'Mals', folder):
        if not base.is_dir():
            continue
        for entry in base.iterdir():
            if not entry.is_file():
                continue
            m = re.fullmatch(r'USpt\.Product\.(\d+)\.sarc\.zs', entry.name, re.IGNORECASE)
            if m:
                candidates.append((int(m.group(1)), entry))
    if not candidates:
        return None
    candidates.sort(key=lambda t: t[0])
    return candidates[-1][1]


def _default_hactool(dest: Path) -> Path | None:
    exe = 'hactool.exe' if os.name == 'nt' else 'hactool'
    for cand in (
        ROOT / 'toolchain' / 'hactool' / exe,
        ROOT / 'bin' / exe,
        dest / 'bin' / exe,
        dest / 'build-kit' / 'bin' / exe,
    ):
        if cand.is_file():
            return cand
    found = shutil.which(exe)
    return Path(found) if found else None


def _maybe_unpack_nsz(source: Path, dest_nsp: Path, *, is_update: bool) -> Path:
    """If source is an NSZ or XCZ container, unpack it to dest_nsp via tools/ncz.py and return dest_nsp."""
    try:
        import ncz  # noqa: E402
    except ImportError as e:
        if source.suffix.lower() in ('.nsz', '.xcz'):
            raise RuntimeError(
                'Unpacking .nsz/.xcz requires Python 3.14 (compression.zstd) and cryptography'
            ) from e
        return source
    found = ncz.compressed(source)
    if found is None:
        return source
    if is_update and found[0] != 'nsz':
        raise ValueError(f'{source.name} is an XCZ; a TotK update must be an NSP or NSZ')
    ncz.unpack(source, dest_nsp)
    return dest_nsp


def _extract_uspt_from_update(
    update_path: Path,
    keys_path: Path,
    base_path: Path | None,
    hactool_path: Path,
) -> bytes:
    """Extract Mals/USpt.Product.*.sarc.zs from a 1.4.x Switch update NSP/XCI/NSZ using hactool."""
    tools_dir = str(Path(__file__).resolve().parent)
    if tools_dir not in sys.path:
        sys.path.insert(0, tools_dir)
    import extract as ext  # noqa: E402

    with tempfile.TemporaryDirectory(prefix='totk-ptbr-') as tmp_str:
        tmp = Path(tmp_str)
        update_path = _maybe_unpack_nsz(update_path, tmp / 'update.nsp', is_update=True)
        if base_path is not None:
            base_path = _maybe_unpack_nsz(base_path, tmp / 'base.nsp', is_update=False)

        hactool_keys = tmp / 'hactool.keys'
        ext.hactool_prod_keys(keys_path, hactool_keys)
        title_keys = tmp / 'title.keys'

        if base_path is not None:
            tickets, inputs = ext.program_ncas(base_path, update_path, keys_path)
            update_source, update_rec, update_hdr = inputs[1]
            base_source, base_rec, _ = inputs[0]
        else:
            # Inspect the update NSP alone for its Program NCA and title key, matching extract.program_ncas:
            # container entries, common tickets, then the single BKTR Program NCA and its decrypted header.
            tickets = {}
            update_source = update_path
            base_source = base_rec = None
            if str(ext.VENDOR) not in sys.path:
                sys.path.insert(0, str(ext.VENDOR))
            import extract_exefs  # noqa: E402
            keyset = extract_exefs.load_keys(keys_path)
            with update_path.open('rb') as f:
                kind, entries = extract_exefs.container_entries(f, update_path.stat().st_size)
                extract_exefs.require(kind == 'nsp', f'{update_path.name} is not an NSP; a TotK update must be an NSP')
                tickets.update(extract_exefs.common_tickets(f, entries))
                update_rec, update_hdr = extract_exefs.program_nca(
                    extract_exefs.nca_inventory(f, entries, keyset), update=True)
                rights = update_hdr[0x230:0x240]
                extract_exefs.require(rights == bytes(16) or rights in tickets,
                                      'Missing common ticket for the update Program NCA')

        fd = os.open(title_keys, os.O_WRONLY | os.O_CREAT | os.O_EXCL, 0o600)
        with os.fdopen(fd, 'w', encoding='utf-8') as f:
            for rights, key in tickets.items():
                f.write(f'{rights.hex()} = {key.hex()}\n')
        env = dict(os.environ, MNG_TITLE_KEYS=str(title_keys))

        update_nca = tmp / 'update.nca'
        ext.copy_range(update_source, ext.record_offset(update_rec), update_rec['size'], update_nca)

        sections = [i for i in range(4) if update_hdr[0x400 + i * 512 + 4] == 4]
        if len(sections) != 1:
            raise ValueError(f'{update_path} does not look like a TotK Switch update (expected one BKTR section)')
        sec_flag = f'--section{sections[0]}dir'
        romfs_out = tmp / 'romfs'
        romfs_out.mkdir()

        # Fast path: --basefake --onlyupdated extracts only files added/updated by the patch (USpt is 100% new in 1.4+).
        cmd = [
            str(hactool_path), '-x', '--disablekeywarns', '--suppresskeys', '-k', str(hactool_keys),
            '--basefake', '--onlyupdated', f'{sec_flag}={romfs_out}', str(update_nca),
        ]
        code, log = ext.run_hactool(cmd, env)
        found = _find_uspt_in_dir(romfs_out)
        if found is not None:
            return found.read_bytes()

        # Fallback: full BKTR merge with --basenca if the user provided --base.
        if base_path is None or base_source is None or base_rec is None:
            raise ValueError(
                f'Could not extract Mals/USpt from {update_path.name} with --basefake alone (hactool exit {code}). '
                'Pass --base "<1.0.0 base game NSP/XCI>" as well, or point --source at a 1.4.3 TotK Recomp install.'
            )
        shutil.rmtree(romfs_out)
        romfs_out.mkdir()
        base_nca = tmp / 'base.nca'
        ext.copy_range(base_source, ext.record_offset(base_rec), base_rec['size'], base_nca)
        cmd = [
            str(hactool_path), '-x', '--disablekeywarns', '--suppresskeys', '-k', str(hactool_keys),
            f'--basenca={base_nca}', '--onlyupdated', f'{sec_flag}={romfs_out}', str(update_nca),
        ]
        code, log = ext.run_hactool(cmd, env)
        found = _find_uspt_in_dir(romfs_out)
        if found is None:
            raise ValueError(
                f'Mals/USpt.Product.*.sarc.zs was not found in {update_path.name} (hactool exit {code}). '
                'Make sure the update file is TotK 1.4.0 or newer (1.4.3 recommended).'
            )
        return found.read_bytes()


def _default_keys(source: Path, dest: Path | None) -> Path | None:
    cands: list[Path] = []
    parent = source.parent if source.is_file() else source
    cands.append(parent / 'prod.keys')
    if parent.parent != parent:
        cands.append(parent.parent / 'prod.keys')
    if dest is not None:
        cands.append(dest / 'prod.keys')
    home = Path.home()
    cands.append(home / '.switch' / 'prod.keys')
    for cand in cands:
        if cand.is_file():
            return cand
    return None


def _load_source_uspt(
    source: Path,
    *,
    keys: Path | None = None,
    base: Path | None = None,
    hactool: Path | None = None,
    dest: Path | None = None,
) -> tuple[bytes, str]:
    """Return (compressed_bytes, description) for Mals/USpt from any supported source."""
    if source.is_file():
        low = source.name.lower()
        if low.endswith(('.sarc.zs', '.zs')):
            return source.read_bytes(), str(source)
        if low == 'romfs.bin':
            romfs_bin, idx_json, idx_bin = _resolve_romfs_image(source.parent)
            index = _load_romfs_index(idx_json, idx_bin)
            uspt_rel = _find_uspt_in_romfs_index(index)
            if not uspt_rel:
                raise ValueError(f'{source} does not contain Mals/USpt (it must be a 1.4.0+ / 1.4.3 RomFS)')
            return _read_romfs_entry(romfs_bin, index, uspt_rel), f'{romfs_bin}:{uspt_rel}'
        if low.endswith(('.nsp', '.xci', '.nsz')):
            resolved_keys = keys if (keys is not None and keys.is_file()) else _default_keys(source, dest)
            if resolved_keys is None or not resolved_keys.is_file():
                raise ValueError('--keys <prod.keys> is required when extracting from a Switch update file')
            ht = hactool or (_default_hactool(dest) if dest else None)
            if ht is None or not ht.is_file():
                raise FileNotFoundError('hactool was not found; pass --hactool <path>')
            return _extract_uspt_from_update(source, resolved_keys, base, ht), source.name
        raise ValueError(f'Unsupported source file: {source.name} (expected .sarc.zs, romfs.bin, .nsp, .xci, .nsz, or a folder)')

    if source.is_dir():
        # 1. Existing 1.4.3 TotK Recomp install or romfs/ directory
        try:
            romfs_bin, idx_json, idx_bin = _resolve_romfs_image(source)
        except FileNotFoundError:
            romfs_bin = None
        if romfs_bin is not None:
            index = _load_romfs_index(idx_json, idx_bin)
            uspt_rel = _find_uspt_in_romfs_index(index)
            if not uspt_rel:
                raise ValueError(f'{source} does not contain Mals/USpt (it must be a 1.4.0+ / 1.4.3 RomFS)')
            return _read_romfs_entry(romfs_bin, index, uspt_rel), f'{romfs_bin}:{uspt_rel}'

        # 2. Unpacked 1.4.3 RomFS or Mals folder
        found = _find_uspt_in_dir(source)
        if found is not None:
            return found.read_bytes(), str(found)
        raise FileNotFoundError(f'No romfs.bin or Mals/USpt.Product.*.sarc.zs found under {source}')

    raise FileNotFoundError(f'Source path does not exist: {source}')


def ptbr_pack_path(dest: Path) -> Path:
    return dest / PTBR_REL


def import_ptbr(
    dest: Path,
    source: Path,
    *,
    keys: Path | None = None,
    base: Path | None = None,
    hactool: Path | None = None,
) -> dict[str, object]:
    """Validate and install 1.4.3 Brazilian Portuguese Mals into a 1.2.1 TotK Recomp install."""
    dest = dest.resolve()
    romfs_bin, idx_json, idx_bin = _resolve_romfs_image(dest)
    dest_index = _load_romfs_index(idx_json, idx_bin)

    if _find_uspt_in_romfs_index(dest_index) is not None:
        raise ValueError(f'{dest} already ships Mals/USpt natively (1.4.3); no 1.2.1 import is needed.')
    if TARGET_MALS_121 not in dest_index:
        raise ValueError(f'{dest} does not contain {TARGET_MALS_121}; only game 1.2.1 installs are supported.')

    zsdic = _read_zsdic(romfs_bin, dest_index)
    base_euen = _parse_sarc(_zstd_decompress(_read_romfs_entry(romfs_bin, dest_index, TARGET_MALS_121), zsdic))

    uspt_raw, src_desc = _load_source_uspt(source, keys=keys, base=base, hactool=hactool, dest=dest)
    try:
        uspt_sarc = _parse_sarc(_zstd_decompress(uspt_raw, zsdic))
    except Exception as e:
        raise ValueError(f'Source {src_desc} is not a valid TotK Zstd/SARC Mals archive compatible with 1.2.1: {e}') from e

    missing_req = [name for name in REQUIRED_MSBT if name not in uspt_sarc]
    if missing_req:
        raise ValueError(f'Archive {src_desc} is missing required MSBT files: {", ".join(missing_req)}')
    missing_from_121 = sorted(set(base_euen) - set(uspt_sarc))
    if missing_from_121:
        raise ValueError(
            f'Archive {src_desc} is missing {len(missing_from_121)} files present in 1.2.1 '
            f'(first: {missing_from_121[0]})'
        )

    out_path = ptbr_pack_path(dest)
    out_path.parent.mkdir(parents=True, exist_ok=True)
    tmp_path = out_path.with_suffix('.zs.tmp')
    tmp_path.write_bytes(uspt_raw)
    os.replace(tmp_path, out_path)

    return {
        'dest': str(out_path),
        'source': src_desc,
        'bytes': len(uspt_raw),
        'files': len(uspt_sarc),
        'shared_with_121': len(set(base_euen) & set(uspt_sarc)),
    }


def remove_ptbr(dest: Path) -> bool:
    """Remove the imported 1.4.3 Brazilian Portuguese archive from a 1.2.1 install. True if removed."""
    dest = dest.resolve()
    out_path = ptbr_pack_path(dest)
    if not out_path.is_file():
        return False
    out_path.unlink()
    for parent in (out_path.parent, dest / 'romfs-pt-br'):
        try:
            parent.rmdir()
        except OSError:
            break
    return True


def _write_status(status_path: Path | None, state: str, message: str) -> None:
    if status_path is None:
        return
    status_path.parent.mkdir(parents=True, exist_ok=True)
    payload = json.dumps({'state': state, 'message': message}, ensure_ascii=True) + '\n'
    tmp = status_path.with_suffix('.tmp')
    tmp.write_text(payload, encoding='utf-8')
    os.replace(tmp, status_path)


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(description='Import 1.4.3 Brazilian Portuguese text into a 1.2.1 TotK Recomp install.')
    ap.add_argument('--dest', type=Path, required=True, help='Path to your 1.2.1 TotK Recomp install folder')
    ap.add_argument('--source', type=Path,
                    help='Path to a 1.4.3 TotK Recomp install, romfs.bin, unpacked 1.4.3 RomFS, USpt.Product.*.sarc.zs, or 1.4.3 update NSP/NSZ/XCI')
    ap.add_argument('--keys', type=Path, help='Path to prod.keys (only needed when --source is a Switch NSP/NSZ/XCI)')
    ap.add_argument('--base', type=Path, help='Optional path to 1.0.0 base game NSP/XCI (fallback if --basefake is not enough)')
    ap.add_argument('--hactool', type=Path, help='Optional path to hactool executable')
    ap.add_argument('--status', type=Path, help='Optional JSON status output path for the in-game menu')
    ap.add_argument('--remove', action='store_true', help='Remove the imported Brazilian Portuguese archive from --dest')
    args = ap.parse_args(argv)

    if args.remove:
        removed = remove_ptbr(args.dest)
        msg = 'Removed romfs-pt-br.' if removed else 'No imported Brazilian Portuguese archive was installed.'
        _write_status(args.status, 'done', msg)
        print(msg)
        return 0

    if not args.source:
        ap.error('--source is required unless --remove is specified')

    _write_status(args.status, 'running', args.source.name)
    try:
        info = import_ptbr(args.dest, args.source, keys=args.keys, base=args.base, hactool=args.hactool)
    except Exception as e:
        _write_status(args.status, 'failed', str(e))
        print(f'ERROR: {e}', file=sys.stderr)
        return 1

    _write_status(args.status, 'done', f"{info['files']} MSBT files")
    print(
        f"Imported Brazilian Portuguese text ({info['bytes']:,} bytes, {info['files']} MSBT files) -> {info['dest']}\n"
        "Next: open F1 -> General -> Game language -> Português (Brasil) (or set lang = pt-BR in totk.ini) and restart.\n"
        "If .tkcl mods such as ZGW are installed, the next launch will automatically re-merge them onto the Portuguese base."
    )
    return 0


if __name__ == '__main__':
    raise SystemExit(main())
