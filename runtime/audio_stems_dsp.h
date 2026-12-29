#pragma once
// Music, voice and effects processing for the stems (docs/audio/STEMS.md, docs/audio/REMASTER.md). All filters are generated from formulas; nothing
// derived from game data is stored. Everything runs at the device rate after the stems have been resampled, on
// interleaved or paired L/R floats, one sample at a time.
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace gdl::stemdsp {

constexpr double kPi = 3.14159265358979323846;

// RBJ cookbook biquad with two channels of state.
struct Biquad {
    float b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0;
    std::array<float, 2> z1{}, z2{};
    void set(double nb0, double nb1, double nb2, double na0, double na1, double na2) {
        b0 = float(nb0 / na0); b1 = float(nb1 / na0); b2 = float(nb2 / na0); a1 = float(na1 / na0); a2 = float(na2 / na0);
    }
    static double safe_hz(double hz, double fs) { return std::clamp(hz, 1.0, std::max(1.0, 0.45 * fs)); }
    void highpass(double hz, double fs, double q = 0.7071) {
        const double w = 2 * kPi * safe_hz(hz, fs) / fs, c = std::cos(w), al = std::sin(w) / (2 * q);
        set((1 + c) / 2, -(1 + c), (1 + c) / 2, 1 + al, -2 * c, 1 - al);
    }
    void lowpass(double hz, double fs, double q = 0.7071) {
        const double w = 2 * kPi * safe_hz(hz, fs) / fs, c = std::cos(w), al = std::sin(w) / (2 * q);
        set((1 - c) / 2, 1 - c, (1 - c) / 2, 1 + al, -2 * c, 1 - al);
    }
    void bandpass(double hz, double fs, double q) {   // constant 0 dB peak gain
        const double w = 2 * kPi * safe_hz(hz, fs) / fs, c = std::cos(w), al = std::sin(w) / (2 * q);
        set(al, 0, -al, 1 + al, -2 * c, 1 - al);
    }
    void peaking(double hz, double fs, double q, double gain_db) {
        const double a = std::pow(10.0, gain_db / 40), w = 2 * kPi * safe_hz(hz, fs) / fs, c = std::cos(w), al = std::sin(w) / (2 * q);
        set(1 + al * a, -2 * c, 1 - al * a, 1 + al / a, -2 * c, 1 - al / a);
    }
    void highshelf(double hz, double fs, double gain_db, double slope = 1.0) {
        const double a = std::pow(10.0, gain_db / 40), w = 2 * kPi * safe_hz(hz, fs) / fs, c = std::cos(w), s = std::sin(w);
        const double al = s / 2 * std::sqrt((a + 1 / a) * (1 / slope - 1) + 2), r = 2 * std::sqrt(a) * al;
        set(a * ((a + 1) + (a - 1) * c + r), -2 * a * ((a - 1) + (a + 1) * c), a * ((a + 1) + (a - 1) * c - r),
            (a + 1) - (a - 1) * c + r, 2 * ((a - 1) - (a + 1) * c), (a + 1) - (a - 1) * c - r);
    }
    void lowshelf(double hz, double fs, double gain_db, double slope = 1.0) {
        const double a = std::pow(10.0, gain_db / 40), w = 2 * kPi * safe_hz(hz, fs) / fs, c = std::cos(w), s = std::sin(w);
        const double al = s / 2 * std::sqrt((a + 1 / a) * (1 / slope - 1) + 2), r = 2 * std::sqrt(a) * al;
        set(a * ((a + 1) - (a - 1) * c + r), 2 * a * ((a - 1) - (a + 1) * c), a * ((a + 1) - (a - 1) * c - r),
            (a + 1) + (a - 1) * c + r, -2 * ((a - 1) + (a + 1) * c), (a + 1) + (a - 1) * c - r);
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

// The board's own sounds, opened up while they play (docs/audio/REMASTER.md). Its sample codec keeps nothing above about
// 10 kHz, and the sounds were voiced for a cabinet speaker. The top octave is rebuilt as the second harmonic of the
// 5-9.6 kHz band (it lands on 10-19 kHz and follows every attack), the body gets weight, and mono sounds get a little
// room to the sides. No delay: the direct sound passes straight through.
struct LiveSound {
    float body_db = 0, body_hz = 110;   // low shelf
    float mud_db = 0;                   // 420 Hz
    float presence_db = 0;              // shelf from 3.5 kHz
    float top = 0;                      // level of the rebuilt octave relative to the band it comes from
    float room = 0;                     // early echoes of the middle signal in the sides only (they cancel in mono)
    float punch_db = 0;                 // most an attack is lifted
    static LiveSound effects() { return {2.5f, 120, -1.5f, 1.0f, 0.24f, 0.14f, 1.8f}; }
    static LiveSound music() { return {2.5f, 90, -1.0f, 1.2f, 0.20f, 0.22f, 1.2f}; }
    static LiveSound voice() { return {1.5f, 170, 0.0f, 0.0f, 0.18f, 0.0f, 0.0f}; }
};
class LiveChain {
public:
    void setup(double fs, const LiveSound &s) {
        s_ = s;
        if (fs <= 22500.0) s_.top = 0.0f;   // rebuilt 10+ kHz octave does not fit below Nyquist on low-rate devices (e.g. 16 kHz HFP)
        body_.lowshelf(s.body_hz, fs, s.body_db); mud_.peaking(420, fs, 0.8, s.mud_db); presence_.highshelf(3500, fs, s.presence_db);
        // 4th-order edges; at low device rates the rebuilt octave ends below half the rate.
        in_hp_[0].highpass(5000, fs, 0.541); in_hp_[1].highpass(5000, fs, 1.307);
        const double in_top = std::min(9600.0, 0.225 * fs);
        in_lp_[0].lowpass(in_top, fs, 0.541); in_lp_[1].lowpass(in_top, fs, 1.307);
        out_hp_[0].highpass(10300, fs, 0.541); out_hp_[1].highpass(10300, fs, 1.307);
        body_.clear(); mud_.clear(); presence_.clear();
        for (int i = 0; i < 2; ++i) { in_hp_[i].clear(); in_lp_[i].clear(); out_hp_[i].clear(); }
        const auto coeff = [&](double seconds) { return float(1 - std::exp(-1 / (seconds * fs))); };
        env_att_ = coeff(0.0003); env_rel_ = coeff(0.006);
        fast_att_ = coeff(0.0005); fast_rel_ = coeff(0.040); slow_att_ = coeff(0.030); slow_rel_ = coeff(0.180); lift_a_ = coeff(0.001);
        env_ = fast_ = slow_ = lift_ = 0.0f;
        key_.lowpass(180, fs); dc_.lowpass(5, fs); room_hp_.lowpass(320, fs); room_lp_.lowpass(7500, fs);
        key_.clear(); dc_.clear(); room_hp_.clear(); room_lp_.clear();
        size_t n = 1; while (double(n) < 0.024 * fs) n <<= 1;
        line_.assign(n, 0.0f); mask_ = n - 1; w_ = 0;
        static constexpr double ms[kEchoes] = {3.1, 4.7, 6.7, 8.3, 10.9, 13.3, 16.1, 19.7};
        static constexpr float sign[kEchoes] = {1, -1, -1, 1, -1, 1, 1, -1};
        for (int i = 0; i < kEchoes; ++i) { tap_[size_t(i)] = size_t(ms[i] * fs / 1000); tap_gain_[size_t(i)] = s.room * sign[i] * float(std::exp(-ms[i] / 11)); }
    }
    void run(float &l, float &r) {
        float x[2] = {dc_.hp(0, l), dc_.hp(1, r)};
        if (s_.top > 0) {
            float band[2];
            for (unsigned c = 0; c < 2; ++c) band[c] = in_lp_[1].run(c, in_lp_[0].run(c, in_hp_[1].run(c, in_hp_[0].run(c, x[c]))));
            const float level = std::max(std::abs(band[0]), std::abs(band[1]));
            env_ += (level > env_ ? env_att_ : env_rel_) * (level - env_);
            const float k = 2.0f * s_.top / (std::max(env_, level) + 2e-4f);   // bounded <= 2*top: never spikes on transients or noise
            for (unsigned c = 0; c < 2; ++c) x[c] += out_hp_[1].run(c, out_hp_[0].run(c, band[c] * band[c] * k));
        }
        for (unsigned c = 0; c < 2; ++c) x[c] = presence_.run(c, mud_.run(c, body_.run(c, x[c])));
        if (s_.punch_db > 0) {
            const float e = std::max(std::abs(key_.hp(0, x[0])), std::abs(key_.hp(1, x[1]))) + 1e-5f;
            fast_ += (e > fast_ ? fast_att_ : fast_rel_) * (e - fast_); slow_ += (e > slow_ ? slow_att_ : slow_rel_) * (e - slow_);
            const float over = fast_ > 1.5f * slow_ ? 0.35f * (gain_to_db(fast_ / slow_) - 3.52f) : 0.0f;
            lift_ += lift_a_ * (std::min(over, s_.punch_db) - lift_);
            if (lift_ > 0.01f) { const float g = db_to_gain(lift_); x[0] *= g; x[1] *= g; }
        }
        if (s_.room > 0) {
            line_[w_] = room_lp_.lp(0, room_hp_.hp(0, 0.5f * (x[0] + x[1])));
            float side = 0;
            for (int i = 0; i < kEchoes; ++i) side += tap_gain_[size_t(i)] * line_[(w_ - tap_[size_t(i)]) & mask_];
            w_ = (w_ + 1) & mask_;
            x[0] += side; x[1] -= side;
        }
        l = x[0]; r = x[1];
    }
private:
    static constexpr int kEchoes = 8;
    LiveSound s_;
    Biquad body_, mud_, presence_;
    std::array<Biquad, 2> in_hp_, in_lp_, out_hp_;
    OnePole key_, dc_, room_hp_, room_lp_;
    float env_att_ = 0, env_rel_ = 0, env_ = 0, fast_att_ = 0, fast_rel_ = 0, slow_att_ = 0, slow_rel_ = 0, lift_a_ = 0;
    float fast_ = 0, slow_ = 0, lift_ = 0;
    std::vector<float> line_;
    size_t mask_ = 0, w_ = 0;
    std::array<size_t, kEchoes> tap_{};
    std::array<float, kEchoes> tap_gain_{};
};

// When a sound starts, the shadow boards that should not play it are a few blocks late in muting it: a voice line's first
// blocks are in the music stem too, or a track's in the voice stem, or an effect's in both. The effects (mix - stems) then
// hold it upside down; three different chains would turn that into a tick louder than the sound. This gives it back to one.
class StemLeak {
public:
    // Returns true when it changed a stem. music, voice: interleaved stereo.
    bool clean(float *music, float *voice, size_t frames) {
        double mm = 0, vv = 0, mv = 0; float apart = 0;
        for (size_t i = 0; i < 2 * frames; ++i) {
            mm += double(music[i]) * music[i]; vv += double(voice[i]) * voice[i]; mv += double(music[i]) * voice[i];
            apart = std::max(apart, std::abs(music[i] - voice[i]));
        }
        const double quiet = double(2 * frames) * kQuiet * kQuiet;
        const int was = guest_;
        guest_ = None;
        const bool music_on = last_music_ > quiet, voice_on = last_voice_ > quiet;
        if (mm > 0 && vv > 0 && apart <= 2.0f / 32768.0f && (was == Both || (!music_on && !voice_on))) guest_ = Both;   // an effect
        else if (std::min(mm, vv) > quiet && (was || !music_on || !voice_on) && mv > (was ? 0.6 : 0.9) * std::sqrt(mm * vv))   // one of them starts
            guest_ = was == Music || was == Voice ? was : music_on ? Voice : Music;
        last_music_ = mm; last_voice_ = vv;
        if (guest_ != None) {
            if (guest_ & Music) std::fill(music, music + 2 * frames, 0.0f);
            if (guest_ & Voice) std::fill(voice, voice + 2 * frames, 0.0f);
            return true;
        }
        // The decoder's overlap carries the end of it into the next block.
        const size_t tail = std::min<size_t>(2 * kTail, 2 * frames);
        if (was & Music) std::fill(music, music + tail, 0.0f);
        if (was & Voice) std::fill(voice, voice + tail, 0.0f);
        return was != None;
    }
    void reset() { guest_ = None; last_music_ = last_voice_ = 0; }
private:
    enum { None = 0, Music = 1, Voice = 2, Both = 3 };
    static constexpr double kQuiet = 12.0 / 32768.0;
    static constexpr size_t kTail = 16;   // the DCS decoder's overlap
    int guest_ = None;
    double last_music_ = 0, last_voice_ = 0;
};

// Voice: rumble high-pass, presence and mud EQ, split-band de-esser, gentle level-matching compressor.
class VoiceChain {
public:
    void setup(double fs) {
        fs_ = fs;
        use_air_ = fs > 20000.0;
        use_ess_ = fs > 16000.0;
        hp_.highpass(80, fs); mud_.peaking(320, fs, 1.2, -1.5); presence_.peaking(3200, fs, 1.0, 2.0); air_.highshelf(9000, fs, 1.5);
        ess_bp_.bandpass(7000, fs, 1.4);
        hp_.clear(); mud_.clear(); presence_.clear(); air_.clear(); ess_bp_.clear();
        ess_att_ = float(1 - std::exp(-1 / (0.001 * fs))); ess_rel_ = float(1 - std::exp(-1 / (0.060 * fs)));
        comp_att_ = float(1 - std::exp(-1 / (0.010 * fs))); comp_rel_ = float(1 - std::exp(-1 / (0.250 * fs)));
        ess_env_ = 0; comp_env_db_ = -120; level_ = 0;
    }
    void run(float &l, float &r) {
        float x[2] = {l, r};
        for (unsigned c = 0; c < 2; ++c) {
            x[c] = presence_.run(c, mud_.run(c, hp_.run(c, x[c])));
            if (use_air_) x[c] = air_.run(c, x[c]);
        }
        // De-esser: the 7 kHz band energy above -34 dBFS is turned down 4:1 (only that band is touched).
        if (use_ess_) {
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
    bool use_air_ = true, use_ess_ = true;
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
