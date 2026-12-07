#pragma once
// Music and voice processing for the stems (docs/audio/STEMS.md). All filters are generated from formulas; nothing
// derived from game data is stored. Everything runs at the device rate after the stems have been resampled, on
// interleaved or paired L/R floats, one sample at a time.
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>

namespace gdl::stemdsp {

constexpr double kPi = 3.14159265358979323846;

// RBJ cookbook biquad with two channels of state.
struct Biquad {
    float b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0;
    std::array<float, 2> z1{}, z2{};
    void set(double nb0, double nb1, double nb2, double na0, double na1, double na2) {
        b0 = float(nb0 / na0); b1 = float(nb1 / na0); b2 = float(nb2 / na0); a1 = float(na1 / na0); a2 = float(na2 / na0);
    }
    void highpass(double hz, double fs, double q = 0.7071) {
        const double w = 2 * kPi * hz / fs, c = std::cos(w), al = std::sin(w) / (2 * q);
        set((1 + c) / 2, -(1 + c), (1 + c) / 2, 1 + al, -2 * c, 1 - al);
    }
    void lowpass(double hz, double fs, double q = 0.7071) {
        const double w = 2 * kPi * hz / fs, c = std::cos(w), al = std::sin(w) / (2 * q);
        set((1 - c) / 2, 1 - c, (1 - c) / 2, 1 + al, -2 * c, 1 - al);
    }
    void bandpass(double hz, double fs, double q) {   // constant 0 dB peak gain
        const double w = 2 * kPi * hz / fs, c = std::cos(w), al = std::sin(w) / (2 * q);
        set(al, 0, -al, 1 + al, -2 * c, 1 - al);
    }
    void peaking(double hz, double fs, double q, double gain_db) {
        const double a = std::pow(10.0, gain_db / 40), w = 2 * kPi * hz / fs, c = std::cos(w), al = std::sin(w) / (2 * q);
        set(1 + al * a, -2 * c, 1 - al * a, 1 + al / a, -2 * c, 1 - al / a);
    }
    void highshelf(double hz, double fs, double gain_db, double slope = 1.0) {
        const double a = std::pow(10.0, gain_db / 40), w = 2 * kPi * hz / fs, c = std::cos(w), s = std::sin(w);
        const double al = s / 2 * std::sqrt((a + 1 / a) * (1 / slope - 1) + 2), r = 2 * std::sqrt(a) * al;
        set(a * ((a + 1) + (a - 1) * c + r), -2 * a * ((a - 1) + (a + 1) * c), a * ((a + 1) + (a - 1) * c - r),
            (a + 1) - (a - 1) * c + r, 2 * ((a - 1) - (a + 1) * c), (a + 1) - (a - 1) * c - r);
    }
    float run(unsigned ch, float x) {
        const float y = b0 * x + z1[ch];
        z1[ch] = b1 * x - a1 * y + z2[ch];
        z2[ch] = b2 * x - a2 * y;
        return y;
    }
    void clear() { z1.fill(0); z2.fill(0); }
};

struct OnePole {   // y += a (x - y), per channel
    float a = 1; std::array<float, 2> y{};
    void lowpass(double hz, double fs) { a = float(1 - std::exp(-2 * kPi * hz / fs)); }
    float lp(unsigned ch, float x) { y[ch] += a * (x - y[ch]); return y[ch]; }
    float hp(unsigned ch, float x) { return x - lp(ch, x); }
    void clear() { y.fill(0); }
};

inline float db_to_gain(float db) { return std::exp2f(db * 0.16609640474436812f); }
inline float gain_to_db(float g) { return 6.020599913279624f * std::log2f(g + 1e-12f); }

// Music: DC block, optional spectral band replication ("air"), gentle widening, bass kept central.
class MusicChain {
public:
    void setup(double fs, bool air, bool widen) {
        fs_ = fs; air_ = air; widen_ = widen;
        // Band replication: the 8.2-15.6 kHz band is shifted up by 7.8 kHz (single sideband by ring modulation and a
        // 16 kHz high-pass), which lands it on 16.0-23.4 kHz, below the device Nyquist, with no aliasing.
        band_hp_.highpass(8200, fs); band_lp_.lowpass(15600, fs, 0.6);
        for (auto &b : post_) b.highpass(15800, fs, 0.7071);
        carrier_step_ = 2 * kPi * 7800.0 / fs;
        cos_step_ = std::cos(carrier_step_);
        sin_step_ = std::sin(carrier_step_);
        cr_ = 1.0; ci_ = 0.0; osc_n_ = 0;
        env_a_ = float(1 - std::exp(-1 / (0.02 * fs)));
        side_hp_.lowpass(280, fs); bass_lp_.lowpass(140, fs);
        dc_r_ = float(1 - 2 * kPi * 4.0 / fs);
    }
    void run(float &l, float &r) {
        // DC blocker
        float x[2] = {l, r};
        for (unsigned c = 0; c < 2; ++c) {
            const float y = x[c] - dc_x_[c] + dc_r_ * dc_y_[c];
            dc_x_[c] = x[c]; dc_y_[c] = y; x[c] = y;
        }
        float out[2] = {x[0], x[1]};
        if (air_) {
            const float carrier = float(cr_) * 2.0f;
            const double nc = cr_ * cos_step_ - ci_ * sin_step_;
            ci_ = cr_ * sin_step_ + ci_ * cos_step_;
            cr_ = nc;
            if ((++osc_n_ & 4095u) == 0u) {
                const double inv = 1.0 / std::sqrt(cr_ * cr_ + ci_ * ci_);
                cr_ *= inv; ci_ *= inv;
            }
            for (unsigned c = 0; c < 2; ++c) {
                const float band = band_lp_.run(c, band_hp_.run(c, x[c]));
                const float shifted = post_[c].run(0, band * carrier);
                out[c] += shifted * kAirGain;
            }
        }
        if (widen_) {
            const float mid = 0.5f * (out[0] + out[1]), side = 0.5f * (out[0] - out[1]);
            // side +2.9 dB above 280 Hz, below 140 Hz the side signal is removed (bass stays central and tight)
            float s = side + 0.4f * side_hp_.hp(0, side);
            s -= bass_lp_.lp(1, s);
            out[0] = mid + s; out[1] = mid - s;
        }
        l = out[0]; r = out[1];
    }
    static constexpr float kAirGain = 0.040f;   // -28 dB re the source band
private:
    double fs_ = 48000; bool air_ = false, widen_ = false;
    Biquad band_hp_, band_lp_;
    std::array<Biquad, 2> post_;
    OnePole side_hp_, bass_lp_;
    double carrier_step_ = 0, cos_step_ = 1, sin_step_ = 0, cr_ = 1, ci_ = 0;
    uint32_t osc_n_ = 0;
    float env_a_ = 0, dc_r_ = 0.9995f;
    std::array<float, 2> dc_x_{}, dc_y_{};
};

// Voice: rumble high-pass, presence and mud EQ, split-band de-esser, gentle level-matching compressor.
class VoiceChain {
public:
    void setup(double fs) {
        fs_ = fs;
        hp_.highpass(80, fs); mud_.peaking(320, fs, 1.2, -1.5); presence_.peaking(3200, fs, 1.0, 2.0); air_.highshelf(9000, fs, 1.5);
        ess_bp_.bandpass(7000, fs, 1.4);
        ess_att_ = float(1 - std::exp(-1 / (0.001 * fs))); ess_rel_ = float(1 - std::exp(-1 / (0.060 * fs)));
        comp_att_ = float(1 - std::exp(-1 / (0.010 * fs))); comp_rel_ = float(1 - std::exp(-1 / (0.250 * fs)));
        ess_env_ = 0; comp_env_db_ = -120;
    }
    void run(float &l, float &r) {
        float x[2] = {l, r};
        for (unsigned c = 0; c < 2; ++c) x[c] = air_.run(c, presence_.run(c, mud_.run(c, hp_.run(c, x[c]))));
        // De-esser: the 7 kHz band energy above -34 dBFS is turned down 4:1 (only that band is touched).
        float band[2] = {ess_bp_.run(0, x[0]), ess_bp_.run(1, x[1])};
        const float level = std::max(std::abs(band[0]), std::abs(band[1]));
        ess_env_ += (level > ess_env_ ? ess_att_ : ess_rel_) * (level - ess_env_);
        if (ess_env_ > kEssThresholdLin) {
            const float db = gain_to_db(ess_env_);
            const float cut = (db - kEssThreshold) * (1.0f - 1.0f / 4.0f);
            const float keep = 1.0f - db_to_gain(-cut);   // fraction of the band removed
            x[0] -= keep * band[0];
            x[1] -= keep * band[1];
        }
        // Level matching: 2:1 above -32 dBFS (soft knee 6 dB), +2.5 dB make-up (quiet lines come up, loud ones stay).
        const float peak = std::max(std::abs(x[0]), std::abs(x[1]));
        const float pd = gain_to_db(peak);
        comp_env_db_ += (pd > comp_env_db_ ? comp_att_ : comp_rel_) * (pd - comp_env_db_);
        const float over = comp_env_db_ - kCompThreshold;
        float red = 0;
        if (2 * over >= kKnee) red = over * (1.0f / 2.0f - 1.0f);
        else if (2 * over > -kKnee) { const float t = over + kKnee / 2; red = (0.5f - 1.0f) * t * t / (2 * kKnee); }
        const float g = db_to_gain(red + kMakeupDb);
        l = x[0] * g; r = x[1] * g;
        level_ = std::max(std::abs(l), std::abs(r));
    }
    float last_level() const { return level_; }
    static constexpr float kEssThreshold = -34.0f, kEssThresholdLin = 0.019952623f, kCompThreshold = -32.0f, kKnee = 6.0f, kMakeupDb = 2.5f;
private:
    double fs_ = 48000;
    Biquad hp_, mud_, presence_, air_, ess_bp_;
    float ess_att_ = 0, ess_rel_ = 0, ess_env_ = 0, comp_att_ = 0, comp_rel_ = 0, comp_env_db_ = -120, level_ = 0;
};

// Ducker: music gain follows the voice stem's level; narrator lines duck to the full depth, character voices a third of it.
class Ducker {
public:
    void setup(double fs, float depth_db) {
        depth_db_ = depth_db;
        att_ = float(1 - std::exp(-1 / (0.025 * fs))); rel_ = float(1 - std::exp(-1 / (0.800 * fs)));
        env_att_ = float(1 - std::exp(-1 / (0.005 * fs))); env_rel_ = float(1 - std::exp(-1 / (0.120 * fs)));
        gain_db_ = 0; env_ = 0;
    }
    // voice_level: |voice| of this sample; narrator: a narrator line was started recently (full depth), otherwise
    // character voices (grunts, shouts) only dip the music a third as far.
    float run(float voice_level, bool narrator) {
        env_ += (voice_level > env_ ? env_att_ : env_rel_) * (voice_level - env_);
        const bool active = env_ > kThreshold;
        const float target = active ? depth_db_ * (narrator ? 1.0f : 0.33f) : 0.0f;
        gain_db_ += (target < gain_db_ ? att_ : rel_) * (target - gain_db_);
        if (!active && gain_db_ > -1e-4f) { gain_db_ = 0.0f; return 1.0f; }
        return db_to_gain(gain_db_);
    }
    float current_db() const { return gain_db_; }
    static constexpr float kThreshold = 0.0032f;   // -50 dBFS
private:
    float depth_db_ = -4.5f, att_ = 0, rel_ = 0, env_att_ = 0, env_rel_ = 0, gain_db_ = 0, env_ = 0;
};

}  // namespace gdl::stemdsp
