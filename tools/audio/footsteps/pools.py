"""Footstep pools and STEP/* host rules for tools/audio/build_sound_map.py (plain data, no audio processing).

step_pools()        -> {pool name: [repo-relative WAV paths]} from curated_footsteps/MANIFEST.json (slice_steps.py)
step_pool_entries() -> the same as build_sound_map pool entries ({"path", "seconds", "source"})
step_rules()        -> [(bank, name, layers)], layers = (pool, mode, gain_db, pitch_var, opts) like host_synthetic_rules()

Surfaces must match FloorMat / kMatSuffix in runtime/sound_engine.cpp. Pools:
  step_<surface>                 every curated one-shot of the surface (also used by the arcade S_STEP* rules)
  step_<surface>_<heavy|light|soft>  by footwear weight; topped up from the neighbouring weight to at least MIN_POOL
  gear_armour, gear_leather      per-step gear layers; step_giant, step_skitter, step_paw, step_bone locomotion layers
Gain staging: player steps arrive with the arcade cue volume (127/255, about -6 dB) and the engine's walk/run level
(0 to -4.4 dB); every clip is normalised (loudest 50 ms at -18 dBFS RMS), so the gains below are the real balance.
Player steps sit about 6-9 dB under the combat layers; enemy steps a further 6-8 dB under the player's.
"""
import json
import pathlib

ROOT = pathlib.Path(__file__).resolve().parents[3]
MANIFEST = ROOT / "third_party/audio_library/sfx/curated_footsteps/MANIFEST.json"

SURFACES = ["stone", "wood", "metal", "water", "snow", "sand", "grass", "ice", "mud", "gravel", "carpet"]
WEIGHTS = ["heavy", "light", "soft"]
MIN_POOL = 8
FILL = {"heavy": ["light", "soft"], "light": ["heavy", "soft"], "soft": ["light", "heavy"]}
LAYER_POOLS = {"gear_armour": "gear_armour", "gear_leather": "gear_leather", "step_giant": "giant",
               "step_skitter": "skitter", "step_paw": "paw", "step_bone": "bone"}

# Per-surface trim (dB): broadband crunchy surfaces read louder than a stone heel at the same RMS.
TRIM = {"stone": 0, "wood": 0, "metal": -1.5, "water": -1, "snow": -1, "sand": 0, "grass": -2, "ice": -0.5, "mud": -1,
        "gravel": -1.5, "carpet": 1}
MAX = {"water": 1.0, "mud": 0.9}  # length caps (s); the clips already end on their own decay


def _files():
    data = json.loads(MANIFEST.read_text(encoding="utf-8"))
    return data["files"]


def step_pools():
    files = _files()
    by = {}
    for f in files:
        by.setdefault((f["class"], f["weight"]), []).append(f)
    pools = {}
    for s in SURFACES:
        alls = [f for w in WEIGHTS for f in by.get((s, w), [])]
        pools[f"step_{s}"] = sorted(f["file"] for f in alls)
        for w in WEIGHTS:
            own = list(by.get((s, w), []))
            if len(own) < MIN_POOL:
                target = sorted(f["measure"]["low"] for f in own)[len(own) // 2] if own else None
                for nb in FILL[w]:
                    extra = list(by.get((s, nb), []))
                    if target is not None:  # closest in low-band share to this weight's own files first
                        extra.sort(key=lambda f: abs(f["measure"]["low"] - target))
                    own += extra[: MIN_POOL - len(own)]
                    if len(own) >= MIN_POOL:
                        break
            pools[f"step_{s}_{w}"] = sorted(f["file"] for f in own)
    for pool, cls in LAYER_POOLS.items():
        pools[pool] = sorted(f["file"] for f in files if f["class"] == cls)
    return pools


def step_pool_entries():
    seconds = {f["file"]: f["measure"]["dur"] for f in _files()}
    return {name: [{"path": p, "seconds": seconds.get(p, 0.0), "source": "curated_footsteps"} for p in paths]
            for name, paths in step_pools().items()}


def step_rules():
    out = []
    for s in SURFACES:
        M, t, mx = s.upper(), TRIM[s], MAX.get(s, 0.8)
        cap = f"max={mx}"
        # Player hero classes (STEP/PLR_*, raised for each arcade player footstep by SoundEngine::player_step)
        out.append(("STEP", f"PLR_HEAVY_{M}", [(f"step_{s}_heavy", "layer", -9 + t, .05, cap),
                                               ("gear_armour", "layer", -17, .08, "chance=0.8 max=0.45")]))
        out.append(("STEP", f"PLR_LIGHT_{M}", [(f"step_{s}_light", "layer", -10.5 + t, .06, cap),
                                               ("gear_leather", "layer", -20, .08, "chance=0.5 max=0.4")]))
        out.append(("STEP", f"PLR_SOFT_{M}", [(f"step_{s}_soft", "layer", -12 + t, .06, cap),
                                              ("gear_leather", "layer", -19, .08, "chance=0.6 max=0.4")]))
        # Enemy locomotion classes (stride-accumulated in SoundEngine::update_world_taps)
        out.append(("STEP", f"ENEMY_ARMOUR_{M}", [(f"step_{s}_heavy", "layer", -16 + t, .07, cap),
                                                  ("gear_armour", "layer", -22, .10, "chance=0.85 max=0.45")]))
        out.append(("STEP", f"ENEMY_BOOT_{M}", [(f"step_{s}", "layer", -17 + t, .08, cap)]))
        out.append(("STEP", f"ENEMY_SHAMBLE_{M}", [(f"step_{s}_soft", "layer", -18 + t, .10, cap),
                                                   ("gear_leather", "layer", -23, .12, "chance=0.5 max=0.4")]))
        out.append(("STEP", f"ENEMY_SKEL_{M}", [(f"step_{s}_light", "layer", -19 + t, .08, cap),
                                                ("step_bone", "layer", -18, .12, "chance=0.8 max=0.35")]))
        out.append(("STEP", f"ENEMY_GIANT_{M}", [("step_giant", "layer", -9, .06, "max=0.9"),
                                                 (f"step_{s}_heavy", "layer", -14 + t, .06, cap)]))
        out.append(("STEP", f"ENEMY_PAW_{M}", [("step_paw", "layer", -18, .10, "max=0.35"),
                                               (f"step_{s}_soft", "layer", -23 + t, .10, "chance=0.5 " + cap)]))
        out.append(("STEP", f"ENEMY_SKITTER_{M}", [("step_skitter", "layer", -18, .12, "max=0.3"),
                                                   (f"step_{s}_soft", "layer", -25 + t, .12, "chance=0.35 " + cap)]))
        wet = "step_water_soft" if s == "water" else "step_mud_soft"
        out.append(("STEP", f"ENEMY_SLITHER_{M}", [(wet, "layer", -19, .10, "max=0.6"),
                                                   ("slime", "layer", -24, .12, "chance=0.25 max=0.5")]))
    out += [
        ("STEP", "ENEMY_HOVER", [("ethereal", "layer", -18, .10, "max=0.9")]),
        ("STEP", "ENEMY_WING", [("wings", "layer", -14, .10, "max=0.9")]),
    ]
    return out


if __name__ == "__main__":
    p = step_pools()
    print(" ".join(f"{k}:{len(v)}" for k, v in p.items()))
    print(len(step_rules()), "STEP rules")
    used = {l[0] for _, _, L in step_rules() for l in L}
    print("pools not defined here (from build_sound_map POOLS):", sorted(used - set(p)))
    empty = [k for k in used & set(p) if not p[k]]
    print("EMPTY:", empty)
