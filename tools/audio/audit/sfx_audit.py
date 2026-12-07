r"""Acoustic audit of the enhanced sound design pools (docs/audio/SOUND_AUDIT.md).

    python -I tools/audio/audit/sfx_audit.py [--legacy] [--depth K] [--write-rejects] [--out DIR] [--tag NAME]

Builds the pools exactly as tools/audio/build_sound_map.py does, decodes every picked file through ffmpeg (the part the
engine plays: from the file start up to the largest max= cap any rule gives the pool, leading silence trimmed) and
measures it: duration, sample rate, bit depth, peak, RMS, noise floor / SNR, clipping, onsets (events), attack time,
spectral centroid / rolloff / low-mid-high balance, bandwidth, spectral flatness, voicing and pitch stability (catches
music, sustained tones and speech) and tail length. Each pool has a fit profile (what the event needs: a sword whoosh is
one broadband fast event, a stone impact one low-mid transient, a creaking door long and tonal ...); files outside it
are flagged with the reason. Files picked by several pools are listed as duplicates.

--depth K also measures the next candidates of every searched pool (K x pool size of the ranked search list) so that
--write-rejects can record every measured misfit in tools/audio/audit/rejects.json; build_sound_map.py then skips them
and its search picks the next file that fits. Entries marked "manual" are kept as they are.
--legacy reproduces the pools as they were before rejects, pins and the one-pool-per-file rule (before/after numbers).

Output: OUT/audit[_TAG].md (full table), OUT/audit[_TAG].json, and with --summary docs/audio/SOUND_AUDIT.md.
Features are cached in OUT/features.json (keyed by path, size and decoded length).
"""
import argparse, concurrent.futures as cf, json, math, pathlib, re, subprocess, sys

import numpy as np

ROOT = pathlib.Path(__file__).resolve().parents[3]
sys.path.insert(0, str(ROOT / "tools/audio"))
import build_sound_map as bsm  # noqa: E402

OUT = ROOT / "build/agent_sfx_audit"
REJECTS = ROOT / "tools/audio/audit/rejects.json"
ACCEPTED = ROOT / "tools/audio/audit/accepted.json"  # flagged picks reviewed and kept, with the reason
SUMMARY = ROOT / "docs/audio/SOUND_AUDIT.md"

# ---------------------------------------------------------------------------------------------------------------- fit
# Kinds: what one clip of the pool must look like (as the engine plays it, i.e. within the pool's cap).
#   onsets   most separate events allowed in the played part
#   eff      (min, max) seconds of played sound after silence trim
#   attack   longest attack in ms (onset to -3 dB of peak)
#   voiced   highest fraction of active frames with a clear pitch (tonal content)
#   speech   speech-like voiced syllables not allowed
#   music    note sequences (several stable pitches) not allowed
#   snr      lowest peak-to-noise-floor distance in dB
#   bw       lowest bandwidth in Hz (energy within 60 dB of the strongest band)
KINDS = {
    "impact":  dict(onsets=2, eff=(.06, 2.0), attack=60, voiced=.6, speech=False, music=False, snr=30, bw=7000),
    "thud":    dict(onsets=2, eff=(.06, 2.0), attack=120, voiced=.8, speech=False, music=False, snr=28, bw=3000),
    "wet":     dict(onsets=3, eff=(.06, 1.8), attack=150, voiced=.6, speech=False, music=False, snr=26, bw=6000),
    "whoosh":  dict(onsets=2, eff=(.10, 1.6), attack=700, voiced=.3, speech=False, music=False, snr=24, bw=7000),
    "blast":   dict(onsets=3, eff=(.4, 6.0), attack=150, voiced=.7, speech=False, music=False, snr=26, bw=5000),
    "mech":    dict(onsets=12, eff=(.1, 6.0), attack=None, voiced=.8, speech=False, music=True, snr=24, bw=6000),
    "texture": dict(onsets=99, eff=(.5, 12.0), attack=None, voiced=.6, speech=False, music=False, snr=12, bw=5000),
    "voice":   dict(onsets=4, eff=(.2, 5.0), attack=None, voiced=1.0, speech=False, music=False, snr=24, bw=5000),
    "magic":   dict(onsets=5, eff=(.2, 6.0), attack=None, voiced=1.0, speech=False, music=False, snr=24, bw=7000),
    "tonal":   dict(onsets=8, eff=(.3, 12.0), attack=None, voiced=1.0, speech=False, music=False, snr=20, bw=4000),
    "pickup":  dict(onsets=6, eff=(.08, 2.0), attack=None, voiced=1.0, speech=False, music=False, snr=28, bw=8000),
}
ONE_SHOT = {"impact", "thud", "wet", "whoosh", "blast", "voice", "pickup"}  # kinds whose noise floor shows between events
# pool -> (kind, extra constraints). Spectral constraints: lowmid_min (fraction below 2 kHz), low_min (below 250 Hz),
# high_min (above 2 kHz), b150_min / b150_max (fraction below 150 Hz), b26_min (fraction in 2-6 kHz), cent (min, max) Hz.
PROFILES = {
    "stone_impact": ("impact", dict(lowmid_min=.3, cent=(250, 5000))),
    "wood_impact": ("impact", dict(lowmid_min=.45, cent=(300, 4000))),
    "metal_impact": ("impact", dict(cent=(600, 9000), eff=(.08, 2.4), voiced=1.0)),
    "body_hit": ("thud", dict(lowmid_min=.3, cent=(100, 6500), eff=(.06, 1.0))),
    "gore": ("wet", {}), "gore_splat": ("wet", {}), "gore_drip": ("wet", dict(eff=(.04, .9))),
    "bone": ("impact", dict(cent=(600, 11000), onsets=3, attack=150)),
    "swing_whoosh": ("whoosh", dict(cent=(400, 7000), eff=(.1, 1.3))),
    "heavy_whoosh": ("whoosh", dict(cent=(150, 3500), eff=(.2, 1.8))),
    "fire_whoosh": ("whoosh", dict(eff=(.2, 2.4), attack=900, onsets=3, voiced=.45)),
    "explosion": ("blast", dict(low_min=.15)),
    "rockfall": ("blast", dict(onsets=30, eff=(.5, 5.0), attack=None, lowmid_min=.45, voiced=.6)),
    "stone_grind": ("texture", dict(onsets=40, eff=(.4, 5.0), lowmid_min=.3)),
    "chain": ("mech", dict(cent=(400, 9000), music=False, onsets=16)),
    "metal_mech": ("mech", {}),
    "heavy_thud": ("thud", dict(low_min=.2, cent=(60, 1800))),
    "ice": ("impact", dict(high_min=.15, onsets=6, eff=(.1, 3.0), attack=120)),
    "wood_creak": ("tonal", dict(eff=(.3, 3.5), onsets=6, music=True)),
    "gate": ("mech", dict(eff=(.5, 5.0), voiced=1.0)),
    "splash": ("wet", dict(eff=(.15, 2.0))),
    "wolf": ("voice", {}), "orc": ("voice", {}), "beast": ("voice", dict(low_min=.08)), "undead": ("voice", {}),
    "ethereal": ("voice", dict(onsets=6)), "reptile": ("voice", {}), "insect": ("voice", dict(onsets=10)),
    "demon": ("voice", {}), "dragon": ("voice", dict(eff=(.6, 6.0), low_min=.08)), "rat": ("voice", dict(onsets=8)),
    "slime": ("wet", dict(onsets=8, eff=(.15, 2.5), attack=None)), "evil_laugh": ("voice", dict(onsets=12, speech=True)),
    "death_whistle": ("voice", dict(onsets=6)), "lion_roar": ("voice", {}), "eagle": ("voice", {}), "hiss": ("voice", {}),
    "spit": ("wet", {}),
    "waterfall": ("texture", {}), "wind": ("texture", {}), "lava": ("texture", {}), "thunder": ("blast", dict(onsets=8, eff=(.8, 9.0), attack=None)),
    "bells": ("tonal", dict(music=True, onsets=12)), "clock": ("mech", dict(music=False)),
    "birds_bats": ("voice", dict(onsets=10)), "wings": ("mech", dict(eff=(.15, 2.6), music=False)),
    "magic_sparkle": ("magic", dict(high_min=.2)), "dark_magic": ("magic", {}), "energy": ("magic", {}),
    "coins": ("pickup", dict(onsets=12, high_min=.2)), "keys": ("pickup", dict(onsets=12, high_min=.2)),
    "potion": ("pickup", dict(onsets=8)),
    "arrow": ("whoosh", dict(onsets=3, eff=(.08, 1.3))), "bite": ("wet", dict(onsets=4)),
    "braam": ("blast", dict(onsets=4, attack=400, voiced=1.0, low_min=.12)),
    "glass": ("impact", dict(onsets=8, eff=(.2, 3.0), high_min=.3)),
    "choir": ("tonal", dict(speech=False)), "wind_gust": ("whoosh", dict(eff=(.3, 6.0), onsets=4)),
    "frost": ("magic", {}), "latch": ("mech", dict(eff=(.1, 2.0))), "book": ("mech", {}),
    "magic_bolt": ("magic", dict(eff=(.15, 1.2))), "portal": ("magic", dict(onsets=8)), "acid": ("wet", dict(onsets=6, attack=None, eff=(.2, 2.5))),
    "arrow_hit": ("impact", dict(onsets=3, voiced=.6)),
    # layered explosions: the crack carries 2-6 kHz and little below 150 Hz, the body and sub layers sit below 150 Hz
    "xp_crack": ("blast", dict(eff=(.1, 1.6), onsets=2, attack=60, b26_min=.07, b150_max=.45)),
    "xp_body": ("blast", dict(eff=(.15, 3.0), onsets=3, attack=200, voiced=1.0, bw=300, b150_min=.6)),
    "xp_sub": ("blast", dict(eff=(.5, 6.0), onsets=4, attack=500, voiced=1.0, bw=300, b150_min=.6)),
    "xp_core": ("blast", dict(low_min=.15, b150_min=.3, attack=200)),
    "xp_rumble": ("texture", dict(eff=(.8, 12.0), voiced=1.0, bw=300, b150_min=.3)),
    "xp_debris_stone": ("texture", dict(eff=(.3, 6.0))), "xp_debris_wood": ("texture", dict(eff=(.3, 6.0))),
    "xp_debris_metal": ("texture", dict(eff=(.3, 6.0))),
    # gore: single wet events, never cartoony
    "blood_spray": ("wet", dict(eff=(.1, 1.5), attack=900, high_min=.3)), "gib_big": ("wet", dict(eff=(.1, 1.8), attack=250)),
    "bone_crack": ("impact", dict(cent=(1500, 12000), onsets=3, attack=800, eff=(.1, 1.2), snr=28)),
    "guts": ("wet", dict(onsets=5, attack=None, eff=(.2, 2.0))), "flesh_tear": ("wet", dict(onsets=4, attack=None, eff=(.1, 1.8))),
    "gore_sub": ("thud", dict(b150_min=.4, cent=(60, 2500), attack=200, voiced=1.0)), "slime_burst": ("wet", dict(onsets=4, attack=900, eff=(.1, 1.5))),
    # enemy deaths and hurts
    "orc_death": ("voice", {}), "orc_hurt": ("voice", dict(eff=(.1, 1.5))), "male_death": ("voice", dict(eff=(.15, 3.0))),
    "troll_death": ("voice", dict(low_min=.08)), "troll_hurt": ("voice", dict(eff=(.1, 1.5))), "demon_death": ("voice", {}),
    "undead_death": ("voice", {}), "reptile_death": ("voice", {}), "spectral_wail": ("voice", dict(onsets=6)),
    "insect_death": ("voice", dict(eff=(.1, 2.0), onsets=6)), "wolf_yelp": ("voice", dict(eff=(.1, 2.0))),
    "rat_squeal": ("voice", dict(eff=(.08, 1.2), onsets=6, high_min=.3)),
    "armour_fall": ("impact", dict(onsets=4, eff=(.1, 2.0), voiced=.8, attack=500)),
    "bone_collapse": ("texture", dict(onsets=20, eff=(.3, 3.0))), "wood_splinter": ("texture", dict(onsets=12, eff=(.3, 4.0))), "fire_breath": ("texture", dict(onsets=6)), "wraith_pass": ("whoosh", dict(eff=(.3, 5.0), onsets=4, voiced=.8)),
}


def profile(pool):
    kind, extra = PROFILES.get(pool, ("texture" if pool.startswith(("step_", "gear_")) else "magic", {}))
    p = dict(KINDS[kind])
    p.update(extra)
    p["kind"] = kind
    return p


# ------------------------------------------------------------------------------------------------------- measurement
def probe(path):
    try:
        r = subprocess.run(["ffprobe", "-v", "error", "-select_streams", "a:0", "-show_entries",
                            "stream=codec_name,sample_rate,channels,bits_per_sample,bits_per_raw_sample,sample_fmt,bit_rate",
                            "-of", "json", str(path)], capture_output=True, text=True, timeout=60)
        s = json.loads(r.stdout)["streams"][0]
    except Exception:  # noqa: BLE001
        return {}
    bits = int(s.get("bits_per_raw_sample") or 0) or int(s.get("bits_per_sample") or 0)
    if not bits:
        bits = {"u8": 8, "u8p": 8, "s16": 16, "s16p": 16, "s32": 24, "s32p": 24}.get(s.get("sample_fmt", ""), 0)
    return {"codec": s.get("codec_name", ""), "rate": int(s.get("sample_rate") or 0), "ch": int(s.get("channels") or 0),
            "bits": bits, "kbps": round(int(s.get("bit_rate") or 0) / 1000)}


def decode(path, secs, rate):
    r = subprocess.run(["ffmpeg", "-v", "error", "-nostdin", "-i", str(path), "-t", f"{secs:.3f}", "-f", "f32le", "-"],
                       capture_output=True, timeout=300)
    raw = np.frombuffer(r.stdout, dtype="<f4")
    return raw


def frames(x, n, hop):
    if len(x) < n:
        x = np.pad(x, (0, n - len(x)))
    k = 1 + (len(x) - n) // hop
    idx = np.arange(n)[None, :] + hop * np.arange(k)[:, None]
    return x[idx]


def measure(path, cap, full_secs):
    """Features of one file. cap: seconds the engine plays; full_secs: file duration."""
    info = probe(path)
    rate, ch = info.get("rate") or 48000, max(1, info.get("ch") or 1)
    whole = min(full_secs, 20.0)
    raw = decode(path, whole, rate)
    if raw.size < ch * 64:
        return dict(info, error="decode failed")
    raw = raw[: raw.size - raw.size % ch].reshape(-1, ch)
    absr = np.abs(raw)
    # clipping: runs of >= 4 samples at full scale in any channel
    hot = (absr >= 0.9985).any(axis=1).astype(np.int8)
    runs = 0
    if hot.any():
        d = np.diff(np.concatenate(([0], hot, [0])))
        starts, ends = np.where(d == 1)[0], np.where(d == -1)[0]
        runs = int(((ends - starts) >= 4).sum())
    x0 = raw.mean(axis=1).astype(np.float64)
    peak_all = float(absr.max()) + 1e-12
    # DC offset / infrasound share (energy below 25 Hz): it inflates the engine's RMS normalisation and hides the sound.
    from scipy.signal import butter, sosfilt
    x = sosfilt(butter(4, 25, "highpass", fs=rate, output="sos"), x0)
    sub_share = float(1 - (x ** 2).sum() / ((x0 ** 2).sum() + 1e-20))
    n = 1 << int(round(math.log2(rate * 0.0213)))
    hop = n // 2
    F = frames(x, n, hop)
    rms = np.sqrt((F ** 2).mean(axis=1)) + 1e-12
    db = 20 * np.log10(rms)
    t = (np.arange(len(db)) * hop + n / 2) / rate
    top = db.max()
    # engine view: leading silence trimmed at -54 dB below peak, read up to cap from the file start
    act = np.where(db > top - 54)[0]
    first = act[0] if act.size else 0
    capf = int(cap * rate / hop)
    seg = np.arange(first, min(len(db), max(first + 1, capf)))
    sdb = db[seg]
    stop = sdb.max()
    above = np.where(sdb > stop - 40)[0]
    eff = (above[-1] - above[0] + 1) * hop / rate if above.size else 0.0
    eff_end_all = (np.where(db > top - 40)[0][-1] - first + 1) * hop / rate
    # noise floor over the whole decoded file (frames that are not digital silence)
    live = db[db > -110]
    floor = float(np.percentile(live, 3)) if live.size else -120.0
    snr = float(np.percentile(live, 99)) - floor if live.size else 0.0
    # spectra
    win = np.hanning(n)
    S = np.abs(np.fft.rfft(F[seg] * win, axis=1)) ** 2
    freqs = np.fft.rfftfreq(n, 1 / rate)
    w = (sdb > stop - 30)
    spec = S[w].mean(axis=0) + 1e-20
    tot = spec.sum()
    cent = float((spec * freqs).sum() / tot)
    cum = np.cumsum(spec) / tot
    roll = float(freqs[min(len(freqs) - 1, np.searchsorted(cum, .85))])
    low = float(spec[freqs < 250].sum() / tot)
    lowmid = float(spec[freqs < 2000].sum() / tot)
    b150 = float(spec[freqs < 150].sum() / tot)  # explosion body / sub layers
    b26 = float(spec[(freqs >= 2000) & (freqs < 6000)].sum() / tot)  # explosion crack layers
    high = 1 - lowmid
    # bandwidth: highest third-octave band within 60 dB of the strongest one
    edges = 25 * 2 ** (np.arange(0, 30) / 3)
    bands = [spec[(freqs >= a) & (freqs < a * 2 ** (1 / 3))].sum() for a in edges if a * 2 ** (1 / 3) < rate / 2]
    bands = np.array(bands) + 1e-20
    bdb = 10 * np.log10(bands)
    ok = np.where(bdb > bdb.max() - 60)[0]
    bw = float(edges[ok[-1]] * 2 ** (1 / 3)) if ok.size else 0.0
    flat_fr = np.exp(np.log(S[w] + 1e-20).mean(axis=1)) / (S[w].mean(axis=1) + 1e-20)
    flat = float(np.median(flat_fr)) if flat_fr.size else 0.0
    # onsets: half-wave rectified log spectral flux, adaptive threshold, 70 ms minimum gap, loud frames only
    L = np.log1p(S / (S.max() + 1e-20) * 1e4)
    flux = np.maximum(0, np.diff(L, axis=0)).sum(axis=1)
    flux = np.concatenate(([flux[0] if flux.size else 0], flux))
    onsets = []
    if flux.size > 2:
        med = np.median(flux)
        mad = np.median(np.abs(flux - med)) + 1e-9
        thr = med + 6 * mad
        gap = max(1, int(.07 * rate / hop))
        rise = np.concatenate(([0], np.diff(sdb)))
        for i in range(1, len(flux) - 1):
            if flux[i] >= thr and flux[i] >= flux[i - 1] and flux[i] >= flux[i + 1] and sdb[min(i + 2, len(sdb) - 1)] > stop - 22 \
                    and rise[i:i + 3].max() > 2.5 and (not onsets or i - onsets[-1] >= gap):
                onsets.append(i)
        if not onsets:
            onsets = [0]
    # major events: onsets whose following 60 ms reach within 8 dB of the played peak (debris and drips are not events)
    k6 = max(1, int(.06 * rate / hop))
    major = [i for i in onsets if sdb[i:i + k6 + 1].max() > stop - 8] or onsets[:1]
    # attack: first frame above peak-25 -> first frame within 3 dB of the played peak
    a0 = int(np.argmax(sdb > stop - 25))
    a1 = int(np.argmax(sdb >= stop - 3))
    attack = max(0.0, (a1 - a0) * hop / rate * 1000)
    pk = int(np.argmax(sdb))
    tail_f = np.where(sdb[pk:] > stop - 40)[0]
    tail = float(tail_f[-1] * hop / rate) if tail_f.size else 0.0
    # pitch: normalised autocorrelation per frame, 60..1000 Hz
    Fn = F[seg][w] * win if w.any() else F[seg][:1] * win
    ac = np.fft.irfft(np.abs(np.fft.rfft(Fn, n=2 * n, axis=1)) ** 2, axis=1)[:, :n]
    ac = ac / (ac[:, :1] + 1e-20)
    lo_l, hi_l = int(rate / 1000), int(rate / 60)
    seg_ac = ac[:, lo_l:hi_l]
    lag = seg_ac.argmax(axis=1) + lo_l
    clar = seg_ac.max(axis=1)
    f0 = rate / lag
    voiced = (clar > .55) & (f0 >= 110)  # a low decaying thump is periodic too; that is weight, not pitch
    vfrac = float(voiced.mean()) if voiced.size else 0.0
    semis = 12 * np.log2(f0[voiced] / 440.0) if voiced.any() else np.array([])
    # pitched: frames with a clear pitch >= 200 Hz that holds within half a semitone of the previous frame (tones,
    # beeps, sung or synth notes; a decaying body resonance or a broadband whoosh does not hold a pitch like this)
    st = 12 * np.log2(f0 / 440.0)
    hold = np.concatenate(([False], np.abs(np.diff(st)) < .5))
    pitched = float(((clar > .7) & (f0 >= 200) & hold).mean()) if clar.size else 0.0
    stable = float(np.median(np.abs(np.diff(semis)))) if semis.size > 3 else 99.0
    notes = 0
    if semis.size > 6:  # distinct stable pitch plateaus (>= 3 frames each, >= 1 semitone apart)
        r = np.round(semis)
        plateaus, run = [], 1
        for i in range(1, len(r)):
            if r[i] == r[i - 1]:
                run += 1
            else:
                if run >= 3: plateaus.append(r[i - 1])
                run = 1
        if run >= 3: plateaus.append(r[-1])
        notes = len(set(plateaus))
    music = bool(vfrac > .5 and stable < .35 and notes >= 3 and len(onsets) >= 3)
    # speech: voiced syllables 85..320 Hz with 2.5..8 Hz envelope modulation
    env = 10 ** (sdb / 20)
    speech = False
    if len(env) > 40 and voiced.any():
        E = np.abs(np.fft.rfft(env - env.mean())) ** 2
        mf = np.fft.rfftfreq(len(env), hop / rate)
        mod = float(E[(mf >= 2.5) & (mf <= 8)].sum() / (E[(mf >= .5) & (mf <= 20)].sum() + 1e-20))
        f0m = float(np.median(f0[voiced]))
        speech = bool(.3 < vfrac < .9 and 85 < f0m < 320 and mod > .45 and len(onsets) >= 4 and eff > 1.0)
    return dict(info, dur=round(full_secs, 3), cap=cap, eff=round(eff, 3), eff_all=round(eff_end_all, 2),
                peak_db=round(20 * math.log10(peak_all), 1), rms_db=round(float(stop), 1), floor_db=round(floor, 1),
                snr=round(snr, 1), clip=runs, onsets=len(major), onsets_all=len(onsets), attack=round(attack), tail=round(tail, 2),
                sub=round(sub_share, 3), pitched=round(pitched, 2),
                cent=round(cent), roll=round(roll), low=round(low, 3), lowmid=round(lowmid, 3), high=round(high, 3), b150=round(b150, 3), b26=round(b26, 3),
                bw=round(bw), flat=round(flat, 3), voiced=round(vfrac, 2), stable=round(stable, 2), notes=notes,
                music=music, speech=speech)


def verdict(f, p, name):
    """Reasons a measured file does not fit its pool profile (empty = fits)."""
    if "error" in f:
        return ["undecodable"]
    why = []
    if f.get("rate", 48000) < 22050 or f.get("bits") == 8:
        why.append(f"lo-fi {f.get('rate')} Hz/{f.get('bits')} bit")
    elif f.get("codec") == "mp3" and 0 < f.get("kbps", 999) < 96:
        why.append(f"lo-fi mp3 {f['kbps']} kbps")
    if f["clip"] >= 3:
        why.append(f"clipped x{f['clip']}")
    if p["kind"] in ONE_SHOT and f["snr"] < p["snr"]:
        why.append(f"noisy (SNR {f['snr']:.0f} dB)")
    if f["bw"] < p["bw"]:
        why.append(f"band-limited ({f['bw'] / 1000:.1f} kHz)")
    if f["onsets"] > p["onsets"]:
        why.append(f"{f['onsets']} events")
    lo, hi = p["eff"]
    if f["eff"] < lo:
        why.append(f"too short ({f['eff']:.2f} s)")
    if f["eff"] > hi:
        why.append(f"too long ({f['eff']:.1f} s)")
    if p["kind"] not in ("texture", "tonal", "mech") and f["dur"] > max(12.0, f["cap"] * 8) and f["onsets"] > 2:
        why.append(f"long recording used as one-shot ({f['dur']:.0f} s)")
    if p.get("attack") and f["attack"] > p["attack"]:
        why.append(f"slow attack ({f['attack']} ms)")
    if f["pitched"] > p["voiced"]:
        why.append(f"tonal ({f['pitched']:.2f} pitched)")
    if f["sub"] > .4:
        why.append(f"DC/infrasound ({f['sub']:.2f} of energy below 25 Hz)")
    if f["music"] and not p["music"]:
        why.append(f"music-like ({f['notes']} notes)")
    if f["speech"] and not p["speech"]:
        why.append("speech-like")
    if "lowmid_min" in p and f["lowmid"] < p["lowmid_min"]:
        why.append(f"too bright ({f['lowmid']:.2f} below 2 kHz)")
    if "low_min" in p and f["low"] < p["low_min"]:
        why.append(f"no weight ({f['low']:.2f} below 250 Hz)")
    if "high_min" in p and f["high"] < p["high_min"]:
        why.append(f"dull ({f['high']:.2f} above 2 kHz)")
    if "b150_min" in p and f.get("b150", 0) < p["b150_min"]:
        why.append(f"thin low end ({f.get('b150', 0):.2f} below 150 Hz)")
    if "b150_max" in p and f.get("b150", 0) > p["b150_max"]:
        why.append(f"too much sub ({f.get('b150', 0):.2f} below 150 Hz)")
    if "b26_min" in p and f.get("b26", 0) < p["b26_min"]:
        why.append(f"no crack ({f.get('b26', 0):.2f} in 2-6 kHz)")
    if "cent" in p and not (p["cent"][0] <= f["cent"] <= p["cent"][1]):
        why.append(f"centroid {f['cent']} Hz")
    return why


# ---------------------------------------------------------------------------------------------------------- driver
def pool_uses(rules, host):
    uses = {}
    for key, layers, s in rules + host:
        for pool, mode, gain, pv, opts in layers:
            m = re.search(r"max=([\d.]+)", opts)
            uses.setdefault(pool, []).append((key, mode, gain, float(m.group(1)) if m else 3.0, s.get("count", 0)))
    return uses


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--legacy", action="store_true", help="pools as before rejects, pins and one-pool-per-file")
    ap.add_argument("--depth", type=float, default=0, help="also measure the next K x n candidates of searched pools")
    ap.add_argument("--write-rejects", action="store_true")
    ap.add_argument("--summary", action="store_true", help="write docs/audio/SOUND_AUDIT.md")
    ap.add_argument("--before", help="audit json of the earlier state, for the before/after numbers in the summary")
    ap.add_argument("--out", default=str(OUT))
    ap.add_argument("--tag", default="")
    ap.add_argument("--jobs", type=int, default=12)
    a = ap.parse_args()
    out = pathlib.Path(a.out)
    out.mkdir(parents=True, exist_ok=True)
    if a.legacy:
        bsm.SHARED_POOLS = set(bsm.POOLS) | set(bsm.boss_design.EXTRA_POOLS)
        bsm.REJECTS, bsm.MANUAL_REJECTS, bsm.PINNED = {}, {}, {}
    index = json.loads((ROOT / "build/audio_library_index.json").read_text(encoding="utf-8"))
    if a.legacy:  # the library as it was: without the gap-fill downloads and the footstep agent's curated set
        index = [e for e in index if "/sfx_design/" not in e["path"] and "/curated_footsteps/" not in e["path"]]
    cat = json.loads((ROOT / "docs/audio/sound_catalogue.json").read_text(encoding="utf-8"))
    boss = json.loads(bsm.BOSS_CUES.read_text(encoding="utf-8"))["banks"]
    pools, _ = bsm.compute_pools(index)
    rules, host, untouched = bsm.all_rules(cat, boss)
    uses = pool_uses(rules, host)
    # the window judged is the median cap of the rules using the pool (a rare long use does not decide the fit)
    caps = {p: sorted(u[3] for u in v)[len(v) // 2] for p, v in uses.items()}
    plays = {p: sum(u[4] for u in v) for p, v in uses.items()}
    # files to measure: picks, plus candidates
    jobs = {}
    for pool, files in pools.items():
        for e in files:
            jobs[(e["path"], caps.get(pool, 3.0))] = e
    cands = {}
    if a.depth:
        specs = {**bsm.POOLS, **bsm.boss_design.EXTRA_POOLS}
        for pool, spec in specs.items():
            if pool in bsm.FOOTSTEP_POOLS or not spec:
                continue
            want = int(spec[4] * a.depth)
            seen, lst = set(), []
            for _, path, e in bsm.ranked(index, spec, pool in bsm.LONG_OK | bsm.boss_design.LONG_OK):
                stem = re.sub(r"[^a-z0-9]", "", path.rsplit("/", 1)[-1].rsplit(".", 1)[0].lower())
                if stem in seen:
                    continue
                seen.add(stem)
                lst.append(e)
                if len(lst) >= want:
                    break
            cands[pool] = lst
            for e in lst:
                jobs[(e["path"], caps.get(pool, 3.0))] = e
    cache_f = out / "features.json"
    cache = json.loads(cache_f.read_text(encoding="utf-8")) if cache_f.exists() else {}

    def ck(path, cap, e):
        return f"{path}|{e['bytes']}|{cap}"

    todo = [(p, c, e) for (p, c), e in jobs.items() if "b150" not in cache.get(ck(p, c, e), {})]
    print(f"{len(jobs)} (file, cap) pairs, {len(todo)} to measure", flush=True)

    def run(j):
        p, c, e = j
        try:
            return ck(p, c, e), measure(ROOT / p, c, e["seconds"])
        except Exception as ex:  # noqa: BLE001
            return ck(p, c, e), {"error": str(ex)[:120]}

    with cf.ThreadPoolExecutor(a.jobs) as ex:
        for i, (k, f) in enumerate(ex.map(run, todo)):
            cache[k] = f
            if i % 100 == 99:
                print(f"  {i + 1}/{len(todo)}", flush=True)
                cache_f.write_text(json.dumps(cache), encoding="utf-8")
    cache_f.write_text(json.dumps(cache), encoding="utf-8")

    # verdicts for picks
    rows, owners = [], {}
    accepted = json.loads(ACCEPTED.read_text(encoding="utf-8")) if ACCEPTED.exists() and not a.legacy else {}
    for pool, files in pools.items():
        p = profile(pool)
        for e in files:
            f = cache[ck(e["path"], caps.get(pool, 3.0), e)]
            why = verdict(f, p, pool)
            rel = bsm.rel_sfx(e)
            owners.setdefault(rel, []).append(pool)
            acc = accepted.get(rel, {})
            ok = why and (pool in acc.get("pools", []) or "*" in acc.get("pools", []))
            rows.append(dict(pool=pool, file=rel, why=[] if ok else why, flags=why, accepted=acc.get("reason") if ok else None,
                             f=f, foot=pool in bsm.FOOTSTEP_POOLS))
    dups = {r: ps for r, ps in owners.items() if len(ps) > 1}
    for r in rows:
        others = [q for q in dups.get(r["file"], []) if q != r["pool"]]
        r["dup"] = others
    tag = f"_{a.tag}" if a.tag else ""
    res = dict(rows=rows, dups=dups, caps=caps, plays=plays,
               pools={k: len(v) for k, v in pools.items()}, untouched=[f"{s['bank']}/{s['name']}" for s in untouched])
    (out / f"audit{tag}.json").write_text(json.dumps(res, indent=0), encoding="utf-8")
    write_table(out / f"audit{tag}.md", rows, pools, caps, plays, dups)
    mis = [r for r in rows if r["why"] and not r["foot"]]
    print(f"{len(rows)} picks audited ({sum(not r['foot'] for r in rows)} outside footsteps); "
          f"{len(mis)} misfits; {len(dups)} files in several pools")
    if a.write_rejects:
        write_rejects(cands, pools, caps, cache, ck)
    if a.summary:
        write_summary(res, json.loads(pathlib.Path(a.before).read_text(encoding="utf-8")) if a.before else None)


def write_table(path, rows, pools, caps, plays, dups):
    md = ["# Sound design acoustic audit (full table)", "",
          "Generated by `tools/audio/audit/sfx_audit.py`. Measured on the part the engine plays (file start to the pool's largest "
          "`max=` cap, leading silence trimmed). Columns: eff = played seconds above -40 dB, ons = onsets (events), att = attack ms, "
          "cent = spectral centroid Hz, low/high = energy share below 250 Hz / above 2 kHz, bw = bandwidth kHz, snr = dB, "
          "vo = voiced fraction, clip = clipped runs.", ""]
    for pool in pools:
        pr = [r for r in rows if r["pool"] == pool]
        p = profile(pool)
        bad = sum(bool(r["why"]) for r in pr)
        md += [f"## {pool} ({len(pr)} files, kind {p['kind']}, cap {caps.get(pool, 3.0)} s, {plays.get(pool, 0)} logged plays, {bad} misfits)", "",
               "| file | rate/bits | eff | ons | att | cent | low | high | bw | snr | vo | clip | verdict |",
               "| --- | --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | --- |"]
        for r in pr:
            f = r["f"]
            if "error" in f:
                md.append(f"| `{r['file']}` | | | | | | | | | | | | undecodable |")
                continue
            v = "; ".join(r["why"]) or (f"accepted ({'; '.join(r['flags'])}): {r['accepted']}" if r.get("accepted") else "ok")
            if r["dup"]:
                v += f" (also in {', '.join(r['dup'])})"
            md.append(f"| `{r['file']}` | {f.get('rate')}/{f.get('bits')} | {f['eff']:.2f} | {f['onsets']} | {f['attack']} | {f['cent']} | "
                      f"{f['low']:.2f} | {f['high']:.2f} | {f['bw'] / 1000:.1f} | {f['snr']:.0f} | {f['voiced']:.2f} | {f['clip']} | {v} |")
        md.append("")
    path.write_text("\n".join(md) + "\n", encoding="utf-8", newline="\n")


def write_rejects(cands, pools, caps, cache, ck):
    data = json.loads(REJECTS.read_text(encoding="utf-8")) if REJECTS.exists() else {}
    measured = {}
    pinned = {k for pats in bsm.PINNED.values() for f in pats for k in [f]}
    for pool, lst in list(cands.items()) + [(k, v) for k, v in pools.items() if k not in bsm.FOOTSTEP_POOLS and k not in bsm.boss_design.FIXED_POOLS]:
        lst = [e for e in lst if not any(__import__("fnmatch").fnmatchcase(bsm.rel_sfx(e), f) for f in bsm.PINNED.get(pool, []))]
        p = profile(pool)
        for e in lst:
            f = cache.get(ck(e["path"], caps.get(pool, 3.0), e))
            if not f:
                continue
            why = verdict(f, p, pool)
            if why:
                measured.setdefault(bsm.rel_sfx(e), {})[pool] = "; ".join(why)
    for rel, per in sorted(measured.items()):
        old = data.get(rel, {})
        if old.get("manual"):
            continue
        for k, v in zip(old.get("pools", []), old.get("reason", "").split(" | ")):  # keep earlier measured rejects
            per.setdefault(k, v.split(": ", 1)[-1])
        data[rel] = {"pools": sorted(per), "reason": " | ".join(f"{k}: {v}" for k, v in sorted(per.items()))}
    REJECTS.write_text(json.dumps(dict(sorted(data.items())), indent=1) + "\n", encoding="utf-8", newline="\n")
    print(f"rejects.json: {len(data)} files ({sum(1 for v in data.values() if v.get('manual'))} manual)")


def kind_of(why):
    k = []
    for w in why:
        for key, label in (("lo-fi", "low quality (rate/bits/bitrate)"), ("clipped", "clipping"), ("noisy", "noise floor"),
                           ("band-limited", "band-limited"), ("events", "several events in one clip"),
                           ("long recording", "long recording as one-shot"), ("too long", "too long for the event"),
                           ("too short", "too short"), ("slow attack", "slow attack"), ("tonal", "tonal/pitched"),
                           ("music", "music-like"), ("speech", "speech-like"), ("bright", "wrong weight (too bright)"),
                           ("weight", "wrong weight (no low end)"), ("dull", "wrong timbre (no top end)"), ("centroid", "wrong timbre (centroid)")):
            if key in w:
                k.append(label)
                break
    return k


def stats(res):
    rows = [r for r in res["rows"] if not r["foot"]]
    kinds = {}
    for r in rows:
        for k in set(kind_of(r["why"])):
            kinds[k] = kinds.get(k, 0) + 1
    dups = {f: p for f, p in res["dups"].items() if not all(q in bsm.FOOTSTEP_POOLS for q in p)}
    return dict(picks=len(rows), mis=sum(bool(r["why"]) for r in rows), kinds=kinds, dups=len(dups),
                acc=sum(bool(r.get("accepted")) for r in rows),
                files={r["file"] for r in rows})


def write_summary(res, before):
    now = stats(res)
    md = ["# Sound design audit", "",
          "Acoustic check of every file the enhanced sound design pools pick (`tools/audio/audit/sfx_audit.py`; full table in "
          "`build/agent_sfx_audit/audit.md`). Each pool has a fit profile (one event or a texture, attack, played length, weight, "
          "brightness, tonality, quality) and every pick outside it is flagged. Measured misfits found among the ranked search "
          "candidates are recorded in `tools/audio/audit/rejects.json`, which `build_sound_map.py` skips, so the search takes the "
          "next file that fits; explicit picks live in `PINNED` there. Footstep pools (`step_*`, `gear_*`) belong to "
          "`tools/audio/footsteps/` and are not judged here.", "",
          "Rerun: `python -I tools/audio/library_index.py`, `python -I tools/audio/build_sound_map.py`, then "
          "`python -I tools/audio/audit/sfx_audit.py --depth 3 --write-rejects` and build the map again until the misfit count stops falling. "
          "Reviewed exceptions (a flag that is right for the sound, such as debris after a stone hit) are listed with their reason in "
          "`tools/audio/audit/accepted.json`. The files that fill the gaps are fetched by `tools/audio/audit/fetch_sfx.py` (Sonniss GDC "
          "mirrors on archive.org, BigSoundBank CC0, OpenGameArt CC0 / CC BY 3.0) and single yelps and squeaks are cut from long "
          "recordings by `tools/audio/audit/cut_vocal.py`; every file is in its source's `MANIFEST.json`.", ""]
    if before:
        b = stats(before)
        md += ["## Before / after", "", "| | before | after |", "| --- | ---: | ---: |",
               f"| picks audited (non-footstep) | {b['picks']} | {now['picks']} |",
               f"| misfits | {b['mis']} | {now['mis']} |",
               f"| files in more than one pool | {b['dups']} | {now['dups']} |",
               f"| files replaced | | {len(b['files'] - now['files'])} |", ""]
        md += ["| misfit kind | before | after |", "| --- | ---: | ---: |"]
        for k in sorted(set(b["kinds"]) | set(now["kinds"])):
            md.append(f"| {k} | {b['kinds'].get(k, 0)} | {now['kinds'].get(k, 0)} |")
        md.append("")
    md += ["## Pools", "", "| pool | files | kind | cap s | logged plays | misfits left |", "| --- | ---: | --- | ---: | ---: | --- |"]
    for pool, n in res["pools"].items():
        if pool in bsm.FOOTSTEP_POOLS:
            continue
        bad = [r for r in res["rows"] if r["pool"] == pool and r["why"]]
        txt = "; ".join(f"`{r['file'].rsplit('/', 1)[-1]}`: {', '.join(r['why'])}" for r in bad) or "none"
        md.append(f"| {pool} | {n} | {profile(pool)['kind']} | {res['caps'].get(pool, '-')} | {res['plays'].get(pool, 0)} | {txt} |")
    md.append("")
    md += priority_sections(res)
    SUMMARY.write_text("\n".join(md) + "\n", encoding="utf-8", newline="\n")


def _layers(L):
    return ", ".join(f"{x[0]} {x[2] if len(x) == 5 else x[1]:+d}" for x in L)


def priority_sections(res):
    """Explosion layers with their band balance, gore cues, and the per-family death and hurt voices."""
    rows = res["rows"]
    med = lambda pool, k: float(np.median([r["f"].get(k, 0) for r in rows if r["pool"] == pool and r.get("f")] or [0]))
    md = ["## Explosions, gore and enemy deaths", "",
          "These three areas are owned by the combat sound module `tools/audio/combat/`; where its overrides are merged into "
          "`build_sound_map.py` they take precedence over the designs listed below, which record the layer pools this audit built.", "",
          "## Explosions (layered)", "",
          "Every explosion is built from separate layers, each its own pool, and no file serves two layers: a transient crack, a "
          "low-end body (or a longer sub boom for the big ones), the explosion core where the arcade blast is replaced, a debris "
          "tail of the right material and a distant rumble. Band shares are the medians over each pool's files as the engine plays "
          "them (crack: energy in 2-6 kHz with little below 150 Hz; body / sub: mostly below 150 Hz). For scale, a full-range "
          "recorded explosion has 0.01-0.03 of its energy in 2-6 kHz.", "",
          "| layer pool | files | below 150 Hz | 2-6 kHz |", "| --- | ---: | ---: | ---: |"]
    for pool in ("xp_crack", "xp_body", "xp_sub", "xp_core", "xp_rumble", "xp_debris_stone", "xp_debris_wood", "xp_debris_metal"):
        md.append(f"| {pool} | {res['pools'].get(pool, 0)} | {med(pool, 'b150'):.2f} | {med(pool, 'b26'):.2f} |")
    md += ["", "| size | cues | layers (pool dB) |", "| --- | --- | --- |",
           f"| small bomb | LOBBER_BOMB, FIREBALLEXPLO | {_layers(bsm.XP_SMALL)} |",
           f"| barrel | BARREL_EXPLO*, BARREL_GAS | {_layers(bsm.XP_BARREL)} |",
           f"| mine cart, plane | MINECAREXPLO, PLANEEXPLO | {_layers(bsm.XP_METAL)} |",
           f"| generator | GENKILL* | {_layers(bsm.XP_GENERATOR)} |",
           f"| huge | SUICIDE_BOMB (KAMIKAZE_GORE and legendary weapon hits stack the same layer pools) | {_layers(bsm.XP_HUGE)} |", "",
           "Level check: `python -I tools/audio/audit/xp_stack_check.py tools/audio/maps/sound_design.map COMMON/S_SUICIDE_BOMB ...` "
           "mixes 60 random stacks per cue the way the engine conditions clips (loudest 50 ms at -18 dBFS RMS, peak <= -1 dBFS, "
           "rule gains, master -3 dB, +-1 dB jitter). At this revision the loudest stack of every size peaks between -4.4 and "
           "-6.3 dBFS, so the -1 dBFS bus limiter never engages; loudest-50 ms RMS is -18 to -22 dBFS.", ""]
    md += ["## Gore and flesh", "", "Host cues raised by the HD gore system (`GORE/*`), with their layers:", "",
           "| cue | layers (pool dB) |", "| --- | --- |"]
    for bank, name, L in bsm.host_synthetic_rules():
        if bank == "GORE":
            md.append(f"| {name} | {_layers(L)} |")
    md += ["", "| gore pool | files | role |", "| --- | ---: | --- |"]
    for pool, role in (("blood_spray", "wet hiss / spurt"), ("gore_splat", "small wet gib slaps"), ("gib_big", "big wet chunks"),
                       ("bone_crack", "bone cracks and snaps"), ("guts", "viscera squelch"), ("flesh_tear", "flesh tearing"),
                       ("gore_sub", "meaty low body fall for big kills"), ("slime_burst", "wet bursts (blobs, insects)"), ("gore_drip", "drips")):
        md.append(f"| {pool} | {res['pools'].get(pool, 0)} | {role} |")
    md += ["", "## Enemy deaths and hurts", "",
           "Per family (enemy kinds from `enemy_loco()` in `runtime/sound_engine.cpp`); the layers play over the arcade's own cry, "
           "FAR variants 5 dB lower. Kinds without their own death or hurt cue in the ROM (ghost 20, hand 22, imp 23, dog 18, "
           "maggot 12, plague 14, acid 21, gargoyle 29, it 28) keep the arcade sound they share; golems (26) die on GOL*KILL "
           "(rockfall, low body, troll groan, braam) and bosses are designed in `tools/audio/boss_design.py`.", "",
           "| family | cue names | death layers | hurt layers |", "| --- | --- | --- | --- |"]
    for label, pat, death, hurt in bsm.DEATH_HURT:
        md.append(f"| {label} | `{pat.lstrip('^')}` | {_layers(death)} | {_layers(hurt)} |")
    md += ["", "| voice pool | files |", "| --- | ---: |"]
    for pool in ("orc_death", "orc_hurt", "male_death", "armour_fall", "bone_collapse", "spectral_wail", "rat_squeal", "insect_death",
                 "wolf_yelp", "troll_death", "troll_hurt", "wood_splinter", "demon_death", "undead_death", "reptile_death"):
        md.append(f"| {pool} | {res['pools'].get(pool, 0)} |")
    return md + [""]


if __name__ == "__main__":
    main()
