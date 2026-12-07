r"""Offline summed-level check of the combat designs (explosions by size, gore bursts, a death per family).

Imitates the sound engine (docs/audio/SOUND_ENGINE.md): every clip normalised to -18 dBFS RMS over its loudest 50 ms
with the sample peak at most -1 dBFS; per play a random file per layer, pitch +-PITCH_VAR (resampled), level +-1 dB,
`chance`, `delay`, `max` cap with a 125 ms fade; rule gain, master_gain_db -3 and a loud cue volume (224/255).
Prints/writes the summed peak and loudest-50 ms RMS per design (200 random stacks) to build/agent_combat/mixcheck.md.
The engine bus limiter (-1 dBFS) is NOT applied, so a peak above -1 dBFS here means the limiter would duck the mix.
Generic pools are resolved through build_sound_map.compute_pools (read only, writes nothing).
    python tools/audio/combat/mixcheck.py [--n 200]
"""
import argparse
import json
import pathlib
import sys

import numpy as np

HERE = pathlib.Path(__file__).resolve().parent
ROOT = HERE.parents[2]
sys.path[:0] = [str(HERE), str(ROOT / "tools/audio"), str(ROOT / "tools/audio/footsteps")]
import common  # noqa: E402
import pools as cp  # noqa: E402

RATE = 48000
CUE_VOL_DB = 20 * np.log10(224 / 255)
MASTER_DB = -3.0


def norm(x):
    w = int(.05 * RATE)
    if len(x) < w:
        x = np.pad(x, (0, w - len(x)))
    c = np.concatenate([[0], np.cumsum(x * x)])
    rms = np.sqrt(np.max(c[w:] - c[:-w]) / w) + 1e-12
    x = x * (10 ** (-18 / 20) / rms)
    pk = np.max(np.abs(x))
    return x * min(1.0, 10 ** (-1 / 20) / pk) if pk > 0 else x


_cache = {}


def clip(path):
    if path not in _cache:
        p = ROOT / path
        x = common.read_wav16(p)[0] if p.suffix.lower() == ".wav" else common.decode(p)
        _cache[path] = norm(x[: RATE * 8])
    return _cache[path]


def opts(s):
    d = {"max": 3.0, "chance": 1.0, "delay": 0.0}
    for t in s.split():
        k, v = t.split("=")
        if k in d:
            d[k] = float(v)
    return d


def play(layers, pools, rng):
    out = np.zeros(RATE * 6)
    for pool, _mode, g, pv, o in layers:
        o, files = opts(o), pools.get(pool)
        if not files or rng.random() >= o["chance"]:
            continue
        x = clip(files[rng.integers(len(files))])
        r = 1 + rng.uniform(-pv, pv)
        if r != 1:
            x = np.interp(np.arange(0, len(x) - 1, r), np.arange(len(x)), x)
        n = int(o["max"] * RATE)
        if len(x) > n:
            x = x[:n].copy()
            f = min(n, int(.125 * RATE))
            x[-f:] *= np.linspace(1, 0, f)
        x = x * 10 ** ((g + rng.uniform(-1, 1) + MASTER_DB + CUE_VOL_DB) / 20)
        d = int(o["delay"] * RATE)
        m = min(len(x), len(out) - d)
        out[d:d + m] += x[:m]
    return out


def stats(y):
    w = int(.05 * RATE)
    c = np.concatenate([[0], np.cumsum(y * y)])
    rms = np.sqrt(np.max(c[w:] - c[:-w]) / w)
    return 20 * np.log10(np.max(np.abs(y)) + 1e-12), 20 * np.log10(rms + 1e-12)


def all_pools():
    import build_sound_map as bsm  # read only: compute_pools has no side effects
    index = json.loads((ROOT / "build/audio_library_index.json").read_text(encoding="utf-8"))
    gen, _missing = bsm.compute_pools(index)
    out = {k: [f["path"] for f in v] for k, v in gen.items()}
    out.update(cp.combat_pools())
    return out


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--n", type=int, default=200)
    a = ap.parse_args()
    pools = all_pools()
    designs = [(f"XP {k}", v) for k, v in cp.XP.items()] + [("GOLEM KILL", cp.GOLEM_KILL)]
    designs += [(f"GORE/{n}", lay) for _b, n, lay in cp.gore_rules()]
    designs += [(f"death {k}", v[0]) for k, v in cp.FAM.items()] + [(f"hurt {k}", v[1]) for k, v in cp.FAM.items()]
    rng = np.random.default_rng(7)
    rows = ["## Summed level check (tools/audio/combat/mixcheck.py)", "",
            f"{a.n} random stacks per design; engine normalisation, rule gains, master -3 dB, cue volume 224/255; "
            "before the engine's -1 dBFS bus limiter. Peak p95 above -1 dBFS would be limited.", "",
            "| design | peak median dBFS | peak p95 | peak max | loudest 50 ms RMS median |", "| --- | ---: | ---: | ---: | ---: |"]
    worst = []
    for name, lay in designs:
        s = np.array([stats(play(lay, pools, rng)) for _ in range(a.n)])
        pk, rm = s[:, 0], s[:, 1]
        rows.append(f"| {name} | {np.median(pk):.1f} | {np.percentile(pk, 95):.1f} | {pk.max():.1f} | {np.median(rm):.1f} |")
        worst.append((np.percentile(pk, 95), name))
        print(rows[-1], flush=True)
    rows += ["", "Highest p95 peaks: " + ", ".join(f"{n} {p:.1f}" for p, n in sorted(worst)[-5:][::-1]), ""]
    out = ROOT / "build/agent_combat/mixcheck.md"
    out.write_text("\n".join(rows) + "\n", encoding="utf-8")
    print("->", out)


if __name__ == "__main__":
    main()
