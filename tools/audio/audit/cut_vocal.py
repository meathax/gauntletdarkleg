r"""Cut single vocal events (dog whimpers / yelps, rodent squeaks) out of long CC0 / Sonniss recordings.

    python -I tools/audio/audit/cut_vocal.py list SRC            # print the events found in SRC (library-relative)
    python -I tools/audio/audit/cut_vocal.py cut                 # write every cut listed in CUTS, add manifest entries

The engine plays a clip from its start, so a yelp buried in a 40 s dog recording is useless until it is cut out. Cuts
land in third_party/audio_library/sfx/<source>/sfx_design/<category>/ as 48 kHz 24-bit FLAC with 8 ms fades and are
listed in that source's MANIFEST.json with the original's licence fields plus derived_from and the cut times. Sources
are data only (decoded by ffmpeg).
"""
import hashlib, json, pathlib, subprocess, sys
import numpy as np

ROOT = pathlib.Path(__file__).resolve().parents[3]
LIB = ROOT / "third_party/audio_library/sfx"
RATE = 48000

# (source file, start s, end s, category): chosen with `list` (voiced, high, single event)
CUTS = [
    ("sonniss_archive/sfx_design/dog_source/Dog_German Short-Haired Pointer_Bark and Whimper_Fienup_001.flac", 1.95, 2.47, "wolf_yelp"),
    ("sonniss_archive/sfx_design/dog_source/Dog_German Short-Haired Pointer_Bark and Whimper_Fienup_001.flac", 7.54, 8.88, "wolf_yelp"),
    ("sonniss_archive/sfx_design/dog_source/Dog_German Short-Haired Pointer_Bark and Whimper_Fienup_001.flac", 9.78, 10.67, "wolf_yelp"),
    ("sonniss_archive/sfx_design/dog_source/Dog_German Short-Haired Pointer_Bark and Whimper_Fienup_001.flac", 12.76, 13.04, "wolf_yelp"),
    ("sonniss_archive/sfx_design/dog_source/Dog_German Short-Haired Pointer_Bark and Whimper_Fienup_001.flac", 16.72, 16.96, "wolf_yelp"),
    ("sonniss_archive/sfx_design/dog_source/Dog_German Short-Haired Pointer_Bark and Whimper_Fienup_001.flac", 24.0, 24.8, "wolf_yelp"),
    ("sonniss_archive/sfx_design/dog_source/Dog_German Short-Haired Pointer_Bark and Whimper_Fienup_001.flac", 28.28, 30.1, "wolf_yelp"),
    ("bigsoundbank/rat_bat_swarm/garden-dormouse-s1073.flac", 0.08, 0.43, "rat_squeal"),
    ("bigsoundbank/rat_bat_swarm/garden-dormouse-s1073.flac", 2.01, 2.36, "rat_squeal"),
    ("bigsoundbank/rat_bat_swarm/garden-dormouse-s1073.flac", 8.36, 8.98, "rat_squeal"),
    ("bigsoundbank/rat_bat_swarm/garden-dormouse-s1073.flac", 13.39, 14.22, "rat_squeal"),
    ("bigsoundbank/rat_bat_swarm/garden-dormouse-s1073.flac", 21.98, 22.67, "rat_squeal"),
    ("bigsoundbank/rat_bat_swarm/garden-dormouse-s1073.flac", 25.27, 26.05, "rat_squeal"),
    ("bigsoundbank/rat_bat_swarm/garden-dormouse-s1073.flac", 26.76, 27.55, "rat_squeal"),
    ("bigsoundbank/rat_bat_swarm/mouse-screams-s0459.wav", 0.54, 0.8, "rat_squeal"),
    ("bigsoundbank/rat_bat_swarm/mouse-screams-s0459.wav", 3.51, 3.78, "rat_squeal"),
]


def decode(path):
    r = subprocess.run(["ffmpeg", "-v", "error", "-nostdin", "-i", str(path), "-ac", "1", "-ar", str(RATE), "-f", "f32le", "-"],
                       capture_output=True, timeout=300)
    return np.frombuffer(r.stdout, dtype="<f4").astype(np.float64)


def events(x, min_s=.12, max_s=1.8):
    hop = 480
    n = len(x) // hop
    rms = np.sqrt((x[: n * hop].reshape(n, hop) ** 2).mean(axis=1)) + 1e-9
    db = 20 * np.log10(rms)
    floor = np.percentile(db, 10)
    thr = max(db.max() - 32, floor + 14)
    on = db > thr
    ev, i = [], 0
    while i < n:
        if on[i]:
            j = i
            while j < n and (on[j] or (j + 6 < n and on[j:j + 6].any())):
                j += 1
            if min_s <= (j - i) * hop / RATE <= max_s:
                ev.append((i * hop, j * hop, float(db[i:j].max())))
            i = j
        else:
            i += 1
    return ev


def describe(seg):
    n = 2048
    F = [seg[k:k + n] * np.hanning(n) for k in range(0, max(1, len(seg) - n), 512)] or [np.pad(seg, (0, n - len(seg))) * np.hanning(n)]
    S = np.abs(np.fft.rfft(np.array(F), axis=1)) ** 2
    fr = np.fft.rfftfreq(n, 1 / RATE)
    spec = S.mean(axis=0) + 1e-20
    cent = float((spec * fr).sum() / spec.sum())
    flat = float(np.exp(np.log(spec).mean()) / spec.mean())
    pk = fr[np.argmax(spec[fr > 300]) + np.searchsorted(fr, 300)]
    # pitch 150..2500 Hz by autocorrelation per frame
    ac = np.fft.irfft(S, axis=1)[:, :n // 2]
    ac /= ac[:, :1] + 1e-20
    lo, hi = RATE // 2500, RATE // 150
    lag = ac[:, lo:hi].argmax(axis=1) + lo
    clar = ac[:, lo:hi].max(axis=1)
    v = clar > .6
    f0 = float(np.median(RATE / lag[v])) if v.any() else 0.0
    return cent, flat, float(v.mean()), f0, float(pk)


def cmd_list(src):
    x = decode(LIB / src)
    for a, b, pk in events(x):
        c, fl, vf, f0, peak = describe(x[a:b])
        print(f"{a / RATE:7.2f}-{b / RATE:6.2f} ({(b - a) / RATE:4.2f}s) {pk:6.1f} dB  cent {c:5.0f}  flat {fl:.3f}  voiced {vf:.2f}  f0 {f0:5.0f}  peak {peak:5.0f}")


def sha(p):
    return hashlib.sha256(p.read_bytes()).hexdigest()


def cmd_cut():
    by_src = {}
    for src, a, b, cat in CUTS:
        source = src.split("/", 1)[0]
        stem = pathlib.Path(src).stem[:40].replace(" ", "_").replace(",", "")
        dst = LIB / source / "sfx_design" / cat / f"cut_{stem}_{int(a * 100):05d}.flac"
        dst.parent.mkdir(parents=True, exist_ok=True)
        d = b - a
        subprocess.run(["ffmpeg", "-v", "error", "-nostdin", "-y", "-ss", f"{a:.3f}", "-t", f"{d:.3f}", "-i", str(LIB / src), "-ac", "1",
                        "-ar", str(RATE), "-af", f"afade=t=in:d=0.008,afade=t=out:st={max(0, d - .008):.3f}:d=0.008",
                        "-c:a", "flac", "-sample_fmt", "s32", "-bits_per_raw_sample", "24", str(dst)], check=True)
        by_src.setdefault(source, []).append((src, a, b, cat, dst))
    for source, cuts in by_src.items():
        mf = LIB / source / "MANIFEST.json"
        items = json.loads(mf.read_text(encoding="utf-8"))
        files = {c[4].relative_to(ROOT).as_posix() for c in cuts}
        items = [i for i in items if i.get("file") not in files]
        for src, a, b, cat, dst in cuts:
            orig = next((i for i in items if i.get("file", "").endswith("/sfx/" + src) or i.get("file", "").endswith(src)), {})
            e = {k: v for k, v in orig.items() if k not in ("file", "bytes", "sha256", "use", "title")}
            e.update(title=f"{orig.get('title', pathlib.Path(src).name)} (cut {a:.2f}-{b:.2f} s)", file=dst.relative_to(ROOT).as_posix(),
                     bytes=dst.stat().st_size, sha256=sha(dst), use=cat, derived_from=f"third_party/audio_library/sfx/{src}",
                     cut_seconds=[a, b], tool="tools/audio/audit/cut_vocal.py")
            if not orig:
                print("WARNING no manifest entry for", src)
            items.append(e)
        mf.write_text(json.dumps(sorted(items, key=lambda i: i.get("file", "")), indent=1), encoding="utf-8")
        print(source, len(cuts), "cuts")


if __name__ == "__main__":
    sys.stdout.reconfigure(encoding="utf-8")
    cmd_list(sys.argv[2]) if sys.argv[1] == "list" else cmd_cut()
