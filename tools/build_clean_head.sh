#!/usr/bin/env bash
# Build the committed source (git HEAD) in a clean export, so uncommitted edits
# in the working tree cannot leak into a verification build.
# Usage: bash tools/build_clean_head.sh NAME   -> build/NAME_src (export), build/NAME (binaries)
set -euo pipefail
NAME="${1:?name required}"
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
T="C:/Users/meath/.local/share/retcomm/toolchains/cmake-clang-v1/latest/bin"
export PATH="/c/Users/meath/.local/share/retcomm/toolchains/cmake-clang-v1/latest/bin:$PATH"
cd "$ROOT"
SRC="build/${NAME}_src"
mkdir -p "$SRC"
git archive HEAD | tar -x -C "$SRC"
# Vendor directories are hash-pinned; the repository stores some of them with
# normalised line endings, so take the byte-exact working-tree copies.
for d in imgui recomp_common_ui gdl_video_settings_reference mame_hotspots mame_uart mame_voodoo; do
  cp -r "third_party/$d/." "$SRC/third_party/$d/"
done
cp third_party/*.json "$SRC/third_party/" 2>/dev/null || true
for d in SDL3 N64Recomp streamline fidelityfx xess librashader; do
  [ -e "$SRC/third_party/$d" ] || cmd //c "mklink /J build\\${NAME}_src\\third_party\\$d third_party\\$d" > /dev/null
done
cmake -S "$SRC" -B "build/$NAME" -G Ninja -DCMAKE_BUILD_TYPE=Release \
  "-DCMAKE_C_COMPILER=$T/clang.exe" "-DCMAKE_CXX_COMPILER=$T/clang++.exe" "-DCMAKE_MAKE_PROGRAM=$T/ninja.exe" \
  -DGDL_ENABLE_THINLTO=ON -DGDL_ENABLE_RASTER_THINLTO=ON \
  "-DPython3_EXECUTABLE=${GDL_PYTHON:-C:/Users/meath/Tools/hdl/cocotb/Scripts/python.exe}" \
  -DGDL_ENABLE_SDL=ON -DGDL_BUILD_GAME=ON -DGDL_BUILD_TESTS=OFF \
  "-DGDL_GENERATED_DIR=${GDL_GENERATED_DIR:-$ROOT/recomp/generated_agent_cpu4}" \
  "-DGDL_RECOMPILER_BUILD_DIR=$ROOT/build/n64recomp" > "build/${NAME}_configure.log" 2>&1
cmake --build "build/$NAME" --parallel "${JOBS:-12}" > "build/${NAME}_build.log" 2>&1
git rev-parse --short HEAD > "build/$NAME/SOURCE_COMMIT"
ls -la "build/$NAME/gdl_port.exe"
