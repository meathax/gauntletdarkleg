"""Composite dark gothic fantasy HD location vignettes into all 11 Gauntlet: Dark Legacy realm maps.

For every realm (A-K):
  1. Takes the current 4x map_overrides master sheet (preserving its approved custom realm heading,
     parchment scroll, dark navy frame, compass rose, background watermark, and dashed trails).
  2. Cleanly erases ONLY the old location vignettes and their smudged edges (strictly protecting
     headings, scroll borders, compass roses, and trails) using multi-scale inpainting + matched
     parchment grain synthesis.
  3. Extracts zero-halo RGBA mattes from all 48 dark gothic isometric location vignettes (generated
     on uniform flat #DFCCA8 parchment), grounds them with soft warm burnt-umber ambient shadows
     onto the scroll, and redraws crisp MedievalSharp place-name labels cleanly on top.
  4. Generates every progression sheet per realm in authentic play order: visited/active stages in
     vivid dark gothic full colour, unvisited future stages in rich antique sepia-ink wash, and
     traveled vs untraveled dashed trails matching each original 1x progression sheet.
  5. Generates all 42 512x512 RGBA destination highlight overlays (exact original alpha silhouette
     + smooth 4x fiery crimson-amber pulsing aura around the crisp new dark gothic art).

Usage:
  python tools/textures/hd_hud_maps_gothic.py --preview-only
  python tools/textures/hd_hud_maps_gothic.py --install
"""
import argparse, collections, json, pathlib, shutil, sys
import numpy as np
import cv2
from PIL import Image, ImageDraw, ImageFont

ROOT = pathlib.Path(__file__).resolve().parents[2]
sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
import hd_hud_pack, hd_hud_maps, hd_hud_maps_imagegen as M

ORIG_DIR = ROOT / "build/hdtex_full/originals"
OV_DIR = ROOT / "assets/hud_custom/map_overrides"
VIG_ARCHIVE = ROOT / "build/hud_polish/gothic_map_vignettes"
BASE_ARCHIVE = ROOT / "build/hud_polish/gothic_map_bases"
BRAIN_SRC = pathlib.Path(r"C:\Users\meath\.gemini\antigravity\brain\6a644e82-e69e-40d4-b05d-5b0a516e3555")

# Official Gauntlet: Dark Legacy level names, map labels, and source vignette filenames
VIGNETTES = {
    # Realm A - Castle Stronghold
    "A1": ("Castle Courtyard", "Courtyard", "castle_courtyard_vignette_v2_1796519510881.jpg"),
    "A2": ("Castle Barracks", "Dungeon", "castle_barracks_vignette_1796520764562.jpg"),
    "A3": ("Tower Armory", "Armory", "tower_armory_vignette_1796519492849.jpg"),
    "A4": ("Castle Treasury", "Treasury", "castle_treasury_vignette_v2_1796525103463.jpg"),
    "A5": ("Chimera's Keep", "Chimera", "chimeras_keep_boss_vignette_final_1796525126652.jpg"),
    "A6": ("Dungeons of Torment", "Dungeon", "dungeons_of_torment_vignette_v3_1796525127452.jpg"),
    # Realm B - Mountain Kingdom
    "B1": ("Valley of Fire", "Valley", "valley_of_fire_vignette_v2_1796519463245.jpg"),
    "B2": ("Dagger Peak", "Peak", "dagger_peak_vignette_v2_1796519468830.jpg"),
    "B3": ("Cliffs of Desolation", "Cliff", "cliffs_of_desolation_vignette_1796519447331.jpg"),
    "B4": ("Lost Cave", "Cave", "lost_cave_vignette_1796519444292.jpg"),
    "B5": ("Volcanic Cavern", "Cavern", "volcanic_cavern_map_vignette_1796519443942.jpg"),
    "B6": ("Dragon's Lair", "Dragon", "dragons_lair_vignette_1796519459547.jpg"),
    # Realm C - Desert Lands
    "C1": ("City Ruins", "Ruins", "city_ruins_vignette_final_1796519887357.jpg"),
    "C2": ("Temple of the Magi", "Temple", "temple_of_the_magi_vignette_1796519851060.jpg"),
    "C3": ("Mystic Pyramid", "Pyramid", "mystic_pyramid_vignette_v2_1796525101109.jpg"),
    "C4": ("Tombs of the Undead", "Tomb", "tombs_of_the_undead_vignette_1796519852196.jpg"),
    "C5": ("The Genie's Sanctum", "Genie", "genies_sanctum_vignette_1796519853942.jpg"),
    # Realm D - Forest Realm
    "D1": ("Acid Swamps", "Swamp", "acid_swamps_vignette_v2_1796519969292.jpg"),
    "D2": ("Twisted Roots of Evil", "Roots", "twisted_roots_of_evil_vignette_v2_1796525113599.jpg"),
    "D3": ("Ancient Tree", "Tree", "ancient_tree_vignette_1796519929631.jpg"),
    "D4": ("Gnarled Branches", "Branches", "gnarled_branches_vignette_v2_1796525108680.jpg"),
    "D5": ("Web of the Queen Spider", "Spider Queen", "web_of_the_queen_spider_vignette_final_1796519991498.jpg"),
    # Realm E - Desecrated Temple
    "E1": ("Desecrated Temple", "Temple", "desecrated_temple_vignette_1796519858256.jpg"),
    "E2": ("Altar of Skorne", "Altar", "altar_of_skorne_vignette_v2_1796520000167.jpg"),
    # Realm F - The Underworld
    "F1": ("Gates of the Underworld", "Gates", "gates_of_the_underworld_vignette_v2_1796520199096.jpg"),
    "F2": ("Throne of Skorne", "Throne", "throne_of_skorne_vignette_1796520174027.jpg"),
    # Realm G - Forsaken Province
    "G1": ("Poisoned Fields", "Fields", "poisoned_fields_vignette_1796520175207.jpg"),
    "G2": ("Ghost Town", "Town", "ghost_town_vignette_final_1796520219458.jpg"),
    "G3": ("Haunted Cemetery", "Cemetery", "haunted_cemetery_vignette_1796520177504.jpg"),
    "G4": ("Mausoleum", "Mausoleum", "mausoleum_levelg4_vignette_v3_1796520219005.jpg"),
    "G5": ("Lich's Crypt", "Lich", "lichs_crypt_vignette_v3_1796520298347.jpg"),
    # Realm H - The Battlefields
    "H1": ("Battle Trenches", "Trenches", "battle_trenches_vignette_1796520255728.jpg"),
    "H2": ("Fortified Towers", "Towers", "fortified_towers_vignette_1796520255442.jpg"),
    "H3": ("Infernal Fortress", "Fortress", "infernal_fortress_vignette_1796520259175.jpg"),
    "H4": ("Garm's Citadel", "Garm's Citadel", "garms_citadel_vignette_1796520256588.jpg"),
    # Realm I - Ice Domain
    "I1": ("Arctic Docks", "Docks", "arctic_docks_vignette_1796520498461.jpg"),
    "I2": ("Frozen Camp", "Camp", "frozen_camp_vignette_1796520500659.jpg"),
    "I3": ("Crystal Mine", "Mine", "crystal_mine_vignette_final_1796520547328.jpg"),
    "I4": ("Erupting Fissure", "Fissure", "erupting_fissure_vignette_v2_1796520529182.jpg"),
    "I5": ("Yeti's Cavern", "Yeti's Cavern", "yetis_cavern_vignette_v2_1796520522175.jpg"),
    # Realm J - Dream World
    "J1": ("Carnival of the Lost", "Carnival", "carnival_of_the_lost_vignette_clean_1796520525416.jpg"),
    "J3": ("Haunted House", "House", "haunted_house_vignette_1796520587244.jpg"),
    "J4": ("Maze of Illusion", "Illusion", "maze_of_illusion_vignette_1796520589016.jpg"),
    "J5": ("Wraith's Haunt", "Wraith", "wraiths_haunt_map_vignette_final_1796520804212.jpg"),
    # Realm K - Sky Dominion
    "K2": ("Toxic Spire", "Spire", "toxic_spire_vignette_1796520589609.jpg"),
    "K3": ("Cloud Docks", "Docks", "cloud_docks_vignette_v2_1796520606297.jpg"),
    "K4": ("Sky Shipyards", "Shipyard", "sky_shipyards_vignette_1796520595223.jpg"),
    "K5": ("Vat of the Plague Fiend", "Plague Fiend", "vat_of_the_plague_fiend_vignette_1796520586516.jpg"),
}

# Authentic play progression order for every realm (matches original 1x progression sheets)
PLAY_ORDER = {
    "A": ["A1", "A6", "A3", "A4", "A5"],
    "B": ["B1", "B2", "B3", "B4", "B5", "B6"],
    "C": ["C1", "C2", "C3", "C4", "C5"],
    "D": ["D1", "D2", "D3", "D4", "D5"],
    "E": ["E1", "E2"],
    "F": ["F1", "F2"],
    "G": ["G1", "G2", "G3", "G4", "G5"],
    "H": ["H1", "H2", "H3", "H4"],
    "I": ["I1", "I2", "I3", "I4", "I5"],
    "J": ["J1", "J3", "J4", "J5"],
    "K": ["K2", "K3", "K4", "K5"],
}

# 1x (512x384) target placement boxes for each vignette (derived directly from overlay_boxes + original maps)
# Format: code -> (x0, y0, x1, y1)
VIGNETTE_BOXES = {
    # Realm A - Castle
    "A1": (36, 128, 152, 222),
    "A2": (92, 198, 206, 294),
    "A3": (198, 174, 304, 262),
    "A4": (308, 122, 412, 200),
    "A5": (344, 18, 468, 116),
    "A6": (94, 198, 208, 290),
    # Realm B - Mountain
    "B1": (122, 188, 236, 282),
    "B2": (28, 126, 136, 210),
    "B3": (126, 86, 228, 168),
    "B4": (230, 182, 340, 266),
    "B5": (268, 94, 376, 182),
    "B6": (344, 24, 472, 132),
    # Realm C - Desert
    "C1": (150, 206, 268, 292),
    "C2": (34, 184, 144, 272),
    "C3": (184, 74, 274, 150),
    "C4": (236, 152, 336, 238),
    "C5": (348, 142, 466, 264),
    # Realm D - Forest
    "D1": (84, 194, 202, 288),
    "D2": (308, 192, 418, 284),
    "D3": (186, 158, 294, 250),
    "D4": (96, 88, 200, 174),
    "D5": (318, 20, 444, 130),
    # Realm E - Temple
    "E1": (36, 138, 176, 264),
    "E2": (298, 86, 448, 210),
    # Realm F - Underworld
    "F1": (292, 34, 468, 148),
    "F2": (264, 148, 464, 270),
    # Realm G - Province
    "G1": (44, 164, 154, 270),
    "G2": (72, 83, 184, 175),
    "G3": (194, 114, 304, 214),
    "G4": (312, 38, 414, 142),
    "G5": (338, 134, 466, 258),
    # Realm H - Battlefield
    "H1": (48, 158, 170, 260),
    "H2": (152, 68, 276, 172),
    "H3": (228, 166, 358, 270),
    "H4": (348, 34, 462, 182),
    # Realm I - Ice Domain
    "I1": (50, 74, 154, 174),
    "I2": (96, 174, 210, 274),
    "I3": (194, 88, 296, 188),
    "I4": (330, 50, 442, 152),
    "I5": (304, 160, 430, 272),
    # Realm J - Dream World
    "J1": (30, 44, 162, 152),
    "J3": (70, 168, 204, 268),
    "J4": (192, 78, 322, 182),
    "J5": (328, 128, 464, 258),
    # Realm K - Sky Dominion
    "K2": (48, 120, 154, 246),
    "K3": (136, 72, 256, 168),
    "K4": (298, 28, 432, 136),
    "K5": (292, 150, 434, 252),
}

# Protected 1x boxes for the custom illustrated realm headings (never erased or painted over)
HEADING_PROTECT = {
    "A": (152, 14, 326, 78),
    "B": (68, 14, 294, 96),
    "C": (148, 14, 342, 74),
    "D": (128, 14, 342, 84),
    "E": (148, 14, 338, 84),
    "F": (24, 184, 258, 252),
    "G": (166, 14, 336, 78),
    "H": (166, 14, 338, 82),
    "I": (164, 14, 332, 86),
    "J": (180, 14, 334, 80),
    "K": (196, 14, 314, 80),
}

# Place-name labels only (with Altar & Cemetery spellings fixed); realm headings are kept from cur_overrides
PLACE_LABELS = {
    "A": [("Courtyard", 70, 108, 166, 130), ("Chimera", 322, 102, 416, 124),
          ("Armory", 216, 152, 290, 172), ("Treasury", 362, 198, 456, 218), ("Dungeon", 196, 252, 280, 272)],
    "B": [("Cliff", 142, 158, 192, 178), ("Dragon", 366, 118, 460, 142),
          ("Cavern", 354, 164, 416, 186), ("Peak", 64, 200, 112, 222), ("Cave", 328, 222, 372, 240),
          ("Valley", 216, 254, 274, 274)],
    "C": [("Pyramid", 126, 106, 206, 128), ("Tomb", 258, 134, 310, 152),
          ("Temple", 60, 182, 124, 204), ("Ruins", 176, 204, 226, 222), ("Genie", 378, 254, 446, 276)],
    "D": [("Branches", 188, 116, 276, 136), ("Tree", 262, 150, 306, 168),
          ("Spider", 328, 132, 410, 153), ("Queen", 348, 157, 420, 176), ("Swamp", 30, 218, 96, 238),
          ("Roots", 404, 254, 464, 274)],
    "E": [("Temple", 56, 120, 124, 140), ("Altar", 350, 208, 402, 230)],
    "F": [("Gates", 252, 44, 302, 60), ("Throne", 332, 266, 408, 286)],
    "G": [("Town", 96, 70, 150, 88), ("Mausoleum", 300, 134, 392, 152),
          ("Cemetery", 212, 204, 294, 224), ("Fields", 130, 252, 184, 270), ("Lich", 356, 256, 414, 280)],
    "H": [("Towers", 176, 164, 240, 184), ("Garm's Citadel", 344, 182, 464, 200),
          ("Trenches", 62, 256, 146, 276), ("Fortress", 262, 262, 342, 282)],
    "I": [("Fissure", 334, 142, 404, 162), ("Docks", 36, 174, 90, 194),
          ("Mine", 244, 192, 292, 210), ("Camp", 66, 256, 116, 276), ("Yeti's Cavern", 220, 258, 336, 278)],
    "J": [("Carnival", 58, 140, 134, 158), ("Illusion", 230, 176, 296, 194),
          ("House", 100, 262, 154, 280), ("Wraith", 362, 256, 442, 280)],
    "K": [("Shipyard", 312, 132, 398, 152), ("Docks", 184, 162, 234, 180),
          ("Spire", 68, 240, 122, 258), ("Plague Fiend", 296, 256, 416, 278)],
}

# Fine-tuned scale boost overrides per location (default 1.06)
SCALE_OVERRIDE = {
    "C3": 0.98, "C4": 1.00,
    "D1": 0.88, "D2": 0.97, "D3": 0.97, "D4": 0.92, "D5": 0.97,
    "E1": 1.00, "E2": 0.99,
    "G1": 0.94, "G2": 0.90, "G3": 0.88, "G4": 0.94, "G5": 0.87,
    "I1": 0.98, "I2": 0.98, "I3": 0.98, "I4": 0.91, "I5": 0.95,
    "J1": 0.87, "J3": 0.97, "J4": 0.95, "J5": 1.03,
    "K2": 0.88, "K3": 0.91, "K4": 0.99, "K5": 1.02,
}


def ensure_vignette_archive():
    """Copy the 48 generated vignettes into build/hud_polish/gothic_map_vignettes/ for reproducibility."""
    VIG_ARCHIVE.mkdir(parents=True, exist_ok=True)
    for code, (_, _, fn) in VIGNETTES.items():
        dst = VIG_ARCHIVE / f"{code}.jpg"
        if not dst.exists():
            src = BRAIN_SRC / fn
            if not src.exists():
                raise FileNotFoundError(f"Missing vignette source for {code}: {src}")
            shutil.copy2(src, dst)


def extract_vignette_rgba(rgb_u8):
    """Extract clean, zero-halo RGBA matte from a flat uniform warm-parchment (#DFCCA8) backdrop."""
    h, w = rgb_u8.shape[:2]
    border = np.concatenate([
        rgb_u8[:12, :].reshape(-1, 3),
        rgb_u8[-12:, :].reshape(-1, 3),
        rgb_u8[:, :12].reshape(-1, 3),
        rgb_u8[:, -12:].reshape(-1, 3),
    ], axis=0)
    bg_rgb = np.median(border, axis=0).astype(np.float32)

    lab = cv2.cvtColor(rgb_u8.astype(np.float32) / 255.0, cv2.COLOR_RGB2LAB)
    bg_lab = cv2.cvtColor((bg_rgb[None, None, :] / 255.0), cv2.COLOR_RGB2LAB)[0, 0]
    dE = np.linalg.norm(lab - bg_lab[None, None, :], axis=-1)

    strict_bg = (dE < 5.5).astype(np.uint8)
    _, labels = cv2.connectedComponents(strict_bg, connectivity=4)
    edge_labels = (set(np.unique(labels[0, :])) | set(np.unique(labels[-1, :])) |
                   set(np.unique(labels[:, 0])) | set(np.unique(labels[:, -1])))
    edge_labels.discard(0)
    ext_strict = np.isin(labels, list(edge_labels))

    soft_cand = (dE < 24.0).astype(np.uint8)
    _, labels2 = cv2.connectedComponents(soft_cand, connectivity=8)
    soft_edge_labels = set(np.unique(labels2[ext_strict]))
    soft_edge_labels.discard(0)
    ext_soft = np.isin(labels2, list(soft_edge_labels))

    # Open large flat background gaps inside arches/pillars without affecting textured stone
    gx = cv2.Sobel(lab[..., 0], cv2.CV_32F, 1, 0, ksize=3)
    gy = cv2.Sobel(lab[..., 0], cv2.CV_32F, 0, 1, ksize=3)
    grad = np.hypot(gx, gy)
    flat_holes = (dE < 3.2) & (grad < 1.8)
    nh, lh, st, _ = cv2.connectedComponentsWithStats(flat_holes.astype(np.uint8), connectivity=4)
    big_holes = np.zeros((h, w), bool)
    for i in range(1, nh):
        if st[i, cv2.CC_STAT_AREA] >= 120:
            big_holes |= (lh == i)
    ext_soft |= cv2.dilate(big_holes.astype(np.uint8), np.ones((5, 5), np.uint8)).astype(bool)
    ext_strict |= big_holes

    alpha = np.ones((h, w), np.float32)
    alpha[ext_soft] = np.clip((dE[ext_soft] - 3.8) / 14.0, 0.0, 1.0)
    alpha[ext_strict] = 0.0
    alpha = cv2.GaussianBlur(alpha, (0, 0), 0.7)
    alpha[dE < 2.5] = 0.0

    rgb_f = rgb_u8.astype(np.float32)
    fringe = (alpha > 0.01) & (alpha < 0.98)
    if fringe.any():
        a_safe = np.maximum(alpha[fringe], 0.22)[..., None]
        decont = np.clip((rgb_f[fringe] - (1.0 - alpha[fringe, None]) * bg_rgb[None, :]) / a_safe, 0.0, 255.0)
        w_dc = np.clip((0.98 - alpha[fringe]) / 0.5, 0.0, 1.0)[..., None]
        rgb_f[fringe] = rgb_f[fringe] * (1.0 - w_dc) + decont * w_dc

    rgba = np.dstack([np.clip(np.round(rgb_f), 0, 255).astype(np.uint8),
                      np.clip(np.round(alpha * 255.0), 0, 255).astype(np.uint8)])
    ys, xs = np.nonzero(rgba[..., 3] > 8)
    y0, y1 = max(0, int(ys.min()) - 6), min(h, int(ys.max()) + 7)
    x0, x1 = max(0, int(xs.min()) - 6), min(w, int(xs.max()) + 7)
    return rgba[y0:y1, x0:x1]


def make_sepia_vignette(rgba_u8, parchment_rgb):
    """Create an authentic antique sepia-parchment ink wash version of a vignette for unvisited levels."""
    rgb = rgba_u8[..., :3].astype(np.float32)
    a = rgba_u8[..., 3:4]
    lum = (rgb[..., 0] * 0.299 + rgb[..., 1] * 0.587 + rgb[..., 2] * 0.114) / 255.0
    # Rich sepia engraving tone curve anchored to this realm's parchment colour
    dark_ink = np.array([26.0, 15.0, 8.0], np.float32)
    mid_sepia = parchment_rgb * 0.96
    hi_sepia = np.clip(parchment_rgb * 1.42 + np.array([24.0, 16.0, 8.0], np.float32), 0, 245)

    t = np.clip(lum, 0.0, 1.0)
    # Piecewise quadratic shadow -> mid -> highlight curve for crisp gothic ink contrast
    w_lo = np.clip(1.0 - t * 2.0, 0.0, 1.0)[..., None]
    w_hi = np.clip((t - 0.5) * 2.0, 0.0, 1.0)[..., None]
    w_mid = 1.0 - w_lo - w_hi
    sepia = dark_ink * w_lo + mid_sepia * w_mid + hi_sepia * w_hi

    # Keep a subtle 12% hint of original hue so unvisited landmarks stay richly legible
    out_rgb = sepia * 0.88 + rgb * 0.12
    # Slightly soften alpha at 88% so unvisited sketches feel recessed into the parchment
    out_a = np.clip(np.round(a.astype(np.float32) * 0.90), 0, 255).astype(np.uint8)
    return np.dstack([np.clip(np.round(out_rgb), 0, 255).astype(np.uint8), out_a])


def clean_parchment_base(cur_master4, orig_master1, r_ch, ov_masks_1x):
    """Erase old location vignettes & old place-name labels cleanly while protecting headings, scrolls, compass, trails."""
    H, W = cur_master4.shape[:2]  # 1536, 2048
    erase1 = np.zeros((384, 512), np.uint8)

    # 1. Union of every location's placement box (organic ellipse) + original 1x overlay alpha footprint
    for code in PLAY_ORDER[r_ch]:
        x0, y0, x1, y1 = VIGNETTE_BOXES[code]
        cx, cy = (x0 + x1) // 2, (y0 + y1) // 2
        rx, ry = int((x1 - x0) * 0.54), int((y1 - y0) * 0.54)
        cv2.ellipse(erase1, (cx, cy), (rx, ry), 0, 0, 360, 255, -1)
        if code in ov_masks_1x:
            erase1 |= ov_masks_1x[code]

    # 2. Also erase old place-name labels cleanly (including original pre-nudge boxes from hd_hud_maps.LABELS)
    for text, lx0, ly0, lx1, ly1 in PLACE_LABELS.get(r_ch, []):
        pad = 3
        erase1[max(0, ly0 - pad):min(384, ly1 + pad), max(0, lx0 - pad):min(512, lx1 + pad)] = 255
    for text, lx0, ly0, lx1, ly1 in hd_hud_maps.LABELS.get(r_ch, []):
        if text.upper() == text:
            continue
        pad = 4
        erase1[max(0, ly0 - pad):min(384, ly1 + pad), max(0, lx0 - pad):min(512, lx1 + pad)] = 255

    # 3. Strictly protect:
    #    - Scroll outer border / navy background (keep x in [24..486], y in [22..294])
    border_protect = np.zeros((384, 512), np.uint8)
    border_protect[:22, :] = 255
    border_protect[294:, :] = 255
    border_protect[:, :24] = 255
    border_protect[:, 486:] = 255
    erase1[border_protect > 0] = 0

    #    - Custom illustrated realm heading
    hx0, hy0, hx1, hy1 = HEADING_PROTECT[r_ch]
    erase1[hy0:hy1, hx0:hx1] = 0

    # 4. Upscale erase mask to half-res (1024x768) for clean fast inpainting, then refine at 4x with parchment grain
    cur_half = cv2.resize(cur_master4, (1024, 768), interpolation=cv2.INTER_AREA)
    er_half = cv2.resize(erase1, (1024, 768), interpolation=cv2.INTER_LINEAR)
    er_bin = (er_half > 90).astype(np.uint8) * 255
    er_bin = cv2.dilate(er_bin, cv2.getStructuringElement(cv2.MORPH_ELLIPSE, (9, 9)))

    # Re-apply heading + border protection at half-res
    er_bin[hy0*2:hy1*2, hx0*2:hx1*2] = 0
    er_bin[:44, :] = 0; er_bin[588:, :] = 0; er_bin[:, :48] = 0; er_bin[:, 972:] = 0

    # Multi-pass Telea inpainting on half-res for smooth organic parchment fill
    inp_half = cv2.inpaint(cur_half, er_bin, 15, cv2.INPAINT_TELEA)
    inp_half = cv2.GaussianBlur(inp_half, (0, 0), 1.8)
    inp_4 = cv2.resize(inp_half, (W, H), interpolation=cv2.INTER_CUBIC).astype(np.float32)

    # Synthesize subtle aged parchment high-frequency grain from clean surrounding parchment pixels
    er_4 = cv2.resize(er_bin.astype(np.float32) / 255.0, (W, H), interpolation=cv2.INTER_LINEAR)
    er_4 = cv2.GaussianBlur(er_4, (0, 0), 8.0)
    # Extract high-frequency parchment grain from non-erased interior scroll pixels
    hi = cur_master4.astype(np.float32) - cv2.GaussianBlur(cur_master4.astype(np.float32), (0, 0), 9.0)
    rng = np.random.default_rng(100 + ord(r_ch))
    noise = rng.normal(0.0, 1.0, (H // 2, W // 2, 1)).astype(np.float32)
    noise = cv2.GaussianBlur(noise, (0, 0), 1.4)
    noise = cv2.resize(noise, (W, H), interpolation=cv2.INTER_LINEAR)[..., None]
    # Estimate local grain std from clean scroll area
    clean_band = (er_4 < 0.05)
    clean_band[:180, :] = False; clean_band[1120:, :] = False; clean_band[:, :160] = False; clean_band[:, 1880:] = False
    grain_std = float(np.percentile(np.abs(hi[clean_band]), 65)) if clean_band.any() else 5.0
    grain_std = np.clip(grain_std, 2.5, 8.5)
    # Warm-tinted parchment texture
    inp_4 = np.clip(inp_4 + noise * grain_std * np.array([1.05, 0.92, 0.78], np.float32), 0, 255)

    m = np.clip(er_4, 0.0, 1.0)[..., None]
    base = cur_master4.astype(np.float32) * (1.0 - m) + inp_4 * m
    return np.clip(np.round(base), 0, 255).astype(np.uint8), er_4


def composite_vignette(canvas_f, vig_rgba, box_1x, scale_boost=1.08):
    """Composite a single RGBA gothic vignette onto the 4x (2048x1536) parchment sheet with warm ambient shadow."""
    H, W = canvas_f.shape[:2]
    x0, y0, x1, y1 = [v * 4 for v in box_1x]
    bw, bh = (x1 - x0) * scale_boost, (y1 - y0) * scale_boost
    cx, cy = (x0 + x1) * 0.5, (y0 + y1) * 0.5

    vh, vw = vig_rgba.shape[:2]
    s = min(bw / vw, bh / vh)
    nw, nh = max(8, int(round(vw * s))), max(8, int(round(vh * s)))
    # Resize premultiplied to prevent any edge bleed
    rgb = vig_rgba[..., :3].astype(np.float32)
    a = vig_rgba[..., 3:4].astype(np.float32) / 255.0
    premul = rgb * a
    premul_r = cv2.resize(premul, (nw, nh), interpolation=cv2.INTER_AREA)
    a_r = cv2.resize(a[..., 0], (nw, nh), interpolation=cv2.INTER_AREA)
    a_r = np.clip(a_r, 0.0, 1.0)
    rgb_r = np.where(a_r[..., None] > 1e-4, premul_r / np.maximum(a_r[..., None], 1e-4), 0.0)
    rgb_r = np.clip(rgb_r, 0.0, 255.0)

    # Target top-left on 2048x1536 canvas
    px = int(round(cx - nw * 0.5))
    py = int(round(cy - nh * 0.5))

    # Build full-canvas padded alpha for smooth ambient grounding shadow
    pad = 48
    sx0, sy0 = max(0, px - pad), max(0, py - pad)
    sx1, sy1 = min(W, px + nw + pad), min(H, py + nh + pad)
    local_a = np.zeros((sy1 - sy0, sx1 - sx0), np.float32)
    # Paste alpha into local patch
    ix0, iy0 = max(0, px), max(0, py)
    ix1, iy1 = min(W, px + nw), min(H, py + nh)
    if ix1 <= ix0 or iy1 <= iy0:
        return
    vx0, vy0 = ix0 - px, iy0 - py
    vx1, vy1 = vx0 + (ix1 - ix0), vy0 + (iy1 - iy0)
    local_a[iy0 - sy0:iy1 - sy0, ix0 - sx0:ix1 - sx0] = a_r[vy0:vy1, vx0:vx1]

    # Soft dark burnt-umber ambient shadow under the vignette (offset slightly down-right)
    sh = np.roll(local_a, shift=(10, 6), axis=(0, 1))
    sh = cv2.GaussianBlur(sh, (0, 0), 16.0)
    sh_tight = cv2.GaussianBlur(local_a, (0, 0), 5.0)
    # Warm dark umber multiply shadow so the diorama feels embedded into the scroll
    dark_mul = 1.0 - np.clip(sh * 0.52 + sh_tight * 0.25, 0.0, 0.62)
    patch = canvas_f[sy0:sy1, sx0:sx1]
    patch *= dark_mul[..., None]

    # Composite crisp gothic vignette on top
    aa = a_r[vy0:vy1, vx0:vx1, None]
    fg = rgb_r[vy0:vy1, vx0:vx1]
    dst = canvas_f[iy0:iy1, ix0:ix1]
    canvas_f[iy0:iy1, ix0:ix1] = dst * (1.0 - aa) + fg * aa


def apply_trail_progression(sheet4_f, orig_sheet1, orig_first1, vignette_union_1x, r_ch):
    """Color traveled dashed trail segments crimson-red (and untraveled dark charcoal) matching orig_sheet1."""
    # Find ONLY discrete dashed trail pixels outside vignettes, headings, and scroll edges
    rgb1 = orig_sheet1[..., :3].astype(np.float32)
    red1 = M._crimson_mask(rgb1)
    # Keep strictly inside the parchment scroll interior (never touch rolled/charred scroll borders or compass!)
    allow = (~vignette_union_1x).copy()
    hx0, hy0, hx1, hy1 = HEADING_PROTECT[r_ch]
    allow[hy0:hy1, hx0:hx1] = False
    allow[:42, :] = False; allow[272:, :] = False; allow[:, :46] = False; allow[:, 438:] = False

    # True traveled trail dashes changed from dark charcoal on stage 1 to crimson red on later stages
    # (Realm C has an initial red segment on stage 1 inside the central desert area)
    if r_ch != "C":
        red_delta = (rgb1[..., 0] - orig_first1[..., 0].astype(np.float32)) > 35.0
        cand = (red1 & red_delta & allow).astype(np.uint8)
    else:
        cand = (red1 & allow).astype(np.uint8)
    n_cc, lab_cc, st_cc, _ = cv2.connectedComponentsWithStats(cand, connectivity=8)
    red_trails1 = np.zeros((384, 512), np.float32)
    for cid in range(1, n_cc):
        area = st_cc[cid, cv2.CC_STAT_AREA]
        if 4 <= area <= 240:
            red_trails1[lab_cc == cid] = 1.0

    # Upsample to 4x and modulate ONLY existing dark/red trail ink pixels on sheet4_f
    if red_trails1.any():
        rt4 = cv2.resize(cv2.dilate(red_trails1, np.ones((3, 3), np.uint8)), (2048, 1536), interpolation=cv2.INTER_LINEAR)
        rt4 = cv2.GaussianBlur(rt4, (0, 0), 2.2)
        lum4 = sheet4_f[..., 0] * 0.299 + sheet4_f[..., 1] * 0.587 + sheet4_f[..., 2] * 0.114
        is_dash = np.clip((68.0 - lum4) / 26.0, 0.0, 1.0)
        is_cur_red = np.clip((sheet4_f[..., 0] - np.maximum(sheet4_f[..., 1], sheet4_f[..., 2]) * 1.8 - 20.0) / 50.0, 0.0, 1.0)
        dash_w = np.maximum(is_dash, is_cur_red) * np.clip(rt4, 0.0, 1.0)
        crimson_ink = np.array([154.0, 18.0, 12.0], np.float32)
        sheet4_f[:] = sheet4_f * (1.0 - dash_w[..., None]) + crimson_ink * dash_w[..., None]

    # Conversely, where cur_master had crimson dashes that should be DARK charcoal on earlier sheets
    cur_red4 = np.clip((sheet4_f[..., 0] - np.maximum(sheet4_f[..., 1], sheet4_f[..., 2]) * 1.9 - 25.0) / 45.0, 0.0, 1.0)
    allow4 = cv2.resize(allow.astype(np.float32), (2048, 1536), interpolation=cv2.INTER_LINEAR)
    rt4_keep = cv2.resize(cv2.dilate(red_trails1, np.ones((5, 5), np.uint8)), (2048, 1536), interpolation=cv2.INTER_LINEAR)
    unred = cur_red4 * allow4 * np.clip(1.0 - rt4_keep, 0.0, 1.0)
    if unred.max() > 0.05:
        charcoal_ink = np.array([34.0, 18.0, 10.0], np.float32)
        sheet4_f[:] = sheet4_f * (1.0 - unred[..., None]) + charcoal_ink * unred[..., None]


def draw_place_labels(sheet4_rgb, r_ch):
    """Draw crisp MedievalSharp place-name labels with warm parchment halo and dark gothic ink."""
    labels = PLACE_LABELS.get(r_ch, [])
    if not labels:
        return sheet4_rgb
    rgb = sheet4_rgb.astype(np.float32)
    H, W = rgb.shape[:2]
    ink = np.array([28.0, 15.0, 7.0], np.float32)
    scale = 4
    for text, x0, y0, x1, y1 in labels:
        a = hd_hud_maps.text_mask(text, (x1 - x0) * scale, (y1 - y0) * scale)
        cx, cy = (x0 + x1) * scale / 2.0, (y0 + y1) * scale / 2.0
        X, Y = int(round(cx - a.shape[1] / 2.0)), int(round(cy - a.shape[0] / 2.0))
        full = np.zeros((H, W), np.float32)
        sx0, sy0 = max(0, X), max(0, Y)
        sx1, sy1 = min(W, X + a.shape[1]), min(H, Y + a.shape[0])
        full[sy0:sy1, sx0:sx1] = a[sy0 - Y:sy1 - Y, sx0 - X:sx1 - X]
        # Subtle warm bright parchment outline behind dark ink so text ALWAYS reads crisply over dark vignettes!
        glow = cv2.GaussianBlur(cv2.dilate(full, np.ones((9, 9), np.uint8)), (0, 0), 3.6) * 0.58
        parch_lift = np.array([186.0, 132.0, 74.0], np.float32)
        rgb = rgb * (1.0 - glow[..., None]) + np.maximum(rgb, parch_lift) * glow[..., None]
        # Slight dark ink drop shadow + rich dark umber brush ink
        t = np.clip((np.arange(H, dtype=np.float32)[:, None] - Y) / max(1, a.shape[0]), 0, 1)[..., None]
        colour = ink * (1.10 - 0.20 * t)
        rgb = rgb * (1.0 - full[..., None]) + colour * full[..., None]
    return np.clip(np.round(rgb), 0, 255).astype(np.uint8)


# 6 non-128x128 destination highlight overlays (256x128 for E1/E2/F1/F2/K5, 128x256 for H4)
EXTRA_OVERLAY_KEYS = {
    "8777333006eafb18",  # E1 (256x128)
    "0f7514e82fd9b893",  # E2 (256x128)
    "fe7063c6823aa087",  # F1 (256x128)
    "67a6db1719369a39",  # F2 (256x128)
    "dcf4cd487e6a374a",  # H4 (128x256)
    "af86fd1803923930",  # K5 (256x128)
}

OVERLAY_RECTS_HEADER = ROOT / "runtime/scene_render/map_overlay_rects.h"


def place_label_mask(r_ch, W=2048, H=1536):
    """Build a 4x mask of place-name label ink so destination glow never muddies nearby text."""
    labels = PLACE_LABELS.get(r_ch, [])
    full = np.zeros((H, W), np.float32)
    scale = 4
    for text, x0, y0, x1, y1 in labels:
        a = hd_hud_maps.text_mask(text, (x1 - x0) * scale, (y1 - y0) * scale)
        cx, cy = (x0 + x1) * scale / 2.0, (y0 + y1) * scale / 2.0
        X, Y = int(round(cx - a.shape[1] / 2.0)), int(round(cy - a.shape[0] / 2.0))
        sx0, sy0 = max(0, X), max(0, Y)
        sx1, sy1 = min(W, X + a.shape[1]), min(H, Y + a.shape[0])
        if sx1 > sx0 and sy1 > sy0:
            full[sy0:sy1, sx0:sx1] = np.maximum(
                full[sy0:sy1, sx0:sx1], a[sy0 - Y:sy1 - Y, sx0 - X:sx1 - X]
            )
    return full


def vignette_placed_alpha(vig_rgba, box_1x, scale_boost=1.06, W=2048, H=1536):
    """Return (px, py, nw, nh, a_r) matching composite_vignette's exact 4x placement."""
    x0, y0, x1, y1 = [v * 4 for v in box_1x]
    bw, bh = (x1 - x0) * scale_boost, (y1 - y0) * scale_boost
    cx, cy = (x0 + x1) * 0.5, (y0 + y1) * 0.5
    vh, vw = vig_rgba.shape[:2]
    s = min(bw / vw, bh / vh)
    nw, nh = max(8, int(round(vw * s))), max(8, int(round(vh * s)))
    a = vig_rgba[..., 3].astype(np.float32) / 255.0
    a_r = np.clip(cv2.resize(a, (nw, nh), interpolation=cv2.INTER_AREA), 0.0, 1.0)
    px = int(round(cx - nw * 0.5))
    py = int(round(cy - nh * 0.5))
    return px, py, nw, nh, a_r


def build_gothic_contour_overlay(vig_rgba, box_1x, scale_boost, label_mask4, out_w, out_h):
    """Build a form-fitting crimson-amber-gold pulsing aura around the NEW gothic vignette silhouette.

    Returns (rgba_u8[out_h, out_w, 4], (ox0, oy0, ox1, oy1)) where (ox0..oy1) is the 1x (512x384)
    destination screen rect that maps UV [0..1, 0..1] onto the map without clipping any glow.
    """
    W, H = 2048, 1536
    px, py, nw, nh, a_r = vignette_placed_alpha(vig_rgba, box_1x, scale_boost, W, H)

    # Find tight silhouette bbox in 4x canvas coordinates
    ys, xs = np.nonzero(a_r > 0.08)
    if len(xs) == 0:
        tx0, ty0, tx1, ty1 = px, py, px + nw, py + nh
    else:
        tx0, ty0 = px + int(xs.min()), py + int(ys.min())
        tx1, ty1 = px + int(xs.max()) + 1, py + int(ys.max()) + 1

    # Generous 22px (1x) = 88px (4x) aura margin on all 4 sides so glow fades cleanly to 0
    pad4 = 88
    rx0 = max(0, tx0 - pad4)
    ry0 = max(0, ty0 - pad4)
    rx1 = min(W, tx1 + pad4)
    ry1 = min(H, ty1 + pad4)
    rw, rh = rx1 - rx0, ry1 - ry0

    # Paste exact vignette alpha into the local padded rect
    local_a = np.zeros((rh, rw), np.float32)
    ix0, iy0 = max(rx0, px), max(ry0, py)
    ix1, iy1 = min(rx1, px + nw), min(ry1, py + nh)
    if ix1 > ix0 and iy1 > iy0:
        local_a[iy0 - ry0:iy1 - ry0, ix0 - rx0:ix1 - rx0] = a_r[iy0 - py:iy1 - py, ix0 - px:ix1 - px]

    # Signed-style distance fields from the exact new gothic silhouette
    solid = (local_a > 0.28).astype(np.uint8)
    dist_out = cv2.distanceTransform(1 - solid, cv2.DIST_L2, 5)
    dist_in = cv2.distanceTransform(solid, cv2.DIST_L2, 5)
    outside = np.clip(1.0 - local_a, 0.0, 1.0)

    # 1) Soft wide crimson-ember outer bloom (decays cleanly well before the 88px margin)
    bloom = np.exp(-np.power(dist_out / 30.0, 1.45)) * outside
    bloom = cv2.GaussianBlur(bloom, (0, 0), 7.0)

    # 2) Rich vivid crimson-ruby mid aura hugging the silhouette
    mid = np.exp(-np.power(dist_out / 14.5, 1.55)) * outside
    mid = cv2.GaussianBlur(mid, (0, 0), 2.8)

    # 3) Tight molten-amber/gold contour rim kissing the exact outer edge + subtle inner rim-light
    rim_out = np.exp(-np.power(dist_out / 5.2, 1.45)) * np.clip(1.0 - local_a * 0.78, 0.0, 1.0)
    rim_out = cv2.GaussianBlur(rim_out, (0, 0), 1.4)
    rim_in = np.exp(-np.power(dist_in / 4.8, 1.55)) * local_a * 0.34
    rim_in = cv2.GaussianBlur(rim_in, (0, 0), 1.2)

    # Smooth edge taper at the outer 12px of the padded rect so nothing can ever hard-clip
    ey = np.minimum(np.arange(rh, dtype=np.float32), np.arange(rh - 1, -1, -1, dtype=np.float32))
    ex = np.minimum(np.arange(rw, dtype=np.float32), np.arange(rw - 1, -1, -1, dtype=np.float32))
    edge_taper = np.clip(np.minimum(ey[:, None], ex[None, :]) / 12.0, 0.0, 1.0)

    # Combine premultiplied emissive colour layers (crimson -> fiery orange -> golden rim)
    c_bloom = np.array([196.0, 18.0, 10.0], np.float32)
    c_mid = np.array([238.0, 42.0, 14.0], np.float32)
    c_ember = np.array([255.0, 128.0, 28.0], np.float32)
    c_gold = np.array([255.0, 212.0, 96.0], np.float32)

    a_bloom = np.clip(bloom * 0.62, 0.0, 0.62)
    a_mid = np.clip(mid * 0.68, 0.0, 0.68)
    a_rim = np.clip(rim_out * 0.85, 0.0, 0.85)
    a_in = np.clip(rim_in, 0.0, 0.34)

    # Softly attenuate glow over nearby place-name ink so labels stay razor-sharp
    if label_mask4 is not None:
        lm = label_mask4[ry0:ry1, rx0:rx1]
        if lm.max() > 0.01:
            lm_soft = cv2.GaussianBlur(cv2.dilate(lm, np.ones((7, 7), np.uint8)), (0, 0), 3.0)
            keep = 1.0 - np.clip(lm_soft * 0.78, 0.0, 0.78)
            a_bloom *= keep
            a_mid *= keep
            a_rim *= keep

    # Screen-like alpha accumulation across layers
    alpha = 1.0 - (1.0 - a_bloom) * (1.0 - a_mid) * (1.0 - a_rim) * (1.0 - a_in)
    alpha = np.clip(alpha * edge_taper, 0.0, 0.94)

    # Weighted colour blend (straight RGB for standard SRC_ALPHA / INV_SRC_ALPHA blending)
    w_sum = a_bloom + a_mid + a_rim + a_in + 1e-6
    rgb = (
        c_bloom * a_bloom[..., None]
        + c_mid * a_mid[..., None]
        + c_ember * (a_rim * 0.62)[..., None]
        + c_gold * (a_rim * 0.38 + a_in)[..., None]
    ) / w_sum[..., None]
    rgb = np.clip(rgb, 0.0, 255.0)

    # Premultiplied resize to exact 4x texture size (out_w x out_h) to avoid any dark border fringe
    premul = rgb * alpha[..., None]
    interp = cv2.INTER_AREA if (out_w <= rw and out_h <= rh) else cv2.INTER_CUBIC
    premul_r = cv2.resize(premul, (out_w, out_h), interpolation=interp)
    alpha_r = np.clip(cv2.resize(alpha, (out_w, out_h), interpolation=interp), 0.0, 1.0)
    rgb_r = np.where(alpha_r[..., None] > 1e-4, premul_r / np.maximum(alpha_r[..., None], 1e-4), 0.0)
    rgba_u8 = np.dstack([
        np.clip(np.round(rgb_r), 0, 255).astype(np.uint8),
        np.clip(np.round(alpha_r * 255.0), 0, 255).astype(np.uint8),
    ])
    rect_1x = (rx0 / 4.0, ry0 / 4.0, rx1 / 4.0, ry1 / 4.0)
    return rgba_u8, rect_1x


def write_overlay_rects_header(overlay_rects):
    """Write runtime/scene_render/map_overlay_rects.h with sorted 1x screen rects for all 48 HD map overlays."""
    entries = sorted(overlay_rects, key=lambda e: int(e[0], 16))
    lines = [
        "#pragma once",
        "// Auto-generated by tools/textures/hd_hud_maps_gothic.py -- do not edit by hand.",
        "// 1x (512x384) destination highlight overlay screen rects matched to the HD gothic map vignettes.",
        "#include <algorithm>",
        "#include <cstddef>",
        "#include <cstdint>",
        "",
        "namespace gdl::scene {",
        "",
        "struct MapOverlayRect {",
        "    uint64_t key;",
        "    float x0, y0, x1, y1;",
        "};",
        "",
        "inline const MapOverlayRect* find_map_overlay_rect(uint64_t key) {",
        "    static constexpr MapOverlayRect kRects[] = {",
    ]
    for k, code, (x0, y0, x1, y1) in entries:
        lines.append(f"        {{0x{k}ull, {x0:.2f}f, {y0:.2f}f, {x1:.2f}f, {y1:.2f}f}}, // {code}")
    lines += [
        "    };",
        "    constexpr std::size_t n = sizeof(kRects) / sizeof(kRects[0]);",
        "    const auto* it = std::lower_bound(kRects, kRects + n, key,",
        "                                      [](const MapOverlayRect& r, uint64_t k) { return r.key < k; });",
        "    return (it != kRects + n && it->key == key) ? it : nullptr;",
        "}",
        "",
        "} // namespace gdl::scene",
        "",
    ]
    OVERLAY_RECTS_HEADER.write_text("\n".join(lines), encoding="utf-8", newline="\n")
    print(f"Wrote {len(entries)} overlay rects to {OVERLAY_RECTS_HEADER}", flush=True)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--out", default=str(ROOT / "build/hud_polish/maps_gothic"))
    ap.add_argument("--realms", default="ABCDEFGHIJK", help="Subset of realms to build")
    ap.add_argument("--install", action="store_true", help="Write finished WebP tiles & overlays into assets/hud_custom/map_overrides/")
    ap.add_argument("--overlays-only", action="store_true", help="Only build/install the 48 destination highlight overlays + C++ rect header")
    ap.add_argument("--install-hd-hud", action="store_true", help="Also copy finished PNGs into local hd_hud/")
    args = ap.parse_args()

    ensure_vignette_archive()
    out_dir = pathlib.Path(args.out)
    prev_dir = out_dir / "previews"
    prog_dir = out_dir / "progression_previews"
    ov_prev_dir = out_dir / "overlay_previews"
    for d in (out_dir, prev_dir, prog_dir, ov_prev_dir):
        d.mkdir(parents=True, exist_ok=True)

    with open(ROOT / "build/hdtex_full/catalog.json") as f:
        cat = json.load(f)
    items = cat["textures"] if isinstance(cat, dict) and "textures" in cat else cat
    rows = {it["key"]: it for it in items}
    src_orig = lambda k: np.asarray(Image.open(ORIG_DIR / f"{k}.png").convert("RGBA"))
    layouts = hd_hud_pack.map_layouts(rows, src_orig)
    sheet_keys = {k for lay in layouts for k, _, _ in lay}

    by_realm = collections.defaultdict(list)
    for lay in layouts:
        r = hd_hud_maps.realm_of(rows[lay[0][0]]["dirs"])
        if r:
            dirs = sorted(set.intersection(*(set(rows[k]["dirs"]) for k, _, _ in lay)))
            by_realm[r].append((dirs[0], lay, M.assemble_sheet(lay, src_orig)))

    # Pre-extract all needed vignette RGBAs once
    vig_cache = {}
    def get_vig(code):
        if code not in vig_cache:
            rgb = np.asarray(Image.open(VIG_ARCHIVE / f"{code}.jpg").convert("RGB"))
            vig_cache[code] = extract_vignette_rgba(rgb)
        return vig_cache[code]

    written_tiles = {}     # key -> uint8 RGB/RGBA
    realm_masters_vis = {} # r_ch -> labeled full-colour 4x RGB
    ov_samples = []
    overlay_rects = []     # (key, code, (ox0, oy0, ox1, oy1))
    realm_pulse_vis = {}   # r_ch -> stage-1 sheet with stage-1 highlight composited at peak pulse

    for r_ch in args.realms:
        sheets = sorted(by_realm[r_ch], key=lambda x: x[0])
        order = PLAY_ORDER[r_ch]
        # Load current full-colour map_overrides master (uses final stage in play order)
        last_dir = f"/maps/level{order[-1]}"
        first_dir = f"/maps/level{order[0]}"
        lay_last = next(lay for d, lay, _ in sheets if d == last_dir)
        orig_last = next(sh for d, _, sh in sheets if d == last_dir)
        orig_first = next(sh for d, _, sh in sheets if d == first_dir)

        BASE_ARCHIVE.mkdir(parents=True, exist_ok=True)
        base_cached = BASE_ARCHIVE / f"cur_realm_{r_ch}.png"
        if base_cached.exists():
            cur_master4 = np.asarray(Image.open(base_cached).convert("RGB"))
        else:
            cur_master4 = np.zeros((384 * 4, 512 * 4, 3), np.uint8)
            for k, x, y in lay_last:
                im = Image.open(OV_DIR / f"{k}.webp").convert("RGB")
                tw, th = rows[k]["width"] * 4, rows[k]["height"] * 4
                if im.size != (tw, th):
                    im = im.resize((tw, th), Image.LANCZOS)
                cur_master4[y*4:y*4+th, x*4:x*4+tw] = np.asarray(im)
            Image.fromarray(cur_master4).save(base_cached)

        # Find all destination overlays for this realm (128x128 + 6 non-square 256x128/128x256)
        realm_ovs = [it for it in items if any(d.startswith(f"/maps/level{r_ch}") for d in it["dirs"])
                     and it["key"] not in sheet_keys
                     and ((it["width"], it["height"]) == (128, 128) or it["key"] in EXTRA_OVERLAY_KEYS)]
        ov_matched = []
        ov_masks_1x = {}
        for it in realm_ovs:
            k = it["key"]
            d0 = it["dirs"][0]
            code = d0[-2:]
            ov1 = src_orig(k)
            oh1, ow1 = ov1.shape[:2]
            ov_rgb = ov1[..., :3].astype(np.float32)
            a = (ov1[..., 3] > 200)
            red_halo = (ov_rgb[..., 0] > 150) & (ov_rgb[..., 1] < 65) & (ov_rgb[..., 2] < 45)
            m = (a & ~red_halo).astype(np.uint8)
            best = (-1.0, 0, 0)
            for _, _, sh1 in sheets:
                res = cv2.matchTemplate(sh1[..., :3], ov1[..., :3], cv2.TM_CCOEFF_NORMED, mask=m)
                _, mx, _, loc = cv2.minMaxLoc(res)
                if mx > best[0]:
                    best = (mx, loc[0], loc[1])
            if code == "A2":
                # A2 shares Dungeon's spot (91, 188)
                best = (1.0, 91, 188)
            ov_matched.append((code, k, ov1, best[1], best[2], ow1, oh1))
            if code in order:
                om = np.zeros((384, 512), np.uint8)
                om[best[2]:best[2]+oh1, best[1]:best[1]+ow1] = (ov1[..., 3] > 32).astype(np.uint8) * 255
                ov_masks_1x[code] = om

        if not args.overlays_only:
            # Measure realm's median parchment colour
            parch_rgb = np.median(cur_master4[250:1150, 200:1800].reshape(-1, 3), axis=0).astype(np.float32)

            # Build clean parchment base (old vignettes + labels erased, headings/scrolls/trails preserved)
            clean_base4, _ = clean_parchment_base(cur_master4, orig_last, r_ch, ov_masks_1x)
            Image.fromarray(clean_base4).resize((1024, 768), Image.LANCZOS).save(prev_dir / f"base_{r_ch}.jpg", quality=88)

            # Build 1x union mask of all vignette boxes so trail progression never touches vignettes
            vig_union_1x = np.zeros((384, 512), bool)
            for code in order:
                x0, y0, x1, y1 = VIGNETTE_BOXES[code]
                vig_union_1x[max(0, y0-4):min(384, y1+4), max(0, x0-4):min(512, x1+4)] = True

            # Precompute full-colour and antique-sepia vignettes for this realm
            vig_color = {code: get_vig(code) for code in order}
            vig_sepia = {code: make_sepia_vignette(vig_color[code], parch_rgb) for code in order}

            # Render full-colour master (all locations visited) first for previews and overlays
            master_full_f = clean_base4.astype(np.float32)
            apply_trail_progression(master_full_f, orig_last, orig_first, vig_union_1x, r_ch)
            for code in order:
                composite_vignette(master_full_f, vig_color[code], VIGNETTE_BOXES[code], SCALE_OVERRIDE.get(code, 1.06))
            master_full_rgb = draw_place_labels(np.clip(np.round(master_full_f), 0, 255).astype(np.uint8), r_ch)
            realm_masters_vis[r_ch] = master_full_rgb
            Image.fromarray(master_full_rgb).resize((1280, 960), Image.LANCZOS).save(prev_dir / f"realm_{r_ch}_full.jpg", quality=92)

            # Render every progression sheet in authentic play order
            for d_sh, lay, orig_sh1 in sheets:
                cur_code = d_sh[-2:]
                stage_idx = order.index(cur_code) if cur_code in order else len(order) - 1
                visited = set(order[:stage_idx + 1])

                sh_f = clean_base4.astype(np.float32)
                apply_trail_progression(sh_f, orig_sh1, orig_first, vig_union_1x, r_ch)
                for code in order:
                    v = vig_color[code] if code in visited else vig_sepia[code]
                    composite_vignette(sh_f, v, VIGNETTE_BOXES[code], SCALE_OVERRIDE.get(code, 1.06))
                sh_rgb = draw_place_labels(np.clip(np.round(sh_f), 0, 255).astype(np.uint8), r_ch)

                if stage_idx == 0:
                    Image.fromarray(sh_rgb).resize((1024, 768), Image.LANCZOS).save(prog_dir / f"realm_{r_ch}_stage1.jpg", quality=90)

                for k, x, y in lay:
                    tw, th = rows[k]["width"] * 4, rows[k]["height"] * 4
                    written_tiles[k] = sh_rgb[y*4:y*4+th, x*4:x*4+tw]

        # Render all 4x destination highlight overlays for this realm (contour-matched to NEW gothic vignettes)
        label_mask4 = place_label_mask(r_ch)
        stage1_rgb = None
        for d_sh, _, _ in sheets:
            if d_sh[-2:] == order[0]:
                # Rebuild stage 1 preview canvas for pulsing overlay composite check
                p = prog_dir / f"realm_{r_ch}_stage1.jpg"
                if p.exists():
                    stage1_rgb = np.asarray(Image.open(p).convert("RGB").resize((2048, 1536), Image.LANCZOS))
                break

        for code, k, ov1, lx, ly, ow1, oh1 in ov_matched:
            vig = get_vig(code)
            sb = SCALE_OVERRIDE.get(code, 1.06)
            ov4, rect_1x = build_gothic_contour_overlay(vig, VIGNETTE_BOXES[code], sb, label_mask4, ow1 * 4, oh1 * 4)
            written_tiles[k] = ov4
            overlay_rects.append((k, code, rect_1x))
            ov_samples.append((f"{code}", ov4))
            if code == order[0] and stage1_rgb is not None:
                # Composite peak-pulse overlay onto stage-1 sheet at its exact rect_1x for visual verification
                comp = stage1_rgb.astype(np.float32)
                rx0, ry0, rx1, ry1 = [int(round(v * 4)) for v in rect_1x]
                ov_r = cv2.resize(ov4, (rx1 - rx0, ry1 - ry0), interpolation=cv2.INTER_CUBIC).astype(np.float32)
                oa = ov_r[..., 3:4] / 255.0
                comp[ry0:ry1, rx0:rx1] = comp[ry0:ry1, rx0:rx1] * (1.0 - oa) + ov_r[..., :3] * oa
                realm_pulse_vis[r_ch] = np.clip(np.round(comp), 0, 255).astype(np.uint8)
                if code == "D1":
                    # Save a close-up of Swamp at peak pulse for direct comparison with the bug report
                    crop_d1 = realm_pulse_vis[r_ch][700:1240, 120:920]
                    Image.fromarray(crop_d1).save(ov_prev_dir / "D1_swamp_closeup_pulse.jpg", quality=94)

        print(f"Realm {r_ch}: {len(sheets)} sheets + {len(ov_matched)} overlays built", flush=True)

    # Build combined contact sheets for full visual review:
    # 1) All 11 full-colour realms
    cols, W, H = 4, 512, 384
    all_c = Image.new("RGB", (cols * W, 3 * (H + 24)), (15, 13, 14))
    dr = ImageDraw.Draw(all_c)
    for i, r in enumerate("ABCDEFGHIJK"):
        if r not in realm_masters_vis:
            continue
        c, rw = i % cols, i // cols
        all_c.paste(Image.fromarray(realm_masters_vis[r]).resize((W, H), Image.LANCZOS), (c * W, rw * (H + 24) + 24))
        dr.text((c * W + 8, rw * (H + 24) + 4), f"NEW GOTHIC HD Realm {r}", fill=(255, 220, 120))
    all_c.save(out_dir / "contact_all_11_gothic.jpg", quality=93)

    # 2) All 11 stage-1 progression sheets (showing sepia unvisited vs coloured stage 1)
    p_c = Image.new("RGB", (cols * W, 3 * (H + 24)), (15, 13, 14))
    dp = ImageDraw.Draw(p_c)
    for i, r in enumerate("ABCDEFGHIJK"):
        p = prog_dir / f"realm_{r}_stage1.jpg"
        if not p.exists():
            continue
        c, rw = i % cols, i // cols
        p_c.paste(Image.open(p).resize((W, H), Image.LANCZOS), (c * W, rw * (H + 24) + 24))
        dp.text((c * W + 8, rw * (H + 24) + 4), f"STAGE 1 PROGRESSION Realm {r}", fill=(255, 200, 140))
    p_c.save(out_dir / "contact_all_11_stage1.jpg", quality=92)

    # 3) All 42 destination highlight overlays
    if ov_samples:
        ov_samples.sort(key=lambda x: x[0])
        oc, osz = 7, 192
        orn = (len(ov_samples) + oc - 1) // oc
        ov_sh = Image.new("RGB", (oc * osz, orn * (osz + 18)), (28, 22, 18))
        dov = ImageDraw.Draw(ov_sh)
        for i, (lbl, o4) in enumerate(ov_samples):
            im = Image.fromarray(o4, "RGBA").resize((osz, osz), Image.LANCZOS)
            bg = Image.new("RGBA", (osz, osz), (42, 28, 18, 255))
            bg.alpha_composite(im)
            c, rw = i % oc, i // oc
            ov_sh.paste(bg.convert("RGB"), (c * osz, rw * (osz + 18) + 18))
            dov.text((c * osz + 4, rw * (osz + 18) + 2), lbl, fill=(255, 220, 140))
        ov_sh.save(out_dir / "contact_all_42_overlays.jpg", quality=92)

    # 4) All 11 realms with Stage-1 destination highlight composited at peak pulse
    if realm_pulse_vis:
        pl_c = Image.new("RGB", (cols * W, 3 * (H + 24)), (15, 13, 14))
        dpl = ImageDraw.Draw(pl_c)
        for i, r in enumerate("ABCDEFGHIJK"):
            if r not in realm_pulse_vis:
                continue
            c, rw = i % cols, i // cols
            pl_c.paste(Image.fromarray(realm_pulse_vis[r]).resize((W, H), Image.LANCZOS), (c * W, rw * (H + 24) + 24))
            dpl.text((c * W + 8, rw * (H + 24) + 4), f"PEAK PULSE Realm {r}", fill=(255, 190, 110))
        pl_c.save(out_dir / "contact_all_11_pulse.jpg", quality=93)

    print(f"Total keys built: {len(written_tiles)} (expected 174 for full A-K)", flush=True)

    if args.install:
        for k, arr in sorted(written_tiles.items()):
            mode = "RGBA" if arr.shape[-1] == 4 else "RGB"
            Image.fromarray(arr, mode).save(OV_DIR / f"{k}.webp", format="WEBP", quality=92, method=4)
        print(f"Installed {len(written_tiles)} WebP map overrides into {OV_DIR}", flush=True)
        if args.realms == "ABCDEFGHIJK":
            write_overlay_rects_header(overlay_rects)

    if args.install_hd_hud:
        hd_hud = ROOT / "hd_hud"
        for k, arr in sorted(written_tiles.items()):
            mode = "RGBA" if arr.shape[-1] == 4 else "RGB"
            Image.fromarray(arr, mode).save(hd_hud / f"{k}.png", compress_level=4)
        print(f"Installed {len(written_tiles)} PNGs into {hd_hud}", flush=True)


if __name__ == "__main__":
    main()
