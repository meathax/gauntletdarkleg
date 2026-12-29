// Music remaster; see audio_remaster.h and docs/audio/REMASTER.md.
#include "audio_remaster.h"
#include "audio_stems_dsp.h"
#include "perf_hub.h"
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstring>
#include <iostream>
#include <mutex>
#include <numeric>
#include <thread>
#if defined(__SSE__) || defined(_M_X64)
#include <xmmintrin.h>
#endif
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace gdl {
namespace remaster {
namespace {
constexpr double kPi = 3.14159265358979323846;
constexpr int kTaps = 96, kHalf = kTaps / 2;
constexpr int kSubStep = 16;                 // the sub bass is made at 31250 / 16 Hz
constexpr double kLeadIn = 0.6;              // seconds of run-up for the envelope followers of a rendered range

// Complex FFT, split arrays, radix 2.
class Fft {
public:
    explicit Fft(size_t n) : n_(n), rev_(n), c_(n), s_(n) {
        unsigned bits = 0;
        while ((size_t(1) << bits) < n) ++bits;
        for (size_t i = 0; i < n; ++i) {
            size_t r = 0;
            for (unsigned b = 0; b < bits; ++b) if (i >> b & 1) r |= size_t(1) << (bits - 1 - b);
            rev_[i] = uint32_t(r);
        }
        // Twiddles of every stage one after another, so each stage reads them in order.
        for (size_t half = 1, at = 0; half < n; half <<= 1)
            for (size_t k = 0; k < half; ++k, ++at) {
                c_[at] = float(std::cos(kPi * double(k) / double(half)));
                s_[at] = float(-std::sin(kPi * double(k) / double(half)));
            }
    }
    size_t size() const { return n_; }
    void forward(float *re, float *im) const {
        for (size_t i = 0; i < n_; ++i) if (const size_t j = rev_[i]; j > i) { std::swap(re[i], re[j]); std::swap(im[i], im[j]); }
        size_t at = 0;
        for (size_t half = 1; half < n_; half <<= 1) {
            const float *c = c_.data() + at, *s = s_.data() + at;
            for (size_t i = 0; i < n_; i += 2 * half) {
                float *ar = re + i, *ai = im + i, *br = ar + half, *bi = ai + half;
                for (size_t k = 0; k < half; ++k) {
                    const float tr = br[k] * c[k] - bi[k] * s[k], ti = br[k] * s[k] + bi[k] * c[k];
                    br[k] = ar[k] - tr; bi[k] = ai[k] - ti; ar[k] += tr; ai[k] += ti;
                }
            }
            at += half;
        }
    }
    void inverse(float *re, float *im) const { forward(im, re); }   // unscaled: gives n times the signal
private:
    size_t n_;
    std::vector<uint32_t> rev_;
    std::vector<float> c_, s_;
};

double bessel_i0(double x) {
    double sum = 1, term = 1;
    for (int k = 1; k < 64; ++k) { term *= (x / (2 * k)) * (x / (2 * k)); sum += term; if (term < sum * 1e-15) break; }
    return sum;
}
double db(double power) { return 10 * std::log10(power + 1e-30); }

// Piecewise linear over log frequency.
template <size_t N> double curve(const std::array<std::array<double, 2>, N> &p, double hz) {
    if (hz <= p.front()[0]) return p.front()[1];
    for (size_t i = 1; i < N; ++i)
        if (hz < p[i][0]) {
            const double t = std::log(hz / p[i - 1][0]) / std::log(p[i][0] / p[i - 1][0]);
            return p[i - 1][1] + t * (p[i][1] - p[i - 1][1]);
        }
    return p.back()[1];
}
// Energy per octave of a full, open mix relative to its 200 Hz - 3 kHz average, dB.
constexpr std::array<std::array<double, 2>, 11> kBalance{{{25, -8}, {35, -3}, {55, 2.5}, {110, 4}, {225, 2.5}, {450, 1.5}, {900, -0.5},
                                                          {1800, -3}, {3500, -6}, {7000, -10}, {14000, -15.5}}};
constexpr double kAirSlope = -6.0;            // dB per octave above 14 kHz
double balance(double hz) { return hz > 14000 ? kBalance.back()[1] + kAirSlope * std::log2(hz / 14000) : curve(kBalance, hz); }
// How far a track may be moved towards it: the arrangement in the middle stays what it is, the ends get more room.
constexpr std::array<std::array<double, 2>, 7> kMostUp{{{30, 4.5}, {80, 4.5}, {150, 2.0}, {400, 1.5}, {2000, 2.0}, {5000, 4.0}, {13000, 5.0}}};
constexpr std::array<std::array<double, 2>, 6> kMostDown{{{30, 3}, {120, 3}, {250, 3}, {500, 2}, {2000, 1.5}, {8000, 1}}};
constexpr double kEqShare = 0.55;
// Target K-weighted RMS across remastered tracks (-10.5 dBFS: matches the soundtrack median like castle1.s.raw,
// pulling hot clipped masters down and lifting quiet tracks gently for consistent level across levels).
constexpr double kTargetRmsDb = -10.5;

// Transparent zero-latency look-ahead stereo-linked peak limiter (ceiling 1.85, just below the 2.0
// half-scale int16 ceiling) — replaces memoryless tanh waveshaping so hot peaks never generate odd-harmonic distortion.
// `y` holds `pre + frames + post` stereo frames: pre-roll warms the release/hold envelope and post-roll provides
// look-ahead across chunk boundaries so adjacent chunks match a continuous track pass without gain steps.
void quantize_limited(const float *y, size_t frames, unsigned rate, int16_t *out, size_t pre = 0, size_t post = 0) {
    if (!frames) return;
    constexpr float kCeiling = 1.85f, kHardCap = 1.98f;
    const size_t total = pre + frames + post;
    const size_t look = size_t(std::clamp(std::lround(double(rate) * 0.002), 8L, 256L));   // 2 ms look-ahead
    const size_t hold = size_t(std::clamp(std::lround(double(rate) * 0.003), 8L, 256L));   // 3 ms peak hold
    const double release = 1.0 - std::exp(-1.0 / (0.080 * double(std::max(rate, 8000u)))); // 80 ms release
    std::vector<float> cap(total, 1.0f);
    bool any_over = false;
    for (size_t i = 0; i < total; ++i) {
        const float pk = std::max(std::abs(y[2 * i]), std::abs(y[2 * i + 1]));
        if (pk > kCeiling) { cap[i] = kCeiling / pk; any_over = true; }
    }
    if (!any_over) {
        const float *mid = y + 2 * pre;
        for (size_t k = 0; k < 2 * frames; ++k) out[k] = int16_t(std::lrint(std::clamp(mid[k], -kHardCap, kHardCap) * 16384.0f));
        return;
    }
    const float max_drop = 1.0f / float(look);
    for (size_t i = total - 1; i-- > 0;) cap[i] = std::min(cap[i], cap[i + 1] + max_drop);
    double env = 1.0;
    size_t hold_left = 0;
    for (size_t i = 0; i < pre + frames; ++i) {
        if (cap[i] < 1.0f) hold_left = hold;
        if (hold_left > 0) --hold_left;
        else env += (1.0 - env) * release;
        if (double(cap[i]) < env) env = double(cap[i]);
        if (cap[i] >= 1.0f && hold_left == 0 && env > 0.9999) env = 1.0;
        if (i >= pre) {
            const float g = float(env);
            const size_t o = i - pre;
            out[2 * o]     = int16_t(std::lrint(std::clamp(y[2 * i]     * g, -kHardCap, kHardCap) * 16384.0f));
            out[2 * o + 1] = int16_t(std::lrint(std::clamp(y[2 * i + 1] * g, -kHardCap, kHardCap) * 16384.0f));
        }
    }
}

// Smoothed spectra of the middle and the side signal: energy per octave on a log grid.
struct Spectrum {
    static constexpr int kPoints = 44;
    std::array<double, kPoints> hz{}, mid{}, side{};
    double at(const std::array<double, kPoints> &v, double f) const {
        const double x = std::log(std::clamp(f, hz.front(), hz.back()) / hz.front()) / std::log(hz[1] / hz[0]);
        const int i = std::min(int(x), kPoints - 2);
        const double t = x - i;
        return std::exp((1 - t) * std::log(v[size_t(i)] + 1e-30) + t * std::log(v[size_t(i) + 1] + 1e-30));
    }
};
Spectrum measure(const int16_t *x, size_t frames) {
    constexpr size_t N = 4096;
    static const Fft fft(N);
    std::vector<float> win(N), re(N), im(N);
    double norm = 0;
    for (size_t i = 0; i < N; ++i) { win[i] = float(0.5 - 0.5 * std::cos(2 * kPi * double(i) / N)); norm += double(win[i]) * win[i]; }
    std::vector<double> pm(N / 2 + 1), ps(N / 2 + 1);
    // About 1500 evenly spread windows tell the long-term spectrum of any track.
    const size_t span = frames > N ? frames - N : 0, count = std::clamp<size_t>(span / N * 2 + 1, 1, 1500);
    for (size_t w = 0; w < count; ++w) {
        const size_t at = count > 1 ? size_t(double(span) * double(w) / double(count - 1)) : 0;
        for (size_t i = 0; i < N; ++i) {
            const size_t n = (at + i) % frames;
            const float l = float(x[2 * n]) / 32768.0f, r = float(x[2 * n + 1]) / 32768.0f;
            re[i] = 0.5f * (l + r) * win[i]; im[i] = 0.5f * (l - r) * win[i];
        }
        fft.forward(re.data(), im.data());
        for (size_t k = 1; k < N / 2; ++k) {
            const double ar = re[k], ai = im[k], br = re[N - k], bi = im[N - k];
            pm[k] += 0.25 * ((ar + br) * (ar + br) + (ai - bi) * (ai - bi));
            ps[k] += 0.25 * ((ai + bi) * (ai + bi) + (br - ar) * (br - ar));
        }
    }
    const double scale = 2.0 / (double(count) * norm * double(N));   // one-sided power per bin
    Spectrum s;
    const double bin = kTrackRate / double(N);
    for (int i = 0; i < Spectrum::kPoints; ++i) {
        const double f = 25.0 * std::pow(15200.0 / 25.0, double(i) / (Spectrum::kPoints - 1));
        s.hz[size_t(i)] = f;
        const double a = f * std::pow(2.0, -0.25), b = std::min(f * std::pow(2.0, 0.25), 15600.0);   // half an octave
        double em = 0, es = 0;
        for (size_t k = size_t(a / bin); k <= size_t(b / bin) + 1 && k < N / 2; ++k) {
            const double cover = std::clamp(std::min(b, (double(k) + 0.5) * bin) - std::max(a, (double(k) - 0.5) * bin), 0.0, bin) / bin;
            em += cover * pm[k]; es += cover * ps[k];
        }
        const double octaves = std::log2(b / a);
        s.mid[size_t(i)] = em * scale / octaves; s.side[size_t(i)] = es * scale / octaves;
    }
    return s;
}
double k_weight(double hz) {   // BS.1770 weighting as a power gain (close enough for a level match)
    const double hp = 1 / (1 + std::pow(38.0 / hz, 4));
    const double shelf = std::pow(10.0, 0.4 / (1 + std::pow(1500.0 / hz, 2)));
    return hp * shelf;
}

// The octave below the 65-145 Hz band, which most tracks lack: the band's envelope on half its phase. The phase is
// followed from the start of the track, so its sign never flips.
std::vector<float> make_sub(const int16_t *x, size_t frames, float &power) {
    const double fs = kTrackRate / kSubStep;
    const size_t n = frames / kSubStep + 1;
    std::vector<float> low(n);
    constexpr int kFir = 193, kMid = kFir / 2;
    std::array<float, kFir> fir{};
    double sum = 0;
    for (int i = 0; i < kFir; ++i) {
        const double t = i - kMid, w = 0.42 + 0.5 * std::cos(kPi * t / (kMid + 1)) + 0.08 * std::cos(2 * kPi * t / (kMid + 1));
        const double c = 2 * 300.0 / kTrackRate, a = kPi * c * t;
        fir[size_t(i)] = float((t == 0 ? 1 : std::sin(a) / a) * w); sum += fir[size_t(i)];
    }
    for (float &v : fir) v = float(v / sum / 65536.0);   // (L + R) / 2 at unity scale
    const auto total = ptrdiff_t(frames);
    for (size_t i = 0; i < n; ++i) {
        float acc = 0;
        const ptrdiff_t first = ptrdiff_t(i) * kSubStep - kMid;
        for (int k = 0; k < kFir; ++k) {
            const ptrdiff_t at = first + k;
            if (at >= 0 && at < total) acc += fir[size_t(k)] * float(int(x[2 * at]) + int(x[2 * at + 1]));
        }
        low[i] = acc;
    }
    stemdsp::Biquad hp1, hp2, lp1, lp2;
    hp1.highpass(65, fs, 0.541); hp2.highpass(65, fs, 1.307); lp1.lowpass(125, fs, 0.541); lp2.lowpass(125, fs, 1.307);
    for (float &v : low) v = lp2.run(0, lp1.run(0, hp2.run(0, hp1.run(0, v))));
    // 90 degree partner of the band.
    constexpr int kHil = 95, kHm = kHil / 2;
    std::array<float, kHil> hil{};
    for (int i = 0; i < kHil; ++i) {
        const int t = i - kHm;
        if (t % 2) hil[size_t(i)] = float(2 / (kPi * t) * (0.54 + 0.46 * std::cos(kPi * t / (kHm + 1))));
    }
    std::vector<float> out(n);
    double half = 0, last = 0, acc = 0;
    const double d_min = 2 * kPi * 55.0 / fs, d_max = 2 * kPi * 140.0 / fs;
    const float env_att = float(1.0 - std::exp(-1.0 / (0.003 * fs)));
    const float env_rel = float(1.0 - std::exp(-1.0 / (0.035 * fs)));
    float sub_env = 0.0f;
    stemdsp::Biquad s1, s2, h1;
    s1.lowpass(74, fs, 0.541); s2.lowpass(74, fs, 1.307); h1.highpass(30, fs);
    for (size_t i = 0; i < n; ++i) {
        float q = 0;
        for (int k = 0; k < kHil; ++k) {
            const ptrdiff_t at = ptrdiff_t(i) + kHm - k;
            if (at >= 0 && at < ptrdiff_t(n)) q += hil[size_t(k)] * low[size_t(at)];
        }
        const float mag = std::sqrt(q * q + low[i] * low[i]);
        sub_env += (mag > sub_env ? env_att : env_rel) * (mag - sub_env);
        const double phase = std::atan2(double(q), double(low[i]));
        double d = phase - last; last = phase;
        d -= 2 * kPi * std::round(d / (2 * kPi));
        // Clamp instantaneous frequency step so polyphonic phase jumps never create sub-bass flutter/glitches.
        d = std::clamp(d, d_min, d_max);
        half = std::remainder(half + 0.5 * d, 2 * kPi);
        const float v = sub_env * float(std::cos(half));
        out[i] = h1.run(0, s2.run(0, s1.run(0, v)));
        acc += double(out[i]) * out[i];
    }
    power = float(acc / double(n));
    return out;
}
}  // namespace

Plan analyse(const int16_t *x, size_t frames, unsigned out_rate, bool plain) {
    Plan p;
    if (!x || !frames || out_rate < 32000 || out_rate > 192000) return p;
    p.rate = out_rate; p.frames = frames;
    const unsigned g = std::gcd(out_rate, 31250u);
    p.up = out_rate / g; p.down = 31250u / g;
    p.out_frames = size_t((uint64_t(frames) * p.up + p.down - 1) / p.down);
    p.fft = 2048;
    while (p.fft < out_rate / 25) p.fft *= 2;   // about 40 ms
    // Interpolator: flat to 14 kHz, nothing left at 15.6 kHz.
    p.kernel.resize(size_t(p.up) * kTaps);
    const double beta = 8.0, i0 = bessel_i0(beta), fc = 0.473;
    for (unsigned ph = 0; ph < p.up; ++ph) {
        double row[kTaps], sum = 0;
        for (int k = 0; k < kTaps; ++k) {
            const double tau = double(ph) / p.up + kHalf - 1 - k, u = tau / kHalf, a = 2 * kPi * fc * tau;
            row[k] = (std::abs(u) >= 1 ? 0 : bessel_i0(beta * std::sqrt(1 - u * u)) / i0) * (tau == 0 ? 1 : std::sin(a) / a);
            sum += row[k];
        }
        for (int k = 0; k < kTaps; ++k) p.kernel[size_t(ph) * kTaps + size_t(k)] = float(row[k] / sum);
    }
    if (plain) {
        const size_t bins = p.fft / 2 + 1;
        p.eq.assign(bins, 1.0f); p.side_gain.assign(bins, 1.0f); p.fill.assign(bins, 0.0f); p.spread_re.assign(bins, 0.0f); p.spread_im.assign(bins, 0.0f);
        p.sub.assign(4, 0.0f); p.lift = 0;
        return p;
    }
    // Clipped masters: flat-top runs (2+ samples) at the track's highest value (down to 28000 for hard-limited tracks).
    int top = 0; size_t flat = 0;
    for (size_t i = 0; i < 2 * frames; ++i) top = std::max(top, std::abs(int(x[i])));
    for (unsigned c = 0; c < 2; ++c)
        for (size_t i = 0, run = 0; i < frames; ++i) { if (std::abs(int(x[2 * i + c])) >= top - 2) { if (++run == 2) ++flat; } else run = 0; }
    if (top > 28000 && double(flat) > 0.25 * double(frames) / kTrackRate) p.clip_level = float(top - 2) / 32768.0f;

    const Spectrum s = measure(x, frames);
    double anchor = 0; int count = 0;
    for (int i = 0; i < Spectrum::kPoints; ++i) if (s.hz[size_t(i)] > 200 && s.hz[size_t(i)] < 3000) { anchor += db(s.mid[size_t(i)] + s.side[size_t(i)]); ++count; }
    anchor /= count;
    auto level = [&](double f) { return db(s.at(s.mid, f) + s.at(s.side, f)); };
    const double silent = anchor - 75;                   // nothing there to raise
    auto eq_db = [&](double f) {
        const double have = level(std::min(f, 13500.0)), want = anchor + balance(std::min(f, 13500.0));
        double d = std::clamp(kEqShare * (want - have), -curve(kMostDown, f), curve(kMostUp, f));
        if (have < silent && d > 0) d = 0;
        if (f < 28) d -= 24 * std::log2(28 / std::max(f, 7.0));
        return d;
    };
    const size_t N = p.fft, bins = N / 2 + 1;
    const double bin = double(out_rate) / double(N);
    p.eq.resize(bins); p.fill.assign(bins, 0.0f); p.side_gain.resize(bins); p.spread_re.assign(bins, 0.0f); p.spread_im.assign(bins, 0.0f);
    // The rebuilt top follows the track's own presence level at 4 kHz, starting above 10.5 kHz where the 31.25 kHz
    // source genuinely rolls off (avoiding synthetic intermodulation on top of real 6-10 kHz instruments).
    const double presence = level(4000) + eq_db(4000), fill_from = 10500, fill_to = std::min(19500.0, 0.45 * out_rate);
    // Short decaying burst of random echoes: its spectrum turns the phase of the middle signal into a side signal.
    std::vector<float> br(N, 0.0f), bi(N, 0.0f);
    uint32_t rng = 0x9E3779B9u;
    auto rnd = [&] { rng ^= rng << 13; rng ^= rng >> 17; rng ^= rng << 5; return double(rng >> 8) / 16777216.0; };
    double energy = 0;
    for (double t = 0.0006; t < 0.016; t += 0.0002 + 0.0009 * rnd()) {
        const double v = (rnd() < 0.5 ? -1 : 1) * std::exp(-t / 0.007);
        br[size_t(t * out_rate)] += float(v); energy += v * v;
    }
    Fft(N).forward(br.data(), bi.data());
    double before = 0, after = 0;
    for (size_t k = 0; k < bins; ++k) {
        const double f = std::max(1.0, double(k) * bin), e = eq_db(f);
        double q = std::pow(10.0, e / 20);
        const double m0 = f < 15600 ? s.at(s.mid, f) : 0, s0 = f < 15600 ? s.at(s.side, f) : 0;
        double fill = 0, pf = 0;
        if (f > fill_from && f < fill_to) {
            const double want = std::min(anchor + balance(f), presence + balance(f) - balance(4000.0)) - 3.5;
            const double have = db(m0 + s0) + e, source = level(f / 2);
            const double need = std::pow(10.0, want / 10) - std::pow(10.0, have / 10);
            // Power per octave of the octave-up copy is twice its source's (same density over twice the width).
            if (need > 0 && source > silent) fill = std::min(0.45, std::sqrt(need / (2 * std::pow(10.0, source / 10))));
            fill *= std::clamp((f - fill_from) / 2500, 0.0, 1.0) * std::clamp((fill_to - f) / 2500, 0.0, 1.0);
            pf = fill * fill * 2 * std::pow(10.0, source / 10);
        }
        p.eq[k] = float(q); p.fill[k] = float(fill);
        // Image: sides towards -7.5 dB of the middle above 350 Hz; the lowest octaves in the centre.
        const double open = std::clamp(std::log2(f / 130) / std::log2(350.0 / 130), 0.0, 1.0);
        const double goal = std::pow(10.0, -0.75) * open, m1 = m0 * q * q + pf * 0.8, s1 = s0 * q * q + pf * 0.2;
        const double ratio = s1 / (m1 + 1e-30);
        const double widen = ratio > 1e-3 && ratio < goal ? std::min(1.5, std::sqrt(goal / ratio)) : 1.0;
        p.side_gain[k] = float(widen * std::clamp(std::log2(std::max(f, 40.0) / 45), 0.25, 1.0));
        const double missing = std::max(0.0, goal - ratio * widen * widen);
        const double send = std::min(0.45, std::sqrt(missing));
        // Between the raw echoes (comb-like) and a pure phase turn.
        const double mag = std::sqrt((double(br[k]) * br[k] + double(bi[k]) * bi[k]) / energy) + 1e-6, flat_mag = 1 / std::sqrt(mag) / std::sqrt(energy);
        p.spread_re[k] = float(send * br[k] * flat_mag); p.spread_im[k] = float(send * bi[k] * flat_mag);
        if (k) {
            const double kw = k_weight(f) / f;   // energy per octave -> per bin
            before += (m0 + s0) * kw; after += (m1 * (1 + send * send) + s1 * widen * widen) * kw;
        }
    }
    float sub_power = 0;
    p.sub = make_sub(x, frames, sub_power);
    // Sub level: what is still missing around 50 Hz, never more than 6 dB under the band it comes from.
    const double have = std::pow(10.0, (level(50) + eq_db(50)) / 10);
    const double want = std::pow(10.0, std::min(anchor + balance(50.0) - 2.0, level(105) - 6.0) / 10);
    const double amount = sub_power > 1e-12 ? std::min(0.50, std::sqrt(std::max(0.0, want - have) / sub_power)) : 0.0;
    for (float &v : p.sub) v *= float(amount);
    after += amount * amount * sub_power * k_weight(50) * 0.69 / bin;
    if (before > 0 && after > 0) {
        double gain = std::sqrt(before / after);
        // Gentle per-track loudness normalization toward kTargetRmsDb (-10.5 dBFS): pulls hot clipped masters
        // (up to -4.5 dBFS) down to a clean, distortion-free level and lifts quiet tracks gently.
        double rms_acc = 0.0;
        for (size_t i = 0; i < 2 * frames; ++i) { const double v = double(x[i]) / 32768.0; rms_acc += v * v; }
        const double src_rms_db = 10.0 * std::log10(rms_acc / double(2 * frames) + 1e-30);
        if (src_rms_db > -40.0) {
            const double norm_db = std::clamp(kTargetRmsDb - src_rms_db, -5.5, 2.0);
            gain *= std::pow(10.0, norm_db / 20.0);
        }
        p.gain = float(std::clamp(gain, 0.35, 1.5));
    }
    return p;
}

namespace {
void render_range(const int16_t *x, const Plan &p, ptrdiff_t begin, size_t count, float *out) {
    if (!count) return;
    if (!p.frames || !x) { std::fill(out, out + 2 * count, 0.0f); return; }
    const auto N = ptrdiff_t(p.fft), hop = N / 4;
    const Fft fft{size_t(N)};
    auto floor_div = [](ptrdiff_t a, ptrdiff_t b) { return a >= 0 ? a / b : -((-a + b - 1) / b); };
    const ptrdiff_t want_a = begin - ptrdiff_t(kLeadIn * p.rate), want_b = begin + ptrdiff_t(count);
    const ptrdiff_t f0 = floor_div(want_a - N, hop) + 1, f1 = floor_div(want_b - 1, hop);   // blocks on one fixed grid
    const ptrdiff_t in_a = f0 * hop, in_n = (f1 - f0) * hop + N;
    // 1. Source range (the track as a loop), clipped peaks redrawn, resampled to middle and side.
    const ptrdiff_t up = p.up, down = p.down, src_a = floor_div(in_a * down, up) - kHalf - 64;
    const ptrdiff_t src_n = floor_div((in_a + in_n) * down, up) + kHalf + 66 - src_a;
    std::array<std::vector<float>, 2> src;
    for (auto &v : src) v.resize(size_t(src_n));
    {
        const auto total = ptrdiff_t(p.frames);
        ptrdiff_t at = src_a % total; if (at < 0) at += total;
        for (ptrdiff_t i = 0; i < src_n; ++i) {
            src[0][size_t(i)] = float(x[2 * at]) / 32768.0f; src[1][size_t(i)] = float(x[2 * at + 1]) / 32768.0f;
            if (++at == total) at = 0;
        }
    }
    if (p.clip_level < 1.5f)
        for (auto &v : src)
            for (size_t i = 3; i + 3 < v.size();) {
                if (std::abs(v[i]) < p.clip_level) { ++i; continue; }
                size_t e = i;
                while (e + 3 < v.size() && std::abs(v[e]) >= p.clip_level && (v[e] > 0) == (v[i] > 0)) ++e;
                const size_t len = e - i;
                if (len >= 2 && len <= 48) {   // overshoot-safe Hermite arch through smoothed flank slopes
                    const float sign = v[i] > 0 ? 1.0f : -1.0f;
                    const float a = v[i - 1], b = v[e], w = float(len + 1);
                    const float sa = 0.5f * (v[i - 1] - v[i - 3]), sb = 0.5f * (v[e + 2] - v[e]);
                    // Keep slopes pointing into the peak and bounded so reconstructed arches never spike wildly.
                    const float max_slope = 0.22f;
                    const float da = std::clamp(sa * sign, 0.0f, max_slope) * sign * w;
                    const float dbb = -std::clamp(-sb * sign, 0.0f, max_slope) * sign * w;
                    const float arch_cap = std::min(1.38f, p.clip_level * 1.38f);
                    for (size_t k = i; k < e; ++k) {
                        const float t = float(k - i + 1) / w, t2 = t * t, t3 = t2 * t;
                        const float y = (2 * t3 - 3 * t2 + 1) * a + (t3 - 2 * t2 + t) * da + (3 * t2 - 2 * t3) * b + (t3 - t2) * dbb;
                        v[k] = sign > 0 ? std::clamp(y, v[k], arch_cap) : std::clamp(y, -arch_cap, v[k]);
                    }
                }
                i = std::max(e, i + 1);
            }
    const auto in_count = static_cast<size_t>(in_n), block = static_cast<size_t>(N);
    std::vector<float> mid(in_count), side(in_count);
    {
        std::vector<float> &a = src[0], &b = src[1];
        for (size_t i = 0; i < a.size(); ++i) { const float l = a[i], r = b[i]; a[i] = 0.5f * (l + r); b[i] = 0.5f * (l - r); }
        for (ptrdiff_t i = 0; i < in_n; ++i) {
            const ptrdiff_t num = (in_a + i) * down, n = floor_div(num, up), ph = num - n * up;
            const float *c = &p.kernel[size_t(ph) * kTaps], *m = &a[size_t(n - src_a - kHalf + 1)], *s = &b[size_t(n - src_a - kHalf + 1)];
            float am[8] = {}, as[8] = {};
            for (int k = 0; k < kTaps; k += 8) for (int j = 0; j < 8; ++j) { am[j] += c[k + j] * m[k + j]; as[j] += c[k + j] * s[k + j]; }
            mid[size_t(i)] = am[0] + am[1] + am[2] + am[3] + am[4] + am[5] + am[6] + am[7];
            side[size_t(i)] = as[0] + as[1] + as[2] + as[3] + as[4] + as[5] + as[6] + as[7];
        }
    }
    // 2. Balance, top octave and image in blocks of about 40 ms with 75 % overlap.
    std::vector<float> win(block), re(block), im(block), om(in_count, 0.0f), os(in_count, 0.0f);
    for (ptrdiff_t i = 0; i < N; ++i) win[size_t(i)] = float(std::sin(kPi * (double(i) + 0.5) / double(N)));
    const size_t bins = size_t(N) / 2 + 1;
    std::vector<float> mr(bins), mi(bins), sr(bins), si(bins), ur(bins), ui(bins), vr(bins), vi(bins);
    size_t fill_a = bins, fill_b = 0;
    for (size_t k = 0; k < bins; ++k) if (p.fill[k] > 0) { fill_a = std::min(fill_a, k); fill_b = k + 1; }
    const float scale = 1.0f / (2.0f * float(N));   // the squared windows overlap to 2; the FFT gives N times
    auto octave_up = [&](const std::vector<float> &r, const std::vector<float> &q, std::vector<float> &tr, std::vector<float> &ti) {
        // A partial at f with phase a goes to 2f with phase 2a: exactly its second harmonic, no beating between partials.
        for (size_t k = fill_a; k < fill_b; ++k) {
            const size_t a = k / 2, b = a + (k & 1);
            const float pr = r[a] * r[b] - q[a] * q[b], pi = r[a] * q[b] + q[a] * r[b];
            const float w = p.fill[k] / std::sqrt(std::sqrt((pr * pr + pi * pi)) + 1e-20f);
            tr[k] = pr * w; ti[k] = pi * w;
        }
    };
    for (ptrdiff_t f = 0; f <= f1 - f0; ++f) {
        const float *m = &mid[size_t(f * hop)], *s = &side[size_t(f * hop)];
        for (size_t i = 0; i < size_t(N); ++i) { re[i] = m[i] * win[i]; im[i] = s[i] * win[i]; }
        fft.forward(re.data(), im.data());
        mr[0] = re[0]; mi[0] = 0; sr[0] = im[0]; si[0] = 0;
        for (size_t k = 1; k < bins; ++k) {
            const float ar = re[k], ai = im[k], br = re[size_t(N) - k], bi = im[size_t(N) - k];
            mr[k] = 0.5f * (ar + br); mi[k] = 0.5f * (ai - bi); sr[k] = 0.5f * (ai + bi); si[k] = 0.5f * (br - ar);
        }
        octave_up(mr, mi, ur, ui); octave_up(sr, si, vr, vi);
        for (size_t k = 0; k < bins; ++k) { const float g = p.eq[k]; mr[k] *= g; mi[k] *= g; sr[k] *= g; si[k] *= g; }
        for (size_t k = fill_a; k < fill_b; ++k) { mr[k] += ur[k]; mi[k] += ui[k]; sr[k] += vr[k]; si[k] += vi[k]; }
        for (size_t k = 0; k < bins; ++k) {
            const float g = p.side_gain[k], a = p.spread_re[k], b = p.spread_im[k];
            const float nr = sr[k] * g + mr[k] * a - mi[k] * b, ni = si[k] * g + mr[k] * b + mi[k] * a;
            sr[k] = nr; si[k] = ni;
        }
        re[0] = mr[0]; im[0] = sr[0]; re[bins - 1] = mr[bins - 1]; im[bins - 1] = sr[bins - 1];
        for (size_t k = 1; k + 1 < bins; ++k) {
            re[k] = mr[k] - si[k]; im[k] = mi[k] + sr[k];
            re[size_t(N) - k] = mr[k] + si[k]; im[size_t(N) - k] = sr[k] - mi[k];
        }
        fft.inverse(re.data(), im.data());
        float *a = &om[size_t(f * hop)], *b = &os[size_t(f * hop)];
        for (size_t i = 0; i < size_t(N); ++i) { a[i] += re[i] * win[i] * scale; b[i] += im[i] * win[i] * scale; }
    }
    // 3. Sub bass, and attacks lifted by up to 3 dB (the masters are limited hard: about 9 dB of crest).
    const float at_f = float(1 - std::exp(-1 / (0.0005 * p.rate))), rl_f = float(1 - std::exp(-1 / (0.040 * p.rate)));
    const float at_s = float(1 - std::exp(-1 / (0.030 * p.rate))), rl_s = float(1 - std::exp(-1 / (0.180 * p.rate)));
    const float sm = float(1 - std::exp(-1 / (0.0015 * p.rate)));
    stemdsp::OnePole key; key.lowpass(180, p.rate);
    float fast = 0, slow = 0, lift = 0;
    const auto sub_n = ptrdiff_t(p.sub.size());
    const double sub_step = double(down) / double(up) / kSubStep;
    for (ptrdiff_t i = want_a - in_a; i < want_b - in_a; ++i) {
        float m = om[size_t(i)], s = os[size_t(i)];
        const float e = std::abs(key.hp(0, m)) + 1e-5f;
        fast += (e > fast ? at_f : rl_f) * (e - fast); slow += (e > slow ? at_s : rl_s) * (e - slow);
        const float over = fast > 1.5f * slow ? 0.30f * (stemdsp::gain_to_db(fast / slow) - 3.52f) : 0.0f;
        lift += sm * (std::min(over, 2.0f) - lift);
        const ptrdiff_t o = in_a + i - begin;
        if (o < 0) continue;
        const float g = stemdsp::db_to_gain(lift * p.lift);
        const double at = double(in_a + i) * sub_step;
        const auto j = ptrdiff_t(std::floor(at));
        const float t = float(at - double(j));
        auto low = [&](ptrdiff_t k) { return p.sub[size_t(((k % sub_n) + sub_n) % sub_n)]; };
        const float y0 = low(j - 1), y1 = low(j), y2 = low(j + 1), y3 = low(j + 2);
        const float bass = y1 + 0.5f * t * (y2 - y0 + t * (2 * y0 - 5 * y1 + 4 * y2 - y3 + t * (3 * (y1 - y2) + y3 - y0)));
        m = (m * g + bass) * p.gain; s *= g * p.gain;
        out[2 * o] = m + s; out[2 * o + 1] = m - s;
    }
}

void render_limited(const int16_t *x, const Plan &p, size_t begin, size_t count, std::vector<float> &y, int16_t *out) {
    if (!count) return;
    // 400 ms pre-roll (~5 limiter release constants) + 4 ms post-roll (>= 2 ms look-ahead) keeps chunk boundaries seamless.
    const size_t pre = size_t(std::lround(double(p.rate) * 0.40));
    const size_t post = size_t(std::clamp(std::lround(double(p.rate) * 0.004), 16L, 512L));
    const size_t total = pre + count + post;
    if (y.size() < total * 2) y.resize(total * 2);
    render_range(x, p, ptrdiff_t(begin) - ptrdiff_t(pre), total, y.data());
    quantize_limited(y.data(), count, p.rate, out, pre, post);
}
}  // namespace

void render(const int16_t *x, const Plan &p, size_t begin, size_t count, float *out) {
    render_range(x, p, ptrdiff_t(begin), count, out);
}

std::vector<int16_t> render_track(const int16_t *x, size_t frames, unsigned out_rate, unsigned threads, float &scale, bool plain) {
    const Plan p = analyse(x, frames, out_rate, plain);
    std::vector<int16_t> out(p.out_frames * 2);
    scale = 2.0f;
    const size_t part = size_t(p.rate) * 4, parts = (p.out_frames + part - 1) / part;
    std::atomic<size_t> next{0};
    auto work = [&] {
        std::vector<float> y;
        for (size_t i; (i = next.fetch_add(1)) < parts;) {
            const size_t a = i * part, n = std::min(part, p.out_frames - a);
            render_limited(x, p, a, n, y, &out[2 * a]);
        }
    };
    std::vector<std::thread> pool;
    for (unsigned t = 1; t < threads && t < parts; ++t) pool.emplace_back(work);
    work();
    for (auto &t : pool) t.join();
    return out;
}
}  // namespace remaster

// ---------------------------------------------------------------------------------------------------------------------
namespace {
std::mutex g_track_mutex;
std::string g_track_name;
MusicTrackLoader g_track_loader;
std::atomic<uint32_t> g_track_serial{0};

std::array<std::atomic<uint64_t>, 4> g_stats{};   // HostMusicStats

constexpr size_t kQuery = 4096;          // stem samples compared with the whole track to find the position (131 ms)
constexpr size_t kShortQuery = 640;      // compared with its first 0.5 s: where streams begin and loop (20 ms)
constexpr float kLsb = 1.0f / 32768.0f;

struct LiveTrack {
    std::string name;
    uint32_t serial = 0;
    std::vector<int16_t> pcm;            // the disk's samples, stereo
    remaster::Plan plan;
    std::vector<int16_t> hd;             // plan.out_frames stereo frames, half scale; valid where done
    size_t part = 0, parts = 0;
    std::unique_ptr<std::atomic<uint8_t>[]> done;
    size_t frames() const { return plan.frames; }
};
}  // namespace

void set_host_music_track(const char *name) {
    const std::string next = name ? name : "";
    std::lock_guard lock(g_track_mutex);
    if (next == g_track_name) return;
    g_track_name = next;
    g_track_serial.fetch_add(1, std::memory_order_release);
}
std::string host_music_track() { std::lock_guard lock(g_track_mutex); return g_track_name; }
void set_host_music_loader(MusicTrackLoader loader) {
    std::lock_guard lock(g_track_mutex);
    g_track_loader = std::move(loader);
    g_track_serial.fetch_add(1, std::memory_order_release);
}
std::vector<int16_t> music_track_samples(const std::string &name, const uint8_t *bytes, size_t size) {
    const bool stereo = name.size() >= 6 && name.compare(name.size() - 6, 6, ".s.raw") == 0;
    std::vector<int16_t> out;
    if (stereo) { out.resize(size / 4 * 2); std::memcpy(out.data(), bytes, out.size() * 2); return out; }
    out.resize(size / 2 * 2);
    for (size_t i = 0; i < size / 2; ++i) { int16_t v; std::memcpy(&v, bytes + 2 * i, 2); out[2 * i] = out[2 * i + 1] = v; }
    return out;
}

struct MusicRestorer::Impl {
    // --- audio thread
    std::shared_ptr<LiveTrack> track;
    unsigned rate = 0;
    uint64_t now = 0;                    // source samples taken so far
    size_t block_frames = 0;
    bool locked = false;
    int64_t offset = 0;                  // position in the track = source time + offset
    float gain = 0;                      // the board's volume of the stream, as measured
    double acc_xy = 0, acc_yy = 0, acc_xx = 0;
    unsigned bad = 0, proof = 0;
    static constexpr size_t kRing = 8192;
    static constexpr double kJoin = 160;   // 5 ms
    std::array<float, kRing> env{};      // gain of the remastered track per source sample
    std::array<float, kQuery> query{};   // the last stem samples (middle), a ring
    size_t loud = 0;                     // of these, how many in a row carry sound
    bool tried_opening = false;
    uint64_t next_search = 0; unsigned failures = 0; bool was_silent = true;
    uint64_t quiet_until = 0;
    int64_t old_offset = 0; uint64_t join = 0; bool joining = false;   // a loop: the end of the track fades into its start
    size_t bridged = 0;                  // samples played over the board's gap at the loop
    uint64_t cursor = 0; bool cursor_valid = false;
    Stats st;
    // --- shared
    mutable std::mutex mutex;
    mutable std::condition_variable wake, idle;
    bool stop = false, busy = false;
    std::shared_ptr<LiveTrack> ready;    // published by the worker
    unsigned want_rate = 0;
    uint32_t want_serial = 0;            // serial the audio thread has asked for
    struct Search { bool pending = false, answered = false; std::vector<float> samples; uint64_t start = 0; bool opening = false; uint32_t serial = 0; int64_t offset = 0; float match = 0; } search;
    std::atomic<size_t> play_part{0};
    std::thread worker;

    Impl() { worker = std::thread([this] { run(); }); }
    ~Impl() {
        { std::lock_guard lock(mutex); stop = true; }
        wake.notify_all();
        worker.join();
    }

    // --- background thread
    std::shared_ptr<LiveTrack> load(uint32_t serial, unsigned out_rate) {
        std::string name; MusicTrackLoader loader;
        { std::lock_guard lock(g_track_mutex); name = g_track_name; loader = g_track_loader; }
        auto t = std::make_shared<LiveTrack>();
        t->serial = serial; t->name = name;
        if (name.empty() || !loader) return t;
        try { t->pcm = loader(name); }
        catch (const std::exception &e) { std::cerr << "Music remaster: " << name << " is not readable (" << e.what() << "); the board's own sound plays\n"; t->pcm.clear(); }
        if (t->pcm.size() < 2 * size_t(remaster::kTrackRate)) { t->pcm.clear(); return t; }
        t->plan = remaster::analyse(t->pcm.data(), t->pcm.size() / 2, out_rate);
        t->part = out_rate;              // one second
        t->parts = (t->plan.out_frames + t->part - 1) / t->part;
        t->hd.resize(t->plan.out_frames * 2);
        t->done = std::make_unique<std::atomic<uint8_t>[]>(t->parts);
        for (size_t i = 0; i < t->parts; ++i) t->done[i].store(0, std::memory_order_relaxed);
        return t;
    }
    static bool render_part(LiveTrack &t, size_t from, std::vector<float> &y) {   // the first missing part from here on
        for (size_t n = 0; n < t.parts; ++n) {
            const size_t i = (from + n) % t.parts;
            if (t.done[i].load(std::memory_order_relaxed)) continue;
            // Four seconds share one lead-in when they are all missing.
            size_t e = i + 1;
            while (e < t.parts && e < i + 4 && !t.done[e].load(std::memory_order_relaxed)) ++e;
            const size_t a = i * t.part, count = std::min(e * t.part, t.plan.out_frames) - a;
            remaster::render_limited(t.pcm.data(), t.plan, a, count, y, &t.hd[2 * a]);
            for (size_t k = i; k < e; ++k) t.done[k].store(1, std::memory_order_release);
            return true;
        }
        return false;
    }
    // Where in the track the samples are: normalised correlation of the slopes (they single out one place where the
    // slowly moving bass would fit many). Looks at the start of the track first, where streams begin and loop.
    static void find(const LiveTrack &t, Search &s) {
        constexpr size_t N = 16384, step = N - kQuery;
        const size_t span = s.samples.size();
        static const remaster::Fft fft(N);
        const size_t total = t.frames();
        std::vector<float> qr(N, 0.0f), qi(N, 0.0f), re(N), im(N);
        double qe = 0;
        for (size_t i = 0; i + 1 < s.samples.size(); ++i) { qr[i] = s.samples[i + 1] - s.samples[i]; qe += double(qr[i]) * qr[i]; }
        fft.forward(qr.data(), qi.data());
        auto slope = [&](size_t n) {
            const size_t a = n % total, b = (n + 1) % total;
            return float(int(t.pcm[2 * b]) + t.pcm[2 * b + 1] - t.pcm[2 * a] - t.pcm[2 * a + 1]) * (0.5f * kLsb);
        };
        s.match = 0; s.offset = 0;
        std::vector<float> d(2 * step + kQuery);
        for (size_t at = 0; at < (s.opening ? std::min(total, step) : total); at += 2 * step) {
            for (size_t i = 0; i < d.size(); ++i) d[i] = slope(at + i);
            // Two stretches in one transform.
            for (size_t i = 0; i < N; ++i) { re[i] = d[i]; im[i] = d[step + i]; }
            fft.forward(re.data(), im.data());
            for (size_t k = 0; k < N; ++k) {   // times the conjugate of the query's spectrum
                const float a = re[k] * qr[k] + im[k] * qi[k], b = im[k] * qr[k] - re[k] * qi[k];
                re[k] = a; im[k] = b;
            }
            fft.inverse(re.data(), im.data());
            double e = 0;
            for (size_t i = 0; i + 1 < span; ++i) e += double(d[i]) * d[i];
            for (size_t i = 0; i < 2 * step; ++i) {
                const float c = (i < step ? re[i] : im[i - step]) / float(N);
                if (c > 0 && e > 1e-9) {
                    const float m = float(c / std::sqrt(e * qe + 1e-30));
                    if (m > s.match) { s.match = m; s.offset = int64_t((at + i) % total); }
                }
                e += double(d[i + span - 1]) * d[i + span - 1] - double(d[i]) * d[i];
                if (e < 0) e = 0;
            }
            if (s.match > 0.97f) return;
        }
    }
    void run() {
        gdl::perf::name_thread("music");
#ifdef _WIN32
        SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
#endif
#if defined(__SSE__) || defined(_M_X64)
        _mm_setcsr(_mm_getcsr() | 0x8040u);   // this thread only: no denormals
#endif
        std::shared_ptr<LiveTrack> t;
        unsigned t_rate = 0; uint32_t t_serial = 0; bool have = false;
        std::vector<float> y;
        std::unique_lock lock(mutex);
        while (!stop) {
            if (want_rate && (!have || want_serial != t_serial || want_rate != t_rate)) {
                busy = true; t_serial = want_serial; t_rate = want_rate; have = true;
                ready.reset(); t.reset();
                lock.unlock();
                auto next = load(t_serial, t_rate);
                lock.lock();
                t = next; ready = next;
                continue;
            }
            if (search.pending) {
                busy = true;
                Search s = search;
                if (t && t->serial == s.serial && !t->pcm.empty()) { lock.unlock(); find(*t, s); lock.lock(); s.offset -= int64_t(s.start); }
                else s.match = 0;
                s.pending = false; s.answered = true; s.samples.clear();
                if (search.start == s.start) search = std::move(s);
                continue;
            }
            if (t && t->parts) {
                lock.unlock();
                const bool more = render_part(*t, play_part.load(std::memory_order_relaxed) % t->parts, y);
                lock.lock();
                if (more) { busy = true; continue; }
            }
            busy = false; idle.notify_all();
            wake.wait(lock, [&] { return stop || search.pending || (want_rate && (!have || want_serial != t_serial || want_rate != t_rate)); });
        }
    }

    // --- audio thread
    void lose() {
        if (locked && !proof) ++st.losses;
        if (locked) quiet_until = now + 1024;                                   // the end of the gain ramp is still to be heard
        locked = false; proof = 0; bad = 0; loud = 0; tried_opening = false; bridged = 0; gain = 0; acc_xy = acc_yy = acc_xx = 0;
        failures = 0; next_search = now;
    }
    int64_t wrap(int64_t at) const { const auto n = int64_t(track->frames()); at %= n; return at < 0 ? at + n : at; }
    bool rendered(int64_t from, int64_t count) const {   // source range, all of it made?
        const auto &p = track->plan;
        if (!p.out_frames || !track->part || !track->parts) return false;
        const size_t a = size_t(uint64_t(wrap(from)) * p.up / p.down) % p.out_frames;
        const size_t n = size_t(uint64_t(std::max<int64_t>(count, 0)) * p.up / p.down) + 4;
        auto check_span = [&](size_t lo, size_t hi) {
            const size_t i = lo / track->part, j = std::min(hi, p.out_frames - 1) / track->part;
            for (size_t k = i; k <= j; ++k) if (!track->done[k % track->parts].load(std::memory_order_acquire)) return false;
            return true;
        };
        if (a + n < p.out_frames) return check_span(a, a + n);
        // Wrapped across the track end (p.out_frames is rarely an exact multiple of track->part): verify both the tail and part 0+
        return check_span(a, p.out_frames - 1) && check_span(0, (a + n) - p.out_frames);
    }
    void take(float *x, size_t frames, unsigned out_rate) {
        ++st.blocks;
        block_frames = frames;
        const uint32_t serial = g_track_serial.load(std::memory_order_acquire);
        std::shared_ptr<LiveTrack> fresh;
        if (rate != out_rate) { lose(); track.reset(); rate = out_rate; }
        {
            std::lock_guard lock(mutex);
            if (want_serial != serial || want_rate != out_rate || !want_rate) {
                want_serial = serial; want_rate = out_rate; search = {}; busy = true;
                wake.notify_one();
            }
            if (ready && ready->serial == serial && ready->plan.rate == out_rate && !ready->pcm.empty()) fresh = ready;
            // The game names the next track a moment before the board stops the old one: that one plays to its end.
            if (!locked && now >= quiet_until && fresh && fresh != track) { track = fresh; lose(); }
            if (search.answered) {
                search.answered = false;
                if (track && search.serial == track->serial && !locked) {
                    st.match = search.match;
                    if (search.match > (search.opening ? 0.95f : 0.80f)) { offset = search.offset; proof = 1; locked = true; bad = 0; gain = 0; acc_xy = acc_yy = acc_xx = 0; cursor_valid = false; }
                    else if (!search.opening) { failures = std::min(failures + 1, 10u); next_search = now + uint64_t(remaster::kTrackRate * (failures < 6 ? 0.2 : 2.0)); }
                }
            }
        }
        // The stem's middle signal, for the search.
        double power = 0;
        for (size_t i = 0; i < frames; ++i) {
            const float m = 0.5f * (x[2 * i] + x[2 * i + 1]);
            query[(now + i) % kQuery] = m; power += double(m) * m;
        }
        const bool sound = power > double(frames) * (2.0 * kLsb) * (2.0 * kLsb);
        if (sound) { loud += frames; if (was_silent) { failures = 0; tried_opening = false; next_search = std::min(next_search, now); } }
        else if (power == 0) loud = 0;
        const bool begins = was_silent && power > 0;
        was_silent = power == 0;
        // Streams start on a block of the board: the first block after silence is the first of the track. No search needed,
        // and at a loop the music runs on without the board's gap.
        if (begins && track && now >= quiet_until && opens(x, frames)) {
            if (locked) { old_offset = offset; join = now; joining = true; } else gain = 0;
            if (!locked || proof) ++st.locks;
            locked = true; proof = 0; bad = 0; bridged = 0; offset = -int64_t(now); cursor_valid = false;
            acc_xy = acc_yy = acc_xx = 0;
        }
        float to = gain;
        if (locked && track) {
            const auto total = int64_t(track->frames());
            const int64_t start = wrap(int64_t(now) + offset);
            double xy = 0, yy = 0, xx = 0, px = 0;
            {
                int64_t at = start; float lx = 0, ly = 0;
                for (size_t i = 0; i < frames; ++i) {
                    for (unsigned c = 0; c < 2; ++c) {
                        const float s = x[2 * i + c], t = float(track->pcm[size_t(2 * at + c)]) * kLsb;
                        px += double(s) * s;
                        if (c == 0) { if (i) { xy += double(s - lx) * (t - ly); yy += double(t - ly) * (t - ly); xx += double(s - lx) * (s - lx); } lx = s; ly = t; }
                    }
                    if (++at == total) at = 0;
                }
            }
            // Slopes of the left channel give the volume: other sounds in the stem disturb them least.
            acc_xy = 0.92 * acc_xy + xy; acc_yy = 0.92 * acc_yy + yy; acc_xx = 0.92 * acc_xx + xx;
            const double g1 = yy > 0 ? xy / yy : 0, left = xx - (yy > 0 ? xy * xy / yy : 0);
            const double noise = 0.5 * double(kLsb) * kLsb * double(frames);
            const bool audible = yy * gain * gain > 4 * noise || xx > 4 * noise;
            // The board loses about 40 ms at every loop: the last samples of the track are not played and silence follows.
            const bool bridge = px == 0 && !proof && gain > 0 && total - start < 8192 && bridged < 2400;
            if (bridge) { to = gain; bridged += frames; }
            else if (px == 0) { to = 0; }
            else if (!audible) to = gain;                                       // a rest in the music: keep the volume
            else if (left <= 0.02 * xx + noise) { to = float(std::max(0.0, g1)); bad = 0; if (proof && ++proof > 3) { proof = 0; ++st.locks; } }
            else {                                                              // something else sounds too
                const double fit = acc_xy * std::abs(acc_xy) / (acc_xx * acc_yy + 1e-30);
                // Under a louder sound the volume cannot be measured: it stays, as long as the track is still in there.
                if (fit >= 0.3 || !(gain > 0)) {
                    to = float(std::clamp(acc_xy / (acc_yy + 1e-30), 0.0, 1.0));
                    if (gain > 0) to = std::clamp(to, 0.8f * gain, 1.25f * gain);
                }
                if (fit < (proof ? 0.3 : 0.02)) ++bad; else { bad = 0; if (proof && ++proof > 8) { proof = 0; ++st.locks; } }
            }
            if (px == 0 && yy > 0 && !bridge) ++bad;                                       // the stream stopped or was cut
            if (bad >= (proof ? 3u : px == 0 ? 6u : 16u)) { lose(); to = 0; }
            if (locked && proof) to = 0;                                        // not proven yet: measure only
            const bool made = locked && rendered(int64_t(now) + offset - 68, int64_t(frames) + 324) &&
                              (!joining || rendered(int64_t(now) + old_offset - 68, int64_t(frames) + 324));
            if (locked) play_part.store(size_t(uint64_t(start) * track->plan.up / track->plan.down / track->part), std::memory_order_relaxed);
            const float play_to = made ? to : 0.0f, play_from = env[(now + kRing - 1) % kRing];
            // What the remastered track plays is taken out of the stem, sample for sample.
            float peak = 0; int64_t at = start;
            const float inv = 1.0f / float(frames);
            for (size_t i = 0; i < frames; ++i) {
                const float g = play_from + (play_to - play_from) * float(i + 1) * inv;
                env[(now + i) % kRing] = g;
                for (unsigned c = 0; c < 2; ++c) {
                    float &s = x[2 * i + c];
                    if (!bridge) s -= g * float(track->pcm[size_t(2 * at + c)]) * kLsb;
                    peak = std::max(peak, std::abs(s));
                }
                if (++at == total) at = 0;
            }
            if (play_to > 0) {
                ++st.replaced;
                if (peak < 2.5f * kLsb) std::fill(x, x + 2 * frames, 0.0f);     // only the board's rounding is left
            }
            gain = to;
        } else {
            for (size_t i = 0; i < frames; ++i) env[(now + i) % kRing] = 0;
            gain = 0;
        }
        now += frames;
        const bool opening = !tried_opening && loud >= kShortQuery;
        if (!locked && track && (opening || (loud >= kQuery && now >= next_search))) {
            std::lock_guard lock(mutex);
            if (!search.pending && !search.answered) {
                const size_t n = opening ? kShortQuery : kQuery;
                search.samples.resize(n);
                for (size_t i = 0; i < n; ++i) search.samples[i] = query[(now - n + i) % kQuery];
                search.start = now - n; search.opening = opening; tried_opening = true;
                search.serial = track->serial; search.pending = true;
                ++st.searches;
                if (!opening) next_search = now + uint64_t(remaster::kTrackRate);
                wake.notify_one();
            }
        }
        st.locked = locked && !proof;
    }
    bool opens(const float *x, size_t frames) const {   // are these the first samples of the track?
        if (frames < 64 || frames > track->frames()) return false;
        double xy = 0, yy = 0, xx = 0;
        for (size_t i = 0; i < 2 * frames; ++i) { const double s = x[i], t = double(track->pcm[i]) * kLsb; xy += s * t; yy += t * t; xx += s * s; }
        const double noise = 0.35 * double(kLsb) * kLsb * double(2 * frames);
        return xy > 0 && xx > 8 * noise && xx - xy * xy / yy <= 0.02 * xx + noise;
    }
    void add(float *l, float *r, size_t frames, double lead) {
        if (!track || track->hd.empty() || !frames) { cursor_valid = false; return; }
        const double step = remaster::kTrackRate / double(rate), first = double(now - block_frames) + lead;
        if (first < 0) return;
        const auto &p = track->plan;
        const auto len = p.out_frames;
        if (joining && first < double(join) + kJoin) {
            const auto place = [&](int64_t o) { return size_t(std::llround((double(wrap(int64_t(std::floor(first)) + o)) + (first - std::floor(first))) * double(p.up) / double(p.down)) % (long long)len); };
            const size_t a = place(old_offset), b = place(offset);
            for (size_t i = 0; i < frames; ++i) {
                const double t = first + double(i) * step;
                const auto n = uint64_t(t);
                const float g = env[n % kRing] * (1.0f / 16384.0f), w = float(std::clamp((t - double(join)) / kJoin, 0.0, 1.0));
                if (!(g > 0)) continue;
                const size_t u = (a + i) % len, v = (b + i) % len;
                const bool u_ok = track->done[u / track->part].load(std::memory_order_acquire);
                const bool v_ok = track->done[v / track->part].load(std::memory_order_acquire);
                const float ul = u_ok ? float(track->hd[2 * u]) : 0.0f, ur = u_ok ? float(track->hd[2 * u + 1]) : 0.0f;
                const float vl = v_ok ? float(track->hd[2 * v]) : 0.0f, vr = v_ok ? float(track->hd[2 * v + 1]) : 0.0f;
                l[i] += g * ((1 - w) * ul + w * vl);
                r[i] += g * ((1 - w) * ur + w * vr);
            }
            cursor_valid = false;
            return;
        }
        joining = false;
        const double at = double(wrap(int64_t(std::floor(first)) + offset)) + (first - std::floor(first));
        uint64_t idx = uint64_t(std::llround(at * double(p.up) / double(p.down))) % len;
        if (cursor_valid && ((cursor + len - idx) % len <= 1 || (idx + len - cursor) % len <= 1)) idx = cursor;   // no slip from rounding
        for (size_t i = 0; i < frames; ++i) {
            const double t = first + double(i) * step;
            const auto n = uint64_t(t);
            const float f = float(t - double(n)), a = env[n % kRing], b = env[(n + 1) % kRing];
            const float g = (a + f * (b - a)) * (1.0f / 16384.0f);
            if (g > 0 && track->done[idx / track->part].load(std::memory_order_acquire)) {
                l[i] += g * float(track->hd[2 * idx]);
                r[i] += g * float(track->hd[2 * idx + 1]);
            }
            if (++idx == len) idx = 0;
        }
        cursor = idx; cursor_valid = true;
    }
};

MusicRestorer::MusicRestorer() : impl(std::make_unique<Impl>()) {}
MusicRestorer::~MusicRestorer() = default;
void MusicRestorer::take(float *stem, size_t frames, unsigned out_rate) {
    if (!stem || !frames) return;
    impl->take(stem, frames, out_rate);
    const auto &s = impl->st;
    size_t i = 0;
    for (const uint64_t v : {s.blocks, s.replaced, s.locks, s.losses}) g_stats[i++].store(v, std::memory_order_relaxed);
}
HostMusicStats host_music_stats() {
    const auto get = [](size_t i) { return g_stats[i].load(std::memory_order_relaxed); };
    return {get(0), get(1), get(2), get(3)};
}
void MusicRestorer::add(float *left, float *right, size_t frames, double lead) { impl->add(left, right, frames, lead); }
void MusicRestorer::reset() { impl->lose(); impl->env.fill(0.0f); impl->cursor_valid = false; }
MusicRestorer::Stats MusicRestorer::stats() const { return impl->st; }
bool MusicRestorer::wait_idle(double seconds) const {
    std::unique_lock lock(impl->mutex);
    impl->wake.notify_one();
    return impl->idle.wait_for(lock, std::chrono::duration<double>(seconds), [&] { return !impl->busy && !impl->search.pending; });
}

}  // namespace gdl
