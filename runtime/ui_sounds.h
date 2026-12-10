#ifndef GDL_UI_SOUNDS_H
#define GDL_UI_SOUNDS_H
// Quiet front-end sounds (docs/pc_front_end.md, "Sounds"): a soft stone tap when the
// cursor moves, a struck bronze bell when an item is chosen, a lower muted bell for
// Back, and a bell per player when a player joins from the title. Synthesised once in
// memory (no files, nothing from the game) and played as their own streams of the master bus
// (audio_master_bus.h: one device, one final limiter for every sound), so the game's DCS audio, its capture (audio.gdlpcm) and the host pause of
// the game's stream are untouched: the sounds also play while the game is paused.
// GDL_MENU_SOUNDS=0 turns them off. UI thread only.
#include <cstddef>
#include <cstdint>
#include <vector>

namespace gdl {

// Turbo1..3: a player's turbo charged to tier 1 (rage 30), 2 (60), 3 (full), rising and heavier each tier.
enum class UiSound { Move, Select, Back, Join1, Join2, Join3, Join4, Turbo1, Turbo2, Turbo3, Count };

// The samples of one sound: 48 kHz interleaved stereo float, peak below 0.2.
std::vector<float> synthesise_ui_sound(UiSound sound);

class UiSounds {
public:
    UiSounds()=default;
    ~UiSounds();
    UiSounds(const UiSounds&)=delete;
    UiSounds &operator=(const UiSounds&)=delete;
    // Opens the device on first use (never throws); `volume` is the settings volume (0..1).
    void play(UiSound sound,float volume);
    // Releases SDL audio streams/device before SDL_Quit(). Safe to call multiple times.
    void close();
    static constexpr int kRate=48000;
private:
    bool open();
    unsigned device_=0;
    void *streams_[size_t(UiSound::Count)]={};
    std::vector<float> pcm_[size_t(UiSound::Count)];
    bool tried_=false,ok_=false;
    uint64_t last_try_ms_=0;
};

}
#endif
