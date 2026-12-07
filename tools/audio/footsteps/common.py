"""Shared helpers for the footstep tools (tools/audio/footsteps/).

Decoding goes through ffmpeg (on PATH) to raw float PCM, so no soundfile/libsndfile is needed. Licence lookup reads
the per-source MANIFEST.json files of third_party/audio_library/sfx/ (file entries and pack-directory entries).
"""
import json
import pathlib
import subprocess

import numpy as np

ROOT = pathlib.Path(__file__).resolve().parents[3]
SFX = ROOT / "third_party/audio_library/sfx"
CURATED = SFX / "curated_footsteps"
SCRATCH = ROOT / "build/agent_footsteps"
RATE = 48000

# Licences that allow processed use inside a shipped game (ASSET_SOURCES.md). SoundJay and Mixkit are never used.
ALLOWED_SOURCES = {"opengameart", "kenney", "bigsoundbank", "wikimedia", "sonniss", "sonniss_archive", "99sounds",
                   "freesoundslibrary", "soundbible", "archive_org"}
SONNISS_LICENCE = {
    "licence": "Sonniss GDC Game Audio Bundle licence: royalty-free, commercial use in games, no attribution; "
               "may not be redistributed as a sound library",
    "licence_url": "https://sonniss.com/gdc-bundle-license/",
    "attribution_text": "",
}


def rel(p):
    p = pathlib.Path(p)
    try:
        return p.resolve().relative_to(ROOT).as_posix()
    except ValueError:
        return p.as_posix()


def decode(path, rate=RATE):
    """Mono float32 at `rate` (channels averaged)."""
    cmd = ["ffmpeg", "-v", "error", "-nostdin", "-i", str(path), "-ac", "1", "-ar", str(rate), "-f", "f32le", "-"]
    out = subprocess.run(cmd, capture_output=True, check=True).stdout
    return np.frombuffer(out, dtype=np.float32).astype(np.float64)


def decode_stereo_peak(path):
    """Largest absolute sample over all channels at the native rate (clip detection before downmix)."""
    cmd = ["ffmpeg", "-v", "error", "-nostdin", "-i", str(path), "-f", "f32le", "-"]
    out = subprocess.run(cmd, capture_output=True, check=True).stdout
    x = np.frombuffer(out, dtype=np.float32)
    return float(np.max(np.abs(x))) if x.size else 0.0


def write_wav16(path, x, rate=RATE):
    import wave
    path = pathlib.Path(path)
    path.parent.mkdir(parents=True, exist_ok=True)
    pcm = np.clip(np.round(x * 32767.0), -32768, 32767).astype("<i2")
    tmp = path.with_suffix(".tmp")
    with wave.open(str(tmp), "wb") as w:
        w.setnchannels(1)
        w.setsampwidth(2)
        w.setframerate(rate)
        w.writeframes(pcm.tobytes())
    tmp.replace(path)


def read_wav16(path):
    import wave
    with wave.open(str(path), "rb") as w:
        n = w.getnframes()
        x = np.frombuffer(w.readframes(n), dtype="<i2").astype(np.float64) / 32768.0
        return x, w.getframerate()


def _load(p):
    try:
        return json.loads(pathlib.Path(p).read_text(encoding="utf-8"))
    except (OSError, ValueError):
        return []


def licence_table():
    """(files, dirs): rel path -> licence record. dirs holds pack-directory entries (prefix match)."""
    files, dirs = {}, {}
    for m in sorted(SFX.glob("*/MANIFEST*.json")) + [SFX / "MANIFEST.json"]:
        data = _load(m)
        if isinstance(data, dict):
            data = data.get("items") or data.get("files") or list(data.values())
        for e in data if isinstance(data, list) else []:
            if not isinstance(e, dict) or "licence" not in e:
                continue
            rec = {"licence": e.get("licence", ""), "licence_url": e.get("licence_url", ""),
                   "attribution_text": e.get("attribution_text", ""),
                   "url": e.get("url") or e.get("page_url") or e.get("download_url", ""),
                   "title": e.get("title") or e.get("path_in_bundle") or e.get("pack", "")}
            if e.get("file"):
                files[e["file"].replace("\\", "/")] = rec
            elif e.get("dir"):
                dirs[e["dir"].replace("\\", "/").rstrip("/") + "/"] = rec
    return files, dirs


def licence_for(path, table=None):
    files, dirs = table or licence_table()
    r = rel(path)
    if r in files:
        return files[r]
    best = ""
    for d in dirs:
        if r.startswith(d) and len(d) > len(best):
            best = d
    if best:
        return dirs[best]
    parts = r.split("/")
    if len(parts) > 4 and parts[3] == "sonniss":  # hand-downloaded GDC bundles (ASSET_SOURCES.md), no manifest
        return dict(SONNISS_LICENCE, url="https://gdc.sonniss.com/", title=parts[-1])
    return None
