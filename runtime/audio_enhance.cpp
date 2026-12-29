// Host-only audio enhancement; see audio_enhance.h and docs/AUDIO_ENHANCEMENTS.md.
#include "audio_enhance.h"
#include "audio_remaster.h"
#include "audio_stems_dsp.h"
#include "dcs_stems.h"
#include <algorithm>
#include <atomic>
#include <array>
#include <chrono>
#include <cmath>
#include <memory>
#include <stdexcept>
#if (defined(__x86_64__) || defined(_M_X64)) && (defined(__clang__) || defined(__GNUC__))
#include <immintrin.h>
#define GDL_RESAMPLER_AVX2 1
#endif

namespace gdl {
namespace {
constexpr double kPi = 3.14159265358979323846;

#if GDL_RESAMPLER_AVX2
bool resampler_has_avx2() {
    static const bool ok = __builtin_cpu_supports("avx2");
    return ok;
}
__attribute__((target("avx2"))) inline float hsum256_exact(__m256 v) {
    const __m128 s4 = _mm_add_ps(_mm256_castps256_ps128(v), _mm256_extractf128_ps(v, 1));
    const __m128 h2 = _mm_hadd_ps(s4, s4);
    return _mm_cvtss_f32(_mm_hadd_ps(h2, h2));
}
__attribute__((target("avx2"))) void fir128_stereo_avx2(
    const float *c0, const float *d, float fr, const float *x0, const float *x1, float &ol, float &orr) {
    const __m256 vfr = _mm256_set1_ps(fr);
    __m256 va = _mm256_setzero_ps(), vb = _mm256_setzero_ps();
    for (int k = 0; k < 128; k += 8) {
        const __m256 vc = _mm256_add_ps(_mm256_loadu_ps(c0 + k), _mm256_mul_ps(vfr, _mm256_loadu_ps(d + k)));
        va = _mm256_add_ps(va, _mm256_mul_ps(_mm256_loadu_ps(x0 + k), vc));
        vb = _mm256_add_ps(vb, _mm256_mul_ps(_mm256_loadu_ps(x1 + k), vc));
    }
    ol = hsum256_exact(va);
    orr = hsum256_exact(vb);
}
__attribute__((target("avx2"))) void fir128_multi2_avx2(
    const float *c0, const float *d, float fr,
    const float *ax0, const float *ax1, const float *bx0, const float *bx1,
    float &oa0, float &oa1, float &ob0, float &ob1) {
    const __m256 vfr = _mm256_set1_ps(fr);
    __m256 va0 = _mm256_setzero_ps(), va1 = _mm256_setzero_ps();
    __m256 vb0 = _mm256_setzero_ps(), vb1 = _mm256_setzero_ps();
    for (int k = 0; k < 128; k += 8) {
        const __m256 vc = _mm256_add_ps(_mm256_loadu_ps(c0 + k), _mm256_mul_ps(vfr, _mm256_loadu_ps(d + k)));
        va0 = _mm256_add_ps(va0, _mm256_mul_ps(_mm256_loadu_ps(ax0 + k), vc));
        va1 = _mm256_add_ps(va1, _mm256_mul_ps(_mm256_loadu_ps(ax1 + k), vc));
        vb0 = _mm256_add_ps(vb0, _mm256_mul_ps(_mm256_loadu_ps(bx0 + k), vc));
        vb1 = _mm256_add_ps(vb1, _mm256_mul_ps(_mm256_loadu_ps(bx1 + k), vc));
    }
    oa0 = hsum256_exact(va0); oa1 = hsum256_exact(va1);
    ob0 = hsum256_exact(vb0); ob1 = hsum256_exact(vb1);
}
__attribute__((target("avx2"))) void fir128_multi3_avx2(
    const float *c0, const float *d, float fr,
    const float *ax0, const float *ax1, const float *bx0, const float *bx1, const float *cx0, const float *cx1,
    float &oa0, float &oa1, float &ob0, float &ob1, float &oc0, float &oc1) {
    const __m256 vfr = _mm256_set1_ps(fr);
    __m256 va0 = _mm256_setzero_ps(), va1 = _mm256_setzero_ps();
    __m256 vb0 = _mm256_setzero_ps(), vb1 = _mm256_setzero_ps();
    __m256 vc0 = _mm256_setzero_ps(), vc1 = _mm256_setzero_ps();
    for (int k = 0; k < 128; k += 8) {
        const __m256 vc = _mm256_add_ps(_mm256_loadu_ps(c0 + k), _mm256_mul_ps(vfr, _mm256_loadu_ps(d + k)));
        va0 = _mm256_add_ps(va0, _mm256_mul_ps(_mm256_loadu_ps(ax0 + k), vc));
        va1 = _mm256_add_ps(va1, _mm256_mul_ps(_mm256_loadu_ps(ax1 + k), vc));
        vb0 = _mm256_add_ps(vb0, _mm256_mul_ps(_mm256_loadu_ps(bx0 + k), vc));
        vb1 = _mm256_add_ps(vb1, _mm256_mul_ps(_mm256_loadu_ps(bx1 + k), vc));
        vc0 = _mm256_add_ps(vc0, _mm256_mul_ps(_mm256_loadu_ps(cx0 + k), vc));
        vc1 = _mm256_add_ps(vc1, _mm256_mul_ps(_mm256_loadu_ps(cx1 + k), vc));
    }
    oa0 = hsum256_exact(va0); oa1 = hsum256_exact(va1);
    ob0 = hsum256_exact(vb0); ob1 = hsum256_exact(vb1);
    oc0 = hsum256_exact(vc0); oc1 = hsum256_exact(vc1);
}
#endif

std::atomic<uint64_t> g_options{0};
std::atomic<uint8_t> g_room{uint8_t(AudioRoom::Unknown)};

double bessel_i0(double x) {
    double sum = 1, term = 1;
    for (int k = 1; k < 64; ++k) {
        term *= (x / (2 * k)) * (x / (2 * k));
        sum += term;
        if (term < sum * 1e-17) break;
    }
    return sum;
}

// ---------------------------------------------------------------------------
// Polyphase windowed-sinc resampler: 128 taps, 512 phases with linear
// interpolation between phase rows, Kaiser beta 10 (about 100 dB stopband).
// The -6 dB point sits at 0.474 of the lower of the two rates, so the
// transition band ends at the lower Nyquist frequency: imaging (upsampling) or
// aliasing (downsampling) products are attenuated by about 100 dB. Delay is
// half the kernel: 64 input samples.
class Resampler {
public:
    static constexpr int kTaps = 128, kPhases = 512, kHalf = kTaps / 2;
    void reset() {
        for (auto &h : hist) h.assign(kHalf, 0.0f);
        start = 0;
        pos = kHalf;
    }
    // Source samples from the next input sample to the next output frame (negative: the kernel's delay).
    double lead() const { return hist[0].empty() ? 0.0 : pos - double(hist[0].size() - start); }
    void sync_silent(const Resampler &ref) {
        if (ref.hist[0].empty()) { reset(); return; }
        const size_t n = ref.hist[0].size() - ref.start;
        for (auto &h : hist) h.assign(n, 0.0f);
        start = 0;
        pos = ref.pos;
    }
    void process(const float *in, size_t frames, double src, double dst, std::vector<float> &l, std::vector<float> &r) {
        const double band = std::min(1.0, dst / src);
        if (band != designed_band) design(band);
        if (hist[0].empty()) reset();
        {
            const size_t old = hist[0].size();
            hist[0].resize(old + frames); hist[1].resize(old + frames);
            float *h0 = hist[0].data() + old, *h1 = hist[1].data() + old;
            for (size_t i = 0; i < frames; ++i) { h0[i] = in[2 * i]; h1[i] = in[2 * i + 1]; }
        }
        const double step = src / dst;
        const size_t size = hist[0].size() - start;   // valid history is [start, end); indices below are relative to start
        const size_t out_base = l.size();
        size_t out_cap = 0;
        if (pos + kHalf < double(size)) {
            out_cap = size_t((double(size) - kHalf - pos) / step) + 2;
            l.resize(out_base + out_cap);
            r.resize(out_base + out_cap);
        }
        float *lp = out_cap ? l.data() + out_base : nullptr;
        float *rp = out_cap ? r.data() + out_base : nullptr;
        size_t out_n = 0;
        const float *h0_base = hist[0].data() + start;
        const float *h1_base = hist[1].data() + start;
#if GDL_RESAMPLER_AVX2
        const bool use_avx2 = resampler_has_avx2();
#endif
        while (true) {
            const auto n = size_t(pos);
            if (n + kHalf >= size) break;
            const size_t base = n - kHalf + 1;
            const double f = (pos - double(n)) * kPhases;
            const int p = std::min(int(f), kPhases - 1);
            const float fr = float(f - p);
            // Fused interpolation + stereo FIR dot product in one pass (avoids writing/re-reading a 512-byte stack buffer)
            const float *c0 = &table[size_t(p) * kTaps], *d = &delta[size_t(p) * kTaps];
            const float *x0 = h0_base + base, *x1 = h1_base + base;
            float ol = 0.0f, orr = 0.0f;
#if GDL_RESAMPLER_AVX2
            if (use_avx2) {
                fir128_stereo_avx2(c0, d, fr, x0, x1, ol, orr);
            } else
#endif
            {
                float a[8] = {}, b[8] = {};
                for (int k = 0; k < kTaps; k += 8) {
                    for (int j = 0; j < 8; ++j) {
                        const float c = c0[k + j] + fr * d[k + j];
                        a[j] += x0[k + j] * c;
                        b[j] += x1[k + j] * c;
                    }
                }
                ol = ((a[0] + a[4]) + (a[1] + a[5])) + ((a[2] + a[6]) + (a[3] + a[7]));
                orr = ((b[0] + b[4]) + (b[1] + b[5])) + ((b[2] + b[6]) + (b[3] + b[7]));
            }
            if (out_n < out_cap) {
                lp[out_n] = ol; rp[out_n] = orr;
            } else {
                l.push_back(ol); r.push_back(orr);
            }
            ++out_n;
            pos += step;
        }
        if (out_n < out_cap) { l.resize(out_base + out_n); r.resize(out_base + out_n); }
        const size_t keep_from = size_t(pos) - kHalf + 1;
        // Drop consumed history by advancing the window; compact only when the dead prefix is large.
        start += keep_from;
        if (start >= 4096) {
            for (auto &h : hist) h.erase(h.begin(), h.begin() + std::ptrdiff_t(start));
            start = 0;
        }
        pos -= double(keep_from);
    }

    static void process_multi(Resampler &a, const float *in_a, std::vector<float> &la, std::vector<float> &ra,
                              Resampler *b, const float *in_b, std::vector<float> *lb, std::vector<float> *rb,
                              Resampler *c, const float *in_c, std::vector<float> *lc, std::vector<float> *rc,
                              size_t frames, double src, double dst) {
        const double band = std::min(1.0, dst / src);
        if (band != a.designed_band) a.design(band);
        if (a.hist[0].empty()) a.reset();
        const bool lock_b = b && in_b && lb && rb;
        const bool lock_c = c && in_c && lc && rc;
        auto prep_hist = [&](Resampler &rs, const float *in) {
            if (rs.hist[0].empty()) rs.reset();
            const size_t old = rs.hist[0].size();
            rs.hist[0].resize(old + frames); rs.hist[1].resize(old + frames);
            float *h0 = rs.hist[0].data() + old, *h1 = rs.hist[1].data() + old;
            for (size_t i = 0; i < frames; ++i) { h0[i] = in[2 * i]; h1[i] = in[2 * i + 1]; }
        };
        if (lock_b && b->hist[0].empty()) b->reset();
        if (lock_c && c->hist[0].empty()) c->reset();
        const size_t size_a0 = a.hist[0].size() - a.start;
        const bool sync_b = lock_b && b->pos == a.pos && (b->hist[0].size() - b->start) == size_a0;
        const bool sync_c = lock_c && c->pos == a.pos && (c->hist[0].size() - c->start) == size_a0;
        if (!sync_b && !sync_c) {
            a.process(in_a, frames, src, dst, la, ra);
            if (lock_b) b->process(in_b, frames, src, dst, *lb, *rb);
            if (lock_c) c->process(in_c, frames, src, dst, *lc, *rc);
            return;
        }
        prep_hist(a, in_a);
        if (sync_b) prep_hist(*b, in_b);
        if (sync_c) prep_hist(*c, in_c);
        const double step = src / dst;
        const size_t size = a.hist[0].size() - a.start;
        const size_t out_cap = (a.pos + kHalf < double(size)) ? size_t((double(size) - kHalf - a.pos) / step) + 2 : 0;
        auto alloc_out = [&](std::vector<float> &vl, std::vector<float> &vr, float *&pl, float *&pr, size_t &base) {
            base = vl.size();
            if (out_cap) { vl.resize(base + out_cap); vr.resize(base + out_cap); pl = vl.data() + base; pr = vr.data() + base; }
            else { pl = pr = nullptr; }
        };
        float *la_p, *ra_p, *lb_p = nullptr, *rb_p = nullptr, *lc_p = nullptr, *rc_p = nullptr;
        size_t base_a, base_b = 0, base_c = 0;
        alloc_out(la, ra, la_p, ra_p, base_a);
        if (sync_b) alloc_out(*lb, *rb, lb_p, rb_p, base_b);
        if (sync_c) alloc_out(*lc, *rc, lc_p, rc_p, base_c);
        const float *ah0 = a.hist[0].data() + a.start, *ah1 = a.hist[1].data() + a.start;
        const float *bh0 = sync_b ? b->hist[0].data() + b->start : nullptr, *bh1 = sync_b ? b->hist[1].data() + b->start : nullptr;
        const float *ch0 = sync_c ? c->hist[0].data() + c->start : nullptr, *ch1 = sync_c ? c->hist[1].data() + c->start : nullptr;
        size_t out_n = 0;
        double pos = a.pos;
        auto sum8 = [](const float v[8]) { return ((v[0] + v[4]) + (v[1] + v[5])) + ((v[2] + v[6]) + (v[3] + v[7])); };
#if GDL_RESAMPLER_AVX2
        const bool use_avx2 = resampler_has_avx2();
#endif
        while (true) {
            const auto n = size_t(pos);
            if (n + kHalf >= size) break;
            const size_t idx = n - kHalf + 1;
            const double f = (pos - double(n)) * kPhases;
            const int p = std::min(int(f), kPhases - 1);
            const float fr = float(f - p);
            const float *c0 = &a.table[size_t(p) * kTaps], *d = &a.delta[size_t(p) * kTaps];
            const float *ax0 = ah0 + idx, *ax1 = ah1 + idx;
            float oa0 = 0.0f, oa1 = 0.0f, ob0 = 0.0f, ob1 = 0.0f, oc0 = 0.0f, oc1 = 0.0f;
#if GDL_RESAMPLER_AVX2
            if (use_avx2) {
                if (sync_b && sync_c) {
                    fir128_multi3_avx2(c0, d, fr, ax0, ax1, bh0 + idx, bh1 + idx, ch0 + idx, ch1 + idx, oa0, oa1, ob0, ob1, oc0, oc1);
                } else if (sync_b) {
                    fir128_multi2_avx2(c0, d, fr, ax0, ax1, bh0 + idx, bh1 + idx, oa0, oa1, ob0, ob1);
                } else {
                    fir128_multi2_avx2(c0, d, fr, ax0, ax1, ch0 + idx, ch1 + idx, oa0, oa1, oc0, oc1);
                }
            } else
#endif
            {
                float a0[8] = {}, a1[8] = {}, b0[8] = {}, b1[8] = {}, c0s[8] = {}, c1s[8] = {};
                if (sync_b && sync_c) {
                    const float *bx0 = bh0 + idx, *bx1 = bh1 + idx, *cx0 = ch0 + idx, *cx1 = ch1 + idx;
                    for (int k = 0; k < kTaps; k += 8) {
                        for (int j = 0; j < 8; ++j) {
                            const float cf = c0[k + j] + fr * d[k + j];
                            a0[j] += ax0[k + j] * cf; a1[j] += ax1[k + j] * cf;
                            b0[j] += bx0[k + j] * cf; b1[j] += bx1[k + j] * cf;
                            c0s[j] += cx0[k + j] * cf; c1s[j] += cx1[k + j] * cf;
                        }
                    }
                } else if (sync_b) {
                    const float *bx0 = bh0 + idx, *bx1 = bh1 + idx;
                    for (int k = 0; k < kTaps; k += 8) {
                        for (int j = 0; j < 8; ++j) {
                            const float cf = c0[k + j] + fr * d[k + j];
                            a0[j] += ax0[k + j] * cf; a1[j] += ax1[k + j] * cf;
                            b0[j] += bx0[k + j] * cf; b1[j] += bx1[k + j] * cf;
                        }
                    }
                } else {
                    const float *cx0 = ch0 + idx, *cx1 = ch1 + idx;
                    for (int k = 0; k < kTaps; k += 8) {
                        for (int j = 0; j < 8; ++j) {
                            const float cf = c0[k + j] + fr * d[k + j];
                            a0[j] += ax0[k + j] * cf; a1[j] += ax1[k + j] * cf;
                            c0s[j] += cx0[k + j] * cf; c1s[j] += cx1[k + j] * cf;
                        }
                    }
                }
                oa0 = sum8(a0); oa1 = sum8(a1);
                if (sync_b) { ob0 = sum8(b0); ob1 = sum8(b1); }
                if (sync_c) { oc0 = sum8(c0s); oc1 = sum8(c1s); }
            }
            if (out_n < out_cap) { la_p[out_n] = oa0; ra_p[out_n] = oa1; } else { la.push_back(oa0); ra.push_back(oa1); }
            if (sync_b) { if (out_n < out_cap) { lb_p[out_n] = ob0; rb_p[out_n] = ob1; } else { lb->push_back(ob0); rb->push_back(ob1); } }
            if (sync_c) { if (out_n < out_cap) { lc_p[out_n] = oc0; rc_p[out_n] = oc1; } else { lc->push_back(oc0); rc->push_back(oc1); } }
            ++out_n;
            pos += step;
        }
        if (out_n < out_cap) {
            la.resize(base_a + out_n); ra.resize(base_a + out_n);
            if (sync_b) { lb->resize(base_b + out_n); rb->resize(base_b + out_n); }
            if (sync_c) { lc->resize(base_c + out_n); rc->resize(base_c + out_n); }
        }
        const size_t keep_from = size_t(pos) - kHalf + 1;
        auto finish_hist = [&](Resampler &rs) {
            rs.start += keep_from;
            if (rs.start >= 4096) {
                for (auto &h : rs.hist) h.erase(h.begin(), h.begin() + std::ptrdiff_t(rs.start));
                rs.start = 0;
            }
            rs.pos = pos - double(keep_from);
        };
        finish_hist(a);
        if (sync_b) finish_hist(*b);
        if (sync_c) finish_hist(*c);
        if (lock_b && !sync_b) b->process(in_b, frames, src, dst, *lb, *rb);
        if (lock_c && !sync_c) c->process(in_c, frames, src, dst, *lc, *rc);
    }

private:
    void design(double band) {
        designed_band = band;
        const double fc = 0.474 * band, beta = 10.0, i0b = bessel_i0(beta);
        table.assign(size_t(kPhases + 1) * kTaps, 0.0f);
        // Complementary phases have opposite offsets at reversed taps. Share the even
        // Kaiser window, keeping each signed sinc and the original summation order.
        double window[kTaps];
        auto design_phase = [&](int p, bool mirror) {
            double row[kTaps], sum = 0;
            for (int k = 0; k < kTaps; ++k) {
                const double tau = double(p) / kPhases + kHalf - 1 - k;   // input samples from the output instant
                if (!mirror) {
                    const double u = tau / kHalf;
                    window[k] = std::abs(u) >= 1 ? 0 : bessel_i0(beta * std::sqrt(1 - u * u)) / i0b;
                }
                const double w = window[mirror ? kTaps - 1 - k : k];
                const double x = 2 * fc * tau;
                const double s = x == 0 ? 1 : std::sin(kPi * x) / (kPi * x);
                row[k] = 2 * fc * s * w;
                sum += row[k];
            }
            for (int k = 0; k < kTaps; ++k) table[size_t(p) * kTaps + k] = float(row[k] / sum);  // unity DC on every phase
        };
        for (int p = 0; p <= kPhases / 2; ++p) {
            design_phase(p, false);
            if (p != kPhases - p) design_phase(kPhases - p, true);
        }
        delta.assign(size_t(kPhases) * kTaps, 0.0f);
        for (size_t i = 0; i < delta.size(); ++i) delta[i] = table[i + kTaps] - table[i];
    }
    std::vector<float> table, delta;
    std::array<std::vector<float>, 2> hist;
    double pos = kHalf, designed_band = -1;
    size_t start = 0;
};

// ---------------------------------------------------------------------------
struct OnePole {      // y += a (x - y)
    float a = 1, y = 0;
    void lowpass(double hz, double fs) { a = float(1 - std::exp(-2 * kPi * hz / fs)); }
    float lp(float x) { y += a * (x - y); return y; }
    float hp(float x) { y += a * (x - y); return x - y; }
};
struct Biquad {
    float b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0, z1 = 0, z2 = 0;
    void lowpass(double hz, double fs, double q = 0.7071) {
        const double w = 2 * kPi * hz / fs, c = std::cos(w), al = std::sin(w) / (2 * q), a0 = 1 + al;
        b0 = float((1 - c) / 2 / a0); b1 = float((1 - c) / a0); b2 = b0; a1 = float(-2 * c / a0); a2 = float((1 - al) / a0);
    }
    float run(float x) { const float y = b0 * x + z1; z1 = b1 * x - a1 * y + z2; z2 = b2 * x - a2 * y; return y; }
};
struct Delay {        // fractional delay line (power-of-two ring), linear interpolation
    std::vector<float> buf; size_t w = 0, mask = 1;
    void size(size_t n) { size_t p = 2; while (p < n) p <<= 1; buf.assign(p, 0.0f); mask = p - 1; w = 0; }
    void push(float x) { buf[w] = x; w = (w + 1) & mask; }
    float tap(double d) const {   // d samples ago; tap(0) is the last pushed sample
        const double pos = double(w + buf.size() * 4) - 1 - d;
        const auto i = size_t(pos); const float f = float(pos - double(i));
        const float a = buf[i & mask], b = buf[(i + 1) & mask];
        return a + f * (b - a);
    }
    float tapi(size_t d) const { return buf[(w + buf.size() - 1 - d) & mask]; }   // integer delay
};

// Feed-forward stereo-linked compressor with soft knee.
struct Compressor {
    float thr = 0, ratio = 1, knee = 1, makeup = 0, att = 0, rel = 0, env_db = -120, gain_db = 0;
    bool on = false;
    void setup(AudioEnhanceOptions::Dynamics d, double fs) {
        on = d != AudioEnhanceOptions::Dynamics::Full;
        const bool night = d == AudioEnhanceOptions::Dynamics::Night;
        thr = night ? -30.0f : -24.0f; ratio = night ? 4.0f : 2.5f; knee = 8;
        makeup = night ? 8.5f : 3.3f;   // keeps integrated loudness within ~0.3 LU of Full on the replay mix
        att = float(1 - std::exp(-1 / ((night ? 0.008 : 0.015) * fs)));
        rel = float(1 - std::exp(-1 / ((night ? 0.300 : 0.350) * fs)));
    }
    float curve(float x) const {   // gain reduction (dB, <= 0) for input level x dB
        const float over = x - thr;
        if (2 * over <= -knee) return 0;
        if (2 * over >= knee) return over / ratio - over;
        const float t = over + knee / 2;
        return (1 / ratio - 1) * t * t / (2 * knee);
    }
    float gain(float peak) {
        const float x = 6.020599913279624f * std::log2f(peak + 1e-9f);
        env_db += (x > env_db ? att : rel) * (x - env_db);
        return std::exp2f((curve(env_db) + makeup) * 0.16609640474436812f);
    }
};

// 8-line feedback delay network, Hadamard feedback, per-line damping.
struct Reverb {
    static constexpr int kLines = 8;
    std::array<Delay, kLines> lines;
    std::array<OnePole, kLines> damp;
    std::array<double, kLines> len{};
    std::array<size_t, kLines> ilen{}; std::array<size_t, 2> idiff{};
    std::array<float, kLines> fb{};
    Delay pre; double pre_samples = 0;
    std::array<Delay, 2> diff; std::array<double, 2> diff_len{};
    OnePole wet_hp_l, wet_hp_r;
    float wet = 0, wet_target = 0, dn = 1e-20f; double fs = 48000;
    AudioRoom applied = AudioRoom(255); bool fixed = true;
    void setup(double rate) {
        fs = rate;
        static constexpr double ms[kLines] = {29.7, 34.1, 38.9, 42.8, 48.1, 52.9, 57.8, 62.7};
        for (int i = 0; i < kLines; ++i) { ilen[i] = size_t(ms[i] * fs / 1000); len[i] = double(ilen[i]); lines[i].size(ilen[i] + 4); }
        pre.size(size_t(0.05 * fs) + 4);
        diff_len = {4.77 * fs / 1000, 3.59 * fs / 1000};
        for (int i = 0; i < 2; ++i) { idiff[i] = size_t(diff_len[i]); diff[i].size(idiff[i] + 4); }
        wet_hp_l.lowpass(140, fs); wet_hp_r.lowpass(140, fs);
        applied = AudioRoom(255);
    }
    // Room character: RT60 seconds, damping corner Hz, wet gain dB, predelay ms.
    void character(AudioRoom room) {
        if (room == applied) return;
        applied = room;
        double rt = 0.7, corner = 5200, wet_db = -21, pre_ms = 12;
        switch (room) {
            case AudioRoom::OpenAir: rt = 0.35; corner = 3500; wet_db = -26; pre_ms = 6; break;
            case AudioRoom::Chamber: rt = 0.65; corner = 5000; wet_db = -21; pre_ms = 10; break;
            case AudioRoom::Hall: rt = 1.30; corner = 4500; wet_db = -19.5; pre_ms = 20; break;
            case AudioRoom::Cavern: rt = 2.00; corner = 3000; wet_db = -18.5; pre_ms = 26; break;
            case AudioRoom::Unknown: break;
        }
        for (int i = 0; i < kLines; ++i) { fb[i] = float(std::pow(10.0, -3 * len[i] / (rt * fs))); damp[i].lowpass(corner, fs); }
        wet_target = float(std::pow(10.0, wet_db / 20));
        pre_samples = pre_ms * fs / 1000;
    }
    void run(float l, float r, float &wl, float &wr) {
        wet += (wet_target - wet) * 0.0005f;   // ~40 ms glide on room changes
        pre.push(0.5f * (l + r));
        float x = pre.tap(pre_samples);
        for (int i = 0; i < 2; ++i) {   // input diffusion allpasses
            const float d = diff[i].tapi(idiff[i] - 1), g = 0.6f;
            const float v = x + g * d; diff[i].push(v); x = d - g * v;
        }
        float o[kLines];
        // A -400 dB alternating offset keeps the decaying tail out of denormal
        // floats (which are ~100x slower on x86). The thread's MXCSR is left
        // alone on purpose: it is the simulation thread and guest FP depends on it.
        dn = -dn;
        for (int i = 0; i < kLines; ++i) o[i] = damp[i].lp(lines[i].tapi(ilen[i] - 1) + dn);
        // Fast Walsh-Hadamard transform (orthogonal after 1/sqrt(8)).
        float h[kLines]; std::copy(o, o + kLines, h);
        for (int span = 1; span < kLines; span <<= 1)
            for (int i = 0; i < kLines; i += 2 * span)
                for (int j = i; j < i + span; ++j) { const float a = h[j], b = h[j + span]; h[j] = a + b; h[j + span] = a - b; }
        constexpr float norm = 0.35355339f;
        for (int i = 0; i < kLines; ++i) lines[i].push(fb[i] * h[i] * norm + ((i & 1) ? -x : x));
        const float ol = (o[0] - o[2] + o[4] - o[6]) * 0.5f, orr = (o[1] - o[3] + o[5] - o[7]) * 0.5f;
        wl = wet * wet_hp_l.hp(ol); wr = wet * wet_hp_r.hp(orr);
    }
};

// Spherical-head (Brown-Duda) head-shadow filter, bilinear transform.
struct HeadShadow {
    float b0 = 1, b1 = 0, a1 = 0, x1 = 0, y1 = 0;
    void setup(double theta_deg, double fs) {
        const double amin = 0.1, theta_min = 150, w0 = 343.0 / 0.0875, K = 2 * fs;
        const double alpha = (1 + amin / 2) + (1 - amin / 2) * std::cos(theta_deg / theta_min * kPi);
        const double d = 2 * w0 + K;
        b0 = float((2 * w0 + alpha * K) / d); b1 = float((2 * w0 - alpha * K) / d); a1 = float((2 * w0 - K) / d);
    }
    float run(float x) { const float y = b0 * x + b1 * x1 - a1 * y1; x1 = x; y1 = y; return y; }
};

struct Limiter {   // look-ahead peak limiter, linked over all channels (flat ring monotonic queue: zero heap ops per sample)
    unsigned channels = 2, look = 48, ones = 48; float ceiling = 0.8912509f;
    double rel = 0.0, env = 1.0, inv_look = 1.0 / 48.0, box_sum = 48.0;
    std::vector<float> delay; size_t dw = 0, delay_frames = 47;
    std::vector<std::pair<size_t, float>> minq; size_t qhead = 0, qtail = 0, qmask = 0, t = 0;
    std::vector<float> box; size_t bw = 0;
    void setup(unsigned ch, double fs) {
        channels = ch; look = std::max(2u, unsigned(fs * 0.001));
        inv_look = 1.0 / double(look);
        rel = 1.0 - std::exp(-1.0 / (0.150 * std::max(fs, 8000.0)));
        delay_frames = look - 1;
        delay.assign(delay_frames * ch, 0.0f); dw = 0;   // look-1 frames: see run()
        size_t qcap = 4; while (qcap <= size_t(look) + 2) qcap <<= 1;
        minq.assign(qcap, {0, 1.0f}); qhead = qtail = 0; qmask = qcap - 1; t = 0;
        box.assign(look, 1.0f); bw = 0; ones = look; box_sum = double(look); env = 1.0;
    }
    // frame: channels samples in/out (in place). Returns true when the gain is below 1.
    bool run(float *frame) {
        float peak = 0;
        for (unsigned c = 0; c < channels; ++c) {
            if (!std::isfinite(frame[c])) frame[c] = 0.0f;
            peak = std::max(peak, std::abs(frame[c]));
        }
        const float need = peak > ceiling ? ceiling / peak : 1.0f;
        while (qtail != qhead && minq[(qtail - 1) & qmask].second >= need) --qtail;
        minq[qtail & qmask] = {t, need}; ++qtail;
        while (qhead != qtail && minq[qhead & qmask].first + look <= t) ++qhead;
        const float held = minq[qhead & qmask].second;
        if (held >= 1.0f) {
            if (ones < look) ++ones;
        } else {
            ones = 0;
        }
        box_sum += double(held) - double(box[bw]); box[bw] = held; if (++bw == look) bw = 0;
        if (ones >= look) box_sum = double(look);
        const float smooth = ones >= look ? 1.0f : std::min(1.0f, float(box_sum * inv_look));
        env = std::min(double(smooth), env + (1.0 - env) * rel);
        if (smooth >= 1.0f && env > 0.9999) env = 1.0;
        // Delay the audio by look-1 frames.
        const float g = float(env);
        float *slot = &delay[dw * channels];
        for (unsigned c = 0; c < channels; ++c) {
            const float out = slot[c];
            slot[c] = frame[c];
            float y = out * g;
            if (y > ceiling) y = ceiling;
            else if (y < -ceiling) y = -ceiling;
            frame[c] = y;
        }
        if (++dw == delay_frames) dw = 0;
        ++t;
        return env < 1.0;
    }
};
}  // namespace

// ---------------------------------------------------------------------------
AudioEnhanceOptions AudioEnhanceOptions::from_settings(const std::string &rs, const std::string &dy, const std::string &sp, const std::string &rv,
                                                       const std::string &mu, const std::string &vo, const std::string &du,
                                                       const std::string &fx) {
    AudioEnhanceOptions o;
    if (rs == "standard") o.resampler = Resampler::Standard; else if (rs == "high_quality") o.resampler = Resampler::HighQuality;
    else throw std::invalid_argument("unknown audio_resampler: " + rs);
    if (dy == "full") o.dynamics = Dynamics::Full; else if (dy == "tv") o.dynamics = Dynamics::Tv; else if (dy == "night") o.dynamics = Dynamics::Night;
    else throw std::invalid_argument("unknown audio_dynamics: " + dy);
    if (sp == "stereo") o.spatial = Spatial::Stereo; else if (sp == "wide") o.spatial = Spatial::Wide;
    else if (sp == "headphones") o.spatial = Spatial::Headphones; else if (sp == "surround_5_1") o.spatial = Spatial::Surround51;
    else if (sp == "surround_7_1") o.spatial = Spatial::Surround71;
    else throw std::invalid_argument("unknown audio_spatial: " + sp);
    if (rv == "off") o.reverb = Reverb::Off; else if (rv == "subtle") o.reverb = Reverb::Subtle; else if (rv == "realm") o.reverb = Reverb::Realm;
    else throw std::invalid_argument("unknown audio_reverb: " + rv);
    if (mu == "original") o.music = Music::Original; else if (mu == "enhanced") o.music = Music::Enhanced;
    else throw std::invalid_argument("unknown audio_music: " + mu);
    if (vo == "original") o.voice = Voice::Original; else if (vo == "enhanced") o.voice = Voice::Enhanced;
    else throw std::invalid_argument("unknown audio_voice: " + vo);
    if (du == "off") o.ducking = Ducking::Off; else if (du == "on") o.ducking = Ducking::On;
    else throw std::invalid_argument("unknown audio_ducking: " + du);
    if (fx == "original") o.effects = Effects::Original; else if (fx == "enhanced") o.effects = Effects::Enhanced;
    else throw std::invalid_argument("unknown audio_effects: " + fx);
    return o;
}
uint64_t AudioEnhanceOptions::pack() const {
    return uint64_t(resampler) | uint64_t(dynamics) << 8 | uint64_t(spatial) << 16 | uint64_t(reverb) << 24 |
           uint64_t(music) << 32 | uint64_t(voice) << 40 | uint64_t(ducking) << 48 | uint64_t(effects) << 56;
}
AudioEnhanceOptions AudioEnhanceOptions::unpack(uint64_t v) {
    AudioEnhanceOptions o;
    o.resampler = Resampler(v & 0xFF); o.dynamics = Dynamics((v >> 8) & 0xFF);
    o.spatial = Spatial((v >> 16) & 0xFF); o.reverb = Reverb((v >> 24) & 0xFF);
    o.music = Music((v >> 32) & 0xFF); o.voice = Voice((v >> 40) & 0xFF); o.ducking = Ducking((v >> 48) & 0xFF);
    o.effects = Effects((v >> 56) & 0xFF);
    return o;
}
namespace {
std::atomic<float> g_music_gain{1.f};
}
void set_host_music_volume(float percent) {
    const float p = std::clamp(percent, 0.f, 100.f) / 100.f;
    g_music_gain.store(p * p, std::memory_order_relaxed);
}

void set_host_audio_enhancement(const AudioEnhanceOptions &o) { g_options.store(o.pack(), std::memory_order_relaxed); }
AudioEnhanceOptions host_audio_enhancement() { return AudioEnhanceOptions::unpack(g_options.load(std::memory_order_relaxed)); }
void set_host_audio_room(AudioRoom room) { g_room.store(uint8_t(room), std::memory_order_relaxed); }
AudioRoom host_audio_room() { return AudioRoom(g_room.load(std::memory_order_relaxed)); }
const char *audio_room_name(AudioRoom room) {
    switch (room) {
        case AudioRoom::OpenAir: return "open air"; case AudioRoom::Hall: return "hall";
        case AudioRoom::Cavern: return "cavern"; case AudioRoom::Chamber: return "chamber"; default: return "unknown";
    }
}

struct AudioEnhancer::Impl {
    AudioEnhanceOptions opt;
    unsigned dev_rate = 48000, dev_channels = 2, out_channels = 2, dither = 0;
    double proc_rate = 0, last_src = 0;
    Resampler resampler, music_resampler, voice_resampler;
    std::vector<float> rl, rr, stage;
    // Stems (process_stems)
    std::vector<float> ml, mr, vl, vr, effects;
    stemdsp::VoiceChain voice; stemdsp::Ducker ducker;
    stemdsp::LiveChain live_effects, live_music, live_voice;
    std::unique_ptr<MusicRestorer> restorer;   // the level music from the disk (audio_remaster.h), while music is enhanced
    stemdsp::StemLeak leak; std::vector<float> clean_music, clean_voice;
    size_t music_rest = 0;                     // output frames the music chain has had nothing to do
    std::vector<float> music_left;             // the music stem without what the restorer plays
    double stem_rate = 0; uint64_t narrator_seen = 0, voice_seen = 0; double narrator_hold = 0, voice_hold = 0;
    bool was_use_music = false, was_use_voice = false;
    double stem_seconds = 0;
    Compressor comp;
    Reverb reverb;
    OnePole side_hp;
    std::array<HeadShadow, 2> ipsi, contra; Delay itd_l, itd_r; double itd = 0;
    // Upmix state
    float exy = 0, exx = 0, eyy = 0, coh_a = 0;
    Biquad lfe; OnePole surr_lp_l, surr_lp_r, back_lp_l, back_lp_r; Delay sd_l, sd_r, bd_l, bd_r; double sdel = 0, bdel = 0;
    Limiter limiter;
    uint32_t rng = 0x12345678u;
    AudioEnhanceStats stats;
    float rand01() { rng ^= rng << 13; rng ^= rng >> 17; rng ^= rng << 5; return float(rng >> 8) * (1.0f / 16777216.0f); }

    void prepare(double rate) {
        proc_rate = rate;
        comp.setup(opt.dynamics, rate); comp.env_db = -120;
        reverb.setup(rate);
        side_hp.lowpass(300, rate); side_hp.y = 0;
        ipsi[0].setup(60, rate); ipsi[1].setup(60, rate); contra[0].setup(120, rate); contra[1].setup(120, rate);
        itd = 0.0875 / 343.0 * (kPi / 6 + std::sin(kPi / 6)) * rate;   // Woodworth ITD for a speaker at 30 degrees
        itd_l.size(size_t(itd) + 4); itd_r.size(size_t(itd) + 4);
        coh_a = float(1 - std::exp(-1 / (0.05 * rate)));
        exy = exx = eyy = 0;
        lfe.lowpass(100, rate); lfe.z1 = lfe.z2 = 0;
        surr_lp_l.lowpass(7000, rate); surr_lp_r.lowpass(7000, rate); back_lp_l.lowpass(5000, rate); back_lp_r.lowpass(5000, rate);
        sdel = (out_channels == 8 ? 0.006 : 0.010) * rate; bdel = 0.016 * rate;
        sd_l.size(size_t(sdel) + 4); sd_r.size(size_t(sdel) + 4); bd_l.size(size_t(bdel) + 4); bd_r.size(size_t(bdel) + 4);
        limiter.setup(out_channels, rate);
    }
};

AudioEnhancer::AudioEnhancer() : impl(new Impl) {}
AudioEnhancer::~AudioEnhancer() { delete impl; }
void AudioEnhancer::configure(const AudioEnhanceOptions &o, unsigned rate, unsigned channels, unsigned dither_bits) {
    auto &m = *impl;
    unsigned want = 2;
    if (o.spatial == AudioEnhanceOptions::Spatial::Surround51 && channels >= 6) want = 6;
    if (o.spatial == AudioEnhanceOptions::Spatial::Surround71) want = channels >= 8 ? 8 : channels >= 6 ? 6 : 2;
    const bool same = m.opt == o && m.dev_rate == (rate ? rate : 48000) && m.out_channels == want && m.dither == dither_bits;
    // The resamplers hold source-rate history, which stays valid when only the device rate changes (a device switch):
    // they keep it, so the switch does not open a gap in the stream. They restart together, so that their outputs stay
    // sample-aligned, only when the resampler choice or a stem option changes.
    const bool restart = m.opt.resampler != o.resampler || m.opt.music != o.music || m.opt.voice != o.voice || m.opt.effects != o.effects;
    m.opt = o; m.dev_rate = rate ? rate : 48000; m.dev_channels = channels; m.out_channels = want; m.dither = dither_bits;
    if (restart) {
        m.resampler.reset(); m.music_resampler.reset(); m.voice_resampler.reset();
        m.leak.reset(); m.was_use_music = false; m.was_use_voice = false;
        if (o.music == AudioEnhanceOptions::Music::Original) m.restorer.reset();
        else if (m.restorer) m.restorer->reset();
    }
    if (!same) { m.proc_rate = 0; m.stem_rate = 0; }
}
unsigned AudioEnhancer::output_channels() const { return impl->out_channels; }
bool AudioEnhancer::resamples() const { return impl->opt.resampler == AudioEnhanceOptions::Resampler::HighQuality || impl->opt.stems(); }
unsigned AudioEnhancer::device_rate() const { return impl->dev_rate; }
unsigned AudioEnhancer::latency_frames() const {
    const double rs = resamples() && impl->last_src > 0 ? Resampler::kHalf * double(impl->dev_rate) / impl->last_src : 0;
    return unsigned(std::lround(rs)) + impl->limiter.look - 1;
}
const AudioEnhanceOptions &AudioEnhancer::options() const { return impl->opt; }
AudioEnhanceStats AudioEnhancer::stats() const {
    auto s = impl->stats;
    if (impl->restorer) {
        const auto r = impl->restorer->stats();
        s.music_blocks = r.blocks; s.music_replaced = r.replaced; s.music_searches = r.searches; s.music_locks = r.locks; s.music_losses = r.losses;
    }
    return s;
}
bool AudioEnhancer::wait_background(double seconds) const { return !impl->restorer || impl->restorer->wait_idle(seconds); }
void AudioEnhancer::reset() { impl->resampler.reset(); impl->music_resampler.reset(); impl->voice_resampler.reset(); impl->proc_rate = 0; impl->stem_rate = 0; impl->was_use_music = false; impl->was_use_voice = false; impl->leak.reset(); if (impl->restorer) impl->restorer->reset(); }

void AudioEnhancer::process(const float *in, size_t frames, double src_rate, float gain_db, std::vector<float> &out) {
    process_stems(in, nullptr, nullptr, frames, src_rate, gain_db, out);
}

AudioEnhanceInputs AudioEnhanceInputs::current() {
    AudioEnhanceInputs v;
    v.voice_plays = dcs_stem_stats.voice_plays.load(std::memory_order_relaxed);
    v.narrator_plays = dcs_stem_stats.narrator_plays.load(std::memory_order_relaxed);
    v.room = host_audio_room();
    return v;
}

void AudioEnhancer::process_stems(const float *in, const float *music, const float *voice, size_t frames, double src_rate,
                                  float gain_db, std::vector<float> &out) {
    process_stems(in, music, voice, frames, src_rate, gain_db, AudioEnhanceInputs::current(), out);
}

void AudioEnhancer::process_stems(const float *in, const float *music, const float *voice, size_t frames, double src_rate,
                                  float gain_db, const AudioEnhanceInputs &inputs, std::vector<float> &out) {
    if (frames && !in) throw std::invalid_argument("missing audio samples");
    if (!(src_rate >= 8000 && src_rate <= 192000)) throw std::invalid_argument("audio source rate out of range");
    const auto started = std::chrono::steady_clock::now();
    auto &m = *impl;
    m.last_src = src_rate;
    using S = AudioEnhanceOptions::Spatial;
    const float gain = gain_db > 0 ? std::pow(10.0f, gain_db / 20.0f) : 1.0f;
    // 1. Rate: our resampler to the device rate, or stay at the source rate.
    const float *x; size_t n;
    double rate;
    const bool better_music = m.opt.music != AudioEnhanceOptions::Music::Original, better_voice = m.opt.voice != AudioEnhanceOptions::Voice::Original;
    const bool use_music = music && m.opt.wants_music_stem();
    // The voice stem is trusted only while a voice line is (recently) playing: the board adds the same occasional
    // single-block glitch to every stem as to the mix, and that must not drive the voice chain or the ducker. A line
    // started since the last block opens the gate for 6 s (the longest lines are about 5 s); outside it the stem stays
    // in the effects (the sum is unchanged either way).
    const uint64_t vseen = inputs.voice_plays;
    if (vseen != m.voice_seen) { m.voice_seen = vseen; m.voice_hold = 6.0 * src_rate; }
    const bool use_voice = voice && m.opt.wants_voice_stem() && m.voice_hold > 0;
    // Without a music stem (a sound board that could not be doubled) the chain would treat the music too: only where that is wanted.
    const bool better_effects = m.opt.effects != AudioEnhanceOptions::Effects::Original && (use_music || better_music);
    m.voice_hold = std::max(0.0, m.voice_hold - double(frames));
    if (resamples()) {
        m.rl.clear(); m.rr.clear();
        if (use_music || use_voice || better_effects) {
            // Effects = mix - stems (exact: the stems are integers of the same board mix); each part is resampled alone.
            if (use_music && voice) {
                m.clean_music.assign(music, music + frames * 2); m.clean_voice.assign(voice, voice + frames * 2);
                if (m.leak.clean(m.clean_music.data(), m.clean_voice.data(), frames)) { music = m.clean_music.data(); voice = m.clean_voice.data(); }
            } else m.leak.reset();
            m.effects.resize(frames * 2);
            for (size_t i = 0; i < frames * 2; ++i)
                m.effects[i] = in[i] - (use_music ? music[i] : 0.0f) - (use_voice ? voice[i] : 0.0f);
            // Phase-lock stem resamplers when a stem gate opens so announcer lines on menu/level transitions never glitch.
            if (use_music && !m.was_use_music) m.music_resampler.sync_silent(m.resampler);
            if (use_voice && !m.was_use_voice) m.voice_resampler.sync_silent(m.resampler);
            m.ml.clear(); m.mr.clear(); m.vl.clear(); m.vr.clear();
            // The disk's own recording takes the place of the board's quiet copy; only what else the stem holds is left in it.
            const bool restore = use_music && better_music && std::abs(src_rate - remaster::kTrackRate) < 0.01;
            const double lead = m.resampler.lead();
            const float *music_in = music;
            if (restore) {
                if (!m.restorer) m.restorer = std::make_unique<MusicRestorer>();
                m.music_left.assign(music, music + frames * 2);
                m.restorer->take(m.music_left.data(), frames, m.dev_rate);
                music_in = m.music_left.data();
            } else if (m.restorer && m.was_use_music) m.restorer->reset();
            Resampler::process_multi(m.resampler, m.effects.data(), m.rl, m.rr,
                                     use_music ? &m.music_resampler : nullptr, music_in, &m.ml, &m.mr,
                                     use_voice ? &m.voice_resampler : nullptr, voice, &m.vl, &m.vr,
                                     frames, src_rate, m.dev_rate);
            n = m.rl.size(); rate = m.dev_rate;
            if (rate != m.stem_rate) {
                m.stem_rate = rate;
                m.voice.setup(rate); m.ducker.setup(rate, -4.5f);
                m.live_effects.setup(rate, stemdsp::LiveSound::effects()); m.live_music.setup(rate, stemdsp::LiveSound::music());
                m.live_voice.setup(rate, stemdsp::LiveSound::voice());
            }
            // A narrator line started since the last block: duck to the full depth for the next 4 s.
            const uint64_t seen = inputs.narrator_plays;
            if (seen != m.narrator_seen) { m.narrator_seen = seen; m.narrator_hold = 4.0 * rate; }
            if (use_music && better_music) {
                // Nothing but the restored track plays most of the time: the chain rests once its echoes have died away.
                const bool rest = std::all_of(m.ml.begin(), m.ml.end(), [](float v) { return v == 0; }) && std::all_of(m.mr.begin(), m.mr.end(), [](float v) { return v == 0; });
                m.music_rest = rest ? m.music_rest + m.ml.size() : 0;
                if (double(m.music_rest) < 0.25 * rate) for (size_t i = 0; i < m.ml.size(); ++i) m.live_music.run(m.ml[i], m.mr[i]);
                if (restore) m.restorer->add(m.ml.data(), m.mr.data(), m.ml.size(), lead);
            }
            // Keep the ducker running after voice_hold expires (and even if use_music temporarily drops mid-release)
            // so its 800 ms release completes smoothly instead of freezing or snapping.
            const bool duck = m.opt.ducking == AudioEnhanceOptions::Ducking::On && m.opt.wants_voice_stem() && better_voice;
            const float music_gain = g_music_gain.load(std::memory_order_relaxed);
            m.stage.resize(n * 2);
            for (size_t i = 0; i < n; ++i) {
                float el = m.rl[i], er = m.rr[i];
                float vol = 0, vor = 0, mul = 0, mur = 0;
                if (better_effects) m.live_effects.run(el, er);
                if (use_voice && i < m.vl.size()) {
                    vol = m.vl[i]; vor = m.vr[i];
                    if (better_voice) { m.voice.run(vol, vor); m.live_voice.run(vol, vor); }
                }
                const float duck_gain = (duck && better_music)
                    ? m.ducker.run(use_voice ? std::max(std::abs(vol), std::abs(vor)) : 0.0f, m.narrator_hold > 0)
                    : 1.0f;
                if (use_music && i < m.ml.size()) {
                    mul = m.ml[i]; mur = m.mr[i];
                    if (better_music) {
                        const float g = duck_gain * music_gain;
                        mul *= g; mur *= g;
                    }
                }
                if (m.narrator_hold > 0) m.narrator_hold -= 1.0;
                m.stage[2 * i] = el + mul + vol; m.stage[2 * i + 1] = er + mur + vor;
            }
            x = m.stage.data();
        } else {
            if (m.restorer && m.was_use_music) m.restorer->reset();   // the stem is gone: its place in the track is looked up again
            m.resampler.process(in, frames, src_rate, m.dev_rate, m.rl, m.rr);
            n = m.rl.size(); rate = m.dev_rate;
            if (m.stem_rate == rate && m.opt.ducking == AudioEnhanceOptions::Ducking::On &&
                m.opt.wants_voice_stem() && better_voice && better_music) {
                for (size_t i = 0; i < n; ++i) {
                    (void)m.ducker.run(0.0f, m.narrator_hold > 0);
                    if (m.narrator_hold > 0) m.narrator_hold -= 1.0;
                }
            }
            m.stage.resize(n * 2);
            for (size_t i = 0; i < n; ++i) { m.stage[2 * i] = m.rl[i]; m.stage[2 * i + 1] = m.rr[i]; }
            x = m.stage.data();
        }
    } else {
        x = in; n = frames; rate = std::round(src_rate);
    }
    m.was_use_music = use_music;
    m.was_use_voice = use_voice;
    if (rate != m.proc_rate) m.prepare(rate);
    const AudioRoom room = m.opt.reverb == AudioEnhanceOptions::Reverb::Realm ? inputs.room : AudioRoom::Unknown;
    if (m.opt.reverb != AudioEnhanceOptions::Reverb::Off) m.reverb.character(room);
    const unsigned oc = m.out_channels;
    const size_t base = out.size();
    out.resize(base + n * oc);
    float *o = out.data() + base;
    const bool comp = m.comp.on, rev = m.opt.reverb != AudioEnhanceOptions::Reverb::Off;
    const float lsb = m.dither ? std::ldexp(1.0f, 1 - int(m.dither)) : 0.0f;
    for (size_t i = 0; i < n; ++i) {
        float l = x[2 * i] * gain, r = x[2 * i + 1] * gain;
        if (!std::isfinite(l)) l = 0;   // a NaN/inf would poison the compressor, reverb and filter states for good
        if (!std::isfinite(r)) r = 0;
        if (comp) { const float g = m.comp.gain(std::max(std::abs(l), std::abs(r))); l *= g; r *= g; }
        float wl = 0, wr = 0;
        if (rev) m.reverb.run(l, r, wl, wr);
        float *f = o + i * oc;
        switch (m.opt.spatial) {
            case S::Stereo: f[0] = l + wl; f[1] = r + wr; break;
            case S::Wide: {
                l += wl; r += wr;
                const float mid = 0.5f * (l + r), side = 0.5f * (l - r);
                const float s = side + 0.6f * m.side_hp.hp(side);   // about +4 dB side above 300 Hz; mono untouched
                f[0] = mid + s; f[1] = mid - s; break;
            }
            case S::Headphones: {
                l += wl; r += wr;
                m.itd_l.push(m.contra[0].run(l)); m.itd_r.push(m.contra[1].run(r));
                const float il = m.ipsi[0].run(l), ir = m.ipsi[1].run(r);
                constexpr float g = 0.62f;   // loudness-matched to stereo on the replay mix (equal power would be 0.707)
                f[0] = g * (il + m.itd_r.tap(m.itd)); f[1] = g * (ir + m.itd_l.tap(m.itd)); break;
            }
            case S::Surround51: case S::Surround71: {
                if (oc == 2) { f[0] = l + wl; f[1] = r + wr; break; }
                m.exy += m.coh_a * (l * r - m.exy); m.exx += m.coh_a * (l * l - m.exx); m.eyy += m.coh_a * (r * r - m.eyy);
                const float avg = 0.5f * (m.exx + m.eyy);
                const float coh = avg > 1e-12f ? std::clamp(m.exy / avg, 0.0f, 1.0f) : 0.0f;
                const float c = 0.85f * coh, mid = 0.5f * (l + r), side = 0.5f * (l - r);
                f[0] = l - c * mid + 0.3f * wl; f[1] = r - c * mid + 0.3f * wr;
                f[2] = std::sqrt(2 * (2 * c - c * c)) * mid;
                f[3] = 0.35f * m.lfe.run(mid);
                const float al = m.surr_lp_l.lp(side) * 0.5f + wl, ar = m.surr_lp_r.lp(-side) * 0.5f + wr;
                m.sd_l.push(al); m.sd_r.push(ar);
                if (oc == 6) { f[4] = m.sd_l.tap(m.sdel); f[5] = m.sd_r.tap(m.sdel); }
                else {
                    f[6] = 0.9f * m.sd_l.tap(m.sdel); f[7] = 0.9f * m.sd_r.tap(m.sdel);
                    m.bd_l.push(m.back_lp_l.lp(al)); m.bd_r.push(m.back_lp_r.lp(ar));
                    f[4] = 0.8f * m.bd_r.tap(m.bdel); f[5] = 0.8f * m.bd_l.tap(m.bdel);   // crossed for decorrelation
                }
                break;
            }
        }
        if (m.limiter.run(f)) ++m.stats.limited_frames;
        for (unsigned c = 0; c < oc; ++c) {
            if (lsb != 0) f[c] += (m.rand01() - m.rand01()) * lsb;   // TPDF, +-1 LSB
            m.stats.peak_out = std::max(m.stats.peak_out, std::abs(f[c]));
        }
    }
    m.stats.input_frames += frames; m.stats.output_frames += n;
    m.stats.process_seconds += std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count();
}

}  // namespace gdl
