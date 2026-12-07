"""World emitters: positioned loops and one-shots on the things in each level that make a sound (docs/audio/WORLD_SOUNDS.md).

The scene renderer finds the sources (runtime/scene_render/scene_world_sound.inl -> runtime/world_sound_hints.h); this
file decides what each family sounds like and where it may sound, as sound map lines (docs/audio/SOUND_ENGINE.md,
"World emitters"):

    emitter  SCOPE KIND GAIN_DB REF FAR [voices=N] [mod=none|speed|gust|exposure] [pitch=P] [width=W] [max=S] FILE...
    emitshot SCOPE KIND GAIN_DB MIN_S MAX_S FAR [where=inside|top|edge] [pitch=P] [max=S] FILE...
    emitbox  SCOPE KIND X0 Y0 Z0 X1 Y1 Z1

For every KIND the most specific SCOPE with lines plays (level L0x..., else realm, else default), separately for loops and
one-shots, so a level or realm can recast one family (sky-deck boats are airships, the K2 raft is a raft) and families
that only make sense outdoors (flags in the wind, the wind at open deck edges) are listed only for the levels and realms
that are outdoors. Loops are normalised like ambience beds (-20 dBFS RMS) and one-shots like every effect clip; GAIN_DB
is the level at REF units. Everything sits under the ambience volume and ducks 30% under combat in the engine.

usage (the sound map generator calls world_lines(); the CLI is a dry run):
    python -I tools/audio/world/emitters.py                       # print the map lines
    python -I tools/audio/world/emitters.py --survey build/agent_world/survey/survey.json [--doc docs/audio/WORLD_SOUNDS.md]
        per level: the sources the survey found, the lines that play on them (the doc's per-level table)
    python -I tools/audio/world/emitters.py --measure             # measure every loop (stationarity, loop seam)
"""
import argparse, json, pathlib, sys

HERE = pathlib.Path(__file__).resolve().parent
ROOT = HERE.parents[2]
LIB = ROOT / "third_party/audio_library/sfx"

S26, SA, BSB, OGA, JC = "sonniss/2026/", "sonniss_archive/", "bigsoundbank/", "opengameart/", \
    "opengameart/ambience/jc-sounds-nature-ambient-pack-vol-1/AMB_Nature_Pack_Vol_1_"
W99 = "99sounds/water-sounds/99Sounds Water Sounds/"
ESM3 = S26 + "Epic Stock Media - Strange Game Ambient Loops 3/"
CUT = lambda src, stem: f"{src}/world_cuts/{stem}.flac"


def E(kind, gain, ref, far, files, voices=2, mod="none", pitch=0.0, width=1.0, max_s=30, why=""):
    return {"t": "emitter", "kind": kind, "gain": gain, "ref": ref, "far": far, "voices": voices, "mod": mod, "pitch": pitch,
            "width": width, "max": max_s, "files": files, "why": why}


def S(kind, gain, mn, mx, far, files, where="inside", pitch=0.08, max_s=8, why=""):
    return {"t": "emitshot", "kind": kind, "gain": gain, "min": mn, "max_wait": mx, "far": far, "where": where, "pitch": pitch,
            "max": max_s, "files": files, "why": why}


# ---- clip pools ----------------------------------------------------------------------------------------------------
LAVA_BUBBLE = [CUT("sonniss_archive", "lava_mudpot"), CUT("mixkit", "lava_bubbling_mixkit"), CUT("sonniss_archive", "lava_geyser_lap")]
LAVA_ROAR = [SA + "2018/Burning_House_t2_Fire_high_intensity_with_sizzling_and_some_debris_RE50_1.flac",
             CUT("opengameart", "bonfire_jc"), CUT("sonniss_archive", "brazier_metal_stove")]
LAVA_POPS = [CUT("sonniss_archive", f"lava_pop_{i:02d}") for i in range(1, 9)] + \
            ["mixkit/fire_explosion/big-volcano-lava-bubble-burst.wav", "mixkit/fire_explosion/volcano-lava-hiss.wav"]
LAVA_BURSTS = ["mixkit/fire_explosion/volcano-lava-and-ash-burst.wav", BSB + "lava_bubbling/quenching-cooling-1-s1694.flac",
               BSB + "lava_bubbling/quenching-cooling-3-s1696.flac"]
WATERFALL = [OGA + "stream-sounds/stream-waterfall/waterfall3.ogg", JC + "Water_Enviroments_Waterfall.mp3",
             BSB + "ambience_beds/small-waterfall-2-s0219.ogg"]
RIVER = [BSB + "ambience_beds/mountain-stream-1-s2754.flac", W99 + "WATRFlow_Moderate Water Stream 01_SLK_WATERSOUNDS.wav",
         W99 + "WATRFlow_Gentle Water Stream 01_SLK_WATERSOUNDS.wav", OGA + "stream-sounds/stream-waterfall/stream1.ogg",
         JC + "Water_Enviroments__Underground_River_.mp3"]
POOL = [S26 + "Epic Stock Media - Public Spaces - Storms Lakes Parks and Rural Nature Exteriors/WATRLap_Summer Tennessee Lake Dock Water Ripples Wake Wave Gentle 05 Distant_ESM_CPS.wav",
        W99 + "WATRWave_Calm Water Wave On The Beach 01_SLK_WATERSOUNDS.wav", JC + "Water_Enviroments_Peaceful_Lake_.mp3"]
SEA = [S26 + "Just Sound Effects - Rocky Coast of Norway/WATRWave_Soft Waves Cliffs_JSE_RCoN_Stereo.wav",
       S26 + "Just Sound Effects - Rocky Coast of Norway/WATRWave_Medium Waves at Pebble Beach_JSE_RCoN_Stereo.wav",
       W99 + "WATRSurf_Continuous Water Surf 01_SLK_WATERSOUNDS.wav", JC + "Water_Enviroments_Ocean_Waves.mp3"]
GULLS_BED = [SA + "2019/205300 - Crazy Harbor Seagulls - Loop.flac", CUT("bigsoundbank", "gulls_harbor_bsb")]
GULL_CALLS = [SA + f"ambience_cuts/gull_calls_{i:02d}.flac" for i in range(1, 6)]
SWAMP = [BSB + "ambience_beds/froux-peat-bogs-s1349.flac", JC + "Water_Enviroments_Swamp.mp3", CUT("sonniss_archive", "lava_mudpot")]
SWAMP_BLUBS = [CUT("bigsoundbank", f"swamp_blub_{i:02d}") for i in range(1, 7)] + \
              [OGA + "40-cc0-water-splash-slime-sfx/bubble_01.ogg", OGA + "40-cc0-water-splash-slime-sfx/bubble_03.ogg"]
TORCH = [BSB + "torch_campfire_loop/fireplace-4-s2856.flac", BSB + "torch_campfire_loop/wood-stove-s0933.wav",
         SA + "2018/Burning_House_t4_Fire_low_intensity_with_crackling_MKH8060.flac", CUT("bigsoundbank", "torch_fireplace1")]
BRAZIER = [SA + "2018/Burning_House_t2_Fire_high_intensity_with_sizzling_and_some_debris_RE50_1.flac",
           CUT("opengameart", "bonfire_jc"), CUT("sonniss_archive", "brazier_metal_stove")]
CANDLE = [BSB + "magic_portal_hum/sparkling-candle-1-s1278.flac", JC + "_Fire_Elemental_Torch_Flame.mp3"]
BEACON = [SA + "2018/Burning_House_t4_Fire_low_intensity_with_crackling_MKH8060.flac", CUT("opengameart", "bonfire_jc")]
ICE_GROAN = [CUT("sonniss", "ice_field_groan")]
ICE_CRACKS = [BSB + f"ambience_spots/cracking-ice-{i}-s{2204 + i}.flac" for i in range(1, 5)] + \
             [SA + "2018/ice_freeze_crack_04.flac", SA + "2023/Bluezone_BC0278_ice_crack_break_002.flac",
              S26 + "Alexander Kopeikin - 100 kHz Designed Ice/ice, crack, ice block snapping-001.wav",
              S26 + "Alexander Kopeikin - 100 kHz Designed Ice/ice, surface cracking, fissure, fast, hard-003.wav",
              SA + "2017/ICE Thin Cracked Crust on Lake 16.flac"]
ICE_GROANS = [CUT("sonniss_archive", "ice_glacier_shift"), SA + "2017/Ice,Block,Crack,Distant,Medium_03.flac", SA + "2017/thin ice creaks.flac"]
CRYSTAL = [ESM3 + "MAGShim_Shimmer Loop Small Bell Metal Taps_ESM_SGA3.wav", SA + "2023/Dream_Drone_09.flac"]
CHIMES = [BSB + f"ambience_spots/chimes-butterfly-{i}-s{2086 + i}.flac" for i in range(1, 6)] + \
         [BSB + f"magic_portal_hum/chimes-dream-{i}-s{2078 + i}.flac" for i in range(1, 5)]
PORTAL = [S26 + "Alexander Kopeikin - Emotion and Magic/magic, energy flow, astral travel-015.wav",
          ESM3 + "DSGNSynth_Dark Loop Mystic Forest Tonal Steady Synth_ESM_SGA3.wav",
          ESM3 + "DSGNSynth_Scifi Loop Ship Reactor Synth Layer Layered Saw Buzz_ESM_SGA3.wav",
          SA + "2018/Coal Mine, Mine Shaft, Bottom Level, Room Tone, Tone, Hum.flac"]
FIELD = [ESM3 + "DSGNSynth_Scifi Loop Ship Reactor Synth Layer Layered Saw Buzz_ESM_SGA3.wav",
         SA + "2017/Hvac,Cooling unit,Refrigerator,Int,Drone,Rattle,Roomtone,Loop.flac",
         S26 + "Jake Fielding - Fridge Hums Vol.2/MACHAppl_Deep Fridge Hum, Buzz, Electric Tone, Deep_Jake Fielding_Fridge Hums Pt2.wav"]
GENERATOR = [SA + "2020/INT Torture Chamber, Roomtone, Lights, Hum, Air.flac", SA + "2023/DSGNDron_EMF_Designed_Drone_Ambience_Forbidden_Cave.flac",
             SA + "2018/Coal Mine, Mine Shaft, Bottom Level, Room Tone, Tone, Hum.flac",
             SA + "2017/Hvac,Cooling unit,Refrigerator,Int,Drone,Rattle,Roomtone,Loop.flac"]
STEAM = [SA + "2018/GEY Steam release hot with medium pressure and light muddy bubbles.flac", SA + "2015/Water_Drain_Sewer_Fienup_005.flac",
         CUT("sonniss_archive", "lava_geyser_lap")]
HISS = ["mixkit/fire_explosion/volcano-lava-hiss.wav", BSB + "lava_bubbling/quenching-cooling-1-s1694.flac",
        BSB + "lava_bubbling/quenching-cooling-3-s1696.flac"]
CAULDRON = [CUT("sonniss", "cauldron_crackle"), BSB + "lava_bubbling/boiling-water-s0149.wav"]
FOUNTAIN = [BSB + "world/fountain-of-a-japanese-temple-s0913.ogg", OGA + "stream-sounds/stream-waterfall/loudstream.ogg",
            BSB + "ambience_beds/small-waterfall-2-s0219.ogg"]
# drops-of-water-3 (s1386) decodes to the same audio as -2 (s1385): left out
DRIP = [BSB + f"cave_ambience_drips/drops-of-water-{i}-s{1383 + i}.flac" for i in (1, 2, 4)]
FLAG = [CUT("bigsoundbank", "flag_wind_bsb")]
FLAG_SNAPS = [BSB + "ambience_spots/flag-1-s1787.flac", BSB + "ambience_spots/flag-3-s1789.flac",
              BSB + "ambience_spots/flag-4-s1790.flac", BSB + "ambience_spots/flag-7-s1793.flac"]
CHAIN_CLINKS = [BSB + f"ambience_cuts/chain_rattles_{i:02d}.flac" for i in range(1, 9)]
ROPE_LOOP = [CUT("bigsoundbank", "rope_creak_bsb"), BSB + "world/big-rope-s3426.flac"]
ROPE_CREAKS = [BSB + f"ambience_cuts/rope_creaks_{i:02d}.flac" for i in range(1, 9)]
MACHINE = [BSB + "lever_winch_crank/mill-wheel-bladed-s2768.flac", OGA + "100-cc0-sfx-2/sfx100v2_loop_machine_01.ogg",
           ESM3 + "AMBRoom_Factory Loop Heavy Machinery Tonal Roomtone Dark Wind Vent_ESM_SGA3.wav",
           BSB + "lever_winch_crank/manual-chain-hoist-mounted-s1133.flac"]
MACHINE_CLANKS = ["mixkit/gate_chains/gear-lock-sound.wav", "mixkit/gate_chains/gear-metallic-lock-sound.wav",
                  BSB + "lever_winch_crank/ratchet-tensioner-s1824.flac"]
MOVER = [CUT("bigsoundbank", "mover_stone_grind"), BSB + "lever_winch_crank/manual-winch-1-s0901.wav",
         BSB + "lever_winch_crank/manual-chain-hoist-mounted-s1133.flac"]
WAKE = [POOL[0], W99 + "WATRSurf_Short Ocean Water Splash 02_SLK_WATERSOUNDS.wav", W99 + "WATRWave_Calm Water Wave On The Beach 01_SLK_WATERSOUNDS.wav"]
HULL = [CUT("sonniss_archive", "boat_berth_creak"), "mixkit/gate_chains/ship-hull-creak.wav", BSB + "world/big-rope-s3426.flac"]
SLAPS = [CUT("99sounds", f"wave_slap_{c}_{i:02d}") for c, n in (("a", 5), ("b", 5), ("c", 4)) for i in range(1, n + 1)]
RIGGING = [CUT("bigsoundbank", "masts_whistling_bsb"), BSB + "world/masts-whistling-2-s2444.flac"]
WIND = [SA + "2018/wind_harsh_mountain_02_30_loop.flac", S26 + "344 Audio - Extreme Winds Vol. 1/WINDDsgn_EXT, Eye Of The Storm_344 Audio_Extreme Winds Vol 1.wav",
        SA + "2017/Wind,Ext,Whoosh,Whistle,Howl,Ringing.flac", BSB + "ambience_beds/strong-wind-3-s0153.ogg",
        SA + "2018/Wind Gusts 2016 Lookout Snow - Biggest Gusts Long.flac"]
BIRDS = [BSB + f"ambience_spots/flight-bird-{i}-s{2890 + i}.flac" for i in range(1, 5)]

# ---- families everywhere (default scope) ---------------------------------------------------------------------------
DEFAULT = [
    E("lava", -8, 5, 45, LAVA_BUBBLE, voices=3, pitch=.08, max_s=40, why="bubbling, popping molten rock"),
    E("lava", -17, 10, 70, LAVA_ROAR, voices=1, pitch=.05, why="heat-shimmer roar of a big lava field"),
    S("lava", -9, 1.2, 4.5, 35, LAVA_POPS, where="top", pitch=.15, why="bubbles bursting on the surface"),
    S("lava", -12, 8, 22, 45, LAVA_BURSTS, where="top", pitch=.1, why="occasional gas bursts and hisses"),
    E("waterfall", -4, 6, 75, WATERFALL, voices=2, pitch=.04, max_s=40, why="falling water, wide"),
    E("river", -9, 4, 45, RIVER, voices=3, pitch=.04, why="flowing water along the river's length"),
    E("pool", -16, 3, 18, POOL, voices=2, pitch=.05, why="gentle lapping at the water's edge"),
    E("sea", -9, 12, 140, SEA, voices=2, pitch=.03, max_s=40, why="waves on open water"),
    E("sea", -24, 15, 120, GULLS_BED, voices=1, why="distant gulls over the sea"),
    S("sea", -16, 7, 20, 120, GULL_CALLS, pitch=.08, why="single gull calls"),
    E("swamp", -13, 4, 30, SWAMP, voices=3, pitch=.1, why="bubbling marsh and slime"),
    S("swamp", -14, 1.5, 6, 25, SWAMP_BLUBS, where="top", pitch=.12, why="mud bubbles bursting"),
    E("torch", -15, 1.5, 14, TORCH, voices=4, pitch=.1, why="crackling torch flames"),
    E("brazier", -12, 2.5, 26, BRAZIER, voices=3, pitch=.08, why="big fires, fire bowls, fire portals"),
    E("candle", -24, 1, 6, CANDLE, voices=2, pitch=.1, why="soft candle and lamp flames"),
    E("beacon", -14, 3, 32, BEACON, voices=2, pitch=.06, why="beacon fires"),
    E("crystal", -18, 2, 14, CRYSTAL, voices=2, pitch=.1, why="shimmering crystals and twinkles"),
    S("crystal", -20, 6, 16, 14, CHIMES, pitch=.1, why="crystal chimes"),
    E("portal", -15, 2.5, 22, PORTAL, voices=2, pitch=.12, why="teleporter pads, portals and runes humming"),
    S("portal", -22, 8, 20, 12, CHIMES, pitch=.12, why="portal sparkle"),
    E("field", -16, 2, 18, FIELD, voices=2, pitch=.06, why="force fields and lasers buzzing"),
    S("field", -20, 3, 9, 12, ["mixkit/lightning_electric/static-electric-crackles.wav"], pitch=.15, why="static crackle"),
    E("generator", -13, 2.5, 25, GENERATOR, voices=3, pitch=.12, why="monster generators droning"),
    E("steam", -14, 3, 26, STEAM, voices=2, pitch=.08, why="steam, vents and gas"),
    S("steam", -15, 5, 14, 20, HISS, pitch=.12, why="steam hisses"),
    E("cauldron", -13, 2, 18, CAULDRON, voices=2, pitch=.08, why="bubbling cauldrons"),
    E("fountain", -10, 3, 30, FOUNTAIN, voices=2, pitch=.04, why="fountains"),
    E("drip", -18, 2, 16, DRIP, voices=3, pitch=.1, max_s=22, why="dripping water"),
    S("drip", -20, 3, 9, 12, ["mixkit/ambience/water-drop-splashes-in-cave.wav"], pitch=.15, why="single drops into a puddle"),
    S("chain", -17, 4, 12, 14, CHAIN_CLINKS, pitch=.1, why="hanging chains clinking"),
    E("chain", -21, 2, 12, ROPE_LOOP, voices=1, mod="gust", pitch=.08, why="ropes and chains creaking"),
    E("machine", -12, 4, 35, MACHINE, voices=2, pitch=.05, why="gears, cranks and mills turning"),
    S("machine", -18, 5, 14, 22, MACHINE_CLANKS, pitch=.08, why="gear clanks"),
    E("mover", -10, 4, 40, MOVER, voices=2, mod="speed", pitch=.06, why="moving platforms, lifts and bridges"),
    E("boat", -9, 4, 40, WAKE, voices=1, mod="speed", pitch=.04, why="the hull's wake through the water"),
    E("boat", -16, 3, 25, HULL, voices=1, mod="speed", pitch=.05, why="hull and rope creak"),
    S("boat", -12, .8, 2.6, 25, SLAPS, where="edge", pitch=.1, why="waves slapping the hull"),
]

# Outdoor-only families: flags in the wind, and the wind at the open edge of a deck or rampart.
FLAG_LINES = [E("flag", -16, 3, 26, FLAG, voices=3, mod="gust", pitch=.08, why="flags and banners in the wind"),
              S("flag", -14, 4, 12, 22, FLAG_SNAPS, pitch=.1, why="cloth snapping in gusts")]
FLAG_SCOPES = ["L0x100", "L0x105", "L0x200", "L0x202", "L0x301", "L0x302", "L0x304", "L0x700", "L0x702", "8", "L0x900", "L0x901",
               "L0xA00", "L0xA01", "L0xA04", "11", "L0xC05", "L0xC08"]
WIND_LINES = [E("windedge", -5, 2, 18, WIND, voices=1, mod="exposure", max_s=40, why="wind tearing past the open edge")]
WIND_SCOPES = ["L0x105", "L0x200", "L0x202", "L0x301", "L0x302", "8", "L0x901", "L0x903", "11", "L0xC08"]
SKY = WIND_LINES + [S("windedge", -18, 10, 28, 40, BIRDS, pitch=.1, why="birds flying past the sky decks")]

SCOPED = {
    # ice: the ice realm only. Battlefield H2's gorge floor uses CREVASSE textures (snow, not a frozen lake) and stays
    # silent; the Secret S6 boardwalk reuses ICE_WATER for its open harbour water, so there it laps like water.
    "9": [E("ice", -14, 8, 60, ICE_GROAN, voices=2, pitch=.1, max_s=45, why="ice sheet groaning"),
          S("ice", -12, 3, 11, 55, ICE_CRACKS, pitch=.1, why="ice cracking"),
          S("ice", -10, 14, 35, 90, ICE_GROANS, pitch=.08, max_s=12, why="deep shifts of the ice")],
    "L0xC05": [E("ice", -16, 3, 18, POOL, voices=2, pitch=.05, why="harbour water (ICE_WATER texture) lapping")],
    # sky decks: the ships are airships (creak, rigging in the wind, rope creaks), birds at the deck edges
    "11": SKY + [E("boat", -12, 4, 45, HULL[:1] + ROPE_LOOP, voices=2, pitch=.05, why="airship hull and rope creak"),
                 E("boat", -15, 5, 45, RIGGING, voices=1, mod="gust", why="rigging whistling"),
                 S("boat", -16, 4, 10, 30, ROPE_CREAKS, pitch=.1, why="ropes creaking")],
    # Sky K2: a raft on the lake
    "L0xB01": [E("boat", -8, 4, 40, WAKE, voices=1, mod="speed", pitch=.04, why="the raft's wake"),
               E("boat", -17, 3, 25, ROPE_LOOP, voices=1, mod="speed", pitch=.05, why="raft lashings creaking"),
               S("boat", -11, .8, 2.6, 25, SLAPS, where="edge", pitch=.1, why="waves slapping the raft")],
}


def all_scopes():
    out = {"default": list(DEFAULT)}
    for s in FLAG_SCOPES:
        out.setdefault(s, []).extend(FLAG_LINES)
    for s in WIND_SCOPES:
        if s != "11":
            out.setdefault(s, []).extend(WIND_LINES)
    for s, items in SCOPED.items():
        out.setdefault(s, []).extend(items)
    return out


def q(path, prefix):
    return f'"{prefix}{path}"'


def line_of(scope, e, prefix):
    files = " ".join(q(f, prefix) for f in e["files"])
    if e["t"] == "emitter":
        return (f"emitter {scope} {e['kind']} {e['gain']:g} {e['ref']:g} {e['far']:g} voices={e['voices']} mod={e['mod']} "
                f"pitch={e['pitch']:g} width={e['width']:g} max={e['max']:g} {files}")
    return (f"emitshot {scope} {e['kind']} {e['gain']:g} {e['min']:g} {e['max_wait']:g} {e['far']:g} where={e['where']} "
            f"pitch={e['pitch']:g} max={e['max']:g} {files}")


def world_lines(prefix="../../../third_party/audio_library/sfx/"):
    """The sound map lines of the world emitters and the library files they name that are missing."""
    missing = set()
    out = ["# World emitters (tools/audio/world/emitters.py, docs/audio/WORLD_SOUNDS.md): loops and one-shots on the sources",
           "# the scene renderer finds. emitter SCOPE KIND GAIN REF FAR ...; emitshot SCOPE KIND GAIN MIN MAX FAR ..."]
    for scope, items in all_scopes().items():
        for e in items:
            ok = [f for f in e["files"] if (LIB / f).exists()]
            missing.update(f for f in e["files"] if f not in ok)
            if ok:
                out.append(line_of(scope, dict(e, files=ok), prefix))
    return out, sorted(missing)


def plays(level_id, kind, kinds_of_scope):
    """Lines (scope, item) that play on KIND in a level: the most specific scope with lines for it, loops and shots apart."""
    realm = str(level_id >> 8)
    res = []
    for t in ("emitter", "emitshot"):
        for scope in (f"L0x{level_id:X}", realm, "default"):
            hit = [e for e in kinds_of_scope.get(scope, []) if e["kind"] == kind and e["t"] == t]
            if hit:
                res += [(scope, e) for e in hit]
                break
    return res


def dry_run(survey_path, doc=None):
    sv = json.loads(pathlib.Path(survey_path).read_text())
    scopes = all_scopes()
    rows = []
    for slug, d in sorted(sv.items(), key=lambda kv: (kv[1]["id"], kv[0])):
        lid = d["id"]
        found = {k: len(v) for k, v in d["kinds"].items()}
        cells = []
        for k, n in sorted(found.items()):
            p = plays(lid, k, scopes)
            if not p:
                cells.append(f"{k} {n}: silent ({'indoors: no wind' if k in ('flag', 'windedge') else 'not this realm'})")
                continue
            what = "; ".join(f"{e['why']} ({'loop' if e['t'] == 'emitter' else 'one-shots'}{'' if s == 'default' else ', ' + s})" for s, e in p)
            cells.append(f"{k} {n}: {what}")
        print(f"{slug} 0x{lid:X}")
        for c in cells:
            print("   ", c)
        rows.append((slug, lid, cells))
    if doc:
        table = ["| level | id | sources found (count): what plays |", "| --- | --- | --- |"]
        table += [f"| {slug} | 0x{lid:X} | {'<br>'.join(cells) or 'none'} |" for slug, lid, cells in rows]
        p = pathlib.Path(doc)
        text = p.read_text(encoding="utf-8")
        text = replace_section(text, "per-level table", table)
        text = replace_section(text, "clips table", clips_table())
        tmp = p.with_suffix(".md.tmp")
        tmp.write_bytes(text.encode("utf-8"))
        tmp.replace(p)


def replace_section(text, name, rows):
    a, b = f"<!-- {name} (emitters.py --doc) -->", f"<!-- end {name} -->"
    i, j = text.index(a) + len(a), text.index(b)
    return text[:i] + "\n" + "\n".join(rows) + "\n" + text[j:]


def clips_table():
    """Every clip the emitters use: family, file, licence and attribution (from the source manifests)."""
    sys.path.insert(0, str(HERE))
    import cuts  # noqa: E402
    derived = {}
    for m in LIB.glob("*/world_cuts/MANIFEST.json"):
        for e in json.loads(m.read_text(encoding="utf-8")):
            derived[e["file"].split("audio_library/sfx/", 1)[1]] = e
    use = {}
    for items in all_scopes().values():
        for e in items:
            for f in e["files"]:
                use.setdefault(f, set()).add(e["kind"])
    rows = ["| clip | used by | licence | attribution / source |", "| --- | --- | --- | --- |"]
    for f in sorted(use):
        d = derived.get(f)
        lic = d if d else cuts.licence_of(f)
        src = f"cut from `{d['derived_from'].split('audio_library/sfx/', 1)[1]}` at {d['offset_seconds']} s" + \
              (f", high-pass {d['highpass_hz']} Hz" if d.get("highpass_hz") else "") + "; " if d else ""
        att = lic.get("attribution_text") or lic.get("bundle") or ""
        rows.append(f"| `{f}` | {', '.join(sorted(use[f]))} | {lic.get('licence', '?')} | {src}{att} {lic.get('url', '')} |")
    return rows


def measure_all():
    sys.path.insert(0, str(HERE))
    import measure  # noqa: E402
    seen = set()
    for scope, items in all_scopes().items():
        for e in items:
            if e["t"] != "emitter":
                continue
            for f in e["files"]:
                if f in seen:
                    continue
                seen.add(f)
                r = measure.measure(f, e["max"])
                if "error" in r:
                    print("ERROR", f)
                    continue
                print(f"{e['kind']:9s} {r['seconds']:5.1f}s st {r['stationarity_db']:5.2f} seam {r['seam_db']:5.2f} "
                      f"c {r['centroid_hz']:5d} speech {r['speech']:.2f} {f}")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--survey")
    ap.add_argument("--doc")
    ap.add_argument("--measure", action="store_true")
    a = ap.parse_args()
    if a.measure:
        return measure_all()
    if a.survey:
        return dry_run(a.survey, a.doc)
    lines, missing = world_lines()
    print("\n".join(lines))
    if missing:
        print("MISSING", *missing, sep="\n  ", file=sys.stderr)
        return 1


if __name__ == "__main__":
    sys.exit(main())
