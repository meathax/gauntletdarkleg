# Achievements

36 achievements in four tiers: 8 Quick, 10 Seasoned, 11 Heroic and 7 Legendary, worth 765 points in all.
Code: `runtime/achievements/` (tracker, saves, launcher channel), `runtime/ui/achievement_toasts.h` (pop-up),
`runtime/ui/achievements_screen.cpp` (screen). The list is defined once in `definitions()` in
`runtime/achievements/achievements.cpp`. Keep ids and keys stable, because the hosted launcher list uses them.

## Where players see them

- **Pop-up:** a console-style card rises at the bottom centre with a tier medallion, then a gold shimmer sweeps
  across it and a chime plays. Unlocks queue and show one at a time, over the game, the menus and the host screens.
- **Achievements screen:** totals, an overall points bar, tier filters (All / Quick / Seasoned / Heroic /
  Legendary), cards with progress bars and unlock dates. Unlocked cards come first, newest first.
  - **Open it from:** the title menu, the pause menu, or Options > General > Game & System > View achievements.
  - **Controls:** LB / RB or Left / Right filter, D-pad / Up / Down / mouse wheel scroll, B / Esc closes.

## The list

| # | Tier | Title | Goal | Pts |
|---|---|---|---|---|
| 1 | Quick | First Blood | Slay your first enemy | 5 |
| 2 | Quick | Spawn Killer | Destroy 5 monster generators | 5 |
| 3 | Quick | Needs Food, Badly! | Eat food while your health is below 100 | 5 |
| 4 | Quick | Turn the Key | Collect 10 keys | 5 |
| 5 | Quick | Bottled Magic | Collect 10 magic potions | 5 |
| 6 | Quick | Through the Portal | Complete your first level | 5 |
| 7 | Quick | Crate Cracker | Smash open 25 barrels or chests | 5 |
| 8 | Quick | Power Trip | Grab 10 power-ups | 5 |
| 9 | Seasoned | Monster Masher | Slay 1,000 enemies | 10 |
| 10 | Seasoned | Frenzy | Slay 15 enemies within 5 seconds | 10 |
| 11 | Seasoned | Giant Slayer | Defeat a realm boss | 10 |
| 12 | Seasoned | Treasure Hunter | Pick up 500 treasures | 10 |
| 13 | Seasoned | Rune Seeker | Find a hidden runestone | 10 |
| 14 | Seasoned | Secret Seeker | Discover a secret level | 10 |
| 15 | Seasoned | Fellowship | Complete a level with two or more heroes | 10 |
| 16 | Seasoned | Close Call | Finish a level with a hero on less than 50 health | 10 |
| 17 | Seasoned | Many Faces | Play as 4 different heroes | 10 |
| 18 | Seasoned | Battle-Hardened | Raise a hero to level 20 | 10 |
| 19 | Heroic | Lord of the Castle | Every Castle level (A1, A6, A3, A4, A5) | 25 |
| 20 | Heroic | King of the Mountain | Every Mountain level (B1-B6) | 25 |
| 21 | Heroic | Sand Walker | Every Desert level (C1-C5) | 25 |
| 22 | Heroic | Heart of the Forest | Every Forest level (D1-D5) | 25 |
| 23 | Heroic | Town Crier | Every Town level (G1-G5) | 25 |
| 24 | Heroic | Frostbitten | Every Ice level (I1-I5) | 25 |
| 25 | Heroic | Dream Walker | Every Dream level (J1, J3, J4, J5) | 25 |
| 26 | Heroic | Head in the Clouds | Every Sky level (K2-K5) | 25 |
| 27 | Heroic | Untouchable | Complete a level lasting at least a minute without any hero taking a hit | 25 |
| 28 | Heroic | Iron Will | Defeat a realm boss without any hero falling | 25 |
| 29 | Heroic | Bestiary | Slay 20 different kinds of creature | 25 |
| 30 | Legendary | Keeper of the Runes | Hold all 13 runestones with one hero | 50 |
| 31 | Legendary | Legend Slayer | Defeat all 11 bosses | 50 |
| 32 | Legendary | Skorne Falls | Defeat Skorne in his own lair (F2) | 50 |
| 33 | Legendary | Vault Raider | Enter all 9 secret levels | 50 |
| 34 | Legendary | Army of One | Slay 25,000 enemies | 50 |
| 35 | Legendary | Dragon's Hoard | Pick up 10,000 treasures | 50 |
| 36 | Legendary | Living Legend | Raise a hero to level 99 | 50 |

The realm achievements cover each realm's normal path, boss level included. The four levels that the normal
order skips (A2, J2, J6, K1) are not required.

## How they are detected (guest RAM, read only)

The tracker runs on the simulation thread after each run slice. It does nothing until the logic frame counter
(0x8021CC18) advances. Addresses come from `docs/game_state_map.md` and the decompiled headers in `src/game/`.

| Signal | Source |
|---|---|
| Kills, generators, treasure, keys, potions | Per-player counters at player +0x1CC / +0x1D0 / +0x1D4 / +0x1D8 / +0x1DC. Only gains made in play (state 0x400F) count. A hero's first sight, a reset or a saved-hero load sets a new baseline. |
| Frenzy | Kill gains within a sliding 5-second window of game time (0x8021CF58) |
| Hits, food | Health (+0x758) drops of 2 or more are hits (the slow drain is about 1 per second). A rise of 40 to 160 from below 100 is food. Buying health adds more than that. |
| Falls | Player state (+0xC8) changes from 1 to 10 or 11 during the level |
| Power-ups | A timed power-up slot (+0x108, 10 x 16 bytes, seconds at +8) starting |
| Hero class / level / runestones | +0x08 (0..15), +0x7A0 (1..99), +0x7B8 (13 bits) |
| Creature kinds | A creature record (0x80220BB0, stride 0x368) changes from state 1 to state 10 (dying). Kinds 0..29 count; bosses are excluded. |
| Barrels and chests | Class-2 items (array at 0x8021CDA8, 0xD8 bytes each) freed (+0xAC = 0xFFFF) or destroyed (+0xB7 = 0xFF) |
| Level complete | The game state enters the tally (0x4011) from a level played. Level id 0x8021CBE8 = realm << 8 \| index. Level type 0x8021D16C 0x1E..0x28 = boss level, 0x27 = Skorne's lair (F2). |
| Secret levels | Entering realm 12 (S1..S9) |

No recording happens when:
- the session is not a play session (tests and diagnostics);
- an input replay is running;
- the auto-player (`GDL_AUTOPLAY`) is running.

The screen says when recording is off.

## Saves

`<saves>/achievements.ini` stores lifetime totals, the bit sets (classes, kinds, bosses, secret levels, completed
levels per realm) and `unlocked.<key>=<unix time>`. It is written at most every 10 seconds when something changed,
and at exit. The file lives in the saves folder, so RecompLauncher backups and cloud saves include it.

## RecompLauncher

RecompLauncher does not take achievements in `recomplauncher.json`. It hosts one list per recomp, defined by the
Recomp Achievements spec (github.com/elripalda/RecompAchievements, `docs/SPEC.md`), and the game reports unlocks
over the launcher's session channel:

- **Connection:** the launcher sets `RL_SESSION`. `runtime/achievements/rl_client.cpp` connects to the named pipe
  (Windows) or Unix socket and sends `{"t":"hello","sdk":1,"console":"","memory":false,"version":"1.0"}`.
- **Messages:**
  - The client answers the launcher's `list` with `list_ok` (no memory rules).
  - It sends `{"t":"event","name":"ach_<key>","frame":N}` for each unlock.
  - After connecting it resends every earlier unlock; the launcher unlocks each achievement once.
- **No launcher:** without `RL_SESSION` the client does nothing.
- **Hosted list:** `runtime/achievements/recomp_achievements.json`. It is the `events` list with `event`, `title`,
  `description`, `points` and `type` for all 36 achievements, and is generated from `definitions()` (rerun the
  generator after changing the list). Submit it through the developer hub
  (recompstore.com/hub, PC recomps > Achievements) once the recomp is claimed there. Its `game` value must be the
  recomp id the launcher assigns. `gauntletdarklegacy` is a placeholder until then.
- **SDK:** the SDK is not vendored. The client follows the published protocol (one JSON object per line). The SDK's
  licence permits use in a game, but the plain protocol needs none of its code.
