#pragma once
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <vector>

namespace gdl {

// Fade a live stream into a gap over four milliseconds. With no previous
// sample (startup or a continuing gap), queue only silence.
inline void audio_cushion(float* out, size_t frames, unsigned channels, unsigned rate, const float* last) {
    std::fill_n(out, frames * channels, 0.0f);
    if (!last) return;
    const size_t fade = std::min<size_t>(frames, rate / 250);
    for (size_t f = 0; f < fade; ++f) {
        const float u = float(f + 1) / float(fade + 1);
        const float k = 0.5f + 0.5f * std::cos(3.14159265358979323846f * u);
        for (unsigned c = 0; c < channels; ++c) out[f * channels + c] = last[c] * k;
    }
}

// Feeder-thread playback only. A short waveform-similarity overlap can buy
// time for a late producer without changing the pitch of the whole mix.
// All channels use the same splice point, including surround and LFE.
class AudioRecovery {
    std::vector<float> history_, output_;
    double credit_ = 0;
public:
    void reset() { history_.clear(); credit_ = 0; }

    // Keep the normal path bit-identical. Below 65 ms, allow at most one
    // extra frame for every three input frames, with a bounded initial burst.
    size_t extend(const float*& input, size_t frames, unsigned channels, unsigned rate, double queue_ms) {
        const size_t shortest = rate / 125, longest = rate / 50;
        const size_t overlap = std::min<size_t>(frames, rate / 250);
        const size_t limit = longest * channels;
        credit_ = std::min<double>(longest, credit_ + frames / 3.0);
        size_t lag = 0;
        if (queue_ms < 65 && overlap >= rate / 500 && credit_ >= shortest && history_.size() == limit) {
            const size_t end = static_cast<size_t>(credit_);
            // Match the start of this block to a recent period. Score every
            // candidate at about 12 kHz, refining the lag at full sample rate.
            const size_t stride = std::max(1u, rate / 12000);
            double best = 1e100;
            for (size_t n = shortest; n <= end; ++n) {
                const float* past = history_.data() + limit - n * channels;
                double error = 0;
                for (size_t f = 0; f < overlap; f += stride) {
                    for (unsigned c = 0; c < channels; ++c) {
                        const double d = input[f * channels + c] - past[f * channels + c];
                        error += d * d;
                    }
                    if (error >= best) break;
                }
                if (error < best) { best = error; lag = n; }
            }
        }
        if (lag) {
            output_.assign(history_.end() - lag * channels, history_.end());
            output_.insert(output_.end(), input, input + frames * channels);
            for (size_t f = 0; f < overlap; ++f) {
                const float t = float(f) / float(overlap - 1);
                const float w = t * t * (3.0f - 2.0f * t);
                for (unsigned c = 0; c < channels; ++c) {
                    const size_t i = f * channels + c;
                    output_[i] = input[i] + w * (output_[i] - input[i]);
                }
            }
            credit_ -= lag;
        }
        // Only original PCM enters the history. Never loop a synthesized tail.
        const size_t count = frames * channels;
        if (count >= limit) history_.assign(input + count - limit, input + count);
        else {
            if (history_.size() + count > limit)
                history_.erase(history_.begin(), history_.begin() + (history_.size() + count - limit));
            history_.insert(history_.end(), input, input + count);
        }
        if (lag) input = output_.data();
        return frames + lag;
    }
};
} // namespace gdl
