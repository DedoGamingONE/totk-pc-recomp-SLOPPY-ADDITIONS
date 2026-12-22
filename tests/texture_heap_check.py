"""Exercise the actual texture allocator class calculations with the two local ExeFS directories."""
from pathlib import Path
import struct
import sys

from unicorn import Uc, UC_ARCH_ARM64, UC_MODE_ARM
from unicorn.arm64_const import UC_ARM64_REG_X0

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'recomp'))
import gen


def check(version, exefs):
    mods = gen.layout(exefs)
    table = gen.patches.load(ROOT / 'recomp' / f'patches-v{version}.txt', mods)
    main = gen.open_module('main', exefs / 'main', mods[0][1], table)
    gen.patches.check(table, main, 'main')
    # Straight-line regions ending just before the list access. Registers hold
    # the primary row and secondary bin, except for 1.2.1's combined address.
    if version == 143:
        paths = [
            (0x2efae8, 0x2efb28, 22, 17, 18),
            (0x2f01d8, 0x2f01f8, 10, 10, 12),
            (0x2f0484, 0x2f04a4, 9, 11, 10),
            (0x2f07f0, 0x2f0810, 9, 11, 10),
            (0x2f0bb8, 0x2f0be0, 10, 10, 11),
            (0x2f0d34, 0x2f0d58, 9, 11, 10),
            (0x2f0e80, 0x2f0ea4, 10, 9, 10),
            (0x2f11b8, 0x2f11dc, 10, 9, 10),
            (0xccd6c8, 0xccd6f4, 8, 12, 11),
        ]
    else:
        paths = [(0x81671c, 0x816754, None, 9, None), (0x8169ac, 0x8169e8, None, 12, None)]
    for start, end, src, row, col in paths:
        words = []
        for pc in range(start, end, 4):
            sites = table.sites['main'].get(pc)
            words.extend(sites[0][1] if sites else [main.word(main.base + pc)])
        code = struct.pack(f'<{len(words)}I', *words)
        cpu = Uc(UC_ARCH_ARM64, UC_MODE_ARM)
        cpu.mem_map(0x1000, 0x2000)
        cpu.mem_write(0x1000, code)
        for size in [32, 63, 64, 4096, 6864 << 20, 16848 << 20, 21 << 30] + [
                (1 << bit) + delta for bit in range(30, 35) for delta in (-1, 0, 1)]:
            for reg, value in [(0, 0), (1, 0x2000), (10, 58), (13, 58), (18, 58)]:
                cpu.reg_write(UC_ARM64_REG_X0 + reg, value)
            if src is None:
                cpu.mem_write(0x2020, struct.pack('<Q', size))
            else:
                cpu.reg_write(UC_ARM64_REG_X0 + src, size)
            cpu.emu_start(0x1000, 0x1000 + len(code))
            key = min(size, (1 << (34 if version == 143 else 32)) - 1)
            first = key.bit_length() - 6
            second = (key >> first) & 31
            actual = cpu.reg_read(UC_ARM64_REG_X0 + row)
            if col is not None:
                actual = actual * 256 + cpu.reg_read(UC_ARM64_REG_X0 + col) * 8
            assert actual == first * 256 + second * 8, (hex(start), size, actual, first, second)
            if src == 22:
                assert cpu.reg_read(UC_ARM64_REG_X0 + src) == size
    # texplace: the first site computes pool A + pool B + 24 MiB, the second negates w2 (reverse alloc).
    size_at, align_at, align_off = (0xeb29d4, 0xeb2a54, 0x50) if version == 121 else (0xccc418, 0xccc498, 0)
    from unicorn.arm64_const import UC_ARM64_REG_X2, UC_ARM64_REG_X8, UC_ARM64_REG_X21
    w1 = table.sites['main'][size_at][0][1]
    c1 = Uc(UC_ARCH_ARM64, UC_MODE_ARM)
    c1.mem_map(0x1000, 0x2000)
    c1.mem_write(0x1000, struct.pack(f'<{len(w1)}I', *w1))
    c1.reg_write(UC_ARM64_REG_X21, 0x2000)
    c1.mem_write(0x2018, struct.pack('<2Q', 16 << 30, 64 << 20))
    c1.emu_start(0x1000, 0x1000 + 4 * len(w1))
    assert c1.reg_read(UC_ARM64_REG_X0) == (16 << 30) + (64 << 20) + (24 << 20)
    w2 = table.sites['main'][align_at][0][1]
    c2 = Uc(UC_ARCH_ARM64, UC_MODE_ARM)
    c2.mem_map(0x1000, 0x2000)
    c2.mem_write(0x1000, struct.pack(f'<{len(w2)}I', *w2))
    c2.reg_write(UC_ARM64_REG_X8, 0x2000)
    c2.mem_write(0x2000 + align_off, struct.pack('<I', 0x1000))
    c2.emu_start(0x1000, 0x1000 + 4 * len(w2))
    assert c2.reg_read(UC_ARM64_REG_X2) == (0x100000000 - 0x1000)
    print(f'{version}: {len(paths)} allocator paths passed')


if __name__ == '__main__':
    check(121, Path(sys.argv[1]))
    check(143, Path(sys.argv[2]))
