#pragma once
// Title theme (docs/pc_front_end.md "Title theme"): the game's most iconic soundtrack, Castle Stronghold
// ("castle1.s"), started as soon as the main menu text menu appears and looped on the title screen while
// Attract sound = off (the default; the arcade attract audio is muted then), at the Menu music volume
// (default 80 %). Stream files on the player's disk image are plain 16-bit stereo PCM at 31,250 Hz, read
// straight from the disk. Nothing of the game ships.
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

// Single iconic title soundtrack (16-bit stereo 31,250 Hz stream): Castle Stronghold.
inline constexpr const char *kTitlePlaylist[]={
    "/audio/streams/castle1.s.raw",   // Castle Stronghold
};
inline constexpr size_t kTitlePlaylistSize=sizeof(kTitlePlaylist)/sizeof(kTitlePlaylist[0]);

inline bool title_theme_read(const std::string &disk,std::vector<int16_t> &pcm,size_t track=0) {
    const FsysDisk image(std::filesystem::u8path(disk));
    const auto bytes=image.read_file(kTitlePlaylist[track%kTitlePlaylistSize]);
    if(bytes.size()<4u*kTitleThemeRate)return false;
    pcm.resize(bytes.size()/4*2);
    std::memcpy(pcm.data(),bytes.data(),pcm.size()*2);
    return true;
}

}
