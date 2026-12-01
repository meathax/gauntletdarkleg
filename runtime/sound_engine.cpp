#include "sound_engine.h"

#include "audio_decode.h"
#include "dcs_command_filter.h"
#define STB_VORBIS_HEADER_ONLY
#define STB_VORBIS_NO_STDIO
#define STB_VORBIS_NO_PUSHDATA_API
#include "../third_party/stb_vorbis/stb_vorbis.c"  // implementation: runtime/stb_vorbis_impl.c
#include <opus.h>  // libopus 1.4 (third_party/opus): pack version 3

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <memory>
#include <mutex>
#include <thread>
#include <unordered_map>

namespace gdl {
namespace {
#if __cplusplus >= 202002L
std::filesystem::path utf8_path(const std::string &s) { return std::filesystem::path(std::u8string(s.begin(), s.end())); }
#else
std::filesystem::path utf8_path(const std::string &s) { return std::filesystem::u8path(s); }
#endif
// u8string(): std::string in C++17, std::u8string in C++20.
std::string utf8_string(const std::filesystem::path &p) { const auto u = p.u8string(); return std::string(u.begin(), u.end()); }

constexpr float kPi = 3.14159265f;

// Guest addresses (docs/game_state_map.md, src/audio/game_sound.h, src/audio/dcs_service_send.h).
constexpr uint32_t kCamIndex = 0x8021CF04u, kCamBase = 0x8022C290u, kCamStride = 0x140u;
constexpr uint32_t kLevelId = 0x8021CBE8u;  // realm << 8 | level index (docs/game_state_map.md)
constexpr uint32_t kGsLoading = 0x8021CDD0u, kGsDcsStatus = 0x801540C4u, kDcsState = 0x8020E24Cu;

struct GuestRam {
    const uint8_t *p;
    size_t n;
    bool ok(uint32_t a, size_t w) const { return a >= 0x80000000u && size_t(a & 0x1FFFFFFFu) + w <= n; }
    uint32_t u32(uint32_t a) const { uint32_t v = 0; if (ok(a, 4)) std::memcpy(&v, p + (a & 0x1FFFFFFFu), 4); return v; }
    int16_t s16(uint32_t a) const { uint16_t v = 0; if (ok(a, 2)) std::memcpy(&v, p + (a & 0x1FFFFFFFu), 2); return int16_t(v); }
    uint16_t u16(uint32_t a) const { return uint16_t(s16(a)); }
    float f32(uint32_t a) const { float v = 0; if (ok(a, 4)) std::memcpy(&v, p + (a & 0x1FFFFFFFu), 4); return v; }
    bool name_is(uint32_t a, const std::string &s) const {
        if (s.size() >= 16 || !ok(a, s.size() + 1)) return false;
        return std::memcmp(p + (a & 0x1FFFFFFFu), s.data(), s.size()) == 0 && p[(a & 0x1FFFFFFFu) + s.size()] == 0;
    }
};

struct Clip {
    std::vector<int16_t> pcm;  // mono (spatial) or stereo, at SoundEngine::kRate, normalised (peak <= -1 dBFS)
    unsigned channels = 1;
    size_t frames() const { return pcm.size() / channels; }
};

struct Rule {
    std::string key, bank, name;
    bool replace = false, spatial = true;
    float gain = 1.f, pitch_var = 0.f, chance = 1.f, max_seconds = 3.f, delay = 0.f;
    bool normalise = true;
    std::vector<int> clips;
    int last_clip = -1;
    float last_time = -1e9f;  // game time (sound log) of the last start
    bool ambient = false;      // an ambience spot (bank AMBSPOT): follows the ambience volume
};

// Looping ambience bed (sound map "ambience REALM ..."): plays while that realm is in play, crossfaded in and out.
// A bed from a version 2 pack stays compressed: `ogg` holds its Ogg Vorbis stream (stereo, kRate, the first `nframes`
// frames are the loop) and a playing bed decodes it as it goes (BedStream), so only the playing beds cost decoder
// memory instead of every bed costing its whole PCM. Beds from a map or a version 1 pack are PCM.
// Pack version 3 clip payload (tools/audio/compress_sound_pack.py --codec opus): u16 pre-skip, u16 channels, u32 packet
// count, then per packet u16 length + bytes; raw Opus packets of one constant duration (20 ms), 48 kHz. The decoder
// output, after pre-skip samples per channel are dropped, is the clip.
struct OpusIndex {
    unsigned preskip = 0, channels = 0, frame = 0;  // frame: samples per channel per packet
    std::vector<uint32_t> off;
    std::vector<uint16_t> len;
    bool parse(const std::string &d) {
        if (d.size() < 8) return false;
        auto u16 = [&](size_t i) { return unsigned(uint8_t(d[i])) | unsigned(uint8_t(d[i + 1])) << 8; };
        preskip = u16(0); channels = u16(2);
        const uint32_t n = uint32_t(u16(4)) | uint32_t(u16(6)) << 16;
        if ((channels != 1 && channels != 2) || n == 0 || n > (1u << 24)) return false;
        size_t at = 8;
        off.reserve(n); len.reserve(n);
        for (uint32_t i = 0; i < n; ++i) {
            if (at + 2 > d.size()) return false;
            const unsigned l = u16(at);
            at += 2;
            if (l == 0 || at + l > d.size()) return false;
            const int ns = opus_packet_get_nb_samples(reinterpret_cast<const unsigned char *>(d.data() + at), opus_int32(l), 48000);
            if (ns <= 0 || (frame && unsigned(ns) != frame)) return false;
            frame = unsigned(ns);
            off.push_back(uint32_t(at)); len.push_back(uint16_t(l));
            at += l;
        }
        return at == d.size();
    }
    size_t samples() const { return off.size() * frame; }  // per channel, before pre-skip
};

struct BedClip {
    mutable std::vector<int16_t> pcm;  // stereo, loop-crossfaded, at SoundEngine::kRate (filled on demand for tools)
    std::shared_ptr<const std::string> ogg;  // version 2: Ogg Vorbis stream; version 3: Opus payload (opus set)
    std::shared_ptr<const OpusIndex> opus;
    size_t nframes = 0;
    size_t frames() const { return ogg ? nframes : pcm.size() / 2; }
    bool streamed() const { return ogg && pcm.empty(); }
    const std::vector<int16_t> &decoded() const;  // the PCM, decoding a streamed clip once (pack tools, tests)
};
// Sequential decoder for one playing streamed bed. Logical frame L (0 = where the bed entered) is clip frame
// (start + L) mod nframes; the last kRing decoded frames are kept, enough for any mix block.
class BedStream {
public:
    static constexpr size_t kRing = 16384;
    BedStream(const BedClip &c, size_t start) : n_(std::max<size_t>(1, c.nframes)), pos_(start % std::max<size_t>(1, c.nframes)) {
        ring_.assign(kRing * 2, 0);
        if (c.opus) {
            data_ = c.ogg; ix_ = c.opus;
            int err = 0;
            od_ = opus_decoder_create(48000, 2, &err);
            if (err != OPUS_OK) od_ = nullptr;
            opus_seek(pos_);
            return;
        }
        int err = 0;
        v_ = stb_vorbis_open_memory(reinterpret_cast<const unsigned char *>(c.ogg->data()), int(c.ogg->size()), &err, nullptr);
        if (v_ && pos_ && !stb_vorbis_seek(v_, unsigned(pos_))) { stb_vorbis_seek_start(v_); pos_ = 0; }
    }
    ~BedStream() { if (v_) stb_vorbis_close(v_); if (od_) opus_decoder_destroy(od_); }
    BedStream(const BedStream &) = delete;
    BedStream &operator=(const BedStream &) = delete;
    // Decodes until logical frame L is available; returns its two samples.
    const int16_t *frame(uint64_t L) {
        while (decoded_ <= L) fill();
        return &ring_[size_t(L % kRing) * 2];
    }
private:
    // Opus: decode from packet (clip frame f + pre-skip) / frame, after an 80 ms pre-roll from a reset decoder
    // (RFC 6716 section 4.4: the decoder converges within it), dropping the samples before f.
    void opus_seek(size_t f) {
        if (!od_) return;
        opus_decoder_ctl(od_, OPUS_RESET_STATE);
        const size_t target = f + ix_->preskip;
        pkt_ = std::min(target / ix_->frame, ix_->off.size());
        const size_t pre = std::min<size_t>(pkt_, (48000 * 80 / 1000 + ix_->frame - 1) / ix_->frame);
        std::vector<int16_t> junk(size_t(ix_->frame) * 2);
        for (size_t k = pkt_ - pre; k < pkt_; ++k) opus_packet(k, junk.data());
        skip_ = target - pkt_ * ix_->frame;
    }
    int opus_packet(size_t k, int16_t *out) {
        return opus_decode(od_, reinterpret_cast<const unsigned char *>(data_->data() + ix_->off[k]), opus_int32(ix_->len[k]), out,
                           int(ix_->frame), 0);
    }
    void fill_opus() {
        int16_t tmp[5760 * 2];
        size_t got = 0, from = 0;
        if (od_ && pkt_ < ix_->off.size()) {
            const int r = opus_packet(pkt_++, tmp);
            got = r > 0 ? size_t(r) : 0;
            from = std::min(skip_, got);
            skip_ -= from;
        }
        if (got == 0) { got = std::min<size_t>(ix_ ? ix_->frame : 960, n_ - pos_); std::fill(tmp, tmp + got * 2, int16_t(0)); }
        const size_t take = std::min(got - from, n_ - pos_);
        for (size_t f = 0; f < take; ++f) {
            const size_t k = size_t((decoded_ + f) % kRing) * 2;
            ring_[k] = tmp[(from + f) * 2]; ring_[k + 1] = tmp[(from + f) * 2 + 1];
        }
        decoded_ += take;
        pos_ += take;
        if (pos_ >= n_) { pos_ = 0; opus_seek(0); }  // loop point (the clip is loop-crossfaded)
    }
    void fill() {
        if (ix_) { fill_opus(); return; }
        int16_t tmp[2048 * 2];
        const size_t want = std::min<size_t>(2048, n_ - pos_);
        size_t got = 0;
        if (v_) got = size_t(std::max(0, stb_vorbis_get_samples_short_interleaved(v_, 2, tmp, int(want * 2))));
        if (got == 0) { std::fill(tmp, tmp + want * 2, int16_t(0)); got = want; }  // damaged stream: silence, keep time
        for (size_t f = 0; f < got; ++f) {
            const size_t k = size_t((decoded_ + f) % kRing) * 2;
            ring_[k] = tmp[f * 2]; ring_[k + 1] = tmp[f * 2 + 1];
        }
        decoded_ += got;
        pos_ += got;
        if (pos_ >= n_) { pos_ = 0; if (v_) stb_vorbis_seek_start(v_); }  // loop point (the clip is loop-crossfaded)
    }
    stb_vorbis *v_ = nullptr;
    OpusDecoder *od_ = nullptr;
    std::shared_ptr<const std::string> data_;
    std::shared_ptr<const OpusIndex> ix_;
    size_t pkt_ = 0, skip_ = 0;
    size_t n_, pos_;
    uint64_t decoded_ = 0;
    std::vector<int16_t> ring_;
};
const std::vector<int16_t> &BedClip::decoded() const {
    if (!streamed()) return pcm;
    std::vector<int16_t> out(nframes * 2, 0);
    BedStream s(*this, 0);
    for (size_t f = 0; f < nframes; ++f) { const int16_t *x = s.frame(f); out[f * 2] = x[0]; out[f * 2 + 1] = x[1]; }
    pcm.swap(out);
    return pcm;
}
// Ambience scope (beds and spots): REALM 0..255, kLevelScope | level id (0x8021CBE8, realm << 8 | index) for one
// level, or -2 = default. The most specific scope with entries wins: level, then realm, then default.
constexpr int kLevelScope = 0x10000;
// Ambience volume (Settings > Audio > Ambience volume): scales the beds and the ambience spots of every engine, live.
std::atomic<float> g_ambience_gain{1.f};
struct Bed {
    int realm = -1;  // scope (see kLevelScope); -2 = default
    float gain = 1.f;
    std::vector<int> clips;
    int current = -1;
    double pos = 0;
    float level = 0;
    std::shared_ptr<BedStream> stream;  // streamed clip: its decoder; pos is then the logical frame (BedStream)
    // Swell: a slow, irregular level drift (two incommensurate sines) so layers rise and recede instead of sitting
    // static; the main layer of a scope drifts +-1.5 dB, detail layers +-4 dB. Set at install.
    float swell_db = 0, ph1 = 0, ph2 = 0, hz1 = .05f, hz2 = .031f;
};
// Ambience room (sound map "ambverb SCOPE RT60 DAMP WET"): the engine reverb settings while that scope plays, in place
// of the realm's (kRealmVerb). Stored as a clip-less rule of bank AMBVERB whose name carries the values.
struct AmbVerb { int scope = -1; float rt60 = 1.2f, damp = .45f, wet = .16f; };
// Ambience spot (sound map "ambspot ..."): a rule (bank AMBSPOT) whose one-shots play at random points around the
// listener every MIN..MAX seconds while its scope is in play. Parameters travel in the rule name, so packs keep them.
struct Spot {
    int scope = -1, rule = -1;
    float min_s = 5, max_s = 15, near_d = 10, far_d = 40;
    float move = 0;    // units per second: > 0 = the one-shot travels past the listener (fly-by) instead of standing
    double wait = -1;  // seconds until the next one-shot; < 0 = inactive
};

struct Voice {
    const Clip *clip = nullptr;
    int rule = -1;
    double pos = 0, step = 1;  // clip frames; step = clip rate / mix rate * pitch
    size_t wait = 0;           // output frames before the voice starts
    float gain = 1;
    bool spatial = false, has_pos = false, started = false;
    float src[3] = {0, 0, 0};
    float vel[3] = {0, 0, 0};  // units per second (moving ambience spots)
    bool moving = false;
    uint32_t pos_addr = 0;
    float gl = 0, gr = 0, lp = 1;  // current (ramped) channel gains and low-pass coefficient
    float lp_state[2] = {0, 0};
    uint64_t serial = 0;
};

float hermite(const int16_t *x, size_t n, size_t stride, size_t ch, double pos) {
    const size_t i = size_t(pos);
    const float t = float(pos - double(i));
    auto at = [&](ptrdiff_t k) -> float { return (k < 0 || size_t(k) >= n) ? 0.f : float(x[size_t(k) * stride + ch]) * (1.f / 32767.f); };
    float y0, y1, y2, y3;
    if (i >= 1 && i + 2 < n) {  // interior: all four taps in range, no per-tap bounds tests (identical values)
        const int16_t *p = x + (i - 1) * stride + ch;
        y0 = float(p[0]) * (1.f / 32767.f); y1 = float(p[stride]) * (1.f / 32767.f);
        y2 = float(p[2 * stride]) * (1.f / 32767.f); y3 = float(p[3 * stride]) * (1.f / 32767.f);
    } else { y0 = at(ptrdiff_t(i) - 1); y1 = at(ptrdiff_t(i)); y2 = at(ptrdiff_t(i) + 1); y3 = at(ptrdiff_t(i) + 2); }
    const float c1 = .5f * (y2 - y0), c2 = y0 - 2.5f * y1 + 2.f * y2 - .5f * y3, c3 = .5f * (y3 - y0) + 1.5f * (y1 - y2);
    return ((c3 * t + c2) * t + c1) * t + y1;
}

std::string upper(std::string s) {
    for (char &c : s) c = char(std::toupper(static_cast<unsigned char>(c)));
    return s;
}

// Whitespace-separated tokens; "double quoted" tokens may contain spaces. '#' outside quotes starts a comment.
bool tokenize(const std::string &line, std::vector<std::string> &tok) {
    tok.clear();
    size_t i = 0;
    while (i < line.size()) {
        while (i < line.size() && std::isspace(static_cast<unsigned char>(line[i]))) ++i;
        if (i >= line.size() || line[i] == '#') break;
        std::string t;
        if (line[i] == '"') {
            const size_t e = line.find('"', i + 1);
            if (e == std::string::npos) return false;
            t = line.substr(i + 1, e - i - 1);
            i = e + 1;
        } else {
            while (i < line.size() && !std::isspace(static_cast<unsigned char>(line[i]))) t.push_back(line[i++]);
        }
        tok.push_back(t);
    }
    return true;
}

// Trim leading/trailing silence, cap the length with a fade, normalise loudness: the loudest 50 ms window to
// -18 dBFS RMS with the sample peak at most -1 dBFS.
void condition(std::vector<float> &pcm, unsigned ch, float max_seconds, bool truncated, bool normalise) {
    size_t n = pcm.size() / ch;
    if (!n) return;
    auto peak_at = [&](size_t f) { float p = 0; for (unsigned k = 0; k < ch; ++k) p = std::max(p, std::fabs(pcm[f * ch + k])); return p; };
    float peak = 0;
    for (float v : pcm) peak = std::max(peak, std::fabs(v));
    if (peak <= 1e-6f) { pcm.clear(); return; }
    const float floor = peak * 0.002f;  // -54 dB below the clip peak
    size_t first = 0, last = n;
    while (first < n && peak_at(first) < floor) ++first;
    while (last > first && peak_at(last - 1) < floor) --last;
    first = first > SoundEngine::kRate / 200 ? first - SoundEngine::kRate / 200 : 0;  // keep 5 ms before the onset
    const size_t cap = size_t(std::max(.05f, max_seconds) * float(SoundEngine::kRate));
    bool cut = truncated;
    if (last - first > cap) { last = first + cap; cut = true; }
    std::vector<float> out(pcm.begin() + std::ptrdiff_t(first * ch), pcm.begin() + std::ptrdiff_t(last * ch));
    pcm.swap(out);
    n = pcm.size() / ch;
    const size_t fade_in = std::min<size_t>(n, SoundEngine::kRate / 500);  // 2 ms
    const size_t fade_out = std::min<size_t>(n, cut ? SoundEngine::kRate / 8 : SoundEngine::kRate / 200);
    for (size_t f = 0; f < fade_in; ++f) for (unsigned k = 0; k < ch; ++k) pcm[f * ch + k] *= float(f) / float(fade_in);
    for (size_t f = 0; f < fade_out; ++f) {
        const float g = float(f) / float(fade_out);
        for (unsigned k = 0; k < ch; ++k) pcm[(n - 1 - f) * ch + k] *= g * g;
    }
    if (!normalise) return;
    const size_t win = SoundEngine::kRate / 20;
    double best = 0, acc = 0;
    for (size_t f = 0; f < n; ++f) {
        for (unsigned k = 0; k < ch; ++k) acc += double(pcm[f * ch + k]) * pcm[f * ch + k];
        if (f >= win) for (unsigned k = 0; k < ch; ++k) acc -= double(pcm[(f - win) * ch + k]) * pcm[(f - win) * ch + k];
        best = std::max(best, acc);
    }
    const double rms = std::sqrt(best / double(std::min(n, win) * ch));
    peak = 0;
    for (float v : pcm) peak = std::max(peak, std::fabs(v));
    if (rms <= 1e-7 || peak <= 1e-7f) return;
    const float g = std::min(float(0.1259 / rms), 0.8913f / peak);  // -18 dBFS RMS, peak <= -1 dBFS
    for (float &v : pcm) v *= g;
}

// Makes a stereo bed loopable: the last `fade` frames are crossfaded (equal power) into the start and dropped.
// The whole bed is normalised to -20 dBFS RMS (transients soft-limited below -1 dBFS) so beds sit by their map gain alone.
bool make_bed(const std::vector<float> &stereo, std::vector<int16_t> &out) {
    const size_t n = stereo.size() / 2;
    const size_t fade = std::min<size_t>(SoundEngine::kRate * 2, n / 4);
    if (n < SoundEngine::kRate * 4 || fade < SoundEngine::kRate / 4) return false;
    float peak = 0;
    for (float v : stereo) peak = std::max(peak, std::fabs(v));
    if (peak <= 1e-5f) return false;
    double acc = 0;
    for (float v : stereo) acc += double(v) * v;
    const double rms = std::sqrt(acc / double(stereo.size()));
    // Every bed reaches -20 dBFS RMS, so the alternatives of one bed line play at the same level; the rare transient
    // that would then pass 0.7 is soft-limited (tanh knee, ceiling -1 dBFS) instead of turning the whole bed down.
    const float g = float(0.1 / std::max(rms, 1e-7));
    auto limit = [](float v) {
        const float a = std::fabs(v);
        return a <= .7f ? v : std::copysign(.7f + .1913f * std::tanh((a - .7f) / .1913f), v);
    };
    const size_t body = n - fade;
    out.resize(body * 2);
    for (size_t f = 0; f < body; ++f)
        for (size_t c = 0; c < 2; ++c) {
            float v = stereo[f * 2 + c];
            if (f < fade) {
                const float t = float(f) / float(fade);
                v = v * std::sin(t * kPi / 2) + stereo[(body + f) * 2 + c] * std::cos(t * kPi / 2);
            }
            out[f * 2 + c] = int16_t(std::clamp(limit(v * g), -1.f, 1.f) * 32767.f);
        }
    return true;
}

// Ambience scope token: REALM (0..255), L<level id> (L0x201 = mountain level 1) or default.
bool parse_scope(const std::string &t, int &scope) {
    if (t == "default") { scope = -2; return true; }
    const bool level = !t.empty() && (t[0] == 'L' || t[0] == 'l');
    char *e = nullptr;
    const long v = std::strtol(t.c_str() + (level ? 1 : 0), &e, 0);
    if (!e || *e || e == t.c_str() + (level ? 1 : 0) || v < 0 || v > (level ? 0xFFFF : 255)) return false;
    scope = level ? int(kLevelScope | v) : int(v);
    return true;
}

}  // namespace

struct SoundEngine::Impl {
    mutable std::mutex m;
    std::vector<Clip> clips;
    std::vector<Rule> rules;
    std::unordered_map<std::string, std::vector<int>> by_key;
    std::vector<Voice> voices;
    std::vector<BedClip> bed_clips;
    std::vector<Bed> beds;
    int ambience_realm = -1;  // realm whose beds play (-1: none, outside play)
    int ambience_level = -1;  // level id (0x8021CBE8) while in play
    std::vector<Spot> spots;
    std::vector<AmbVerb> verbs;
    double spot_clock = 0;    // seconds of mixed audio (spot retrigger clock)
    float master = 1.f;
    float listener[3] = {0, 0, 0};
    float yaw = 0;
    double mix_rate = kRate, start_delay = 0;
    uint64_t serial = 0;
    uint32_t rng = 0x9E3779B9u;
    float limiter = 1.f;
    std::array<uint64_t, 64> suppress{};
    uint64_t layout_signature = 0;
    bool any_replace = false, armed = false;
    SoundEngineStats st;
    std::vector<float> bus, send;

    // Realm reverb (phase 4): an 8-line feedback delay network with a Householder matrix and per-line damping, fed
    // by a send from every voice (more from distant ones), generated in code - no recorded impulse responses. Each
    // realm sets decay, brightness and level; changes glide so a realm transition never clicks.
    struct Fdn {
        static constexpr int N = 8;
        static constexpr int base[N] = {2477, 2593, 2399, 2287, 2053, 2179, 1913, 1801};  // mutually prime, 37-54 ms
        std::array<std::vector<float>, N> line;
        std::array<size_t, N> pos{};
        std::array<float, N> low{};
        float rt60 = 1.2f, damp = .5f, wet = 0.f;  // current (gliding) parameters
        std::array<float, N> g{};
        void init() { for (int i = 0; i < N; ++i) line[size_t(i)].assign(size_t(base[i]), 0.f); }
        void set(float t60, float dmp, float w, double rate, float glide) {
            rt60 += (t60 - rt60) * glide; damp += (dmp - damp) * glide; wet += (w - wet) * glide;
            // g depends only on (rt60, rate): reuse the eight pow() results while both are unchanged.
            if (!g_valid || rt60 != g_rt60 || rate != g_rate) {
                for (int i = 0; i < N; ++i) g[size_t(i)] = std::pow(10.f, -3.f * float(base[i]) / (std::max(rt60, .1f) * float(rate)));
                g_rt60 = rt60; g_rate = rate; g_valid = true;
            }
        }
        // True when every delay line and damping state is exactly +-0: with a zero input the network then emits +0
        // and stays zero, so run() can be skipped without changing any output bit.
        bool all_zero() const {
            for (int i = 0; i < N; ++i) {
                if (low[size_t(i)] != 0.f) return false;
                const auto &ln = line[size_t(i)];
                for (float v : ln) if (v != 0.f) return false;
            }
            return true;
        }
        float g_rt60 = 0.f; double g_rate = 0.0; bool g_valid = false;
        void run(float in, float &l, float &r) {
            float y[N], sum = 0;
            for (int i = 0; i < N; ++i) {
                auto &ln = line[size_t(i)];
                low[size_t(i)] += damp * (ln[pos[size_t(i)]] - low[size_t(i)]);
                y[i] = low[size_t(i)] * g[size_t(i)];
                sum += y[i];
            }
            sum *= 2.f / N;
            l = r = 0;
            for (int i = 0; i < N; ++i) {
                auto &ln = line[size_t(i)];
                ln[pos[size_t(i)]] = y[i] - sum + in;
                if (++pos[size_t(i)] >= ln.size()) pos[size_t(i)] = 0;
                (i & 1 ? r : l) += y[i];
            }
            l *= wet * .5f; r *= wet * .5f;
        }
    } fdn;
    bool fdn_ready = false;
    size_t verb_tail = 0;
    // rt60 s, damping (higher = brighter), wet level: index = realm (docs/audio/SOUND_ENGINE.md).
    static constexpr float kRealmVerb[13][3] = {
        {1.2f, .45f, .16f},                                   // 0 / unknown
        {1.9f, .40f, .24f}, {0.9f, .55f, .12f}, {0.7f, .60f, .09f}, {1.0f, .35f, .13f},  // castle mountain desert forest
        {3.6f, .38f, .30f}, {2.3f, .30f, .26f}, {1.3f, .45f, .15f}, {1.0f, .50f, .13f},  // cathedral hell town battle
        {2.1f, .55f, .22f}, {3.0f, .35f, .28f}, {0.8f, .60f, .10f}, {1.6f, .42f, .20f},  // ice dream sky secret
    };

    float rand01() { rng ^= rng << 13; rng ^= rng >> 17; rng ^= rng << 5; return float(rng >> 8) / 16777216.f; }

    void install(std::vector<Clip> c, std::vector<Rule> r, std::vector<BedClip> bc, std::vector<Bed> b, float m) {
        std::lock_guard<std::mutex> lock(this->m);
        clips = std::move(c);
        rules = std::move(r);
        by_key.clear();
        for (size_t i = 0; i < rules.size(); ++i) by_key[rules[i].key].push_back(int(i));
        voices.clear();
        bed_clips = std::move(bc);
        beds = std::move(b);
        master = m;
        any_replace = std::any_of(rules.begin(), rules.end(), [](const Rule &x) { return x.replace; });
        layout_signature = 0;
        st = {};
        st.rules = unsigned(rules.size());
        st.clips = unsigned(clips.size());
        for (const auto &x : clips) st.clip_bytes += x.pcm.size() * sizeof(int16_t);
        for (const auto &x : bed_clips) st.clip_bytes += x.streamed() ? x.ogg->size() : x.pcm.size() * sizeof(int16_t);
        st.beds = unsigned(beds.size());
        spots.clear();
        for (auto &x : rules) x.ambient = x.bank == "AMBSPOT";
        for (size_t i = 0; i < rules.size(); ++i) {
            if (rules[i].bank != "AMBSPOT") continue;
            Spot sp;
            sp.rule = int(i);
            const int got = std::sscanf(rules[i].name.c_str(), "S%d_%f_%f_%f_%f_M%f", &sp.scope, &sp.min_s, &sp.max_s, &sp.near_d,
                                        &sp.far_d, &sp.move);
            if (got >= 5 && sp.min_s > 0 && sp.max_s >= sp.min_s && sp.far_d >= sp.near_d) {
                if (got < 6) sp.move = 0;
                spots.push_back(sp);
            }
        }
        verbs.clear();
        for (const auto &r : rules) {
            AmbVerb v;
            if (r.bank == "AMBVERB" && std::sscanf(r.name.c_str(), "S%d_%f_%f_%f", &v.scope, &v.rt60, &v.damp, &v.wet) == 4)
                verbs.push_back(v);
        }
        std::vector<int> seen;
        for (auto &b : beds) {
            const bool main = std::find(seen.begin(), seen.end(), b.realm) == seen.end();
            if (main) seen.push_back(b.realm);
            b.swell_db = main ? 1.5f : 4.f;
            b.ph1 = rand01() * 2 * kPi; b.ph2 = rand01() * 2 * kPi;
            b.hz1 = .03f + .05f * rand01(); b.hz2 = .011f + .03f * rand01();
        }
    }

    // The scope that plays for the current level: its own entries, else its realm's, else the default (-2).
    template <class V, class Get> int active_scope(const V &v, Get get) const {
        if (ambience_realm < 0) return -1;
        bool realm = false, def = false;
        for (const auto &x : v) {
            const int s = get(x);
            if (ambience_level >= 0 && s == (kLevelScope | ambience_level)) return s;
            realm |= s == ambience_realm;
            def |= s == -2;
        }
        return realm ? ambience_realm : def ? -2 : -1;
    }

    void run_spots(size_t frames) {
        const double dt = double(frames) / mix_rate;
        spot_clock += dt;
        const int scope = active_scope(spots, [](const Spot &s) { return s.scope; });
        for (auto &s : spots) {
            if (s.scope != scope || scope == -1) { s.wait = -1; continue; }
            if (s.wait < 0) { s.wait = s.min_s * .3 + double(rand01()) * s.max_s; continue; }  // entering: stagger
            s.wait -= dt;
            if (s.wait > 0) continue;
            s.wait = s.min_s + double(rand01()) * (s.max_s - s.min_s);
            SoundEvent e{};
            const float a = rand01() * 2.f * kPi, dist = s.near_d + rand01() * (s.far_d - s.near_d);
            e.has_pos = true;
            e.pos[0] = listener[0] + std::cos(a) * dist;
            e.pos[1] = listener[1] + (rand01() - .5f) * 4.f;
            e.pos[2] = listener[2] + std::sin(a) * dist;
            e.game_time = float(spot_clock);
            float vel[3] = {0, 0, 0};
            if (s.move > 0) {  // fly-by: from FAR on one side, passing NEAR beside the listener, out the other side
                const float side = rand01() < .5f ? -1.f : 1.f;
                e.pos[0] = listener[0] + std::cos(a) * s.far_d;
                e.pos[2] = listener[2] + std::sin(a) * s.far_d;
                const float px = listener[0] - std::sin(a) * side * s.near_d, pz = listener[2] + std::cos(a) * side * s.near_d;
                const float dx = px - e.pos[0], dz = pz - e.pos[2], len = std::max(1e-3f, std::sqrt(dx * dx + dz * dz));
                vel[0] = dx / len * s.move; vel[2] = dz / len * s.move;
            }
            const uint64_t before = serial;
            start(s.rule, e);
            if (s.move > 0 && serial != before && !voices.empty() && voices.back().serial == serial) {
                std::copy(vel, vel + 3, voices.back().vel);
                voices.back().moving = true;
            }
        }
    }

    void spatialise(const Voice &v, float &gl, float &gr, float &lp) const {
        if (!v.spatial || !v.has_pos) { gl = gr = v.gain; lp = 1.f; return; }
        const float dx = v.src[0] - listener[0], dy = v.src[1] - listener[1], dz = v.src[2] - listener[2];
        const float right = dx * -std::cos(yaw) + dz * std::sin(yaw);
        const float front = dx * -std::sin(yaw) + dz * -std::cos(yaw);
        const float flat = std::sqrt(right * right + front * front);
        const float dist = std::sqrt(flat * flat + dy * dy);
        // Pan: the lateral share of the direction; close sources stay near the centre, 15% always reaches the far ear.
        float x = flat > 1e-3f ? right / flat : 0.f;
        x *= .85f * std::min(1.f, flat / 4.f);
        gl = std::sqrt(.5f * (1.f - x));
        gr = std::sqrt(.5f * (1.f + x));
        const float atten = 1.f / (1.f + std::max(0.f, dist - 8.f) / 25.f);
        const bool behind = front < 0.f;
        float cutoff = 20000.f / (1.f + dist / 45.f);  // air absorption
        if (behind) cutoff = std::min(cutoff, 20000.f - 13000.f * std::min(1.f, -front / std::max(flat, 1e-3f)));  // head shadow
        const float g = v.gain * atten * (behind ? .88f : 1.f);
        gl *= g; gr *= g;
        lp = std::min(1.f, 1.f - std::exp(-2.f * kPi * cutoff / float(mix_rate)));
    }

    void start(int ri, const SoundEvent &e) {
        Rule &r = rules[size_t(ri)];
        if (r.clips.empty()) return;
        if (std::fabs(e.game_time - r.last_time) < .03f) { ++st.skipped_retrigger; return; }
        if (r.chance < 1.f && rand01() >= r.chance) { ++st.skipped_chance; return; }
        int pick = r.clips[size_t(rand01() * float(r.clips.size())) % r.clips.size()];
        if (r.clips.size() > 1 && pick == r.last_clip)
            pick = r.clips[(size_t(std::find(r.clips.begin(), r.clips.end(), pick) - r.clips.begin()) + 1) % r.clips.size()];
        r.last_clip = pick;
        r.last_time = e.game_time;
        unsigned same = 0;
        size_t oldest_same = SIZE_MAX;
        for (size_t i = 0; i < voices.size(); ++i)
            if (voices[i].rule == ri) { ++same; if (oldest_same == SIZE_MAX || voices[i].serial < voices[oldest_same].serial) oldest_same = i; }
        if (same >= kMaxPerRule) { voices.erase(voices.begin() + std::ptrdiff_t(oldest_same)); ++st.stolen; }
        if (voices.size() >= kMaxVoices) {
            voices.erase(std::min_element(voices.begin(), voices.end(), [](const Voice &a, const Voice &b) { return a.serial < b.serial; }));
            ++st.stolen;
        }
        Voice v;
        v.clip = &clips[size_t(pick)];
        v.rule = ri;
        const float pitch = 1.f + r.pitch_var * (2.f * rand01() - 1.f);
        v.step = double(kRate) / mix_rate * pitch;
        v.wait = size_t((start_delay + r.delay) * mix_rate);
        const float vol = e.has_cue && e.volume > 0 ? std::min(1.f, float(e.volume) / 255.f) : 1.f;
        v.gain = r.gain * vol * std::pow(10.f, (rand01() - .5f) * 2.f / 20.f);  // +-1 dB
        v.spatial = r.spatial;
        v.has_pos = e.has_pos;
        if (e.has_pos) std::copy(e.pos, e.pos + 3, v.src);
        v.pos_addr = e.pos_addr;
        v.serial = ++serial;
        voices.push_back(v);
        ++st.started;
    }

    // Runs every rule of BANK/NAME for a synthetic event (no DCS command exists for it). Returns whether the key has rules.
    bool fire(const std::string &bank, const std::string &name, const SoundEvent &e) {
        const auto it = by_key.find(upper(bank) + "/" + upper(name));
        if (it == by_key.end()) return false;
        for (int ri : it->second) start(ri, e);
        return true;
    }

    // Boss move tap. Reads the boss critter records and raises a cue when a record enters a move that has no sound in the
    // arcade data (the ROAR / TAUNT moves of Dragon, Chimera, Genie, Yeti, Wraith). Read-only: only guest RAM reads and
    // host voices, and only while a boss level is in play (G_BOSS_FIGHT names the first critter record).
    struct BossTap {
        bool primed = false;
        int16_t move[4] = {-2, -2, -2, -2};
        float used[4] = {0, 0, 0, 0};
    } tap;

    static const char *boss_cue(uint32_t level, int rec, const GuestRam &r, uint32_t name_addr, std::string &bank) {
        auto is = [&](const char *n) { return r.name_is(name_addr, n); };
        switch (level) {
            case 0x1E: if (rec == 0 && (is("START") || is("TAUNT") || is("ROAR"))) { bank = "DRAGON"; return "S_DRGROAR"; } break;
            case 0x1F:  // records: 0 body, 1 eagle head, 2 lion head, 3 snake head (S_CHIMPAIN numbering: snake 1, lion 2, eagle 3, body 4)
                if (is("ROAR")) { static const char *k[4] = {"S_CHIMROAR4", "S_CHIMROAR3", "S_CHIMROAR2", "S_CHIMROAR1"}; bank = "CHIMERA"; return k[rec & 3]; }
                break;
            case 0x20: if (rec == 0 && (is("TAUNT") || is("ROAR"))) { bank = "GENIE"; return "S_DJINNROAR"; } break;
            case 0x23: if (rec == 0 && (is("TAUNT") || is("ROAR"))) { bank = "YETI"; return "S_YETIROAR"; } break;
            case 0x24: if (rec == 0 && (is("TAUNT") || is("ROAR"))) { bank = "WRAITH"; return "S_WRAITHROAR"; } break;
            default: break;
        }
        return nullptr;
    }

    void boss_tap(const GuestRam &r) {
        constexpr uint32_t kBossFight = 0x8021D168u, kBossRec = 0x80236990u, kRecStride = 0x288u;
        const uint32_t level = r.u32(sound_tap::kLevel);
        const bool boss = r.u32(sound_tap::kGameState) == 0x400Fu && r.u32(kGsLoading) == 0 && level >= 0x1Eu && level <= 0x28u &&
                          r.u32(kBossFight) == kBossRec && r.u32(kBossRec) != 0;
        if (!boss) { tap.primed = false; return; }
        const bool prime = !tap.primed;  // first sight of a fight (or of the map): learn the moves, raise nothing
        for (int i = 0; i < (level == 0x1F ? 4 : 1); ++i) {
            const uint32_t rec = kBossRec + uint32_t(i) * kRecStride, type = r.u32(rec);
            const int16_t move = type ? r.s16(rec + 0x100) : int16_t(-1);
            const uint32_t used_tab = r.u32(rec + 0x1AC);
            const float used = move >= 0 && used_tab ? r.f32(used_tab + 4u * uint32_t(move)) : 0.f;
            const bool entered = move >= 0 && (move != tap.move[i] || (std::isfinite(used) && used > tap.used[i] + .25f));
            const int16_t before = tap.move[i];
            tap.move[i] = move;
            tap.used[i] = used;
            (void)before;
            if (prime || !entered || move >= r.s16(type + 0xEC)) continue;
            const uint32_t tbl = r.u32(type + 0x100);
            std::string bank;
            const char *name = boss_cue(level, i, r, tbl + uint32_t(move) * 0x80u + 8u, bank);
            if (!name) continue;
            SoundEvent e;
            e.bank = bank;
            e.name = name;
            e.game_time = r.f32(sound_tap::kGameTime);
            e.has_pos = r.ok(rec + 0x30, 12);
            e.pos_addr = rec + 0x30;
            if (e.has_pos) for (int k = 0; k < 3; ++k) e.pos[k] = r.f32(rec + 0x30 + 4u * uint32_t(k));
            if (fire(bank, name, e)) ++st.boss_cues;
            if (static const char *lp = std::getenv("GDL_BOSS_CUE_LOG"); lp && *lp) {
                static FILE *f = std::fopen(lp, "w");
                if (f) { std::fprintf(f, "t=%.3f level=0x%X rec=%d move=%d used=%.3f -> %s/%s\n", double(e.game_time), level, i, int(move), double(used), bank.c_str(), name); std::fflush(f); }
            }
        }
        tap.primed = true;
    }
};

SoundEngine::SoundEngine() : impl_(std::make_unique<Impl>()) {}
SoundEngine::~SoundEngine() = default;

bool SoundEngine::load_map(const std::string &path, std::string &error, std::vector<std::string> *warnings) {
    auto &d = *impl_;
    {
        std::ifstream probe(utf8_path(path), std::ios::binary);
        char magic[8] = {};
        if (probe.read(magic, 8) && std::memcmp(magic, "GDLSND1", 8) == 0) return load_pack(path, error);
    }
    std::ifstream in(utf8_path(path));
    if (!in) { error = "cannot open sound map " + path; return false; }
    const auto base = utf8_path(path).parent_path();
    std::map<std::string, int> clip_by_key;  // path | channels | max | norm
    std::vector<Clip> clips;
    std::vector<Rule> rules;
    std::unordered_map<std::string, std::vector<int>> by_key;
    std::vector<BedClip> bed_clips;
    std::vector<Bed> beds;
    float master = 1.f;
    std::string line;
    std::vector<std::string> tok;
    int lineno = 0;
    while (std::getline(in, line)) {
        ++lineno;
        auto fail = [&](const std::string &why) { error = path + ":" + std::to_string(lineno) + ": " + why; return false; };
        if (!tokenize(line, tok)) return fail("unterminated quote");
        if (tok.empty()) continue;
        if (tok[0] == "master_gain_db") {
            if (tok.size() != 2) return fail("master_gain_db takes one number");
            master = std::pow(10.f, std::strtof(tok[1].c_str(), nullptr) / 20.f);
            continue;
        }
        if (tok[0] == "ambverb") {  // ambverb SCOPE RT60 DAMP WET: the engine reverb while SCOPE plays
            int scope = 0;
            if (tok.size() != 5 || !parse_scope(tok[1], scope)) return fail("expected ambverb SCOPE RT60 DAMP WET");
            float v[3];
            for (int i = 0; i < 3; ++i) {
                char *e = nullptr;
                v[i] = std::strtof(tok[size_t(2 + i)].c_str(), &e);
                if (!e || *e || !std::isfinite(v[i])) return fail("bad number " + tok[size_t(2 + i)]);
            }
            if (v[0] < .1f || v[0] > 12 || v[1] < 0 || v[1] > 1 || v[2] < 0 || v[2] > 1) return fail("ambverb needs RT60 0.1..12, DAMP 0..1, WET 0..1");
            char name[96];
            std::snprintf(name, sizeof name, "AMBVERB/S%d_%g_%g_%g", scope, double(v[0]), double(v[1]), double(v[2]));
            Rule r;
            r.key = upper(name);
            r.bank = "AMBVERB";
            r.name = r.key.substr(8);
            r.spatial = false;
            by_key[r.key].push_back(int(rules.size()));
            rules.push_back(std::move(r));
            continue;
        }
        if (tok[0] == "ambspot") {  // ambspot SCOPE GAIN_DB MIN_S MAX_S NEAR FAR [pitch=P] [max=S] FILE [FILE ...]
            if (tok.size() < 8) return fail("expected ambspot SCOPE GAIN_DB MIN_S MAX_S NEAR FAR [pitch=P] [max=S] FILE [FILE...]");
            int scope = 0;
            if (!parse_scope(tok[1], scope)) return fail("bad SCOPE (REALM 0..255, L<level id> or default)");
            float v[5];
            for (int i = 0; i < 5; ++i) {
                char *e = nullptr;
                v[i] = std::strtof(tok[size_t(2 + i)].c_str(), &e);
                if (!e || *e || !std::isfinite(v[i])) return fail("bad number " + tok[size_t(2 + i)]);
            }
            if (v[1] < .5f || v[2] < v[1] || v[3] < 0 || v[4] < v[3]) return fail("ambspot needs 0.5 <= MIN <= MAX and 0 <= NEAR <= FAR");
            char name[96];
            float move = 0;
            for (size_t i = 7; i < tok.size(); ++i)
                if (tok[i].rfind("move=", 0) == 0) {
                    char *e = nullptr;
                    move = std::strtof(tok[i].c_str() + 5, &e);
                    if (!e || *e || move < 0 || move > 200) return fail("move= for ambspot must be 0..200 units per second");
                }
            if (move > 0)
                std::snprintf(name, sizeof name, "AMBSPOT/S%d_%g_%g_%g_%g_M%g_%d", scope, double(v[1]), double(v[2]), double(v[3]), double(v[4]),
                              double(move), lineno);
            else
                std::snprintf(name, sizeof name, "AMBSPOT/S%d_%g_%g_%g_%g_%d", scope, double(v[1]), double(v[2]), double(v[3]), double(v[4]), lineno);
            // Rewritten as an ordinary spatial layer rule: KEY layer GAIN pitch FILE... (max default 12 s).
            std::vector<std::string> rt = {name, "layer", tok[2], "0.04"};
            bool has_max = false;
            for (size_t i = 7; i < tok.size(); ++i) {
                if (tok[i].rfind("pitch=", 0) == 0) { rt[3] = tok[i].substr(6); continue; }
                if (tok[i].rfind("move=", 0) == 0) continue;
                has_max |= tok[i].rfind("max=", 0) == 0;
                rt.push_back(tok[i]);
            }
            if (!has_max) rt.insert(rt.begin() + 4, "max=12");
            tok.swap(rt);
        } else if (tok[0] == "ambience") {  // ambience REALM|default GAIN_DB [max=S] FILE [FILE ...]
            if (tok.size() < 4) return fail("expected ambience REALM|default GAIN_DB [max=S] FILE [FILE...]");
            Bed b;
            char *e = nullptr;
            if (!parse_scope(tok[1], b.realm)) return fail("bad REALM (REALM 0..255, L<level id> or default)");
            const float db = std::strtof(tok[2].c_str(), &e);
            if (!e || *e || !std::isfinite(db)) return fail("bad GAIN_DB");
            b.gain = std::pow(10.f, db / 20.f);
            float max_s = 30.f;
            for (size_t i = 3; i < tok.size(); ++i) {
                if (tok[i].rfind("max=", 0) == 0) {
                    max_s = std::strtof(tok[i].c_str() + 4, &e);
                    if (!e || *e || max_s < 5 || max_s > 120) return fail("max= for ambience must be 5..120");
                    continue;
                }
                const std::string file = utf8_string(base / utf8_path(tok[i]));
                // A file several beds share (palettes reused across levels) is decoded and stored once.
                const std::string bed_key = "bed|" + file + "|" + std::to_string(max_s);
                if (auto it = clip_by_key.find(bed_key); it != clip_by_key.end()) { b.clips.push_back(it->second); continue; }
                DecodedAudio a;
                std::string why;
                if (!decode_audio_file(file, a, why, kRate, 2, uint64_t(max_s * kRate))) {
                    if (warnings) warnings->push_back(why);
                    continue;
                }
                BedClip c;
                if (!make_bed(a.pcm, c.pcm)) {
                    if (warnings) warnings->push_back("ambience too short or silent: " + file);
                    continue;
                }
                bed_clips.push_back(std::move(c));
                b.clips.push_back(int(bed_clips.size()) - 1);
                clip_by_key[bed_key] = b.clips.back();
            }
            if (b.clips.empty()) {
                if (warnings) warnings->push_back("ambience " + tok[1] + ": no playable file, bed dropped");
                continue;
            }
            beds.push_back(std::move(b));
            continue;
        }
        if (tok.size() < 5) return fail("expected KEY MODE GAIN_DB PITCH_VAR [OPTION=VALUE ...] FILE [FILE...]");
        Rule r;
        r.key = upper(tok[0]);
        const auto slash = r.key.find('/');
        if (slash == std::string::npos || slash == 0 || slash + 1 >= r.key.size()) return fail("KEY must be BANK/NAME");
        r.bank = r.key.substr(0, slash);
        r.name = r.key.substr(slash + 1);
        std::string mode = tok[1];
        if (mode.size() > 3 && mode.compare(mode.size() - 3, 3, "-2d") == 0) { r.spatial = false; mode.resize(mode.size() - 3); }
        if (mode == "replace") r.replace = true;
        else if (mode != "layer") return fail("MODE must be replace, layer, replace-2d or layer-2d");
        char *end = nullptr;
        const float db = std::strtof(tok[2].c_str(), &end);
        if (!end || *end || !std::isfinite(db)) return fail("bad GAIN_DB");
        r.gain = std::pow(10.f, db / 20.f);
        r.pitch_var = std::strtof(tok[3].c_str(), &end);
        if (!end || *end || r.pitch_var < 0 || r.pitch_var > .5f) return fail("PITCH_VAR must be 0..0.5");
        std::vector<std::string> files;
        for (size_t i = 4; i < tok.size(); ++i) {
            const auto eq = tok[i].find('=');
            if (eq == std::string::npos || tok[i].find_first_of("/\\.") < eq) { files.push_back(tok[i]); continue; }
            const std::string k = tok[i].substr(0, eq), v = tok[i].substr(eq + 1);
            const float f = std::strtof(v.c_str(), &end);
            const bool num = end && !*end && std::isfinite(f);
            if (k == "max" && num && f > 0 && f <= 30) r.max_seconds = f;
            else if (k == "chance" && num && f >= 0 && f <= 1) r.chance = f;
            else if (k == "delay" && num && f >= 0 && f <= 2) r.delay = f;
            else if (k == "norm" && (v == "on" || v == "off")) r.normalise = v == "on";
            else return fail("unknown or invalid option " + tok[i] + " (max=, chance=, delay=, norm=on|off)");
        }
        if (files.empty()) return fail("rule has no files");
        const unsigned channels = r.spatial ? 1u : 2u;
        for (const auto &file_tok : files) {
            const std::string file = utf8_string(base / utf8_path(file_tok));
            char key[64];
            std::snprintf(key, sizeof key, "|%u|%.3f|%d", channels, double(r.max_seconds), int(r.normalise));
            if (auto it = clip_by_key.find(file + key); it != clip_by_key.end()) { r.clips.push_back(it->second); continue; }
            DecodedAudio a;
            std::string why;
            if (!decode_audio_file(file, a, why, kRate, channels, uint64_t(double(r.max_seconds + 1.f) * kRate))) {
                if (warnings) warnings->push_back(why);
                continue;
            }
            condition(a.pcm, a.channels, r.max_seconds, a.truncated, r.normalise);
            if (a.pcm.empty()) { if (warnings) warnings->push_back("silent file " + file); continue; }
            Clip c;
            c.channels = a.channels;
            c.pcm.resize(a.pcm.size());
            for (size_t k = 0; k < a.pcm.size(); ++k) c.pcm[k] = int16_t(std::clamp(a.pcm[k], -1.f, 1.f) * 32767.f);
            clips.push_back(std::move(c));
            const int id = int(clips.size()) - 1;
            clip_by_key[file + key] = id;
            r.clips.push_back(id);
        }
        if (r.clips.empty()) { if (warnings) warnings->push_back(r.key + ": no playable file, rule dropped"); continue; }
        by_key[r.key].push_back(int(rules.size()));
        rules.push_back(std::move(r));
    }
    d.install(std::move(clips), std::move(rules), std::move(bed_clips), std::move(beds), master);
    return true;
}

// ---- HD sound pack (.gdlsnd) ----------------------------------------------------------------------------------
// The loaded design with every clip already decoded, conditioned and stored as 16-bit PCM at kRate, so the player
// loads it without decoding the source library (and the library files themselves are never shipped loose).
// Little-endian: "GDLSND1\0", u32 version 1, u32 rate, f32 master, u32 rule count, rules
// {str key, u8 replace, u8 spatial, f32 gain, pitch_var, chance, delay, u32 n, u32 clip[n]}, u32 clip count, clips
// {u32 channels, u32 samples, i16 pcm[samples]}, u32 bed count, beds {i32 realm, f32 gain, u32 n, u32 clip[n]},
// u32 bed clip count, bed clips {u32 samples, i16 pcm[samples]}, "END1". Strings are u32 length + bytes.
// Version 2 is identical except that every "u32 samples, i16 pcm[samples]" becomes "u32 samples, u32 bytes,
// u8 ogg[bytes]": one Ogg Vorbis stream at kRate with the clip's channels (bed clips are stereo) whose decoded
// length is at least samples interleaved values; the decoder keeps exactly samples. Written by
// tools/audio/compress_sound_pack.py from a version 1 pack; decoded on all cores at load.
namespace {
constexpr char kPackMagic[8] = {'G', 'D', 'L', 'S', 'N', 'D', '1', 0};
struct VorbisJob { std::vector<int16_t> *dst; unsigned channels; std::string ogg; bool opus = false; };
bool decode_opus(VorbisJob &j, std::string &why) {
    OpusIndex ix;
    if (!ix.parse(j.ogg) || ix.channels != j.channels) { why = "bad Opus clip"; return false; }
    const size_t want = j.dst->size(), skip = size_t(ix.preskip) * j.channels;
    if (ix.samples() * j.channels < want + skip) { why = "Opus clip decodes short"; return false; }
    int err = 0;
    OpusDecoder *od = opus_decoder_create(48000, int(j.channels), &err);
    if (err != OPUS_OK) { why = "cannot create an Opus decoder"; return false; }
    std::vector<int16_t> tmp(size_t(ix.frame) * j.channels);
    size_t pos = 0;  // interleaved samples decoded so far (pre-skip included)
    for (size_t k = 0; k < ix.off.size() && pos < want + skip; ++k) {
        const int r = opus_decode(od, reinterpret_cast<const unsigned char *>(j.ogg.data() + ix.off[k]), opus_int32(ix.len[k]), tmp.data(), int(ix.frame), 0);
        if (r <= 0) { opus_decoder_destroy(od); why = "Opus packet does not decode"; return false; }
        for (size_t i = 0; i < size_t(r) * j.channels; ++i, ++pos)
            if (pos >= skip && pos - skip < want) (*j.dst)[pos - skip] = tmp[i];
    }
    opus_decoder_destroy(od);
    if (pos < want + skip) { why = "Opus clip decodes short"; return false; }
    j.ogg.clear(); j.ogg.shrink_to_fit();
    return true;
}
bool decode_vorbis(VorbisJob &j, std::string &why) {
    if (j.opus) return decode_opus(j, why);
    int err = 0;
    stb_vorbis *v = stb_vorbis_open_memory(reinterpret_cast<const unsigned char *>(j.ogg.data()), int(j.ogg.size()), &err, nullptr);
    if (!v) { why = "bad Ogg Vorbis clip (stb_vorbis error " + std::to_string(err) + ")"; return false; }
    const stb_vorbis_info info = stb_vorbis_get_info(v);
    bool ok = unsigned(info.channels) == j.channels && info.sample_rate == SoundEngine::kRate;
    size_t got = 0;
    const size_t want = j.dst->size();
    while (ok && got < want) {
        const int n = stb_vorbis_get_samples_short_interleaved(v, int(j.channels), j.dst->data() + got, int(std::min<size_t>(want - got, 1u << 20)));
        if (n <= 0) break;
        got += size_t(n) * j.channels;
    }
    stb_vorbis_close(v);
    if (!ok) { why = "Ogg Vorbis clip has the wrong channel count or rate"; return false; }
    if (got < want) { why = "Ogg Vorbis clip decodes short (" + std::to_string(got) + " of " + std::to_string(want) + " samples)"; return false; }
    j.ogg.clear(); j.ogg.shrink_to_fit();
    return true;
}
bool decode_vorbis_jobs(std::vector<VorbisJob> &jobs, std::string &why) {
    std::sort(jobs.begin(), jobs.end(), [](const VorbisJob &a, const VorbisJob &b) { return a.ogg.size() > b.ogg.size(); });
    std::atomic<size_t> next{0};
    std::atomic<bool> failed{false};
    std::mutex m;
    auto work = [&] {
        for (size_t i; !failed.load(std::memory_order_relaxed) && (i = next.fetch_add(1)) < jobs.size();) {
            std::string w;
            if (!decode_vorbis(jobs[i], w)) { std::lock_guard<std::mutex> l(m); if (!failed.exchange(true)) why = w; }
        }
    };
    const unsigned n = std::max(1u, std::min<unsigned>(std::thread::hardware_concurrency(), unsigned(jobs.size())));
    std::vector<std::thread> pool;
    for (unsigned i = 1; i < n; ++i) pool.emplace_back(work);
    work();
    for (auto &t : pool) t.join();
    return !failed;
}
struct Writer {
    std::ofstream &o;
    void u32(uint32_t v) { o.write(reinterpret_cast<const char *>(&v), 4); }
    void i32(int32_t v) { o.write(reinterpret_cast<const char *>(&v), 4); }
    void f32(float v) { o.write(reinterpret_cast<const char *>(&v), 4); }
    void u8(uint8_t v) { o.write(reinterpret_cast<const char *>(&v), 1); }
    void str(const std::string &s) { u32(uint32_t(s.size())); o.write(s.data(), std::streamsize(s.size())); }
    void ids(const std::vector<int> &v) { u32(uint32_t(v.size())); for (int x : v) u32(uint32_t(x)); }
    void pcm(const std::vector<int16_t> &v) { u32(uint32_t(v.size())); o.write(reinterpret_cast<const char *>(v.data()), std::streamsize(v.size() * 2)); }
};
struct Reader {
    std::ifstream &in;
    bool ok = true;
    uint32_t version = 1;
    std::vector<VorbisJob> *jobs = nullptr;  // version 2: compressed clips, decoded after the whole pack is read
    template <class T> T get() { T v{}; if (!in.read(reinterpret_cast<char *>(&v), sizeof v)) ok = false; return v; }
    std::string str() { const uint32_t n = get<uint32_t>(); if (!ok || n > 256) { ok = false; return {}; } std::string s(n, '\0'); if (!in.read(s.data(), n)) ok = false; return s; }
    std::vector<int> ids(size_t limit) {
        const uint32_t n = get<uint32_t>();
        std::vector<int> v;
        if (!ok || n > 4096) { ok = false; return v; }
        for (uint32_t i = 0; i < n && ok; ++i) { const uint32_t x = get<uint32_t>(); if (x >= limit) ok = false; v.push_back(int(x)); }
        return v;
    }
    // v must stay at its address until the jobs are decoded (the clip vectors are sized before reading).
    void pcm(std::vector<int16_t> &v, unsigned channels) {
        const uint32_t n = get<uint32_t>();
        if (!ok || n > (1u << 28)) { ok = false; return; }
        v.resize(n);
        if (version == 1) {
            if (!in.read(reinterpret_cast<char *>(v.data()), std::streamsize(size_t(n) * 2))) ok = false;
            return;
        }
        const uint32_t bytes = get<uint32_t>();
        if (!ok || bytes > (1u << 28) || channels == 0 || n % channels) { ok = false; return; }
        VorbisJob j{&v, channels, std::string(bytes, char(0)), version == 3};
        if (!in.read(j.ogg.data(), bytes)) { ok = false; return; }
        jobs->push_back(std::move(j));
    }
    // Version 2 bed clip: kept as its Ogg stream. Checked here (opens, stereo at kRate, long enough) so a bad stream
    // fails the load instead of playing silence.
    void bed(BedClip &c) {
        const uint32_t n = get<uint32_t>(), bytes = get<uint32_t>();
        if (!ok || n < 4 || n % 2 || n > (1u << 28) || bytes > (1u << 28)) { ok = false; return; }
        auto ogg = std::make_shared<std::string>(bytes, char(0));
        if (!in.read(ogg->data(), bytes)) { ok = false; return; }
        if (version == 3) {  // Opus: indexed once here, streamed while it plays
            auto ix = std::make_shared<OpusIndex>();
            if (!ix->parse(*ogg) || ix->channels != 2 || ix->samples() < n / 2 + ix->preskip) { ok = false; return; }
            c.ogg = std::move(ogg);
            c.opus = std::move(ix);
            c.nframes = n / 2;
            return;
        }
        int err = 0;
        stb_vorbis *v = stb_vorbis_open_memory(reinterpret_cast<const unsigned char *>(ogg->data()), int(bytes), &err, nullptr);
        if (!v) { ok = false; return; }
        const stb_vorbis_info info = stb_vorbis_get_info(v);
        const unsigned total = stb_vorbis_stream_length_in_samples(v);
        stb_vorbis_close(v);
        if (info.channels != 2 || info.sample_rate != SoundEngine::kRate || total < n / 2) { ok = false; return; }
        c.ogg = std::move(ogg);
        c.nframes = n / 2;
    }
};
}  // namespace

bool SoundEngine::save_pack(const std::string &path, std::string &error) const {
    auto &d = *impl_;
    std::lock_guard<std::mutex> lock(d.m);
    std::ofstream o(utf8_path(path), std::ios::binary | std::ios::trunc);
    if (!o) { error = "cannot create " + path; return false; }
    Writer w{o};
    o.write(kPackMagic, 8);
    w.u32(1); w.u32(kRate); w.f32(d.master);
    // Rule clip ids index clips; the pack stores them in the same order.
    w.u32(uint32_t(d.rules.size()));
    for (const auto &r : d.rules) {
        w.str(r.key); w.u8(r.replace); w.u8(r.spatial);
        w.f32(r.gain); w.f32(r.pitch_var); w.f32(r.chance); w.f32(r.delay);
        w.ids(r.clips);
    }
    w.u32(uint32_t(d.clips.size()));
    for (const auto &c : d.clips) { w.u32(c.channels); w.pcm(c.pcm); }
    w.u32(uint32_t(d.beds.size()));
    for (const auto &b : d.beds) { w.i32(b.realm); w.f32(b.gain); w.ids(b.clips); }
    w.u32(uint32_t(d.bed_clips.size()));
    for (const auto &c : d.bed_clips) w.pcm(c.decoded());
    o.write("END1", 4);
    o.close();
    if (!o) { error = "write failed: " + path; return false; }
    return true;
}

bool SoundEngine::load_pack(const std::string &path, std::string &error) {
    std::ifstream in(utf8_path(path), std::ios::binary);
    if (!in) { error = "cannot open sound pack " + path; return false; }
    char magic[8];
    if (!in.read(magic, 8) || std::memcmp(magic, kPackMagic, 8) != 0) { error = "not a sound pack: " + path; return false; }
    Reader r{in};
    const uint32_t version = r.get<uint32_t>(), rate = r.get<uint32_t>();
    std::vector<VorbisJob> jobs;
    r.version = version; r.jobs = &jobs;
    if (!r.ok || (version < 1 || version > 3) || rate != kRate) { error = "unsupported sound pack version or rate: " + path; return false; }
    const float master = r.get<float>();
    const uint32_t nrules = r.get<uint32_t>();
    if (!r.ok || nrules > 100000) { error = "corrupt sound pack: " + path; return false; }
    std::vector<Rule> rules(nrules);
    std::vector<std::vector<int>> rule_clips(nrules);
    for (uint32_t i = 0; i < nrules && r.ok; ++i) {
        Rule &x = rules[i];
        x.key = upper(r.str());
        const auto slash = x.key.find('/');
        if (slash == std::string::npos) { r.ok = false; break; }
        x.bank = x.key.substr(0, slash); x.name = x.key.substr(slash + 1);
        x.replace = r.get<uint8_t>() != 0; x.spatial = r.get<uint8_t>() != 0;
        x.gain = r.get<float>(); x.pitch_var = r.get<float>(); x.chance = r.get<float>(); x.delay = r.get<float>();
        rule_clips[i] = r.ids(SIZE_MAX);
    }
    const uint32_t nclips = r.get<uint32_t>();
    if (!r.ok || nclips > 100000) { error = "corrupt sound pack: " + path; return false; }
    std::vector<Clip> clips(nclips);
    for (auto &c : clips) {
        c.channels = r.get<uint32_t>();
        if (c.channels != 1 && c.channels != 2) r.ok = false;
        if (!r.ok) break;
        r.pcm(c.pcm, c.channels);
    }
    for (uint32_t i = 0; i < nrules && r.ok; ++i) {
        for (int id : rule_clips[i]) if (id < 0 || uint32_t(id) >= nclips) r.ok = false;
        rules[i].clips = std::move(rule_clips[i]);
    }
    const uint32_t nbeds = r.get<uint32_t>();
    std::vector<Bed> beds(r.ok && nbeds <= 4096 ? nbeds : 0);
    if (nbeds > 4096) r.ok = false;
    for (auto &b : beds) { if (!r.ok) break; b.realm = r.get<int32_t>(); b.gain = r.get<float>(); b.clips = r.ids(SIZE_MAX); }
    const uint32_t nbed_clips = r.get<uint32_t>();
    std::vector<BedClip> bed_clips(r.ok && nbed_clips <= 4096 ? nbed_clips : 0);
    if (nbed_clips > 4096) r.ok = false;
    for (auto &c : bed_clips) {
        if (!r.ok) break;
        if (r.version >= 2) { r.bed(c); continue; }  // stays compressed, streamed while it plays
        r.pcm(c.pcm, 2);
        if (c.pcm.size() < 4 || c.pcm.size() % 2) r.ok = false;
    }
    for (const auto &b : beds) for (int id : b.clips) if (id < 0 || uint32_t(id) >= nbed_clips) r.ok = false;
    char end[4] = {};
    if (!r.ok || !in.read(end, 4) || std::memcmp(end, "END1", 4) != 0) { error = "corrupt or truncated sound pack: " + path; return false; }
    for (const auto &c : clips) if (c.pcm.empty() || c.pcm.size() % c.channels) { error = "corrupt sound pack clip: " + path; return false; }
    if (std::string why; !decode_vorbis_jobs(jobs, why)) { error = why + ": " + path; return false; }
    impl_->install(std::move(clips), std::move(rules), std::move(bed_clips), std::move(beds), master);
    return true;
}

std::vector<SoundEngine::ClipAudio> SoundEngine::clip_audio() const {
    auto &d = *impl_;
    std::lock_guard<std::mutex> lock(d.m);
    std::vector<ClipAudio> out;
    for (const auto &c : d.clips) out.push_back({c.channels, false, &c.pcm});
    for (const auto &c : d.bed_clips) out.push_back({2u, true, &c.decoded()});
    return out;
}

void SoundEngine::event(const SoundEvent &e) {
    auto &d = *impl_;
    std::lock_guard<std::mutex> lock(d.m);
    ++d.st.events;
    if (e.bank.empty() || e.name.empty()) return;
    const auto it = d.by_key.find(upper(e.bank) + "/" + upper(e.name));
    if (it == d.by_key.end()) return;
    ++d.st.matched;
    for (int ri : it->second) d.start(ri, e);
}

bool SoundEngine::trigger(const std::string &bank, const std::string &name, const float pos[3], uint32_t pos_addr, float game_time) {
    auto &d = *impl_;
    std::lock_guard<std::mutex> lock(d.m);
    SoundEvent e;
    e.bank = bank;
    e.name = name;
    e.game_time = game_time;
    e.has_pos = pos != nullptr;
    if (pos) std::copy(pos, pos + 3, e.pos);
    e.pos_addr = pos_addr;
    const bool known = d.fire(bank, name, e);
    if (known) ++d.st.boss_cues;
    return known;
}

void SoundEngine::set_listener(const float pos[3], float yaw) {
    auto &d = *impl_;
    std::lock_guard<std::mutex> lock(d.m);
    std::copy(pos, pos + 3, d.listener);
    d.yaw = yaw;
}

void SoundEngine::set_start_delay(double seconds) {
    std::lock_guard<std::mutex> lock(impl_->m);
    impl_->start_delay = std::clamp(seconds, 0.0, 0.5);
}

void SoundEngine::update(const uint8_t *ram, size_t size) {
    auto &d = *impl_;
    std::lock_guard<std::mutex> lock(d.m);
    const GuestRam r{ram, size};
    // Listener: the active camera's look-at target, facing screen-up (docs/game_state_map.md section 5).
    const uint32_t cam_index = r.u32(kCamIndex);
    if (cam_index < 8) {
        const uint32_t cam = kCamBase + kCamStride * cam_index;
        const float tx = r.f32(cam + 0xF8), ty = r.f32(cam + 0xFC), tz = r.f32(cam + 0x100), yaw = r.f32(cam + 0x80);
        if (std::isfinite(tx) && std::isfinite(ty) && std::isfinite(tz) && std::isfinite(yaw) && std::fabs(tx) < 1e5f &&
            std::fabs(tz) < 1e5f) {
            d.listener[0] = tx; d.listener[1] = ty; d.listener[2] = tz; d.yaw = yaw;
        }
    }
    // Moving sources follow their entity; a jump means the slot was reused, so the voice keeps its last position.
    for (auto &v : d.voices) {
        if (!v.pos_addr || !r.ok(v.pos_addr, 12)) continue;
        const float p[3] = {r.f32(v.pos_addr), r.f32(v.pos_addr + 4), r.f32(v.pos_addr + 8)};
        if (!std::isfinite(p[0]) || !std::isfinite(p[1]) || !std::isfinite(p[2])) { v.pos_addr = 0; continue; }
        const float j = std::fabs(p[0] - v.src[0]) + std::fabs(p[1] - v.src[1]) + std::fabs(p[2] - v.src[2]);
        if (j > 12.f) { v.pos_addr = 0; continue; }
        std::copy(p, p + 3, v.src);
    }
    // Suppression set for the loaded banks (bank base changes with every bank load).
    if (d.any_replace) {
        const uint32_t root = r.u32(sound_tap::kSounds);
        const int32_t banks = int32_t(r.u32(root + 4));
        const uint32_t bank_arr = r.u32(root + 0x10), snd_arr = r.u32(root + 0x14);
        const bool valid = banks > 0 && banks < 256 && r.ok(bank_arr, size_t(banks) * 0x2C);
        uint64_t sig = 1469598103934665603ull ^ root ^ (uint64_t(uint32_t(banks)) << 32);
        if (valid)
            for (int32_t b = 0; b < banks; ++b) sig = (sig ^ r.u16(bank_arr + uint32_t(b) * 0x2C + 0x2A)) * 1099511628211ull;
        if (sig != d.layout_signature) {
            d.layout_signature = sig;
            std::array<uint64_t, 64> set{};
            unsigned count = 0;
            if (valid)
                for (const auto &rule : d.rules) {
                    if (!rule.replace) continue;
                    for (int32_t b = 0; b < banks; ++b) {
                        const uint32_t bank = bank_arr + uint32_t(b) * 0x2C;
                        if (!r.name_is(bank + 0x10, rule.bank)) continue;
                        const uint16_t base_idx = r.u16(bank + 0x2A);
                        const int16_t n = r.s16(bank + 0x24), first = r.s16(bank + 0x26);
                        if (base_idx == 0 || base_idx == 0xFFFF || n <= 0) break;
                        for (int16_t s = 0; s < n; ++s)
                            if (r.name_is(snd_arr + uint32_t(first + s) * 0x1C, rule.name)) {
                                const unsigned idx = unsigned(s) + base_idx;
                                if (idx < 4096 && !(set[idx >> 6] >> (idx & 63) & 1)) { set[idx >> 6] |= 1ull << (idx & 63); ++count; }
                                break;
                            }
                        break;
                    }
                }
            d.suppress = set;
            d.st.suppressed_indices = count;
        }
    }
    // Ambience follows the realm while in play; outside play (menus, map, loading) the beds fade out.
    const bool in_play = r.u32(sound_tap::kGameState) == 0x400Fu && r.u32(kGsLoading) == 0;
    const uint32_t realm = r.u32(sound_tap::kRealm);
    const uint32_t level_id = r.u32(kLevelId);
    d.ambience_realm = in_play && realm < 256 ? int(realm) : -1;
    d.ambience_level = d.ambience_realm >= 0 && level_id < 0x10000u ? int(level_id) : -1;
    d.st.ambience_realm = d.ambience_realm;
    d.st.ambience_level = d.ambience_level;
    // Arm only in play, with no bank load, the board ready and not in monitor (download) mode.
    d.armed = d.any_replace && r.u32(sound_tap::kGameState) == 0x400Fu && r.u32(kGsLoading) == 0 &&
              int32_t(r.u32(kGsDcsStatus)) >= 0 && r.u32(kDcsState) != 4;
    d.st.armed = d.armed;
    d.boss_tap(r);
}

void SoundEngine::mix(float *stereo, size_t frames, double rate) {
    auto &d = *impl_;
    std::lock_guard<std::mutex> lock(d.m);
    if (rate > 1000 && rate != d.mix_rate) {
        for (auto &v : d.voices) v.step *= d.mix_rate / rate;
        d.mix_rate = rate;
    }
    const bool beds_audible = std::any_of(d.beds.begin(), d.beds.end(), [](const Bed &b) { return b.level > 0.f; });
    if (!d.voices.empty()) d.verb_tail = size_t(4.0 * d.mix_rate);  // let the reverb ring out after the last voice
    if ((d.voices.empty() && !beds_audible && d.ambience_realm < 0 && !d.verb_tail) || !frames) return;
    d.verb_tail -= std::min(d.verb_tail, frames);
    d.bus.assign(frames * 2, 0.f);
    {
        const int scope = d.active_scope(d.beds, [](const Bed &b) { return b.realm; });
        const float ramp = float(1.0 / (2.5 * d.mix_rate));  // 2.5 s fade in and out
        const float amb = g_ambience_gain.load(std::memory_order_relaxed);
        const double step = double(kRate) / d.mix_rate;
        for (auto &b : d.beds) {
            const bool on = scope != -1 && b.realm == scope;
            const float target = on ? 1.f : 0.f;
            if (b.level <= 0.f && target <= 0.f) { b.current = -1; b.stream.reset(); continue; }
            if (b.current < 0) {  // entering: a random clip from a random point
                b.current = b.clips[size_t(d.rand01() * float(b.clips.size())) % b.clips.size()];
                b.pos = double(d.rand01()) * double(d.bed_clips[size_t(b.current)].frames());
                const BedClip &e = d.bed_clips[size_t(b.current)];
                if (e.streamed()) { b.stream = std::make_shared<BedStream>(e, size_t(b.pos)); b.pos -= std::floor(b.pos); }
            }
            const BedClip &c = d.bed_clips[size_t(b.current)];
            const size_t n = c.frames();
            const float dt = float(double(frames) / d.mix_rate);
            b.ph1 += 2 * kPi * b.hz1 * dt; b.ph2 += 2 * kPi * b.hz2 * dt;
            if (b.ph1 > 2 * kPi) b.ph1 -= 2 * kPi;
            if (b.ph2 > 2 * kPi) b.ph2 -= 2 * kPi;
            const float swell = std::pow(10.f, b.swell_db * (.6f * std::sin(b.ph1) + .4f * std::sin(b.ph2)) / 20.f);
            const float base_gain = b.gain;
            b.gain = base_gain * swell;  // restored after this block
            struct Restore { Bed &b; float g; ~Restore() { b.gain = g; } } restore{b, base_gain};
            if (b.stream) {  // streamed: pos is the logical frame since entry and only grows
                for (size_t f = 0; f < frames; ++f) {
                    b.level = target > b.level ? std::min(target, b.level + ramp) : std::max(target, b.level - ramp);
                    const uint64_t i = uint64_t(b.pos);
                    const float t = float(b.pos - double(i)), g = b.gain * b.level * amb * (1.f / 32767.f);
                    const int16_t *x0 = b.stream->frame(i);
                    const float l0 = float(x0[0]), r0 = float(x0[1]);
                    const int16_t *x1 = b.stream->frame(i + 1);
                    d.bus[2 * f] += g * (l0 * (1 - t) + float(x1[0]) * t);
                    d.bus[2 * f + 1] += g * (r0 * (1 - t) + float(x1[1]) * t);
                    b.pos += step;
                }
                continue;
            }
            for (size_t f = 0; f < frames; ++f) {
                b.level = target > b.level ? std::min(target, b.level + ramp) : std::max(target, b.level - ramp);
                const size_t i = size_t(b.pos), j = (i + 1) % n;
                const float t = float(b.pos - double(i)), g = b.gain * b.level * amb * (1.f / 32767.f);
                d.bus[2 * f] += g * (float(c.pcm[i * 2]) * (1 - t) + float(c.pcm[j * 2]) * t);
                d.bus[2 * f + 1] += g * (float(c.pcm[i * 2 + 1]) * (1 - t) + float(c.pcm[j * 2 + 1]) * t);
                b.pos += step;
                if (b.pos >= double(n)) b.pos -= double(n);
            }
        }
    }
    if (!d.spots.empty()) d.run_spots(frames);
    const float inv = 1.f / float(frames);
    d.send.assign(frames, 0.f);
    const float vdt = float(double(frames) / d.mix_rate);
    for (auto &v : d.voices) {
        if (v.moving) for (int k = 0; k < 3; ++k) v.src[k] += v.vel[k] * vdt;
        float tl, tr, tlp;
        d.spatialise(v, tl, tr, tlp);
        const float vamb = v.rule >= 0 && size_t(v.rule) < d.rules.size() && d.rules[size_t(v.rule)].ambient
                               ? g_ambience_gain.load(std::memory_order_relaxed) : 1.f;
        tl *= vamb; tr *= vamb;
        // Reverb send: positional voices send more as they recede (more room, less direct), 2-D ones a little.
        float send = .35f;
        if (v.spatial && v.has_pos) {
            const float dx = v.src[0] - d.listener[0], dy = v.src[1] - d.listener[1], dz = v.src[2] - d.listener[2];
            send = .5f + .5f * std::min(1.f, std::sqrt(dx * dx + dy * dy + dz * dz) / 30.f);
        }
        send *= v.gain * vamb;
        if (!v.started) { v.gl = tl; v.gr = tr; v.lp = tlp; v.started = true; }
        const float sl = (tl - v.gl) * inv, sr = (tr - v.gr) * inv, slp = (tlp - v.lp) * inv;
        const Clip &c = *v.clip;
        const size_t n = c.frames();
        size_t f = 0;
        if (v.wait) { const size_t w = std::min(v.wait, frames); v.wait -= w; f = w; }
        for (; f < frames && v.pos < double(n); ++f) {
            float l, r;
            if (c.channels == 1) l = r = hermite(c.pcm.data(), n, 1, 0, v.pos);
            else { l = hermite(c.pcm.data(), n, 2, 0, v.pos); r = hermite(c.pcm.data(), n, 2, 1, v.pos); }
            v.gl += sl; v.gr += sr; v.lp += slp;
            v.lp_state[0] += v.lp * (l - v.lp_state[0]);
            v.lp_state[1] += v.lp * (r - v.lp_state[1]);
            d.bus[2 * f] += v.lp_state[0] * v.gl;
            d.bus[2 * f + 1] += v.lp_state[1] * v.gr;
            d.send[f] += .5f * (v.lp_state[0] + v.lp_state[1]) * send;
            v.pos += v.step;
        }
        v.gl = tl; v.gr = tr; v.lp = tlp;
    }
    {
        if (!d.fdn_ready) { d.fdn.init(); d.fdn_ready = true; }
        const int realm = d.ambience_realm >= 0 && d.ambience_realm < 13 ? d.ambience_realm : 0;
        const float *p = Impl::kRealmVerb[realm];
        const int vs = d.active_scope(d.verbs, [](const AmbVerb &v) { return v.scope; });
        float lv[3];
        for (const auto &v : d.verbs)
            if (vs != -1 && v.scope == vs) { lv[0] = v.rt60; lv[1] = v.damp; lv[2] = v.wet; p = lv; break; }
        const float glide = float(1.0 - std::exp(-double(frames) / (1.5 * d.mix_rate)));  // ~1.5 s
        d.fdn.set(p[0], p[1], p[2], d.mix_rate, glide);
        // Exact skip: an all-zero network fed only zeros outputs +0 for every frame (see Fdn::all_zero).
        bool silent = true;
        for (size_t f = 0; f < frames; ++f) if (d.send[f] != 0.f) { silent = false; break; }
        if (silent && d.fdn.all_zero()) {
            for (size_t f = 0; f < frames; ++f) { d.bus[2 * f] += 0.f; d.bus[2 * f + 1] += 0.f; }
        } else {
            for (size_t f = 0; f < frames; ++f) {
                float l, r;
                d.fdn.run(d.send[f], l, r);
                d.bus[2 * f] += l;
                d.bus[2 * f + 1] += r;
            }
        }
    }
    d.voices.erase(std::remove_if(d.voices.begin(), d.voices.end(),
                                  [](const Voice &v) { return !v.wait && v.pos >= double(v.clip->frames()); }),
                   d.voices.end());
    // Bus peak limiter (-1 dBFS, instant attack, 150 ms release) so stacked voices never clip.
    const float ceiling = .89125f, release = float(1.0 - std::exp(-1.0 / (d.mix_rate * .15)));
    for (size_t f = 0; f < frames; ++f) {
        const float l = d.bus[2 * f] * d.master, r = d.bus[2 * f + 1] * d.master, peak = std::max(std::fabs(l), std::fabs(r));
        d.limiter += (1.f - d.limiter) * release;
        if (peak * d.limiter > ceiling) d.limiter = ceiling / peak;
        stereo[2 * f] += l * d.limiter;
        stereo[2 * f + 1] += r * d.limiter;
    }
}

SoundEngineStats SoundEngine::stats() const {
    std::lock_guard<std::mutex> lock(impl_->m);
    SoundEngineStats s = impl_->st;
    s.voices = unsigned(impl_->voices.size());
    return s;
}

std::array<uint64_t, 64> SoundEngine::suppression_set() const {
    std::lock_guard<std::mutex> lock(impl_->m);
    return impl_->suppress;
}

bool SoundEngine::replaces(const std::string &key) const {
    std::lock_guard<std::mutex> lock(impl_->m);
    const auto it = impl_->by_key.find(upper(key));
    if (it == impl_->by_key.end()) return false;
    for (int ri : it->second) if (impl_->rules[size_t(ri)].replace) return true;
    return false;
}

// ---- process-wide engine -------------------------------------------------------------------------------------
namespace {
struct HostEngine {
    std::mutex m;
    std::string wanted, loading, loaded;  // map paths
    std::shared_ptr<SoundEngine> engine;
    std::shared_ptr<SoundEngine> ready;   // finished by the loader, not yet installed
    std::thread loader;
    std::atomic<double> delay{0};
    ~HostEngine() { if (loader.joinable()) loader.join(); }
};
HostEngine &host() { static HostEngine h; return h; }

void disarm() {
    dcs_suppression.armed.store(false, std::memory_order_relaxed);
    dcs_suppression.publish({});
}

void write_stats(const SoundEngineStats &s) {
    // GDL_SOUND_ENGINE_STATS=path: one line of engine and filter counters every 1000 polls (a few seconds).
    static FILE *file = nullptr;
    static bool checked = false;
    static unsigned polls = 0;
    if (!checked) {
        checked = true;
        if (const char *p = std::getenv("GDL_SOUND_ENGINE_STATS"); p && *p) file = std::fopen(p, "w");
    }
    if (!file || ++polls % 1000 != 0) return;
    std::fprintf(file,
                 "polls %u rules %u clips %u clip_mb %.1f events %llu matched %llu started %llu retrigger_skips %llu "
                 "chance_skips %llu stolen %llu voices %u armed %d suppressed_indices %u dcs_plays %llu "
                 "dcs_suppressed %llu dcs_unsynced %llu beds %u ambience_realm %d ambience_level 0x%X boss_cues %llu\n",
                 polls, s.rules, s.clips, double(s.clip_bytes) / 1048576.0, (unsigned long long)s.events,
                 (unsigned long long)s.matched, (unsigned long long)s.started, (unsigned long long)s.skipped_retrigger,
                 (unsigned long long)s.skipped_chance, (unsigned long long)s.stolen, s.voices, int(s.armed),
                 s.suppressed_indices, (unsigned long long)dcs_suppression.plays.load(),
                 (unsigned long long)dcs_suppression.suppressed.load(), (unsigned long long)dcs_suppression.unsynced.load(),
                 s.beds, s.ambience_realm, unsigned(s.ambience_level), (unsigned long long)s.boss_cues);
    std::fflush(file);
}

void start_load(HostEngine &h, const std::string &path) {
    h.loading = path;
    h.loader = std::thread([path] {
        auto engine = std::make_shared<SoundEngine>();
        std::string error;
        std::vector<std::string> warnings;
        const auto t0 = std::chrono::steady_clock::now();
        const bool ok = engine->load_map(path, error, &warnings);
        const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        for (const auto &w : warnings) std::fprintf(stderr, "sound map: %s\n", w.c_str());
        if (ok) {
            const auto s = engine->stats();
            std::fprintf(stderr, "sound map: %u rules, %u clips (%.0f MB) from %s in %.0f ms\n", s.rules, s.clips,
                         double(s.clip_bytes) / 1048576.0, path.c_str(), ms);
        } else {
            std::fprintf(stderr, "sound map: %s (sound design off)\n", error.c_str());
        }
        auto &hh = host();
        std::lock_guard<std::mutex> l(hh.m);
        if (hh.loading != path) return;  // superseded while loading
        if (ok) hh.ready = std::move(engine);
        else { hh.loaded = path; hh.loading.clear(); }  // do not retry a broken map until the setting changes
    });
}
}  // namespace

void sound_engine_configure(const std::string &map_path) {
    auto &h = host();
    std::lock_guard<std::mutex> lock(h.m);
    h.wanted = map_path;
}

void sound_engine_poll(const uint8_t *ram, size_t size) {
    auto &h = host();
    std::shared_ptr<SoundEngine> e;
    {
        std::lock_guard<std::mutex> lock(h.m);
        if (const char *p = std::getenv("GDL_SOUND_MAP"); p && *p) h.wanted = p;  // the environment wins
        if (h.ready) {  // install a finished load
            h.engine = std::move(h.ready);
            h.loaded = h.loading;
            h.loading.clear();
            std::weak_ptr<SoundEngine> weak = h.engine;
            set_sound_event_sink([weak](const SoundEvent &ev) { if (auto s = weak.lock()) s->event(ev); });
        }
        if (h.loading.empty() && h.wanted != h.loaded) {
            if (h.engine || !h.loaded.empty()) { h.engine.reset(); h.loaded.clear(); set_sound_event_sink({}); disarm(); }
            if (h.loader.joinable()) h.loader.join();  // finished: loading is empty
            if (!h.wanted.empty()) start_load(h, h.wanted);
        }
        e = h.engine;
    }
    if (!e) return;
    e->set_start_delay(h.delay.load(std::memory_order_relaxed));
    e->update(ram, size);
    const auto s = e->stats();
    dcs_suppression.publish(e->suppression_set());
    dcs_suppression.armed.store(s.armed, std::memory_order_relaxed);
    write_stats(s);
}

void sound_engine_mix(float *stereo, size_t frames, double rate) {
    std::shared_ptr<SoundEngine> e;
    {
        auto &h = host();
        std::lock_guard<std::mutex> lock(h.m);
        e = h.engine;
    }
    if (e) e->mix(stereo, frames, rate);
}

void sound_engine_set_ambience_volume(float percent) {
    const float p = std::clamp(percent, 0.f, 100.f) / 100.f;
    g_ambience_gain.store(p * p, std::memory_order_relaxed);  // perceptual curve: 50% is about -12 dB
}

void sound_engine_set_start_delay(double seconds) { host().delay.store(seconds, std::memory_order_relaxed); }

bool sound_engine_active() {
    auto &h = host();
    std::lock_guard<std::mutex> lock(h.m);
    return static_cast<bool>(h.engine);
}

SoundEngineStats host_sound_engine_stats() {
    std::shared_ptr<SoundEngine> e;
    {
        auto &h = host();
        std::lock_guard<std::mutex> lock(h.m);
        e = h.engine;
    }
    return e ? e->stats() : SoundEngineStats{};
}

}  // namespace gdl
