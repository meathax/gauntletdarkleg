#pragma once
// Hand-off of one enhanced-audio block from the simulation thread to the host audio feeder thread (platform.cpp).
// The simulation thread does everything that reads or changes shared state (DCS sample conversion with the combat
// contact voices and level statistics, the option/device/gain/room/stem-counter snapshot); the feeder runs the
// enhancement chain (configure, resampler, effects) on that snapshot, so its output is bit-identical to running the
// same calls on the simulation thread. Records travel through gdl::SpscWordRing as 32-bit words:
//   kHeaderWords header words (word 2 is 0: a plain block's channel count is never 0), then the unity-scaled
//   interleaved stereo floats of the mix, then those of the music stem and of the voice stem when present.
#include "audio_enhance.h"
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <vector>

namespace gdl {
struct AudioEnhanceRecord {
    static constexpr size_t kHeaderWords = 20;
    static constexpr uint32_t kMusic = 1, kVoice = 2, kStems = 4;
    uint32_t frames = 0, flags = 0;
    double source_rate = 0;                 // numerator/denominator, as the chain receives it
    AudioEnhanceOptions options;
    uint32_t device_rate = 0, device_channels = 0, dither = 0;
    float gain_db = 0;
    AudioEnhanceInputs inputs;
    uint32_t nominal_hz = 0;                // the stream rate when the chain does not resample
    float frequency_ratio = 1.0f;

    size_t payload_words() const {
        return size_t(frames) * 2 * (1 + ((flags & kMusic) ? 1 : 0) + ((flags & kVoice) ? 1 : 0));
    }
    // Header + payload into `out` (cleared first).
    void encode(const float *mix, const float *music, const float *voice, std::vector<uint32_t> &out) const {
        uint32_t h[kHeaderWords] = {};
        h[0] = frames; h[1] = flags; h[2] = 0;
        std::memcpy(&h[4], &source_rate, 8);
        const uint64_t pack = options.pack();
        std::memcpy(&h[6], &pack, 8);
        h[8] = device_rate; h[9] = device_channels; h[10] = dither;
        std::memcpy(&h[11], &gain_db, 4);
        h[12] = uint32_t(inputs.room); h[13] = nominal_hz;
        std::memcpy(&h[14], &frequency_ratio, 4);
        std::memcpy(&h[16], &inputs.voice_plays, 8);
        std::memcpy(&h[18], &inputs.narrator_plays, 8);
        out.resize(kHeaderWords + payload_words());
        std::memcpy(out.data(), h, sizeof h);
        uint32_t *p = out.data() + kHeaderWords;
        const size_t words = size_t(frames) * 2;
        std::memcpy(p, mix, words * 4); p += words;
        if (flags & kMusic) { std::memcpy(p, music, words * 4); p += words; }
        if (flags & kVoice) std::memcpy(p, voice, words * 4);
    }
    static AudioEnhanceRecord decode(const uint32_t *h) {
        AudioEnhanceRecord r;
        r.frames = h[0]; r.flags = h[1];
        std::memcpy(&r.source_rate, &h[4], 8);
        uint64_t pack; std::memcpy(&pack, &h[6], 8);
        r.options = AudioEnhanceOptions::unpack(pack);
        r.device_rate = h[8]; r.device_channels = h[9]; r.dither = h[10];
        std::memcpy(&r.gain_db, &h[11], 4);
        r.inputs.room = AudioRoom(uint8_t(h[12])); r.nominal_hz = h[13];
        std::memcpy(&r.frequency_ratio, &h[14], 4);
        std::memcpy(&r.inputs.voice_plays, &h[16], 8);
        std::memcpy(&r.inputs.narrator_plays, &h[18], 8);
        return r;
    }
    // The chain exactly as Platform::submit_dcs_audio ran it on the simulation thread. payload: the words after the
    // header. out receives interleaved enhancer.output_channels() frames (cleared first).
    void run(AudioEnhancer &enhancer, const float *payload, std::vector<float> &out) const {
        enhancer.configure(options, device_rate, device_channels, dither);
        out.clear();
        const size_t words = size_t(frames) * 2;
        const float *mix = payload, *p = payload + words;
        const float *music = (flags & kMusic) ? p : nullptr;
        if (music) p += words;
        const float *voice = (flags & kVoice) ? p : nullptr;
        if (flags & kStems) enhancer.process_stems(mix, music, voice, frames, source_rate, gain_db, inputs, out);
        else enhancer.process_stems(mix, nullptr, nullptr, frames, source_rate, gain_db, inputs, out);
    }
};
}  // namespace gdl
