"""Download the footstep / gear recordings the curated footstep set needs from the archive.org mirrors of the Sonniss
GDC Game Audio Bundles (royalty-free in games, no attribution; the same mirrors as tools/audio/ambience/fetch_ambience.py).

Files land in third_party/audio_library/sfx/sonniss_archive/footsteps/<year>/<pack>/<file>.flac and get an entry in
sfx/sonniss_archive/MANIFEST.json (existing format). Already present files with the recorded SHA-256 are skipped.
Usage: python -I tools/audio/footsteps/fetch_sources.py [--dry-run]
"""
import argparse
import hashlib
import json
import pathlib
import sys
import time
import urllib.parse
import urllib.request

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
from common import ROOT, SFX, SONNISS_LICENCE  # noqa: E402

MANIFEST = SFX / "sonniss_archive/MANIFEST.json"
DEST = SFX / "sonniss_archive/footsteps"
ITEM = "sonniss-gdc-{y}-game-audio-bundle-normalized"
UA = {"User-Agent": "Mozilla/5.0 (asset-fetch)"}

# (year, pack folder prefix, file name) - all FLAC. Chosen from the bundle listings for footsteps and gear.
WANT = [
    (2015, "Timothy McHugh", "FOOTSTEP - Metal Board Run Barefoot Male - 1.flac"),
    (2015, "Timothy McHugh", "FOOTSTEP - Metal Board Run Barefoot Male - 10.flac"),
    (2015, "Timothy McHugh", "FOOTSTEP - Metal Board Run Barefoot Male - 17.flac"),
    (2015, "Timothy McHugh", "FOOTSTEP - Metal Board Walk Barefoot Male - 2.flac"),
    (2015, "Timothy McHugh", "FOOTSTEP - Metal Board Walk Barefoot Male - 24.flac"),
    (2015, "Timothy McHugh", "FOOTSTEP - Metal Board Walk Barefoot Male - 27.flac"),
    (2015, "Timothy McHugh", "FOOTSTEP - Metal Grill Run Barefoot Male - 14.flac"),
    (2015, "Timothy McHugh", "FOOTSTEP - Metal Grill Run Barefoot Male - 17.flac"),
    (2015, "Timothy McHugh", "FOOTSTEP - Metal Grill Run Barefoot Male - 21.flac"),
    (2015, "Timothy McHugh", "FOOTSTEP - Metal Grill Walk Barefoot Male - 1.flac"),
    (2015, "Timothy McHugh", "FOOTSTEP - Metal Grill Walk Barefoot Male - 13.flac"),
    (2015, "Timothy McHugh", "FOOTSTEP - Metal Grill Walk Barefoot Male - 15.flac"),
    (2015, "Timothy McHugh", "FOOTSTEP - Metal Plate Run Barefoot Male - 12.flac"),
    (2015, "Timothy McHugh", "FOOTSTEP - Metal Plate Run Barefoot Male - 14.flac"),
    (2015, "Timothy McHugh", "FOOTSTEP - Metal Plate Run Barefoot Male - 17.flac"),
    (2015, "Timothy McHugh", "FOOTSTEP - Metal Plate Walk Barefoot Male - 1.flac"),
    (2015, "Timothy McHugh", "FOOTSTEP - Metal Plate Walk Barefoot Male - 2.flac"),
    (2015, "Timothy McHugh", "FOOTSTEP - Metal Plate Walk Barefoot Male - 3.flac"),
    (2016, "Levan Nadashvili - Civilian", "FS Ground Civilian Walk N03.flac"),
    (2016, "Levan Nadashvili - Civilian", "FS Ground Civilian Walk N05.flac"),
    (2016, "Levan Nadashvili - Civilian", "FS Wood Civilian Crouch N03.flac"),
    (2016, "Levan Nadashvili - Civilian", "FS Wood Civilian Crouch N05.flac"),
    (2016, "Levan Nadashvili - Soldier", "FS Concrete Soldier Crouch N02.flac"),
    (2016, "Levan Nadashvili - Soldier", "FS Concrete Soldier Crouch N05.flac"),
    (2016, "Levan Nadashvili - Soldier", "FS Metal Soldier Walk N01.flac"),
    (2016, "Levan Nadashvili - Soldier", "FS Metal Soldier Walk N05.flac"),
    (2016, "Pole Position Production - The Snow", "snow_foley_walking_on_snow_02.flac"),
    (2017, "Double Trouble Audio - Medieval Armor", "Chainmail_Impact_Hard_03.flac"),
    (2017, "Double Trouble Audio - Medieval Armor", "LeatherArmor_Rustle_03.flac"),
    (2017, "Double Trouble Audio - Medieval Armor", "Plate_Impact_Hard_02.flac"),
    (2017, "Joshua Reinhardt - Ultimate Cloth", "PR LEATHER BACKPACK_JOG_416.L.flac"),
    (2017, "Joshua Reinhardt - Ultimate Cloth", "PR ARMY GEAR ROOM_WALK_C414.flac"),
    (2017, "Tovusound", "015_Foley_Footsteps_Asphalt_Boot_Walk_Fast_Run_Jog_Close.flac"),
    (2017, "Tovusound", "169_Foley_Footsteps_Grass_Sneaker_Walk_Fast_Run_Jog_Close.flac"),
    (2017, "Tovusound", "237_Foley_Footsteps_Metal_Boot_Walk_Normal_Close.flac"),
    (2017, "Tovusound", "289_Foley_Footsteps_Rocks_Sneaker_Jump_Land_On_Two_Feet_Close.flac"),
    (2018, "Alexander Fokshtein - Snow Steps", "Ice Footsteps Hard Packed.flac"),
    (2018, "Alexander Fokshtein - Snow Steps", "Snow Footstep Light Slow.flac"),
    (2018, "Gamemaster Audio - Footstep", "footstep_ice_crunchy_run_01.flac"),
    (2018, "Gamemaster Audio - Footstep", "footstep_ice_crunchy_run_02.flac"),
    (2018, "Gamemaster Audio - Footstep", "foley_soldier_gear_equipment_metal_cloth_heavy_movement_light_08.flac"),
    (2018, "Soundrangers - Foley Elements Ice and Snow", "footstep_multiple_snow_boot_run_01_var03.flac"),
    (2018, "Sounds Visual - Footsteps on Leaves", "FX3280 Walking Faster Leaves Foley Foosteps.flac"),
    (2018, "Sounds Visual - Footsteps on Leaves", "FX3282 Running Leaves Foley Foosteps.flac"),
    (2018, "The Sound Pack Tree - Footstep Loops", "1806 - Footsteps - Sneakers on Carpet - 90 fpm - Loop.flac"),
    (2018, "The Sound Pack Tree - Footstep Loops", "1845 - Footsteps - Metal Stairs - Up - 110 fpm - Loop.flac"),
    (2018, "The Sound Pack Tree - Footstep Loops", "1879 - Footsteps - Wooden Stairs - Down - 80 fpm - Loop.flac"),
    (2019, "PMSFX - STEPS Dirt", "PM_SDNG_Single_Step_Footstep_19.flac"),
    (2019, "PMSFX - STEPS Dirt", "PM_SDNG_Single_Step_Footstep_46.flac"),
    (2019, "PMSFX - STEPS Dirt", "PM_SDNG_Stereo_Walk_Seamless_Loop_1.flac"),
    (2019, "Soundopolis - Icy Snow", "Footsteps_Icy_Normal_Single_Fienup_006_SIS2.flac"),
    (2019, "Studio 23 - Ultimate Footstep", "S23_SFX_Footsteps_Gravel_Loafers_Loops_Walk_Normal.flac"),
    (2019, "Studio 23 - Ultimate Footstep", "S23_SFX_Footsteps_Metal_Boots_Loop_Jogging.flac"),
    (2019, "Studio 23 - Ultimate Footstep", "S23_SFX_Footsteps_Snow_Singles_Sequence.flac"),
    (2020, "Bluezone - Snow Footsteps", "Bluezone_BC0264_snow_footsteps_run_004.flac"),
    (2020, "Bluezone - Snow Footsteps", "Bluezone_BC0264_snow_footsteps_walk_013.flac"),
    (2020, "Bluezone - Snow Footsteps", "Bluezone_BC0264_snow_footsteps_walk_deep_008.flac"),
    (2020, "Bluezone - Snow Footsteps", "Bluezone_BC0264_snow_footsteps_walk_light_008.flac"),
    (2020, "Bluezone - Mountain Dweller", "Bluezone_BC0261_mountain_dweller_creature_orc_footstep_mud_texture_003.flac"),
    (2020, "Joshua Reinhardt - Ultimate Creature", "Paw 1_Wood_Trot-Walk.flac"),
    (2020, "Joshua Reinhardt - Ultimate Creature", "Tallons_Concrete_Gallop-3-Step.flac"),
    (2020, "Joshua Reinhardt - Ultimate Creature", "Hoof 2_Rocks_Gallop-4-Step.flac"),
    (2020, "PMSFX - STEPS Dry Grass", "PM_SDGS_113 Footstep Step Dry Grass Shrubs Pine Needles Meadow .flac"),
    (2020, "PMSFX - STEPS Dry Grass", "PM_SDGS_14 Footstep Step Dry Grass Shrubs Pine Needles Meadow .flac"),
    (2020, "PMSFX - STEPS Dry Grass", "PM_SDGS_186 Footstep Step Dry Grass Shrubs Pine Needles Meadow .flac"),
    (2020, "Wav Junction Sound Effects - Footsteps", "0002_Footsteps_Walking_Crusty_Snow_Male_Shoes_Normal_Pace.flac"),
    (2020, "Wav Junction Sound Effects - Footsteps", "0014_Footsteps_water_puddle_single_splashes.flac"),
    (2023, "RYK-Sounds - Footstep", "grass 3 single step 3.flac"),
    (2023, "RYK-Sounds - Footstep", "mud 1 loop.flac"),
    (2023, "RYK-Sounds - Footstep", "snow 7 single step 2.flac"),
    (2023, "RYK-Sounds - Footstep", "wooden floor 1 loop.flac"),
]


# BigSoundBank (CC0) footstep recordings: (sound id, page slug). Saved as sfx/bigsoundbank/footsteps_more/<slug>.flac.
BSB_MANIFEST = SFX / "bigsoundbank/MANIFEST.json"
BSB_DEST = SFX / "bigsoundbank/footsteps_more"
BSB = [
    ("1318", "fast-steps-on-concrete-s1318"), ("1319", "fast-steps-on-concrete-s1319"),
    ("0514", "footsteps-shoe-on-concrete-s0514"), ("0179", "steps-slipper-on-tiling-s0179"),
    ("0839", "feet-on-pebbles-s0839"), ("0085", "step-on-gravel-s0085"), ("0510", "steps-on-gravels-s0510"),
    ("0137", "feet-in-leaves-s0137"), ("1253", "steps-in-the-grass-slow-s1253"), ("1254", "steps-in-the-grass-quick-s1254"),
    ("0854", "steps-in-the-short-grass-s0854"), ("0855", "steps-in-the-long-grass-s0855"),
    ("1024", "steps-in-the-tall-grass-s1024"), ("1843", "running-in-the-tall-grass-s1843"),
    ("0882", "steps-in-the-frozen-grass-s0882"), ("0495", "steps-in-the-mud-s0495"), ("0690", "shoes-in-the-water-s0690"),
    ("0208", "on-snow-s0208"), ("0165", "man-footsteps-on-the-wooden-floor-s0165"),
    ("0376", "footsteps-shoe-on-parquet-s0376"), ("1516", "steps-on-a-wooden-floor-2-s1516"),
    ("0181", "footsteps-barefoot-on-wooden-stairs-s0181"), ("0373", "feet-slipper-on-floor-s0373"),
]


def fetch_bsb(dry):
    manifest = json.loads(BSB_MANIFEST.read_text(encoding="utf-8"))
    have = {e.get("file") for e in manifest}
    added = 0
    for sid, slug in BSB:
        if any((BSB_DEST / f"{slug}.{ext}").relative_to(ROOT).as_posix() in have for ext in ("flac", "aiff")):
            continue
        data, url, dest = b"", "", None
        for ext, magic in (("flac", b"fLaC"), ("aiff", b"FORM")):  # older sounds only have the AIFF original
            url = f"https://bigsoundbank.com/UPLOAD/{ext}/{sid}.{ext}"
            print("GET", url)
            if dry:
                break
            try:
                data = urllib.request.urlopen(urllib.request.Request(url, headers=UA), timeout=120).read()
            except OSError as x:
                print("  miss", x)
                data = b""
                continue
            if len(data) > 1000 and data[:4] == magic:
                dest = BSB_DEST / f"{slug}.{ext}"
                break
            data = b""
        if dry:
            continue
        if not data or dest is None:
            print("  FAILED", sid, slug)
            continue
        relp = dest.relative_to(ROOT).as_posix()
        dest.parent.mkdir(parents=True, exist_ok=True)
        dest.write_bytes(data)
        title = slug.rsplit("-s", 1)[0].replace("-", " ").capitalize()
        manifest.append({"title": title, "url": f"https://bigsoundbank.com/{slug}.html", "download_url": url, "file": relp,
                         "bytes": len(data), "sha256": hashlib.sha256(data).hexdigest(),
                         "licence": "CC0 1.0 (BigSoundBank: free and royalty-free, commercial use without restriction)",
                         "licence_url": "https://bigsoundbank.com/licenses.html",
                         "attribution_text": "Optional (not required): \"Additional sounds: Joseph SARDIN - BigSoundBank.com\"",
                         "gap_category": "footsteps_more"})
        added += 1
    if added:
        BSB_MANIFEST.write_text(json.dumps(manifest, indent=1, ensure_ascii=False) + "\n", encoding="utf-8", newline="\n")
    print("bigsoundbank added", added)


def listing(year, cache):
    p = cache / f"files_{year}.json"
    if not p.exists():
        url = f"https://archive.org/metadata/{ITEM.format(y=year)}/files"
        p.write_bytes(urllib.request.urlopen(urllib.request.Request(url, headers=UA), timeout=60).read())
    return json.loads(p.read_text(encoding="utf-8"))["result"]


def safe(name):
    return "".join(c if (c.isalnum() or c in " -_.,()&") else "_" for c in name).strip()


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--dry-run", action="store_true")
    ap.add_argument("--only", choices=["sonniss", "bigsoundbank"], help="fetch one source only")
    args = ap.parse_args()
    if args.only != "sonniss":
        fetch_bsb(args.dry_run)
        if args.only == "bigsoundbank":
            return
    cache = ROOT / "build/agent_footsteps/meta"
    cache.mkdir(parents=True, exist_ok=True)
    manifest = json.loads(MANIFEST.read_text(encoding="utf-8"))
    by_file = {e["file"]: e for e in manifest}
    added = 0
    for year, pack, fname in WANT:
        hit = [e for e in listing(year, cache) if e["name"].startswith(pack) and e["name"].endswith("/" + fname)]
        if len(hit) != 1:
            print("NOT FOUND", year, pack, fname)
            continue
        e = hit[0]
        name = e["name"]
        pack_dir = safe(name.split("/")[0])
        dest = DEST / str(year) / pack_dir / safe(fname)
        relp = dest.relative_to(ROOT).as_posix()
        url = f"https://archive.org/download/{ITEM.format(y=year)}/" + urllib.parse.quote(name)
        if relp in by_file and dest.exists() and hashlib.sha256(dest.read_bytes()).hexdigest() == by_file[relp]["sha256"]:
            continue
        print("GET", year, name, e.get("size"))
        if args.dry_run:
            continue
        data = b""
        for attempt in range(3):
            try:
                data = urllib.request.urlopen(urllib.request.Request(url, headers=UA), timeout=180).read()
                break
            except OSError as x:
                print("  retry", attempt, x)
                time.sleep(3)
        if not data or (e.get("size") and len(data) != int(e["size"])):
            print("  FAILED", url)
            continue
        dest.parent.mkdir(parents=True, exist_ok=True)
        dest.write_bytes(data)
        rec = {"bundle": f"Sonniss GDC {year} Game Audio Bundle", "path_in_bundle": name, **SONNISS_LICENCE,
               "download_url": url, "file": relp, "bytes": len(data), "sha256": hashlib.sha256(data).hexdigest()}
        by_file[relp] = rec
        added += 1
    if added and not args.dry_run:
        order = [e["file"] for e in manifest]
        out = [by_file[f] for f in order] + [v for k, v in by_file.items() if k not in set(order)]
        MANIFEST.write_text(json.dumps(out, indent=1, ensure_ascii=False) + "\n", encoding="utf-8", newline="\n")
    print("added", added)


if __name__ == "__main__":
    main()
