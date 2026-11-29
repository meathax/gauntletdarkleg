# Native runtime and host

This directory is the Windows host for statically translated Gauntlet Dark Legacy
arcade code. It executes the original MIPS instruction semantics as generated C.
The original program now boots through initialization, renders its actual
DL2.52 attract screens through a clocked Voodoo2 device, and produces samples from
the original DCS2 DSP program. The SDL window accepts the original coin/start and
character-selection flow and has reached the Sky journey-selection presentation. Movement,
combat, full-game coverage and complete reference timing remain acceptance gates.
The current host is an experimental port, not a fully equivalent arcade release.

## Rebuild

From the project root in PowerShell:

```powershell
.\tools\build_native.ps1
.\build\native\gdl_port.exe --help
```

The build script configures missing translator and native caches, regenerates
guest code, builds the host, and runs CTest. `-Toolchain PATH` and `-CTest PATH`
select tools; `-Headless` omits SDL. `-BuildRoot build\clean_check` isolates both
caches and generated output. See `docs/building.md`. `-RecompilerOnly` and
`-SkipTests` explicitly stop short of a full regression gate. Translation failures
are fatal.

## Normal window launch

```powershell
.\tools\run_native.ps1
.\tools\run_native.ps1 -Uncapped
.\tools\run_native.ps1 -SaveDirectory saves\default
```

The launcher resolves the original assets and preserved, validated game-entry
inputs from this checkout and does not start MAME. It supplies the captured CPU,
RAM, Nile and idle UART state and the original sound ROM. Tracing is disabled.
Close the game window for a clean stop. `gdl_settings.ini` exposes resolution,
window mode, aspect ratio, vsync/render cap, volume and every keyboard binding.
The default P1 controls are W/S/A/D, J/K/L for fight/magic/turbo, Return for Start,
and 5 for Coin. See `docs/controls.md` for all players and gamepad mappings.
The arcade's default pricing requires two coin pulses for one credit.

`-SaveDirectory` preserves guest disk writes in a separate overlay and exports
CMOS and PIC NVRAM. A later launch loads those same files. Original assets remain
immutable. A full captured RTC state includes SRAM and cannot be combined through
the launcher with an existing saved CMOS image; choose the intended startup state
explicitly with `-RtcState` when performing reference comparisons.

## Bounded execution

```powershell
.\build\native\gdl_port.exe --steps 100000 --trace build/native/strict.csv
.\build\native\gdl_port.exe --steps 100000 --diagnostic-clock --trace build/native/diagnostic.csv
```

Strict mode requires a real external CPU-cycle source for CP0 Count. The separate
diagnostic clock advances one CPU cycle per executed instruction; it is for finding
the next implementation boundary and is not an arcade timing accuracy claim.
`--mame-interpreter-costs` is a separate opt-in profile derived from the pinned
MAME 0.289 R5000 interpreter (`-nodrc`): base costs retire after an instruction;
integer multiply/divide costs match that source, and Count/Cause reads add the
actual one-cycle constant before the result. An optional `--cycle-budget` clips
that read penalty to the remaining slice and permits a pending delay slot to finish.
This profile also preserves MAME's one-shot Compare deadline behavior. It is not
a claim of scheduler, device stall, cache, or complete board timing parity. See
`docs/mame289_instruction_costs.md` for source pins and the distinction from DRC.
`--mame-drc-hotspots` is a separate, explicitly selected hybrid profile. It requires
`--mame-interpreter-costs` and adds the pinned DRC's 250-cycle charge only at four
exact original virtual-PC/opcode pairs. Uncached aliases and different words do
not match. Every original instruction and its mandatory fetch/interrupt/breakpoint
checks still executes. The charge retires through the normal CPU/device clock
path; it does not suppress a load, store or poll. `-MameDrcHotspots` selects this
option through the normal launcher. It changes timing relative to the ordinary
interpreter profile and is not a claim of complete DRC/scheduler parity.
Logs distinguish accepted matches, charged hits, applied extra cycles and an
unretired pending charge if a synchronous stop occurs. See `docs/mame_hotspots.md`.
Unknown MMIO, missing translated ranges, invalid entry addresses, stale instruction
bytes, and unsupported CPU operations stop with a PC and reason. The instruction
budget bounds loops even when device support is incomplete.
`--stop-before-pc ADDRESS` stops before the matched original instruction executes,
after the preceding instruction retires and pending interrupts are considered.
This diagnostic breakpoint preserves branch-delay context. It is not a resumable
machine savestate.

`--snapshot FILE` saves a stable little-endian `GDLSNAP1` diagnostic: PC and RAM
size, instruction/cycle counts, GPRs, FPR raw bits, HI/LO, CP0 registers, FCR/FCC,
then RAM. It is not a complete machine save state: device queues and TLB entries
are not included.
`--trace-events FILE` records device/exception events without an instruction row
for every iteration of a long boot loop.
`--trace-registers` independently adds pre-instruction `R` rows to either trace
mode: instruction number, PC, all 32 raw 64-bit GPRs, HI, LO, packed FCR31 and CP0
Count. Count is sampled directly so tracing does not charge the guest Count-read
penalty. The default `I` row schema is unchanged.

## Reference launch state

`--ram-image FILE` imports exactly the configured RAM size (8 MiB by default),
without reallocating the vector used by device DMA. `--cpu-state FILE` accepts
one `name=value` per line. Values can use `0x` hexadecimal syntax. Recognized names
are `pc`, `r0` through `r31`, `f0` through `f31` as raw 64-bit register bits, `hi`,
`lo`, `cp0_0` through `cp0_31`, `fcr0`, and `fcr31`. An optional format line is:

```text
format=GDL_CPU_STATE_V1
pc=0xffffffffa0000000
r0=0
cp0_12=0x00400004
```

The optional `count_phase=0|1` restores the CPU-cycle remainder of the half-rate
CP0 Count clock. Its value must come from capture evidence; copying integer Count
alone does not recover which half-cycle was in progress. Original captures should
be retained with a separately documented derived state when inferring this phase
from adjacent reference instructions.

The example is a format illustration, not a captured launch state. Omitted
registers keep their existing initial values. The CLI reports that this is a
partial CPU import; it does not restore TLB or device state. Unknown names,
duplicates, an unaligned PC, and a nonzero r0 are rejected before any CPU state is
changed. `--entry` explicitly overrides the loaded PC when needed for analysis.
`--nile-state FILE` imports a validated 512-byte partial Nile register capture after
attaching the disk. This restores the captured timer counters, interrupt routing
and pending sources used by the launch differential. It does not invent missing
disk command state, UART state, PCI-device internals or a complete board snapshot.
`--uart-state FILE` restores an explicitly verified idle NS16550 capture before
the Nile import. The serial device now uses the pinned source's holding/shift
registers, FIFOs, interrupt priority/acknowledgement and baud-clock timing. Console
bytes become visible only at actual serial completion. This idle format does not
restore active serial timer phases. Cold board creation is distinct from the
component's warm reset, which preserves source-defined latches.
The normal disk is attached read-only from `roms/gauntdl.img`; `--disk FILE` selects
another raw image. DMA writes target guest RAM and invalidate overlapping LL/SC
reservations. Guest disk writes use a separate sector overlay. By default it is
held only in memory. `--disk-overlay FILE` opts into loading an existing persistent
overlay after attachment and saving completed sector writes atomically after the
run. The versioned format verifies the full original image identity and its own
integrity before a transactional load. It cannot overwrite the original disk.
The first persistent load/save reads the original image to compute its identity;
the identity is cached for that attachment. Replay diagnostics leave this option
unset unless the same overlay is explicitly part of the reference input.
The hardware adapter reports RTC wait cycles to the CPU clock and records device
reset levels. A watchdog system-reset assertion stops explicitly until full board
reboot state exists. Strict mode requires an externally coordinated scheduler for
device waits; opting into an instruction-cost profile charges their documented
CPU-cycle penalty without tying it to presentation rate.

`--rtc YYYY-MM-DDTHH:MM:SS` supplies a deterministic Gregorian date/time seed.
The default is explicitly reported as `2000-01-01T00:00:00`; the host clock is
never silently substituted. `--nvram-image FILE` imports exactly 32768 bytes of
CMOS storage while retaining that RTC seed. `--save-nvram FILE` atomically exports
CMOS after the run. Export refuses the original disk, symbolic-link destinations,
unrelated existing files, or a previously loaded/saved file changed externally.

`--rtc-state FILE` optionally replaces the advancing M48T37 state with a captured
`GDLRTC1` record: raw counters/control, SRAM including read latches, and exact
attoseconds until the next one-second edge. It is applied after ordinary date
and CMOS seeding, without changing the independent PIC2 date. The immutable input
is protected from every host output. Import is atomic and rejects active watchdog
states whose timer/IRQ capture is absent; it does not claim to restore other board
devices. The captured RTC phase is preserved at the next 100 MHz bus boundary,
including the fractional overshoot into the following second.
For a subsequent persistent CMOS session, pass the saved CMOS file as both the
NVRAM input and output. A CMOS-only file does not include RTC subsecond phase;
exact phase comparisons require the separate captured RTC record.
The default PIC2 identity is the separately captured MAME profile documented in
`extract/ioasic_reference_profile.json`. `--pic-serial-image FILE` explicitly
replaces its 16 raw identity bytes; that source is immutable. PIC2's 256-byte
NVRAM is independently imported/exported with `--pic-nvram-image` and
`--save-pic-nvram`, using the same guarded atomic persistence as CMOS. Serial,
CMOS, PIC NVRAM and disk overlay paths cannot silently overwrite each other.

## CPU and memory contracts

- RAM is naturally little endian. KSEG0 and KSEG1 refer to the same physical
  bytes. Generated chunks keep the architectural execution alias in `pc_bias`,
  so PC, jump targets and return addresses remain correct in uncached code.
- `gdl_dispatch` is a PC-range loop. Chunks may enter at any translated instruction,
  and transfers return to this loop rather than relying on a native C call stack.
  Ghidra function boundaries therefore do not determine guest return behavior.
- Every executed instruction is checked against its current RAM word when a game
  image is loaded, including delay slots and every local label. Writes to original
  bootstrap/vector RAM perform the real guest write and emit a trace event. A
  later fetch whose word differs from its compiled translation stops before
  architectural effects; modified code never executes through stale native code.
- Loads/stores enforce width, alignment, privilege, direct segments and the
  implemented 48-entry R5000 TLB model. Unaligned merge operations have dedicated
  little-endian implementations. MMIO goes through `hardware.h` callbacks.
- CP0 exceptions record Cause/EPC/BD. By default an exception stops for inspection;
  `--dispatch-exceptions` attempts the guest vector. Unsupported behavior is never
  replaced with a successful return.
- FR=0 odd single registers share the even register's upper word; FR=1 uses separate
  registers. All eight FCCs, rounding mode, and supported floating exception flags
  are carried in the context. Full legacy-NaN arithmetic, denormal behavior, cache
  timing and interrupt parity still need comparison against the pinned reference.

The adapted compatibility header retains N64Recomp's MIT notice in
`LICENSE.N64Recomp`.

All host output paths are validated before any CLI output is opened, including
the early settings-save path. The same guard is retained by the Machine and
rechecked immediately before trace, snapshot and persistence writes. It rejects
aliases of immutable inputs, targets inside project ROM/extraction assets, and
colliding output roles. An explicitly matched persistence input/output pair is
permitted outside protected assets. Tests use temporary fixture files only.

## PC presentation and controls

`settings.h/.cpp` persist validated resolution, window mode, original or stretched
aspect ratio, vsync, an optional render cap (zero means uncapped), volume, and nine
keyboard actions for each of four players. `--save-settings FILE` writes a settings
file; `--settings FILE` reads one. No setting alters the arcade logic clock.

`platform.h/.cpp` use SDL3 for a real resizable/windowed, borderless or fullscreen
window, framebuffer upload/presentation, up to four gamepads with hotplugging,
keyboard rebinding, and streamed stereo audio with SDL sample-rate conversion.
Input is connected to the original IOASIC and SIO port layout in windowed runs:
all four Coin/Start SYSTEM bits, fight/magic/turbo, original 8-way inputs, and
optional `--joysticks 49way` calibration with the verified reversed Y fields.
Opposite PC digital directions cancel to neutral. Analog and digital directions
are kept separate so a threshold used for 8-way control cannot collapse 49-way
travel to its endpoints. Headless runs never install live input callbacks.

Windowed execution uses a simulation worker with sole ownership of the guest CPU
and devices. The main thread pumps SDL and presents immutable snapshots of the
latest actual GPU frontbuffer. Input crosses through a mutex-protected snapshot
and is applied on the simulation thread. Modeled CPU work is paced separately
from presentation; vsync or a render cap never advances or skips guest cycles.
With `--vsync 0 --render-cap 0`, presentation has no explicit cap. Repeating the
latest frontbuffer faster does not create additional interpolated game frames.
The original aspect option displays the arcade image at 4:3, including modes with
a clipped visible width. Headless deterministic execution stays on one thread.

`--frame-capture FILE` saves the last actually produced scanout as PPM P6 RGB plus
`FILE.json` with source dimensions, sequence and integer device timing. Before the
GPU has valid original timing and scanout, no frame image is created. Both output
paths are protected by the shared guard. A configured software-blank frame is an
actual black device output; it is not a substituted gameplay image.

`--dcs-rom extract/vegassio_boot.bin` executes the original sound ROM. Actual DSP
PCM is routed to the SDL stream in a windowed run; `--audio-capture FILE` preserves
the unchanged signed samples and rational rates in a bounded headless or windowed
run. If SDL cannot open the default playback device, the host reports the outage
once, discards only host playback blocks and retries at most once per wall-clock
second. Original DSP execution and any enabled PCM capture continue unchanged.
When playback opens, it resumes current output without retaining an outage
backlog. This host policy never sleeps or modifies the guest clock; malformed
audio data and capture-write failures still report errors.
Without a consumer, the device stops when it first emits real PCM. See
`docs/audio_output.md` for the capture format and the distinction between original
samples and host resampling. A host window or a header-only capture is not
evidence of rendered game graphics or emitted sound.

`frame_clock.h/.cpp` provide the separate integer fixed-tick scheduler. Its
constructor requires an explicitly measured period. Render interpolation and
presentation pacing never advance guest game/device clocks, and catch-up work is
not silently discarded.

## Verification

CTest covers byte order and all unaligned pair alignments, LL/SC, FPR bank mapping,
FCC/legacy NaN compares, CP0 Count/Compare, TLB mappings, exception delay slots,
PC dispatch, reference-state import, controller registers/timers, the fsys reader,
settings persistence, fixed-clock arithmetic, and SDL framebuffer/audio/input APIs
using SDL dummy drivers. The separate `tests/run_codegen_tests.py` compiles actual
generated C from synthetic R5000 machine words and checks instruction and control
flow semantics. These are implementation tests; a playable-game/MAME equivalence
gate remains separate.
The integrated Windows CTest suite has 41 passing tests, including 642 runtime
assertions, 134 generated-MIPS semantic checks, device/filesystem tests, exact
independent MAME pixel readbacks, and original translated-Glide draws through the
pixel pipeline. The optional hotspot lookup has 180 checks including all four
words from the original extracted program. UART replay matches 4,225 independently
captured state/register comparisons, while the Voodoo timing fixture matches
17,670 comparisons across 31 checkpoints. The setup-engine replay adds 4,719,643
exact comparisons across six original-source cases, including 19 state checkpoints
and 24 complete color/auxiliary buffers. The runtime's bounded Random-counter optimization is separately
compared with the previous formula over 1,173,760 cases, including every Wired
setting and imported high-word/large-delta boundaries. These gates retain all
instruction-byte checks. The final gate including the missing-playback-device
fallback and recovery test is `build/native/ctest_final_gameplay_audio.log`
(41/41, 14.05 seconds). The earlier raster/hotspot gate remains preserved as
`ctest_degenerate_hotspots.log` (41/41, 14.15 seconds).
The window-worker smoke test preserves every instruction/register trace
byte across 4096 original instructions between headless and SDL dummy-window
execution (`build/native/window_worker_smoke/result.json`). A separate two-run
host persistence smoke test creates, reloads
and replaces an overlay against the real disk identity and a CMOS export; its
result is `build/native/persistence_smoke/result.json`. That is not gameplay-save
validation. PIC2's separate native CLI persistence round trip is recorded in
`build/native/pic_persistence_smoke/result.json`; the original serial/NVRAM inputs
remain unchanged.

## Measured bring-up boundary

All 3815 current code chunks compile and link into the native host. The seeded
startup differential matches 26,733 consecutive pinned MAME interpreter rows for
PC, instruction, V0/SP/RA, Status and Cause, and independently for all 32 raw GPRs,
HI/LO, FCR31 and Count. There are no excluded fields or later resynchronizations.
The reference trace omits the initial J, so comparison skips exactly one native
row. `build/native/startup_full_diff.json` records hashes and the full-register
result. The original launch capture is preserved; the separate
`build/reference/startup_full/launch_cpu_phase1.provenance.json` documents the
Count half-cycle phase inferred from the initial one-cycle J and next Count value.

After the checked prefix, a bounded native run completes the FPGA programming
loop and reaches the next explicit device boundary: PC `0x8001083c`, a 16-bit
IOASIC read at physical `0x04a00000`, after 74,546,508 instructions and 88,637,558
modeled CPU cycles. The event trace and CPU/RAM snapshot are
`build/native/startup_vegas_io_100m_events.csv` and
`build/native/startup_vegas_io_100m.snap`. This later checkpoint is not yet a claim
of full MAME state equivalence. The corresponding captured MAME checkpoint has
identical bytes across all 8 MiB of RAM and matches 78 of 81 exposed CPU fields.
Count and the last Count-derived return value differ by 35 Count ticks (70 CPU
cycles). A focused MAME capture proves 70 Count reads in delay slots with an
exhausted scheduler slice: five uncached and 65 cached. MAME omits one read-penalty
cycle at each event, exactly explaining the difference from the unbounded native
profile. The missing scheduler-boundary model is retained as a limitation; no
constant correction is applied. Evidence is
`build/reference/count_clipping/count_clipping_report.json`.
The third difference is Random: MAME's debugger exports its stored CP0 slot,
while its architectural getter generates an LCG value without updating that slot
(`mips3.cpp` lines 730 and 1964, `mips3com.cpp` lines 111-117). The native counter
has different observation semantics. The raw difference remains in the report;
it is not replaced with zero or silently excluded. See
`build/native/ioasic_checkpoint_diff.json`.

After IOASIC/PIC support and permitted real vector RAM writes, a later native
checkpoint reaches the original strcmp loop at `0x8011bdcc` after 336,712,101
instructions. The independent pinned MAME capture has byte-identical contents
across all 8 MiB of RAM (SHA-256
`aefed6259d46121f91396594413126c7da854db91a32b6da82e8622511073733`) and matches
81 of 82 exposed CPU fields, including all GPRs, FPRs, HI/LO, Status, Cause and
Random. The sole difference is Count: native `0x0c01cfeb` versus reference
`0x0c01cfce`, a visible difference of 29 Count ticks. This is an endpoint
comparison after the longer startup, not continuous equivalence of every
intervening instruction. See `build/native/strcmp_checkpoint_diff.json`.

The six omitted original strcmp instructions were then translated. The next
bounded replay reaches the first enabled guest IRQ at `0x80011200` after
365,913,484 instructions and 512,500,310 modeled cycles. Its installed general
exception vector contains `J 0x80011294` and `ORI k0,zero,3`; the narrowly
registered translation and original copy-source provenance are documented in
`docs/installed_exception_vector.md`. Surrounding string data remains uncompiled.

With actual IRQ dispatch and the DCS board attached, a later bring-up run reaches
the first Voodoo initialization read after 997,463,990 instructions. The preserved
`build/native/startup_dcs_2b` artifacts contain no emitted PCM before that graphics
boundary. The independent reference checkpoint is not fully equal: 74,268 RAM
bytes and five exposed CPU fields differ. RTC seconds/phase differences have been
identified as a cause of the loop counters and timing divergence; remaining state
differences require localization. See `build/native/graphics_checkpoint_diff.json`.
The earlier strcmp endpoint remains the long checkpoint with exact full RAM.

The graphics command front-end decodes Voodoo2 FIFO packets and preserves bounded
immutable register/draw snapshots. Its fixture executes seven original,
byte-checked translated Glide routines and captures 61 command words, 14 packets,
one triangle and a swap boundary. The clocked device now connects the real PCI
BAR and register/FIFO/LFB/texture paths to the pinned MAME pixel implementation.
Four independent 64-by-64 RGB565/auxiliary readbacks are exact in the focused
tests; this does not establish whole-game rendered-frame equivalence. Direct
Voodoo PCI IRQ state stays diagnostic because the pinned Vegas wiring leaves it
unconnected; guest vblank reaches Nile through the actual SIO path.

The first integrated GPU run reaches five billion original instructions, issues
260 real draw operations and captures 505,680 DCS stereo frames, but emits no GPU
scanout because original display timing is not yet configured. The preserved
`build/native/startup_gpu_init_5b` evidence identifies a PCI SiProcess calibration
poll: configuration offset `0x54` was incorrectly returning its last written
value. The bridge now returns pinned MAME's fixed `0x00006002` result regardless
of earlier calibration writes, with byte-lane regression coverage. This is
compatibility with the pinned reference's oscillator readback; it is not a
physical oscillator cycle model. A new bounded run verifies the resulting next
startup stage without overwriting the prior diagnostic artifacts.

With that correction, `build/native/startup_gpu_first_frame.ppm` preserves actual
configured scanout after 1,050,000,000 instructions: 25 frames, 292 draws, two
swaps and 72 command packets. The 511-by-384 image is black during initialization;
it is not gameplay imagery. Its adjacent JSON records the original 16.56 ms
refresh period, frame sequence and bus time. The later original run exposed a
DCS timer callback after audio reset: a zero sample increment reached host integer
division. The board now retains pinned MAME's periodic empty-buffer IRQ semantics
and exact nonzero divisor fallback, rather than inventing samples or disabling
the timer. The crash artifacts and LLDB stack are retained under
`build/native/startup_gpu_siprocess_5b` and `startup_gpu_siprocess_debug.log`.

After that source-correct DCS fix, the bounded
`build/native/startup_gpu_audiofix_5b` run produces 1,177 actual frames, 165,394
draws and 519,840 real DCS stereo frames. Its final 511-by-384 scanout is the
original DL2.52 credits/weapon-artwork screen, preserved as PPM and PNG with
adjacent timing metadata. This is original game output, not a replacement image.

Live SDL input then accepted two coins, Start, the initials choice and Sorceress
selection. The first uncovered clipping dispatch target was investigated against
the original table and stopped RAM; five bounded chunks were added. A second live
run passed that boundary and displayed the original Sky journey-selection scene, then
stopped at the omitted switch arm `0x800b4dc8` before movement/attack acceptance.
Its exact final frame, snapshot, input-action records and result are preserved
under `build/native/window_gameplay_validation*` and `window_gameplay_03_enter.png`.
The subsequent source-backed fix adds only 34 instructions in three chunks;
all 81 entries across five original bounded tables and every added word were
checked against the stopped RAM (`build/coverage_800b4dc8/manifest.json`). The
current 3815-chunk build includes this fix. A subsequent run passed it and accepted
coins, Start, Sorceress choice and journey selection. These later inputs used
keyboard messages directed only to the verified GDL window, because unrelated
applications held desktop focus; no global keys were sent to those applications.
The preserved result `build/native/window_gameplay_fastpaths_result.json` records
the exact input method and accepted scope. That run's next explicit stop was a real
degenerate setup triangle at original PC `0x800c14f8`, writing physical
`0x0820e538`. Its exact 19-word packet was recovered from the stopped original
RAM. A fresh pinned MAME fixture proves the setup register values, counter effects,
100-GPU-clock cost and unchanged pixels, including odd subpixel offsets that
exercise signed wrapping. The portable source adaptation now preserves those
effects instead of rejecting the triangle; normal and sanitizer replays agree
with every reference comparison. The new native build includes this correction.

The subsequent bounded window session passes that draw and enters the actual Sky
boat level. Recorded Up and Right inputs visibly move the Sorceress, and held
Fight input produces attack animation poses while original enemies and health
updates run. It exits cleanly when the verified GDL window is closed, without an
unsupported-code or raster stop. This accepts a short gameplay interaction; it
does not prove a completed level, combat outcomes, every control or whole-game
equivalence. `build/native/window_post_degenerate_capture_result.json` records
the input method, images, actual final-frame/CPU/RAM hashes and limits. The final
native PNG is `window_post_degenerate_capture_final.png`; intermediate
`window_post_degenerate_07_after_journey.png`, `_08_move_attack.png` and
`_11_move_right.png` show level entry and movement. The process uses the optional
hotspot profile and stops after 6,898,073,771 instructions / 34,012,920,158 cycles,
or 136.051680632 modeled seconds in 314.252 wall seconds (43.29% real time).
It produces 7,907 scanouts and captures 4,002,480 genuine DCS stereo frames in
16,761 rate-labelled blocks. Windows had no default playback device, so this
acceptance repeat explicitly uses a process-local SDL dummy backend plus real
PCM capture; audible playback is not asserted for this run. The earlier
missing-device failure is retained under `window_post_degenerate*`, and motivates
the subsequent bounded retry policy described above.
The subsequent actual no-device window check uses the normal SDL backend,
continues after one visible outage diagnostic, and reaches the intended ten-guest-
second cycle boundary. Its complete CPU/RAM snapshot, actual frame and genuine
PCM are byte-identical to the same-profile headless baseline. The SDL component
test separately verifies reconnect after a process-local subsystem outage.
PowerShell's native invocation now preserves nonfatal stderr and propagates the
real executable exit status, while setup errors and a failure to launch remain
fatal. Evidence is `build/native/window_audio_recovery_v2_result.json` and
`build/native/launcher_start_validation.json`.

Whole-machine equivalence is still incomplete. A paired RTC-state replay makes
the post-poll RAM exact and fixes the date-derived register difference, but the
first graphics endpoint remains early by about 0.583 guest seconds with 74,594 RAM
bytes different (`build/rtc_matched_audit_01/comparison.json`). DCS reset-edge and
clocked UART corrections are now integrated; shared scheduler/IRQ ordering still
requires a new differential. No constant timing adjustment is applied.

Performance also remains below real time. The first no-trace live input run
executed 82.684 modeled guest seconds in 506.751 wall seconds (16.32% real time).
The second reached 101.357 guest seconds in 682.968 wall seconds, but overlapped a
separate profiling process and is not an isolated benchmark. A 30-second native
RIP sample identifies CPU-step/cycle bookkeeping and device advancement as the
largest exclusive costs; translated game routines account for only 1.58% of
samples (`build/performance_baseline_01/function_summary_01.json`). The current
runtime removes three measured bookkeeping costs without dropping checks or
changing clocks. Four sequential baseline/optimized/optimized/baseline runs use
identical device, main and game objects and differ only in the CPU runtime.
Every run stops after exactly one billion instructions and 1,272,668,122 modeled
cycles with byte-identical full CPU/RAM snapshots and PCM files. Their wall times
vary substantially: baseline 40.24/29.23 seconds, optimized 33.43/35.33 seconds.
The approximately 1% median difference is within that variation and does not
establish a reliable whole-run speed improvement. The complete measurements and
binary hashes are in `build/performance_runtime_01/comparison.json` and
`paired_build.json`. Separate DCS/GPU component optimizations retain their own
source-golden gates; their microbenchmark gains are not whole-game claims.
With the validated device fast paths, the later live session reaches 103.974
modeled guest seconds in 509.256 wall seconds (20.42% real time). Unrelated desktop
applications were present, so this remains an observed acceptance-session result,
not an isolated hardware benchmark.

An independent timing-profile comparison uses one binary and identical inputs
for four runs ending at exactly 2.5 billion CPU cycles (ten modeled seconds).
The strict interpreter-cost profile takes a median 31.912 wall / 31.836 process-CPU
seconds; the hotspot hybrid takes 33.050 / 32.969 seconds. Only 9,341 hotspot
matches occur in this startup interval, adding 2,335,250 modeled cycles. Final
frame and PCM bytes are identical across profiles, while CPU/RAM states differ
because the profile deliberately changes instruction timing. This interval shows
no performance benefit in startup. See `build/hotspot_profile_01/comparison.json`
and `build_manifest.json`.

A subsequent single matched-duration pair reaches established attract polling at
30 modeled guest seconds, using the final post-raster-fix binary and identical
inputs. Strict interpreter costs take 129.968 wall / 129.750 process-CPU seconds;
the optional hotspot hybrid takes 53.803 wall / 53.719 process-CPU seconds. This
is a 2.416x speed ratio for this one workload, or 23.08% versus 55.76% real time.
Warm-up is included; these are not isolated later-interval measurements. Strict
execution retires 6,346,295,853 instructions and stops at exactly 7.5 billion
cycles. The hybrid retires 1,979,365,928 instructions with 17,453,343 hotspot
charges, and ends 118 cycles beyond that boundary because a whole instruction
retires. Both produce 1,503 real scanouts, the same final frame bytes and the same
captured PCM bytes. CPU/RAM snapshots differ, and the final swap counts differ by
one; this performance result does not establish timing-profile equivalence.
The exact commands, input/binary hashes and results are preserved in
`build/hotspot_profile_02/build_manifest.json` and `comparison.json`.
