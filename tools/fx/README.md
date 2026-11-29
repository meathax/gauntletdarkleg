# tools/fx — headless effect-trace harness

Finds out exactly what the arcade game draws for a move (models, textures, flip-book frames, timing) by
playing it for real, headless, and reading guest RAM. Nothing here writes guest RAM or opens a window.
Results feed `assets/fx/effect_map.json` and `docs/effect_trace.md`.

Python: any 3.11+ with Pillow (`python -I`). Inputs read from the main checkout (`D:/Arcade/AI/aCORES/GDL DECOMP`):
`roms/gauntdl.img`, `roms/gauntdl.zip`, and `tools/scene_export/export_scene.py` (scene-tree walk and mesh
decoder). Executable: `ready/GauntletDL.exe` of this worktree, or any build via `--exe`.

## Pipeline

```
record  ->  tests/fx_replays/<rec>.inputs + <rec>.probe.jsonl       auto-player plays, buttons only
plan    ->  tests/fx_replays/<rec>_<kind>.json                      cut the record where the move is possible
perform ->  tests/fx_replays/<plan>.inputs  (one standalone replay) + build/.../trace.jsonl, moves.json
capture ->  PNG of the genuine arcade scanout at chosen board seconds
```

All times are **board seconds** = CPU cycles / 250e6 from the start of the run (native boot; the attract
loop, coin, start and character select are part of every replay). Game logic runs at 30 frames per second, so
one traced frame = 1/30 s; per-move frame numbers in `moves.json` are counted from the first frame of the move.

### 1. record (earn rage / potions / power-ups by real play)

```
python -I tools/fx/fxrun.py record --cls 0 --players 4 --realm 9 --seconds 240 \
    --out build/agent_X/rec_war --save rec_war_ice4p
```

Runs the auto-player (`runtime/autoplay.cpp`, no assists) with `GDL_AUTOPLAY_RECORD`, so the record replays
bit-exactly with plain `--input-replay`. A RAM probe every `--probe-step` seconds (default 0.5) is reduced to
`<rec>.probe.jsonl`: per player class, state, action, rage, health, potions and kinds, power/weapon flags, the
ten timed power slots, position; camera yaw; the SHA-1 of the RAM image (identity check for later runs).

Class choice: the select cursor starts at Sorceress for player 1; the bot moves `char_steps` right for P1,
+1 for P2 and so on. With `--cls c` players 1-3 play class `c` and player 4 plays class `(c+4) % 8` (measured
in all eight records). Colour slot = player slot: P1 yel, P2 blu, P3 red, P4 gre (G_COLOUR_NAMES 0x80152DEC).
Realms: 1 castle, 2 mountain, 3 desert, 4 forest, 7 province, 9 ice (most enemies early), 10 dream, 11 sky.

### 2. plan

```
python -I tools/fx/fxplan.py rec_war_ice4p --kinds turboA,turboB,turboC,combo,magic,powers
```

Picks a probe time (the *cut*) where the timeline allows the move and writes a plan:

| kind | condition at the cut | scripted presses (per player, 3 s apart) |
|---|---|---|
| turboA / turboB / turboC | rage in [30,60) / [60,100) / 100 | the direction farthest from every teammate 0.25 s, then direction+Fight+Turbo 0.35 s (a teammate ahead makes it a team combo) |
| combo | a pair 1-4 units apart on one floor, thrower rage >= 60 | face the partner 0.12 s, then direction+Fight+Turbo 0.4 s |
| magic | potions > 0 | Magic (blast) / Turbo then Turbo+Magic (ring, flag 2) / Fight+Magic (beam, 0x5E) |
| powers | any active power-up or weapon flag | none: the record keeps playing through the window |
| magic_blast / magic_ring / magic_beam | potions > 0 | one variant only (one potion is spent per cast) |
| combo=CLS | a pair with an initiator of class CLS | as combo, any rage (unreliable: walking pushes the partner away) |
| grind | one-player record | Fight+Turbo at the cut, then Fight taps every 0.4 s and Fight+Turbo after 50, 30 and 20 s (C, B, A by real hits) |
| melee | one-player record | 30 s of Fight taps with Fight+Turbo every 3 s |
| watch=T1:T2:... | none | traces the record itself around those board seconds (moves the auto-player made; see `action` in the probe) |

Plan file (`tests/fx_replays/*.json`), hand-editable:

```json
{"name": "rec_war_ice4p_turboC", "record": "rec_war_ice4p", "cut": 202.0,
 "steps": [{"at": 202.2, "player": 2, "buttons": "fight+turbo", "hold": 0.35},
           {"at": 205.2, "player": 1, "toward": 2, "hold": 0.12, "probe": 202.0}],
 "windows": [[201.7, 208.55]]}
```

`buttons`: `up down left right fight magic turbo start coin` joined with `+` (or the decimal mask).
A step replaces that player's whole pad state until the next step; `hold` adds a release. `toward: N` adds
the 8-way stick direction that walks to player N at the probe time (camera-relative, as the auto-player
steers). At the cut every player is released; recorded rows after the cut are dropped.

### 3. perform

```
python -I tools/fx/fxrun.py perform tests/fx_replays/rec_war_ice4p_turboC.json --out build/agent_X/perf/warC
```

Writes the standalone replay `tests/fx_replays/<plan>.inputs`, runs it headless with the auto-player in
observe mode (`tools/fx/observe.json`: drives nobody, only dumps RAM), dumps RAM every frame inside the
plan's windows, traces each image (`tools/fx/fxtrace.py`) and deletes it. Outputs in `--out`:

* `trace.jsonl` — one line per game frame: player records and every scene draw (object: model directory,
  object name, texture names, owner = player whose node tree holds it, distance to each player, visible or
  culled; particle systems, world sprites and polygon lists with texture names).
* `moves.json` — per player, each run of move actions (A-E actions, consecutive ones merged, phases listed)
  with every non-scenery draw that appeared during it or up to 45 frames after it: first/last frame relative
  to the move start, frame count, texture/flip-book frames, owned/new flags.
* `result.json` — the plan, the replay path and `identity_check`: the RAM image one second before the cut
  must equal the record's probe image (proves the replay reproduced the bot's game exactly).

`python -I tools/fx/fxrun.py summary TRACE --out moves.json` re-summarises and prints one line per move.

### 4. capture (pictures)

```
python -I tools/fx/fxrun.py capture tests/fx_replays/rec_war_ice4p_turboC.json --at 203.0 203.4 --out build/agent_X/captures
```

One run per time (the run stops there and saves its final genuine scanout, `--frame-capture`), saved as PNG.
For off/on comparisons with the native scene renderer use the same replay in a window run with
`--headless --window` and `GDL_SCENE_OFFSCREEN` / `GDL_SCENE_SHOTS` (runtime/gpu/scene_source.cpp); those
shot times are host seconds, so pick moments by the frame metadata.

### 5. reports and the effect map

```
P="build/agent_X/perf build/agent_X/perf2"            # directories of perform outputs (<run>/moves.json)
python -I tools/fx/fxcover.py $P                       # move x class coverage table (slots traced)
python -I tools/fx/fxreport.py $P > digest.md          # per class x move: effect objects, instances, frames, slots
python -I tools/fx/fxmap.py $P --out assets/fx/effect_map.json
python -I tools/fx/fxobjects.py IMAGE.bin weapons --out objects.json   # every object of a loaded set -> textures
```

`fxmap.py` merges trace evidence (action ids, flags, frame ranges, slots) with the disk's name directories; names no
trace drew are classified from the name alone (`notes` says which). Unnamed objects are `#<index>`; runs of them
become one `regex` entry. `fxobjects.py` needs one RAM image (keep one with `fxtrace.py --keep`, or copy one from a
perform's `dumps/` while it runs).

## Adding a move

1. Find a record whose probe timeline has the precondition (`*.probe.jsonl`), or make a new record (another
   realm, more seconds, `--bot-extra '{"goal": "explore"}'`).
2. Write a plan by hand or add a `kind` to `fxplan.py` (precondition + presses).
3. `perform` it; check `identity_check: true` and that `moves.json` shows the expected action ids.
4. Add/adjust entries in `assets/fx/effect_map.json` from the move's `draws`.

## Cost and housekeeping

A run costs about its board seconds of host time (1x alone, ~0.3x with eight in parallel). RAM images are 8 MiB
each (about 2.4 GB per 10-second window while a run is going); they are deleted after tracing. Git Bash rewrites
arguments that start with `/players/...`: `tools/fx/fxdisk.py players/war/sfxyel` lists a directory's names.

## DEVBOARD fixtures: the developer options display (test only, never for players)

Most power-ups sit behind gates, switches and bridges that the auto-player cannot solve. For effect-reference
footage only, the game's own developer options display can be used (teleport to the level's transmitters, money,
keys, potions, invulnerability, open chests, end the level the normal way and buy in the shop, jump to a level).

* `GDL_DEV_BOARD=1` (environment, default off; `runtime/native_boot.cpp`): the native boot leaves the host-debugger
  hook word at physical 0x10, as a development board does (production boards leave 0). The game then runs as its
  "development version" (release flag 0x8021CBB8 = 0). The hook given is the game's own empty routine 0x800DA2F0.
  Unset, nothing changes (the regression replay is identical). It is **not** a player setting: it is in no menu, no
  settings file and no launcher, and must never be.
* The display opens while the cabinet developer switch is held: IOASIC SYSTEM bit 0x4000, driven by the port's
  `GDL_SOAK_SYSTEM=a-b:0x4000` windows (board seconds). Player 1 then works it with the ordinary stick and buttons.
* `tools/fx/devmenu.py SPEC.json` turns a short spec (menu ops, shop purchases, ordinary steps) into an fxrun plan
  that carries `"env"` and `"dev_board": true`; the docstring lists the controls, the pages and the shop items.
  `fxrun.py perform` / `capture` pass `plan["env"]` to the run (plans without `env` behave as before) and report the
  identity check against the production record as `n/a (DEVBOARD fixture)`. Use an executable built with the
  variable (`--exe`); older `ready/` builds ignore it.
* Name such replays `*_devboard` and mark every capture made from them `DEVBOARD`.

Example (Ice 1: 13 s of money, end the level, buy the 3-way shot in the shop):

```json
{"name": "shot/ice_3way_devboard", "record": "rec1_war_ice", "cut": 50.0,
 "devmenu": [{"at": 51.0, "ops": [["page", 7], ["value", 3], ["apply", 13.0], ["page", 28], ["apply"]]}],
 "shop": [{"at": 79.0, "buy": [12], "gap": 0.6}],
 "steps": [{"after": 60.0, "player": 1, "buttons": "fight", "hold": 2.0}]}
```

Teleport: page 1, `["cursor", N, VALID]` with VALID the used transmitter records whose id is 0 (28-byte records at
0x80229480, count at 0x8021CDC8), then `["apply"]`. Closed-loop walking after a teleport (the camera turns, so a
fixed stick direction is not enough) is done by appending stick segments from RAM reads of repeated runs
(`build/agent_fxshot/walkloop.py` is one such loop).
