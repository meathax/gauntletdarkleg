# Pinned MAME UART sources

These four original BSD-3-Clause files are copied without modification from the
MAME0.289 source tree. Exact byte identities are in manifest.json. The standalone
runtime/uart16550.cpp adapts36 original UART/FIFO/serial function bodies; the
remaining code supplies portable integral-attosecond timers, diagnostics, and an
explicitly idle-only original-state import. See docs/uart16550.md and excerpts.json.

The source CPU and game ROMs are not included here. The original MAME source tree
and independent reference executable remain unchanged.
