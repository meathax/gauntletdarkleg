#!/usr/bin/env bash
# Regenerates docs/screenshots/phase8 from the two source frames of scanout 9352:
#   docs/screenshots/phase8/source_1x_seq009352.png        (software renderer, 511x384)
#   docs/screenshots/phase2/live/live_gpu_4x_seq009352.png (D3D12 renderer, 2044x1536)
# Run from the project root:  bash tools/post/make_gallery.sh [path to gdl_post_test.exe]
set -euo pipefail
EXE="${1:-build/agent_crt/post/gdl_post_test.exe}"
S=third_party/slang-shaders
OUT=docs/screenshots/phase8
TMP=build/agent_crt/gallery_tmp
SRC1=$OUT/source_1x_seq009352.png
SRC4=docs/screenshots/phase2/live/live_gpu_4x_seq009352.png
CROP=1500,560,1280,960        # 1:1 region of the 4K output: player, machinery, water
SMALL=1500,700,1000,640       # smaller 1:1 region for the newer shots (under 1.5 MB)
mkdir -p "$TMP"

# name | preset | extra arguments
run() {   # run NAME PRESET [args...] : 4K, 30 frames of the same image, last frame saved
  local name=$1 preset=$2; shift 2
  "$EXE" --in "$SRC1" --preset "$preset" --out-size 3840x2160 --frames 30 --out "$TMP/$name" "$@" | grep RESULT | cut -c1-110
}
shot() {  # shot NAME [crop.py args] : TMP/NAME_f0029.png -> OUT/NAME.png
  local name=$1; shift
  python -I tools/post/crop.py "$TMP/${name}_f0029.png" "$OUT/$name.png" "$@"
}

run passthrough_sharp none;                                             shot passthrough_sharp --crop $CROP
run guest_advanced $S/crt/crt-guest-advanced.slangp --param interm=0;   shot guest_advanced --crop $CROP
run guest_advanced_stock_interlace $S/crt/crt-guest-advanced.slangp --no-auto-fix;    shot guest_advanced_stock_interlace --crop $CROP
run guest_advanced_hd $S/crt/crt-guest-advanced-hd.slangp --param interm=0;     shot guest_advanced_hd --crop $CROP
run guest_advanced_ntsc $S/crt/crt-guest-advanced-ntsc.slangp --param interm=0; shot guest_advanced_ntsc --crop $CROP
run royale $S/crt/crt-royale.slangp --param interlace_detect_toggle=0;  shot royale --crop $CROP
run royale_kurozumi $S/presets/crt-royale-kurozumi.slangp --param interlace_detect_toggle=0; shot royale_kurozumi --crop $CROP
run megatron_v2_sdr $S/hdr/crt-sony-megatron-v2-default.slangp;         shot megatron_v2_sdr --crop $CROP
run megatron_v2_hdr10_preview $S/hdr/crt-sony-megatron-v2-default.slangp --hdr hdr10 --paper-white 600 --peak 1000 --preview-white 150
shot megatron_v2_hdr10_preview --crop $CROP
run lottes $S/crt/crt-lottes.slangp;                                    shot lottes --crop $CROP
run zfast $S/crt/zfast-crt.slangp;                                      shot zfast --crop $CROP
run megabezel_std $S/bezel/Mega_Bezel/Presets/MBZ__3__STD.slangp --full-viewport --param HSM_INTERLACE_MODE=0 --param HSM_INTRO_WHEN_TO_SHOW=0
shot megabezel_std --scale 0.4
python -I tools/post/crop.py "$TMP/megabezel_std_f0029.png" "$OUT/megabezel_std_crop.png" --crop 2300,1100,1280,960

run arcade_medium_res presets/arcade_medium_res.slangp;                 shot arcade_medium_res --crop $CROP
python -I tools/post/crop.py "$TMP/arcade_medium_res_f0029.png" "$OUT/arcade_medium_res_full_quarter.png" --scale 0.25
# HDR project preset (CRT-Guest-Advanced + the module's own HDR10 encode); tone-mapped preview, not an HDR image
run arcade_medium_res_hdr10_preview presets/arcade_medium_res_hdr.slangp --hdr hdr10 --paper-white 570 --peak 1000 --preview-white 300
shot arcade_medium_res_hdr10_preview --crop $SMALL
"$EXE" --in "$SRC1" --preset presets/arcade_medium_res_1080p.slangp --out-size 1920x1080 --frames 30 --out "$TMP/arcade_medium_res_1080p" | grep RESULT | cut -c1-110
python -I tools/post/crop.py "$TMP/arcade_medium_res_1080p_f0029.png" "$OUT/arcade_medium_res_1080p.png" --crop 360,90,1200,900

# Source feeding modes (requirement 7), all through presets/arcade_medium_res.slangp at 4K
# (a) true 511x384 source is arcade_medium_res.png above
"$EXE" --in "$SRC4" --preset presets/arcade_medium_res.slangp --out-size 3840x2160 --frames 30 --source-mode down --out "$TMP/src_b_4x_downsampled" | grep RESULT | cut -c1-110
shot src_b_4x_downsampled --crop $CROP
"$EXE" --in "$SRC4" --preset presets/arcade_medium_res.slangp --out-size 3840x2160 --frames 30 --source-mode scan --out "$TMP/src_c_4x_scan384" | grep RESULT | cut -c1-110
shot src_c_4x_scan384 --crop $CROP
"$EXE" --in "$SRC4" --preset presets/arcade_medium_res.slangp --out-size 3840x2160 --frames 30 --param intres=4 --out "$TMP/src_d_4x_shader_intres4" | grep RESULT | cut -c1-110
shot src_d_4x_shader_intres4 --crop $CROP
"$EXE" --in "$SRC4" --preset none --out-size 3840x2160 --frames 2 --out "$TMP/src_e_4x_no_crt" | grep RESULT | cut -c1-110
python -I tools/post/crop.py "$TMP/src_e_4x_no_crt_f0001.png" "$OUT/src_e_4x_no_crt.png" --crop $CROP

# Native beam simulator: the four display refreshes of one emulated refresh at 4x (241.5 Hz),
# beam simulator first, then the 1080p project preset; quarter size each.
"$EXE" --in "$SRC1" --preset presets/arcade_medium_res_1080p.slangp --beam --display-hz 241.544 --no-lcd-slew    --out-size 1920x1080 --frames 4 --write 3 --out "$TMP/beam" | grep RESULT | cut -c1-110
# Same at a display rate that is not a multiple: 180.000 Hz (2.98 refreshes per emulated refresh), pass-through
"$EXE" --in "$SRC1" --preset none --beam --display-hz 180 --out-size 1022x768 --frames 4 --write 3 --out "$TMP/beam180" | grep RESULT | cut -c1-110
python -I - "$TMP" "$OUT" <<'PY'
import sys
from PIL import Image
tmp, out = sys.argv[1], sys.argv[2]
tiles = [Image.open(f"{tmp}/beam_f0003_s{s}.png").convert("RGB").crop((240, 0, 1680, 1080)).resize((560, 420), Image.LANCZOS) for s in range(4)]
sheet = Image.new("RGB", (1120, 840))
for i, t in enumerate(tiles):
    sheet.paste(t, ((i % 2) * 560, (i // 2) * 420))
sheet.save(f"{out}/beam_native_240hz_subframes.png", optimize=True)
tiles = [Image.open(f"{tmp}/beam180_f0003_s{s}.png").convert("RGB").resize((511, 384), Image.LANCZOS) for s in range(3)]
sheet = Image.new("RGB", (511 * 3, 384))
for i, t in enumerate(tiles):
    sheet.paste(t, (i * 511, 0))
sheet.save(f"{out}/beam_native_180hz_subframes.png", optimize=True)
PY

# Widescreen: a 16:9 scene render (1664x936) box-filtered to 681x384 and shown as a wide tube
WIDE=docs/screenshots/phase5/scene_render_4k_169_160s.png
"$EXE" --in "$WIDE" --preset presets/arcade_medium_res.slangp --aspect 1.7778 --source-mode down --out-size 3840x2160 --frames 30    --out "$TMP/widescreen_16x9_crt" | grep RESULT | cut -c1-110
python -I tools/post/crop.py "$TMP/widescreen_16x9_crt_f0029.png" "$OUT/widescreen_16x9_crt_full_quarter.png" --scale 0.25 --max-bytes 1500000
python -I tools/post/crop.py "$TMP/widescreen_16x9_crt_f0029.png" "$OUT/widescreen_16x9_crt_crop.png" --crop $SMALL --max-bytes 1500000
# 4:3 game with native curvature, rounded corners and the plain bezel, no preset (independent of librashader)
"$EXE" --in "$SRC1" --preset none --curvature 0.3 --corner 0.03 --bezel --sharpen 0.5 --out-size 3840x2160 --frames 2    --out "$TMP/native_curvature_bezel" | grep RESULT | cut -c1-110
python -I tools/post/crop.py "$TMP/native_curvature_bezel_f0001.png" "$OUT/native_curvature_bezel_quarter.png" --scale 0.25 --max-bytes 1500000
ls -la "$OUT"
