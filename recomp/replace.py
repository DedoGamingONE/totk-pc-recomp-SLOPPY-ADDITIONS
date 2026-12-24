"""Our own C functions in place of whole lifted functions: the generator's side of a `replace` line.

  replace <set> <module> <offset> <original word> <symbol> <signature> [calls=<module>+<offset>[,...]]

(recomp/patches.py loads it; docs/native-functions.md is the guide.) The guest function at <module>+<offset> runs the C
function <symbol> while its set is on. gen.py lifts it as two C functions: f_<addr>, the name every direct call, PLT stub
and dispatch slot uses, tests rt_replace_on[n] and goes on to the bridge rb_<addr> or to fr_<addr>, the lifted body.

This module holds
- the signatures and the bridge C they give (bridge): AAPCS64 argument and result registers, stack arguments, x8;
- the walk over the lifted code a replaced function reaches by direct calls (Graph): the patch sets that touch any of it
  make the replacement step aside (a mod or cheat wins), and what in it cannot run twice keeps the check away;
- the files gen.py writes beside the modules when a table has replace lines: replaced.h (the prototypes our functions are
  compiled against), replace.c (bridges and the table for runtime/replace.c), replace.json (for tools/build_game.py) and,
  with --replace-check, replace_checked.c (copies of the lifted code for runtime/replace_check.c). A table without such
  lines gives none of them.
"""
import json
import re
from collections import namedtuple

SYMBOL = re.compile(r'[A-Za-z_]\w*')
SIGNATURE = re.compile(r'(\w+)\((.*)\)')

# name: (C type, registers it takes, bytes of each, 'x' or 'v')
TYPES = {
    'b8': ('_Bool', 1, 1, 'x'), 'i8': ('int8_t', 1, 1, 'x'), 'u8': ('uint8_t', 1, 1, 'x'),
    'i16': ('int16_t', 1, 2, 'x'), 'u16': ('uint16_t', 1, 2, 'x'),
    'i32': ('int32_t', 1, 4, 'x'), 'u32': ('uint32_t', 1, 4, 'x'),
    'i64': ('int64_t', 1, 8, 'x'), 'u64': ('uint64_t', 1, 8, 'x'), 'ptr': ('void *', 1, 8, 'x'),
    'u64x2': ('nu64x2', 2, 8, 'x'),
    'f32': ('float', 1, 4, 'v'), 'f64': ('double', 1, 8, 'v'), 'v128': ('nv128', 1, 16, 'v'),
    'f32x2': ('nf32x2', 2, 4, 'v'), 'f32x3': ('nf32x3', 3, 4, 'v'), 'f32x4': ('nf32x4', 4, 4, 'v'),
    'f64x2': ('nf64x2', 2, 8, 'v'), 'f64x3': ('nf64x3', 3, 8, 'v'), 'f64x4': ('nf64x4', 4, 8, 'v'),
}
RAW = 'raw'

Replacement = namedtuple('Replacement', 'set module offset word symbol ret args calls native')


class SignatureError(ValueError):
    pass


class ReplaceError(ValueError):
    pass


def parse_signature(text):
    """(result, [arguments]) of a signature; ('raw', []) for a function that takes the Cpu and does its own registers."""
    if text == RAW:
        return RAW, []
    m = SIGNATURE.fullmatch(text)
    if not m:
        raise SignatureError(f'cannot parse the signature {text!r}')
    ret, args = m.group(1), [a for a in m.group(2).split(',') if a]
    if ret not in TYPES and ret not in ('void', 'sret'):
        raise SignatureError(f'unknown result type {ret!r}')
    for i, a in enumerate(args):
        if a not in TYPES and not (a == 'cpu' and i == 0):
            raise SignatureError(f'unknown argument type {a!r}' if a != 'cpu' else 'cpu must be the first argument')
    return ret, args


def signature_text(r):
    return RAW if r.ret == RAW else f'{r.ret}({",".join(r.args)})'


def prototype(r):
    """The C declaration of the replacement's function."""
    if r.ret == RAW:
        return f'void {r.symbol}(Cpu *c);'
    args = ['Cpu *' if a == 'cpu' else TYPES[a][0] for a in r.args]
    if r.ret == 'sret':   # the address of the result, x8, comes first (after the cpu)
        args.insert(1 if r.args[:1] == ['cpu'] else 0, 'void *')
    ret = 'void' if r.ret in ('void', 'sret') else TYPES[r.ret][0]
    return f'{ret} {r.symbol}({", ".join(args) or "void"});'


def argument_places(args):
    """Where AAPCS64 passes each argument: ('cpu',), ('x' or 'v', first register) or ('stack', offset from SP)."""
    out, ngrn, nsrn, nsaa = [], 0, 0, 0
    for a in args:
        if a == 'cpu':
            out.append(('cpu',))
            continue
        _, n, size, kind = TYPES[a]
        used = ngrn if kind == 'x' else nsrn
        if used + n <= 8:
            out.append((kind, used))
            used += n
        else:   # an argument that does not fit closes its registers for the ones after it
            used, total = 8, n * size
            nsaa = (nsaa + 15) & ~15 if size == 16 else nsaa
            out.append(('stack', nsaa))
            nsaa += (total + 7) & ~7
        if kind == 'x':
            ngrn = used
        else:
            nsrn = used
    return out


def read_argument(a, place):
    """C expression that reads one argument (runtime/replace.h ra_*)."""
    if place[0] == 'cpu':
        return 'c'
    ctype, n, size, kind = TYPES[a]
    if place[0] == 'stack':
        return f'RA_STACK(c, {place[1]}, {ctype})'
    if kind == 'x':
        x = f'c->x[{place[1]}]'
        if a == 'b8':
            return f'(uint8_t){x} != 0'
        if a == 'u64x2':
            return f'(nu64x2){{{x}, c->x[{place[1] + 1}]}}'
        return f'({ctype})(uintptr_t){x}' if a == 'ptr' else f'({ctype}){x}'
    read = {4: 'ra_f32', 8: 'ra_f64', 16: 'ra_v128'}[size]
    lanes = [f'{read}(c, {place[1] + i})' for i in range(n)]
    return lanes[0] if n == 1 else f'({ctype}){{{", ".join(lanes)}}}'


def write_result(ret):
    """C statements that put `r` into the result registers."""
    ctype, n, size, kind = TYPES[ret]
    if ret == 'u64x2':
        return 'c->x[0] = r.lo; c->x[1] = r.hi;'
    if ret == 'ptr':
        return 'c->x[0] = (uint64_t)(uintptr_t)r;'
    if kind == 'x':   # a result under 64 bits: extended to a W register, whose write clears the upper half
        wide = 'uint64_t' if size == 8 else 'uint32_t'
        return f'c->x[0] = ({wide})r;'
    write = {4: 'rr_f32', 8: 'rr_f64', 16: 'rr_v128'}[size]
    if n == 1:
        return f'{write}(c, 0, r);'
    return ' '.join(f'{write}(c, {i}, r.{f});' for i, f in enumerate('xyzw'[:n]))


def result_shape(ret):
    """(X registers, bytes of each, V registers, bytes of each) the caller reads: what the check compares."""
    if ret in ('void', 'sret', RAW):
        return 0, 0, 0, 0
    _, n, size, kind = TYPES[ret]
    return (n, size, 0, 0) if kind == 'x' else (0, 0, n, size)


def stack_size(args):
    """Bytes of the caller's frame, from SP, that hold stack arguments."""
    ends = [p[1] + (TYPES[a][1] * TYPES[a][2] + 7 & ~7) for a, p in zip(args, argument_places(args)) if p[0] == 'stack']
    return max(ends, default=0)


def bridge(r, n, addr):
    """The bridge of replacement n: rc_<addr>, the call with the guest's arguments and the result back into the Cpu, and
    rb_<addr>, which f_<addr> goes to. Only result registers change: X19-X29, SP and V8-V15 stay as they were, since
    nothing here writes the Cpu's copies of them."""
    out = [f'static void rc_{addr:x}(Cpu *c) {{']
    if r.ret == RAW:
        out.append(f'    {r.symbol}(c);')
    else:
        args = [read_argument(a, p) for a, p in zip(r.args, argument_places(r.args))]
        if r.ret == 'sret':
            args.insert(1 if r.args[:1] == ['cpu'] else 0, '(void *)(uintptr_t)c->x[8]')
        call = f'{r.symbol}({", ".join(args)});'
        if r.ret in ('void', 'sret'):
            out.append(f'    {call}')
        else:
            out += [f'    {TYPES[r.ret][0]} r = {call}', f'    {write_result(r.ret)}']
    return '\n'.join(out + ['}', f'void RT_LIFTED rb_{addr:x}(CpuB *cb) {{ Cpu *const c = rt_cpu(cb);',
                            f'    if (__builtin_expect(RT_REPLACE_OTHER(c, {n}), 0)) rt_replace_other(c, {n});',
                            f'    else rc_{addr:x}(c);', '}'])


# ------------------------------------------------------------------------------------------------ what it reaches

def impure_word(w):
    """Why the instruction word w cannot run twice on the same input, or None. Another thread, the system or the clock is
    on the other side of each: a second run would do it again or see something else."""
    if w & 0xFFE0001F == 0xD4000001:
        return 'a system call'
    if w & 0x3F000000 == 0x08000000 or w & 0x3F200C00 == 0x38200000:
        return 'a lock or shared counter (atomic access)'
    if w & 0xFFFFF01F == 0xD503201F:
        return 'a wait for another thread' if 1 <= (w >> 5 & 0x7F) <= 5 else None   # yield, wfe, wfi, sev, sevl
    if w & 0xFFFFF000 == 0xD5033000:
        return 'a memory barrier (order with other threads)'
    if w & 0xFFC00000 != 0xD5000000:
        return None
    read, op1, crn, crm, op2 = w >> 21 & 1, w >> 16 & 7, w >> 12 & 15, w >> 8 & 15, w >> 5 & 7
    if w >> 19 & 3 == 1:   # sys: dc zva only writes memory
        return None if (op1, crn, crm, op2) == (3, 7, 4, 1) else 'cache maintenance'
    if (op1, crn) == (3, 14) and op2 in (1, 2):
        return 'a read of the clock'
    if (op1, crn, crm) in ((3, 4, 4), (3, 4, 2)) or read:   # fpcr, fpsr, nzcv; the thread pointers and constants
        return None
    return 'a write to a system register'


class Node(namedtuple('Node', 'module entry end next impure')):
    """One function: next, the functions it reaches by direct branches, calls and falling through; impure, (address, why)
    of the first instruction that cannot run twice, or None."""


class Graph:
    """The functions of the lifted modules and their direct calls, read on demand. mods: {module: Module}, starts:
    {module: sorted absolute starts (numpy)}, plt: {module: {stub: bound function}}, spins: {module: {back-edge: head}},
    leaves: {absolute address: why} of functions whose lifted code a patch set replaces whole (`code` lines), which a
    checked copy does not follow."""

    def __init__(self, mods, starts, plt, spins, leaves=None):
        self.mods, self.starts, self.plt, self.spins, self.leaves = mods, starts, plt, spins, leaves or {}
        self.nodes = {}

    def module_of(self, a):
        return next((n for n, m in self.mods.items() if m.lo <= a < m.hi), None)

    def node(self, entry):
        """The function that starts at entry, or None when no lifted function does."""
        if entry in self.nodes:
            return self.nodes[entry]
        name = self.module_of(entry)
        node = None
        if name is not None:
            starts = self.starts[name]
            i = int(starts.searchsorted(entry))
            if i < len(starts) and int(starts[i]) == entry:
                end = int(starts[i + 1]) if i + 1 < len(starts) else self.mods[name].hi
                node = self.read(name, entry, end)
        self.nodes[entry] = node
        return node

    def read(self, name, entry, end):
        mod, nxt = self.mods[name], []
        impure = None
        for a in range(entry, end, 4):
            w = mod.word(a)
            t = branch_target(w, a)
            if t is not None and not entry <= t < end:
                nxt.append(t)
            why = impure_word(w) or ('a wait for another thread (spin loop)' if a in self.spins.get(name, ()) else None)
            if why and impure is None:
                impure = (a, why)
        if entry in self.plt.get(name, ()):
            nxt.append(self.plt[name][entry])
        last = end - 4
        while last > entry and mod.word(last) in (0xD503201F, 0):   # nop or zero: padding before the next function
            last -= 4
        if end < mod.hi and not ends(mod.word(last)):
            nxt.append(end)
        return Node(name, entry, end, sorted(set(nxt)), impure)

    def reach(self, roots, stop=(), through=lambda node: True):
        """The functions reached from roots, breadth first and roots included, without those in stop; through: whether
        to follow the calls of a function."""
        seen, order, queue = set(stop), [], list(roots)
        while queue:
            nxt = []
            for a in queue:
                if a in seen:
                    continue
                seen.add(a)
                node = self.node(a)
                if node is None:
                    continue
                order.append(node)
                if through(node):
                    nxt += node.next
            queue = nxt
        return order


def ends(w):
    """Whether nothing runs on after w: b, br, ret, brk. A last call that never returns counts as running on, since a
    function start can also lie inside a function (recomp/patches.py `entry`); that only makes the walk go further."""
    return w >> 26 == 5 or w & 0xFFFFFC1F in (0xD61F0000, 0xD65F0000) or w & 0xFFE0001F == 0xD4200000


def branch_target(w, a):
    """Target of a direct branch or call at a, or None."""
    if w & 0x7C000000 == 0x14000000:
        return a + (((w & 0x3FFFFFF) ^ 0x2000000) - 0x2000000 << 2)
    if w & 0xFE000000 == 0x54000000 or w & 0x7E000000 == 0x34000000:
        return a + (((w >> 5 & 0x7FFFF) ^ 0x40000) - 0x40000 << 2)
    if w & 0x7E000000 == 0x36000000:
        return a + (((w >> 5 & 0x3FFF) ^ 0x2000) - 0x2000 << 2)
    return None


COPY_FUNCTIONS = 1000     # checked copies per build, and the instructions in them
COPY_INSNS = 200000


def analyse(table, graph, bases):
    """For each replacement, in table order: {'addr', 'conflicts': [set index], 'refuse': reason or None}; then the
    functions the check has copies of ([Node], by address) and the reached ones it has none of ({address: why}).

    conflicts: the other sets with a word in any function the replaced one reaches by direct calls. Our function does the
    work of all of them, so it would drop such a patch. `calls=` names the functions ours calls back into the game: they
    keep their own patches and are not walked."""
    patched = {}   # {module: {offset: set indices}}
    for source in (table.sites, table.codes):
        for name, alts in source.items():
            for off, a in alts.items():
                patched.setdefault(name, {}).setdefault(off, set()).update(k for k, *_ in a)
    by_addr = {name: sorted(bases[name] + o for o in offs) for name, offs in patched.items() if name in bases}
    results, copies, missing, insns = [], {}, {}, 0
    walks = []     # per replacement: its address, the functions it stands for, those it calls back
    for r in table.replaces:
        addr, calls = bases[r.module] + r.offset, {bases[m] + o for m, o in r.calls}
        walks.append((addr, graph.reach([addr], stop=calls), sorted(calls)))
    # A mod's whole new code of a function: the replacements that stand for the function step aside while it is on, but
    # one that calls the function back does not, and its copy would lack the new code
    for _, own, calls in walks:
        for node in graph.reach(calls, stop={n.entry for n in own}):
            if node.entry in graph.leaves:
                missing[node.entry] = graph.leaves[node.entry]
    for r, (addr, own_nodes, calls) in zip(table.replaces, walks):
        touched = set()
        for node in own_nodes:
            if node.entry != addr and node.entry - bases[node.module] in table.hooks.get(node.module, ()):
                raise ReplaceError(f'{r.symbol} would keep the game from calling {node.module}+'
                                   f'{node.entry - bases[node.module]:#x}, which the runtime watches (a hook line). Call '
                                   'it from the replacement and name it in calls=')
            for a in span(by_addr.get(node.module, ()), node.entry, node.end):
                touched |= patched[node.module][a - bases[node.module]]
        touched.discard(r.set)
        own = graph.node(addr)
        refuse = None
        if own.impure:
            at, why = own.impure
            refuse = f'the game function holds {why} at {own.module}+{at - bases[own.module]:#x}'
        elif r.ret == RAW:
            refuse = 'its signature is raw, so the check does not know its results'
        else:
            for node in graph.reach([addr, *calls], through=lambda n: not n.impure):
                if node.entry in copies or node.entry in missing:
                    continue
                size = (node.end - node.entry) // 4
                if node.impure:
                    at, why = node.impure
                    missing[node.entry] = f'{why} at {node.module}+{at - bases[node.module]:#x}'
                elif len(copies) >= COPY_FUNCTIONS or insns + size > COPY_INSNS:
                    missing[node.entry] = 'more game code than the check copies'
                else:
                    copies[node.entry] = node
                    insns += size
            if addr in missing:
                refuse = f'the check has no copy of the game function: {missing[addr]}'
        results.append({'addr': addr, 'conflicts': sorted(touched), 'refuse': refuse})
    return results, [copies[a] for a in sorted(copies)], missing


def span(addrs, lo, hi):
    from bisect import bisect_left
    return addrs[bisect_left(addrs, lo):bisect_left(addrs, hi)]


# ------------------------------------------------------------------------------------------------ files

CALL = re.compile(r'(?P<ret>__attribute__\(\(musttail\)\) return )?f_(?P<a>[0-9a-f]+)\((?:CPUB\(c\)|c)\);')
PLT = re.compile(r'RT_PLT_DIRECT\(c, f_([0-9a-f]+), (\w+)\);')


def checked_copy(text, entry, copied):
    """The lifted C of the function at entry as its checked copy fk_<entry>: calls reach the other copies, and every
    other way out goes through rt_replace_dispatch, which finds a copy or ends the check (runtime/replace_check.c)."""
    def call(m):
        a, ret = int(m.group('a'), 16), m.group('ret') or ''
        if a in copied:
            return f'{ret}fk_{a:x}(CPUB(c));'
        # one statement for a tail call: the V register syncs of recomp/vlocals.py may stand before it in a block
        return f'c->pc = {a:#x}ull; {ret}rt_replace_dispatch(CPUB(c));'

    def stub(m):
        a = int(m.group(1), 16)
        return f'RT_REPLACE_PLT(c, {f"fk_{a:x}" if a in copied else "rt_replace_dispatch"}, {m.group(2)});'

    text = PLT.sub(stub, text)
    text = CALL.sub(call, text)
    text = text.replace(f'void RT_LIFTED f_{entry:x}(CpuB *cb)', f'void RT_LIFTED fk_{entry:x}(CpuB *cb)')
    text = re.sub(r'\bfb_', 'fbk_', text)
    return re.sub(r'\brt_dispatch\(CPUB\(c\)\)', 'rt_replace_dispatch(CPUB(c))', text)


def header_text(table, header):
    """replaced.h: what our functions are compiled against. build_game.py includes it into each of their files, so a
    definition that differs from its patch line does not compile."""
    lines = [header('the replaced functions\' prototypes'), '#pragma once', '#include "native.h"', '']
    seen = {}
    for r in table.replaces:
        p = prototype(r)
        if seen.setdefault(r.symbol, p) != p:
            raise SignatureError(f'{r.symbol} replaces two functions with different signatures: {seen[r.symbol]} and {p}')
    return '\n'.join(lines + list(dict.fromkeys(seen.values()))) + '\n'


def source_text(table, results, copies, missing, check, header):
    """replace.c: the bridges and the tables of runtime/replace.h."""
    out = [header('bridges to our own functions'), '#include "replace.h"', '#include "replaced.h"', '']
    n = len(table.replaces)
    for i, (r, d) in enumerate(zip(table.replaces, results)):
        out += [f'void RT_LIFTED fr_{d["addr"]:x}(CpuB *cb);', bridge(r, i, d['addr']), '']
        if d['conflicts']:
            out += [f'static const int16_t conflicts_{i}[] = {{{", ".join(map(str, d["conflicts"]))}}};', '']
    out.append('static const RtReplace replaces[] = {')
    for i, (r, d) in enumerate(zip(table.replaces, results)):
        shape = ', '.join(map(str, (*result_shape(r.ret), stack_size(r.args))))
        conflicts = f'conflicts_{i}, {len(d["conflicts"])}' if d['conflicts'] else 'NULL, 0'
        why = d['refuse'] if check else 'this build has no checker (gen.py --replace-check)'
        out.append(f'    {{"{r.symbol}", "{r.module}", {d["addr"]:#x}ull, {r.offset:#x}, {r.set}, fr_{d["addr"]:x}, '
                   f'rc_{d["addr"]:x}, {conflicts}, {json.dumps(why) if why else "NULL"}, {{{shape}}}}},')
    out += ['};', f'uint8_t rt_replace_on[{n}];',
            f'const RtReplace *rt_replace_table(int *n, uint8_t **on) {{ *n = {n}; *on = rt_replace_on; return replaces; }}', '']
    if check:
        out += [f'void RT_LIFTED fk_{c.entry:x}(CpuB *cb);' for c in copies]
        out += ['static const RtReplaceCopy copies[] = {']
        out += [f'    {{{c.entry:#x}ull, fk_{c.entry:x}}},' for c in copies] + ['    {0, NULL}', '};']
        out += ['static const RtReplaceMissing missing[] = {']
        out += [f'    {{{a:#x}ull, {json.dumps(w)}}},' for a, w in sorted(missing.items())] + ['    {0, NULL}', '};']
        out += [f'const RtReplaceCopy *rt_replace_copies(int *n) {{ *n = {len(copies)}; return copies; }}',
                f'const RtReplaceMissing *rt_replace_missing(int *n) {{ *n = {len(missing)}; return missing; }}', '']
    return '\n'.join(out)


def json_text(table, results, check, native, marker):
    """replace.json for tools/build_game.py. native: {'commit', 'sources': [paths below native/]} of gen.py --native."""
    return json.dumps({
        'marker': marker, 'check': bool(check), 'native': native,
        'functions': [{'symbol': r.symbol, 'at': f'{r.module}+{r.offset:#x}', 'signature': signature_text(r),
                       'native': r.native, 'refuse': d['refuse']} for r, d in zip(table.replaces, results)],
    }, indent=1) + '\n'
