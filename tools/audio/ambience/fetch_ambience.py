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
    # soundscape pass 2 (2026-12-07): rooms, caves, fire, wind, night, docks, battle and the one-shots cuts.py slices
    (2018, "Cavern Sound effect_Short - Loop.flac"), (2018, "Underground atmosphere - Artificial Tunnel 3 - Loop.flac"),
    (2015, "Batterie1_inside bunker 05.flac"), (2017, "ambient bunker water dripping wind stereo ORTF 8040.flac"),
    (2015, "Water_Drain_Sewer_Fienup_005.flac"), (2015, "SFXW001_indoor_basement neutral sound.flac"),
    (2023, "DSGNDron_EMF_Designed_Drone_Ambience_Forbidden_Cave.flac"), (2016, "G4F SFX07-YNP-MUDPOT-Norris 2.flac"),
    (2018, "GEY Geyser hot water lapping and splashing with light pressure steam and bubbles.flac"),
    (2018, "GEY Steam release hot with medium pressure and light muddy bubbles.flac"),
    (2018, "Burning_House_t2_Fire_high_intensity_with_sizzling_and_some_debris_RE50_1.flac"), (2020, "EFX SD Fire in Metal Stove 03.flac"),
    (2018, "Lava Lava Gets Close.flac"), (2023, "Enchanting_Bells_4.flac"), (2015, "Wind_Heavy_Fienup_001.flac"),
    (2017, "Wind,Ext,Breeze,Reeds,Rustle,Howl,Whip,Whistle.flac"), (2017, "Wind, Gusty Behind Rock Bird.flac"),
    (2019, "wind winter open space v2.flac"), (2017, "SPDR - Venus - Evil, Harsh Winds, Extreme Weather.flac"),
    (2017, "SPDR - Mercury - Solar Wind, Eruption, Pulsating.flac"), (2017, "Galactic Wind.flac"),
    (2023, "Wind, Interior, Rooftop, Soft, Whoosh.flac"), (2016, "Wind,Int,Howl,Tonal,Mumble.flac"),
    (2015, "Heavy Wind Thunder Rain_MB 01.flac"), (2015, "Country Night Front_MB 01.flac"),
    (2019, "05 Crickets_owls_summer night.flac"), (2019, "43 Little owl_river_night_distant.flac"),
    (2017, "TROPICAL Rainforest night sleep with soft sparse bird calls.flac"),
    (2017, "DA 03 Dock Ambience_09_ Boat, Berth, Creak, Port_T09.flac"), (2019, "205300 - Crazy Harbor Seagulls - Loop.flac"),
    (2015, "EFX EXT GROUP Battle Movement Forrest 01 A.flac"), (2015, "EFX EXT GROUP Battle Cry 03 A.flac"),
    (2015, "EFX EXT GROUP Agony Scream 02 A.flac"), (2015, "EFX EXT GROUP Marching Puddle Mud 01.flac"),
    (2016, "GAF SFX03 - War Unit - Small Crowd Men, Orcs, Shout Intimidation"), (2017, "HORSES - Whinny distant 01.flac"),
    (2017, "HORSES - Snort 03.flac"), (2017, "Drone, Dark, Eerie_08.flac"),
    (2020, "Ghostly Presence, Angelic, Vocal, Layer, Creepy, Horror 4.flac"), (2023, "DSGNBoom_Gong, Drone, Low End 25"),
    (2016, "Whirlwind.flac"), (2017, "metal, heavy creaks, shipwreck, ship scraping its broadside 02.flac"),
    (2016, "metal, heavy creaks, shipwreck, submarine deformation under pressure 07.flac"),
    (2018, "Owls 2017.03.20 - Owl Screeches.flac"), (2018, "Owls 2016 Owl Chirp + Flyby.flac"),
    (2016, "Malaysia, Exterior, Atmosphere, Cave in Niah, Waterfall, Bats, Swiftlets.flac"),
    (2017, "Ice,Block,Crack,Distant,Medium_03.flac"), (2018, "glacier_huge_shift_01.flac"), (2017, "thin ice creaks.flac"),
    (2017, "thin ice cracks crunchy 06.flac"), (2017, "ICE Thin Cracked Crust on Lake 16.flac"),
    (2023, "Bluezone_BC0278_ice_crack_break_002.flac"), (2018, "Designed Ice - EVO23 - Melodic cracking texture 2.flac"),
    (2018, "ice_freeze_crack_04.flac"), (2016, "rock tumble down debris long 06.flac"), (2018, "rockslide_02.flac"),
    (2018, "dirt_collapse_05.flac"), (2023, "Bluezone_BC0275_building_collapse_debris_falling_rock_008.flac"),
    (2015, "Thunder_Boom_Fienup_005.flac"), (2015, "Thunder_Crack_Fienup_016.flac"),
    (2019, "thunderstorm_summer_morning_distant_rumble_sparse_approaching_2.flac"), (2015, "Drone Rising Bells.flac"),
    (2017, "ANTIQUE_MILL_BELL_RING_01.flac"), (2019, "Helinä,windbell,Japanese,porcelain"),
]
BSB = {  # BigSoundBank id: title
    "0998": "Frogs 2", "1051": "Wind and tree squeaks", "1349": "Froux peat bogs", "2135": "Cave 1", "2136": "Cave 2",
    "2793": "Mass organ singing and exit", "3616": "Forest sika deer rut", "3322": "Fire foley", "3002": "Cicadas", "2397": "Cicada 1 long", "1859": "Evening birds",
    "0994": "Church bells 10 hours", "1020": "Field cricket", "3220": "Flock of sheep and cows",
}
# soundscape pass 2: id -> site slug (file = SLUG-sID.flac); beds into ambience_beds/, one-shots into ambience_spots/
BSB_BEDS2 = {"1716": "wind-from-inside-3", "1452": "strong-wind-and-trees-3", "1632": "flag-in-the-wind-1", "0153": "strong-wind-3",
             "2444": "masts-whistling-2", "0988": "big-branching-fire-2", "0030": "fireplace-1", "0997": "frogs-1",
             "1470": "nocturnal-insects-4", "1880": "campaign-at-night-4", "1348": "forest-2", "2714": "forest-and-stream-2",
             "3203": "mountain-evening-1", "2754": "mountain-stream-1", "0219": "small-waterfall-2", "2570": "cliff-1",
             "2571": "small-fishing-port-1", "3419": "rope-3", "3560": "fermentation-airlock-1"}
BSB_SPOTS = {
    "0956": "crows-2", "3464": "carrion-crow-4", "3462": "carrion-crow-2", "3465": "carrion-crow-5", "2764": "crow-1", "2765": "crow-2",
    "2766": "crow-3", "2767": "crow-4", "3460": "tawny-owl-4", "0937": "long-eared-owl-2", "2477": "barn-owl-4",
    "1053": "song-of-the-common-midwife-toad-1", "1665": "song-of-the-common-midwife-toad-3", "1054": "song-of-the-common-midwife-toad-2",
    "1666": "song-of-the-common-midwife-toad-4", "0425": "song-of-nocturnal-insect-2", "0426": "nocturnal-insect-3",
    "3089": "singing-insect-1", "3090": "singing-insect-2", "3187": "insect-song-4", "3186": "insect-song-3", "1052": "insect-song",
    "0355": "small-chain-1", "0356": "small-chain-2", "0357": "small-chain-3", "0358": "small-metal-chain-4", "0615": "small-chain-5",
    "3207": "creaking-door-4", "3206": "creaking-door-3", "3208": "creaking-door-5", "3209": "creaking-door-6", "3210": "creaking-door-7",
    "3211": "creaking-door-8", "3051": "squeaking-parquet-1", "3052": "squeaking-parquet-2", "3053": "squeaking-parquet-3",
    "3055": "squeaking-parquet-5", "3056": "squeaking-parquet-6", "3058": "squeaking-parquet-8", "3060": "squeaking-parquet-10",
    "1159": "door-squeaks-and-rubs-1", "1160": "door-squeaks-and-rubs-2", "3115": "thunder-4", "3113": "thunder-2", "2718": "thunder",
    "3116": "thunder-5", "3181": "thunder-8", "3182": "thunder-9", "3183": "thunder-10", "3184": "thunder-11", "2048": "ghost-3",
    "2050": "ghost-5", "2052": "ghost-7", "3255": "whisper-1", "3256": "whisper-2", "2107": "zombie-2", "2109": "zombie-4",
    "2111": "zombie-6", "1483": "gong-strong-1", "1484": "gong-strong-2", "2205": "cracking-ice-1", "2206": "cracking-ice-2",
    "2207": "cracking-ice-3", "2208": "cracking-ice-4", "2219": "defrost-1", "2221": "defrost-3", "2224": "defrost-6",
    "2891": "flight-bird-1", "2892": "flight-bird-2", "2893": "flight-bird-3", "2894": "flight-bird-4", "1787": "flag-1",
    "1789": "flag-3", "1790": "flag-4", "1793": "flag-7", "0863": "horse-neighing-3", "0859": "neighing-horse-2",
    "1541": "horse-neighing-4", "1542": "horse-neighing-5", "2092": "delirious-laughter-2", "2095": "delirious-laughter-5",
    "2097": "delirious-laughter-7", "2099": "delirious-laughter-9", "2100": "delirious-laughter-10", "2103": "delirious-laughter-13",
    "3420": "rope-1", "3421": "rope-2", "3422": "rope-3", "3423": "rope-4", "3418": "rope-2", "1569": "grandfather-clock-hour-1",
    "1570": "grandfather-clock-hour-2", "2954": "barking-dog-2", "2955": "barking-dog-3", "0916": "barking-dog-1",
    "2352": "old-dog-barking-1", "2354": "old-dog-barking-3", "0441": "cock-song-2", "3589": "anvil-1", "3590": "anvil-2",
    "2516": "squeaky-wheelbarrow-1", "2083": "chimes-dream-5", "2084": "chimes-dream-6", "2085": "chimes-dream-7",
    "2086": "chimes-dream-8", "2087": "chimes-butterfly-1", "2088": "chimes-butterfly-2", "2089": "chimes-butterfly-3",
    "2090": "chimes-butterfly-4", "2091": "chimes-butterfly-5", "2115": "bell-3", "1867": "music-box-c-1", "1871": "music-box-g-1",
    "1869": "music-box-dd-1", "1870": "music-box-f-1", "1866": "music-box-ad-1", "3086": "common-nightingale-1",
    "3088": "common-nightingale-3"}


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
    bsb = [(i, f"{t.lower().replace(' ', '-')}-s{i}", t, "ambience_beds", "bigsoundbank") for i, t in BSB.items()]
    bsb += [(i, f"{s}-s{i}", s.replace("-", " ").capitalize(), "ambience_beds", "bigsoundbank") for i, s in BSB_BEDS2.items()]
    bsb += [(i, f"{s}-s{i}", s.replace("-", " ").capitalize(), "ambience_spots", "bigsoundbank_spots") for i, s in BSB_SPOTS.items()]
    for i, stem, t, folder, src in bsb:
        jobs.append((src, f"https://bigsoundbank.com/UPLOAD/flac/{i}.flac", LIB / "bigsoundbank" / folder / f"{stem}.flac",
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
                if not src.startswith("bigsoundbank"):
                    raise
                # older ids: no FLAC; the WAV sits behind the site's bot check, the Ogg Vorbis listening copy does not
                for ext in ("wav", "ogg"):
                    u, d = url.replace("/flac/", f"/{ext}/").replace(".flac", f".{ext}"), dst.with_suffix(f".{ext}")
                    get(u, d)
                    if d.read_bytes()[:4] in (b"RIFF", b"OggS"):
                        url, dst = u, d
                        break
                    d.unlink()
            if dst.read_bytes()[:4] not in (b"fLaC", b"RIFF", b"OggS"):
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
    # Merge into the manifests (keyed by file): other tools keep entries there too (sonniss_archive/MANIFEST.json also
    # lists sfx_design/ and footsteps/), so a rewrite with only this script's files would drop them.
    for src, items in out.items():
        mf = {"sonniss_archive": LIB / "sonniss_archive/MANIFEST.json", "bigsoundbank": LIB / "bigsoundbank/MANIFEST_ambience_beds.json",
              "bigsoundbank_spots": LIB / "bigsoundbank/MANIFEST.json"}[src]
        old = json.loads(mf.read_text(encoding="utf-8")) if mf.exists() else []
        merged = {e["file"]: e for e in old}
        merged.update({e["file"]: e for e in items})
        mf.write_text(json.dumps(sorted(merged.values(), key=lambda x: x["file"]), indent=1), encoding="utf-8")
    print("done", {k: len(v) for k, v in out.items()})


if __name__ == "__main__":
    main()
