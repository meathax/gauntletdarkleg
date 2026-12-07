r"""Index the third-party audio library for sound design (audio overhaul phase 3).

    python -I tools/audio/library_index.py [--out build/audio_library_index.json]

Walks third_party/audio_library/sfx/<source>/..., reads only file headers (WAV/BWF incl. WAVE_FORMAT_EXTENSIBLE,
FLAC, Ogg Vorbis, MP3) for rate, channels and duration, and derives search tags from the path (UCS category
prefixes such as CREAHmn_ are split into words). Sources whose licence does not allow processed use in a game are
excluded here (SoundJay: its terms forbid using sounds as raw material).
"""
import argparse, json, pathlib, re, struct

ROOT = pathlib.Path(__file__).resolve().parents[2]
LIB = ROOT / "third_party/audio_library/sfx"
EXCLUDED_SOURCES = {"soundjay", "curated_footsteps", "curated_combat"}
# Rough quality order used to break ties when several files match a design query.
SOURCE_RANK = {"sonniss": 9, "99sounds": 8, "bigsoundbank": 7, "wikimedia": 6, "mixkit": 5, "soundbible": 4,
               "opengameart": 3, "kenney": 2, "freesoundslibrary": 2, "archive_org": 1}
AUDIO = {".wav", ".flac", ".ogg", ".mp3"}


def wav_info(b):
    if b[:4] != b"RIFF" or b[8:12] != b"WAVE":
        return None
    i, rate, ch, bits, data = 12, 0, 0, 0, 0
    while i + 8 <= len(b):
        cid, size = b[i:i + 4], struct.unpack_from("<I", b, i + 4)[0]
        if cid == b"fmt ":
            _, ch, rate, _, _, bits = struct.unpack_from("<HHIIHH", b, i + 8)
        elif cid == b"data":
            data = size
            break
        i += 8 + size + (size & 1)
    if not rate or not ch or not bits:
        return None
    return rate, ch, data / (rate * ch * bits / 8) if data else 0.0


def flac_info(b):
    if b[:4] != b"fLaC":
        return None
    si = b[8:8 + 34]
    rate = (si[10] << 12) | (si[11] << 4) | (si[12] >> 4)
    ch = ((si[12] >> 1) & 7) + 1
    total = ((si[13] & 15) << 32) | struct.unpack(">I", si[14:18])[0]
    return rate, ch, total / rate if rate else 0.0


def ogg_info(path, b):
    k = b.find(b"\x01vorbis")
    if k < 0:
        return None
    ch, rate = b[k + 11], struct.unpack_from("<I", b, k + 12)[0]
    tail = path.read_bytes()[-65536:]
    j = tail.rfind(b"OggS")
    gran = struct.unpack_from("<q", tail, j + 6)[0] if j >= 0 else 0
    return rate, ch, gran / rate if rate and gran > 0 else 0.0


def mp3_info(path, b):
    i = 0
    if b[:3] == b"ID3":
        i = 10 + ((b[6] & 127) << 21 | (b[7] & 127) << 14 | (b[8] & 127) << 7 | (b[9] & 127))
    rates = {0: 44100, 1: 48000, 2: 32000}
    kbps = [0, 32, 40, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320]
    data = path.read_bytes() if i + 4 > len(b) else b
    while i + 4 <= len(data):
        if data[i] == 0xFF and (data[i + 1] & 0xE0) == 0xE0:
            br, sr = data[i + 2] >> 4, (data[i + 2] >> 2) & 3
            if 0 < br < 15 and sr in rates:
                ch = 1 if (data[i + 3] >> 6) == 3 else 2
                return rates[sr], ch, (path.stat().st_size - i) * 8 / (kbps[br] * 1000)
        i += 1
    return None


def tags_for(rel):
    words = []
    for part in rel.parts:
        stem = pathlib.PurePath(part).stem if part == rel.parts[-1] else part
        stem = re.sub(r"([a-z])([A-Z])", r"\1 \2", stem)          # CREAHmn -> CREA Hmn, camelCase
        words += re.findall(r"[A-Za-z]+", stem)
    return sorted({w.lower() for w in words if len(w) > 1})


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--out", default=str(ROOT / "build/audio_library_index.json"))
    a = ap.parse_args()
    out, skipped = [], 0
    for p in sorted(LIB.rglob("*")):
        if p.suffix.lower() not in AUDIO or not p.is_file():
            continue
        rel = p.relative_to(LIB)
        source = rel.parts[0]
        if source in EXCLUDED_SOURCES or "__MACOSX" in rel.parts:
            continue
        with p.open("rb") as f:
            b = f.read(1 << 16)
        ext = p.suffix.lower()
        try:
            info = wav_info(b) if ext == ".wav" else flac_info(b) if ext == ".flac" else ogg_info(p, b) if ext == ".ogg" else mp3_info(p, b)
        except (struct.error, IndexError):
            info = None
        if not info or info[2] <= 0.02:
            skipped += 1
            continue
        rate, ch, dur = info
        out.append({"path": p.relative_to(ROOT).as_posix(), "source": source, "rank": SOURCE_RANK.get(source, 1),
                     "rate": rate, "channels": ch, "seconds": round(dur, 3), "bytes": p.stat().st_size,
                     "tags": tags_for(rel.relative_to(rel.parts[0]))})
    dst = pathlib.Path(a.out)
    dst.parent.mkdir(parents=True, exist_ok=True)
    dst.write_text(json.dumps(out), encoding="utf-8")
    by = {}
    for r in out:
        by[r["source"]] = by.get(r["source"], 0) + 1
    print(f"{len(out)} files indexed ({skipped} unreadable or too short) -> {dst}")
    print(" ".join(f"{k}:{v}" for k, v in sorted(by.items())))


if __name__ == "__main__":
    main()
