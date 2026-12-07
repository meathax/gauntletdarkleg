"""Downloads the few world-emitter recordings the local library lacks (docs/audio/WORLD_SOUNDS.md "Downloads").

usage: python -I tools/audio/world/fetch_world.py

BigSoundBank (CC0 1.0, Joseph Sardin) originals (FLAC, else WAV or Ogg) into third_party/audio_library/sfx/bigsoundbank/world/, each recorded
in bigsoundbank/MANIFEST.json (title, page URL, download URL, licence, bytes, SHA-256) in the existing entry format.
Files already present with the recorded hash are skipped. The downloads are data: nothing in them is executed.
"""
import hashlib, json, pathlib, sys, urllib.request

ROOT = pathlib.Path(__file__).resolve().parents[3]
LIB = ROOT / "third_party/audio_library/sfx"
UA = {"User-Agent": "Mozilla/5.0 (game audio asset fetch)"}
# id: (file stem, title)
BSB = {
    913: ("fountain-of-a-japanese-temple", "Fountain of a Japanese Temple"),
    1514: ("rowing-slowly", "Rowing slowly"),
    2573: ("gulls-on-the-harbor", "Gulls on the Harbor"),
    2444: ("masts-whistling-2", "Masts whistling #2"),
    3417: ("rope", "Rope"),
    3426: ("big-rope", "Big rope"),
}


def main():
    mf_path = LIB / "bigsoundbank/MANIFEST.json"
    mf = json.loads(mf_path.read_text(encoding="utf-8"))
    by_file = {e.get("file"): e for e in mf}
    total = 0
    for i, (stem, title) in BSB.items():
        data, url, ext = None, None, None
        for ext in ("flac", "wav", "ogg"):   # FLAC original where the site has one, else its WAV or Ogg
            dst = LIB / "bigsoundbank/world" / f"{stem}-s{i:04d}.{ext}"
            rel = dst.relative_to(ROOT).as_posix()
            if dst.exists() and rel in by_file and by_file[rel].get("sha256") == hashlib.sha256(dst.read_bytes()).hexdigest():
                data = b""
                break
            url = f"https://bigsoundbank.com/UPLOAD/{ext}/{i:04d}.{ext}"
            try:
                data = urllib.request.urlopen(urllib.request.Request(url, headers=UA), timeout=120).read()
            except Exception:
                data = None
                continue
            if data[:4] in (b"fLaC", b"RIFF", b"OggS"):
                break
            data = None
        if not data:
            if data is None:
                print("not available:", i, file=sys.stderr)
            continue
        dst.parent.mkdir(parents=True, exist_ok=True)
        dst.write_bytes(data)
        total += len(data)
        e = {"title": title, "url": f"https://bigsoundbank.com/s{i:04d}", "licence": "CC0 1.0 (BigSoundBank)",
             "licence_url": "https://bigsoundbank.com/licenses.html",
             "attribution_text": "Optional (not required): \"Additional sounds: Joseph SARDIN - BigSoundBank.com\"",
             "download_url": url, "file": rel, "bytes": len(data), "sha256": hashlib.sha256(data).hexdigest()}
        if rel in by_file:
            by_file[rel].update(e)
        else:
            mf.append(e)
            by_file[rel] = e
        print(f"{rel} {len(data)} bytes")
    tmp = mf_path.with_suffix(".json.tmp")
    tmp.write_bytes(json.dumps(mf, indent=2, ensure_ascii=False).encode("utf-8"))
    tmp.replace(mf_path)
    print("downloaded", total, "bytes")


if __name__ == "__main__":
    sys.exit(main())
