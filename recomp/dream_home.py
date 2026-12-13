"""Lift the user's Dream Home Limit++ 2.0 module. No Switch loader or mod bytes ship here."""
import hashlib
import os
import struct
import sys
from collections import OrderedDict
from pathlib import Path

import numpy as np

from lifter import Lifter
from module import Module
from nso import Nso

BUILDS = {
    '9b4e43650501a4d4489b4bbfdb740f26af3cf850': ('1.2.1', 0x1b299ec),
    '277178b7dba1b6d4949a84778d4abc58b31b34f5': ('1.4.3', 0x218e008),
}
SHA = '16b38f397eef3e894120b0ad0d7bea112e6d76ecf2f4dfcb6fb6f4be64224d60'
SIZE = 0x13000
TEXT = 0x67e8


def initialize(blob, version, base, main):
    """Run only the pinned module's two constructors and installer in isolated guest memory.
    Record each InstallHook and give it a stable address for the original function.
    """
    if hashlib.sha256(blob).hexdigest() != SHA:
        raise ValueError('Expected houselimit.wxlm from Dream Home Limit++ 2.0')
    from unicorn import Uc, UC_ARCH_ARM64, UC_MODE_ARM, UC_HOOK_CODE
    from unicorn.arm64_const import UC_ARM64_REG_SP, UC_ARM64_REG_LR, UC_ARM64_REG_X0, UC_ARM64_REG_PC

    api = base + SIZE
    stop = api + 0x100
    uc = Uc(UC_ARCH_ARM64, UC_MODE_ARM)
    uc.mem_map(base, SIZE + 0x11000)
    uc.mem_write(base, blob[0x90:0xae78])
    for where, value in struct.iter_unpack('<II', blob[0xae78:0xb690]):
        target = base + value if where >> 24 == 5 else api + 4 * value
        uc.mem_write(base + (where & 0xffffff), struct.pack('<Q', target))
    uc.mem_write(api + 0x200, version.encode() + b'\0')
    hooks = {}
    config = b'rooms = 128\n'

    def imported(cpu, pc, size, user):
        index = (pc - api) // 4
        x, y = (cpu.reg_read(UC_ARM64_REG_X0 + i) for i in range(2))
        if index == 1:  # ResolveTarget
            result = main + x if x else 0
        elif index == 2:  # InstallHook
            result = api + 0x400 + 4 * len(hooks)
            hooks[x] = (y, result)
        elif index == 7:  # ModReadFile
            cpu.mem_write(y, config)
            result = len(config)
        else:
            result = {3: 0, 4: 1, 5: api + 0x200, 6: 1}[index]
        cpu.reg_write(UC_ARM64_REG_X0, result)
        cpu.reg_write(UC_ARM64_REG_PC, cpu.reg_read(UC_ARM64_REG_LR))

    uc.hook_add(UC_HOOK_CODE, imported, begin=api, end=api + 28)
    for entry in (0x5d30, 0x67b4, 0):
        uc.reg_write(UC_ARM64_REG_SP, api + 0x11000)
        uc.reg_write(UC_ARM64_REG_LR, stop)
        uc.emu_start(base + entry, stop, count=1000000)
        if uc.reg_read(UC_ARM64_REG_PC) != stop:
            raise ValueError('Dream Home installer did not return')
    image = bytes(uc.mem_read(base, SIZE))
    if len(hooks) != 32 or struct.unpack_from('<I', image, 0xa308)[0] != 128:
        raise ValueError('Incomplete Dream Home installation')
    return image, hooks


class HouseModule(Module):
    """Flat WXL image. The hook callbacks are the exported entry points."""
    def __init__(self, base, image, hooks):
        self.plugin = True
        self.name = 'dream_home'
        self.base = self.lo = base
        self.hi = base + TEXT
        self.image = image
        self.words = np.frombuffer(image, dtype='<u4', count=TEXT // 4)
        self.lifter = Lifter(base, 'c')
        self._cache = OrderedDict()
        self.callbacks = [target for target, _ in hooks.values()]

    def seeds(self):
        return [self.base, *self.callbacks]


def resolve_module(path, exefs):
    """Locate the user-supplied houselimit.wxlm module without shipping any mod bytes."""
    candidates = []
    env = os.environ.get('TOTK_DREAM_HOME_MODULE', '').strip()
    if env:
        candidates.append(Path(env))
    candidates.append(Path(path))
    candidates.append(Path(exefs).parent / 'mods' / 'dream-home' / 'houselimit.wxlm')
    for candidate in candidates:
        if candidate.is_file():
            return candidate
    return None


def generate(gen, path, exefs, mods, table):
    """Use the unused tail of main's aligned slot. Branches reach the same guest
    addresses for direct calls and for the mod's saved function pointers.
    """
    mod_path = resolve_module(path, exefs)
    if mod_path is None:
        return ''
    nso = Nso(str(exefs / 'main'))
    if nso.build_id not in BUILDS:
        return ''
    version, ui = BUILDS[nso.build_id]
    main = table.bases['main']
    base = table.page + 0x1000
    api = base + SIZE
    if (len(mods) < 2 or api + 0x1000 > mods[1][1] or nso.u32(ui) != 0x528001e1
            or ui in table.sites.get('main', {})):
        raise ValueError('Dream Home layout or UI instruction mismatch')
    try:
        image, hooks = initialize(mod_path.read_bytes(), version, base, main)
    except ImportError:
        print(f'Dream Home: skipping {mod_path} (unicorn is not installed in this Python environment)', file=sys.stderr)
        return ''
    mod = HouseModule(base, image, hooks)
    starts = [base + 4 * int(i) for i in gen.discover(mod)[0]]
    emitter = gen.Emitter(mod, set(starts), reg_locals=0, v_locals=0, hooks=set())
    code = gen.chunk_text(mod.name, 0, emitter, list(zip(starts, starts[1:] + [mod.hi])))
    if emitter.unsupported:
        raise ValueError(f'Unsupported Dream Home instructions: {emitter.unsupported}')
    k = len(table.sets)
    table.sets.append(('dream_home', 'TOTK_DREAM_HOME', 0))
    sites = table.sites.setdefault('main', {})
    table.house_originals = set(hooks)
    declarations, bindings = [], []
    for address, (callback, original) in hooks.items():
        off = address - main
        if not 0 <= off < nso.text[1] or off in sites or callback not in starts:
            raise ValueError(f'Invalid or conflicting Dream Home hook at {off:#x}')
        branch = 0x14000000 | ((callback - address) >> 2)
        sites[off] = [(k, [branch], nso.u32(off))]
        declarations.append(f'void {gen.orig_name(address)}(Cpu *);')
        bindings.append(f'    rt_register_host({original:#x}ull, {gen.orig_name(address)});')
    # Write is used once for the room counter. Lift the immediate ahead of time.
    sites[ui] = [(k, [0x52801001], 0x528001e1)]
    for address in starts:
        bindings.append(f'    rt_register_host({address:#x}ull, {gen.fname(address)});')
    data = '\n'.join('    "' + ''.join(f'\\x{x:02x}' for x in image[i:i+32]) + '"'
                     for i in range(TEXT, len(image.rstrip(b"\0")), 32))
    return code + '\n'.join(declarations) + f"""
#include "dispatch.h"
static void house_resolve(Cpu *c) {{ if (c->x[0]) c->x[0] += {main:#x}ull; }}
static void house_write(Cpu *c) {{ c->x[0] = 1; }}
static void house_log(Cpu *c) {{ rt_log("Dream Home: %.511s", (const char *)c->x[0]); }}
static void house_init(void) {{
    static const unsigned char data[] =
{data};
    if (!plat_mem_commit({base:#x}ull, {SIZE:#x})) rt_fatal("Dream Home allocation failed");
    memcpy((void *){base+TEXT:#x}ull, data, sizeof data - 1);
    rt_register_host({api:#x}ull, house_write);
    rt_register_host({api+4:#x}ull, house_resolve);
    rt_register_host({api+12:#x}ull, house_log);
{chr(10).join(bindings)}
}}
"""

def import_mod(archive):
    """Import just the checked module from the author's ZIP or the TKCL inside it."""
    import io
    import zipfile
    from pathlib import Path

    member = 'romfs/WiiXLaunch/mods/houselimit.wxlm'
    with zipfile.ZipFile(archive) as outer:
        if member in outer.namelist():
            blob = outer.read(member)
        else:
            tkcl, = [f for f in outer.infolist() if f.filename.lower().endswith('.tkcl') and f.file_size < 4000000]
            with zipfile.ZipFile(io.BytesIO(outer.read(tkcl))) as inner:
                blob = inner.read(member)
    if hashlib.sha256(blob).hexdigest() != SHA:
        raise ValueError('Expected Dream Home Limit++ 2.0')
    path = Path(__file__).resolve().parents[1] / 'build/dream-home/houselimit.wxlm'
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_bytes(blob)
    print(f'Imported {path}. Run the lift and build again to include the toggle.')


if __name__ == '__main__':
    import argparse
    parser = argparse.ArgumentParser(description=import_mod.__doc__)
    parser.add_argument('archive')
    import_mod(parser.parse_args().archive)
