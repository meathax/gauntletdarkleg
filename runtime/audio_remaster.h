#pragma once
// Music remaster (docs/audio/REMASTER.md).
//
// The game's level music lies on the player's own disk as 16-bit PCM at full level. The sound board plays it about 29 dB
// down and rounds the result to 16 bits, so the host only ever saw a coarse copy. Here the host reads the same file,
// remasters it for the output rate (tonal balance measured per track, rebuilt top octave and sub bass, wider image,
// livelier attacks) and plays it in the place of the board's copy, locked to the sample to what the board plays and at
// the volume the board gives it. The board, captures, saves and replays never see any of this. Nothing is stored or
// shipped: every track is made in memory from the player's disk while it plays.
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace gdl {
namespace remaster {

constexpr double kTrackRate = 31250.0;

// What one track needs, measured over the whole of it (deterministic: same track and rate, same plan).
struct Plan {
    unsigned rate = 48000;                    // output rate
    unsigned up = 192, down = 125;            // rate / 31250 in lowest terms
    size_t frames = 0, out_frames = 0;        // source and output length
    unsigned fft = 2048;                      // block size of the spectral stage at the output rate
    std::vector<float> kernel;                // polyphase interpolator (up phases)
    std::vector<float> eq, fill, side_gain;   // per bin: balance, share of the octave-up copy, gain of the side signal
    std::vector<float> spread_re, spread_im;  // per bin: decorrelated part of the middle that goes to the sides
    std::vector<float> sub;                   // rebuilt sub bass at 31250 / 16 Hz, final level
    float clip_level = 2.0f;                  // samples at or above it are clipped peaks (2: the track has none)
    float gain = 1.0f;                        // loudness match to the original
    float lift = 1.0f;                        // share of the attack lift (0: none)
};
// `plain`: rate conversion only.
Plan analyse(const int16_t *stereo, size_t frames, unsigned out_rate, bool plain = false);

// Output frames [begin, begin + count) as interleaved stereo at unity scale (peaks may pass 1.0). The track is taken as
// a loop. Any split into ranges gives the same sound: each range runs its own lead-in.
void render(const int16_t *stereo, const Plan &plan, size_t begin, size_t count, float *out);

// A whole track at out_rate on up to `threads` threads, 16-bit; `scale` receives the gain that restores unity scale.
std::vector<int16_t> render_track(const int16_t *stereo, size_t frames, unsigned out_rate, unsigned threads, float &scale, bool plain = false);

}  // namespace remaster

// The stream file the game is playing ("sky2a.s.raw"; empty: none) and how to read it (interleaved stereo at 31,250 Hz).
// The simulation thread names the track; the loader runs on the remaster thread.
void set_host_music_track(const char *file_name);
std::string host_music_track();
using MusicTrackLoader = std::function<std::vector<int16_t>(const std::string &file_name)>;
void set_host_music_loader(MusicTrackLoader loader);
// Samples of a stream file: "x.s.raw" is stereo, "x.raw" mono.
std::vector<int16_t> music_track_samples(const std::string &file_name, const uint8_t *bytes, size_t size);

// Follows the board's music stem and puts the remastered track in its place. Owned by the audio thread; one background
// thread reads, measures, renders ahead and finds the position in the track.
class MusicRestorer {
public:
    MusicRestorer();
    ~MusicRestorer();
    MusicRestorer(const MusicRestorer &) = delete;
    MusicRestorer &operator=(const MusicRestorer &) = delete;
    // One block of the music stem (interleaved, unity scale, at 31,250 Hz). What the remastered track replaces is taken
    // out of it; anything else in the stem (shop and map music, other voices) stays in for the caller to play.
    void take(float *stem, size_t frames, unsigned out_rate);
    // Adds `frames` output frames of the remastered track. `lead`: source samples from the first sample of the block
    // last given to take() to the first output frame (negative: the resampler's delay).
    void add(float *left, float *right, size_t frames, double lead);
    void reset();   // the stream was cut: find the position again
    struct Stats { uint64_t searches = 0, locks = 0, losses = 0, blocks = 0, replaced = 0; float match = 0; bool locked = false; };
    Stats stats() const;
    bool wait_idle(double seconds) const;   // tools and tests: until the background thread has nothing left to do
private:
    struct Impl;
    std::unique_ptr<Impl> impl;
};

// The session's MusicRestorer at its last block, for the log at exit (any thread).
struct HostMusicStats { uint64_t blocks = 0, replaced = 0, locks = 0, losses = 0; };
HostMusicStats host_music_stats();

}  // namespace gdl
