# MAME hotspot source provenance

These are bounded, verbatim source excerpts from the local pinned MAME 0.289
tree. Source files are attributed to Aaron Giles under BSD-3-Clause. The
manifest records the full input-file hashes, original one-based line ranges,
and hashes of the excerpt files. Source line endings are retained.

Only the four Gauntlet Dark Legacy registrations and their exact PC/opcode
matching/additive-cycle rule are adapted into runtime/mame_hotspots.cpp.
The sequence-update and frontend excerpts document why the optional native
profile must not be described as a complete MAME DRC timing implementation.
See docs/mame_hotspots.md for scope and remaining validation gates.

Reproduce this archive with tools/archive_hotspot_provenance.py --mame-source
PATH_TO_PINNED_MAME_TREE. The tool verifies every source hash and the original
game-text hash before any write. It refuses nonidentical existing outputs.
It does not copy the proprietary game text into this source-evidence directory.
The original text remains a separately supplied input.
