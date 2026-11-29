# Pinned MAME Voodoo sources

These files are exact bytes copied from the MAME 0.289 source tree recorded in
`manifest.json`. The manifest pins SHA-256 per file because the supplied source
archive has no Git history. The source archive itself is not modified.

All twelve retained upstream files declare BSD-3-Clause. Their original license
and copyright-holder headers remain intact. The accompanying `BSD-3-Clause`
contains MAME's standard license text; copyright holders are defined in each
source header:

- Aaron Giles: Voodoo device, register, raster, and palette sources.
- Ville Linde and Aaron Giles: polygon manager.
- Vas Crabb and Ryan Holtz: RGB utility sources.
- Aaron Giles and Vas Crabb: endianness utilities.

`upstream/video/rgbutil.cpp` and the polygon/RGB headers compile directly.
The generator creates `voodoo_render_portable.cpp` from the retained raster
source, replacing exactly one unaligned uint64 load and two unaligned uint64
stores with `memcpy`. This removes a sanitizer-confirmed C++ alignment fault
without changing the bytes moved or any raster arithmetic. The generated
`voodoo_portability.json` records these three substitutions.
`tools/prepare_voodoo_sources.py` validates the complete manifest and extracts
named device methods from `reference/`. Generated method bodies change only
the owning class name. The generated excerpt manifest records original file,
line, function, and normalized-text hash. The exact retained original files
remain available for audit and rebuilding.

The local compatibility layer in `runtime/voodoo_compat/` supplies host types,
callbacks, and the polygon manager's existing synchronous work path. It does
not emulate MAME's scheduler, PCI device lifecycle, or save-state framework.
The device wrapper owns timing and MMIO separately from these pixel routines.

No DOSBox-X, 86Box, PCem, or proprietary Glide-wrapper source is incorporated
here. Those projects were evaluated as alternatives, but the pinned MAME pixel
pipeline gives a direct implementation and an independent executable reference.

Binary distributions must retain these notices and BSD conditions. This folder
contains no game program, ROM, hard-disk content, or captured game assets.
