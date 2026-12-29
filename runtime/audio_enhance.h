#pragma once
// Host-only audio enhancement (docs/AUDIO_ENHANCEMENTS.md).
//
// Runs on the PC playback path after the DCS samples have been written to any
// PcmCapture (audio.gdlpcm), so captures, the emulated board and the replay
// gate never see it. With every option at its default the platform does not
// call this code at all and the host stream is byte-identical to the
// unenhanced build. All filters and room responses are generated from
// formulas at start-up; nothing derived from game data is stored or shipped.
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace gdl {

struct AudioEnhanceOptions {
    enum class Resampler : uint8_t { Standard, HighQuality };          // SDL's 12-tap / 128-tap polyphase Kaiser sinc
    enum class Dynamics : uint8_t { Full, Tv, Night };                 // Full = the original limiter only
    enum class Spatial : uint8_t { Stereo, Wide, Headphones, Surround51, Surround71 };
    enum class Reverb : uint8_t { Off, Subtle, Realm };
    // Music and voice stems (docs/audio/STEMS.md): the DCS board is run a second time per stem so music and voices can
    // be treated apart from the effects. Original = arcade-exact (no shadow board runs, nothing here is invoked).
    enum class Music : uint8_t { Original, Enhanced };
    enum class Voice : uint8_t { Original, Enhanced };
    enum class Ducking : uint8_t { Off, On };
    // The board's effects (the mix without music and voices): fuller body, rebuilt top octave, a little room.
    enum class Effects : uint8_t { Original, Enhanced };
    Resampler resampler = Resampler::Standard;
    Dynamics dynamics = Dynamics::Full;
    Spatial spatial = Spatial::Stereo;
    Reverb reverb = Reverb::Off;
    Music music = Music::Original;
    Voice voice = Voice::Original;
    Ducking ducking = Ducking::Off;
    Effects effects = Effects::Original;
    // The effects can only be told apart from the rest once both stems run, so they ask for them too.
    bool wants_music_stem() const { return music != Music::Original || effects != Effects::Original; }
    bool wants_voice_stem() const { return voice != Voice::Original || effects != Effects::Original; }
    bool stems() const { return wants_music_stem() || wants_voice_stem(); }
    bool active() const {
        return resampler != Resampler::Standard || dynamics != Dynamics::Full || spatial != Spatial::Stereo || reverb != Reverb::Off ||
               stems();
    }
    bool operator==(const AudioEnhanceOptions &o) const { return pack() == o.pack(); }
    bool operator!=(const AudioEnhanceOptions &o) const { return !(*this == o); }
    // Setting strings (runtime/settings.cpp lists the same values). Unknown text throws.
    static AudioEnhanceOptions from_settings(const std::string &resampler, const std::string &dynamics,
                                             const std::string &spatial, const std::string &reverb,
                                             const std::string &music = "original", const std::string &voice = "original",
                                             const std::string &ducking = "off", const std::string &effects = "original");
    uint64_t pack() const;
    static AudioEnhanceOptions unpack(uint64_t);
};

// Process-wide selection (UI thread writes, audio thread reads).
void set_host_audio_enhancement(const AudioEnhanceOptions &options);
// Music volume (Settings > Audio > Music volume): 0..100, gain (p/100)^2 on the music stem; needs Music = enhanced
// (with the arcade mix the music cannot be told apart from the effects).
void set_host_music_volume(float percent);
AudioEnhanceOptions host_audio_enhancement();

// Acoustic character of the current level for reverb=realm. Set from the
// simulation thread from guest level state; read by the audio thread.
enum class AudioRoom : uint8_t { Unknown, OpenAir, Hall, Cavern, Chamber };
void set_host_audio_room(AudioRoom room);
AudioRoom host_audio_room();
const char *audio_room_name(AudioRoom room);

struct AudioEnhanceStats {
    uint64_t input_frames = 0, output_frames = 0, limited_frames = 0;
    double process_seconds = 0;       // wall time spent in process()
    float peak_out = 0;
    // Music remaster (audio_remaster.h): blocks played from the disk's recording, and how the position was found.
    uint64_t music_blocks = 0, music_replaced = 0, music_searches = 0, music_locks = 0, music_losses = 0;
};

// The process-wide values one block reads (voice/narrator play counters from dcs_stems.h and the realm room). The
// simulation thread snapshots them when it hands a block over, so the feeder thread that runs the chain sees exactly
// the values the simulation thread would have read at that point (platform.cpp, audio_enhance_record.h).
struct AudioEnhanceInputs {
    uint64_t voice_plays = 0, narrator_plays = 0;
    AudioRoom room = AudioRoom::Unknown;
    static AudioEnhanceInputs current();   // the live values
};

// One instance per output stream; not thread-safe (the audio thread owns it).
class AudioEnhancer {
public:
    AudioEnhancer();
    ~AudioEnhancer();
    AudioEnhancer(const AudioEnhancer &) = delete;
    AudioEnhancer &operator=(const AudioEnhancer &) = delete;
    // device_rate/device_channels: what the playback device runs at. Surround
    // modes fall back to stereo below 6 (5.1) or 8 (7.1) device channels.
    // dither_bits: 16 adds TPDF dither at that word length (integer devices);
    // 0 for float devices, where SDL performs no quantization.
    void configure(const AudioEnhanceOptions &options, unsigned device_rate, unsigned device_channels, unsigned dither_bits = 0);
    // in: interleaved L,R floats at source_rate_hz with unity scale (no host
    // gain applied). gain_db is the host makeup gain. Appends interleaved
    // output_channels() frames at output_rate(source) to out.
    void process(const float *in, size_t frames, double source_rate_hz, float gain_db, std::vector<float> &out);
    // Same, with the music and voice stems of the same block (unity-scaled interleaved L,R at the source rate; either may
    // be null). The effects are `in` minus the stems; each stem is resampled and treated on its own, then the three are
    // summed and take the common chain. With both stems null this is process().
    void process_stems(const float *in, const float *music, const float *voice, size_t frames, double source_rate_hz,
                       float gain_db, std::vector<float> &out);
    // Same, with the process-wide inputs given explicitly instead of read live (identical result for equal inputs).
    void process_stems(const float *in, const float *music, const float *voice, size_t frames, double source_rate_hz,
                       float gain_db, const AudioEnhanceInputs &inputs, std::vector<float> &out);
    unsigned output_channels() const;
    // The stream rate of the output: the device rate with the high-quality
    // resampler, otherwise the (nominal) source rate and SDL resamples.
    bool resamples() const;
    unsigned device_rate() const;
    unsigned latency_frames() const;  // added delay at the output rate
    const AudioEnhanceOptions &options() const;
    AudioEnhanceStats stats() const;
    bool wait_background(double seconds) const;   // tools and tests: until the music remaster has nothing left to do
    void reset();
private:
    struct Impl;
    Impl *impl;
};

}  // namespace gdl
