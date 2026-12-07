"""Loop windows and one-shots cut for the world emitters (docs/audio/WORLD_SOUNDS.md "Clips").

usage: python -I tools/audio/world/cuts.py [--list]

Each spec below names a library recording (relative to third_party/audio_library/sfx). A "window" is the steadiest
stretch of SECONDS (smallest spread of the 500 ms RMS plus the level step at the engine's 2 s loop crossfade), optionally
high-passed (sub-heavy lava / ice recordings would otherwise be normalised by their rumble); a "shots" spec cuts the N
strongest onsets (at least 1.5 s apart) into one-shots with a 30 ms lead and a fade-out. Output: FLAC 48 kHz stereo
16-bit in <source>/world_cuts/, recorded in <source>/world_cuts/MANIFEST.json (derived_from, offset, seconds, processing,
bytes, SHA-256 and the source's licence). Existing outputs with the recorded hash are kept. Only ffmpeg is run.
"""
import argparse, hashlib, json, pathlib, subprocess, sys

import numpy as np
from scipy import signal

ROOT = pathlib.Path(__file__).resolve().parents[3]
LIB = ROOT / "third_party/audio_library/sfx"
RATE = 48000
S26 = "sonniss/2026/"
SA = "sonniss_archive/"

# (kind, source, out stem, seconds | count, high-pass Hz or 0, shot length s)
SPECS = [
    ("window", SA + "2016/G4F SFX07-YNP-MUDPOT-Norris 2.flac", "lava_mudpot", 45, 45, 0),
    ("window", "mixkit/ambience/bubbling-volcano-lava.wav", "lava_bubbling_mixkit", 40, 70, 0),
    ("window", SA + "2018/GEY Geyser hot water lapping and splashing with light pressure steam and bubbles.flac", "lava_geyser_lap", 45, 0, 0),
    ("window", S26 + "Alexander Kopeikin - 100 kHz Designed Ice/ice, movement, ice drift, ice field cracking up, initial, wide-001.wav",
     "ice_field_groan", 45, 50, 0),
    ("window", SA + "2018/glacier_huge_shift_01.flac", "ice_glacier_shift", 19, 35, 0),
    ("window", "bigsoundbank/ambience_beds/flag-in-the-wind-1-s1632.flac", "flag_wind_bsb", 40, 0, 0),
    ("window", S26 + "344 Audio - Haunting Ambiences Vol. 5/FIRECrkl_Fire Crackling, Popping, Witch's Cauldron_344 Audio_Haunting Ambiences Vol 5.wav",
     "cauldron_crackle", 40, 40, 0),
    ("window", SA + "2017/DA 03 Dock Ambience_09_ Boat, Berth, Creak, Port_T09.flac", "boat_berth_creak", 40, 40, 0),
    ("window", "bigsoundbank/world/gulls-on-the-harbor-s2573.flac", "gulls_harbor_bsb", 45, 0, 0),
    ("window", "bigsoundbank/world/rope-s3417.flac", "rope_creak_bsb", 40, 0, 0),
    ("window", "bigsoundbank/stone_grind_slide/tombstone-opening-s0580.wav", "mover_stone_grind", 20, 40, 0),
    ("window", SA + "2020/EFX SD Fire in Metal Stove 03.flac", "brazier_metal_stove", 40, 60, 0),
    ("window", "bigsoundbank/torch_campfire_loop/fireplace-1-s0030.wav", "torch_fireplace1", 40, 0, 0),
    ("window", "opengameart/ambience/jc-sounds-nature-ambient-pack-vol-1/AMB_Nature_Pack_Vol_1__Fire_Elemental_Large_Bonfire.mp3",
     "bonfire_jc", 40, 0, 0),
    ("window", "bigsoundbank/wind/masts-whistling-1-s2443.flac", "masts_whistling_bsb", 40, 0, 0),
    ("shots", "99sounds/water-sounds/99Sounds Water Sounds/WATRSurf_Short Ocean Water Splash 01_SLK_WATERSOUNDS.wav", "wave_slap_a", 5, 40, 1.4),
    ("shots", "99sounds/water-sounds/99Sounds Water Sounds/WATRSurf_Short Ocean Water Splash 02_SLK_WATERSOUNDS.wav", "wave_slap_b", 5, 40, 1.4),
    ("shots", "99sounds/water-sounds/99Sounds Water Sounds/WATRSurf_Short Ocean Water Splash 03_SLK_WATERSOUNDS.wav", "wave_slap_c", 4, 40, 1.4),
    ("shots", SA + "2016/G4F SFX07-YNP-MUDPOT-Norris 2.flac", "lava_pop", 8, 45, 1.2),
    ("shots", "bigsoundbank/ambience_beds/froux-peat-bogs-s1349.flac", "swamp_blub", 6, 60, 1.0),
]
FALLBACK_LICENCE = {
    "sonniss": ("Sonniss GDC Game Audio Bundle licence: royalty-free, commercial use in games, no attribution", "https://sonniss.com/gameaudiogdc"),
    "99sounds": ("99Sounds licence: royalty-free, commercial use, no attribution", "https://99sounds.org/license/"),
}


def decode(p, seconds=240):
    raw = subprocess.run(["ffmpeg", "-v", "error", "-i", str(p), "-t", str(seconds), "-f", "f32le", "-ac", "2", "-ar", str(RATE), "-"],
                         capture_output=True).stdout
    return np.frombuffer(raw, dtype=np.float32).reshape(-1, 2).copy()


def highpass(x, hz):
    if not hz:
        return x
    sos = signal.butter(4, hz / (RATE / 2), "high", output="sos")
    return signal.sosfiltfilt(sos, x, axis=0).astype(np.float32)


def db(v):
    return 20 * np.log10(np.maximum(v, 1e-9))


def best_window(x, seconds):
    n = int(seconds * RATE)
    if len(x) <= n:
        return 0, x
    m = x.mean(axis=1)
    half = RATE // 2
    blk = db(np.sqrt(np.add.reduceat(m[: len(m) // half * half] ** 2, np.arange(0, len(m) // half * half, half)) / half))
    nb, best = n // half, None
    for s in range(0, len(blk) - nb + 1):
        w = blk[s:s + nb]
        # spread of the window + the level step between its end (before the 2 s crossfade) and its start
        score = w.std() + abs(w[-5:-4].mean() - w[:1].mean()) * .5
        if best is None or score < best[0]:
            best = (score, s)
    off = best[1] * half
    return off, x[off:off + n]


def onsets(x, count, length, gap=1.5):
    m = np.abs(x).mean(axis=1)
    env = signal.lfilter([1.0], [1, -0.995], m)                   # ~4 ms smoothing
    rise = np.maximum(np.diff(env, prepend=env[0]), 0)
    order = np.argsort(rise)[::-1]
    picks = []
    for i in order:
        if len(picks) >= count:
            break
        if i < int(.05 * RATE) or i + int(length * RATE) > len(x):
            continue
        if all(abs(i - p) > gap * RATE for p in picks):
            picks.append(int(i))
    out = []
    for p in sorted(picks):
        a = p - int(.03 * RATE)
        seg = x[a:a + int(length * RATE)].copy()
        k = int(.3 * RATE)
        seg[-k:] *= np.linspace(1, 0, k)[:, None] ** 2
        seg[: int(.005 * RATE)] *= np.linspace(0, 1, int(.005 * RATE))[:, None]
        out.append((a, seg))
    return out


def licence_of(src_rel):
    top = src_rel.split("/", 1)[0]
    full = "third_party/audio_library/sfx/" + src_rel
    # the library manifest (packs by folder), the source's own manifests, then its cut folders' manifests
    for mf in [LIB / "MANIFEST.json"] + sorted((LIB / top).rglob("MANIFEST*.json")):
        try:
            entries = json.loads(mf.read_text(encoding="utf-8"))
        except ValueError:
            continue
        if isinstance(entries, dict):
            entries = entries.get("entries") or entries.get("files") or []
        for e in entries if isinstance(entries, list) else []:
            if not isinstance(e, dict):
                continue
            f, d, pib = e.get("file", ""), e.get("dir", ""), e.get("path_in_bundle", "")
            if (f == full or (d and full.startswith(d + "/")) or (pib and src_rel.endswith(pib))) and "licence" in e:
                return {k: e[k] for k in ("licence", "licence_url", "attribution_text", "url", "title", "bundle") if k in e}
    lic, url = FALLBACK_LICENCE.get(top, ("see source folder", ""))
    return {"licence": lic, "licence_url": url}


def write_flac(seg, dst):
    peak = float(np.abs(seg).max())
    if peak > .99:
        seg = seg * (.99 / peak)
    dst.parent.mkdir(parents=True, exist_ok=True)
    tmp = dst.with_suffix(".tmp.flac")
    subprocess.run(["ffmpeg", "-v", "error", "-y", "-f", "f32le", "-ac", "2", "-ar", str(RATE), "-i", "-", "-sample_fmt", "s16",
                    "-compression_level", "8", str(tmp)], input=seg.astype(np.float32).tobytes(), check=True)
    tmp.replace(dst)
    data = dst.read_bytes()
    return len(data), hashlib.sha256(data).hexdigest()


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--list", action="store_true", help="print the outputs and exit")
    a = ap.parse_args()
    manifests = {}
    for kind, src, stem, amount, hp, shot_len in SPECS:
        top = src.split("/", 1)[0]
        out_dir = LIB / top / "world_cuts"
        if top not in manifests:
            mp = out_dir / "MANIFEST.json"
            manifests[top] = {e["file"]: e for e in json.loads(mp.read_text(encoding="utf-8"))} if mp.exists() else {}
        if a.list:
            print(kind, src, "->", f"{top}/world_cuts/{stem}*")
            continue
        p = LIB / src
        if not p.exists():
            print("missing", src, file=sys.stderr)
            continue
        x = highpass(decode(p), hp)
        if kind == "window":
            off, seg = best_window(x, amount)
            parts = [(f"{stem}.flac", off, seg)]
        else:
            parts = [(f"{stem}_{i + 1:02d}.flac", off, seg) for i, (off, seg) in enumerate(onsets(x, amount, shot_len))]
        lic = licence_of(src)
        for name, off, seg in parts:
            dst = out_dir / name
            rel = dst.relative_to(ROOT).as_posix()
            size, sha = write_flac(seg, dst)
            manifests[top][rel] = {"file": rel, "kind": "window" if kind == "window" else "shot",
                                   "derived_from": "third_party/audio_library/sfx/" + src, "offset_seconds": round(off / RATE, 3),
                                   "seconds": round(len(seg) / RATE, 3), "highpass_hz": hp, "bytes": size, "sha256": sha,
                                   "tool": "tools/audio/world/cuts.py", **lic}
            print(f"{rel} {len(seg) / RATE:.1f} s @ {off / RATE:.1f} s")
    for top, entries in manifests.items():
        if a.list or not entries:
            continue
        mp = LIB / top / "world_cuts/MANIFEST.json"
        tmp = mp.with_suffix(".json.tmp")
        tmp.write_bytes(json.dumps(sorted(entries.values(), key=lambda e: e["file"]), indent=1, ensure_ascii=False).encode("utf-8"))
        tmp.replace(mp)


if __name__ == "__main__":
    sys.exit(main())
