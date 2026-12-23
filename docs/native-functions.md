# Replacing a game function with our own C

The lifted game runs its functions as translated ARM64 code. This page explains how to let a C function of ours run in
place of one of them, how to compare the two, and what that comparison leaves open.

This repository holds only the machinery. The replacements themselves, with the names, data layouts and logic of game
functions, live in a separate native repository, which a build takes at one named commit.

## What happens

- A `replace` line names a game function, our C function and its signature. `recomp/gen.py` then emits the lifted function
  twice over: `f_<address>`, the name every call uses, only picks a version; `fr_<address>` holds the whole lifted code.
- Direct calls, PLT stubs and calls through pointers all go to `f_<address>`, so all of them reach the replacement.
- A generated bridge (`rb_<address>` in `replace.c`) reads the arguments from the game's registers and stack, calls our
  function and puts the result back. `X19`-`X29`, `SP` and `D8`-`D15` are untouched, as the calling convention asks.
- Each line belongs to a patch set. Its switch decides which version runs, so one build can run either.
- A table without `replace` lines gives the same generated C, byte for byte, as before the feature existed.

## Adding one

1. In the native repository, write the function in `src/` and its headers in `include/`:

   ```c
   #include "native.h"

   uint32_t my_checksum(void *data, uint32_t size) { ... }
   ```

   Guest addresses are host addresses, so a pointer argument can be used as it is. A pointer is `void *` in the
   definition: every file is compiled with the prototypes of the `replace` lines, and one that differs stops the build.

2. List it in `replace/<version>.txt`. There is one such file per game version, since addresses differ:

   ```text
   buildid main <build id of this version's main>
   set checksum TOTK_CHECKSUM_NATIVE 0
   replace checksum main 12340 d10083ff my_checksum u32(ptr,u32)
   ```

   `set` is the set's name, its environment variable and its state at start (`0`: off). `replace` takes the set, the
   module, the function's offset, the instruction word it starts with, our function and the signature.

3. Commit, then lift with that commit and build as usual (`build_game.py` finds the rest in the lift's output):

   ```powershell
   python recomp\gen.py <usual arguments> --native path\to\native@<commit hash>
   ```

   Without `--native`, nothing changes. These stop the build with a message: no table for this game version, another build
   id, another first instruction, an address that is no function, a listed function no source defines.

4. Start the game with the set's environment variable at `1`. The log says `replace: ... ours` for each function that runs.

### Signatures

`<result>(<argument>,...)`, without spaces.

| Type | C | Passed in |
| --- | --- | --- |
| `b8` `i8` `u8` `i16` `u16` `i32` `u32` `i64` `u64` | `_Bool`, `int8_t`, ... | one X register |
| `ptr` | `void *` | one X register |
| `u64x2` | `nu64x2` (`lo`, `hi`) | two X registers: a struct of 9 to 16 bytes |
| `f32` `f64` | `float`, `double` | one V register |
| `f32x2` `f32x3` `f32x4` `f64x2` `f64x3` `f64x4` | `nf32x3` (`x`, `y`, `z`), ... | one V register per member: a struct of floats |
| `v128` | `nv128` | one whole V register |

- Arguments past the registers are read from the stack, as AAPCS64 places them.
- A result can also be `void`, or `sret`: a larger struct whose address the caller passes in `X8`. Our function then gets
  that address as an extra first `void *` argument.
- `cpu` as the first argument passes the `Cpu *`, which a function needs to call back into the game.
- `raw` instead of a signature: the function takes only the `Cpu *` and reads and writes the registers itself.

### Calling the game

```c
uint32_t my_visit(Cpu *c, void *list, uint64_t fn) { ... rt_native_call_x(c, fn, 1, item) ... }
```

`rt_native_call_x` (`runtime/native.h`) passes up to eight whole numbers and returns `X0`; `rt_native_call` calls with the
registers as they stand. Name the functions called this way on the line, `calls=main+<offset>[,main+<offset>]`. They keep
their own patches and replacements. `rt_replace_lifted` (`runtime/replace.h`) runs the lifted version of a function and of
everything below it, for a replacement that hands some inputs back.

## Mods and cheats win

A replacement does the work of the lifted function and of every function that one calls directly. When another patch set
that is on changes an instruction in any of those, a mod's function hook included, our version would silently drop that
change. So it steps aside: the lifted version runs, patch and all, and the log says
`replace: ... steps aside: <set> patches it`. This follows switches made during play. Functions in `calls=` are left out
of it, since our version still calls them.

The port's own patch sets count too. When one that is on by default touches the function, the replacement never runs; the
lift prints the sets each replacement steps aside for.

Two things are outside this rule: a function reached only through a pointer (name it in `calls=` if ours calls it), and a
mod that writes to the game's code or data by other means than the patch table.

## The check

```powershell
python recomp\gen.py <usual arguments> --native path\to\native@<commit hash> --replace-check
```

A build from that lift can run both versions on every call. `TOTK_REPLACE_CHECK=1` checks every replacement,
`TOTK_REPLACE_CHECK=<set>[,<set>]` those of some sets; `TOTK_REPLACE_CHECK_EVERY=<n>` takes only every n-th call after the
first 256. It is slow, and such a build is for testing, not for players.

For each call the lifted version runs first, with every memory write recorded. The writes are taken back, ours runs on the
same input, and the two are compared: the result, the registers a function must keep, and every byte either of them wrote.
The game always continues with the lifted version's outcome, so a wrong replacement cannot harm the run.

| Log line `replace check: ...` | Meaning |
| --- | --- |
| `<name>: 1000 calls compared, 0 different, ...` | the running total, at 1, 10, 100, ... calls |
| `<name> DIFFERS at call 12: ...` | the first difference of that call, with its arguments and caller |
| `... unstable` | the lifted version did not agree with itself either: another thread changed its input |
| `a call is not compared: ...` | that call did something that cannot be done twice, and why |

Some functions are never run twice. The log says `replace: ... is not checked:` with the reason:

- the game function itself holds a system call, a lock or other atomic access, a memory barrier, a clock read or a wait;
- its signature is `raw`;
- our source calls something whose memory writes the check cannot see, such as `malloc` or a system function.

Of the host functions the port puts in place of the game's imports, the check follows only `memcpy`: the real one runs
once, in the lifted version, and its writes are compared. A call that reaches any other host function is not compared.

When only a function further down holds such a thing, the check goes ahead and gives up on just the calls that reach it.

### What a clean check does not prove

- It covers the inputs that occurred. A path the game never took in that run is untested, so play what the function is for.
- Calls that were not compared are not covered. Read their number in the totals.
- What the port's `memcpy` does besides copying: it first fetches what the GPU wrote to the source. The C `memcpy` in our
  source does not, and the check cannot tell, as the lifted version has fetched it already. A function that may copy data
  the GPU writes has to call the game's `memcpy` (`rt_native_call`).
- Speed: both versions run under the recorder, so time the function in a normal build.
- Reads: a read of memory the lifted version does not touch is not reported, unless it changes the outcome or crashes.
- Order and timing of writes. Another thread that reads the memory without a lock could see a different order. The check
  also takes writes back for a moment, which a thread polling a plain flag could notice.
- Registers a function may change by convention. If hand-written game code relies on one after the call, the check does
  not see it. It does report a lifted function that breaks the convention itself.
- Differences in struct padding are reported although no code may care; what is written to the function's own stack frame
  is not compared.
- An endless loop or a crash in our function ends the run. That is a failure too, only without a tidy message.

## Rules for our functions

- Same answer bit for bit. The sources are compiled without fused multiply-add; use `fma()` where the game does.
- No blocking and no long work: the game's scheduler does not interrupt our code.
- No state of their own between calls, or the check stops them: only the game's memory.
- C with the exact prototype, not `static`.

## Where it lives

`recomp/replace.py` (signatures, bridge, which functions one reaches), `recomp/patches.py` (`replace`, `buildid`),
`tools/native_source.py` (the commit), `tools/native_build.py` (compile and symbol checks), `runtime/replace.c` (switches,
stepping aside), `runtime/replace_check.c` (the check). `tests/replace_test.py` runs all of it on a made-up game.
