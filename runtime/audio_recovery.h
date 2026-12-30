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
    double credit_ = 0, period_ms_ = 0;
    bool rebuilding_ = false, bridged_ = false;

    // Search backwards from the reference window. Only original samples
    // enter history, including when another stall follows immediately.
    size_t match(const float* input, size_t overlap, unsigned channels, unsigned rate,
                 const float* end, size_t first, size_t last) const {
        const size_t stride = std::max(1u, rate / 12000);
        double best = 1e100;
        size_t lag = 0;
        for (size_t n = first; n <= last; ++n) {
            const float* past = end - n * channels;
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
        return lag;
    }
public:
    void reset() { history_.clear(); credit_ = 0; rebuilding_ = bridged_ = false; }

    // Opt in on Linux, where a single device read can exceed the old
    // 15 ms low-water mark. Leave a feeder poll and scheduling margin.
    void set_period_ms(double ms) { period_ms_ = std::clamp(ms, 1.0, 50.0); }
    double low_water_ms() const { return std::max(15.0, period_ms_ + 8.0); }
    int stall_check_ms() const { return period_ms_ ? 20 : 45; }

    // No incoming block to overlap during a render hitch. Append at most
    // one matched 20-36 ms period, ending at the original last sample so
    // the next real block joins normally. Never repeat it while idle.
    size_t bridge(float* out, unsigned channels, unsigned rate) {
        const size_t shortest = rate / 50, overlap = rate / 250;
        if (!period_ms_ || bridged_ || credit_ < shortest ||
            history_.size() != 2 * shortest * channels) return 0;
        const float* end = history_.data() + history_.size();
        const float* tail = end - overlap * channels;
        const size_t lag = match(tail, overlap, channels, rate, tail, shortest,
                                 std::min<size_t>(size_t(credit_), 2 * shortest - overlap));
        if (!lag) return 0;
        std::copy_n(end - lag * channels, lag * channels, out);
        // Ease into the matched period rather than stepping at a noisy seam.
        const size_t fade = rate / 1000;
        for (size_t f = 0; f < fade; ++f) {
            const float t = float(f) / float(fade);
            const float w = t * t * (3.0f - 2.0f * t);
            for (unsigned c = 0; c < channels; ++c) {
                float& v = out[f * channels + c];
                const float last = (end - channels)[c];
                v = last + w * (v - last);
            }
        }
        credit_ -= lag;
        bridged_ = rebuilding_ = true;
        return lag;
    }

    // Normal playback is unchanged. Once a queue falls below 65 ms, rebuild
    // enough to survive another frame stall plus a full device read.
    size_t extend(const float*& input, size_t frames, unsigned channels, unsigned rate, double queue_ms) {
        const size_t shortest = rate / 125, longest = rate / 50;
        const size_t overlap = std::min<size_t>(frames, rate / 250);
        const size_t capacity = period_ms_ ? 2 * longest : longest;
        const size_t limit = capacity * channels;
        bridged_ = false;
        if (queue_ms < 65) rebuilding_ = true;
        else if (!period_ms_ || queue_ms >= std::min(110.0, 85.0 + period_ms_)) rebuilding_ = false;
        // A third extra covers 75% game speed. Only when less than 50 ms
        // remains, allow up to one extra frame per real frame. Each splice
        // is still limited to 20 ms, using only the original waveform.
        const double divisor = !period_ms_ || queue_ms >= 65 ? 3.0 : queue_ms >= 50 ? 2.0 : 1.0;
        credit_ = std::min<double>(capacity, credit_ + frames / divisor);
        size_t lag = 0;
        if (rebuilding_ && overlap >= rate / 500 && credit_ >= shortest && history_.size() >= longest * channels)
            lag = match(input, overlap, channels, rate, history_.data() + history_.size(),
                        shortest, std::min(longest, size_t(credit_)));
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
