# Verified readable source of the game

The function-level decompilation is complete: 3,109/3,109 catalogued functions
have verified C counterparts, with 3,202/3,202 entries across 73 modules in the
verification ledger. A function belongs here only after `tools/decomp_verify`
has shown it equal to the original; `docs/symbols/decompiled.csv` records its
grade (A complete, B too few captured-state cases, or C passes with a coverage
waiver; `CONTRIBUTING.md` section 4). Whole-program integration and release
acceptance remain tracked in the root `STATUS.md`.

| Folder | Content | Header |
|---|---|---|
| `include/` | `gdl_guest.h` (guest memory access, guest-call bridge, guest scratch memory), `gdl_fp.h` (floating-point rules), `gdl_structs.h` (renderer and camera structures with asserted offsets) | |
| `libc/` | C library string routines (prefixed `gdl_`) | `gdl_libc.h` |
| `libm/` | The game's math library: kernels, frexpf/ldexpf/fmodf, sinf/cosf (prefixed `gdl_`) | `gdl_libm.h` |
| `math/` | Engine matrix, vector, angle and approximation helpers | `gdl_math.h` |
| `engine/` | MB renderer: frustum culling, object culling, projection set-up | `gdl_engine.h` |
| `game/` | Game logic: frame time step | `gdl_game.h` |
| `os/` | OS-layer block copy and fill | `gdl_os.h` |

Rules (the full list for contributors is in `CONTRIBUTING.md`):

- Every function carries its original address in a comment, and the name in
  `docs/symbols/master_symbols.csv`.
- The game's RAM is one host buffer. Pointers stored in guest memory are
  32-bit guest addresses (`gaddr`); convert with `GPTR` where they are
  dereferenced. Globals are reached with `GVAR(type, address)` until a data
  layout header exists for them.
- Floating point: read `include/gdl_fp.h` first. Expression order is the
  order of the original instructions and must not be tidied. Build with
  `-ffp-contract=off -fno-fast-math`.
- The order of loads and stores is kept wherever inputs and outputs can
  alias. The tests alias them on purpose.
- Behaviour that looks like a bug in the original (`fabsf(+0.0)` returning
  `-0.0`, the character table indexed with a signed char) is kept and
  commented, never fixed.

This tree is maintained separately from the port's recompiled execution path.
Whole-program linked-C equivalence remains a separate integration gate.
