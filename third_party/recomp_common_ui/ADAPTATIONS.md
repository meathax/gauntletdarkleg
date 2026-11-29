# Recomp-common widgets in the GDL PC host

Source: <https://github.com/tmcleroy/recomp-common>

Revision: `8997f5107edb4510ce0e3de5269650cc2dad7756`.

`ui.h` is an unmodified copy of `launcher/src/ui.h`. `upstream/ui.cpp` preserves
the unmodified `launcher/src/ui.cpp`; `ui.cpp` is the compilation copy with
these GDL adaptations:

- Use Dear ImGui's embedded ProggyForever vector font instead of external Inter
  blobs. Both regular and semibold donor roles share that built-in typeface.
- Replace the launcher's translation lookup with unchanged English labels
  supplied by the host. No translation-environment file writer is imported.
- Reset the widgets' animation/font state when a new host ImGui context is
  initialized.
- Pass logical dropdown-row widths to `list_item` so UI scaling is applied
  once. The original call passed an already scaled pixel width.
- 2026-11-11, for the PC menu theme (`runtime/menu_theme.cpp`): `ui_gdl.h`
  declares an optional palette that replaces the light/dark ones, the fonts of
  the two text roles, a rounding fraction for buttons, fields, chips and the
  focus ring, and bevelled rims. `load_fonts` loads the embedded Alegreya
  (text) and Cinzel (labels) OFL fonts from `third_party/fonts` when the build
  carries them, and ProggyForever otherwise. The focus ring is clipped to the
  window instead of a table cell, so it is drawn whole round a form control.

No launcher subprocess, updater, network service, file dialog, game asset or
`SDL_SavePNG` code is imported. The SDL3 host remains on its reviewed 3.2.24
revision. Font initialization must run after creating the ImGui context and
before its first frame.

The source headers retain GPL-3.0-or-later provenance from arelkair's
wiiparty-recomp launcher. `LICENSE` and `THIRD_PARTY_NOTICES.md` are unchanged
upstream files. The latter describes the complete upstream launcher; the GDL
subset does not bundle its external Inter fonts or upgrade SDL.

Exact upstream and adaptation hashes are in
`third_party/dependency_downloads.json`. Run
`python tools/prepare_pc_ui_dependencies.py --verify` to check them. Normal
builds perform this verification without downloading dependencies.
