#pragma once
// Title theme (docs/pc_front_end.md "Title theme"): the game's most iconic soundtrack, Castle Stronghold
// ("castle1.s"), started as soon as the main menu text menu appears and looped on the title screen while
// Attract sound = off (the default; the arcade attract audio is muted then), at the Menu music volume
// (default 80 %). Stream files on the player's disk image are plain 16-bit stereo PCM at 31,250 Hz, read
// straight from the disk and remastered in memory like the level music (audio_remaster.h; Music = original only
// converts the rate). Nothing of the game ships.
#include <cstdint>
#include <algorithm>
#include <cstring>
#include <string>
#include <thread>
#include <vector>
#include "audio_enhance.h"
#include "audio_remaster.h"
#include "fsys.h"

namespace gdl {

constexpr unsigned kTitleThemeRate=48000;
// The game's own level for this stream: its board output measured 440 rms against the file's 12,694 rms
// (attract playback, 2026-11-28); the host then adds the same output boost as for the game stream. The remastered
// samples are kept at half scale.
constexpr float kTitleThemeNormal=2.0f*440.1f/12694.1f;

// Single iconic title soundtrack (16-bit stereo 31,250 Hz stream): Castle Stronghold.
inline constexpr const char *kTitlePlaylist[]={
    "/audio/streams/castle1.s.raw",   // Castle Stronghold
};
inline constexpr size_t kTitlePlaylistSize=sizeof(kTitlePlaylist)/sizeof(kTitlePlaylist[0]);

inline bool title_theme_read(const std::string &disk,std::vector<int16_t> &pcm,size_t track=0) {
    const auto image=FsysDisk::open_shared(disk);
    const auto bytes=image->read_file(kTitlePlaylist[track%kTitlePlaylistSize]);
    const auto disc=music_track_samples(".s.raw",bytes.data(),bytes.size());
    if(disc.size()<2u*size_t(remaster::kTrackRate))return false;
    float scale=1;   // 2 (half scale), part of kTitleThemeNormal
    const unsigned threads=std::clamp(std::thread::hardware_concurrency()/2,1u,6u);
    pcm=remaster::render_track(disc.data(),disc.size()/2,kTitleThemeRate,threads,scale,
                               host_audio_enhancement().music==AudioEnhanceOptions::Music::Original);
    return true;
}

}
