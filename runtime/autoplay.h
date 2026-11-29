#pragma once
// Game-aware diagnostic auto-player (opt-in: GDL_AUTOPLAY=script.json together
// with --input-replay). It reads game state from guest RAM once per game frame
// and presses buttons for up to four players through the replay input path.
// It never writes guest memory, except in the diagnostic assist mode that a
// script must switch on by name ("diagnostic_assist_writes_guest_ram": 1; see
// the header of autoplay.cpp): that mode rewrites health, position and level
// selection to reach later levels and screens, and proves only that the port
// does not stop there. See docs/game_state_map.md for the structures used and
// tests/replay/bot/ for scripts.
//
// Environment:
//   GDL_AUTOPLAY=FILE        bot script (JSON object of numbers/strings; see autoplay.cpp)
//   GDL_AUTOPLAY_LOG=FILE    state transitions, decisions and stuck events, one line each
//   GDL_AUTOPLAY_DUMP=DIR    RAM images: first frame of every new game state, and the
//                            times listed in GDL_AUTOPLAY_DUMP_AT (seconds, comma separated)
//   GDL_AUTOPLAY_VERBOSE=1   also log every blocked-move detection
// The module registers itself with the input replay at static initialisation;
// nothing here is needed by callers.
