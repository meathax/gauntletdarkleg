#pragma once
// Title theme (docs/pc_front_end.md "Title theme"): the game's own title music, stream 0 "title.s" (the soundtrack
// of movie 0, movies/movie3), looped on the title screen at half its normal volume. The stream file
// /audio/streams/title.s.raw on the player's disk image is plain 16-bit stereo PCM at 31,250 Hz (17.0 s; checked
// against the sound board's own playback, which is the same waveform scaled), so it is read straight from the disk.
// Nothing of the game ships.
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
    const auto bytes=image.read_file("/audio/streams/title.s.raw");
    if(bytes.size()<4u*kTitleThemeRate)return false;
    pcm.resize(bytes.size()/4*2);
    std::memcpy(pcm.data(),bytes.data(),pcm.size()*2);
    return true;
}

}
