#pragma once
// Title theme (docs/pc_front_end.md "Title theme"): the game's own Castle Stronghold music "castle1.s" (185 s,
// its most iconic track), looped on the title screen over every attract fly-over while Attract sound = off (the
// default; the arcade attract audio is muted then). It replaced the 17 s "title.s" clip, whose announcer line
// ("Gauntlet Dark Legacy") repeated every loop. Stream files on the player's disk image are plain 16-bit stereo PCM
// at 31,250 Hz, read straight from the disk. Nothing of the game ships.
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>
#include "fsys.h"

namespace gdl {

constexpr unsigned kTitleThemeRate=31250;
// The game's own level for this stream: its board output measured 440 rms against the file's 12,694 rms
// (attract playback, 2026-11-28); the host then adds the same output boost as for the game stream.
constexpr float kTitleThemeNormal=440.1f/12694.1f;

inline bool title_theme_read(const std::string &disk,std::vector<int16_t> &pcm) {
    const FsysDisk image(std::filesystem::u8path(disk));
    const auto bytes=image.read_file("/audio/streams/castle1.s.raw");
    if(bytes.size()<4u*kTitleThemeRate)return false;
    pcm.resize(bytes.size()/4*2);
    std::memcpy(pcm.data(),bytes.data(),pcm.size()*2);
    return true;
}

}
