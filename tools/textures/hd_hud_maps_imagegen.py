"""Composite ImageGen-painted realm map masters into:
  1. All progression sheets (42 sheets / 112 unique 4x tiles across Realms A-H, J, K),
     preserving authentic unvisited sepia/monochrome vs visited full-colour vignettes,
     red vs black dashed trails, and crisp Uncial Antiqua / MedievalSharp labels.
  2. All 128x128 -> 512x512 glowing destination highlight overlays (remade directly from
     the new 4x ImageGen full-colour map with a smooth fiery crimson-gold pulsing aura).
  3. Animated red trail dash pieces (<= 32px), matched to the new ImageGen parchment
     with crisp 4x crimson-ink brush strokes.
"""
import argparse, collections, json, shutil, sys
from pathlib import Path
import numpy as np
import cv2
from PIL import Image, ImageDraw

ROOT = Path(__file__).resolve().parents[2]
ORIG = ROOT / 'build/hdtex_full/originals'
ART_DIR = Path(r'C:\Users\meath\.gemini\antigravity\brain\7892869d-c3e1-4f04-ade0-027b8648d5b0')
sys.path.insert(0, str(Path(__file__).resolve().parent))

IMAGEGEN_MASTERS = {
    'A': ART_DIR / 'realm_a_gen_1796187809369.jpg',
    'B': ART_DIR / 'realm_b_gen_1796187807007.jpg',
    'C': ART_DIR / 'realm_c_gen_1796187807538.jpg',
    'D': ART_DIR / 'realm_d_gen_1796187808216.jpg',
    'E': ART_DIR / 'realm_e_temple_map_1796187912157.jpg',
    'F': ART_DIR / 'realm_f_underworld_map_v3_1796187970682.jpg',
    'G': ART_DIR / 'realm_G_province_map_v2_1796187953228.jpg',
    'H': ART_DIR / 'realm_h_battle_map_1796187916786.jpg',
    # 'I': pending image-generator quota reset
    'J': ART_DIR / 'realm_j_dream_map_1796188045615.jpg',
    'K': ART_DIR / 'realm_k_sky_map_1796188047263.jpg',
}


def assemble_sheet(lay, src_of):
    canvas = np.zeros((384, 512, 4), np.uint8)
    for k, x, y in lay:
        s = src_of(k)
        canvas[y:y + s.shape[0], x:x + s.shape[1]] = s
    return canvas


def saturation_score(rgb):
    f = rgb.astype(np.float32)
    sat = (f.max(-1) - f.min(-1))[40:310, 30:480]
    return float((sat > 55).mean() + sat.mean() / 255.0)


def clean_sky_compass_letters(rgb4):
    """Remove the stray 'NO' and 'E' letters beside the compass rose on Realm K."""
    out = rgb4.copy()
    mask = np.zeros(out.shape[:2], np.uint8)
    for (x0, y0, x1, y1) in [(200, 355, 258, 405), (442, 355, 482, 405)]:
        patch = out[y0:y1, x0:x1]
        lum = patch[..., 0] * 0.299 + patch[..., 1] * 0.587 + patch[..., 2] * 0.114
        dark = (lum < 55).astype(np.uint8)
        dark = cv2.dilate(dark, np.ones((7, 7), np.uint8))
        mask[y0:y1, x0:x1] = dark
    if mask.any():
        out = cv2.inpaint(out, mask, 5, cv2.INPAINT_TELEA)
    return out


def remove_union_labels(sheet1, union_mask):
    """Inpaint out the union of all label ink masks in the realm so zero text ghosts survive."""
    if not union_mask.any():
        return sheet1[..., :3].copy()
    m = cv2.dilate(union_mask.astype(np.uint8), np.ones((3, 3), np.uint8))
    return cv2.inpaint(np.ascontiguousarray(sheet1[..., :3]), m, 3, cv2.INPAINT_TELEA)


def transfer_progression(master4_rgb, master1_clean, sheet1_clean):
    """Derive a progression sheet's 4x RGB from the realm's single ImageGen 4x Master.

    - Untouched pixels stay identical to master4_rgb (zero drift, zero seam).
    - Where sheet1_clean differs from master1_clean (unvisited sepia/monochrome vignettes
      vs visited full-colour vignettes, or black vs red dashed paths):
        * Keeps the ImageGen painting's crisp high-frequency luminance detail.
        * Replaces low-frequency Lab colour & luminance with sheet1_clean's exact tone,
          AND pulls chroma smoothly toward sheet1_clean's sepia/monochrome chroma so
          unvisited levels never leak leftover green/blue/red colour from the full-colour master.
    """
    diff1 = np.abs(sheet1_clean.astype(np.float32) - master1_clean.astype(np.float32)).max(-1)
    if diff1.max() < 6.0:
        return master4_rgb.copy()

    m1 = (diff1 > 10.0).astype(np.float32)
    m1 = cv2.dilate(m1, np.ones((5, 5), np.uint8))
    m1 = cv2.GaussianBlur(m1, (0, 0), 2.5)
    m4 = cv2.resize(m1, (2048, 1536), interpolation=cv2.INTER_LINEAR)
    m4 = np.clip(m4, 0.0, 1.0)[..., None]

    m4_u8 = np.clip(np.round(master4_rgb), 0, 255).astype(np.uint8)
    lab_m4 = cv2.cvtColor(m4_u8, cv2.COLOR_RGB2LAB).astype(np.float32)

    s1_up = cv2.resize(sheet1_clean, (2048, 1536), interpolation=cv2.INTER_CUBIC)
    m1_up = cv2.resize(master1_clean, (2048, 1536), interpolation=cv2.INTER_CUBIC)
    lab_s = cv2.cvtColor(s1_up, cv2.COLOR_RGB2LAB).astype(np.float32)
    lab_m1 = cv2.cvtColor(m1_up, cv2.COLOR_RGB2LAB).astype(np.float32)

    # Low-frequency L shift (preserves ImageGen crisp high-frequency L detail)
    sig = 4.5
    dL = cv2.GaussianBlur(lab_s[..., 0] - lab_m1[..., 0], (0, 0), sig)
    out_L = np.clip(lab_m4[..., 0] + dL * m4[..., 0], 0, 255)

    # For chroma (a, b): in changed regions, directly adopt sheet1's exact chroma (sepia/greyscale
    # for unvisited vignettes, vivid colour for visited, red/black for paths) blended with a touch
    # of master4's local chroma detail scaled by how saturated sheet1 actually is!
    sat_s = np.hypot(lab_s[..., 1] - 128.0, lab_s[..., 2] - 128.0)
    sat_m = np.hypot(lab_m1[..., 1] - 128.0, lab_m1[..., 2] - 128.0)
    # Ratio in [0, 1]: near 0 when sheet1 is monochrome/sepia vs colourful master
    chroma_keep = np.clip(sat_s / (sat_m + 12.0), 0.0, 1.0)
    # High-frequency chroma detail of master4
    hi_a = lab_m4[..., 1] - cv2.GaussianBlur(lab_m4[..., 1], (0, 0), sig)
    hi_b = lab_m4[..., 2] - cv2.GaussianBlur(lab_m4[..., 2], (0, 0), sig)
    target_a = cv2.GaussianBlur(lab_s[..., 1], (0, 0), 3.0) + hi_a * chroma_keep
    target_b = cv2.GaussianBlur(lab_s[..., 2], (0, 0), 3.0) + hi_b * chroma_keep

    out_a = np.clip(lab_m4[..., 1] * (1.0 - m4[..., 0]) + target_a * m4[..., 0], 0, 255)
    out_b = np.clip(lab_m4[..., 2] * (1.0 - m4[..., 0]) + target_b * m4[..., 0], 0, 255)

    out_lab = np.stack([out_L, out_a, out_b], axis=-1).astype(np.uint8)
    out_rgb = cv2.cvtColor(out_lab, cv2.COLOR_LAB2RGB).astype(np.float32)
    return master4_rgb * (1.0 - m4) + out_rgb * m4


def remake_destination_overlay(ov1_rgba, master4_labeled_rgb, x0, y0):
    """Remake a 128x128 -> 512x512 glowing destination highlight overlay directly from
    our new 4x ImageGen full-colour labeled map, with a luminous fiery crimson-gold aura.
    """
    S = 4
    h1, w1 = ov1_rgba.shape[:2]
    H, W = h1 * S, w1 * S

    # Crop exact matching 512x512 region from the new 4x ImageGen full-colour labeled map
    crop = master4_labeled_rgb[y0 * S:y0 * S + H, x0 * S:x0 * S + W].astype(np.float32)

    # Extract smooth feathered 4x cut-out alpha from the original overlay
    a1 = ov1_rgba[..., 3].astype(np.float32) / 255.0
    a4 = cv2.resize(a1, (W, H), interpolation=cv2.INTER_CUBIC)
    a4 = np.clip(a4, 0.0, 1.0)
    # Gently feather outer boundary (2px blur) so edges dissolve seamlessly into the map
    a4_soft = cv2.GaussianBlur(a4, (0, 0), 2.0) * np.clip(a4 * 2.5, 0.0, 1.0)

    # Detect where the original overlay painted its glowing crimson aura around the vignette
    ov_rgb = ov1_rgba[..., :3].astype(np.float32)
    # Redness excess where original glow lives: high R, low G & B, inside alpha
    redness1 = np.clip((ov_rgb[..., 0] - np.maximum(ov_rgb[..., 1], ov_rgb[..., 2]) * 1.15 - 35.0) / 140.0, 0.0, 1.0)
    redness1 *= (a1 > 0.35).astype(np.float32)
    # Smoothly upsample and blur into a lush, silky fiery halo at 4x (zero pixel stair-stepping!)
    glow_core = cv2.resize(redness1, (W, H), interpolation=cv2.INTER_CUBIC)
    glow_core = np.clip(glow_core, 0.0, 1.0)
    glow_wide = cv2.GaussianBlur(glow_core, (0, 0), 10.0)
    glow_tight = cv2.GaussianBlur(glow_core, (0, 0), 3.5)

    # Combine into a rich fiery crimson + warm amber-gold pulsing aura:
    # - Outer soft halo: deep glowing crimson-red (225, 24, 10)
    # - Inner intense core: blazing scarlet-orange-gold (255, 78, 18)
    crimson = np.array([225.0, 22.0, 10.0], np.float32)
    ember = np.array([255.0, 92.0, 20.0], np.float32)

    # Slightly boost contrast & warmth of the vignette interior so it pops when pulsing
    interior = np.clip(1.0 - glow_tight * 1.15, 0.0, 1.0)
    lit_crop = np.clip(crop * 1.06 + np.array([8.0, 4.0, 0.0], np.float32), 0, 255)

    # Blend fiery glow smoothly over the parchment around the vignette (screen-like + alpha blend
    # so dark parchment glows richly red/gold without washing out the crisp vignette art!)
    g_w = np.clip(glow_wide * 0.92, 0.0, 0.88)[..., None]
    g_t = np.clip(glow_tight * 0.85, 0.0, 0.82)[..., None]

    out_rgb = lit_crop * (1.0 - g_w * 0.72) + crimson * (g_w * 0.88)
    out_rgb = out_rgb + ember * (g_t * 0.38)
    # Add subtle warm rim luminescence right where the glow meets the vignette
    rim = np.clip((glow_wide - glow_tight * 0.55) * 1.4, 0.0, 0.5)[..., None]
    out_rgb = out_rgb + np.array([255.0, 140.0, 40.0], np.float32) * (rim * 0.25)

    out_u8 = np.clip(np.round(out_rgb), 0, 255).astype(np.uint8)
    a_u8 = np.clip(np.round(a4_soft * 255.0), 0, 255).astype(np.uint8)
    return np.dstack([out_u8, a_u8])


def _crimson_mask(rgb1):
    """True on crimson-red trail ink, False on warm orange/amber parchment."""
    return (rgb1[..., 0] - np.maximum(rgb1[..., 1], rgb1[..., 2]) * 2.2) > 30.0


def find_trail_loc(t1, own_sh1, realm_sheets):
    """Locate a parchment-bearing trail piece on the 512x384 map sheet.

    1. Match all opaque pixels (including the red dash) against later progression sheets
       where that dash actually changed from dark (on own_sh1) to red.
    2. Match non-dash opaque parchment against own_sh1, requiring a dark non-red dash
       underneath the red dash pixels (handles final-boss levels with no later sheet).
    """
    a1 = t1[..., 3] > 200
    rgb1 = t1[..., :3].astype(np.float32)
    red_dash = a1 & _crimson_mask(rgb1)
    m = (a1 & (~red_dash)).astype(np.uint8)
    a1_u8 = a1.astype(np.uint8)
    h, w = t1.shape[:2]
    n_a1 = int(a1.sum())
    if n_a1 == 0:
        return None

    best_full = (1e9, None)
    for _, sh1 in realm_sheets:
        res = cv2.matchTemplate(sh1[..., :3], t1[..., :3], cv2.TM_SQDIFF, mask=a1_u8)
        err_map = np.sqrt(np.maximum(res, 0.0) / (n_a1 * 3.0))
        if own_sh1 is not None and red_dash.sum() >= 4:
            r_diff = np.maximum(0.0, sh1[..., 0].astype(np.float32) - own_sh1[..., 0].astype(np.float32))
            k_red = red_dash.astype(np.float32) / red_dash.sum()
            mean_rdiff = cv2.filter2D(r_diff, cv2.CV_32F, k_red, anchor=(0, 0), borderType=cv2.BORDER_CONSTANT)[:384 - h + 1, :512 - w + 1]
            pen = np.where(mean_rdiff < 40.0, 100.0, 0.0)
            mn, _, loc, _ = cv2.minMaxLoc(err_map + pen)
            err = float(err_map[loc[1], loc[0]]) if mn < 100.0 else 1e9
        else:
            mn, _, loc, _ = cv2.minMaxLoc(err_map)
            err = float(mn)
        if err < best_full[0]:
            best_full = (err, loc)

    best_own = (1e9, None)
    if own_sh1 is not None and m.sum() >= 12:
        res = cv2.matchTemplate(own_sh1[..., :3], t1[..., :3], cv2.TM_SQDIFF, mask=m)
        err_map = np.sqrt(np.maximum(res, 0.0) / (m.sum() * 3.0))
        if red_dash.sum() >= 4:
            lum_own = (own_sh1[..., 0] * 0.299 + own_sh1[..., 1] * 0.587 + own_sh1[..., 2] * 0.114).astype(np.float32)
            k_red = red_dash.astype(np.float32) / red_dash.sum()
            k_bg = m.astype(np.float32) / m.sum()
            lum_red = cv2.filter2D(lum_own, cv2.CV_32F, k_red, anchor=(0, 0), borderType=cv2.BORDER_CONSTANT)[:384 - h + 1, :512 - w + 1]
            lum_bg = cv2.filter2D(lum_own, cv2.CV_32F, k_bg, anchor=(0, 0), borderType=cv2.BORDER_CONSTANT)[:384 - h + 1, :512 - w + 1]
            own_is_red = _crimson_mask(own_sh1[..., :3].astype(np.float32)).astype(np.float32)
            red_frac = cv2.filter2D(own_is_red, cv2.CV_32F, k_red, anchor=(0, 0), borderType=cv2.BORDER_CONSTANT)[:384 - h + 1, :512 - w + 1]
            penalty = np.maximum(0.0, lum_red - (lum_bg - 25.0)) * 1.5 + np.where(red_frac > 0.3, 100.0, 0.0)
            mn, _, loc, _ = cv2.minMaxLoc(err_map + penalty)
            best_own = (float(err_map[loc[1], loc[0]]), loc)
        else:
            mn, _, loc, _ = cv2.minMaxLoc(err_map)
            best_own = (float(mn), loc)

    if best_full[0] < 16.0:
        return best_full[1]
    if best_own[0] < 20.0:
        return best_own[1]
    return None


def remake_trail_piece(src1_rgba, bg4_rgb=None, loc=None):
    """Remake a <=32px animated red trail dash at 4x.
    If matched to its level's 4x HD map sheet (bg4_rgb and loc != None), uses that exact
    sheet's parchment underneath (zero border seam) with a crisp 4x crimson-ink brush
    stroke on top, preserving alpha for semi-opaque cut-outs. Otherwise smooths the
    pure cut-out red dash cleanly at 4x.
    """
    S = 4
    h1, w1 = src1_rgba.shape[:2]
    H, W = h1 * S, w1 * S
    rgb1 = src1_rgba[..., :3].astype(np.float32)
    a1 = src1_rgba[..., 3].astype(np.float32) / 255.0
    is_opaque = (a1 > 0.8).mean() > 0.9

    # Detect only true crimson-red dash pixels (never warm orange/amber parchment!)
    red1 = np.clip((rgb1[..., 0] - np.maximum(rgb1[..., 1], rgb1[..., 2]) * 2.2 - 30.0) / 85.0, 0.0, 1.0)
    red1 *= a1
    red4 = cv2.resize(red1, (W, H), interpolation=cv2.INTER_CUBIC)
    red4 = np.clip((red4 - 0.12) / 0.55, 0.0, 1.0)
    red4 = cv2.GaussianBlur(red4, (0, 0), 1.0)

    # Rich painted crimson ink colour (matches the red trail dashes on the map)
    dash_col = np.array([158.0, 18.0, 12.0], np.float32)

    if bg4_rgb is not None and loc is not None:
        x0, y0 = loc
        bg = bg4_rgb[y0 * S:y0 * S + H, x0 * S:x0 * S + W].astype(np.float32)
        # Soft dark ink shadow + crimson dash over the level's exact 4x HD parchment
        shadow = cv2.GaussianBlur(red4, (0, 0), 2.5) * 0.35
        out = bg * (1.0 - shadow[..., None])
        out = out * (1.0 - red4[..., None]) + dash_col * red4[..., None]
        if is_opaque:
            a_u8 = np.full((H, W), 255, np.uint8)
        else:
            a4 = cv2.resize(a1, (W, H), interpolation=cv2.INTER_CUBIC)
            a4 = np.clip((a4 - 0.15) / 0.65, 0.0, 1.0)
            a_u8 = np.clip(np.round(a4 * 255.0), 0, 255).astype(np.uint8)
        return np.dstack([np.clip(np.round(out), 0, 255).astype(np.uint8), a_u8])
    else:
        # Pure cut-out red dash sprite: crisp smooth 4x crimson brush stroke
        a4 = cv2.resize(a1, (W, H), interpolation=cv2.INTER_CUBIC)
        a4 = np.clip((a4 - 0.15) / 0.65, 0.0, 1.0)
        # Keep rich crimson with slight dark ink edge shading
        up_rgb = cv2.resize(rgb1, (W, H), interpolation=cv2.INTER_CUBIC)
        out = up_rgb * 0.45 + dash_col * 0.55
        return np.dstack([np.clip(np.round(out), 0, 255).astype(np.uint8), np.clip(np.round(a4 * 255.0), 0, 255).astype(np.uint8)])


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--out', default=str(ROOT / 'build/hud_polish/maps_imagegen'))
    ap.add_argument('--install', action='store_true', help='Copy finished map tiles & FX into hd_hud/')
    args = ap.parse_args()

    out_dir = Path(args.out)
    prev_dir = out_dir / 'labeled_previews'
    fx_dir = out_dir / 'fx_previews'
    out_dir.mkdir(parents=True, exist_ok=True)
    prev_dir.mkdir(parents=True, exist_ok=True)
    fx_dir.mkdir(parents=True, exist_ok=True)

    import hd_hud_pack, hd_hud_maps

    with open(ROOT / 'build/hdtex_full/catalog.json') as f:
        cat = json.load(f)
    items = cat['textures'] if isinstance(cat, dict) and 'textures' in cat else cat
    rows = {it['key']: it for it in items}
    src_of = lambda k: np.asarray(Image.open(ORIG / f'{k}.png').convert('RGBA'))

    layouts = hd_hud_pack.map_layouts(rows, src_of)
    sheet_keys = {k for lay in layouts for k, _, _ in lay}
    by_realm = collections.defaultdict(list)
    for lay in layouts:
        r_ch = hd_hud_maps.realm_of(rows[lay[0][0]]['dirs'])
        if r_ch:
            by_realm[r_ch].append(lay)

    written_keys = set()
    max_seam_step = 0.0
    ov_count, trail_count = 0, 0
    ov_samples = []  # (label, orig_1x, new_4x) for visual inspection

    for r_ch, img_path in sorted(IMAGEGEN_MASTERS.items()):
        if not img_path.exists():
            print(f'SKIP Realm {r_ch}: missing {img_path}')
            continue
        sheets = by_realm[r_ch]
        assembled = [(lay, assemble_sheet(lay, src_of)) for lay in sheets]
        master_idx = max(range(len(assembled)), key=lambda i: saturation_score(assembled[i][1][..., :3]))
        _, master1 = assembled[master_idx]

        # Build union of ALL label ink masks across this realm's sheets so zero text ghosts survive
        union_lbl_mask = np.zeros((384, 512), bool)
        all_plans = []
        for _, sh1 in assembled:
            pl = hd_hud_maps.plan(sh1, r_ch)
            all_plans.append(pl)
            for *_, lm in pl:
                union_lbl_mask |= lm

        master_labels = all_plans[master_idx]
        master1_clean = remove_union_labels(master1, union_lbl_mask)

        # Load ImageGen painting and resize to exact 2048x1536
        im = Image.open(img_path).convert('RGB')
        if im.size != (2048, 1536):
            im = im.resize((2048, 1536), Image.LANCZOS)
        master4 = np.asarray(im, np.uint8).copy()
        if r_ch == 'K':
            master4 = clean_sky_compass_letters(master4)

        m1_up = cv2.resize(master1_clean, (2048, 1536), interpolation=cv2.INTER_LINEAR)
        dark_strip = (cv2.GaussianBlur(m1_up.max(-1).astype(np.float32), (0, 0), 3.0) < 8.0)
        master4[dark_strip] = m1_up[dark_strip]
        master4_f = master4.astype(np.float32)

        master_rgba = np.dstack([master4, np.full((1536, 2048), 255, np.uint8)])
        master_labeled = hd_hud_maps.draw(master_rgba, master_labels, scale=4)
        master_labeled_rgb = master_labeled[..., :3]
        Image.fromarray(master_labeled_rgb).resize((1280, 960), Image.LANCZOS).save(
            prev_dir / f'realm_{r_ch}_final.jpg', quality=92
        )

        # 1. Derive all progression sheets for this realm (unvisited sepia/greyscale vs visited full colour)
        dir_to_s4 = {}
        dir_to_sh1 = {}
        for (lay, sheet1), s_labels in zip(assembled, all_plans):
            s1_clean = remove_union_labels(sheet1, union_lbl_mask)
            s4_rgb = transfer_progression(master4_f, master1_clean, s1_clean)
            s4_rgba = np.dstack([np.clip(np.round(s4_rgb), 0, 255).astype(np.uint8), np.full((1536, 2048), 255, np.uint8)])
            s4_final = hd_hud_maps.draw(s4_rgba, s_labels, scale=4)

            common_dirs = set(rows[lay[0][0]]['dirs'])
            for k, _, _ in lay[1:]:
                common_dirs &= set(rows[k]['dirs'])
            for d in common_dirs:
                dir_to_s4[d] = s4_final[..., :3]
                dir_to_sh1[d] = sheet1

            v_step = float(np.abs(s4_final[:, 1023, :3].astype(np.float32) - s4_final[:, 1024, :3].astype(np.float32)).mean())
            h_step = float(np.abs(s4_final[1023, :, :3].astype(np.float32) - s4_final[1024, :, :3].astype(np.float32)).mean())
            max_seam_step = max(max_seam_step, v_step, h_step)

            for k, x, y in lay:
                tw, th = rows[k]['width'] * 4, rows[k]['height'] * 4
                tile = s4_final[y * 4:y * 4 + th, x * 4:x * 4 + tw]
                Image.fromarray(tile).save(out_dir / f'{k}.png', optimize=True)
                written_keys.add(k)

        # 2. Remake all 128x128 glowing destination highlight overlays for this realm!
        realm_ov = [r for r in items if any(d.startswith(f'/maps/level{r_ch}') for d in r['dirs'])
                    and r['key'] not in sheet_keys and (r['width'], r['height']) == (128, 128)]
        for r in realm_ov:
            ov1 = src_of(r['key'])
            ov_rgb = ov1[..., :3].astype(np.float32)
            a = (ov1[..., 3] > 200)
            red_halo = (ov_rgb[..., 0] > 150) & (ov_rgb[..., 1] < 65) & (ov_rgb[..., 2] < 45)
            m = (a & ~red_halo).astype(np.uint8)
            best = (-1.0, 0, 0)
            for _, sh1 in assembled:
                res = cv2.matchTemplate(sh1[..., :3], ov1[..., :3], cv2.TM_CCOEFF_NORMED, mask=m)
                _, mx, _, loc = cv2.minMaxLoc(res)
                if mx > best[0]:
                    best = (mx, loc[0], loc[1])
            if best[0] >= 0.65:
                ov4 = remake_destination_overlay(ov1, master_labeled_rgb, best[1], best[2])
                Image.fromarray(ov4).save(out_dir / f'{r["key"]}.png', optimize=True)
                written_keys.add(r['key'])
                ov_count += 1
                if len(ov_samples) < 12 and (r_ch in ('A', 'B', 'C', 'F', 'K')):
                    ov_samples.append((f'{r["dirs"][0].replace("/maps/","")}', ov1, ov4))

        # 3. Remake animated red trail dash pieces (<=32px) for this realm!
        realm_tr = [r for r in items if any(d.startswith(f'/maps/level{r_ch}') for d in r['dirs'])
                    and r['key'] not in sheet_keys and max(r['width'], r['height']) <= 32]
        for r in realm_tr:
            t1 = src_of(r['key'])
            a1 = (t1[..., 3] > 200)
            is_op = a1.mean() > 0.9
            rgb1 = t1[..., :3].astype(np.float32)
            non_red_opq = a1 & (~_crimson_mask(rgb1))
            has_parchment = is_op or (a1.sum() > 0 and non_red_opq.sum() >= 16 and (non_red_opq.sum() / a1.sum()) > 0.25)
            loc_match = None
            bg4 = None
            if has_parchment:
                d0 = next((d for d in r['dirs'] if d.startswith(f'/maps/level{r_ch}')), None)
                own_sh1 = dir_to_sh1.get(d0)
                loc_match = find_trail_loc(t1, own_sh1, assembled)
                if loc_match is not None:
                    bg4 = dir_to_s4.get(d0, master_labeled_rgb)
            t4 = remake_trail_piece(t1, bg4, loc_match)
            Image.fromarray(t4).save(out_dir / f'{r["key"]}.png', optimize=True)
            written_keys.add(r['key'])
            trail_count += 1

        print(f'Realm {r_ch}: {len(sheets)} sheets + {len(realm_ov)} overlays + {len(realm_tr)} trail pieces done')

    # Save before/after showcase of the remade glowing destination highlight overlays!
    if ov_samples:
        cols = 4
        n_rows = (len(ov_samples) + cols - 1) // cols
        scan = Image.new('RGB', (cols * 392, n_rows * 212), (18, 14, 18))
        sdr = ImageDraw.Draw(scan)
        for i, (lbl, o1, o4) in enumerate(ov_samples):
            c, rw = i % cols, i // cols
            x, y = c * 392 + 6, rw * 212 + 18
            # Composite both on warm dark parchment backdrop so the glow is easy to see
            bg = np.full((184, 184, 3), [75, 42, 18], np.float32)
            i1 = np.asarray(Image.fromarray(o1).resize((184, 184), Image.LANCZOS), np.float32)
            i4 = np.asarray(Image.fromarray(o4).resize((184, 184), Image.LANCZOS), np.float32)
            a1 = i1[..., 3:4] / 255.0
            a4 = i4[..., 3:4] / 255.0
            c1 = (i1[..., :3] * a1 + bg * (1 - a1)).clip(0, 255).astype(np.uint8)
            c4 = (i4[..., :3] * a4 + bg * (1 - a4)).clip(0, 255).astype(np.uint8)
            scan.paste(Image.fromarray(c1), (x, y))
            scan.paste(Image.fromarray(c4), (x + 190, y))
            sdr.text((x + 2, y - 15), f'{lbl}: old vs new HD glow', fill=(255, 220, 140))
        scan.save(fx_dir / 'destination_highlights_compare.jpg', quality=92)

    print(f'Total written: {len(written_keys)} keys (sheets + {ov_count} destination highlights + {trail_count} trail pieces; max seam step: {max_seam_step:.2f} luma)')

    if args.install:
        hd_hud = ROOT / 'hd_hud'
        for k in sorted(written_keys):
            shutil.copy2(out_dir / f'{k}.png', hd_hud / f'{k}.png')
        print(f'Installed {len(written_keys)} map textures into {hd_hud}')


if __name__ == '__main__':
    main()
