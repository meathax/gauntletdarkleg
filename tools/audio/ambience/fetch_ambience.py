"""Fetch the per-level ambience source recordings (docs/audio/AMBIENCE.md) into third_party/audio_library/sfx.

Sonniss GDC Game Audio Bundles (royalty-free, commercial use in games, no attribution; never redistributed loose:
only packed into hd_sound/sound_design.gdlsnd) from the archive.org mirrors of the official bundles, and
BigSoundBank (CC0) recordings by Joseph Sardin. Writes a MANIFEST.json (URL, licence, SHA-256) per folder.
    python -I tools/audio/ambience/fetch_ambience.py [--list DIR_WITH_fYEAR.json]
"""
import concurrent.futures as cf
import hashlib
import json
import pathlib
import sys
import urllib.parse
import urllib.error
import urllib.request

ROOT = pathlib.Path(__file__).resolve().parents[3]
LIB = ROOT / "third_party/audio_library/sfx"
UA = {"User-Agent": "Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 Chrome/130 Safari/537.36"}
SONNISS_LIC = ("Sonniss GDC Game Audio Bundle licence: royalty-free, commercial use in games, no attribution; "
               "may not be redistributed as a sound library")
# (year, unique filename fragment) resolved against the archive.org file lists of the normalized bundles
SONNISS = [
    (2018, "swamp_ambience_night_05_120_loop.flac"), (2017, "TROPICAL Wetland swamp evening foaming frog dusk chorus.flac"),
    (2018, "BG_SouthAfrica_Wetland_Park_Kosi_Forest_Lodge_Night.flac"), (2017, "Rice field frogs and insects close, wide at night 376.flac"),
    (2019, "ATMO EERIE Cave, Water Drips, Emptyness, Howling Interior Wind, Oppressive, LOOP.flac"),
    (2018, "cave_drips_05_30_loop.flac"), (2018, "Underground atmosphere - Wind 2 - Loop.wav"),
    (2017, "Ambience, Zinc Mine, Running Water Distant Cave Underground.flac"), (2019, "Bolivia_Sorata_San_Pedro_Caves_Amb_Int_01_ST.flac"),
    (2017, "FRST - Cave River 1.flac"), (2018, "Coal Mine, Mine Shaft, Bottom Level, Room Tone, Tone, Hum.flac"),
    (2015, "Drone Airy Cavern.flac"), (2016, "Drone_DungeonRumble_01.flac"), (2020, "INT Torture Chamber, Roomtone, Lights, Hum, Air.flac"),
    (2020, "Eerie Night Ambience.flac"),
    (2020, "AMBIENCE_THE_HAUNTING_LOOP_02.flac"), (2016, "Drone_Horror_Swirling Wind_01.flac"),
    (2017, "GHOSTS Atmosphere Pishacha Turmoil.LR.flac"), (2023, "Dark Ambience Drone Sanctuary Of Death.flac"),
    (2017, "FRST - Amb Forest 2.flac"), (2017, "Amb, Forest, Birds, Wind, Water, MS_01.flac"),
    (2017, "Forest  cicadas insects and birds at night_120113_01.flac"), (2017, "Forest cold wind in alitude the morning_120208_00.flac"),
    (2016, "0457 - amazon jungle night.flac"), (2018, "WINTER Forest windy whistling blizzard snow with raven bird croaking"),
    (2018, "WINTER Forest day raven calls reverberating"),
    (2018, "wind_desert_01_60_loop.flac"), (2019, "Desert Soundscape - Wind - Loop.flac"),
    (2017, "Desert canyon quiet, light birds and wind, large reverb_160821_006.flac"), (2019, "Bolivia_Uyuni_Desert_Amb_Ext_14_ST.flac"),
    (2020, "AMBIENCE Desert Soft Day.flac"),
    (2016, "snow_ambience_wind_strong_08_gusty.flac"), (2019, "07 Blizzard_Snow melting_wind_MS stereo.flac"),
    (2018, "Wind Gusts 2016 Lookout Snow - Biggest Gusts Long.flac"),
    (2019, "ETH Volcano medium activity magma erupting continuously degassing and rock falling.flac"), (2018, "Lava Lava Windy.flac"),
    (2017, "hell ambiance 01.flac"), (2020, "DRONE Hell Swarm.flac"), (2023, "Dark Ambience Pad High Screaming Swarm.flac"),
    (2016, "churches, service at Peter and Paul cathedral.flac"), (2018, "GS amb empty domed hall QUAD.flac"),
    (2017, "MEDIEVAL, Smithy - 24 - Bellows - Fire, oven accent.flac"), (2017, "Village medium in a canyon voices activity and horses, wide reverb_160822_001.flac"), (2017, "Village quiet chicken hen symphony early the morning_140306_01.flac"),
    (2015, "EFX EXT GROUP Battle Steady Fighting 03 A.flac"), (2015, "EFX EXT GROUP Battle Approach 01 A.wav"),
    (2015, "EFX EXT GROUP Battle End Agony Moans 02 A.flac"), (2015, "EFX EXT GROUP Unrest Murmur 01 A .flac"),
    (2018, "wind_harsh_mountain_02_30_loop.flac"), (2020, "WEATHER WIND Mountain Slope, Strong, Inside Jacket Hood"),
    (2017, "Wind,Ext,Whoosh,Whistle,Howl,Ringing.flac"), (2020, "WEATHER WIND Synth, Static Pitch, Evolutive, Low Medium, Howling"),
    (2019, "DD Watery Dreams.flac"), (2023, "Dream_Drone_09.flac"), (2019, "Ethereal Breaths - Abstract w_Reverb.wav"),
    (2016, "Angels behind the wall.wav"), (2020, "Bluezone_BC0270_heaven_synth_atmosphere_004.flac"),
    (2020, "Granular Abstract Ambient Atmosphere (2).flac"), (2015, "Drone Rising Skys.flac"),
    (2018, "Burning_House_t4_Fire_low_intensity_with_crackling_MKH8060.flac"),
    (2017, "RT_office, heater tone 2.flac"), (2024, "MOD011.flac"), (2017, "Hvac,Cooling unit,Refrigerator,Int,Drone,Rattle,Roomtone,Loop.flac"),
    (2018, "Space_Ambiences_03.flac"), (2017, "SPDR - Jupiter - Massive, Heavy Wind, Big.flac"),
    (2019, "PM_COSTAL_SPAIN_11 Marina, Docks, Floating Pier, Deck, Waves, Wind, Sail Flap, Flags, Creaks"),
    # gothic pass: dread undertones, distant events, fly-bys
    (2018, "WINTER Forest night dark moon with distant wolves howls"), (2020, "Werewolf Background Atmosphere_Loop.flac"),
    (2015, "amb_doomdrones_statiq_01.flac"), (2015, "amb_doomdrones_stream_09.flac"), (2015, "amb_doomdrones_mood_repeater_04.flac"),
    (2017, "Sinister Moment 001.flac"), (2023, "AMBDsgn_Underwater Echoes & Booms, Ominous, Ringing"), (2015, "Drone Fluttering Madness.flac"),
    (2015, "Thunderstorm_Distant_Fienup_001.flac"), (2015, "Thunder_Rumble_Deep_Fienup_003.flac"), (2018, "thunder_mountainous_distant_03.flac"),
    (2023, "THUN_InsJ_Thunder_Distant_01_EQ.flac"), (2017, "GHOSTS Pass-By Witchery Shiver.LR.flac"), (2017, "GHOSTS Tremor Disturbed Aura.LR.flac"),
    (2020, "SFX_Ghost_Whoosh_Female_05.flac"), (2020, "SFX_Ghost_Whoosh_Female_13.flac"), (2020, "SFX_Ghost_Whoosh_Male_03.flac"),
    (2020, "SFX_Ghost_Whoosh_Male_10.flac"), (2019, "CREATURE GHOST Male, Whisper, Breathe, Language, Short, DRY 01.flac"),
    (2020, "Male Ghostly Voice, Hide, Creepy, Air, Spirit, Ethereal, Wet.flac"), (2020, "Female Ghostly Breath, Reverse, Exhale, Air, Spirit, Ethereal, Wet 4.flac"),
    (2020, "155 Wolves_fight_autumn.flac"), (2018, "Earthquake 3 - Big.flac"),
    (2024, "Bluezone_BC0292_alien_tripod_debris_rock_collapse_earthquake_rumble_large_005.flac"), (2019, "monks on mars.flac"),
]
BSB = {  # BigSoundBank id: title
    "0998": "Frogs 2", "1051": "Wind and tree squeaks", "1349": "Froux peat bogs", "2135": "Cave 1", "2136": "Cave 2",
    "2793": "Mass organ singing and exit", "3616": "Forest sika deer rut", "3322": "Fire foley", "3002": "Cicadas", "2397": "Cicada 1 long", "1859": "Evening birds",
    "0994": "Church bells 10 hours", "1020": "Field cricket", "3220": "Flock of sheep and cows",
}


def get(url, dst):
    if dst.exists() and dst.stat().st_size > 0:
        return dst
    dst.parent.mkdir(parents=True, exist_ok=True)
    tmp = dst.with_suffix(dst.suffix + ".part")
    with urllib.request.urlopen(urllib.request.Request(url, headers=UA), timeout=600) as r, open(tmp, "wb") as f:
        while (b := r.read(1 << 20)):
            f.write(b)
    tmp.replace(dst)
    return dst


def sha(p):
    h = hashlib.sha256()
    with open(p, "rb") as f:
        while (b := f.read(1 << 20)):
            h.update(b)
    return h.hexdigest()


def main():
    lists = pathlib.Path(sys.argv[sys.argv.index("--list") + 1]) if "--list" in sys.argv else None
    jobs = []
    for year, frag in SONNISS:
        ident = f"sonniss-gdc-{year}-game-audio-bundle-normalized"
        lf = (lists / f"f{year}.json") if lists else None
        if lf and lf.exists():
            files = json.loads(lf.read_text(encoding="utf-8"))
        else:
            files = json.load(urllib.request.urlopen(urllib.request.Request(f"https://archive.org/metadata/{ident}/files", headers=UA)))
        names = [x["name"] for x in files["result"] if frag in x["name"] and x["name"].lower().endswith((".flac", ".wav"))]
        names.sort(key=lambda n: (not n.lower().endswith(".flac"), len(n)))
        if not names:
            print("NOT FOUND", year, frag)
            continue
        n = names[0]
        url = f"https://archive.org/download/{ident}/" + urllib.parse.quote(n)
        jobs.append(("sonniss_archive", url, LIB / "sonniss_archive" / str(year) / n.rsplit("/", 1)[-1],
                     {"bundle": f"Sonniss GDC {year} Game Audio Bundle", "path_in_bundle": n, "licence": SONNISS_LIC,
                      "licence_url": "https://sonniss.com/gdc-bundle-license/", "attribution_text": ""}))
    for i, t in BSB.items():
        jobs.append(("bigsoundbank", f"https://bigsoundbank.com/UPLOAD/flac/{i}.flac",
                     LIB / "bigsoundbank/ambience_beds" / f"{t.lower().replace(' ', '-')}-s{i}.flac",
                     {"title": t, "url": f"https://bigsoundbank.com/s{i}", "licence": "CC0 1.0 (BigSoundBank)",
                      "licence_url": "https://bigsoundbank.com/licenses.html",
                      "attribution_text": "Optional (not required): \"Additional sounds: Joseph SARDIN - BigSoundBank.com\""}))
    out = {}

    def run(j):
        src, url, dst, meta = j
        try:
            try:
                get(url, dst)
            except urllib.error.HTTPError:
                if src != "bigsoundbank":
                    raise
                url, dst = url.replace("/flac/", "/wav/").replace(".flac", ".wav"), dst.with_suffix(".wav")  # older ids: WAV only
                get(url, dst)
            if dst.read_bytes()[:4] not in (b"fLaC", b"RIFF"):
                dst.unlink()
                raise RuntimeError("not audio")
            return src, dict(meta, download_url=url, file=dst.relative_to(ROOT).as_posix(), bytes=dst.stat().st_size, sha256=sha(dst))
        except Exception as e:  # noqa: BLE001 - report and keep going
            print("FAILED", url, e, flush=True)
            return src, None

    with cf.ThreadPoolExecutor(6) as ex:
        for src, m in ex.map(run, jobs):
            if m:
                out.setdefault(src, []).append(m)
                print("ok", m["file"], flush=True)
    for src, items in out.items():
        mf = LIB / src / ("MANIFEST.json" if src == "sonniss_archive" else "MANIFEST_ambience_beds.json")
        mf.write_text(json.dumps(sorted(items, key=lambda x: x["file"]), indent=1), encoding="utf-8")
    print("done", {k: len(v) for k, v in out.items()})


if __name__ == "__main__":
    main()
