# Adapted from LAS Recomp tools/gen.py @ da35b83 (MIT, Copyright (c) 2026 Peiikai).
"""Generate C for the ExeFS modules: function discovery, then parallel emission into chunked C files.

Usage: gen.py --exefs build/extracted/v121/exefs --out generated/v121 [--modules main,subsdk0,sdk] [--jobs N]
              [--limit N] [--chunk-fns N] [--chunk-bytes B] [--big-fn B] [--patches FILE] [--v-locals K [--v-trust]]
              [--no-cache] [--fn-enter-all] [--plugins NSO[,NSO...]] [--no-plt-direct]
              [--native DIR@COMMIT] [--replace-check]

--plugins places a mod's code modules (exlaunch plugins) after sdk as plugin0..N (recomp/layout.py) and lifts them with
the game modules; their DT_INIT and init_array entries are seeds too (Module.init_functions). Without it the output is
what it was before plugins existed.

--plt-direct, on by default, binds each PLT stub of a game module (adrp x16; ldr x17, [x16, #slot]; add x16, x16, #slot;
br x17) to the function its JUMP_SLOT symbol resolves to at lift time, so a call through it jumps straight to that
function when the GOT word the stub loads is that address (runtime/pltdirect.h) instead of going through rt_dispatch.
--no-plt-direct lifts the stubs as plain indirect jumps, byte for byte the output from before the option existed.

Output, under --out:
  layout.h, layout.json        module bases (recomp/layout.py)
  <mod>/<mod>_NNNN.c           one `void f_<addr>(CpuB *cb)` per guest function, about --chunk-bytes of C per file
  <mod>/<mod>_table.c          sorted <mod>_fn_addrs[] / <mod>_fn_ptrs[] / <mod>_fn_count for rt_dispatch
  <mod>/manifest.json          chunk list, function count, statistics and timings
  <mod>/lift_cache.json        per chunk: the key of its inputs, its file's SHA-256, size and mtime, and its results
  <mod>/folded.txt             the module's bytes the generated code took as constants: what the jump tables read at
                               lift time, as module offsets [start, end); tools/exefs_patches.py keeps a mod's data
                               writes off them
  patches.h                    code patch sets for the runtime (recomp/patches.py; no sets without --patches)
  replaced.h, replace.c, replace.json, replace_checked.c, native/
                               our own functions in place of lifted ones (recomp/replace.py); only with `replace` lines

Function discovery runs in this process, vectorised over the module's .text words. Function starts are the module
seeds (.eh_frame_hdr, exported FUNC symbols, RELATIVE relocation targets), every BL target, and code addresses
materialised by ADR or ADRP+ADD (except an ADR that anchors a jump table: one with a `br` in the next 16
instructions, or one an ADD register form uses as its base right after). A function is [start, next start). A direct branch whose target lies outside its
function makes the target a new start, until no new start appears.

Emission runs in worker processes, one chunk per task. Each worker loads the modules itself, lifts one function at a
time and resolves its jump tables (recomp/jumptables.py), so memory per worker does not grow with the module.
Chunks are sized from a per-instruction estimate of the C they produce, so their names and contents only depend on
the input; a chunk whose text did not change is not rewritten and keeps its mtime.

A chunk is not lifted again when its inputs did not change. Its text depends only on the generator (recomp/*.py,
GENERATED_MARKER, the Emitter options), the module (its file, its base, and the function starts discovered from it),
the chunk's number and functions, and the patch sites, spin waits and function hooks inside the chunk's address
range (and whether the patch table has hooks at all, or `hook none`): the per-module caches of recomp/jumptables.py are derived from
the module's bytes and base, and its per-function state is reset for each function. The SHA-256 of all of these is the chunk's key. <mod>/lift_cache.json records the key of each chunk
with the SHA-256, size and mtime of the file it wrote and the results the manifest and folded.txt need, under a
digest of the entry. A chunk whose entry is intact, whose key matches and whose file still has that size, mtime and
hash is reused as it is; any other chunk is lifted. So a rebuild after a change to one cheat lifts only the chunks
holding its sites. --no-cache, or TOTK_LIFT_CACHE=0 in the environment, lifts every chunk.
"""
import argparse
import bisect
import collections
import hashlib
import json
import multiprocessing as mp
import multiprocessing.connection
import os
import re
import shutil
import sys
import time
import traceback
from collections import Counter
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

import numpy as np

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'tools'))
sys.path.insert(0, str(ROOT / 'recomp'))

import hostmem  # noqa: E402
import patches  # noqa: E402
import regs  # noqa: E402
import replace  # noqa: E402
import vlocals  # noqa: E402
from check_content import GENERATED_MARKER  # noqa: E402
from layout import layout, plugin_files, write as write_layout  # noqa: E402
from discover import (checked_starts, discover, estimate_sizes, jump_slots, open_module, partition,  # noqa: E402
                      plt_bindings, plt_stubs, symbol_defs)
from emit import (Emitter, chunk_text, code_copies, fn_head, fn_proto, fname, header, includes, orig_name)  # noqa: E402
from ctext import number as hx  # noqa: E402

def write_if_changed(path, text, wait=True):
    """Returns True if the file was written. An unchanged file keeps its mtime, so the build skips it. A changed one
    is written under a temporary name and renamed into place, so a reader never sees it half written. wait: retry
    the rename while another process holds the file (_retry); without it the first failure raises."""
    data = text.encode()
    try:
        if path.stat().st_size == len(data) and path.read_bytes() == data:
            return False
    except FileNotFoundError:
        pass
    tmp = path.with_name(f'.{path.name}.{os.getpid()}.tmp')
    tmp.write_bytes(data)
    try:
        if wait:
            _retry(os.replace, tmp, path)
        else:
            os.replace(tmp, path)
    except OSError:
        tmp.unlink(missing_ok=True)
        raise
    return True


def _retry(fn, *args):
    """Windows refuses to rewrite or delete a file another process has open or mapped (clang maps its sources, so a
    build running on the output holds them; so can a scanner or an editor). Waits up to 30 s for it."""
    for i in range(120):
        try:
            return fn(*args)
        except OSError as e:
            if i == 119 or isinstance(e, FileNotFoundError):
                raise
            time.sleep(0.25)


# ------------------------------------------------------------------------------------------------ workers

_W = {}  # worker state: 'mods' {name: (path, base)}, 'starts' {name: sorted array}, 'emitters' {name: Emitter},
         # 'reads' {name: [(start, end)]} module bytes read since the last chunk


def _worker_init(mods, starts, table, opts, jobs, plt=None):
    _W['plt'] = plt or {}   # gen.py --plt-direct: {module: {stub: target}}
    _W['jobs'] = jobs
    _W['mods'] = mods
    _W['starts'] = starts
    _W['patches'] = table
    _W['opts'] = opts   # Emitter keyword arguments
    _W['emitters'] = {}
    _W['reads'] = {}


def _emitter(name):
    e = _W['emitters'].get(name)
    if e is None:
        path, base = _W['mods'][name]
        mod = open_module(name, path, base, _W['patches'])
        # Module.read is how the jump tables (recomp/jumptables.py _compiled) read .text and .rodata at lift time: the
        # bytes it returns become part of the generated code, so <mod>/folded.txt lists them
        mod.record_reads(_W['reads'].setdefault(name, []))
        e = _W['emitters'][name] = Emitter(mod, set(_W['starts'][name].tolist()),
                                           _W['patches'].for_module(name, base),
                                           spins=_W['patches'].spins_for(name, base),
                                           hooks=_W['patches'].hooks_for(name, base),
                                           hooks_off=_W['patches'].hooks_off,
                                           picks=_W['patches'].picks_for(name, base),
                                           origs=_W['patches'].origs_for(name, base),
                                           codes=_W['patches'].codes_for(name, base),
                                           tramps=_W['patches'].trampolines_for(name, base),
                                           replaced=_W['patches'].replaced_for(name, base),
                                           plt=_W['plt'].get(name), **_W['opts'])
    return e


def merge_ranges(ranges):
    """Sorted [start, end) ranges with overlapping and touching ones joined."""
    out = []
    for s, e in sorted(ranges):
        if out and s <= out[-1][1]:
            out[-1][1] = max(out[-1][1], e)
        else:
            out.append([s, e])
    return out


def _emit_chunk(task):
    """Worker: write one chunk. Returns its statistics, and the SHA-256, size and mtime of its file for the cache."""
    name, number, path, fns, key = task
    t0 = time.perf_counter()
    # Test hook: a pool wider than this raises the MemoryError a busy machine does, so the retry can be exercised.
    limit = os.environ.get('TOTK_LIFT_TEST_OOM_ABOVE')
    if limit and _W['jobs'] > int(limit) and number % 2 == 1:
        raise MemoryError
    e = _emitter(name)
    e.stats.clear()
    e.unsupported.clear()
    text = chunk_text(name, number, e, fns)
    error, st = None, None
    try:
        written = write_if_changed(Path(path), text)
        st = os.stat(path)
    except OSError as ex:
        written, error = False, f'{path}: {ex}'
    reads = _W['reads'].get(name, [])
    folded = merge_ranges(reads)
    reads.clear()
    return {'module': name, 'number': number, 'file': Path(path).name, 'functions': len(fns), 'bytes': len(text),
            'written': written, 'reused': False, 'error': error, 'seconds': time.perf_counter() - t0,
            'stats': dict(e.stats), 'unsupported': dict(e.unsupported), 'folded': folded, 'key': key,
            'sha256': _sha256(text.encode()), 'size': st.st_size if st else None,
            'mtime_ns': st.st_mtime_ns if st else None}


CRASH_ROUNDS = 3   # how often emit_chunks goes on with half the workers after a crash before it gives up
# connection.wait on Windows takes at most 63 handles
MAX_WORKERS = 60


def _test_crash(number, tries):
    """Test hook: TOTK_LIFT_TEST_CRASH=<chunk>:<kind>:<times> makes the first <times> tries at that chunk fail as a
    faulty PC does: `die` ends the worker process as an access violation does, `raise` raises an error."""
    hook = os.environ.get('TOTK_LIFT_TEST_CRASH')
    if not hook:
        return
    chunk, kind, times = hook.split(':')
    if number == int(chunk) and tries < int(times):
        if kind == 'die':
            os._exit(0xC0000005 - (1 << 32) if os.name == 'nt' else 139)
        raise TypeError('test error')


def _worker(conn, init):
    """Worker process: writes the chunks it receives until the parent sends None or is gone (the pipe closes)."""
    try:
        _worker_init(*init)
        while (job := conn.recv()) is not None:
            task, tries = job
            try:
                _test_crash(task[1], tries)
                answer = 'done', _emit_chunk(task)
            except MemoryError:
                answer = 'memory', None
            except (Exception, SystemExit):
                answer = 'error', traceback.format_exc()
            conn.send(answer)
            if answer[0] != 'done':
                return   # its state may be damaged: the parent takes a new process
    except (EOFError, OSError, KeyboardInterrupt):
        pass


def _exit_text(code):
    """A process exit code, in hex when it is a Windows exception code (0xC0000005: access violation)."""
    return f'0x{code & 0xFFFFFFFF:08X}' if code is not None and not -256 < code < 256 else str(code)


def emit_chunks(pending, jobs, init, plt):
    """Write the chunks of pending on worker processes; yields _emit_chunk's result of each. init, plt: _worker_init's
    arguments around the worker count.

    Not multiprocessing.Pool: when a worker process dies, Pool starts another one but never hands out the lost chunk
    again, so the lift waits for it forever. Here each worker has a pipe of its own, which closes when the process
    ends. Chunk writes are atomic and idempotent, so a lost chunk is simply written again:
    - a worker that died: its exit code is logged and the lift goes on with half the workers, CRASH_ROUNDS times;
    - out of memory: half the workers, down to one;
    - an error in the lifter: once more in a new process. The same chunk failing again is a real error.
    The lines that start with "emit:" are read by installer/steps.py (EMIT_RECOVERED, EMIT_GAVE_UP)."""
    ctx = mp.get_context('spawn')
    todo, tries, failed = collections.deque(pending), Counter(), set()
    active = {}   # connection: (process, its chunk, the worker count when it started)
    target, rounds, recovered = min(jobs, MAX_WORKERS), 0, 0

    def give(conn, proc, crowd):
        task = todo.popleft()
        active[conn] = proc, task, crowd
        try:
            conn.send((task, tries[task[:2]]))
        except OSError:
            pass   # the process is gone: the wait below reports its closed pipe

    def halve():
        # Workers above the target finish their chunk first; failures among them belong to the crowd that is already
        # being reduced, so only a failure of the smaller crowd reduces it again.
        nonlocal target
        if len(active) >= target:
            return False
        target = max(1, target // 2)
        return True

    try:
        while todo or active:
            while todo and len(active) < target:
                conn, theirs = ctx.Pipe()
                proc = ctx.Process(target=_worker, args=(theirs, (*init, target, plt)), daemon=True)
                try:
                    proc.start()
                except OSError:   # it died while it was being sent its data; the wait below reports it
                    if proc.pid is None:
                        raise
                theirs.close()   # so that the pipe closes with the process
                give(conn, proc, target)
            for conn in mp.connection.wait(list(active)):
                proc, task, crowd = active.pop(conn)
                file = Path(task[2]).name
                try:
                    kind, value = conn.recv()
                except Exception:   # the pipe closed, or what came through it is damaged
                    proc.join(5)
                    if proc.is_alive():
                        proc.kill()
                        proc.join()
                    kind, value = 'died', _exit_text(proc.exitcode)
                if kind == 'done':
                    yield value
                    if todo and len(active) < target:
                        give(conn, proc, crowd)
                        continue
                    try:
                        conn.send(None)
                    except OSError:
                        pass
                    conn.close()
                    continue
                conn.close()
                todo.appendleft(task)
                tries[task[:2]] += 1
                if kind == 'memory':
                    if crowd == 1:   # started when no other worker was wanted
                        raise MemoryError(f'{file}: out of memory with one worker')
                    if halve():
                        print(f'emit: out of memory with {crowd} workers, retrying with {target}', file=sys.stderr, flush=True)
                elif kind == 'died':
                    recovered += 1
                    print(f'emit: a worker process crashed with exit code {value} while it wrote {file}',
                          file=sys.stderr, flush=True)
                    if halve():
                        rounds += 1
                        if rounds > CRASH_ROUNDS:
                            raise SystemExit(f'emit: gave up: worker processes keep crashing, the last one with exit '
                                             f'code {value} in {file}')
                        print(f'emit: retrying with {target}', file=sys.stderr, flush=True)
                else:
                    print(value, file=sys.stderr, flush=True)
                    if task[:2] in failed:
                        raise SystemExit(f'{file}: failed twice: {value.strip().splitlines()[-1]}')
                    failed.add(task[:2])
                    recovered += 1
                    print(f'emit: {file} failed; trying it again in a new process', file=sys.stderr, flush=True)
        if recovered:
            print(f'emit: recovered from {recovered} failure{"s" if recovered != 1 else ""} that did not repeat',
                  file=sys.stderr, flush=True)
    finally:   # after an error, or a cancel: the workers still running are of no use
        for conn, (proc, *_) in active.items():
            proc.kill()
            conn.close()


# ------------------------------------------------------------------------------------------------ driver

def table_text(name, addrs, extra=None, plt=None, stand_ins=()):
    """<mod>_table.c: the function starts and their C; extra {address: C function name} adds entries of functions
    lifted elsewhere (a plugin's trampoline reaching the unpatched copy of a game function, recomp/patches.py `orig`).
    plt: [(GOT slot, bound function)] of a --plt-direct lift's bound stubs, as <mod>_plt_bound[] and
    <mod>_plt_bound_count for the boot check (runtime/dispatch.c rt_plt_check).
    stand_ins: addresses that get a C function of their own but no table entry (--pre-init-plugins, main())."""
    extra = extra or {}
    names = {a: fname(a) for a in addrs if a not in extra}
    names.update(extra)
    addrs = sorted(names)
    lines = [header(f'{name} function table'), '#include "cpu.h"\n\n']
    lines += [f'{fn_proto(names[a])}\n' for a in addrs]
    lines.append(f'\nconst uint64_t {name}_fn_addrs[] = {{\n')
    lines.append(',\n'.join(hx(a) for a in addrs))
    lines.append(f'\n}};\nconst LiftedFn {name}_fn_ptrs[] = {{\n')
    lines.append(',\n'.join(names[a] for a in addrs))
    lines.append(f'\n}};\nconst uint64_t {name}_fn_count = {len(addrs)};\n')
    if plt:
        lines.append(f'\nconst uint64_t {name}_plt_bound[] = {{\n')
        lines.append(',\n'.join(f'{hx(g)}, {hx(t)}' for g, t in plt))
        lines.append(f'\n}};\nconst uint64_t {name}_plt_bound_count = {len(plt)};\n')
    for a in sorted(stand_ins):
        lines.append(f'\n{fn_head(fname(a))}\n    c->pc = {hx(a)};\n    rt_dispatch(CPUB(c));\n}}\n')
    return ''.join(lines)


def folded_text(name, ranges):
    """<mod>/folded.txt: the module offsets [start, end) of the bytes the jump tables read at lift time, in hex."""
    lines = [f'# {GENERATED_MARKER}: {name} bytes the generated code took as constants (jump tables), module offsets '
             f'[start, end), generated by recomp/gen.py from game code. Do not edit or commit.']
    lines += [f'{s:x} {e:x}' for s, e in ranges]
    return '\n'.join(lines) + '\n'


def remove_stale(moddir, name, nchunks, errors):
    """Delete chunks an earlier run wrote beyond this run's count, and temporary files an interrupted run left."""
    pat = re.compile(re.escape(name) + r'_(\d{4})\.c')
    removed = 0
    for p in moddir.iterdir():
        m = pat.fullmatch(p.name)
        if (m and int(m.group(1)) >= nchunks) or (p.name.startswith('.') and p.name.endswith('.tmp')):
            try:
                _retry(p.unlink)
                removed += 1
            except OSError as ex:
                errors.append(f'{p}: {ex}')
    return removed


# ------------------------------------------------------------------------------------------------ lift cache

CACHE_FILE = 'lift_cache.json'
CACHE_VERSION = 1   # raise when the cache's format or the meaning of its key changes
# Per-chunk results the cache keeps beside the key: what the manifest, folded.txt and the reuse check need.
CACHED = ('functions', 'bytes', 'stats', 'unsupported', 'folded', 'sha256', 'size', 'mtime_ns')


def _sha256(data):
    return hashlib.sha256(data).hexdigest()


def _key(*parts):
    """SHA-256 of JSON-encodable parts."""
    return _sha256(json.dumps(parts, separators=(',', ':')).encode())


def generator_key(opts):
    """Key of everything the chunk text depends on besides the module and the patches: the generator's sources
    (recomp/*.py, not the patch tables beside them), the marker in each header, the Emitter options, the Python
    version that runs them."""
    srcs = [[p.name, _sha256(p.read_bytes())] for p in sorted((ROOT / 'recomp').glob('*.py'))]
    return _key('gen', CACHE_VERSION, list(sys.version_info[:2]), GENERATED_MARKER, sorted(opts.items()), srcs)


def module_key(gen_key, name, path, base, starts):
    """Key of one module's inputs: the generator, the module's file and base, and the function starts discovered
    from them (they decide which branches become direct calls)."""
    return _key(gen_key, name, _sha256(Path(path).read_bytes()), base, _sha256(starts.tobytes()))


def in_span(addrs, lo, hi):
    """The addresses of the sorted list addrs in [lo, hi)."""
    return addrs[bisect.bisect_left(addrs, lo):bisect.bisect_left(addrs, hi)]


def chunk_key(mod_key, number, fns, patched, site_addrs, spins, spin_addrs, hook_addrs, picks=None, origs=None,
              codes=None, tramps=None, plt=None, replaced=None, hooks_off=False):
    """Key of one chunk: its module, number (in its header) and functions, and the patch sites (set index and
    replacement words, @page resolved, so the patch page is in them), the pick index and values of its contested
    sites, spin waits and hooked functions inside its address range; hook_addrs None (FN_ENTER in every function) keys
    apart from an empty list, and hooks_off (FN_ENTER_OFF) from both. Every input of the chunk text that is not in generator_key or module_key must be added
    here, with a case in tests/lift_cache_test.py."""
    lo, hi = fns[0][0], fns[-1][1]
    in_chunk = in_span(site_addrs, lo, hi)
    sites = [[a, [[k, [list(w) if isinstance(w, tuple) else w for w in words]] for k, words in patched[a]]]
             for a in in_chunk]
    hooks = None if hook_addrs is None else in_span(hook_addrs, lo, hi)
    contested = [[a, picks[a][0], sorted(picks[a][1].items())] for a in in_chunk if a in (picks or {})]
    parts = [mod_key, number, fns, sites, [[b, spins[b]] for b in in_span(spin_addrs, lo, hi)], hooks, contested]
    copies = [e for e, _ in fns if e in (origs or ())]
    if copies:   # none: the key it had before plugins
        parts.append(copies)
    written = [[a, list(map(list, codes[a]))] for a in in_span(sorted(codes or ()), lo, hi)]
    if written:   # none: the key it had before `code` lines
        parts.append(written)
    tp = [[a, list(tramps[a])] for a in in_span(sorted(tramps or ()), lo, hi)]
    if tp:   # none: the key it had before `trampoline` lines
        parts.append(tp)
    bound = [[a, plt[a]] for a in in_span(sorted(plt or ()), lo, hi)]
    if bound:   # gen.py --plt-direct; none: the key it had before the option
        parts.append(['plt', bound])
    ours = [[a, replaced[a]] for a in in_span(sorted(replaced or ()), lo, hi)]
    if ours:   # none: the key it had before `replace` lines
        parts.append(['replace', ours])
    if hooks_off:
        parts.append('hook none')
    return _key(*parts)


def _entry_check(file, entry):
    """Digest of a cache entry: its chunk file name, key and results. The results go into the manifest and folded.txt
    as they are, so a changed value in the cache file must not be taken (tools/exefs_patches.py --folded keeps a
    mod's data writes off the folded bytes)."""
    return _key(file, entry['key'], [entry[k] for k in CACHED])


def load_cache(moddir):
    """{chunk file name: entry} from <mod>/lift_cache.json: the entries whose digest matches; empty when the file is
    missing or unreadable."""
    try:
        data = json.loads((moddir / CACHE_FILE).read_text())
        if data.get('version') != CACHE_VERSION or not isinstance(data.get('chunks'), dict):
            return {}
        out = {}
        for file, e in data['chunks'].items():
            try:
                if e['check'] == _entry_check(file, e):
                    out[file] = e
            except (KeyError, TypeError):
                pass
        return out
    except (OSError, ValueError, AttributeError):
        return {}


def _intact(path, entry):
    """True when the file at path still is the one the entry recorded: same size and mtime, then same SHA-256 (a bit
    flipped in a kept file would otherwise stay forever, as tools/build_game.py check_objects says of objects)."""
    try:
        st = path.stat()
        if st.st_size != entry['size'] or st.st_mtime_ns != entry['mtime_ns']:
            return False
        return _sha256(path.read_bytes()) == entry['sha256']
    except (OSError, KeyError, TypeError):
        return False


def reuse(tasks, caches):
    """The results of the tasks whose chunk can be reused: its recorded key equals the task's and its file is intact.
    The files are hashed on threads (hashlib releases the GIL), about 1 GB in all for the three modules."""
    cands = []
    for name, number, path, fns, key in tasks:
        e = caches.get(name, {}).get(Path(path).name)
        if e is not None and e['key'] == key:
            cands.append((name, number, Path(path), key, e))
    with ThreadPoolExecutor(min(16, os.cpu_count() or 4)) as ex:
        ok = list(ex.map(lambda c: _intact(c[2], c[4]), cands))
    out = []
    for (name, number, path, key, e), good in zip(cands, ok):
        if good:
            out.append({'module': name, 'number': number, 'file': path.name, 'written': False, 'reused': True,
                        'error': None, 'seconds': 0.0, 'key': key, **{k: e[k] for k in CACHED}})
    return out


def cache_text(name, results):
    """<mod>/lift_cache.json for this run's chunks; a chunk that could not be written gets no entry. Keys keep their
    order (no sort_keys), so a reused chunk's `unsupported` merges into the census as it did when it was lifted."""
    chunks = {}
    for r in results:
        if not r['error'] and r['size'] is not None:
            e = {'key': r['key'], **{k: r[k] for k in CACHED}}
            chunks[r['file']] = {**e, 'check': _entry_check(r['file'], e)}
    return json.dumps({'module': name, 'marker': GENERATED_MARKER, 'version': CACHE_VERSION, 'chunks': chunks},
                      separators=(',', ':')) + '\n'


REPLACE_FILES = ('replaced.h', 'replace.c', 'replace_checked.c', 'replace.json')


def write_replacements(out, table, native, check, plugins, paths, starts_abs, plt, opts):
    """The files of the table's `replace` lines (recomp/replace.py) and native/, the sources gen.py --native took; without
    such lines the ones an earlier run left go."""
    keep = set()
    if native:
        native.write(out / 'native')
    else:
        shutil.rmtree(out / 'native', ignore_errors=True)
    if table.replaces:
        mods, emitters = {}, {}
        for name, (path, base) in paths.items():
            if name not in plugins:   # a plugin's code is no part of a game function: a call into it leaves the copies
                mods[name] = open_module(name, path, base, table)
        bases = {n: b for n, (_, b) in paths.items()}
        leaves = {a: 'new code from a mod' for n, m in mods.items()
                  for a in code_copies(table.codes_for(n, bases[n]), starts_abs[n].tolist())}
        graph = replace.Graph(mods, starts_abs, plt, {n: table.spins_for(n, bases[n]) for n in mods}, leaves)
        try:
            results, copies, missing = replace.analyse(table, graph, bases)
            prototypes = replace.header_text(table, header)
        except (replace.ReplaceError, replace.SignatureError) as e:
            raise SystemExit(f'replace: {e}') from None
        texts = {'replaced.h': prototypes,
                 'replace.c': replace.source_text(table, results, copies, missing, check, header),
                 'replace.json': replace.json_text(table, results, check, native and native.record(), GENERATED_MARKER)}
        if check:
            copied, body, picks = {c.entry for c in copies}, [], False
            for c in copies:
                e = emitters.get(c.module)
                if e is None:
                    b = bases[c.module]
                    e = emitters[c.module] = Emitter(mods[c.module], set(starts_abs[c.module].tolist()),
                                                     table.for_module(c.module, b), hooks=set(),
                                                     picks=table.picks_for(c.module, b), plt=plt.get(c.module),
                                                     **{**opts, 'fn_enter_all': False})
                body.append(replace.checked_copy(e.function(c.entry, c.end), c.entry, copied))
            protos = ''.join(f'{fn_proto(f"fk_{a:x}")}\n' for a in sorted(copied))
            texts['replace_checked.c'] = (
                header('copies of lifted functions for TOTK_REPLACE_CHECK') + includes(opts['v_locals'])
                + '#include "replace_dispatch.h"\n\nextern uint8_t rt_patch_on[], rt_patch_pick[];\n' + protos + '\n'
                + '\n\n'.join(body) + '\n')
        for name, text in texts.items():
            write_if_changed(out / name, text)
            keep.add(name)
        for r, d in zip(table.replaces, results):
            others = ', '.join(table.sets[k][0] for k in d['conflicts'][:6]) + (' ...' if len(d['conflicts']) > 6 else '')
            print(f'replace: {r.symbol} for {r.module}+{r.offset:#x}, set {table.sets[r.set][0]}'
                  + (f'; steps aside for {len(d["conflicts"])} sets ({others})' if others else '')
                  + (f'; no check: {d["refuse"]}' if check and d['refuse'] else ''), file=sys.stderr, flush=True)
    for name in REPLACE_FILES:
        if name not in keep:
            (out / name).unlink(missing_ok=True)


# Peak memory of one emit worker on 1.4.3 is 1.3 GiB (1.5 GiB with margin); the parent holds about 0.7 GiB.
WORKER_MEM = 1536 << 20
MEM_SHARE = 0.8  # of the free memory the workers may take, the rest is for the system and other programs


def pick_jobs(requested):
    """Worker count and the reason for it: --jobs if given, else the CPU count capped by the free memory."""
    if requested:
        return requested, '--jobs'
    env = os.environ.get('TOTK_LIFT_JOBS', '').strip()
    if env:
        try:
            if int(env) >= 1:
                return int(env), 'TOTK_LIFT_JOBS'
        except ValueError:
            pass
        print(f'ignoring TOTK_LIFT_JOBS={env!r}: not a positive integer', file=sys.stderr, flush=True)
    cpus = os.cpu_count() or 4
    free = hostmem.available_ram()
    if free is None:
        return cpus, f'{cpus} CPUs, free memory unknown'
    by_mem = max(1, int(free * MEM_SHARE) // WORKER_MEM)
    return min(cpus, by_mem), f'{cpus} CPUs, {free / 2**30:.1f} GiB free memory allows {by_mem}'


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument('--exefs', type=Path, required=True)
    ap.add_argument('--out', type=Path, required=True)
    ap.add_argument('--modules', default='main,subsdk0,sdk', help='modules to lift (default main,subsdk0,sdk and every '
                                                                  '--plugins module)')
    ap.add_argument('--plugins', default='', help='comma-separated plugin NSOs (exefs/subsdk* of a mod), in mod load '
                                                   'order: lifted as plugin0..N after sdk')
    ap.add_argument('--jobs', type=int, help='emit workers (default: by free memory and CPU count)')
    ap.add_argument('--limit', type=int, default=0, help='emit only the first N functions of each module')
    ap.add_argument('--chunk-fns', type=int, default=3000, help='functions per chunk at most')
    ap.add_argument('--chunk-bytes', type=int, default=3000000, help='estimated bytes of C per chunk')
    ap.add_argument('--big-fn', type=int, default=300000, help='estimated bytes of C from which a function gets '
                                                               'its own chunk')
    ap.add_argument('--patches', type=Path, help='code patch table (recomp/patches.py)')
    ap.add_argument('--reg-locals', type=int, default=regs.LOCALS,
                    help=f'guest registers per function kept in C locals (recomp/regs.py; default {regs.LOCALS}, 0: none)')
    ap.add_argument('--no-callee-saved-trust', action='store_true',
                    help='reload X19-X29 and SP after every call too, instead of trusting AAPCS64 (slower; for '
                         'telling a broken callee from a generator bug)')
    ap.add_argument('--v-locals', type=int, default=vlocals.LOCALS,
                    help='V registers per function kept in C locals that clang holds in XMM registers, the most used '
                         f'ones (recomp/vlocals.py; default {vlocals.LOCALS}, 0: all in the Cpu)')
    ap.add_argument('--v-trust', action='store_true',
                    help='with --v-locals: do not reload V8-V15 after a call (AAPCS64: the callee preserves their low '
                         '64 bits)')
    ap.add_argument('--fn-enter-all', action='store_true',
                    help='FN_ENTER (runtime/cpu.h) in every function, also with hook lines in the patch table '
                         '(recomp/patches.py `hook`): a whole-game function-entry profile')
    ap.add_argument('--plt-direct', action=argparse.BooleanOptionalAction, default=True,
                    help='bind each PLT stub of a game module to the function its JUMP_SLOT resolves to, so the call '
                         'jumps there directly while the GOT holds that address (runtime/pltdirect.h); on by default, '
                         '--no-plt-direct lifts the stubs as plain indirect jumps through rt_dispatch')
    ap.add_argument('--no-cache', action='store_true',
                    help=f'lift every chunk, also those whose inputs match <mod>/{CACHE_FILE} (it is written anew); '
                         'so does the environment variable TOTK_LIFT_CACHE=0')
    ap.add_argument('--pre-init-plugins', action='store_true',
                    help='lift plugin modules from their pre-init NSO files and omit RT_PLUGIN_* from patches.h, '
                         'while keeping game modules\' sites, codes, entries and orig copies from --patches '
                         '(used by installer/steps.py Lift so main keeps its lift cache and compiled objects across '
                         'the plugin service build)')
    ap.add_argument('--native', metavar='DIR@COMMIT',
                    help='take our own functions from one commit of a native repository (tools/native_source.py, '
                         'docs/native-functions.md): its replace/*.txt for this game version, its src/ and include/')
    ap.add_argument('--replace-check', action='store_true',
                    help='with replace lines: also write what TOTK_REPLACE_CHECK needs to run a replacement and the '
                         'lifted function on the same input (runtime/replace_check.c); for test builds')
    args = ap.parse_args()
    # The installer's lift step passes no --no-cache; the environment reaches it, as TOTK_LIFT_JOBS does (pick_jobs)
    no_cache = ('--no-cache' if args.no_cache else
                'TOTK_LIFT_CACHE=0' if os.environ.get('TOTK_LIFT_CACHE', '').strip() == '0' else None)
    opts = {'reg_locals': args.reg_locals, 'callee_saved': not args.no_callee_saved_trust, 'v_locals': args.v_locals,
            'v_trust': args.v_trust, 'fn_enter_all': args.fn_enter_all}
    if args.plt_direct:   # only when on: a --no-plt-direct lift keys its chunks as before the option existed
        opts['plt_direct'] = True
    gen_key = generator_key(opts)

    t0 = time.perf_counter()
    plugins = [Path(p) for p in args.plugins.split(',') if p]
    mods = layout(args.exefs, plugins)
    files = plugin_files(plugins)
    write_layout(mods, args.out, files)
    native = None
    if args.native:
        import native_source
        native = native_source.load(args.native, args.exefs / 'main')
    table = patches.load(args.patches, mods, native and native.table) if args.patches or native else patches.Table()
    unlifted = sorted({r.module for r in table.replaces} - set(args.modules.split(',')))
    if unlifted:
        raise SystemExit(f'replace lines for {", ".join(unlifted)}, which --modules leaves out (a plugin function cannot be '
                         'replaced)')
    if args.pre_init_plugins:
        table.for_pre_init_plugins(files)
    # The hook sites of the previous run's plugin block call stubs a plugin's init writes, which the pre-init image does
    # not have. The table file of the plugin defines a stand-in for each, so that main's chunks link unchanged. None
    # runs: the block's set is off in the service run, and a call would stop in rt_dispatch with the stub's address.
    stub_calls = table.calls_into(files) if args.pre_init_plugins else {}
    write_if_changed(args.out / 'patches.h', patches.header_text(table, GENERATED_MARKER))
    want = args.modules.split(',') + list(files)
    unknown = set(want) - {n for n, _, _ in mods}
    if unknown:
        raise SystemExit(f'not in {args.exefs}: {", ".join(sorted(unknown))}')

    paths, starts_abs, info, tasks = {}, {}, {}, []
    pending_keys = []   # (estimate, name, number, path, fns, chunk_key arguments), keyed once PLT bindings are known
    stubs, slots, defs = {}, {}, {}   # gen.py --plt-direct inputs per module
    for name, base, _ in mods:
        if name not in want:
            continue
        t = time.perf_counter()
        path = Path(files[name][0]) if name in files else args.exefs / name
        mod = open_module(name, path, base, table, plugin=name in files)
        patches.check(table, mod, name)
        starts, dstats = discover(mod)
        est = estimate_sizes(mod, starts)
        n = len(starts) if not args.limit else min(args.limit, len(starts))
        ends = np.append(starts[1:], mod.hi)
        chunks = partition(est[:n], args.chunk_fns, args.chunk_bytes, args.big_fn)
        moddir = args.out / name
        moddir.mkdir(parents=True, exist_ok=True)
        extra = table.orig_entries(name, {n: b for n, b, _ in mods})
        if extra:   # a trampoline reaches another function's unpatched copy, not a lift of its own words
            keep = ~np.isin(starts, np.array(sorted(extra), dtype=starts.dtype))
            starts, est = starts[keep], est[keep]
            n = len(starts) if not args.limit else min(args.limit, len(starts))
            ends = np.append(starts[1:], mod.hi)
            chunks = partition(est[:n], args.chunk_fns, args.chunk_bytes, args.big_fn)
        start_set = checked_starts(name, base, starts, extra, table)
        mkey = module_key(gen_key, name, path, base, starts)
        if table.plugin_inputs(name):
            mkey = _key(mkey, table.plugin_inputs(name), _sha256(Path(table.plugins[name]['image']).read_bytes()))
        patched, spins, picks = table.for_module(name, base), table.spins_for(name, base), table.picks_for(name, base)
        codes = table.codes_for(name, base)
        tramps = table.trampolines_for(name, base)
        origs = table.origs_for(name, base)
        bad = sorted(origs - start_set)
        if bad:
            raise SystemExit(f'{args.patches}: orig {", ".join(hex(a) for a in bad)} is no function start of {name}')
        replaced = table.replaced_for(name, base)
        bad = sorted(set(replaced) - set(starts[:n].tolist()))
        if bad:
            raise SystemExit(f'{name}: {", ".join(f"{table.replaces[replaced[a]].symbol} replaces {name}+{a - base:#x}" for a in bad)}'
                             ', which is no function start')
        site_addrs, spin_addrs = sorted(patched), sorted(spins)
        hooks = None if args.fn_enter_all else table.hooks_for(name, base)
        stray = sorted(set(hooks or ()) - start_set)
        if stray:
            raise SystemExit(f'{args.patches}: hook {", ".join(f"{name}+{a - base:#x}" for a in stray)} is no function '
                             f'start of {name}')
        hook_addrs = None if hooks is None else sorted(hooks)
        for number, (i0, i1) in enumerate(chunks):
            fns = list(zip(starts[i0:i1].tolist(), ends[i0:i1].tolist()))
            pending_keys.append((int(est[i0:i1].sum()), name, number, str(moddir / f'{name}_{number:04d}.c'), fns,
                                 (mkey, number, fns, patched, site_addrs, spins, spin_addrs, hook_addrs, picks, origs,
                                  codes, tramps)))
        if args.plt_direct:
            defs[name] = symbol_defs(mod)
            if name not in files:   # a plugin's imports bind to host observers (runtime/loader.c resolve)
                stubs[name] = plt_stubs(mod, start_set)
                slots[name] = jump_slots(mod)
        paths[name] = (str(path), base)
        starts_abs[name] = starts
        info[name] = {'base': base, 'lo': mod.lo, 'hi': mod.hi, 'emitted': starts[:n].tolist(), 'extra': extra,
                      'chunks': len(chunks), 'discover': dstats, 'discover_seconds': time.perf_counter() - t,
                      'moddir': moddir, 'replaced': replaced}
        print(f'{name}: {dstats["functions"]} functions ({dstats["seeds"]} seeds, {dstats["rounds"]} rounds), '
              f'{len(chunks)} chunks, discovery {time.perf_counter() - t:.1f}s', file=sys.stderr, flush=True)
        del mod, start_set

    plt = {}
    if args.plt_direct:
        every = set().union(*(set(a.tolist()) for a in starts_abs.values()))
        order = [n for n, _, _ in mods]
        for name in stubs:
            plt[name] = plt_bindings(stubs[name], slots[name], defs, order, every)
            info[name]['plt'] = (len(stubs[name]), len(plt[name]))
            info[name]['plt_pairs'] = [(g, plt[name][s]) for s, g in stubs[name] if s in plt[name]]
            print(f'{name}: {len(plt[name])} of {len(stubs[name])} PLT stubs bound', file=sys.stderr, flush=True)
    write_replacements(args.out, table, native, args.replace_check, files, paths, starts_abs, plt, opts)
    for est_sum, name, number, path, fns, kargs in pending_keys:
        tasks.append((est_sum, (name, number, path, fns, chunk_key(*kargs, plt=plt.get(name),
                                                                          replaced=info[name]['replaced'],
                                                                          hooks_off=table.hooks_off))))

    # Largest chunks first, so the pool does not end on a long tail.
    tasks.sort(key=lambda t: -t[0])
    results = {name: [] for name in info}
    folded = {name: [] for name in info}
    done_at, errors = {}, []
    t_emit = time.perf_counter()
    jobs, why = pick_jobs(args.jobs)
    pending = [t for _, t in tasks]
    reused = [] if no_cache else reuse(pending, {name: load_cache(d['moddir']) for name, d in info.items()})
    for r in reused:
        results[r['module']].append(r)
        folded[r['module']] += r['folded']
    skip = {(r['module'], r['number']) for r in reused}
    pending = [t for t in pending if (t[0], t[1]) not in skip]
    emitted = len(reused)
    print(f'reusing {len(reused)} of {len(tasks)} chunks (inputs unchanged), {time.perf_counter() - t_emit:.1f}s'
          if not no_cache else f'lifting every chunk ({no_cache})', file=sys.stderr, flush=True)
    if reused or not pending:
        # installer/steps.py EMITTED reads these lines for its progress bar: the reused chunks count as done, and a
        # run with nothing to lift still reaches M/M
        print(f'emitted {emitted}/{len(tasks)} chunks, 0s', file=sys.stderr, flush=True)
    if len(pending) < jobs:
        jobs, why = max(1, len(pending)), f'{len(pending)} chunk{"s" if len(pending) != 1 else ""} to lift'
    if pending:
        print(f'emitting with {jobs} worker{"s" if jobs != 1 else ""} ({why})', file=sys.stderr, flush=True)
        for r in emit_chunks(pending, jobs, (paths, starts_abs, table, opts), plt):
            results[r['module']].append(r)
            folded[r['module']] += r['folded']
            if r['error']:
                errors.append(r['error'])
            done_at[r['module']] = time.perf_counter() - t_emit
            emitted += 1
            if emitted % 200 == 0 or emitted == len(tasks):
                print(f'emitted {emitted}/{len(tasks)} chunks, {time.perf_counter() - t_emit:.0f}s',
                      file=sys.stderr, flush=True)

    for name, d in info.items():
        rs = sorted(results[name], key=lambda r: r['number'])
        moddir = d['moddir']
        stats, unsupported = Counter(), Counter()
        for r in rs:
            stats.update(r['stats'])
            unsupported.update(r['unsupported'])
        t = time.perf_counter()
        table_written = write_if_changed(moddir / f'{name}_table.c', table_text(
            name, d['emitted'], {t: orig_name(f) for t, f in d['extra'].items()}, d.get('plt_pairs'),
            {d['base'] + o for o in stub_calls.get(name, ())} - set(d['emitted'])))
        write_if_changed(moddir / 'folded.txt', folded_text(name, merge_ranges(folded[name])))
        removed = remove_stale(moddir, name, d['chunks'], errors)
        manifest = {
            'module': name,
            'marker': GENERATED_MARKER,
            'base': f'{d["base"]:#x}',
            'text': [f'{d["lo"]:#x}', f'{d["hi"]:#x}'],
            'function_count': len(d['emitted']),
            'chunks': [r['file'] for r in rs],
            'table': f'{name}_table.c',
            'chunk_info': [{'file': r['file'], 'functions': r['functions'], 'bytes': r['bytes'],
                            'seconds': round(r['seconds'], 2),
                            # instructions of its all-label functions (tools/build_game.py NO_PGSO)
                            **({'entries': n} if (n := r['stats'].get('all_label_entries', 0)) else {})} for r in rs],
            'stats': {
                **d['discover'],
                'emitted_functions': stats['functions'],
                'instructions': stats['instructions'],
                'jump_tables': stats['jump_tables'],
                'jump_table_targets': stats['jump_table_targets'],
                'all_label_fallbacks': stats['all_label_fallbacks'],
                'br_dispatch': stats['br_dispatch'],
                'traps': stats['traps'],
                'patched_sites': stats['patched_sites'],
                'local_flag_functions': stats['local_flag_functions'],
                'flag_reads_direct': stats['flag_reads_direct'],
                'flag_reads_packed': stats['flag_reads_packed'],
                'flag_entry_functions': stats['flag_entry_functions'],
                'flag_entry_reads': stats['flag_entry_reads'],
                'flag_reads_after_call': stats['flag_reads_after_call'],
                'flag_publishing_exits': stats['flag_publishing_exits'],
                'fcmp_bcond_direct': stats['fcmp_bcond_direct'],
                'spin_gates': stats['spin_gates'],
                'unsupported': stats['unsupported'],
                'external_branches': stats['external_branches'],
                'external_calls': stats['external_calls'],
                'c_bytes': sum(r['bytes'] for r in rs),
                'largest_chunk_bytes': max((r['bytes'] for r in rs), default=0),
                'chunks_written': sum(r['written'] for r in rs) + table_written,
                'chunks_reused': sum(r['reused'] for r in rs),
                'stale_chunks_removed': removed,
                **{k: v for k, v in sorted(stats.items()) if k.startswith('v_')},   # --v-locals only
                **{k: stats[k] for k in ('code_copies', 'code_constant_branches') if stats[k]},   # `code` lines only
            },
            'unsupported_census': dict(unsupported.most_common(50)),
            # --plt-direct only: the module's PLT stubs and those bound to a lifted function
            **({'plt_stubs': d['plt'][0], 'plt_bound': d['plt'][1], 'plt_direct': stats['plt_direct']}
               if 'plt' in d else {}),
            'timings': {
                'discover_s': round(d['discover_seconds'], 2),
                'emit_wall_s': round(done_at.get(name, 0.0), 2),
                'emit_worker_s': round(sum(r['seconds'] for r in rs), 2),
                'table_s': round(time.perf_counter() - t, 2),
            },
        }
        write_if_changed(moddir / 'manifest.json', json.dumps(manifest, indent=1) + '\n')
        # The cache goes last, after every output it describes. It only saves time, so a failed write warns and the
        # lift still succeeds, without waiting for a holder of the file: the previous cache stays, and its entries
        # for the chunks this run rewrote no longer match their files' size, mtime and hash. A run stopped before
        # here leaves it the same way.
        try:
            write_if_changed(moddir / CACHE_FILE, cache_text(name, rs), wait=False)
        except OSError as ex:
            print(f'{name}: {CACHE_FILE} not written, the next lift reuses less: {ex}', file=sys.stderr, flush=True)
        s = manifest['stats']
        print(f'{name}: {s["emitted_functions"]} functions, {len(rs)} chunks ({s["chunks_reused"]} reused), '
              f'{s["c_bytes"] / 1e6:.0f} MB of C, '
              f'{s["jump_tables"]} jump tables, {s["all_label_fallbacks"]} all-label fallbacks, '
              f'{s["br_dispatch"]} br via dispatch, {s["traps"]} traps ({s["unsupported"]} unsupported)',
              file=sys.stderr)
    print(f'total {time.perf_counter() - t0:.0f}s', file=sys.stderr)
    if errors:
        print(f'{len(errors)} files could not be written or removed (held open by another process?):',
              file=sys.stderr)
        for e in errors:
            print(f'  {e}', file=sys.stderr)
        return 1
    return 0


if __name__ == '__main__':
    sys.exit(main())
