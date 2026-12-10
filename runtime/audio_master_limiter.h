#pragma once
// Final output stage of the host sound path: a look-ahead, true-peak-aware, channel-linked brickwall limiter.
//
// Everything that reaches the audio device (the arcade DCS stream, the HD sound engine, the title theme, the menu
// sounds) is summed into one buffer by the master bus (audio_master_bus.h) and passes through this limiter last, so the
// device never sees a sample above the ceiling (-1 dBFS): SDL's own mixer hard-clamps at full scale, and independently
// limited layers add up past it.
//
//  * Detector: the sample peak and the 8x-oversampled peak (the seven points 1/8 .. 7/8 of the way between two samples, a
//    32-tap Hann-windowed sinc each) over all channels, so the gain also covers what the DAC reconstructs. Frames whose
//    neighbourhood cannot reach the ceiling even at the filters' worst-case gain skip the interpolation (cheap quiet path).
//  * Gain: the minimum of the needed gain over the look-ahead window, averaged over the same window (a linear ramp down
//    that is complete when the peak is output: instant attack as seen at the peak, no overshoot, no click), then a one-pole
//    release. One gain for all channels (stereo image and surround balance never shift).
//  * Transparent below the ceiling: gain is exactly 1.0f (the output is the input delayed by latency_frames(), bit for
//    bit). After a limiting event the release snaps to exactly 1.0 once it is within 1e-4 (0.0009 dB).
//  * Safety: NaN/inf input becomes 0, huge values are bounded before the gain is computed, and the output is finally
//    clamped to +-ceiling (never engages unless float rounding overshoots by one ulp).
// Real-time safe: no allocation after configure(), no locks, no I/O.
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace gdl {

class MasterLimiter {
public:
    static constexpr float kCeiling = 0.8912509381f;   // -1.0 dBFS
    struct Stats {
        uint64_t frames = 0, engaged_frames = 0, sanitized = 0, clamped = 0;
        float peak_in = 0, peak_out = 0, max_reduction_db = 0;   // max_reduction_db <= 0
    };

    MasterLimiter() { configure(2, 48000.0); }

    // channels: interleaved channel count; rate: device rate. Resets all state (call when the device format changes).
    void configure(unsigned channels, double rate, float ceiling = kCeiling, double look_ms = 1.5, double release_ms = 80.0) {
        c_ = std::clamp(channels, 1u, 16u);
        ceiling_ = ceiling;
        box_ = std::clamp(unsigned(std::lround(look_ms * 0.001 * rate)), 8u, 2048u);
        delay_ = box_ + kDetectLag - 1;   // see process(): output frame j = newest need index - (box-1), need lags input by kDetectLag
        l1_ = 1.0f;
        for (int p = 0; p < kPhases; ++p) {   // windowed-sinc rows for the points (p+1)/8 after a sample, taps at frames -15 .. +16 of it
            double sum = 0, row[kTaps];
            for (int m = 0; m < kTaps; ++m) {
                const double t = double(m - (kTaps / 2 - 1)) - 0.125 * (p + 1);
                row[m] = (std::fabs(t) < 1e-12 ? 1.0 : std::sin(3.14159265358979323846 * t) / (3.14159265358979323846 * t)) *
                         (0.5 + 0.5 * std::cos(3.14159265358979323846 * t / (0.5 * kTaps + 0.5)));
                sum += row[m];
            }
            double l1 = 0;
            for (int m = 0; m < kTaps; ++m) { kern_[p][m] = float(row[m] / sum); l1 += std::fabs(row[m] / sum); }
            l1_ = std::max(l1_, float(l1) * 1.0001f);
        }
        inv_box_ = 1.0 / double(box_);
        release_ = 1.0 - std::exp(-1.0 / (std::max(release_ms, 1.0) * 0.001 * std::max(rate, 8000.0)));
        size_t ring = 64;
        while (ring < size_t(delay_) + 2) ring <<= 1;
        mask_ = ring - 1;
        hist_.assign(ring * c_, 0.0f);
        size_t q = 8;
        while (q < size_t(box_) + 2) q <<= 1;
        qmask_ = q - 1;
        minq_.assign(q, {0, 1.0f});
        boxv_.assign(box_, 1.0f);
        reset_state();
        stats_ = Stats();
    }
    // Input to output delay in frames (the look-ahead); the signal is otherwise untouched while below the ceiling.
    unsigned latency_frames() const { return delay_; }
    unsigned channels() const { return c_; }
    float ceiling() const { return ceiling_; }
    const Stats &stats() const { return stats_; }
    float current_gain() const { return float(env_); }
    void reset() { reset_state(); std::fill(hist_.begin(), hist_.end(), 0.0f); }

    // In place on interleaved samples.
    void process(float *x, size_t frames) {
        const unsigned C = c_;
        for (size_t f = 0; f < frames; ++f, x += C) {
            // 1. Capture the input frame (sanitised) into the history ring.
            float *in = &hist_[(t_ & mask_) * C];
            float pk_in = 0.0f;
            for (unsigned c = 0; c < C; ++c) {
                float v = x[c];
                if (!(std::fabs(v) <= kInputBound)) {   // NaN, inf or absurd
                    ++stats_.sanitized;
                    v = (v == v && std::fabs(v) != INFINITY) ? std::copysign(kInputBound, v) : 0.0f;
                }
                in[c] = v;
                pk_in = std::max(pk_in, std::fabs(v));
            }
            stats_.peak_in = std::max(stats_.peak_in, pk_in);
            // 2. True-peak need of frame k = t - kDetectLag: the sample itself and the seven points between its predecessor
            //    and it (the taps need frames k-16 .. k+15 = t-31 .. t; before enough history exists these are zeros).
            float peak = 0.0f;
            if (t_ >= kDetectLag) {
                const uint64_t k = t_ - kDetectLag;
                const float *xk = &hist_[(k & mask_) * C];
                for (unsigned c = 0; c < C; ++c) {
                    peak = std::max(peak, std::fabs(xk[c]));
                    float win[kTaps], wmax = 0.0f;
                    for (int m = 0; m < kTaps; ++m) {
                        win[m] = hist_[((k + uint64_t(m) - kTaps / 2 + (mask_ + 1)) & mask_) * C + c];
                        wmax = std::max(wmax, std::fabs(win[m]));
                    }
                    if (wmax * l1_ <= ceiling_) continue;   // nothing between these samples can exceed the ceiling
                    for (int p = 0; p < kPhases; ++p) {
                        float v = 0.0f;
                        for (int m = 0; m < kTaps; ++m) v += kern_[p][m] * win[m];
                        peak = std::max(peak, std::fabs(v));
                    }
                }
            }
            const float need = peak > ceiling_ ? ceiling_ / peak : 1.0f;
            // 3. Minimum over the last box_ needs (monotonic queue), then their average (the smoothing ramp).
            while (qtail_ != qhead_ && minq_[(qtail_ - 1) & qmask_].second >= need) --qtail_;
            minq_[qtail_ & qmask_] = {t_, need};
            ++qtail_;
            while (qhead_ != qtail_ && minq_[qhead_ & qmask_].first + box_ <= t_) ++qhead_;
            const float held = minq_[qhead_ & qmask_].second;
            float smooth;
            if (held >= 1.0f) {
                if (ones_ < box_) ++ones_;
                if (ones_ >= box_) box_sum_ = double(box_);   // an all-ones window: exact, drift-free
            } else {
                ones_ = 0;
            }
            box_sum_ += double(held) - double(boxv_[bw_]);
            boxv_[bw_] = held;
            if (++bw_ == box_) bw_ = 0;
            smooth = ones_ >= box_ ? 1.0f : std::min(1.0f, float(box_sum_ * inv_box_));
            // 4. Release towards unity, never above what the window demands.
            env_ = std::min(double(smooth), env_ + (1.0 - env_) * release_);
            if (smooth >= 1.0f && env_ > 0.9999) env_ = 1.0;
            // 5. Output the frame delayed by delay_, scaled, with the final safety clamp.
            const float *out_src = &hist_[((t_ - std::min<uint64_t>(t_, delay_) ) & mask_) * C];
            const bool have = t_ >= delay_;
            const float g = float(env_);
            float pk_out = 0.0f;
            for (unsigned c = 0; c < C; ++c) {
                float y = have ? out_src[c] * g : 0.0f;
                if (y > ceiling_) { y = ceiling_; ++stats_.clamped; }
                else if (y < -ceiling_) { y = -ceiling_; ++stats_.clamped; }
                x[c] = y;
                pk_out = std::max(pk_out, std::fabs(y));
            }
            stats_.peak_out = std::max(stats_.peak_out, pk_out);
            if (g < 1.0f) {
                ++stats_.engaged_frames;
                stats_.max_reduction_db = std::min(stats_.max_reduction_db, 20.0f * std::log10(std::max(g, 1e-6f)));
            }
            ++stats_.frames;
            ++t_;
        }
    }

private:
    static constexpr float kInputBound = 1.0e3f;
    static constexpr int kTaps = 32;
    static constexpr unsigned kDetectLag = kTaps / 2 - 1;
    static constexpr int kPhases = 7;
    float kern_[kPhases][kTaps] = {};
    float l1_ = 1.5f;
    void reset_state() {
        t_ = 0; qhead_ = qtail_ = 0; bw_ = 0; ones_ = box_; box_sum_ = double(box_); env_ = 1.0;
        std::fill(boxv_.begin(), boxv_.end(), 1.0f);
        std::fill(minq_.begin(), minq_.end(), std::pair<uint64_t, float>{0, 1.0f});
    }
    unsigned c_ = 2, box_ = 72, delay_ = 74;
    float ceiling_ = kCeiling;
    double release_ = 0.0, env_ = 1.0;   // double: a float release stalls just below 1.0 (the step falls under its resolution)
    double inv_box_ = 1.0 / 72.0, box_sum_ = 72.0;
    std::vector<float> hist_;
    size_t mask_ = 31;
    std::vector<std::pair<uint64_t, float>> minq_;
    size_t qhead_ = 0, qtail_ = 0, qmask_ = 7;
    std::vector<float> boxv_;
    unsigned bw_ = 0, ones_ = 72;
    uint64_t t_ = 0;
    Stats stats_;
};

}  // namespace gdl
