#!/usr/bin/env python
"""Builds the material-map pack (materials/materials.gdlmat + materials.json) from the game's own decoded textures.

  1. dump the textures a set of captures draws (the renderer writes <hash>.rgba and index.tsv):
       GDL_SCENE_DUMP_TEXTURES=<dir> gdl_scene_render <snapshot> --disk roms/gauntdl.img --size 640x480   (per snapshot)
     tools/materials/dump_textures.py does this for a list of snapshots.
  2. build:    python -I tools/materials/build_materials.py build --textures <dir> --out materials
  3. review:   python -I tools/materials/build_materials.py sheet --textures <dir> --profile stone --out stone.png
               python -I tools/materials/build_materials.py review --textures <dir> --pack materials --hash <hex> --out r.png
  4. verify:   python -I tools/materials/build_materials.py verify --textures <dir> --pack materials

Deterministic: no random numbers, no AI, no network; the same texels give the same pack bytes. Hand-tuned classes live in
profiles.py (rules, profile table) and overrides.json (hash -> profile or "skip", written after reviewing the sheets; an
entry may also be {"profile": p, "mesh_types": [n, ...]} to apply the maps only to draws of those mesh types).
The pack never replaces or edits the game's textures; at run time a texture without an entry keeps the derived PBR path.
"""
import argparse
import collections
import hashlib
import json
import os
import sys
from pathlib import Path

import numpy as np

sys.path.insert(0, str(Path(__file__).resolve().parent))
import gdlmat  # noqa: E402
import profiles as P  # noqa: E402


def load_textures(folder):
    """-> {hash_hex: dict(name, model, w, h, rgba (H, W, 4) uint8)} from the renderer's dump folder."""
    folder = Path(folder)
    meta = {}
    index = folder / "index.tsv"
    if index.exists():
        for line in index.read_text(errors="replace").splitlines():
            parts = line.split("\t")
            if len(parts) == 5:
                meta[parts[0]] = (parts[1], int(parts[2]))
    out = {}
    for f in sorted(folder.glob("*.rgba")):
        data = f.read_bytes()
        w, h = np.frombuffer(data[:8], dtype=np.uint32)
        rgba = np.frombuffer(data[8:], dtype=np.uint8).reshape(int(h), int(w), 4)
        name, model = meta.get(f.stem, ("?", -1))
        out[f.stem] = dict(name=name, model=model, w=int(w), h=int(h), rgba=rgba)
    return out


def encode_levels(d, w, h):
    """Mip chain of the three maps from the derived float arrays."""
    n_levels = gdlmat.mip_count(w, h)
    slope = np.stack([d["sx"], d["sy"]], axis=2)
    pairs = np.stack([d["rough"], d["metal"]], axis=2)
    he = np.stack([d["height"], d["emis"]], axis=2)
    normal, rm, hemis = [], [], []
    for _ in range(n_levels):
        z = 1.0 / np.sqrt(1.0 + (slope ** 2).sum(2, keepdims=True))
        nxy = slope * z                                   # unit normal xy
        normal.append(np.clip(nxy * 0.5 + 0.5, 0, 1))
        rm.append(pairs)
        hemis.append(he)
        slope, pairs, he = gdlmat.box_down(slope), gdlmat.box_down(pairs), gdlmat.box_down(he)

    def chain(levels):
        out = []
        for a in levels:
            hh, ww = a.shape[:2]
            q = np.clip(np.rint(a * 255.0), 0, 255).astype(np.uint8)
            if hh % 4 or ww % 4 or hh < 4 or ww < 4:
                q = np.pad(q, ((0, max(4, (hh + 3) // 4 * 4) - hh), (0, max(4, (ww + 3) // 4 * 4) - ww), (0, 0)), mode="edge")
            out.append(gdlmat.encode_bc5(q[:, :, 0], q[:, :, 1]))
        return b"".join(out)
    return n_levels, chain(normal), chain(rm), chain(hemis)


def build_entry(h_hex, tex, profile):
    p = P.PROFILES[profile]
    d = P.derive(tex["rgba"], profile)
    w, h = tex["w"], tex["h"]
    n_levels, n_data, rm_data, he_data = encode_levels(d, w, h)
    emissive = p["emit"][0] != "none" and float(d["emis"].max()) > 0.05
    cover = float(d["emis"].mean())
    entry = gdlmat.Entry(
        int(h_hex, 16), w, h, n_levels,
        {gdlmat.MAP_NORMAL: (gdlmat.FMT_BC5, n_data), gdlmat.MAP_RM: (gdlmat.FMT_BC5, rm_data), gdlmat.MAP_HE: (gdlmat.FMT_BC5, he_data)},
        cls=gdlmat.CLASS_IDS.get(p["cls"], 0), profile=p["id"], normal_strength=1.0, height_scale=p["hscale"],
        emissive_gain=d["emis_gain"] if emissive else 0.0, rough_bias=0.0,
        rt_emission=float(d["rt_gain"] * min(1.0, cover * 3.0)) if emissive else 0.0,
        metallic_force=float(d["metal"].mean()), roughness_force=float(d["rough"].mean()))
    stats = dict(profile=profile, rough=round(float(d["rough"].mean()), 3), metal=round(float(d["metal"].mean()), 3),
                 emissive=round(cover, 3), height_std=round(float(d["height"].std()), 3))
    return entry, stats


def cmd_build(a):
    textures = load_textures(a.textures)
    overrides = json.loads(Path(a.overrides).read_text()) if a.overrides and Path(a.overrides).exists() else {}
    entries, manifest, skipped = [], {}, collections.Counter()
    for h_hex, t in textures.items():
        if t["w"] < 4 or t["h"] < 4 or (t["w"] & 3) or (t["h"] & 3) or (t["w"] & (t["w"] - 1)) or (t["h"] & (t["h"] - 1)):
            skipped["size"] += 1
            continue
        if gdlmat.content_hash(t["rgba"].tobytes(), t["w"], t["h"]) != int(h_hex, 16):
            skipped["hash-mismatch"] += 1
            continue
        feat = P.features(t["rgba"])
        override = overrides.get(h_hex)
        mesh_mask = 0
        if isinstance(override, dict):                  # {"profile": "water", "mesh_types": [8]}: only for those mesh types
            mesh_mask = sum(1 << int(m) for m in override.get("mesh_types", []))
            override = override["profile"]
        profile = P.classify(t["name"], t["model"], t["w"], t["h"], feat, override)
        if profile is None:
            skipped["arcade-look"] += 1
            continue
        entry, stats = build_entry(h_hex, t, profile)
        entry.mesh_type_mask = mesh_mask
        entries.append(entry)
        manifest[h_hex] = dict(name=t["name"], model=t["model"], size=[t["w"], t["h"]], **stats)
    out = Path(a.out)
    out.mkdir(parents=True, exist_ok=True)
    size = gdlmat.write_pack(out / "materials.gdlmat", entries)
    (out / "materials.json").write_text(json.dumps(dict(
        format="GDLMAT01", entries=len(entries), bytes=size, skipped=dict(skipped),
        profiles=dict(collections.Counter(m["profile"] for m in manifest.values())),
        textures=manifest), indent=1, sort_keys=True))
    print("entries", len(entries), "bytes", size, "skipped", dict(skipped))
    print("profiles", dict(collections.Counter(m["profile"] for m in manifest.values())))


def to_img(a):
    from PIL import Image
    return Image.fromarray(np.clip(np.rint(a), 0, 255).astype(np.uint8))


def cmd_sheet(a):
    from PIL import Image, ImageDraw
    textures = load_textures(a.textures)
    overrides = json.loads(Path(a.overrides).read_text()) if a.overrides and Path(a.overrides).exists() else {}
    rows = []
    for h_hex, t in textures.items():
        feat = P.features(t["rgba"])
        prof = P.classify(t["name"], t["model"], t["w"], t["h"], feat, overrides.get(h_hex)) or "skip"
        if a.profile in (prof, "all"):
            rows.append((h_hex, t, prof))
    rows = rows[a.start:a.start + a.count]
    cell, cols = a.cell, a.cols
    sheet = Image.new("RGB", (cols * cell, ((len(rows) + cols - 1) // cols) * (cell + 12)), (24, 24, 24))
    dr = ImageDraw.Draw(sheet)
    for i, (h_hex, t, prof) in enumerate(rows):
        im = to_img(t["rgba"][:, :, :3].astype(np.float32)).resize((cell - 2, cell - 2), Image.NEAREST if t["w"] < cell else Image.LANCZOS)
        x, y = (i % cols) * cell, (i // cols) * (cell + 12)
        sheet.paste(im, (x + 1, y + 12))
        dr.text((x + 2, y), "%s %s" % (h_hex[:6], (t["name"] if t["name"] != "?" else "m%d" % t["model"])[:9]), fill=(255, 255, 160))
    sheet.save(a.out)
    print(len(rows), "of", sum(1 for _ in rows), "listed;", a.out)


def cmd_review(a):
    """albedo | normal | roughness | height | emissive | metal of one texture, as the pack stores it (decoded back from BC5)."""
    from PIL import Image
    entries = {format(e["hash"], "016x"): e for e in gdlmat.read_pack(Path(a.pack) / "materials.gdlmat")}
    t = load_textures(a.textures)[a.hash]
    e = entries[a.hash]
    w, h = e["w"], e["h"]
    nr, ng = gdlmat.decode_bc5(e["maps"][gdlmat.MAP_NORMAL][1][:(w // 4) * (h // 4) * 16], w, h)
    rr, mm = gdlmat.decode_bc5(e["maps"][gdlmat.MAP_RM][1][:(w // 4) * (h // 4) * 16], w, h)
    hh, ee = gdlmat.decode_bc5(e["maps"][gdlmat.MAP_HE][1][:(w // 4) * (h // 4) * 16], w, h)
    nxy = np.stack([nr, ng], 2).astype(np.float32) / 255.0 * 2 - 1
    nz = np.sqrt(np.clip(1 - (nxy ** 2).sum(2), 0, 1))
    nrgb = np.stack([nxy[:, :, 0] * 0.5 + 0.5, nxy[:, :, 1] * 0.5 + 0.5, nz], 2) * 255
    gray = lambda x: np.stack([x] * 3, 2).astype(np.float32)
    panels = [t["rgba"][:, :, :3].astype(np.float32), nrgb, gray(rr), gray(hh), gray(ee), gray(mm)]
    scale = max(1, 128 // max(w, h))
    big = [to_img(p).resize((w * scale, h * scale), Image.NEAREST) for p in panels]
    sheet = Image.new("RGB", (sum(b.width for b in big), big[0].height))
    x = 0
    for b in big:
        sheet.paste(b, (x, 0)); x += b.width
    sheet.save(a.out)
    print("profile", P.PROFILE_BY_ID[e["profile"]], "cls", e["cls"], "rt_emission", round(e["rt_emission"], 2), a.out)


def cmd_verify(a):
    pack = gdlmat.read_pack(Path(a.pack) / "materials.gdlmat")
    textures = load_textures(a.textures)
    bad = 0
    for e in pack:
        hex_ = format(e["hash"], "016x")
        t = textures.get(hex_)
        if t is None:
            continue
        if (e["w"], e["h"]) != (t["w"], t["h"]):
            bad += 1; print("size mismatch", hex_)
        w, h = e["w"], e["h"]
        for k, (fmt, data) in e["maps"].items():
            expect = 0
            lw, lh = w, h
            for _ in range(e["mips"]):
                expect += ((lw + 3) // 4) * ((lh + 3) // 4) * 16 if fmt == gdlmat.FMT_BC5 else lw * lh * 4
                lw, lh = max(1, lw // 2), max(1, lh // 2)
            if expect != len(data):
                bad += 1; print("map size mismatch", hex_, k, expect, len(data))
    sample = list(textures.items())[:200]
    for hex_, t in sample:
        if gdlmat.content_hash(t["rgba"].tobytes(), t["w"], t["h"]) != int(hex_, 16):
            bad += 1; print("hash mismatch (python vs renderer)", hex_)
    print("verified %d entries, %d textures hashed, problems: %d" % (len(pack), len(sample), bad))
    sys.exit(1 if bad else 0)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest="cmd", required=True)
    b = sub.add_parser("build"); b.add_argument("--textures", required=True); b.add_argument("--out", required=True)
    b.add_argument("--overrides", default=str(Path(__file__).resolve().parent / "overrides.json")); b.set_defaults(fn=cmd_build)
    s = sub.add_parser("sheet"); s.add_argument("--textures", required=True); s.add_argument("--profile", default="all")
    s.add_argument("--out", required=True); s.add_argument("--start", type=int, default=0); s.add_argument("--count", type=int, default=96)
    s.add_argument("--cell", type=int, default=96); s.add_argument("--cols", type=int, default=12)
    s.add_argument("--overrides", default=str(Path(__file__).resolve().parent / "overrides.json")); s.set_defaults(fn=cmd_sheet)
    r = sub.add_parser("review"); r.add_argument("--textures", required=True); r.add_argument("--pack", required=True)
    r.add_argument("--hash", required=True); r.add_argument("--out", required=True); r.set_defaults(fn=cmd_review)
    v = sub.add_parser("verify"); v.add_argument("--textures", required=True); v.add_argument("--pack", required=True); v.set_defaults(fn=cmd_verify)
    a = ap.parse_args()
    a.fn(a)


if __name__ == "__main__":
    main()
