#!/usr/bin/env bash
# Remove a clean-export source tree made by build_clean_head.sh / make_play_build.py.
# The third_party junctions are removed as links first so their targets are never touched.
# Usage: bash tools/clean_export.sh build/NAME_src
set -euo pipefail
SRC="${1:?export folder required}"
case "$SRC" in build/*_src) ;; *) echo "refusing: $SRC is not build/*_src" >&2; exit 2;; esac
[ -d "$SRC" ] || exit 0
for d in SDL3 N64Recomp streamline fidelityfx xess librashader; do
  L="$SRC/third_party/$d"
  if [ -e "$L" ]; then cmd //c "rmdir $(cygpath -w "$L")" > /dev/null 2>&1 || true; fi
done
for d in SDL3 N64Recomp streamline fidelityfx xess librashader; do
  if [ -e "$SRC/third_party/$d" ]; then echo "junction $SRC/third_party/$d still present; not deleting" >&2; exit 1; fi
done
rm -rf "${SRC:?}"
