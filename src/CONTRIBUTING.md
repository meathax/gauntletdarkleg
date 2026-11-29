# Decompiling into `src/`: rules for parallel work

Read this, `src/README.md`, `src/include/gdl_fp.h` and
`tools/decomp_verify/README.md` before writing a function.

## 1. Claim before you start

`docs/symbols/claims.csv` lists every module (address range in link order)
with its owner and status. Take a module whose status is `free` by writing
your agent name and `in progress` in your **final report**; your claims row
itself lives in your module folder (`dv_claims.csv`, section 8), and
`claims.csv` is generated from the folders (`docs/symbols/scripts/build_derived.py`;
agents do not edit the generated file). Work only
inside your claimed range. A function outside it that you need is called
through `gdl_guest_call` (section 5), not decompiled on the side.

Statuses: `free`, `in progress`, `done` (every function of the range is in
`decompiled.csv` with `verified=yes` and grade A, or grade C with accepted
waivers; see section 4), `not planned` (stays recompiled or
becomes a host service: libc, Glide, DCS driver, OS, fsys, IOASIC, operator
screens).

## 2. Files and names

- One folder per subsystem, one header per folder: `src/libm/gdl_libm.h`,
  `src/math/gdl_math.h`, `src/engine/gdl_engine.h`, `src/game/gdl_game.h`,
  `src/os/gdl_os.h`. A new module of game logic gets a new `.c` file named
  after the module in `docs/symbols/modules.csv` (`src/game/camera.c`).
- Function names are the names in `docs/symbols/master_symbols.csv`. If you
  find a better name, use it in your header (the table is generated from the
  names in `src/`) and list it in your folder's `proposed_master_symbols.csv`;
  `build_derived.py` reports every address where a proposed name and the
  table differ, and two modules proposing different names for one address. Library routines that collide with the host C library are prefixed
  `gdl_`.
- Every function has a comment that starts with its original address
  (`/* 0x800A47F0`) and says what it does, not how it was found.
- Structures come from `src/include/gdl_structs.h`. Add a field only with the
  code that proves it, mark it `[C]` or `[I]`, and keep the compile-time
  offset assertions. Do not invent a second definition of a structure in a
  module header.
- Globals: `#define G_NAME 0x8021....u` in the module header with a comment
  giving type and meaning, accessed with `GVAR(type, G_NAME)`. Pointers stored
  in guest memory are `gaddr`; convert with `GPTR`.
- No behaviour changes. An original bug is kept and commented.

## 3. Floating point

- The game runs with **FCR31 = 0x01000F01** after start-up: **round toward
  zero**, flush-to-zero, traps enabled for Invalid, Divide-by-zero, Overflow
  and Underflow. (The value at boot is 0x01000E00, round to nearest; the
  harness tests both modes, three cases in four in round-toward-zero.)
  Readable C never sets a rounding mode itself: the caller's mode applies,
  as on the original.
- Single precision; `double` is 32-bit in this executable.
- Multiply-add is product first, then add: write `a * b + c` and never let
  the compiler fuse it (`gdl_fp.h` turns contraction off; build flags
  `-ffp-contract=off -fno-fast-math -frounding-math`).
- Keep the operand grouping of the original: `x + y + z` is `(x + y) + z`.
- Sign of zero: `-(a * b - c)` (NMSUB) is not `c - a * b`; `0 < x ? x : -x`
  is not `fabsf`.
- Comparisons: write the comparison the original makes (`a <= b` versus
  `!(b < a)` differ for NaN, which traps anyway, but keep the direction).
- Constants: use the hexadecimal bit pattern (through a `from_bits` helper)
  whenever the decimal literal is not obviously exact.
- Float to int is truncation (`(int32_t)x`) only where the original uses
  `trunc.w.s`; `cvt.w.s` follows the rounding mode.
- NaN arithmetic and trapping cases are outside the verified domain.

## 4. What "verified" requires, and the grade

`verified=yes` in the ledger means only: the function passes every pass of the
ledger run with full instruction coverage (waived instructions aside). How
much that pass is worth is the **grade**, which the ledger shows next to it.
A module is `done` only when all its functions are grade A, or grade C with
waivers the coordinator has accepted. Grade B is unfinished work.

The clauses:

1. **Two seeds.** `decomp_verify` reports PASS with the standard seed and with
   seed 777 at `--cases-pct 300`. The second-seed pass repeats the generated
   cases with other inputs; it is required to find **no difference** in them,
   and its coverage is reported but not gated (`--coverage-not-gated`).
   Coverage is judged over all passes, which in practice means the main pass:
   it contains the generated cases of the standard seed and every fixture
   case. A function whose paths only fixtures reach (`MBInitTree` 800ac1e4:
   its heap path needs a captured state, so generated cases alone execute 47 of
   86 instructions) therefore passes clause 1 when its generated cases agree in
   both seeds and clause 2 through the main pass. The ledger column
   `second_seed_300pct` then reads `pass (generated-case coverage 47/86)`. A
   difference found by the second seed still fails the function.
2. **Coverage gate.** Every instruction of the original was executed by a
   compared case (generated or fixture). An instruction that cannot be reached
   under the verification model needs a `DV_WAIVE` with the reason.
3. **Inputs.** The tool decides which rule applies: a function is a
   *structure walker* when the original, in any compared case, uses as the
   base of a load or store a pointer that it read from memory (other than its
   own stack frame and stack arguments), in itself or in a callee. Everything
   else is *leaf arithmetic*.
   - leaf arithmetic: a generator with edge cases (ties at every comparison,
     zeros of both signs, aliasing of inputs and outputs) and at least 20,000
     compared generated cases; or the fixture rule below;
   - structure walker, and any test without a generator: at least 50 compared
     fixture cases (exact and open-bus together) from at least two different
     snapshots, plus perturbed cases (`--perturb 2`); a generator in addition
     where one can be written. Generated cases alone are never enough for a
     walker.
   Prefer exact fixtures (`pc_after` recipes, section 7): they are port
   states, open-bus states are approximations. The ledger counts them
   separately.
4. **Negative controls.** One control in your module folder's
   `dv_controls.py` (list `MUTANTS`; `tools/decomp_verify/mutation_check.py`
   finds it through `dv_module.json`) for each subtle point (operand order,
   `<` versus `<=`, a load after a store). Run
   `mutation_check.py SCRATCH --module <yours>`; every control must be
   DETECTED: the test fails with a real difference (coverage is not gated
   there) and passes unchanged. BASELINE-FAIL means your test already fails
   without the control. The ledger shows
   the number of controls per function; a walker or a function with
   comparisons and none is questioned in review. A test without a generator
   (or a point that only captured states reach) gets its controls in
   `FIXTURE_MUTANTS` of the same file: they are checked on the exact fixtures.
5. **Callees.** The function passes both with original callees and with
   `--decompiled-callees`. When only the second fails, find the callee with
   `--dc-only NAME[,NAME...]` / `--dc-exclude NAME[,NAME...]` (names or
   8-digit addresses; the run lists every decompiled callee it used with a
   count, `decompiled callee used: ...`): enable the used callees one at a
   time, and report the one that alone reproduces the difference to its owner.
6. **Models.** Guest routines replaced by a model (`DV_STUB`) are listed in
   the report: the claim is then "calls X with identical arguments", not "X is
   right".

Grades (column `grade`, reason in `grade_reason`):

| Grade | Meaning |
|---|---|
| **A** | passes, and clauses 1, 2, 3 and 5 are met without a waiver |
| **B** | passes with full coverage, but clause 3 is not met: fewer than 50 fixture cases, fixtures from one snapshot only, no perturbed case, a structure walker verified on generated cases only, or leaf arithmetic with fewer than 20,000 generated cases |
| **C** | passes, but with a coverage waiver (`DV_WAIVE`); each waiver must be mentioned in your report. C takes precedence over B: `grade_reason` then names the waiver, the case counts are in their columns |
| **-** | not verified: a failure in the main, second-seed or decompiled-callees pass, or no comparable case |

A grade with a question mark (`A?`) comes from `fixtures.py run --ledger
--quick`, which makes the main pass only: clauses 1 and 5 were not checked.
Such a ledger is for your own iteration and is never merged.

Record: the ledger rows are written by the tool into your module folder
(`fixtures.py run --perturb 2 --only "=Name1|=Name2..." --ledger
docs/symbols/evidence/<dir>/dv_ledger.csv`: the main pass with generated
cases, every exact fixture in strict mode and every fixture in the open-bus
pass; the second-seed pass; the decompiled-callees pass; a partial run
replaces only the rows of the functions it ran). Do not edit them by hand.
`docs/symbols/decompiled.csv` is generated from every module's
`dv_ledger.csv` (`build_derived.py`); nobody merges rows.

## 5. Calling code that is not decompiled yet

`gdl_guest_call(address, &regs)` (and the helpers `gdl_call_i4`,
`gdl_call_f1`, `gdl_call_f2`) runs the original routine on the current memory
image; see `src/include/gdl_guest.h` for the O32 rules (first-argument float
in `f12`, floats after an integer argument as bits in `a1..a3`, stack words
from `sp+0x10`). Give the address a `#define FN_NAME` with a comment. When the
callee is decompiled later, replace the bridge call by the C call and re-run.

A bridged routine that faults (or a decompiled function that follows a wild
pointer, divides by zero, recurses without end or does not return) does not
stop the harness: the candidate is abandoned at that point and the case
fails with the reason. Limits: 200,000,000 interpreter steps for all bridged
calls of one invocation (`--callee-steps`), 10 s of wall time
(`--callee-timeout`).

**Guest scratch memory.** When the original passes the address of a local in
its stack frame (a temporary matrix, a vertex, a small table) to a routine
that is still guest code, the temporary must be in guest memory. Take it with
`gaddr tmp = gdl_guest_alloca(size)` (`src/include/gdl_guest.h`): 16-byte
aligned, below the caller's frame, undefined contents, about 10 KiB per case
in the harness. It is released when the outermost decompiled function
returns; a function that allocates in a loop, or is called many times from C,
brackets the use with `gdl_guest_stack_save()` / `gdl_guest_stack_restore()`.
Rules: never return or store the address in a game structure (the original's
frame is dead after the return as well); the block is outside what the
harness compares, so results must be copied to where the original puts them;
when the callee becomes C, replace the block by an ordinary local.

**Guest stack frame.** Scratch memory is not enough when the original leaves
the address of a frame local in a structure that outlives the call (the mesh
context at 0x80208770 keeps pointers into the frames of `MBTraverseNodes` and
`MBDrawView`): those addresses are compared, so the candidate must have its
locals where the original has them and bridged callees must run at the
original's stack pointer. `gaddr frame = gdl_guest_frame(size)` with the
original's frame size (its `addiu sp, sp, -size`) returns the stack pointer
after the prologue; a local the original keeps at `sp+0x28` is
`GPTR(T, frame + 0x28)`. Until `gdl_guest_frame_release()` (required on every
return path; a missing release fails the case) bridged calls run at `frame`,
decompiled functions called from C take their frames below it, and
`gdl_guest_alloca` allocates below it. Set `gdl_guest_regs.stack_words` to
the number of stack argument words a bridged call passes: inside a frame only
those are written (at `frame+0x10` on, as the original does). Every bridge
that passes stack arguments sets `stack_words`, also one in a function
without a frame of its own: it may run under a frame held by its caller (C
callees of `EffectsUpdate` lost their stack words that way). A bridge that
fills stack words but leaves `stack_words` at 0 while a frame is active fails
the case ("set gdl_guest_regs.stack_words").

**Coverage gate range.** The gate covers the function's entry in
`docs/symbols/ghidra_functions.tsv`. When the code of a function continues
outside that entry (dispatch cases, a shared tail), put a
`DV_COVER(tag, function, lo, hi)` line in your own test file (the older ones
are in `tools/decomp_verify/tests/harness_gates.c`); a function that is
missing from the list altogether is added to the list (report it).

## 6. Hardware

Functions that read hardware (IOASIC, Voodoo status, IDE, CP0 Count) are not
decompiled in this phase. So that functions which *call* such readers can be
compared, `tools/decomp_verify/tests/stubs_common.c` models some of them on
both sides (the full list is in `tools/decomp_verify/README.md`, "Models"): `grSstStatus` 0x801023D0 (returns 0x0FFFF03F, idle), `ReadCp0Count`
0x80010FBC (monotonic, +0x1000 per call, counter kept in guest memory) and
`_grCommandTransportMakeRoom` 0x80105CF0 (logs bytes/file/line with the FIFO
pointer and room found, then makes room inside the harness FIFO window). The
claim for these is clause 6: "called with identical arguments at the
identical point". Writes to the Voodoo command FIFO are memory writes
through the pointer in the Glide context (`g_grCurGC + 0x374`); the harness
maps the FIFO window as plain memory and compares the words written.
A store to a write-only hardware register (the keep-alive byte 0xA4207000 of
the model loaders) is written with `gdl_hw_write8(addr, value)`
(`src/engine/gdl_engine.h`), never through `GPTR`: the harness logs it on both
sides. Ask the harness owner to model another register before you use it.
Models that several test files need live in `stubs_common.c` (control words in
`stubs_common.h`); a model of a routine already modelled there is not added
to a test file (two models of one address fail the build, naming both
files). A model of your own logs into a stub-log window of your own: take a
free range (`python -I tools/decomp_verify/dvmodules.py windows`) and
declare it under `"stub_windows"` in your `dv_module.json`; the build fails
when a test file uses an offset outside its windows or two windows
overlap. The
same file has `dv_sprintf_ready()` for generators of functions that call guest
`sprintf` (`%f` included). In fixture cases the file-system models answer from
the real game files (`fixtures.py files`, decomp_verify `--files`), so loaders
can be compared on captured states.

## 7. Running

```bash
sh tools/decomp_verify/build.sh build/agent_<you>/dv
build/agent_<you>/dv/decomp_verify.exe --functions docs/symbols/ghidra_functions.tsv --only <Name>
build/agent_<you>/dv/decomp_verify.exe --selftest                                    # the harness guards and guest scratch memory
python -I tools/decomp_verify/fixtures.py make --cache build/agent_<you>/fx          # builds the recorded fixtures (minutes)
python -I tools/decomp_verify/fixtures.py make --cache build/agent_<you>/fx --exact 0x800A11A8@60,0x800A11A8@105,0x800A11A8@140
python -I tools/decomp_verify/fixtures.py run  --cache build/agent_<you>/fx --verify build/agent_<you>/dv/decomp_verify.exe \
       --only <Name> --perturb 2 --ledger build/agent_<you>/decompiled.csv
python -I tools/decomp_verify/fixtures.py run  --work build/agent_<you>/work ...    # shared cache build/decomp_fixtures: unpack privately
python -I tools/decomp_verify/mutation_check.py build/agent_<you>/mut --module <yours> [--only <Name>]
python -I tools/decomp_verify/fixtures.py make --module <yours> --exact ...       # recipes go to your folder's dv_recipes.csv
```

Exact fixtures: `make --exact ADDR@SECONDS` stops the port at the first entry
of the function at ADDR after SECONDS of the replay (kind `pc_after` in
`tools/decomp_verify/fixtures/recipes.csv`). Use at least three game times
per function (for example 60, 105, 140; menus and loading before about 20 s).
`make --module <yours>` writes the recipe with its hash into your folder's
`dv_recipes.csv`; every tool reads it from there. Before capturing, look in
`build/decomp_fixtures/manifest.csv` (the shared fixture library: recipe,
source module, hash, cached or not): a cached recipe is reused, not captured
again. Snapshots you captured into a private cache are taken into the shared
one with `fixtures.py import-from-module --module <yours> --from <your fx>`
(hashes checked). A function that the replay never calls
after the given time gets no fixture: say so in the report.

If another agent has unfinished files in `src/`, build from a private mirror
(`git archive HEAD src tools/decomp_verify | tar -x -C build/agent_<you>/mirror`,
copy your own files over it, `sh mirror/tools/decomp_verify/build.sh ...`;
`mutation_check.py --root build/agent_<you>/mirror`).

A Ghidra listing of a range (decompilation plus disassembly per function):
copy `ghidra_work/GDL_Runtime.*` to your scratch folder and run
`ExportAllFunctionsDump.java <outdir> <startHex> <endHex>` on the copy with
`-readOnly`. Apply `docs/symbols/master_symbols.csv` to your copy first with
`ImportMasterSymbols.java` if you want names in the listing.

## 8. Hand-off: your module folder, nothing to merge

Everything you hand back besides your `src/` files and your test files
(`tools/decomp_verify/tests/test_<module>*.c`) is in **one folder**,
`docs/symbols/evidence/dc_<module>/`. Start it with
`python -I tools/decomp_verify/dvmodules.py new dc_<module> --module <module>`.
Do not edit any shared file (`mutation_check.py`, `fixtures/recipes.csv`,
`stubs_common.*`, `claims.csv`, `decompiled.csv`, `master_symbols.csv`,
`globals.csv`): the tools read your folder. If you need a shared model or a
harness change, describe it in your report.

A module is **done (handed back)** when its folder contains:

1. `dv_module.json` naming the module, the agent, every test file of yours
   (`"tests"`), your stub-log windows (`"stub_windows"`) and any file that
   is not at its default name;
2. `dv_controls.py` with `MUTANTS` (and `FIXTURE_MUTANTS`), every control
   DETECTED by `mutation_check.py SCRATCH --module <module>`;
3. `dv_recipes.csv` with every recipe your tests use that is not already in
   `tools/decomp_verify/fixtures/recipes.csv` or another module, and
   `bot/SCRIPT.json` for each `bot:SCRIPT` recipe whose script is not in
   `tests/replay/bot/`; the snapshots imported into `build/decomp_fixtures`
   (`fixtures.py import-from-module`) or named under `"snapshots"`;
4. `dv_ledger.csv` from the full three-pass ledger run (section 4) of your
   functions, and `dv_claims.csv` with your claims row;
5. `proposed_master_symbols.csv` / `proposed_globals.csv` for the names you
   introduce (optional);
6. `README.md`: what the module does, models (clause 6), waivers, open points.

and these all pass on your mirror: the build (it runs the registry checks),
`decomp_verify --selftest`, `python -I tools/decomp_verify/dvmodules.py check`
(no error, no warning naming your files) and
`python -I docs/symbols/scripts/build_derived.py --check` (no problem naming
your module; it lists the generated files your rows change). The
coordinator copies the folder and the files and runs `build_derived.py`;
there is no merge step.
