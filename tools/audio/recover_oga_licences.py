r"""Recover OpenGameArt licence records for library packs that have no MANIFEST entry.

    python -I tools/audio/recover_oga_licences.py

The first OpenGameArt download's MANIFEST.json was overwritten by a later one. Pack folders are named after their
opengameart.org/content/<slug> page, so this reads each missing pack's page and records its licence and author in
third_party/audio_library/sfx/opengameart/MANIFEST_recovered.json (one record per pack, keyed by "dir").
Packs whose page cannot be read or names a licence other than CC0 / CC BY are reported and left out.
"""
import html, json, pathlib, re, time, urllib.request

ROOT = pathlib.Path(__file__).resolve().parents[2]
OGA = ROOT / "third_party/audio_library/sfx/opengameart"
UA = "Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 Chrome/130.0 Safari/537.36"


def main():
    known = set()
    for man in OGA.glob("MANIFEST*.json"):
        for rec in json.loads(man.read_text(encoding="utf-8")):
            for key in ("file", "dir"):
                if rec.get(key):
                    known.add(pathlib.PurePosixPath(rec[key]).parts[5] if len(pathlib.PurePosixPath(rec[key]).parts) > 5 else "")
    out_path = OGA / "MANIFEST_recovered.json"
    out = json.loads(out_path.read_text(encoding="utf-8")) if out_path.is_file() else []
    done = {r["dir"].rsplit("/", 1)[-1] for r in out}
    missing = sorted(d.name for d in OGA.iterdir() if d.is_dir() and d.name not in known and d.name not in done)
    failed = []
    for slug in missing:
        url = f"https://opengameart.org/content/{slug}"
        try:
            page = urllib.request.urlopen(urllib.request.Request(url, headers={"User-Agent": UA}), timeout=30).read().decode("utf-8", "replace")
        except Exception as e:  # noqa: BLE001 - report and continue
            failed.append(f"{slug}: {e}")
            continue
        block = page.split("License(s)", 1)[1][:3000] if "License(s)" in page else ""
        lics = sorted(set(re.findall(r"creativecommons\.org/(?:licenses|publicdomain)/([a-z\-]+)/([\d.]+)", block)))
        names = []
        for kind, ver in lics:
            names.append("CC0 1.0" if kind == "zero" else f"CC {kind.upper()} {ver}")
        title = html.unescape(re.search(r"<title>(.*?)\s*\|", page).group(1)) if re.search(r"<title>(.*?)\s*\|", page) else slug
        authors = re.findall(r'class="username"[^>]*>([^<]+)<', page.split("Author:", 1)[1][:2000]) if "Author:" in page else []
        author = html.unescape(authors[0]) if authors else "unknown"
        ok = [n for n in names if n in ("CC0 1.0", "CC BY 3.0", "CC BY 4.0")]
        if not ok:
            failed.append(f"{slug}: licences {names or 'not found'}")
            continue
        lic = "CC0 1.0" if "CC0 1.0" in ok else ok[0]  # a CC0 option needs no attribution
        out.append({"dir": f"third_party/audio_library/sfx/opengameart/{slug}", "url": url, "title": title, "author": author,
                    "licence": lic, "licences_offered": names,
                    "attribution_text": "" if lic == "CC0 1.0" else f'"{title}" by {author} ({url}), licensed {lic}',
                    "recovered": "2026-11-27 from the pack page"})
        time.sleep(1)
    out_path.write_text(json.dumps(out, indent=1), encoding="utf-8")
    print(f"{len(out)} recovered pack records -> {out_path}")
    for f in failed:
        print("NOT RECOVERED", f)


if __name__ == "__main__":
    main()
