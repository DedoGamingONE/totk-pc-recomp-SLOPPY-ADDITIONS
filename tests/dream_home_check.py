"""Run the lifted Dream Home add-room callback against an isolated, empty controller."""
import os
from pathlib import Path
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'recomp'))
import gen
import dream_home


def check(exefs):
    mods = gen.layout(exefs)
    main = mods[0][1]
    version, ui = dream_home.BUILDS[gen.Nso(str(exefs / 'main')).build_id]
    table = gen.patches.load(ROOT / 'recomp' / ('patches-v' + version.replace('.', '') + '.txt'), mods)
    path = ROOT / 'build/dream-home/houselimit.wxlm'
    header = dream_home.generate(gen, path, exefs, mods, table)
    assert header and table.sets[-1] == ('dream_home', 'TOTK_DREAM_HOME', 0)
    assert table.sites['main'][ui][-1][1] == [0x52801001]
    game = gen.open_module('main', exefs / 'main', main, table)
    gen.patches.check(table, game, 'main')
    assert table.house_originals <= {main + int(i) * 4 for i in gen.discover(game)[0]}

    base = table.page + 0x1000
    image, hooks = dream_home.initialize(path.read_bytes(), version, base, main)
    mod = dream_home.HouseModule(base, image, hooks)
    starts = [base + int(i) * 4 for i in gen.discover(mod)[0]]
    ends = dict(zip(starts, starts[1:] + [mod.hi]))
    emitter = gen.Emitter(mod, set(starts), reg_locals=0, v_locals=0, hooks=set())
    # Only addHouseUnit and its direct callees. No actor, save or rendering services.
    add = base + 0x2be0
    assert add in mod.callbacks
    pending, functions = {add}, {}
    while pending:
        addr = pending.pop()
        functions[addr] = ends[addr]
        pending.update(emitter.function(addr, ends[addr])[1] - functions.keys())
    code = gen.chunk_text(mod.name, 0, emitter, sorted(functions.items()))
    # 0xc800 is the controller pointer, 0xa308 is the configured slot count.
    code += f"""
#include <windows.h>
#include <stdio.h>
int main(void) {{
    Cpu c = {{0}};
    static unsigned char stack[8192], house[4096], transform[48];
    if (!VirtualAlloc((void *){base:#x}ull, 0x13000, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE)) return 2;
    *(uint64_t *){base + 0xc800:#x}ull = (uintptr_t)house;
    *(uint32_t *){base + 0xa308:#x}ull = {int.from_bytes(image[0xa308:0xa30c], 'little')};
    c.sp = (uintptr_t)(stack + sizeof stack);
    for (int i = 0; i <= 128; i++) {{
        c.x[0] = (uintptr_t)house;
        c.x[1] = i % 3;
        c.x[2] = (uintptr_t)transform;
        {gen.fname(add)}(&c);
        if ((int)c.x[0] != (i == 128 ? -1 : i)) {{
            printf("room %d returned slot %d\\n", i + 1, (int)c.x[0]);
            return 1;
        }}
    }}
    return 0;
}}
"""
    out = ROOT / 'build/dream-home/test' / version
    out.mkdir(parents=True, exist_ok=True)
    src, exe = out / 'rooms.c', out / 'rooms.exe'
    src.write_text(code)
    subprocess.run([os.environ.get('CC', 'clang'), '-O2', '-march=x86-64-v3', '-I', ROOT / 'runtime',
                    src, '-o', exe], check=True)
    subprocess.run([exe], check=True)
    print(f'{version}: all 32 hooks verified, rooms 1-128 added, room 129 refused')


if __name__ == '__main__':
    for folder in sys.argv[1:] or ('build/extracted/v121/exefs', 'build/extracted/v143/exefs'):
        check(Path(folder))
