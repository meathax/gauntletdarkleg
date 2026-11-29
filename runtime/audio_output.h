#pragma once
#include "output_paths.h"
#include <cstddef>
#include <cstdint>
#include <fstream>
#include <string>
#include <vector>

namespace gdl {
struct HostAudioRate { unsigned nominal_hz; float frequency_ratio; };
HostAudioRate host_audio_rate(uint32_t numerator,uint32_t denominator);
// Vegas wiring is DCS channel0=RIGHT and channel1=LEFT. Host stereo is L,R.
std::vector<float> vegas_pcm_to_stereo(const int16_t *samples,size_t frames);

// Host playback level (PC presentation only; never applied to PcmCapture,
// the emulated board or audio.gdlpcm). The arcade DCS output at default game
// volume peaks around -20 dBFS because the cabinet amplifier supplies the
// loudness; a PC needs makeup gain. host_pcm_to_stereo = vegas_pcm_to_stereo,
// then makeup gain, then a peak limiter (instant attack, 200 ms release,
// ceiling -1 dBFS) so the boosted signal never clips. Gain 0 dB is the exact
// unity conversion. The setter, level diagnostics and processing state are
// synchronized for the platform callback and diagnostic/reporting threads.
constexpr float kDefaultHostOutputGainDb=12.0f,kMaxHostOutputGainDb=24.0f;
void set_host_output_gain_db(float db);   // clamped to 0..kMaxHostOutputGainDb
float host_output_gain_db();
struct HostOutputLevelStats { uint64_t frames=0,limited_frames=0; float peak_in=0,peak_out=0; };
HostOutputLevelStats host_output_level_stats();
std::vector<float> host_pcm_to_stereo(const int16_t *samples,size_t frames,double source_rate_hz);
// The same conversion, contact sounds and input statistics without the makeup
// gain and limiter, for the enhancement chain (audio_enhance.h), which applies
// the gain itself and limits after its own processing.
std::vector<float> host_pcm_to_stereo_unity(const int16_t *samples,size_t frames,double source_rate_hz);

class PcmCapture {
public:
    PcmCapture(const std::string &path,uint64_t frame_limit,const OutputPathGuard *plan=nullptr);
    void write(const int16_t *samples,size_t frames,uint32_t hz_numerator,uint32_t hz_denominator);
    void finish();
    uint64_t frames() const {return frames_;}
    uint64_t records() const {return records_;}
private:
    void put32(uint32_t value);
    std::ofstream output_;
    uint64_t frame_limit_,frames_=0,records_=0;
    bool finished_=false;
};
}
