#include "scene_render/split_signal.h"
#include "sound_engine.h"

#include "audio_decode.h"
#include "audio_master_limiter.h"
#include "combat_audio.h"
#include "companion_teleport.h"
#include "dcs_command_filter.h"
#include "first_person.h"
#include "scene_render/scene_weather.h"
#include "scene_render/scene_wind.h"
#include "surface_hints.h"
#include "world_sound_hints.h"
#define STB_VORBIS_HEADER_ONLY
#define STB_VORBIS_NO_STDIO
#define STB_VORBIS_NO_PUSHDATA_API
#include "../third_party/stb_vorbis/stb_vorbis.c"  // implementation: runtime/stb_vorbis_impl.c
#include "perf_hub.h"
#include <opus.h>  // libopus 1.4 (third_party/opus): pack version 3

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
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
#ifdef _WIN32
extern "C" {  // kernel32 (windows.h is not part of this unit)
__declspec(dllimport) void *__stdcall GetCurrentThread(void);
__declspec(dllimport) int __stdcall SetThreadPriority(void *thread, int priority);
__declspec(dllimport) int __stdcall SetThreadInformation(void *thread, int information_class, void *information, unsigned long size);
}
#elif defined(__linux__)
#include <sys/resource.h>
#include <sys/syscall.h>
#include <unistd.h>
#endif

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
constexpr uint32_t kSplitHeader = 0x8000E000u;   // split-screen camera records (runtime/splitscreen.h)
constexpr uint32_t kMovieCamera = 0x8021CC4Cu, kBossCamera = 0x80157168u;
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
    bool death_voice = false;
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
        if ((channels != 1 && channels != 2) || n == 0 || n > (1u << 24) || n > (d.size() - 8) / 3) return false;  // each packet needs >= 3 bytes: bounds the reserve below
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
// The audio thread never builds or feeds one (that was a decoder creation, a seek and a 64 KB ring inside mix() under the
// engine mutex): create_async() makes an empty shell, the bed worker thread (BedWorker) builds the decoder (prepare) and keeps
// kAhead frames decoded in front of the reader, and a dropped stream is torn down on that thread too. The mix skips a stream
// until ready(); frame() still decodes in place under dec_m_ if the worker is ever behind, so the result never depends on it.
class BedStream {
public:
    static constexpr size_t kRing = 16384, kAhead = 8192;
    BedStream(const BedClip &c, size_t start)
        : n_(std::max<size_t>(1, c.nframes)), pos_(start % std::max<size_t>(1, c.nframes)), data_(c.ogg), ix_(c.opus) {}
    ~BedStream() { if (v_) stb_vorbis_close(v_); if (od_) opus_decoder_destroy(od_); }
    BedStream(const BedStream &) = delete;
    BedStream &operator=(const BedStream &) = delete;
    static std::shared_ptr<BedStream> create_async(const BedClip &c, size_t start);   // after BedWorker
    bool ready() const { return ready_.load(std::memory_order_acquire); }
    // Builds the decoder (worker thread, or in place for tools and tests).
    void prepare() { std::lock_guard<std::mutex> g(dec_m_); prepare_locked(); ready_.store(true, std::memory_order_release); }
    // Audio thread, while not ready(): where the reader has got to, so the worker catches up to it before publishing.
    void waiting(uint64_t L) { read_.store(L, std::memory_order_relaxed); }
    // Worker thread: builds the decoder if needed and decodes until kAhead frames in front of the reader.
    void top_up() {
        if (ready() && decoded_.load(std::memory_order_acquire) >= read_.load(std::memory_order_relaxed) + kAhead) return;
        std::lock_guard<std::mutex> g(dec_m_);
        prepare_locked();
        while (decoded_.load(std::memory_order_relaxed) < read_.load(std::memory_order_relaxed) + kAhead) fill();
        // Published only once the reader's position is covered: a decoder that was built late catches up here, on the
        // worker, while the mix stays on its silent not-ready path, instead of in frame() on the audio thread.
        ready_.store(true, std::memory_order_release);
    }
    // Returns the two samples of logical frame L, decoding in place only if the worker has not got there yet.
    const int16_t *frame(uint64_t L) {
        read_.store(L, std::memory_order_relaxed);
        if (ready() && decoded_.load(std::memory_order_acquire) > L) return &ring_[size_t(L % kRing) * 2];
        std::lock_guard<std::mutex> g(dec_m_);
        prepare_locked();
        while (decoded_.load(std::memory_order_relaxed) <= L) fill();
        ready_.store(true, std::memory_order_release);
        return &ring_[size_t(L % kRing) * 2];
    }
private:
    void prepare_locked() {
        if (built_) return;
        built_ = true;
        ring_.assign(kRing * 2, 0);
        if (ix_) {
            int err = 0;
            od_ = opus_decoder_create(48000, 2, &err);
            if (err != OPUS_OK) od_ = nullptr;
            opus_seek(pos_);
        } else if (data_) {
            int err = 0;
            v_ = stb_vorbis_open_memory(reinterpret_cast<const unsigned char *>(data_->data()), int(data_->size()), &err, nullptr);
            if (v_ && pos_ && !stb_vorbis_seek(v_, unsigned(pos_))) { stb_vorbis_seek_start(v_); pos_ = 0; }
        }
    }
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
        const uint64_t base = decoded_.load(std::memory_order_relaxed);
        for (size_t f = 0; f < take; ++f) {
            const size_t k = size_t((base + f) % kRing) * 2;
            ring_[k] = tmp[(from + f) * 2]; ring_[k + 1] = tmp[(from + f) * 2 + 1];
        }
        decoded_.store(decoded_.load(std::memory_order_relaxed) + take, std::memory_order_release);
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
        const uint64_t base = decoded_.load(std::memory_order_relaxed);
        for (size_t f = 0; f < got; ++f) {
            const size_t k = size_t((base + f) % kRing) * 2;
            ring_[k] = tmp[f * 2]; ring_[k + 1] = tmp[f * 2 + 1];
        }
        decoded_.store(base + got, std::memory_order_release);
        pos_ += got;
        if (pos_ >= n_) { pos_ = 0; if (v_) stb_vorbis_seek_start(v_); }  // loop point (the clip is loop-crossfaded)
    }
    stb_vorbis *v_ = nullptr;
    OpusDecoder *od_ = nullptr;
    std::shared_ptr<const std::string> data_;
    std::shared_ptr<const OpusIndex> ix_;
    size_t pkt_ = 0, skip_ = 0;
    size_t n_, pos_;
    std::atomic<uint64_t> decoded_{0};   // frames decoded so far (published after the ring writes)
    std::atomic<uint64_t> read_{0};      // the reader's latest logical frame: the worker stays kAhead frames in front of it
    std::atomic<bool> ready_{false};
    bool built_ = false;                 // decoder and ring exist (under dec_m_); ready_ also means the reader is covered
    std::mutex dec_m_;                   // decoder state: the worker and an in-place decode never run together
    std::vector<int16_t> ring_;
};
// The bed worker: one thread (started when a sound pack is installed, never on the audio thread) that finishes new streams
// and keeps them decoded ahead of the mix, and that frees dropped ones. Leaked on purpose (it outlives static destruction, the
// streams it touches are shared_ptr owned while it works).
class BedWorker {
public:
    static BedWorker &get() { static BedWorker *w = new BedWorker; return *w; }
    void add(const std::shared_ptr<BedStream> &s) {
        { std::lock_guard<std::mutex> l(m_); list_.push_back(s); }
        cv_.notify_one();
    }
    void retire(BedStream *s) {   // the last owner let go: tear the decoder down here, not on the audio thread
        { std::lock_guard<std::mutex> l(m_); dead_.push_back(s); }
        cv_.notify_one();
    }
    void retire_engine(std::shared_ptr<SoundEngine> e) {   // keep retired SoundEngine alive until audio thread finishes mix()
        if (!e) return;
        { std::lock_guard<std::mutex> l(m_); dead_engines_.push_back(std::move(e)); }
        cv_.notify_one();
    }
private:
    BedWorker() { std::thread([this] { run(); }).detach(); }
    void run() {
        std::vector<std::shared_ptr<BedStream>> work;
        gdl::perf::name_thread("sound_streams");
        std::vector<BedStream *> dead;
        std::vector<std::shared_ptr<SoundEngine>> ready_drop;
        for (;;) {
            {
                std::unique_lock<std::mutex> lk(m_);
                if (list_.empty() && dead_.empty() && dead_engines_.empty()) cv_.wait_for(lk, std::chrono::milliseconds(250));
                else cv_.wait_for(lk, std::chrono::milliseconds(25));
                dead.swap(dead_);
                for (auto it = dead_engines_.begin(); it != dead_engines_.end();) {
                    if (it->use_count() <= 1) { ready_drop.push_back(std::move(*it)); it = dead_engines_.erase(it); }
                    else ++it;
                }
                for (auto it = list_.begin(); it != list_.end();) {
                    if (auto sp = it->lock()) { work.push_back(std::move(sp)); ++it; } else it = list_.erase(it);
                }
            }
            for (BedStream *d : dead) delete d;
            dead.clear();
            ready_drop.clear();
            for (auto &sp : work) sp->top_up();
            work.clear();   // a stream whose last owner was this list is released here (deleter -> retire -> next lap)
        }
    }
    std::mutex m_;
    std::condition_variable cv_;
    std::vector<std::weak_ptr<BedStream>> list_;
    std::vector<BedStream *> dead_;
    std::vector<std::shared_ptr<SoundEngine>> dead_engines_;
};
inline std::shared_ptr<BedStream> BedStream::create_async(const BedClip &c, size_t start) {
    std::shared_ptr<BedStream> s(new BedStream(c, start), [](BedStream *p) { BedWorker::get().retire(p); });
    BedWorker::get().add(s);
    return s;
}
const std::vector<int16_t> &BedClip::decoded() const {
    if (!streamed()) return pcm;
    std::vector<int16_t> out(nframes * 2, 0);
    BedStream s(*this, 0);
    s.prepare();
    for (size_t f = 0; f < nframes; ++f) { const int16_t *x = s.frame(f); out[f * 2] = x[0]; out[f * 2 + 1] = x[1]; }
    pcm.swap(out);
    return pcm;
}
// Ambience scope (beds and spots): REALM 0..255, kLevelScope | level id (0x8021CBE8, realm << 8 | index) for one
// level, kWeatherScope | weather::Kind (1..4) for dynamic weather audio layers, or -2 = default.
constexpr int kLevelScope = 0x10000;
constexpr int kWeatherScope = 0x20000;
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

// World emitters (sound map "emitter / emitshot / emitbox", docs/audio/SOUND_ENGINE.md "World emitters"): positioned loops
// and one-shots anchored to the sound sources the scene renderer finds in the level (world_sound_hints.h) or to fixed
// per-level boxes. An emitter's loop clips are stored as beds of scope kEmitScope | line (never played as beds: no
// level, realm or weather scope matches them) and its parameters ride in a clip-less rule of bank EMIT, so HD sound packs
// keep emitters without a format change; one-shots are spatial rules of bank EMITSHOT, fixed boxes clip-less EMITBOX rules.
constexpr int kEmitScope = 0x40000;
enum EmitMod : unsigned { kModNone = 0, kModSpeed = 1, kModGust = 2, kModExposure = 3 };
struct EmitRule {
    int scope = -1, line = 0, bed = -1;  // bed: index into beds (its clips are the loop pool)
    unsigned kind = 0, voices = 2, mod = kModNone;
    float gain = 1, ref = 4, far_d = 30, pitch = 0, width = 1;
};
struct EmitShot {
    int scope = -1, rule = -1;
    unsigned kind = 0, where = 0;      // where: 0 inside the box, 1 on its top, 2 round its edge
    float min_s = 3, max_s = 9, far_d = 30;
    double wait = -1;
};
struct EmitBox { int scope = -1; unsigned kind = 0; float lo[3] = {}, hi[3] = {}; uint16_t id = 0; };
struct EmitVoice {
    int rule = -1;                     // index into emit_rules
    uint32_t key = 0;                  // kind << 16 | source id
    int clip = -1;                     // bed clip
    double pos = 0;
    std::shared_ptr<BedStream> stream;
    float level = 0, target = 1;       // fade
    float pitch = 1;                   // per-voice random detune
    float gl = 0, gr = 0, gs = 0, lp = 1, send = 0;  // ramped gains (left, right, side), low-pass coefficient, reverb send
    float lp_state[3] = {0, 0, 0};
    float src[3] = {0, 0, 0};          // nearest point of the source box (last known)
    float ph1 = 0, ph2 = 0, hz1 = .05f, hz2 = .031f;  // slow level drift (never static)
    float speed = 0, extent = 0;       // live source speed (units/s, or exposure 0..1 for wind edges); box size seen
    bool started = false, found = true;
};

struct Voice {
    const Clip *clip = nullptr;
    int rule = -1;
    double pos = 0, step = 1;  // clip frames; step = clip rate / mix rate * pitch
    size_t wait = 0;           // output frames before the voice starts
    float gain = 1;
    bool spatial = false, has_pos = false, started = false, dramatic_blast = false;
    float src[3] = {0, 0, 0};
    float vel[3] = {0, 0, 0};  // units per second (moving ambience spots)
    bool moving = false;
    uint32_t pos_addr = 0;
    float gl = 0, gr = 0, lp = 1;  // current (ramped) channel gains and low-pass coefficient
    float lp_state[2] = {0, 0};
    uint64_t serial = 0;
    size_t fade_left = 0, fade_total = 0;  // stolen while sounding: a short release ramp (output frames) instead of a hard cut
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

// Ambience scope token: REALM (0..255), L<level id> (L0x201 = mountain level 1), W<1..4> (weather kind), or default.
bool parse_scope(const std::string &t, int &scope) {
    if (t == "default") { scope = -2; return true; }
    const bool level = !t.empty() && (t[0] == 'L' || t[0] == 'l');
    const bool weather = !t.empty() && (t[0] == 'W' || t[0] == 'w');
    const int skip = (level || weather) ? 1 : 0;
    char *e = nullptr;
    const long v = std::strtol(t.c_str() + skip, &e, 0);
    if (!e || *e || e == t.c_str() + skip) return false;
    if (weather) {
        if (v < 1 || v > 4) return false;
        scope = int(kWeatherScope | v);
        return true;
    }
    if (v < 0 || v > (level ? 0xFFFF : 255)) return false;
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
    float wx_thunder_delay = -1.f;  // countdown (s) until distant thunder after a lightning flash
    float wx_thunder_cd = 0.f;      // minimum cooldown (s) between thunder triggers
    bool wx_lightning_prev = false;
    std::vector<Spot> spots;
    std::vector<AmbVerb> verbs;
    // World emitters (see EmitRule): rules, one-shots, fixed boxes, the playing loops and the renderer's latest sources.
    static constexpr unsigned kMaxEmitVoices = 14;   // loops heard at once (nearest / loudest first); fading ones may add 6
    std::vector<EmitRule> emit_rules;
    std::vector<EmitShot> emit_shots;
    std::vector<EmitBox> emit_boxes;
    std::vector<EmitVoice> evoices;
    std::unique_ptr<world_sound::Set> wset = std::make_unique<world_sound::Set>();
    std::atomic<uint32_t> wset_serial{0xFFFFFFFFu};
    double emit_select_wait = 0;
    unsigned emit_kind_scope_level = 0xFFFFFFFFu;
    std::array<int, world_sound::kKindCount> emit_scope{};   // per kind: the scope whose loops play (-1 none)
    std::array<int, world_sound::kKindCount> shot_scope{};   // per kind: the scope whose one-shots play
    double spot_clock = 0;    // seconds of mixed audio (spot retrigger clock)
    float master = 1.f;
    float listener[3] = {0, 0, 0};
    float yaw = 0;
    // Split-screen co-op (runtime/splitscreen.h): every player's camera target and yaw; each positional sound is heard
    // from the nearest one. Empty outside split frames (the drawn camera alone).
    float lis[4][4] = {};
    int nlis = 0;
    void listener_for(const float *src, const float *&L, float &Y) const {
        L = listener; Y = yaw;
        float best = 1e30f;
        for (int i = 0; i < nlis; ++i) {
            const float dx = src[0] - lis[i][0], dy = src[1] - lis[i][1], dz = src[2] - lis[i][2];
            const float d2 = dx * dx + dy * dy + dz * dz;
            if (d2 < best) { best = d2; L = lis[i]; Y = lis[i][3]; }
        }
    }
    // Whose surroundings the next ambient one-shot belongs to. In split screen the drawn camera is whichever player's
    // pass came last, who may be far away, or in an online party not even at this PC: take one of the players heard here.
    const float *surroundings() { return nlis > 1 ? lis[unsigned(rand01() * float(nlis)) % unsigned(nlis)] : nlis ? lis[0] : listener; }
    // The distance from source s to the nearest listener, q its nearest point to that listener.
    float nearest_listener(const world_sound::Source &s, float q[3], const float *&L, float &Y) const {
        L = listener; Y = yaw;
        float d = world_sound::nearest(s, listener, q);
        for (int i = 0; i < nlis; ++i) {
            float qi[3];
            const float di = world_sound::nearest(s, lis[i], qi);
            if (i == 0 || di < d) { d = di; std::copy(qi, qi + 3, q); L = lis[i]; Y = lis[i][3]; }
        }
        return d;
    }
    double mix_rate = kRate, start_delay = 0;
    uint64_t serial = 0;
    uint32_t rng = 0x9E3779B9u;
    const SoundEngine::HostLayer *layer_shape = nullptr;  // set by trigger_layer() while its rules start
    // Transparent stereo-linked RMS soft-knee bus leveler: unity (1.0) on single cues and ambience, smoothly rides down
    // dense multi-voice combat loudness before the look-ahead brickwall limiter with negligible waveform ripple.
    // A 2-stage linear mean-square detector (35 ms RMS + 25 ms attack / 250 ms release) prevents zero-crossing ripple.
    struct BusComp {
        static constexpr float kThrDb = -10.0f, kKneeDb = 8.0f, kRatio = 3.0f;
        static constexpr float kKneeLowLin = 0.19952623f;  // -14 dBFS RMS: below this, gain is bit-exact 1.0
        float rms_a = 0.f, att = 0.f, rel = 0.f;
        double ms = 0.0, env = 0.0;
        void configure(double fs) {
            const double rate = std::max(fs, 8000.0);
            rms_a = float(1.0 - std::exp(-1.0 / (0.035 * rate)));
            att = float(1.0 - std::exp(-1.0 / (0.025 * rate)));
            rel = float(1.0 - std::exp(-1.0 / (0.250 * rate)));
            ms = 0.0; env = 0.0;
        }
        void reset() { ms = 0.0; env = 0.0; }
        float gain(float l, float r) {
            const double p = 0.5 * (double(l) * double(l) + double(r) * double(r));
            ms += double(rms_a) * (p - ms);
            if (ms < 1e-24) ms = 0.0;
            const double rms = std::sqrt(ms);
            env += double(rms > env ? att : rel) * (rms - env);
            if (env < 1e-12) env = 0.0;
            if (env <= double(kKneeLowLin)) return 1.f;
            const float db = 6.020599913279624f * std::log2f(float(env));
            const float over = db - kThrDb;
            float red = 0.f;
            if (2.f * over >= kKneeDb) red = over * (1.f / kRatio - 1.f);
            else {
                const float t = over + kKneeDb * 0.5f;
                red = (1.f / kRatio - 1.f) * t * t / (2.f * kKneeDb);
            }
            return std::exp2f(red * 0.16609640474436812f);
        }
    } bus_comp;
    // Look-ahead, true-peak-aware, channel-linked brickwall limiter (-1 dBFS): replaces the old zero-lookahead
    // instant-attack limiter that flat-top clipped rising waveform edges and punched cross-channel clicks during heavy action.
    MasterLimiter bus_limiter;
    double bus_lim_rate = 0.0;
    size_t limiter_tail = 0;
    float send_gain = 1.f;
    std::array<uint64_t, 64> suppress{};
    uint64_t layout_signature = 0;
    bool any_replace = false, armed = false;
    bool guest_seen = false;   // update() has run (tools raise events without a guest: every rule plays)
    SoundEngineStats st;
    std::vector<float> bus, amb_bus, send;
    // Gothic ambience DSP & procedural living-air wind layer (coupled to scene_wind_gust_live()).
    float amb_low[2] = {0.f, 0.f};
    float combat_env = 0.f;
    float gust_env = 0.5f;
    float air_level = 0.f;
    float pan_ph = 0.f;
    struct GothicAir {
        uint32_t s[2] = {0x9E3779B9u, 0x85EBCA6Bu};
        float pink[2][3] = {};
        float bp_lo_l[2] = {}, bp_lo_b[2] = {};  // state-variable low draft (L, R)
        float bp_hi_l[2] = {}, bp_hi_b[2] = {};  // state-variable airy wind howl (L, R)
        float lfo1 = 0.f, lfo2 = 1.7f;
        struct Profile { float f_lo, gain_lo, f_hi, q_hi, gain_hi, gust_depth; };
        // Per-realm procedural air texture (subtle, glued under the pack's beds and riding scene_wind_gust_live()).
        static Profile profile(int realm) {
            switch (realm) {
                case 1:  return { 78.f, 0.042f, 340.f, 0.28f, 0.022f, 0.75f};  // castle/dungeon: hollow stone draft + archway wind
                case 2:  return { 95.f, 0.036f, 520.f, 0.24f, 0.032f, 1.00f};  // mountain: ridge wind & cave depth
                case 3:  return {105.f, 0.026f, 680.f, 0.35f, 0.028f, 0.90f};  // desert: dry sweeping sand wind
                case 4:  return { 72.f, 0.034f, 410.f, 0.38f, 0.020f, 0.55f};  // forest/swamp: damp canopy rustle + bog undertone
                case 5:  return { 66.f, 0.046f, 270.f, 0.22f, 0.016f, 0.45f};  // temple/cathedral: deep vaulted nave breath
                case 6:  return { 58.f, 0.056f, 310.f, 0.30f, 0.026f, 0.80f};  // hell: tectonic magma rumble + furnace surge
                case 7:  return { 82.f, 0.038f, 440.f, 0.26f, 0.026f, 0.85f};  // town/graveyard: cold autumn night wind
                case 8:  return { 74.f, 0.048f, 490.f, 0.28f, 0.030f, 0.95f};  // battlefield: ash-laden gale + brooding low end
                case 9:  return { 88.f, 0.034f, 640.f, 0.19f, 0.038f, 1.15f};  // ice: biting howling blizzard gusts
                case 10: return { 68.f, 0.040f, 390.f, 0.14f, 0.024f, 0.65f};  // dream: eerie resonant harmonic shimmer-wind
                case 11: return { 92.f, 0.032f, 580.f, 0.24f, 0.034f, 1.05f};  // sky: rushing high-altitude wind
                default: return { 76.f, 0.032f, 330.f, 0.30f, 0.016f, 0.50f};  // tower hub / secret: quiet gothic draft
            }
        }
        float white(int ch) {
            uint32_t x = s[ch];
            x ^= x << 13; x ^= x >> 17; x ^= x << 5;
            s[ch] = x;
            return float(int32_t(x)) * (1.f / 2147483648.f);
        }
        void render(float *out_bus, size_t frames, double rate, int realm, float gust, float gain) {
            if (gain <= 1e-5f || !frames) return;
            const Profile p = profile(realm);
            const float dt = float(double(frames) / rate);
            lfo1 += 2.f * kPi * 0.073f * dt; if (lfo1 > 2.f * kPi) lfo1 -= 2.f * kPi;
            lfo2 += 2.f * kPi * 0.047f * dt; if (lfo2 > 2.f * kPi) lfo2 -= 2.f * kPi;
            const float g_swell = 0.55f + p.gust_depth * gust;
            const float inv_r = 1.f / float(std::max(rate, 8000.0));
            const float f_lo_c = std::min(0.45f, 2.f * std::sin(kPi * p.f_lo * inv_r));
            const float f_hi_l = std::min(0.55f, 2.f * std::sin(kPi * (p.f_hi * (0.78f + 0.48f * gust + 0.14f * std::sin(lfo1))) * inv_r));
            const float f_hi_r = std::min(0.55f, 2.f * std::sin(kPi * (p.f_hi * (0.78f + 0.48f * gust + 0.14f * std::sin(lfo2))) * inv_r));
            const float g_lo = p.gain_lo * (0.75f + 0.45f * gust) * gain;
            const float g_hi = p.gain_hi * g_swell * gain;
            for (size_t i = 0; i < frames; ++i) {
                for (int ch = 0; ch < 2; ++ch) {
                    const float w = white(ch);
                    // Lightweight 3-pole pinking filter for natural air/rumble spectrum
                    pink[ch][0] = 0.997f * pink[ch][0] + w * 0.029f;
                    pink[ch][1] = 0.985f * pink[ch][1] + w * 0.032f;
                    pink[ch][2] = 0.950f * pink[ch][2] + w * 0.048f;
                    const float pn = pink[ch][0] + pink[ch][1] + pink[ch][2] + w * 0.018f;
                    // Low draft band-pass
                    const float hp_lo = pn - bp_lo_l[ch] - 0.55f * bp_lo_b[ch];
                    bp_lo_b[ch] += f_lo_c * hp_lo;
                    bp_lo_l[ch] += f_lo_c * bp_lo_b[ch];
                    // Airy wind band-pass (slightly decorrelated L/R cutoff for wide stereo sweep)
                    const float fhi = ch == 0 ? f_hi_l : f_hi_r;
                    const float hp_hi = pn - bp_hi_l[ch] - p.q_hi * bp_hi_b[ch];
                    bp_hi_b[ch] += fhi * hp_hi;
                    bp_hi_l[ch] += fhi * bp_hi_b[ch];
                    out_bus[2 * i + size_t(ch)] += bp_lo_b[ch] * g_lo + bp_hi_b[ch] * g_hi;
                }
            }
        }
    } air;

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
                if (std::fabs(low[size_t(i)]) < 1e-20f) low[size_t(i)] = 0.f;  // no denormal tail; lets all_zero() trigger
                y[i] = low[size_t(i)] * g[size_t(i)];
                sum += y[i];
            }
            sum *= 2.f / N;
            l = r = 0;
            for (int i = 0; i < N; ++i) {
                auto &ln = line[size_t(i)];
                const float nv = y[i] - sum + in;
                ln[pos[size_t(i)]] = std::fabs(nv) < 1e-20f ? 0.f : nv;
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

    void install(std::vector<Clip> new_clips, std::vector<Rule> new_rules, std::vector<BedClip> new_bed_clips, std::vector<Bed> new_beds,
                 float new_master) {
        BedWorker::get();  // start the bed worker here (a loader thread), never on the audio thread
        std::lock_guard<std::mutex> lock(m);
        clips = std::move(new_clips);
        rules = std::move(new_rules);
        by_key.clear();
        for (size_t i = 0; i < rules.size(); ++i) {
            auto &layers = by_key[rules[i].key];
            // combat/pools.py puts the vocal first. Keep impacts and debris on ordinary limits.
            rules[i].death_voice = rules[i].bank == "ENEMY_DEATH" && layers.empty();
            layers.push_back(int(i));
        }
        voices.clear();
        voices.reserve(kMaxVoices + 65);  // room for fading stolen voices plus new push_back without reallocating inside mix()
        bed_clips = std::move(new_bed_clips);
        beds = std::move(new_beds);
        master = new_master;
        bus_comp.reset();
        bus_limiter.reset();
        limiter_tail = 0;
        send_gain = 1.f;
        any_replace = std::any_of(rules.begin(), rules.end(), [](const Rule &x) { return x.replace; });
        layout_signature = 0;
        st = {};
        st.rules = unsigned(rules.size());
        st.clips = unsigned(clips.size());
        for (const auto &x : clips) st.clip_bytes += x.pcm.size() * sizeof(int16_t);
        for (const auto &x : bed_clips) st.clip_bytes += x.streamed() ? x.ogg->size() : x.pcm.size() * sizeof(int16_t);
        st.beds = unsigned(beds.size());
        spots.clear();
        for (auto &x : rules) x.ambient = (x.bank == "AMBSPOT" || x.bank == "WEATHER");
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
        // World emitters: parameters from the rule names, loop pools from the beds of scope kEmitScope | line.
        emit_rules.clear(); emit_shots.clear(); emit_boxes.clear(); evoices.clear();
        wset_serial.store(0xFFFFFFFFu, std::memory_order_relaxed); emit_kind_scope_level = 0xFFFFFFFFu;
        for (size_t i = 0; i < rules.size(); ++i) {
            Rule &r = rules[i];
            if (r.bank == "EMIT") {
                EmitRule e;
                if (std::sscanf(r.name.c_str(), "S%d_K%u_R%f_F%f_V%u_M%u_P%f_W%f_N%d", &e.scope, &e.kind, &e.ref, &e.far_d, &e.voices, &e.mod,
                                &e.pitch, &e.width, &e.line) != 9 || e.kind == 0 || e.kind >= world_sound::kKindCount || !(e.far_d > e.ref))
                    continue;
                if (!(e.ref >= .1f) || !(e.far_d <= 400.f)) continue;  // load_map's limits; a pack's rule names are not checked there
                e.gain = r.gain;
                for (size_t b = 0; b < beds.size(); ++b) if (beds[b].realm == (kEmitScope | e.line) && !beds[b].clips.empty()) e.bed = int(b);
                if (e.bed >= 0) emit_rules.push_back(e);
            } else if (r.bank == "EMITSHOT") {
                r.ambient = true;
                EmitShot s;
                int line = 0;
                if (std::sscanf(r.name.c_str(), "S%d_K%u_%f_%f_F%f_W%u_N%d", &s.scope, &s.kind, &s.min_s, &s.max_s, &s.far_d, &s.where, &line) == 7 &&
                    s.kind > 0 && s.kind < world_sound::kKindCount && s.min_s >= .2f && s.max_s >= s.min_s) {
                    s.rule = int(i);
                    emit_shots.push_back(s);
                }
            } else if (r.bank == "EMITBOX") {
                EmitBox b;
                int line = 0;
                if (std::sscanf(r.name.c_str(), "S%d_K%u_%f_%f_%f_%f_%f_%f_N%d", &b.scope, &b.kind, &b.lo[0], &b.lo[1], &b.lo[2], &b.hi[0], &b.hi[1],
                                &b.hi[2], &line) == 9 && b.kind > 0 && b.kind < world_sound::kKindCount) {
                    for (int k = 0; k < 3; ++k) if (b.lo[k] > b.hi[k]) std::swap(b.lo[k], b.hi[k]);
                    b.id = uint16_t(0x4000u | (unsigned(line) & 0x3FFFu));
                    emit_boxes.push_back(b);
                }
            }
        }
        st.emitter_rules = unsigned(emit_rules.size() + emit_shots.size());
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
            // Livelier pacing (0.78x interval) and faster staggered entry so gothic spots come alive early in a level.
            if (s.wait < 0) { s.wait = s.min_s * .18 + double(rand01()) * (s.max_s * .65); continue; }
            s.wait -= dt;
            if (s.wait > 0) continue;
            s.wait = (s.min_s + double(rand01()) * (s.max_s - s.min_s)) * 0.78;
            SoundEvent e{};
            const float *L = surroundings();
            const float a = rand01() * 2.f * kPi, dist = s.near_d + rand01() * (s.far_d - s.near_d);
            e.has_pos = true;
            e.pos[0] = L[0] + std::cos(a) * dist;
            e.pos[1] = L[1] + (rand01() - .5f) * 4.f;
            e.pos[2] = L[2] + std::sin(a) * dist;
            e.game_time = float(spot_clock);
            float vel[3] = {0, 0, 0};
            if (s.move > 0) {  // fly-by: from FAR on one side, passing NEAR beside the listener, out the other side
                const float side = rand01() < .5f ? -1.f : 1.f;
                e.pos[0] = L[0] + std::cos(a) * s.far_d;
                e.pos[2] = L[2] + std::sin(a) * s.far_d;
                const float px = L[0] - std::sin(a) * side * s.near_d, pz = L[2] + std::cos(a) * side * s.near_d;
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

    // ---- world emitters --------------------------------------------------------------------------------------------
    // Per kind: the most specific scope with entries (the level's own, else its realm's, else the default), as for beds.
    void emit_resolve_scopes() {
        const unsigned key = ambience_realm < 0 ? 0xFFFFFFFEu : (unsigned(ambience_realm) << 16) ^ unsigned(ambience_level & 0xFFFF);
        if (key == emit_kind_scope_level) return;
        emit_kind_scope_level = key;
        auto pick = [&](const auto &vec, std::array<int, world_sound::kKindCount> &out) {
            out.fill(-1);
            if (ambience_realm < 0) return;
            std::array<int, world_sound::kKindCount> rank{};
            for (const auto &x : vec) {
                int rk = 0;
                if (ambience_level >= 0 && x.scope == (kLevelScope | ambience_level)) rk = 3;
                else if (x.scope == ambience_realm) rk = 2;
                else if (x.scope == -2) rk = 1;
                if (rk > rank[x.kind]) { rank[x.kind] = rk; out[x.kind] = x.scope; }
            }
        };
        pick(emit_rules, emit_scope);
        pick(emit_shots, shot_scope);
    }
    // Every source of a kind in play: the renderer's (when they belong to the level in play) and the fixed boxes of the scope.
    template <class F> void for_sources(unsigned kind, int scope, F f) const {
        if (ambience_level >= 0 && wset->level == uint32_t(ambience_level))
            for (unsigned i = 0; i < wset->count; ++i) if (wset->src[i].kind == kind) f(wset->src[i]);
        for (const auto &b : emit_boxes) {
            if (b.kind != kind || b.scope != scope) continue;
            world_sound::Source s;
            s.kind = uint8_t(b.kind); s.id = b.id;
            for (int k = 0; k < 3; ++k) { s.lo[k] = b.lo[k]; s.hi[k] = b.hi[k]; }
            f(s);
        }
    }
    bool find_source(uint32_t key, int scope, world_sound::Source &out) const {
        bool got = false;
        for_sources(key >> 16, scope, [&](const world_sound::Source &s) { if (!got && s.id == (key & 0xFFFFu)) { out = s; got = true; } });
        return got;
    }
    // Full level within REF, inverse distance beyond it, faded smoothly to silence over the last 30% before FAR.
    static float emit_dist_gain(float d, float ref, float far_d) {
        float g = d <= ref ? 1.f : ref / d;
        const float fade0 = far_d * .7f;
        if (d > fade0) {
            const float t = std::clamp((far_d - d) / std::max(far_d - fade0, 1e-3f), 0.f, 1.f);
            g *= t * t * (3.f - 2.f * t);
        }
        return g;
    }
    float emit_mod_gain(const EmitRule &e, float speed) const {
        switch (e.mod) {
            case kModSpeed: { const float s = std::clamp(speed / 8.f, 0.f, 1.f); return .3f + .7f * s; }
            case kModGust: return .65f + .55f * gust_env;
            case kModExposure: { const float x = std::clamp(speed, 0.f, 1.f); return x * x * (.7f + .6f * gust_env); }
            default: return 1.f;
        }
    }
    // Chooses the loops that play: per rule its VOICES nearest sources within FAR, then the loudest kMaxEmitVoices overall
    // (a playing loop counts 30% louder, so two equal sources do not swap back and forth). New loops start on a random clip
    // of the pool at a random point and fade in; the ones left out fade out.
    struct EmitCand { int rule; uint32_t key; float score; };
    std::vector<EmitCand> emit_cands_scratch;
    std::vector<std::pair<float, const world_sound::Source *>> emit_near_scratch;
    std::vector<world_sound::Source> emit_box_scratch;
    void emit_select() {
        auto &cands = emit_cands_scratch;
        auto &near_src = emit_near_scratch;
        auto &box_tmp = emit_box_scratch;
        cands.clear();
        for (size_t ri = 0; ri < emit_rules.size(); ++ri) {
            const EmitRule &e = emit_rules[ri];
            if (e.scope == -1 || emit_scope[e.kind] != e.scope) continue;
            box_tmp.clear();
            for_sources(e.kind, e.scope, [&](const world_sound::Source &s) { box_tmp.push_back(s); });
            near_src.clear();
            for (const auto &s : box_tmp) {
                float q[3]; const float *L; float Y;
                const float d = nearest_listener(s, q, L, Y);
                if (d < e.far_d) near_src.push_back({d, &s});
            }
            const size_t take = std::min<size_t>(near_src.size(), std::max(1u, e.voices));
            std::partial_sort(near_src.begin(), near_src.begin() + std::ptrdiff_t(take), near_src.end(),
                              [](const auto &a, const auto &b) { return a.first < b.first; });
            for (size_t i = 0; i < take; ++i) {
                const world_sound::Source &s = *near_src[i].second;
                const uint32_t key = uint32_t(e.kind) << 16 | s.id;
                float score = e.gain * emit_dist_gain(near_src[i].first, e.ref, e.far_d) * emit_mod_gain(e, s.speed);
                for (const auto &v : evoices) if (v.rule == int(ri) && v.key == key && v.target > 0) score *= 1.3f;
                if (score > 1e-4f) cands.push_back({int(ri), key, score});
            }
        }
        std::sort(cands.begin(), cands.end(), [](const EmitCand &a, const EmitCand &b) { return a.score > b.score; });
        if (cands.size() > kMaxEmitVoices) cands.resize(kMaxEmitVoices);
        for (auto &v : evoices) {
            v.target = 0;
            for (const auto &c : cands) if (c.rule == v.rule && c.key == v.key) v.target = 1;
        }
        for (const auto &c : cands) {
            bool have = false;
            for (const auto &v : evoices) have |= v.rule == c.rule && v.key == c.key && v.target > 0;
            if (have || evoices.size() >= kMaxEmitVoices + 6) continue;
            const EmitRule &e = emit_rules[size_t(c.rule)];
            const Bed &b = beds[size_t(e.bed)];
            EmitVoice v;
            v.rule = c.rule; v.key = c.key;
            v.clip = b.clips[size_t(rand01() * float(b.clips.size())) % b.clips.size()];
            const BedClip &bc = bed_clips[size_t(v.clip)];
            v.pos = double(rand01()) * double(bc.frames());
            if (bc.streamed()) { v.stream = BedStream::create_async(bc, size_t(v.pos)); v.pos -= std::floor(v.pos); }
            v.pitch = 1.f + e.pitch * (2.f * rand01() - 1.f);
            v.ph1 = rand01() * 2 * kPi; v.ph2 = rand01() * 2 * kPi;
            v.hz1 = .04f + .06f * rand01(); v.hz2 = .013f + .03f * rand01();
            v.level = 0; v.target = 1;
            evoices.push_back(std::move(v));
        }
        st.emitters = unsigned(std::count_if(evoices.begin(), evoices.end(), [](const EmitVoice &v) { return v.target > 0; }));
    }
    // One-shots over the sources (lava pops, ice cracks, wave slaps round a moving boat): every MIN..MAX seconds a source of
    // the kind within FAR is picked (nearer ones more often) and the one-shot plays at a random point of it.
    void emit_run_shots(double dt) {
        for (auto &s : emit_shots) {
            if (s.scope == -1 || shot_scope[s.kind] != s.scope) { s.wait = -1; continue; }
            if (s.wait < 0) { s.wait = s.min_s * .3 + double(rand01()) * s.max_s * .6; continue; }
            s.wait -= dt;
            if (s.wait > 0) continue;
            s.wait = s.min_s + double(rand01()) * (s.max_s - s.min_s);
            world_sound::Source pick[32];
            float weight[32], total = 0;
            unsigned n = 0;
            for_sources(s.kind, s.scope, [&](const world_sound::Source &src) {
                if (n >= 32) return;
                if ((src.flags & world_sound::kDynamic) && src.kind == world_sound::kBoat && src.speed < .5f) return;  // a boat at rest
                float q[3]; const float *L; float Y;
                const float d = nearest_listener(src, q, L, Y);
                if (d >= s.far_d) return;
                pick[n] = src; weight[n] = 1.f / (1.f + d * .25f); total += weight[n]; ++n;
            });
            if (!n) continue;
            float r = rand01() * total;
            unsigned k = 0;
            while (k + 1 < n && r > weight[k]) r -= weight[k++];
            const world_sound::Source &src = pick[k];
            SoundEvent e{};
            e.has_pos = true;
            for (int c = 0; c < 3; ++c) e.pos[c] = src.lo[c] + rand01() * (src.hi[c] - src.lo[c]);
            if (s.where >= 1) e.pos[1] = src.hi[1];
            if (s.where == 2) {  // round the edge: a random point on the box's outline
                const float wx = src.hi[0] - src.lo[0], wz = src.hi[2] - src.lo[2], t = rand01() * 2.f * (wx + wz);
                if (t < wx) { e.pos[0] = src.lo[0] + t; e.pos[2] = src.lo[2]; }
                else if (t < 2 * wx) { e.pos[0] = src.lo[0] + t - wx; e.pos[2] = src.hi[2]; }
                else if (t < 2 * wx + wz) { e.pos[0] = src.lo[0]; e.pos[2] = src.lo[2] + t - 2 * wx; }
                else { e.pos[0] = src.hi[0]; e.pos[2] = src.lo[2] + t - 2 * wx - wz; }
            }
            e.game_time = float(spot_clock);
            const uint64_t before = serial;
            start(s.rule, e);
            if (serial != before) ++st.emitter_shots;
        }
    }
    // Mixes the playing loops into the voice bus (positional: pan, distance, air absorption, head shadow, reverb send) and
    // runs the one-shots. A loop's stereo is kept as width while the listener is near or inside a wide source (inside a
    // waterfall's spray it surrounds; far off it is a point).
    void run_emitters(size_t frames, float amb) {
        emit_resolve_scopes();
        const double dt = double(frames) / mix_rate;
        emit_select_wait -= dt;
        if (emit_select_wait <= 0) { emit_select_wait = .1; emit_select(); }
        if (!emit_shots.empty() && ambience_realm >= 0) emit_run_shots(dt);
        const float fade_in = float(1.0 / (0.9 * mix_rate)), fade_out = float(1.0 / (1.6 * mix_rate));
        const float duck = 1.f - .3f * combat_env;
        const float inv = 1.f / float(std::max<size_t>(frames, 1));
        const float block_dt = float(dt);
        for (auto &v : evoices) {
            const EmitRule &e = emit_rules[size_t(v.rule)];
            world_sound::Source s;
            const float *L = listener; float Y = yaw;
            if (find_source(v.key, e.scope, s)) {
                float q[3];
                nearest_listener(s, q, L, Y);
                std::copy(q, q + 3, v.src);
                v.speed = s.speed;
                v.extent = std::max(s.hi[0] - s.lo[0], s.hi[2] - s.lo[2]);
                v.found = true;
            } else {
                v.found = false;
                v.target = 0;
                listener_for(v.src, L, Y);
            }
            if (ambience_realm < 0) v.target = 0;
            const float dx = v.src[0] - L[0], dy = v.src[1] - L[1], dz = v.src[2] - L[2];
            const float right = dx * -std::cos(Y) + dz * std::sin(Y);
            const float front = dx * -std::sin(Y) + dz * -std::cos(Y);
            const float flat = std::sqrt(right * right + front * front);
            const float dist = std::sqrt(flat * flat + dy * dy);
            v.ph1 += 2 * kPi * v.hz1 * block_dt; v.ph2 += 2 * kPi * v.hz2 * block_dt;
            if (v.ph1 > 2 * kPi) v.ph1 -= 2 * kPi;
            if (v.ph2 > 2 * kPi) v.ph2 -= 2 * kPi;
            const float drift = std::pow(10.f, 1.5f * (.6f * std::sin(v.ph1) + .4f * std::sin(v.ph2)) / 20.f);
            float g = e.gain * emit_dist_gain(dist, e.ref, e.far_d) * emit_mod_gain(e, v.speed) * drift * amb * duck;
            float pitch = v.pitch;
            if (e.mod == kModSpeed) pitch *= .88f + .24f * std::clamp(v.speed / 8.f, 0.f, 1.f);
            else if (e.mod == kModGust || e.mod == kModExposure) pitch *= .97f + .06f * gust_env;
            // width: how much of the listener's view the source fills (1 inside it), scaled by the rule's WIDTH
            const float half = .5f * v.extent;
            const float w = std::clamp(e.width, 0.f, 1.f) * (dist < .5f ? 1.f : std::clamp(half / (dist + half + 1.f), 0.f, 1.f));
            float x = flat > 1e-3f ? right / flat : 0.f;
            x *= .85f * std::min(1.f, flat / 4.f) * (1.f - .7f * w);
            const bool behind = front < 0.f && flat > 1.f;
            float cutoff = 20000.f / (1.f + dist / 45.f);
            if (behind) { cutoff = std::min(cutoff, 20000.f - 13000.f * std::min(1.f, -front / std::max(flat, 1e-3f))); g *= .88f; }
            const float tl = std::sqrt(.5f * (1.f - x)) * g, tr = std::sqrt(.5f * (1.f + x)) * g, ts = g * w * .8f;
            const float tlp = std::min(1.f, 1.f - std::exp(-2.f * kPi * cutoff / float(mix_rate)));
            const float tsend = (.5f + .5f * std::min(1.f, dist / 30.f)) * g * .6f;
            if (!v.started) { v.gl = tl; v.gr = tr; v.gs = ts; v.lp = tlp; v.send = tsend; v.started = true; }
            const float sl = (tl - v.gl) * inv, sr = (tr - v.gr) * inv, ss = (ts - v.gs) * inv, slp = (tlp - v.lp) * inv, ssd = (tsend - v.send) * inv;
            const BedClip &c = bed_clips[size_t(v.clip)];
            const size_t n = std::max<size_t>(1, c.frames());
            const double step = double(kRate) / mix_rate * double(pitch);
            for (size_t f = 0; f < frames; ++f) {
                v.level = v.target > v.level ? std::min(v.target, v.level + fade_in) : std::max(v.target, v.level - fade_out);
                v.gl += sl; v.gr += sr; v.gs += ss; v.lp += slp; v.send += ssd;
                float l, r;
                const uint64_t i = uint64_t(v.pos);
                const float t = float(v.pos - double(i));
                if (v.stream && !v.stream->ready()) {   // decoder still being built off the audio thread: silent until then
                    l = r = 0.f;
                    v.stream->waiting(i);
                    v.pos += step;   // time keeps running, so the loop stays aligned with its PCM form
                } else if (v.stream) {
                    const int16_t *x0 = v.stream->frame(i);
                    const float l0 = float(x0[0]), r0 = float(x0[1]);
                    const int16_t *x1 = v.stream->frame(i + 1);
                    l = (l0 * (1 - t) + float(x1[0]) * t) * (1.f / 32767.f);
                    r = (r0 * (1 - t) + float(x1[1]) * t) * (1.f / 32767.f);
                    v.pos += step;
                } else {
                    const size_t a = size_t(i % n), b = (a + 1) % n;
                    l = (float(c.pcm[a * 2]) * (1 - t) + float(c.pcm[b * 2]) * t) * (1.f / 32767.f);
                    r = (float(c.pcm[a * 2 + 1]) * (1 - t) + float(c.pcm[b * 2 + 1]) * t) * (1.f / 32767.f);
                    v.pos += step;
                    if (v.pos >= double(n)) v.pos -= double(n);
                }
                const float mid = .5f * (l + r), side = .5f * (l - r);
                v.lp_state[0] += v.lp * (mid - v.lp_state[0]);
                v.lp_state[1] += v.lp * (side - v.lp_state[1]);
                const float lv = v.level;
                bus[2 * f] += (v.lp_state[0] * v.gl + v.lp_state[1] * v.gs) * lv;
                bus[2 * f + 1] += (v.lp_state[0] * v.gr - v.lp_state[1] * v.gs) * lv;
                send[f] += v.lp_state[0] * v.send * lv;
            }
            v.gl = tl; v.gr = tr; v.gs = ts; v.lp = tlp; v.send = tsend;
        }
        evoices.erase(std::remove_if(evoices.begin(), evoices.end(), [](const EmitVoice &v) { return v.target <= 0 && v.level <= 0; }),
                      evoices.end());
    }

    void spatialise(const Voice &v, float &gl, float &gr, float &lp) const {
        if (!v.spatial || !v.has_pos) { gl = gr = v.gain; lp = 1.f; return; }
        const float *L; float Y;
        listener_for(v.src, L, Y);
        const float dx = v.src[0] - L[0], dy = v.src[1] - L[1], dz = v.src[2] - L[2];
        const float right = dx * -std::cos(Y) + dz * std::sin(Y);
        const float front = dx * -std::sin(Y) + dz * -std::cos(Y);
        const float flat = std::sqrt(right * right + front * front);
        const float dist = std::sqrt(flat * flat + dy * dy);
        // Pan: the lateral share of the direction; close sources stay near the centre, 15% always reaches the far ear.
        float x = flat > 1e-3f ? right / flat : 0.f;
        x *= .85f * std::min(1.f, flat / 4.f);
        gl = std::sqrt(.5f * (1.f - x));
        gr = std::sqrt(.5f * (1.f + x));
        const float atten = rules[v.rule].death_voice ? std::max(.65f, 1.f / (1.f + std::max(0.f, dist - 18.f) / 48.f))
            : v.dramatic_blast
            ? (1.f / (1.f + std::max(0.f, dist - 18.f) / 48.f))
            : (1.f / (1.f + std::max(0.f, dist - 8.f) / 25.f));
        // Smooth head shadow across the listener and the left/right plane.
        const float rear = std::clamp(-front / std::max(flat, 2.f), 0.f, 1.f);
        float cutoff = 20000.f / (1.f + dist / 45.f);  // air absorption
        cutoff = std::min(cutoff, 20000.f - 13000.f * rear);
        const float g = v.gain * atten * (1.f - .12f * rear);
        gl *= g; gr *= g;
        lp = std::min(1.f, 1.f - std::exp(-2.f * kPi * cutoff / float(mix_rate)));
    }

    static bool is_explosion_cue(const std::string &name) {
        if (name.find("GENKILL") != std::string::npos) return false;
        return name.find("EXPLO") != std::string::npos ||
               name.find("BARREL_GAS") != std::string::npos ||
               name.find("BOMB") != std::string::npos ||
               name.find("BLAST") != std::string::npos;
    }

    void start(int ri, const SoundEvent &e) {
        Rule &r = rules[size_t(ri)];
        if (r.clips.empty()) return;
        if (!r.death_voice && std::fabs(e.game_time - r.last_time) < .03f) { ++st.skipped_retrigger; return; }
        if (r.chance < 1.f && rand01() >= r.chance) { ++st.skipped_chance; return; }
        int pick = r.clips[size_t(rand01() * float(r.clips.size())) % r.clips.size()];
        if (r.clips.size() > 1 && pick == r.last_clip)
            pick = r.clips[(size_t(std::find(r.clips.begin(), r.clips.end(), pick) - r.clips.begin()) + 1) % r.clips.size()];
        const HostLayer *shape = layer_shape;
        if (!shape) {  // a destruction layer leaves the rule's retrigger window and last clip to the game's own sounds
            r.last_clip = pick;
            r.last_time = e.game_time;
        }
        // A stolen voice that is already sounding gets a smooth ~6 ms raised-cosine release ramp (finished and removed by
        // mix()); one still waiting to start is removed at once. If fading voices ever reach the cap during an extreme burst,
        // drop the already-fading voice closest to zero instead of hard-cutting a loud live voice.
        auto steal = [&](size_t i) {
            Voice &sv = voices[i];
            if (sv.wait || sv.fade_total) { voices.erase(voices.begin() + std::ptrdiff_t(i)); return; }
            if (voices.size() >= kMaxVoices + 64) {
                size_t quietest_fade = SIZE_MAX;
                for (size_t k = 0; k < voices.size(); ++k)
                    if (voices[k].fade_total && (quietest_fade == SIZE_MAX || voices[k].fade_left < voices[quietest_fade].fade_left))
                        quietest_fade = k;
                if (quietest_fade != SIZE_MAX) {
                    voices.erase(voices.begin() + std::ptrdiff_t(quietest_fade));
                    if (quietest_fade < i) --i;
                } else {
                    voices.erase(voices.begin() + std::ptrdiff_t(i));
                    return;
                }
            }
            Voice &target = voices[i];
            target.fade_total = target.fade_left = std::max<size_t>(1, size_t(0.006 * mix_rate));
        };
        unsigned same = 0, live = 0;
        size_t oldest_same = SIZE_MAX;
        for (size_t i = 0; i < voices.size(); ++i) {
            if (voices[i].fade_total) continue;  // already being released
            ++live;
            if (voices[i].rule == ri) { ++same; if (oldest_same == SIZE_MAX || voices[i].serial < voices[oldest_same].serial) oldest_same = i; }
        }
        // A destruction layer never steals: when its rule or the engine is full it is left out instead.
        if (shape && (same >= kMaxPerRule || live >= kMaxVoices)) { ++st.skipped_retrigger; return; }
        if (!r.death_voice && same >= kMaxPerRule) {
            steal(oldest_same); ++st.stolen; --live;
        }
        if (live >= kMaxVoices) {
            // Prefer stealing the quietest live voice (oldest on ties) so distant footsteps/ambience yield to close combat.
            size_t victim = SIZE_MAX;
            float victim_lvl = 1e30f;
            for (size_t i = 0; i < voices.size(); ++i) {
                if (voices[i].fade_total) continue;
                if (rules[voices[i].rule].death_voice) continue;
                const float lvl = voices[i].started ? std::max(voices[i].gl, voices[i].gr) : voices[i].gain;
                if (victim == SIZE_MAX || lvl < victim_lvl - 1e-4f ||
                    (std::fabs(lvl - victim_lvl) <= 1e-4f && voices[i].serial < voices[victim].serial)) {
                    victim = i;
                    victim_lvl = lvl;
                }
            }
            if (victim == SIZE_MAX) {
                if (!r.death_voice) return;
                for (size_t i = 0; i < voices.size(); ++i)
                    if (!voices[i].fade_total && (victim == SIZE_MAX || voices[i].serial < voices[victim].serial))
                        victim = i;
            }
            if (victim != SIZE_MAX) { steal(victim); ++st.stolen; }
        }
        Voice v;
        v.clip = &clips[size_t(pick)];
        v.rule = ri;
        const float pitch = (1.f + r.pitch_var * (2.f * rand01() - 1.f)) * (shape ? shape->pitch : 1.f);
        v.step = double(kRate) / mix_rate * pitch;
        v.wait = size_t((start_delay + r.delay + (shape ? shape->delay : 0.f)) * mix_rate);
        const float vol = e.has_cue && e.volume > 0 ? std::min(1.f, float(e.volume) / 255.f) : 1.f;
        const bool blast = is_explosion_cue(r.name);
        const float blast_boost = blast ? 1.4125f : 1.f;  // +3.0 dB punch for barrel & combat explosions (clean headroom before limiter)
        v.gain = r.gain * vol * blast_boost * std::pow(10.f, (rand01() - .5f) * 2.f / 20.f) * (shape ? shape->gain : 1.f);  // +-1 dB
        v.dramatic_blast = blast;
        if (r.death_voice) v.gain *= 1.585f;  // +4.0 dB over the accompanying impact, balanced with combat and bosses
        v.spatial = r.spatial;
        v.has_pos = e.has_pos;
        if (e.has_pos) std::copy(e.pos, e.pos + 3, v.src);
        v.pos_addr = e.pos_addr;
        v.serial = ++serial;
        voices.push_back(v);
        if (r.death_voice) ++st.death_cues;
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
        uint32_t type[4]{};
        float hp[4]{};
        unsigned deaths = 0;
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
        tap.deaths = 0;
        if (!boss) { tap.primed = false; return; }
        const bool prime = !tap.primed;  // first sight of a fight (or of the map): learn the moves, raise nothing
        for (int i = 0; i < (level == 0x1F ? 4 : 1); ++i) {
            const uint32_t rec = kBossRec + uint32_t(i) * kRecStride, type = r.u32(rec);
            // Boss bodies and Chimera heads use critter records, outside the normal creature array.
            const float hp = r.f32(rec + 0x23Cu);
            if (!prime && type && type == tap.type[i] && tap.hp[i] > 0.f && hp <= 0.f) {
                const float pos[] = {r.f32(rec + 0x30), r.f32(rec + 0x34), r.f32(rec + 0x38)};
                fire_death(level, pos, r.f32(sound_tap::kGameTime));
                ++tap.deaths;
            }
            tap.type[i] = type;
            tap.hp[i] = hp;
            const int16_t move = type ? r.s16(rec + 0x100) : int16_t(-1);
            const uint32_t used_tab = r.u32(rec + 0x1AC);
            const float used = move >= 0 && used_tab ? r.f32(used_tab + 4u * uint32_t(move)) : 0.f;
            const bool entered = move >= 0 && (move != tap.move[i] || (std::isfinite(used) && used > tap.used[i] + .25f));
            tap.move[i] = move;
            tap.used[i] = used;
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

    // ---- Material-aware Player & Enemy Footsteps + Enemy Random/Idle Vocalizations (read-only guest RAM) ----
    // Floor material (docs/audio/SOUND_ENGINE.md, "Footsteps"): water where the actor stands in a water surface the scene
    // renderer published (surface_hints.h), else what the level is underfoot (level_default_mat, all 63 levels), else the
    // realm. The arcade only ever plays S_STEPROCK in play, so its own step name carries no material; the rare explicit
    // S_STEPWOOD/MET/WATER/SNOW names are trusted. Cues STEP/PLR_{HEAVY,LIGHT,SOFT}_<MAT>, STEP/ENEMY_<CLASS>_<MAT>,
    // STEP/ENEMY_HOVER, STEP/ENEMY_WING; the rules come from tools/audio/footsteps/pools.py (step_rules), whose SURFACES
    // list must match kMatSuffix below.
    enum class FloorMat : uint8_t { Stone = 0, Wood, Metal, Water, Snow, Sand, Grass, Ice, Mud, Gravel, Carpet, Count };
    static const char *mat_suffix(FloorMat m) {
        static const char *kMatSuffix[] = {"STONE", "WOOD", "METAL", "WATER", "SNOW", "SAND", "GRASS", "ICE", "MUD", "GRAVEL", "CARPET"};
        return kMatSuffix[unsigned(m) < unsigned(FloorMat::Count) ? unsigned(m) : 0];
    }
    static FloorMat realm_default_mat(uint32_t realm) {
        switch (realm) {
            case 2: case 6: return FloorMat::Gravel;  // Mountain, Hell: rock, scree and ash
            case 3: case 8: return FloorMat::Sand;    // Desert, Battlefield: sand and trodden dirt
            case 4: return FloorMat::Grass;           // Forest
            case 9: return FloorMat::Snow;            // Ice
            case 10: case 11: return FloorMat::Wood;  // Dream (carnival boards), Sky (decks)
            default: return FloorMat::Stone;          // Castle, Temple, Town, Secret, test levels
        }
    }
    // What each level is underfoot (level id 0x8021CBE8 = realm << 8 | index; names as tools/audio/ambience/levels.py).
    static FloorMat level_default_mat(uint32_t level_id, uint32_t realm) {
        using M = FloorMat;
        switch (level_id) {
            case 0x100: case 0x101: case 0x102: case 0x103: case 0x104: case 0x105: return M::Stone;  // Castle A1..A6: flagstones
            case 0x200: return M::Stone;                                     // Mountain B1: paved terraces
            case 0x201: case 0x202: case 0x203: return M::Gravel;            // B2 canyon, B3 ledges, B4 cave: rock and scree
            case 0x204: case 0x205: return M::Gravel;                        // B5 lava cavern, B6 dragon lair: ash rock
            case 0x300: case 0x301: case 0x302: return M::Stone;             // Desert C1 canal city, C2 steps, C3 pyramid
            case 0x303: case 0x304: return M::Sand;                          // C4 canyon, C5 statue arena
            case 0x400: case 0x403: return M::Mud;                           // Forest D1 swamp village, D4 misty swamp
            case 0x401: case 0x402: case 0x404: return M::Grass;             // D2 root wood, D3 great tree, D5 canopy
            case 0x500: case 0x501: return M::Stone;                         // Temple E1 cathedral, E2 sanctum
            case 0x600: case 0x601: return M::Gravel;                        // Hell F1, F2: brimstone and ash
            case 0x700: case 0x701: case 0x703: return M::Stone;             // Town G1, G2 riverside, G4 sewers
            case 0x702: return M::Sand;                                      // G3 walled yard: packed dirt
            case 0x704: return M::Grass;                                     // G5 graveyard
            case 0x800: case 0x801: return M::Sand;                          // Battlefield H1 siege, H2 ridge: churned dirt
            case 0x802: case 0x803: return M::Wood;                          // H3 war hall, H4 siege platform
            case 0x900: case 0x901: return M::Snow;                          // Ice I1 frozen docks, I2 frozen camp
            case 0x902: case 0x903: case 0x904: return M::Ice;               // I3 crystal mine, I4 frozen falls, I5 yeti cavern
            case 0xA00: case 0xA01: case 0xA02: case 0xA04: return M::Wood;  // Dream J1/J2/J6 carnival, J3 toy rooms
            case 0xA03: case 0xA05: return M::Stone;                         // J4 floating castle, J5 starfield
            case 0xB00: case 0xB01: case 0xB04: return M::Stone;             // Sky K1 beacon isle, K2, K5 slime arena
            case 0xB02: case 0xB03: return M::Wood;                          // K3 raft decks, K4 airship fleet
            case 0xC00: return M::Carpet;                                    // Secret S1 Midway office
            case 0xC01: return M::Grass;                                     // S2 mushroom garden
            case 0xC02: return M::Metal;                                     // S3 space platforms
            case 0xC04: return M::Mud;                                       // S5 trench maze
            case 0xC05: return M::Wood;                                      // S6 boardwalk
            default: return realm_default_mat(level_id < 0x10000u ? level_id >> 8 : realm);
        }
    }
    // Player gear weight from G_PDATA_CHAR: 0=War, 1=Val, 2=Wiz, 3=Arc, 4=Dwf, 5=Kni, 6=Sor, 7=Jes; 8-15 are the second
    // hero of the same class (Minotaur, Falconess, Jackal, Tigress, Ogre, Unicorn, Medusa, Hyena).
    static const char *player_gear_prefix(int32_t ch) {
        switch (ch >= 8 && ch < 16 ? ch - 8 : ch) {
            case 0: case 1: case 4: case 5: return "PLR_HEAVY_";  // armour: boot step + armour movement
            case 2: case 6: return "PLR_SOFT_";                   // robes: soft step + cloth
            default: return "PLR_LIGHT_";                         // archer, jester: shoe step + leather
        }
    }
    static const char *player_weapon_impact_cue(int32_t ch) {
        // Maps all 16 Gauntlet Dark Legacy hero IDs (character_choices.h) to their weapon impact thud class.
        switch (ch) {
            case 0: case 8: return "AXE";              // Warrior, Minotaur
            case 1: case 5: case 9: case 13: return "SWORD";  // Valkyrie, Knight, Falconess, Unicorn
            case 4: case 12: return "HAMMER";          // Dwarf, Ogre
            case 3: return "BOW";                      // Archer
            case 2: case 6: case 10: case 14: return "MAGIC"; // Wizard, Sorceress, Jackal, Medusa
            case 11: return "CLAWS";                   // Tigress
            case 7: case 15: return "BOMB";            // Jester, Hyena
            default: return "AXE";
        }
    }
    const char *nearest_player_weapon(const float pos[3]) const {
        int best = -1;
        float best_d2 = 1e9f;
        for (int p = 0; p < 4; ++p) {
            if (!world_tap.players[p].active) continue;
            const float dx = pos[0] - world_tap.players[p].pos[0], dz = pos[2] - world_tap.players[p].pos[2];
            const float d2 = dx * dx + dz * dz;
            if (d2 < best_d2) { best_d2 = d2; best = p; }
        }
        return player_weapon_impact_cue(best >= 0 ? world_tap.players[best].char_id : 0);
    }
    struct EnemyLoco {
        const char *step_prefix;  // nullptr -> use flat_cue (hover/wing)
        const char *flat_cue;     // ENEMY_HOVER / ENEMY_WING
        float stride;             // horizontal world units per footstep
        const char *idle_cue;     // IDLE/<name>
    };
    static EnemyLoco enemy_loco(uint32_t kind) {
        switch (kind) {
            case 0: case 9: case 22: return {"ENEMY_SKITTER_", nullptr, 1.45f, "INSECT_CHITTER"};        // Scorpion, Spider, Hand
            case 1: case 11: return {"ENEMY_GIANT_", nullptr, 3.1f, kind == 11 ? "TREANT_CREAK" : "BEAST_GROWL"}; // Troll, Treefolk
            case 2: case 17: return {"ENEMY_BOOT_", nullptr, 2.3f, "DEMON_BREATH"};                      // Demon, Ice Demon
            case 3: return {"ENEMY_PAW_", nullptr, 1.25f, "RAT_SQUEAK"};                                 // Rat
            case 4: case 16: case 23: return {"ENEMY_BOOT_", nullptr, 2.15f, "ORC_SNARL"};               // Grunt, Ice Grunt, Imp
            case 5: return {"ENEMY_ARMOUR_", nullptr, 2.25f, "ORC_SNARL"};                               // Knight
            case 6: return {"ENEMY_SLITHER_", nullptr, 1.9f, "REPTILE_HISS"};                            // Snake
            case 7: return {nullptr, "ENEMY_HOVER", 3.4f, "SPECTRAL_WHISPER"};                           // Sorcerer
            case 8: case 13: return {"ENEMY_SHAMBLE_", nullptr, 2.0f, "UNDEAD_GROAN"};                   // Mummy, Zombie
            case 10: return {"ENEMY_BOOT_", nullptr, 2.15f, "REPTILE_HISS"};                             // Lizardman
            case 12: case 14: case 21: return {"ENEMY_SLITHER_", nullptr, 1.85f, "SLIME_GURGLE"};        // Maggot, Plague, Acid
            case 15: case 18: return {"ENEMY_PAW_", nullptr, 1.6f, "WOLF_SNARL"};                        // Wolf, Dog
            case 19: return {"ENEMY_SKEL_", nullptr, 2.05f, "SKEL_RATTLE"};                              // Skeleton
            case 20: case 28: return {nullptr, "ENEMY_HOVER", 3.4f, "SPECTRAL_WHISPER"};                 // Ghost, It
            case 24: case 38: case 39: return {"ENEMY_GIANT_", nullptr, 3.6f, "DEMON_BREATH"};           // Garm2, Skorne 1/2
            case 26: case 40: return {"ENEMY_GIANT_", nullptr, 3.4f, "GOLEM_CREAK"};                     // Golem, Garm1
            case 27: return {nullptr, "ENEMY_HOVER", 3.4f, "DEATH_WHISPER"};                             // Death
            case 29: case 30: return {nullptr, "ENEMY_WING", 3.8f, "BEAST_GROWL"};                       // Gargoyle, Dragon
            case 31: return {"ENEMY_GIANT_", nullptr, 3.2f, "BEAST_GROWL"};                              // Chimera
            case 32: case 36: return {nullptr, "ENEMY_HOVER", 3.6f, "SPECTRAL_WHISPER"};                 // Genie, Wraith
            case 33: return {"ENEMY_SKITTER_", nullptr, 2.2f, "INSECT_CHITTER"};                         // Drider
            case 34: return {"ENEMY_SLITHER_", nullptr, 2.8f, "SLIME_GURGLE"};                           // Plague Boss
            case 35: return {"ENEMY_GIANT_", nullptr, 3.4f, "BEAST_GROWL"};                              // Yeti
            case 37: return {nullptr, "ENEMY_HOVER", 3.4f, "SKEL_RATTLE"};                               // Lich
            default: return {"ENEMY_BOOT_", nullptr, 2.2f, "ORC_SNARL"};
        }
    }

    static const char *enemy_death_cue(uint32_t kind) {
        static constexpr const char *kNames[30] = {
            "SCORPION", "TROLL", "DEMON", "RAT", "GRUNT", "KNIGHT", "SNAKE", "SORCERER",
            "MUMMY", "SPIDER", "LIZARDMAN", "TREEFOLK", "MAGGOT", "ZOMBIE", "PLAGUE", "WOLF",
            "ICE_GRUNT", "ICE_DEMON", "DOG", "SKELETON", "GHOST", "ACID", "HAND", "IMP",
            "BRUTE", "STATUE", "GOLEM", "DEATH", "IT", "GARGOYLE"
        };
        static constexpr const char *bossVoices[] = {
            "GARGOYLE", "WOLF", "GHOST", "SPIDER", "PLAGUE", "TROLL",
            "GHOST", "SKELETON", "DEMON", "DEMON", "BRUTE"
        };
        return kind < 30u ? kNames[kind] : kind <= 40u ? bossVoices[kind - 30u] : "GRUNT";
    }

    void fire_death(uint32_t kind, const float *at, float gt) {
        SoundEvent ev;
        ev.bank = "ENEMY_DEATH"; ev.name = enemy_death_cue(kind); ev.game_time = gt;
        if (at && std::isfinite(at[0]) && std::isfinite(at[1]) && std::isfinite(at[2])) {
            ev.has_pos = true;
            std::copy_n(at, 3, ev.pos);
        }
        if (!fire(ev.bank, ev.name, ev)) fire(ev.bank, "GRUNT", ev);
    }

    struct CreatureStepState {
        uint32_t node = 0;
        uint32_t kind = 0;
        float x = 0.f, y = 0.f, z = 0.f;
        float health = 0.f;
        float accum = 0.f;
        bool valid = false;
        bool death_fired = false;
    };
    struct PlayerCache {
        bool active = false;
        int32_t char_id = -1;
        float pos[3] = {0.f, 0.f, 0.f};
        float prev[2] = {0.f, 0.f};      // x, z at the last speed sample
        float prev_t = -1.f;             // game time of that sample
        float speed = 0.f;               // horizontal units/s (smoothed)
        float run_ref = 0.f;             // fastest recent speed: the hero's run (adapts to haste/shrink)
        float dir[2] = {0.f, 1.f};       // heading on the ground (unit x, z)
        float last_step_t = -10.f;
        bool foot = false;               // alternates left/right
    };
    struct WorldAudioTap {
        CreatureStepState creatures[25]{};
        PlayerCache players[4]{};
        float last_enemy_step_t = -10.f;
        float next_idle_voice_t = -1.f;
        uint32_t kills[4]{};
        bool tracking_kills[4]{};
        unsigned uncredited = 0;   // deaths voiced at the last poll whose kill credit had not come yet
        float last_gt = -1.f;      // game time of the last poll
        float last_hit_kind_t[30]{};
        float last_hit_any_t = -10.f;
        uint32_t last_level = 0xFFFFFFFFu;
        uint32_t level = 0xFFFFFFFFu, realm = 0;  // of the current update (for player steps raised by event())
        surface_hints::WaterSet water;
        uint32_t water_serial = 0xFFFFFFFFu;
        // Barrel breaks (section 4 of update_world_taps): the broken bit of every barrel item, the recent host break
        // cues, and the arcade's own barrel cues held back until the item scan has run.
        struct BarrelSlot { uint32_t info = 0; bool broken = true; };
        struct BarrelFire { float pos[3]; float t; int type; };
        std::vector<BarrelSlot> barrels;
        bool barrels_primed = false;
        BarrelFire barrel_fires[8]{};
        unsigned barrel_fire_n = 0;
        std::vector<SoundEvent> barrel_pending;
        void reset_barrels() {
            barrels.clear(); barrels_primed = false; barrel_pending.clear();
            for (auto &f : barrel_fires) f.t = -10.f;
        }
    } world_tap;

    // Arcade barrel cue (S_BARREL_WOOD<r> / S_BARREL_EXPLO<r> / S_BARREL_GAS<r>): 0 wood, 1 explosive, 2 poison, else -1.
    static int barrel_cue_type(const std::string &name) {
        std::string un = upper(name);
        if (un.rfind("S_", 0) == 0) un.erase(0, 2);
        if (un.rfind("BARREL_WOOD", 0) == 0) return 0;
        if (un.rfind("BARREL_EXPLO", 0) == 0) return 1;
        if (un.rfind("BARREL_GAS", 0) == 0) return 2;
        return -1;
    }
    bool has_host_barrels() const { return by_key.count("BREAK/BARREL_WOOD") > 0; }
    // The arcade's barrel cue only arrives when its sound command got a voice, so a break could stay silent (the map's
    // replace rule mutes the arcade sample either way). The item scan below raises a guaranteed host cue instead; the
    // arcade cue is held here and played only when no barrel broke with it (other breakables share S_BARREL_WOOD).
    bool hold_barrel_cue(const SoundEvent &e) {
        if (!has_host_barrels() || barrel_cue_type(e.name) < 0) return false;
        if (world_tap.barrel_pending.size() < 16) world_tap.barrel_pending.push_back(e);
        return true;
    }
    void update_barrel_breaks(const GuestRam &r, float gt) {
        static const char *const kCue[3] = {"BARREL_WOOD", "BARREL_EXPLO", "BARREL_GAS"};
        constexpr uint32_t kItemBase = 0x8021CDA8u, kItemCount = 0x8021CDA0u, kItemStride = 0xD8u;
        auto &w = world_tap;
        const uint32_t base = r.u32(kItemBase);
        const int32_t n = int32_t(r.u32(kItemCount));
        if (has_host_barrels() && n > 0 && n <= 4096 && r.ok(base, size_t(n) * kItemStride)) {
            if (w.barrels.size() != size_t(n)) { w.barrels.assign(size_t(n), {}); w.barrels_primed = false; }
            for (int32_t i = 0; i < n; ++i) {
                auto &s = w.barrels[size_t(i)];
                const uint32_t it = base + uint32_t(i) * kItemStride, info = r.u32(it);
                const uint16_t flags = r.u16(it + 0xACu);
                uint32_t sub = 0;
                const bool barrel = int16_t(flags) != -1 && info && r.ok(info, 0x38) &&
                                    (r.u32(info) == 2u || r.u32(info) == 10u) && (sub = r.u32(info + 4u)) >= 0x2Bu && sub <= 0x2Du;
                if (!barrel) { s.info = 0; s.broken = true; continue; }
                const bool broken = (flags & 1u) != 0;  // set by ItemDamage when the barrel breaks / blows up
                if (w.barrels_primed && s.info == info && !s.broken && broken) {
                    SoundEvent ev;
                    ev.bank = "BREAK"; ev.name = kCue[sub - 0x2Bu]; ev.game_time = gt;
                    for (int k = 0; k < 3; ++k) ev.pos[k] = r.f32(it + 0x48u + 4u * uint32_t(k));
                    ev.has_pos = std::isfinite(ev.pos[0]) && std::isfinite(ev.pos[1]) && std::isfinite(ev.pos[2]);
                    if (fire(ev.bank, ev.name, ev)) {
                        auto &f = w.barrel_fires[w.barrel_fire_n++ % 8u];
                        std::copy(ev.pos, ev.pos + 3, f.pos); f.t = gt; f.type = int(sub - 0x2Bu);
                    }
                }
                s.info = info; s.broken = broken;
            }
            w.barrels_primed = true;
        }
        for (const SoundEvent &e : w.barrel_pending) {
            const int type = barrel_cue_type(e.name);
            bool hosted = false;
            for (const auto &f : w.barrel_fires)
                if (f.type == type && std::fabs(gt - f.t) <= 0.4f &&
                    (!e.has_pos || std::hypot(e.pos[0] - f.pos[0], e.pos[2] - f.pos[2]) < 4.f)) { hosted = true; break; }
            if (!hosted) fire(e.bank, e.name, e);
        }
        w.barrel_pending.clear();
    }

    FloorMat resolve_mat_at(const float pos[3]) const {
        if (surface_hints::in_water(world_tap.water, world_tap.level, pos)) return FloorMat::Water;
        return level_default_mat(world_tap.level, world_tap.realm);
    }

    void update_world_taps(const GuestRam &r, bool in_play, uint32_t realm, uint32_t level_id,
                           const surface_hints::WaterSet *water_snapshot) {
        constexpr uint32_t kPlayers = 0x8021E3F0u, kPlayerStride = 0x964u, kPDataChar = 0x8015B8C0u;
        constexpr uint32_t kCreatures = 0x80220BB0u, kCreatureStride = 0x368u, kCreatureCount = 0x8021CD28u;
        world_tap.level = level_id;
        world_tap.realm = realm;
        if (!in_play) {
            for (auto &c : world_tap.creatures) { c.valid = false; c.death_fired = false; c.node = 0; }
            for (auto &p : world_tap.players) { p.active = false; p.prev_t = -1.f; }
            for (bool &active : world_tap.tracking_kills) active = false;
            world_tap.uncredited = 0;
            for (float &t : world_tap.last_hit_kind_t) t = -10.f;
            world_tap.last_hit_any_t = -10.f;
            world_tap.next_idle_voice_t = -1.f;
            world_tap.reset_barrels();
            return;
        }
        if (level_id != world_tap.last_level) {
            world_tap.last_level = level_id;
            for (auto &c : world_tap.creatures) { c.valid = false; c.death_fired = false; c.node = 0; }
            for (auto &p : world_tap.players) { p.prev_t = -1.f; p.run_ref = 0.f; p.speed = 0.f; p.last_step_t = -10.f; }
            for (bool &active : world_tap.tracking_kills) active = false;
            world_tap.uncredited = 0;
            for (float &t : world_tap.last_hit_kind_t) t = -10.f;
            world_tap.last_hit_any_t = -10.f;
            world_tap.last_enemy_step_t = -10.f;
            world_tap.next_idle_voice_t = -1.f;
            world_tap.reset_barrels();
        }
        if (water_snapshot && water_snapshot->serial != world_tap.water_serial) {
            world_tap.water = *water_snapshot;
            world_tap.water_serial = water_snapshot->serial;
        }
        const float gt = r.f32(sound_tap::kGameTime);
        if (!std::isfinite(gt) || gt < 0.f) return;
        // The clock went back or leapt (it is read every few milliseconds): another machine state was put in place
        // (attract demo, party state). Its kills, creatures and barrels are not changes that happened now.
        if (world_tap.last_gt >= 0.f && (gt < world_tap.last_gt || gt > world_tap.last_gt + 1.f)) {
            for (uint32_t i = 0; i < 25u; ++i) {
                auto &c = world_tap.creatures[i];
                const uint32_t cr = kCreatures + i * kCreatureStride;
                c.valid = false;
                c.death_fired = r.u32(cr + 0x9Cu) == 10u;   // already dying there
                c.node = r.u32(cr + 0x04u); c.kind = r.u32(cr);
            }
            for (bool &active : world_tap.tracking_kills) active = false;
            world_tap.uncredited = 0;
            world_tap.reset_barrels();
        }
        world_tap.last_gt = gt;

        // 4. Barrel breaks (wood, explosive, poison): guaranteed host cues BREAK/BARREL_* (tools/audio/combat/pools.py).
        update_barrel_breaks(r, gt);

        // 1. Cache active players: position, hero class, heading and ground speed (run vs walk for their steps).
        unsigned credited = 0;
        for (int p = 0; p < 4; ++p) {
            const uint32_t pl = kPlayers + uint32_t(p) * kPlayerStride;
            const bool playing = r.u32(pl + 0xC8u) == 1;
            const uint32_t kills = r.u32(pl + 0x1CCu);
            const uint32_t delta = kills - world_tap.kills[p];
            if (playing && world_tap.tracking_kills[p] && delta <= 25u) credited += delta;
            world_tap.tracking_kills[p] = playing;
            world_tap.kills[p] = kills;
            const uint32_t node = r.u32(pl + 0x0Cu);
            auto &pc = world_tap.players[p];
            pc.active = node != 0;
            if (!pc.active) { pc.prev_t = -1.f; continue; }
            pc.char_id = int32_t(r.u32(kPDataChar + uint32_t(p) * 4u));
            const uint32_t pos_off = (r.u16(pl + 0x8FEu) & 0x20u) ? 0xBCu : 0x34u;
            for (int k = 0; k < 3; ++k) pc.pos[k] = r.f32(pl + pos_off + uint32_t(k) * 4u);
            if (!std::isfinite(pc.pos[0]) || !std::isfinite(pc.pos[2])) { pc.prev_t = -1.f; continue; }
            const float dt = gt - pc.prev_t;
            if (pc.prev_t < 0.f || dt < 0.f || dt > 0.5f) {
                pc.prev[0] = pc.pos[0]; pc.prev[1] = pc.pos[2]; pc.prev_t = gt;
            } else if (dt >= 0.05f) {
                const float dx = pc.pos[0] - pc.prev[0], dz = pc.pos[2] - pc.prev[1];
                const float d = std::hypot(dx, dz);
                const float v = d > 8.f ? pc.speed : d / dt;  // a teleport keeps the last speed
                pc.speed += (v - pc.speed) * 0.5f;
                if (d > 0.05f && d <= 8.f) { pc.dir[0] = dx / d; pc.dir[1] = dz / d; }
                pc.run_ref = std::max(pc.speed, pc.run_ref - 0.02f * dt * pc.run_ref);  // slow decay (~2%/s)
                pc.prev[0] = pc.pos[0]; pc.prev[1] = pc.pos[2]; pc.prev_t = gt;
            }
        }

        // 2. Enemy footsteps (all 25 active creature slots, stride-accumulated, distance & rate-capped).
        const uint32_t count = std::min<uint32_t>(r.u32(kCreatureCount), 25u);
        struct IdleCandidate { uint32_t cr; uint32_t kind; float pos[3]; };
        IdleCandidate idle_cands[25];
        unsigned idle_n = 0;

        const bool has_host_deaths = by_key.count("ENEMY_DEATH/GRUNT") > 0;
        const bool has_host_hits = by_key.count("ENEMY_HIT/GRUNT") > 0;
        const bool has_weapon_impacts = by_key.count("WEAPON_IMPACT/AXE") > 0;
        auto fire_weapon_impact = [&](const float at[3], bool lethal) {
            if (!has_weapon_impacts) return;
            const float min_gap = lethal ? 0.032f : 0.042f;
            if (gt >= world_tap.last_hit_any_t && gt - world_tap.last_hit_any_t < min_gap) return;
            const char *wcue = nearest_player_weapon(at);
            SoundEvent wev;
            wev.bank = "WEAPON_IMPACT"; wev.name = wcue; wev.game_time = gt; wev.has_pos = true;
            wev.pos[0] = at[0]; wev.pos[1] = at[1]; wev.pos[2] = at[2];
            if (fire("WEAPON_IMPACT", wcue, wev)) world_tap.last_hit_any_t = gt;
        };
        CreatureStepState retired[25];
        unsigned retired_n = 0, observed = tap.deaths;
        for (uint32_t i = 0; i < 25u; ++i) {
            auto &cs = world_tap.creatures[i];
            const uint32_t cr = kCreatures + i * kCreatureStride;
            const uint32_t state = i < count ? r.u32(cr + 0x9Cu) : 0;
            const uint32_t node = r.u32(cr + 0x04u);
            const float health = r.f32(cr + 0x1E4u);
            const uint32_t kind = r.u32(cr);
            const float pos[3] = {r.f32(cr + 0x2Cu), r.f32(cr + 0x30u), r.f32(cr + 0x34u)};
            const bool pos_ok = std::isfinite(pos[0]) && std::isfinite(pos[1]) && std::isfinite(pos[2]);

            const bool same = node == cs.node && kind == cs.kind;
            if (cs.valid && (state == 0 || !node || !same)) retired[retired_n++] = cs;
            if (has_host_deaths && state != 0 && (!cs.death_fired || !same) &&
                (state == 10 || (cs.valid && same && node && health <= 0.f))) {
                if (pos_ok) fire_weapon_impact(pos, true);
                fire_death(kind, pos, gt);
                ++observed;
                cs.death_fired = true;
                cs.node = node;
                cs.kind = kind;
                cs.valid = false;
                continue;
            }
            if (state == 0 || state == 10 || node == 0 || !(health > 0.f)) {
                if (state == 0 || (state != 10 && node == 0)) cs.death_fired = false;
                cs.valid = false;
                continue;
            }
            if (!pos_ok) { cs.valid = false; continue; }

            const float *L; float Y;
            listener_for(pos, L, Y);
            const float ldx = pos[0] - L[0], ldz = pos[2] - L[2];
            const float dist2 = ldx * ldx + ldz * ldz;
            if (dist2 <= 32.f * 32.f && idle_n < 25u) {
                idle_cands[idle_n++] = {cr, kind, {pos[0], pos[1], pos[2]}};
            }

            if (!cs.valid || !same) {
                cs.node = node; cs.kind = kind; cs.health = health;
                cs.x = pos[0]; cs.y = pos[1]; cs.z = pos[2]; cs.accum = 0.f;
                cs.valid = true; cs.death_fired = false;
                continue;
            }
            // Guaranteed per-weapon big impact thud + dry enemy pain cry on any non-lethal enemy HP drop.
            if ((has_host_hits || has_weapon_impacts) && health < cs.health - 0.5f && health > 0.f && kind < 30u) {
                fire_weapon_impact(pos, false);
                if (has_host_hits) {
                    if (const char *hcue = enemy_death_cue(kind)) {
                        const bool kind_ok = (gt < world_tap.last_hit_kind_t[kind] || gt - world_tap.last_hit_kind_t[kind] >= 0.055f);
                        if (kind_ok) {
                            SoundEvent hev;
                            hev.bank = "ENEMY_HIT"; hev.name = hcue; hev.game_time = gt; hev.has_pos = true;
                            hev.pos[0] = pos[0]; hev.pos[1] = pos[1]; hev.pos[2] = pos[2];
                            if (fire("ENEMY_HIT", hcue, hev)) world_tap.last_hit_kind_t[kind] = gt;
                        }
                    }
                }
            }
            cs.kind = kind;
            cs.health = health;
            const float dx = pos[0] - cs.x, dz = pos[2] - cs.z;
            cs.x = pos[0]; cs.y = pos[1]; cs.z = pos[2];
            const float ds = std::hypot(dx, dz);
            if (ds <= 0.002f || ds > 6.f) continue;  // idle or teleported
            cs.accum += ds;
            const EnemyLoco loco = enemy_loco(kind);
            if (cs.accum >= loco.stride) {
                cs.accum = std::fmod(cs.accum, loco.stride);
                // Rate cap: near enemies (12 u) may step every 85 ms, the rest share one step per 160 ms, so a horde
                // stays a texture under the fight instead of a drum roll.
                const float gap = dist2 <= 12.f * 12.f ? 0.085f : 0.16f;
                if (dist2 <= 34.f * 34.f && (gt < world_tap.last_enemy_step_t || gt - world_tap.last_enemy_step_t >= gap)) {
                    std::string cue_name;
                    if (loco.step_prefix) {
                        cue_name = std::string(loco.step_prefix) + mat_suffix(resolve_mat_at(pos));
                    } else if (loco.flat_cue) {
                        cue_name = loco.flat_cue;
                    }
                    if (!cue_name.empty()) {
                        SoundEvent ev;
                        ev.bank = "STEP";
                        ev.name = cue_name;
                        ev.game_time = gt;
                        ev.has_pos = true;
                        std::copy(pos, pos + 3, ev.pos);
                        ev.pos_addr = 0;  // a footfall stays where the foot landed
                        if (fire("STEP", cue_name, ev)) {
                            world_tap.last_enemy_step_t = gt;
                            ++st.footstep_cues;
                        }
                    }
                }
            }
        }

        // EnemyDelete clears HP even on a despawn. Only recover missing kills backed by
        // player credit, after counting all visible deaths regardless of slot order. The game stores the health first and
        // credits the kill at the end of the same hit: a poll in between has voiced the death already, so its credit,
        // which arrives with the next poll, is not another kill.
        const unsigned late = std::min(credited, world_tap.uncredited);
        credited -= late;
        world_tap.uncredited = observed > credited ? observed - credited : 0u;
        if (has_host_deaths && credited <= 25u) {
            for (unsigned i = 0; i + observed < credited; ++i) {
                if (i < retired_n) {
                    const auto &c = retired[i];
                    const float at[] = {c.x, c.y, c.z};
                    fire_weapon_impact(at, true);
                    fire_death(c.kind, at, gt);
                } else {
                    fire_death(4, nullptr, gt);  // spawned and killed entirely between polls
                }
            }
        }

        // 3. Enemy random/ambient vocalizations (one nearby living enemy every 2.8..5.8 s).
        if (idle_n > 0) {
            if (world_tap.next_idle_voice_t < 0.f || gt < world_tap.next_idle_voice_t - 10.f) {
                world_tap.next_idle_voice_t = gt + 2.2f + rand01() * 2.5f;
            } else if (gt >= world_tap.next_idle_voice_t) {
                const auto &c = idle_cands[unsigned(rand01() * float(idle_n)) % idle_n];
                const EnemyLoco loco = enemy_loco(c.kind);
                if (loco.idle_cue) {
                    SoundEvent ev;
                    ev.bank = "IDLE";
                    ev.name = loco.idle_cue;
                    ev.game_time = gt;
                    ev.has_pos = true;
                    std::copy(c.pos, c.pos + 3, ev.pos);
                    ev.pos_addr = c.cr + 0x2Cu;
                    if (fire("IDLE", loco.idle_cue, ev)) ++st.idle_voice_cues;
                }
                world_tap.next_idle_voice_t = gt + 2.8f + rand01() * 3.0f;
            }
        }
    }

    // Returns true when `e` is a non-boss enemy arcade death cue that is already handled by our guaranteed per-kind
    // host DEATH/* cues in update_world_taps(). The map's replace rule still mutes the low-fi arcade sample.
    bool host_enemy_death(const SoundEvent &e) const {
        if (!by_key.count("ENEMY_DEATH/GRUNT")) return false;
        const std::string ub = upper(e.bank);
        if (ub == "WAR" || ub == "VAL" || ub == "WIZ" || ub == "ARC" ||
            ub == "DWF" || ub == "KNI" || ub == "SOR" || ub == "JES") return false;
        std::string un = upper(e.name);
        if (un.rfind("S_", 0) == 0) un.erase(0, 2);
        const bool is_boss_bank = (ub == "DRAGON" || ub == "CHIMERA" || ub == "GENIE" || ub == "SPIDER" ||
                                   ub == "PBOSS" || ub == "YETI" || ub == "WRAITH" || ub == "LICH" ||
                                   ub == "SKORNE1" || ub == "SKORNE2" || ub == "GARM");
        if (is_boss_bank && !(ub == "LICH" && un.rfind("MAG", 0) == 0) &&
            !(ub == "GARM" && un.rfind("BGRUNT", 0) == 0)) return false;
        // Golem kill: GOL<A-K>KILLCLOSE / FAR
        if (un.size() >= 10 && un.rfind("GOL", 0) == 0 && un.find("KILL", 4) == 4) return true;
        // Monster death: <STEM>[digit]DIE<C|F>...
        const size_t pos = un.find("DIE");
        if (pos != std::string::npos && pos >= 2 && pos + 3 < un.size() &&
            (un[pos + 3] == 'C' || un[pos + 3] == 'F')) return true;
        return false;
    }

    // Returns true when `e` is a non-boss enemy arcade hurt cue already handled by guaranteed per-kind host
    // ENEMY_HIT/* cues in update_world_taps(). The map's replace rule still mutes the low-fi arcade sample.
    bool host_enemy_hit(const SoundEvent &e) const {
        if (!by_key.count("ENEMY_HIT/GRUNT")) return false;
        const std::string ub = upper(e.bank);
        if (ub == "WAR" || ub == "VAL" || ub == "WIZ" || ub == "ARC" ||
            ub == "DWF" || ub == "KNI" || ub == "SOR" || ub == "JES") return false;
        std::string un = upper(e.name);
        if (un.rfind("S_", 0) == 0) un.erase(0, 2);
        const bool is_boss_bank = (ub == "DRAGON" || ub == "CHIMERA" || ub == "GENIE" || ub == "SPIDER" ||
                                   ub == "PBOSS" || ub == "YETI" || ub == "WRAITH" || ub == "LICH" ||
                                   ub == "SKORNE1" || ub == "SKORNE2" || ub == "GARM");
        if (is_boss_bank && !(ub == "LICH" && un.rfind("MAG", 0) == 0) &&
            !(ub == "GARM" && un.rfind("BGRUNT", 0) == 0)) return false;
        // Monster hurt: <STEM>[digit]HIT[digit]<C|F>...
        const size_t pos = un.find("HIT");
        if (pos != std::string::npos && pos >= 2 && pos + 3 < un.size()) {
            size_t next = pos + 3;
            if (un[next] >= '0' && un[next] <= '9') ++next;
            if (next < un.size() && (un[next] == 'C' || un[next] == 'F')) return true;
        }
        return false;
    }

    // A player footstep from the game (S_STEPROCK1/2 in play; S_STEPSTAIR/WOOD/MET/WATER/SNOW are rarer). Plays the
    // material-aware host cue for the hero class at the nearest player, with left/right alternation (the step lands a
    // little to the side of the heading), walk vs run level and a per-player rate cap. Returns true when the step was
    // handled here, so event() does not also start the map's arcade-step rules (their replace still mutes the arcade
    // sample); false when this is no player step or the map has no host step cues (then the arcade-step rules play).
    bool player_step(const SoundEvent &e) {
        const std::string un = upper(e.name);
        if (un.rfind("S_STEP", 0) != 0) return false;
        bool named = true;
        FloorMat mat = FloorMat::Stone;
        if (un.rfind("S_STEPWOOD", 0) == 0) mat = FloorMat::Wood;
        else if (un.rfind("S_STEPMET", 0) == 0) mat = FloorMat::Metal;
        else if (un.rfind("S_STEPWATER", 0) == 0) mat = FloorMat::Water;
        else if (un.rfind("S_STEPSNOW", 0) == 0) mat = FloorMat::Snow;
        else if (un.rfind("S_STEPROCK", 0) == 0 || un.rfind("S_STEPSTAIR", 0) == 0) named = false;
        else return false;
        if (!by_key.count("STEP/PLR_LIGHT_STONE")) return false;  // map without host step cues: arcade-step rules play

        int best = -1;
        float best_d2 = 1e9f;
        for (int p = 0; p < 4; ++p) {
            if (!world_tap.players[p].active) continue;
            if (!e.has_pos) { best = p; break; }
            const float dx = e.pos[0] - world_tap.players[p].pos[0], dz = e.pos[2] - world_tap.players[p].pos[2];
            const float d2 = dx * dx + dz * dz;
            if (d2 < best_d2) { best_d2 = d2; best = p; }
        }
        SoundEvent ev = e;
        float level = 1.f;
        int32_t ch = 0;
        if (best >= 0) {
            auto &pc = world_tap.players[best];
            if (e.game_time >= pc.last_step_t && e.game_time - pc.last_step_t < 0.12f) return true;  // double trigger
            pc.last_step_t = e.game_time;
            ch = pc.char_id;
            const float at[3] = {pc.pos[0], pc.pos[1], pc.pos[2]};
            if (!named) mat = resolve_mat_at(e.has_pos ? e.pos : at);
            // Walk vs run: ground speed against the hero's recent top speed. Full level at a run, about -2.4 dB at a
            // slow walk, -3.1 dB for a step on the spot (turning, attacking).
            const float ref = std::max(pc.run_ref, 1e-3f);
            const float f = std::clamp(pc.speed / ref, 0.f, 1.f);
            level = 0.7f + 0.3f * f * f * (3.f - 2.f * f);
            // Left/right: the foot lands 0.35 units to the side of the heading, alternating.
            pc.foot = !pc.foot;
            const float side = pc.foot ? 0.35f : -0.35f;
            if (!ev.has_pos) { std::copy(at, at + 3, ev.pos); ev.has_pos = true; }
            ev.pos[0] += -pc.dir[1] * side;
            ev.pos[2] += pc.dir[0] * side;
        } else if (!named) {
            mat = level_default_mat(world_tap.level, world_tap.realm);
        }
        ev.pos_addr = 0;  // stays where the foot landed
        // The arcade plays every hero step at half volume (127); the host step sets its own level in the map
        // (tools/audio/footsteps/pools.py), so only walk/run scales it. Measured: tools/audio/mix_audit.py.
        ev.has_cue = true;
        ev.volume = std::max<int32_t>(1, int32_t(255.f * level + 0.5f));
        const std::string cue = std::string(player_gear_prefix(ch)) + mat_suffix(mat);
        if (!fire("STEP", cue, ev)) return false;
        ++st.footstep_cues;
        return true;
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
    // A looping bed clip (ambience beds, world emitter loops): decoded up to max_s seconds, normalised and loop-crossfaded
    // (make_bed). A file several beds share (palettes reused across levels) is decoded and stored once.
    auto load_bed_file = [&](const std::string &file_tok, float max_s, Bed &b) {
        const std::string file = utf8_string(base / utf8_path(file_tok));
        const std::string bed_key = "bed|" + file + "|" + std::to_string(max_s);
        if (auto it = clip_by_key.find(bed_key); it != clip_by_key.end()) { b.clips.push_back(it->second); return; }
        DecodedAudio a;
        std::string why;
        if (!decode_audio_file(file, a, why, kRate, 2, uint64_t(max_s * kRate))) {
            if (warnings) warnings->push_back(why);
            return;
        }
        BedClip c;
        if (!make_bed(a.pcm, c.pcm)) {
            if (warnings) warnings->push_back("ambience too short or silent: " + file);
            return;
        }
        bed_clips.push_back(std::move(c));
        b.clips.push_back(int(bed_clips.size()) - 1);
        clip_by_key[bed_key] = b.clips.back();
    };
    auto number = [](const std::string &t, float &v) { char *e = nullptr; v = std::strtof(t.c_str(), &e); return e && !*e && std::isfinite(v); };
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
            float master_db = 0.f;
            if (!number(tok[1], master_db)) return fail("master_gain_db takes one finite number");  // inf/nan would poison the whole mix
            master = std::pow(10.f, std::clamp(master_db, -120.f, 60.f) / 20.f);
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
        if (tok[0] == "emitter") {  // emitter SCOPE KIND GAIN_DB REF FAR [voices=N] [mod=M] [pitch=P] [width=W] [max=S] FILE [FILE ...]
            const char *usage = "expected emitter SCOPE KIND GAIN_DB REF FAR [voices=N] [mod=none|speed|gust|exposure] [pitch=P] [width=W] [max=S] FILE [FILE...]";
            if (tok.size() < 7) return fail(usage);
            int scope = 0;
            if (!parse_scope(tok[1], scope)) return fail("bad SCOPE (REALM 0..255, L<level id> or default)");
            const unsigned kind = world_sound::kind_from_string(tok[2]);
            if (!kind) return fail("unknown emitter KIND " + tok[2] + " (world_sound_hints.h kind_name)");
            float db, ref, far_d;
            if (!number(tok[3], db) || !number(tok[4], ref) || !number(tok[5], far_d)) return fail(usage);
            if (ref < .1f || far_d <= ref || far_d > 400) return fail("emitter needs 0.1 <= REF < FAR <= 400");
            unsigned voices = 2, mod = kModNone;
            float pitch = 0, width = 1, max_s = 30;
            Bed b;
            b.realm = kEmitScope | (lineno & 0xFFFF);
            std::vector<std::string> files;
            for (size_t i = 6; i < tok.size(); ++i) {
                const std::string &t = tok[i];
                float f = 0;
                if (t.rfind("voices=", 0) == 0) { if (!number(t.substr(7), f) || f < 1 || f > 8) return fail("voices= must be 1..8"); voices = unsigned(f); }
                else if (t.rfind("mod=", 0) == 0) {
                    const std::string m = t.substr(4);
                    mod = m == "speed" ? kModSpeed : m == "gust" ? kModGust : m == "exposure" ? kModExposure : m == "none" ? kModNone : 99u;
                    if (mod == 99u) return fail("mod= must be none, speed, gust or exposure");
                }
                else if (t.rfind("pitch=", 0) == 0) { if (!number(t.substr(6), pitch) || pitch < 0 || pitch > .3f) return fail("pitch= must be 0..0.3"); }
                else if (t.rfind("width=", 0) == 0) { if (!number(t.substr(6), width) || width < 0 || width > 1) return fail("width= must be 0..1"); }
                else if (t.rfind("max=", 0) == 0) { if (!number(t.substr(4), max_s) || max_s < 5 || max_s > 120) return fail("max= for emitter must be 5..120"); }
                else files.push_back(t);
            }
            if (files.empty()) return fail("emitter has no files");
            for (const auto &f : files) load_bed_file(f, max_s, b);
            if (b.clips.empty()) {
                if (warnings) warnings->push_back("emitter " + tok[1] + " " + tok[2] + ": no playable file, emitter dropped");
                continue;
            }
            beds.push_back(std::move(b));
            char name[160];
            std::snprintf(name, sizeof name, "EMIT/S%d_K%u_R%g_F%g_V%u_M%u_P%g_W%g_N%d", scope, kind, double(ref), double(far_d), voices, mod,
                          double(pitch), double(width), lineno & 0xFFFF);
            Rule r;
            r.key = upper(name);
            r.bank = "EMIT";
            r.name = r.key.substr(5);
            r.spatial = false;
            r.gain = std::pow(10.f, db / 20.f);
            by_key[r.key].push_back(int(rules.size()));
            rules.push_back(std::move(r));
            continue;
        }
        if (tok[0] == "emitbox") {  // emitbox SCOPE KIND X0 Y0 Z0 X1 Y1 Z1: a fixed source box for emitters of KIND in SCOPE
            int scope = 0;
            if (tok.size() != 9 || !parse_scope(tok[1], scope)) return fail("expected emitbox SCOPE KIND X0 Y0 Z0 X1 Y1 Z1");
            const unsigned kind = world_sound::kind_from_string(tok[2]);
            if (!kind) return fail("unknown emitbox KIND " + tok[2]);
            float c[6];
            for (int i = 0; i < 6; ++i) if (!number(tok[size_t(3 + i)], c[i]) || std::fabs(c[i]) > 1e5f) return fail("bad coordinate " + tok[size_t(3 + i)]);
            char name[200];
            std::snprintf(name, sizeof name, "EMITBOX/S%d_K%u_%g_%g_%g_%g_%g_%g_N%d", scope, kind, double(c[0]), double(c[1]), double(c[2]),
                          double(c[3]), double(c[4]), double(c[5]), lineno & 0xFFFF);
            Rule r;
            r.key = upper(name);
            r.bank = "EMITBOX";
            r.name = r.key.substr(8);
            r.spatial = false;
            by_key[r.key].push_back(int(rules.size()));
            rules.push_back(std::move(r));
            continue;
        }
        if (tok[0] == "emitshot") {  // emitshot SCOPE KIND GAIN_DB MIN_S MAX_S FAR [where=inside|top|edge] [pitch=P] [max=S] FILE [FILE ...]
            const char *usage = "expected emitshot SCOPE KIND GAIN_DB MIN_S MAX_S FAR [where=inside|top|edge] [pitch=P] [max=S] FILE [FILE...]";
            if (tok.size() < 8) return fail(usage);
            int scope = 0;
            if (!parse_scope(tok[1], scope)) return fail("bad SCOPE (REALM 0..255, L<level id> or default)");
            const unsigned kind = world_sound::kind_from_string(tok[2]);
            if (!kind) return fail("unknown emitshot KIND " + tok[2]);
            float db, mn, mx, far_d;
            if (!number(tok[3], db) || !number(tok[4], mn) || !number(tok[5], mx) || !number(tok[6], far_d)) return fail(usage);
            if (mn < .2f || mx < mn || far_d <= 0 || far_d > 400) return fail("emitshot needs 0.2 <= MIN <= MAX and 0 < FAR <= 400");
            unsigned where = 0;
            std::vector<std::string> rt = {"", "layer", tok[3], "0.06"};
            bool has_max = false;
            for (size_t i = 7; i < tok.size(); ++i) {
                if (tok[i].rfind("where=", 0) == 0) {
                    const std::string w = tok[i].substr(6);
                    where = w == "inside" ? 0u : w == "top" ? 1u : w == "edge" ? 2u : 99u;
                    if (where == 99u) return fail("where= must be inside, top or edge");
                    continue;
                }
                if (tok[i].rfind("pitch=", 0) == 0) { rt[3] = tok[i].substr(6); continue; }
                has_max |= tok[i].rfind("max=", 0) == 0;
                rt.push_back(tok[i]);
            }
            if (!has_max) rt.insert(rt.begin() + 4, "max=8");
            char name[160];
            std::snprintf(name, sizeof name, "EMITSHOT/S%d_K%u_%g_%g_F%g_W%u_N%d", scope, kind, double(mn), double(mx), double(far_d), where, lineno & 0xFFFF);
            rt[0] = name;
            tok.swap(rt);  // parsed below as an ordinary spatial layer rule
        } else if (tok[0] == "ambspot") {  // ambspot SCOPE GAIN_DB MIN_S MAX_S NEAR FAR [pitch=P] [max=S] FILE [FILE ...]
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
                load_bed_file(tok[i], max_s, b);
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
// The sound design load is background work. It starts at the first sound poll, the moment the castle is restored, the
// presenter builds the scene renderer (FXC/PSO threads) and the simulation starts: decoding the 858 MB of clips on every
// hardware thread at normal priority (6028 clips in 1430 ms on 32 threads, 2026-12-17) preempted the simulation and
// presenter threads there. A quarter of the threads (2..8), below normal priority and EcoQoS (the efficiency cores of
// a hybrid CPU) leave the start alone; the map arrives a few seconds later, and until then the arcade's own sounds play
// as they always did while it loads (the map's DCS filter only arms in play).
void lower_this_thread() {
#ifdef _WIN32
    SetThreadPriority(GetCurrentThread(), -1 /*THREAD_PRIORITY_BELOW_NORMAL*/);
    struct { unsigned long version, control_mask, state_mask; } throttling{1u, 0x1u, 0x1u};  // EXECUTION_SPEED on (EcoQoS)
    SetThreadInformation(GetCurrentThread(), 3 /*ThreadPowerThrottling*/, &throttling, sizeof throttling);
#elif defined(__linux__)
    setpriority(PRIO_PROCESS, id_t(syscall(SYS_gettid)), 10);  // per thread on Linux; threads made by it inherit it
#endif
}
// The exit waits for a lowered thread: at its low priority on a busy PC it did not even reach its next cancel check within
// the 10 s the exit allows (2026-12-19), and the process had to be ended by force.
void raise_thread(std::thread &t) {
#ifdef _WIN32
    void *const handle = reinterpret_cast<void *>(t.native_handle());
    SetThreadPriority(handle, 0 /*THREAD_PRIORITY_NORMAL*/);
    struct { unsigned long version, control_mask, state_mask; } throttling{1u, 0x1u, 0x0u};
    SetThreadInformation(handle, 3 /*ThreadPowerThrottling*/, &throttling, sizeof throttling);
#else
    (void)t;   // a raised nice value needs a privilege to lower again
#endif
}
unsigned decode_threads(size_t jobs) {
    const unsigned hw = std::max(1u, std::thread::hardware_concurrency());
    return std::max(1u, std::min<unsigned>(std::clamp(hw / 4u, 2u, 8u), unsigned(jobs)));
}
// Set by sound_engine_shutdown: a load still decoding when the game closes stops at the next clip instead of holding
// the exit until the whole map is decoded (the exit joins the loader).
std::atomic<bool> g_load_cancel{false};
bool decode_vorbis_jobs(std::vector<VorbisJob> &jobs, std::string &why) {
    std::sort(jobs.begin(), jobs.end(), [](const VorbisJob &a, const VorbisJob &b) { return a.ogg.size() > b.ogg.size(); });
    std::atomic<size_t> next{0};
    std::atomic<bool> failed{false};
    std::mutex m;
    auto work = [&] {
        for (size_t i; !failed.load(std::memory_order_relaxed) && (i = next.fetch_add(1)) < jobs.size();) {
            if (g_load_cancel.load(std::memory_order_relaxed)) { std::lock_guard<std::mutex> l(m); if (!failed.exchange(true)) why = "load cancelled (the game is closing)"; break; }
            std::string w;
            bool ok = false;
            try { ok = decode_vorbis(jobs[i], w); } catch (const std::exception &e) { w = std::string("cannot decode a clip: ") + e.what(); }
            if (!ok) { std::lock_guard<std::mutex> l(m); if (!failed.exchange(true)) why = w; }
        }
    };
    const unsigned n = decode_threads(jobs.size());
    std::vector<std::thread> pool;
    // Without a further thread (none left on this PC) the ones there are do the work.
    try { for (unsigned i = 1; i < n; ++i) pool.emplace_back([&] { lower_this_thread(); work(); }); } catch (const std::exception &) {}
    work();
    for (auto &t : pool) { if (g_load_cancel.load(std::memory_order_relaxed)) raise_thread(t); t.join(); }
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
    uint64_t size = 0;                       // file size: a claimed payload larger than what is left fails before it is allocated
    uint64_t pcm_budget = uint64_t(1) << 31; // decoded samples a version 2/3 pack may claim in total (the claim is allocated before its payload is read)
    uint64_t left() { const std::streamoff at = in.tellg(); return at < 0 || uint64_t(at) > size ? 0 : size - uint64_t(at); }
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
        if (version == 1 && uint64_t(n) * 2 > left()) { ok = false; return; }
        if (version != 1) { if (n > pcm_budget) { ok = false; return; } pcm_budget -= n; }
        v.resize(n);
        if (version == 1) {
            if (!in.read(reinterpret_cast<char *>(v.data()), std::streamsize(size_t(n) * 2))) ok = false;
            return;
        }
        const uint32_t bytes = get<uint32_t>();
        if (!ok || bytes > (1u << 28) || bytes > left() || channels == 0 || n % channels) { ok = false; return; }
        if (g_load_cancel.load(std::memory_order_relaxed)) { ok = false; return; }   // the game is closing: not the rest of the file first
        VorbisJob j{&v, channels, std::string(bytes, char(0)), version == 3};
        if (!in.read(j.ogg.data(), bytes)) { ok = false; return; }
        jobs->push_back(std::move(j));
    }
    // Version 2 bed clip: kept as its Ogg stream. Checked here (opens, stereo at kRate, long enough) so a bad stream
    // fails the load instead of playing silence.
    void bed(BedClip &c) {
        const uint32_t n = get<uint32_t>(), bytes = get<uint32_t>();
        if (!ok || n < 4 || n % 2 || n > (1u << 28) || bytes > (1u << 28) || bytes > left()) { ok = false; return; }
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
    in.seekg(0, std::ios::end);
    const std::streamoff file_size = in.tellg();
    in.clear();
    in.seekg(8 + 4 + 4 + 4);  // back to just after magic, version, rate and master gain
    if (file_size < 0 || !in) { error = "corrupt sound pack: " + path; return false; }
    r.size = uint64_t(file_size);
    const uint32_t nrules = r.get<uint32_t>();
    if (!r.ok || !std::isfinite(master) || master < 0.f || nrules > 100000) { error = "corrupt sound pack: " + path; return false; }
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
        // load_map's own limits: gain finite >= 0, PITCH_VAR 0..0.5, chance 0..1, delay 0..2 s (also rejects NaN).
        if (!(x.gain >= 0.f && std::isfinite(x.gain) && x.pitch_var >= 0.f && x.pitch_var <= .5f && x.chance >= 0.f && x.chance <= 1.f &&
              x.delay >= 0.f && x.delay <= 2.f)) { r.ok = false; break; }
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
    for (auto &b : beds) {
        if (!r.ok) break;
        b.realm = r.get<int32_t>();
        b.gain = r.get<float>();
        if (!(b.gain >= 0.f && std::isfinite(b.gain))) { r.ok = false; break; }
        b.clips = r.ids(SIZE_MAX);
    }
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
    if (!r.ok && g_load_cancel.load(std::memory_order_relaxed)) { error = "load cancelled (the game is closing): " + path; return false; }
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
    // A replacement plays only where the arcade sample was muted for it. Outside play (the tally, the hub, attract) the
    // filter is not armed and the board plays its own sample, so the host cue on top would double the sound. `armed` is
    // still the state in which this sound was sent: the log is drained before update().
    if (d.guest_seen && !d.armed && it != d.by_key.end() &&
        std::any_of(it->second.begin(), it->second.end(), [&](int ri) { return d.rules[size_t(ri)].replace; })) {
        ++d.st.matched;
        return;
    }
    // A player footstep plays the material-aware host cue (STEP/PLR_*) instead of the map's arcade-step rules; those
    // rules still mute the arcade sample (replace) and play only when the map has no host step cues.
    // Likewise, non-boss enemy deaths play guaranteed per-kind host cues (DEATH/*) from update_world_taps().
    // Barrel cues wait for the item scan (hold_barrel_cue), which plays the host break cue or releases them.
    const bool host_handled = d.player_step(e) || d.host_enemy_death(e) || d.host_enemy_hit(e) ||
                              (it != d.by_key.end() && d.hold_barrel_cue(e));
    if (it != d.by_key.end()) {
        ++d.st.matched;
        if (!host_handled)
            for (int ri : it->second) d.start(ri, e);
    }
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
    if (known) {
        const std::string ub = upper(bank);
        if (ub == "GORE") ++d.st.gore_cues;
        else if (ub == "STEP") ++d.st.footstep_cues;
        else if (ub == "IDLE") ++d.st.idle_voice_cues;
        else ++d.st.boss_cues;
    }
    return known;
}

bool SoundEngine::trigger_layer(const std::string &bank, const std::string &name, const float pos[3], float game_time,
                                const HostLayer &shape) {
    auto &d = *impl_;
    std::lock_guard<std::mutex> lock(d.m);
    SoundEvent e;
    e.bank = bank;
    e.name = name;
    e.game_time = game_time;
    e.has_pos = pos != nullptr;
    if (pos) std::copy(pos, pos + 3, e.pos);
    HostLayer s = shape;
    if (!(std::isfinite(s.pitch) && s.pitch > 0.f)) s.pitch = 1.f;
    if (!(std::isfinite(s.gain) && s.gain >= 0.f)) s.gain = 1.f;
    if (!(std::isfinite(s.delay) && s.delay >= 0.f)) s.delay = 0.f;
    s.pitch = std::clamp(s.pitch, .5f, 2.f);
    s.gain = std::min(s.gain, 2.f);
    s.delay = std::min(s.delay, .5f);
    // The layer's clip, chance and detune come from its seed; the engine's own random stream is left where it was.
    const uint32_t saved = d.rng;
    d.rng = (shape.seed ^ 0x9E3779B9u) * 2654435761u | 1u;
    d.layer_shape = &s;
    const bool known = d.fire(bank, name, e);
    d.layer_shape = nullptr;
    d.rng = saved;
    if (known) ++d.st.gore_cues;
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
    // Snapshot renderer-published hints outside d.m so the real-time audio thread never waits on nested renderer locks.
    const surface_hints::WaterSet water_snap = surface_hints::read_water();
    const uint32_t ws_ser = world_sound::serial();
    std::unique_ptr<world_sound::Set> ws_snap;
    if (ws_ser != d.wset_serial.load(std::memory_order_relaxed)) {
        ws_snap = std::make_unique<world_sound::Set>();
        world_sound::read(*ws_snap);
    }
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
    // First person (first_person.h): the views shown now, each heard from its hero along the view's own heading.
    const unsigned eyes = fp::active.load(std::memory_order_acquire) & fp::requested.load(std::memory_order_relaxed) & 15u;
    const auto from_eye = [&r](uint32_t k, float *at, float &yaw) {
        const uint32_t pl = 0x8021E3F0u + 0x964u * k;   // player record: +0x34 position, +0xC8 state (1 = in play)
        const float x = r.f32(pl + 0x34), y = r.f32(pl + 0x38), z = r.f32(pl + 0x3C), w = fp::views[k].yaw.load(std::memory_order_relaxed);
        if (r.u32(pl + 0xC8) != 1u || !std::isfinite(x) || !std::isfinite(y) || !std::isfinite(z) || !std::isfinite(w)) return;
        at[0] = x; at[1] = y; at[2] = z; yaw = w;
    };
    // Split screen: every player's view is a listener (header 0x8000E000 "SPL1", +8 player mask, records 0x140 apart).
    d.nlis = 0;
    // A takeover stops split publication before the last header ages out.
    if (r.ok(kSplitHeader, 0x1C) && r.u32(kSplitHeader) == 0x314C5053u &&
        r.u32(sound_tap::kGameState) == 0x400Fu && !r.u32(kMovieCamera) && !r.u32(kBossCamera) &&
        r.u32(0x8021CC18u) - r.u32(kSplitHeader + 0x14) <= 2u) {
        // +0x18: players in play; online, this PC hears from its own players' views only (split_signal.h view_mask)
        const uint32_t mask = r.u32(kSplitHeader + 8) & r.u32(kSplitHeader + 0x18) & gdl::scene_render::split::view_mask();
        for (uint32_t k = 0; k < 4; ++k) {
            if (!(mask & (1u << k))) continue;
            const uint32_t rec = kSplitHeader + 0x40u + kCamStride * k;
            const float x = r.f32(rec + 0xF8), y = r.f32(rec + 0xFC), z = r.f32(rec + 0x100), w = r.f32(rec + 0x80);
            if (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(z) || !std::isfinite(w) || std::fabs(x) > 1e5f ||
                std::fabs(z) > 1e5f) continue;
            float *l = d.lis[d.nlis++];
            l[0] = x; l[1] = y; l[2] = z; l[3] = w;
            if (eyes >> k & 1u) from_eye(k, l, l[3]);
        }
    }
    // First person without split panes: the guest still moves its hidden overhead camera, the player hears from the hero.
    if (!d.nlis && eyes && !(eyes & (eyes - 1u)) && r.u32(sound_tap::kGameState) == 0x400Fu)
        for (uint32_t k = 0; k < 4; ++k)
            if (eyes >> k & 1u) from_eye(k, d.listener, d.yaw);
    // Moving sources follow their entity; a jump means the slot was reused, so the voice keeps its last position.
    for (auto &v : d.voices) {
        if (!v.pos_addr || !r.ok(v.pos_addr, 12)) continue;
        const float p[3] = {r.f32(v.pos_addr), r.f32(v.pos_addr + 4), r.f32(v.pos_addr + 8)};
        if (!std::isfinite(p[0]) || !std::isfinite(p[1]) || !std::isfinite(p[2])) { v.pos_addr = 0; continue; }
        const float j = std::fabs(p[0] - v.src[0]) + std::fabs(p[1] - v.src[1]) + std::fabs(p[2] - v.src[2]);
        if (j > 12.f) { v.pos_addr = 0; continue; }
        std::copy(p, p + 3, v.src);
    }
    // Bank loads may reuse both addresses and DCS indices. Discard the
    // previous mapping and wait for the cue list to be complete.
    if (d.any_replace && r.u32(kGsLoading)) {
        d.layout_signature = 0;
        d.suppress = {};
        d.st.suppressed_indices = 0;
    } else if (d.any_replace) {
        const uint32_t root = r.u32(sound_tap::kSounds);
        const int32_t banks = int32_t(r.u32(root + 4));
        const uint32_t bank_arr = r.u32(root + 0x10), snd_arr = r.u32(root + 0x14);
        const bool valid = banks > 0 && banks < 256 && r.ok(bank_arr, size_t(banks) * 0x2C) && r.ok(snd_arr, 0x1C);
        uint64_t sig = 1469598103934665603ull ^ root ^ (uint64_t(uint32_t(banks)) << 32);
        sig = (sig ^ bank_arr) * 1099511628211ull;
        sig = (sig ^ snd_arr) * 1099511628211ull;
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
    // Arm only in play, with no bank load, the board ready and not in monitor (download) mode. State 0x400B is the level's
    // first moment, before 0x400F: its lifts already run and start their sounds.
    const uint32_t state = r.u32(sound_tap::kGameState);
    d.guest_seen = true;
    d.armed = d.any_replace && (state == 0x400Fu || state == 0x400Bu) && r.u32(kGsLoading) == 0 &&
              int32_t(r.u32(kGsDcsStatus)) >= 0 && r.u32(kDcsState) != 4;
    d.st.armed = d.armed;
    d.boss_tap(r);
    d.update_world_taps(r, in_play, realm, level_id, &water_snap);
    // World emitters: commit the snapshot taken outside d.m.
    if (ws_snap && (!d.emit_rules.empty() || !d.emit_shots.empty())) {
        d.wset = std::move(ws_snap);
        d.wset_serial.store(ws_ser, std::memory_order_relaxed);
    }
}

void SoundEngine::mix(float *stereo, size_t frames, double rate) {
    auto &d = *impl_;
    std::lock_guard<std::mutex> lock(d.m);
    if (rate > 1000 && rate != d.mix_rate) {
        for (auto &v : d.voices) v.step *= d.mix_rate / rate;
        d.mix_rate = rate;
    }
    if (d.bus_lim_rate != d.mix_rate) {
        d.bus_lim_rate = d.mix_rate;
        d.bus_comp.configure(d.mix_rate);
        d.bus_limiter.configure(2u, d.mix_rate, 0.89125f, 1.5, 100.0);
    }
    const bool beds_audible = std::any_of(d.beds.begin(), d.beds.end(), [](const Bed &b) { return b.level > 0.f; });
    if (!d.voices.empty() || !d.evoices.empty()) d.verb_tail = size_t(4.0 * d.mix_rate);  // let the reverb ring out after the last voice
    const bool has_signal = !d.voices.empty() || !d.evoices.empty() || beds_audible || d.ambience_realm >= 0 || d.air_level > 1e-5f || d.verb_tail > 0;
    if (has_signal) d.limiter_tail = size_t(d.bus_limiter.latency_frames()) + 16;
    if ((!has_signal && !d.limiter_tail) || !frames) return;
    d.verb_tail -= std::min(d.verb_tail, frames);
    if (!has_signal) d.limiter_tail -= std::min(d.limiter_tail, frames);
    d.bus.assign(frames * 2, 0.f);
    d.amb_bus.assign(frames * 2, 0.f);
    const float block_dt = float(double(frames) / d.mix_rate);
    const float target_gust = gdl::scene_render::scene_wind_gust_live().load(std::memory_order_relaxed);
    d.gust_env += (target_gust - d.gust_env) * std::min(1.f, block_dt * 1.4f);
    const float amb = g_ambience_gain.load(std::memory_order_relaxed);
    {
        const int scope = d.active_scope(d.beds, [](const Bed &b) { return b.realm; });
        // Dynamic weather audio layer: plays ONLY when visual weather is live in scene_renderer, in gameplay, and outdoors.
        gdl::scene_render::weather::Kind wx_kind = gdl::scene_render::weather::kDry;
        float wx_intensity = 0.f, wx_lightning = 0.f;
        const int cur_lvl_idx = d.ambience_level >= 0 ? (d.ambience_level & 255) : 0;
        const bool wx_outdoor = d.ambience_realm >= 0 && !gdl::scene_render::weather::is_indoor(d.ambience_realm, cur_lvl_idx);
        const bool wx_live = wx_outdoor && gdl::scene_render::weather::read_live(wx_kind, wx_intensity, wx_lightning);
        const int wx_scope = wx_live ? int(kWeatherScope | int(wx_kind)) : -1;
        const float wx_scale = wx_live ? (0.45f + 0.55f * wx_intensity) : 0.f;
        if (d.wx_thunder_cd > 0.f) d.wx_thunder_cd = std::max(0.f, d.wx_thunder_cd - block_dt);
        if (wx_live && wx_kind == gdl::scene_render::weather::kRain) {
            const bool flash_hi = wx_lightning > 0.35f;
            if (flash_hi && !d.wx_lightning_prev && d.wx_thunder_cd <= 0.f && d.wx_thunder_delay < 0.f) {
                d.wx_thunder_delay = 1.0f + d.rand01() * 0.9f;
                d.wx_thunder_cd = 10.0f;
            }
            d.wx_lightning_prev = flash_hi;
            if (d.wx_thunder_delay >= 0.f) {
                d.wx_thunder_delay -= block_dt;
                if (d.wx_thunder_delay <= 0.f) {
                    d.wx_thunder_delay = -1.f;
                    SoundEvent te{};
                    const float *L = d.surroundings();
                    const float a = d.rand01() * 2.f * kPi, dist = 90.f + d.rand01() * 60.f;
                    te.has_pos = true;
                    te.pos[0] = L[0] + std::cos(a) * dist;
                    te.pos[1] = L[1] + 18.f;
                    te.pos[2] = L[2] + std::sin(a) * dist;
                    te.game_time = float(d.spot_clock);
                    d.fire("WEATHER", "THUNDER", te);
                }
            }
        } else {
            d.wx_thunder_delay = -1.f;
            d.wx_lightning_prev = false;
        }
        const float ramp = float(1.0 / (2.5 * d.mix_rate));  // 2.5 s fade in and out
        const double step = double(kRate) / d.mix_rate;
        // Wind-gust swell on level beds (0 dB base so beds sit cleanly under music & combat); weather beds stay unboosted
        const float bed_presence = 0.90f + 0.20f * d.gust_env;
        const float wx_presence = (0.86f + 0.24f * d.gust_env) * wx_scale;
        for (auto &b : d.beds) {
            const bool is_wx = b.realm >= kWeatherScope;
            const bool on = is_wx ? (wx_scope != -1 && b.realm == wx_scope) : (scope != -1 && b.realm == scope);
            const float target = on ? 1.f : 0.f;
            if (b.clips.empty()) continue;  // a pack bed without clips (nothing to pick; the modulo below would divide by zero)
            if (b.level <= 0.f && target <= 0.f) { b.current = -1; b.stream.reset(); continue; }
            if (b.current < 0) {  // entering: a random clip from a random point
                b.current = b.clips[size_t(d.rand01() * float(b.clips.size())) % b.clips.size()];
                b.pos = double(d.rand01()) * double(d.bed_clips[size_t(b.current)].frames());
                const BedClip &e = d.bed_clips[size_t(b.current)];
                if (e.streamed()) { b.stream = BedStream::create_async(e, size_t(b.pos)); b.pos -= std::floor(b.pos); }
            }
            const BedClip &c = d.bed_clips[size_t(b.current)];
            const size_t n = c.frames();
            b.ph1 += 2 * kPi * b.hz1 * block_dt; b.ph2 += 2 * kPi * b.hz2 * block_dt;
            if (b.ph1 > 2 * kPi) b.ph1 -= 2 * kPi;
            if (b.ph2 > 2 * kPi) b.ph2 -= 2 * kPi;
            const float swell = std::pow(10.f, b.swell_db * (.6f * std::sin(b.ph1) + .4f * std::sin(b.ph2)) / 20.f)
                              * (is_wx ? (on ? wx_presence : 0.70f) : bed_presence);
            const float base_gain = b.gain;
            b.gain = base_gain * swell;  // restored after this block
            struct Restore { Bed &b; float g; ~Restore() { b.gain = g; } } restore{b, base_gain};
            if (b.stream && !b.stream->ready()) {
                // Its decoder is still being built off this thread: silent until then, but time and the fade keep
                // running so a streamed bed stays sample-aligned with what the same bed as PCM would play.
                for (size_t f = 0; f < frames; ++f) {
                    b.level = target > b.level ? std::min(target, b.level + ramp) : std::max(target, b.level - ramp);
                    b.pos += step;
                }
                b.stream->waiting(uint64_t(b.pos));
                continue;
            }
            if (b.stream) {  // streamed: pos is the logical frame since entry and only grows
                for (size_t f = 0; f < frames; ++f) {
                    b.level = target > b.level ? std::min(target, b.level + ramp) : std::max(target, b.level - ramp);
                    const uint64_t i = uint64_t(b.pos);
                    const float t = float(b.pos - double(i)), g = b.gain * b.level * amb * (1.f / 32767.f);
                    const int16_t *x0 = b.stream->frame(i);
                    const float l0 = float(x0[0]), r0 = float(x0[1]);
                    const int16_t *x1 = b.stream->frame(i + 1);
                    d.amb_bus[2 * f] += g * (l0 * (1 - t) + float(x1[0]) * t);
                    d.amb_bus[2 * f + 1] += g * (r0 * (1 - t) + float(x1[1]) * t);
                    b.pos += step;
                }
                continue;
            }
            for (size_t f = 0; f < frames; ++f) {
                b.level = target > b.level ? std::min(target, b.level + ramp) : std::max(target, b.level - ramp);
                const size_t i = size_t(b.pos), j = (i + 1) % n;
                const float t = float(b.pos - double(i)), g = b.gain * b.level * amb * (1.f / 32767.f);
                d.amb_bus[2 * f] += g * (float(c.pcm[i * 2]) * (1 - t) + float(c.pcm[j * 2]) * t);
                d.amb_bus[2 * f + 1] += g * (float(c.pcm[i * 2 + 1]) * (1 - t) + float(c.pcm[j * 2 + 1]) * t);
                b.pos += step;
                if (b.pos >= double(n)) b.pos -= double(n);
            }
        }
        // Procedural living gothic air & wind gusts synced to the current realm and visual wind
        const float air_target = d.ambience_realm >= 0 ? 1.f : 0.f;
        const float air_step = float(double(frames) / (2.5 * d.mix_rate));
        d.air_level = air_target > d.air_level ? std::min(air_target, d.air_level + air_step) : std::max(air_target, d.air_level - air_step);
        if (d.air_level > 1e-5f && amb > 1e-5f) {
            d.air.render(d.amb_bus.data(), frames, d.mix_rate, d.ambience_realm >= 0 ? d.ambience_realm : 0, d.gust_env, d.air_level * amb);
        }
    }
    if (!d.spots.empty()) d.run_spots(frames);
    const float inv = 1.f / float(frames);
    d.send.assign(frames, 0.f);
    if (!d.emit_rules.empty() || !d.evoices.empty()) d.run_emitters(frames, amb);  // world emitters (positioned loops, one-shots)
    const float vdt = block_dt;
    float combat_energy = 0.f;
    for (auto &v : d.voices) {
        if (v.moving) for (int k = 0; k < 3; ++k) v.src[k] += v.vel[k] * vdt;
        float tl, tr, tlp;
        d.spatialise(v, tl, tr, tlp);
        const bool is_amb = v.rule >= 0 && size_t(v.rule) < d.rules.size() && d.rules[size_t(v.rule)].ambient;
        const bool is_ambspot = is_amb && d.rules[size_t(v.rule)].bank == "AMBSPOT";
        // Subtle +1.6 dB presence lift on gothic ambience spots; weather thunder stays quiet and unboosted
        const float vamb = is_ambspot ? (amb * 1.20f) : (is_amb ? amb : 1.f);
        // The direct spatial gain already includes distance and head shadow.
        // Distant effects should neither flood the room nor duck nearby ambience.
        const float audible = v.spatial && v.has_pos ? std::sqrt(tl * tl + tr * tr) : v.gain;
        if (!is_amb && v.wait < frames) combat_energy += audible * (1.f - float(v.wait) * inv);
        tl *= vamb; tr *= vamb;
        // Subtle 3D Doppler pitch shift for moving fly-by spots (bats, wings, ghosts, sweeping gusts)
        double step_eff = v.step;
        if (v.moving && v.has_pos) {
            const float *L; float Y; d.listener_for(v.src, L, Y); (void)Y;
            const float dx = v.src[0] - L[0], dy = v.src[1] - L[1], dz = v.src[2] - L[2];
            const float dist = std::max(1.f, std::sqrt(dx * dx + dy * dy + dz * dz));
            const float radial = (dx * v.vel[0] + dy * v.vel[1] + dz * v.vel[2]) / dist;  // >0 moving away
            const float doppler = std::clamp(1.f - radial / 220.f, 0.93f, 1.07f);
            step_eff *= double(doppler);
        }
        // Reverb send: positional voices send more as they recede (more room, less direct), 2-D ones a little.
        float send = .35f;
        if (v.spatial && v.has_pos) {
            const float *L; float Y; d.listener_for(v.src, L, Y); (void)Y;
            const float dx = v.src[0] - L[0], dy = v.src[1] - L[1], dz = v.src[2] - L[2];
            send = .5f + .5f * std::min(1.f, std::sqrt(dx * dx + dy * dy + dz * dz) / 30.f);
        }
        send *= audible * vamb;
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
            float rg = 1.f;  // smoothstep release ramp of a stolen voice (no derivative corner / click)
            if (v.fade_total) {
                if (!v.fade_left) { v.pos = double(n); break; }
                const float u = float(v.fade_left--) / float(v.fade_total);
                rg = u * u * (3.f - 2.f * u);
            }
            d.bus[2 * f] += v.lp_state[0] * v.gl * rg;
            d.bus[2 * f + 1] += v.lp_state[1] * v.gr * rg;
            d.send[f] += .5f * (v.lp_state[0] + v.lp_state[1]) * send * rg;
            v.pos += step_eff;
        }
        v.gl = tl; v.gr = tr; v.lp = tlp;
    }
    // Gothic ambience mastering stage: combat-aware breathing (blooms in quiet stretches, gently ducks during action),
    // cinema-wide stereo width + slow L/R drift, warm 95 Hz low-shelf weight, and subtle FDN cathedral reverb glue.
    {
        const float c_norm = std::min(1.f, combat_energy * 0.45f);
        const float c_rate = c_norm > d.combat_env ? 3.0f : 0.42f;
        d.combat_env += (c_norm - d.combat_env) * (1.f - std::exp(-block_dt * c_rate));
        const float breath = 1.05f - 0.35f * d.combat_env;
        d.pan_ph += 2.f * kPi * 0.052f * block_dt;
        if (d.pan_ph > 2.f * kPi) d.pan_ph -= 2.f * kPi;
        const float drift = 0.055f * std::sin(d.pan_ph);
        const float lp_a = std::min(1.f, 1.f - std::exp(-2.f * kPi * 95.f / float(d.mix_rate)));
        const float shelf_boost = 0.20f;  // ~+1.6 dB warm gothic low-end weight
        for (size_t f = 0; f < frames; ++f) {
            float l = d.amb_bus[2 * f], r = d.amb_bus[2 * f + 1];
            // Warm gothic low-shelf
            d.amb_low[0] += lp_a * (l - d.amb_low[0]);
            d.amb_low[1] += lp_a * (r - d.amb_low[1]);
            l += d.amb_low[0] * shelf_boost;
            r += d.amb_low[1] * shelf_boost;
            // Cinema-wide M/S width + subtle slow stereo drift
            const float mid = 0.5f * (l + r), side = 0.5f * (l - r) * 1.24f;
            const float ol = (mid + side) * (1.f - drift) * breath;
            const float or_ = (mid - side) * (1.f + drift) * breath;
            d.bus[2 * f] += ol;
            d.bus[2 * f + 1] += or_;
            d.send[f] += 0.075f * (ol + or_);  // ~15% mono send into the realm's FDN reverb
        }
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
        // Adaptive reverb-send headroom: single voices keep full gothic room tail, while dense 10-64 voice combat
        // smoothly scales the FDN send down so overlapping hits/explosions do not build up into reverberant wash.
        const float send_target = 1.f / std::sqrt(1.f + 0.35f * std::max(0.f, combat_energy - 1.5f));
        const float send_step = (send_target - d.send_gain) * inv;
        for (size_t f = 0; f < frames; ++f) {
            d.send_gain += send_step;
            d.send[f] *= d.send_gain;
        }
        d.send_gain = send_target;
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
    // Master gain, NaN/inf sanitization, smooth soft-knee bus leveler, and look-ahead true-peak brickwall limiter
    // (-1 dBFS) so heavy multi-voice combat never flat-top clips, clicks, or generates limiting static.
    for (size_t f = 0; f < frames; ++f) {
        float l = d.bus[2 * f] * d.master, r = d.bus[2 * f + 1] * d.master;
        if (!std::isfinite(l)) l = 0.f;
        if (!std::isfinite(r)) r = 0.f;
        const float cg = d.bus_comp.gain(l, r);
        d.bus[2 * f] = l * cg;
        d.bus[2 * f + 1] = r * cg;
    }
    d.bus_limiter.process(d.bus.data(), frames);
    for (size_t f = 0; f < frames; ++f) {
        stereo[2 * f] += d.bus[2 * f];
        stereo[2 * f + 1] += d.bus[2 * f + 1];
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
                 "dcs_suppressed %llu dcs_unsynced %llu beds %u ambience_realm %d ambience_level 0x%X boss_cues %llu death_cues %llu emitter_rules %u emitters %u emitter_shots %llu\n",
                 polls, s.rules, s.clips, double(s.clip_bytes) / 1048576.0, (unsigned long long)s.events,
                 (unsigned long long)s.matched, (unsigned long long)s.started, (unsigned long long)s.skipped_retrigger,
                 (unsigned long long)s.skipped_chance, (unsigned long long)s.stolen, s.voices, int(s.armed),
                 s.suppressed_indices, (unsigned long long)dcs_suppression.plays.load(),
                 (unsigned long long)dcs_suppression.suppressed.load(), (unsigned long long)dcs_suppression.unsynced.load(),
                 s.beds, s.ambience_realm, unsigned(s.ambience_level), (unsigned long long)s.boss_cues,
                 (unsigned long long)s.death_cues, s.emitter_rules, s.emitters, (unsigned long long)s.emitter_shots);
    std::fflush(file);
}

void start_load(HostEngine &h, const std::string &path) {
    h.loading = path;
    h.loader = std::thread([path] {
        lower_this_thread();  // background work (decode_vorbis_jobs); its pool threads lower themselves
        auto engine = std::make_shared<SoundEngine>();
        std::string error;
        std::vector<std::string> warnings;
        const auto t0 = std::chrono::steady_clock::now();
        // Nothing may leave this thread as an exception (it would end the game): a pack that claims more memory than
        // there is, or too little memory for the 858 MB of clips, is a map that does not load.
        bool ok = false;
        try { ok = engine->load_map(path, error, &warnings); }
        catch (const std::exception &e) { error = std::string("cannot load ") + path + ": " + e.what(); }
        if (!ok) engine.reset();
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
    static const std::string env_sound_map = []() -> std::string {
        const char *p = std::getenv("GDL_SOUND_MAP");
        return (p && *p) ? std::string(p) : std::string();
    }();
    std::shared_ptr<SoundEngine> e, old_ready, old_active;
    std::thread old_loader;
    bool need_disarm = false;
    {
        std::lock_guard<std::mutex> lock(h.m);
        if (!env_sound_map.empty() && h.wanted != env_sound_map) h.wanted = env_sound_map;  // the environment wins
        if (h.ready) {  // install a finished load
            old_ready = std::move(h.engine);
            h.engine = std::move(h.ready);
            h.loaded = h.loading;
            h.loading.clear();
            std::weak_ptr<SoundEngine> weak = h.engine;
            set_sound_event_sink([weak](const SoundEvent &ev) { if (auto s = weak.lock()) s->event(ev); });
        }
        if (h.loading.empty() && h.wanted != h.loaded) {
            if (h.engine || !h.loaded.empty()) { old_active = std::move(h.engine); h.loaded.clear(); set_sound_event_sink({}); need_disarm = true; }
            if (h.loader.joinable()) old_loader = std::move(h.loader);  // finished: loading is empty
            if (!h.wanted.empty()) start_load(h, h.wanted);
        }
        e = h.engine;
    }
    if (need_disarm) disarm();
    if (old_loader.joinable()) old_loader.join();
    // Hand retired engines to BedWorker so neither the simulation thread nor the real-time SDL audio thread frees ~858 MB PCM banks.
    if (old_ready) BedWorker::get().retire_engine(std::move(old_ready));
    if (old_active) BedWorker::get().retire_engine(std::move(old_active));
    hd_gore_audio_active.store(static_cast<bool>(e), std::memory_order_relaxed);
    if (!e) {
        std::vector<PendingGoreCue> discard;
        drain_gore_cues(discard);
        std::vector<companion_teleport::AudioCue> discard_tp;
        companion_teleport::drain_audio_cues(discard_tp);
        return;
    }
    e->set_start_delay(h.delay.load(std::memory_order_relaxed));
    e->update(ram, size);
    std::vector<PendingGoreCue> gore_cues;
    drain_gore_cues(gore_cues);
    for (const auto &gc : gore_cues) {
        if (!gc.layer) { e->trigger("GORE", gc.name, gc.pos, 0, gc.game_time); continue; }
        const SoundEngine::HostLayer shape{gc.seed, gc.pitch, gc.gain, gc.delay};  // destruction_audio.h
        if (!e->trigger_layer(gc.bank ? gc.bank : "GORE", gc.name, gc.pos, gc.game_time, shape) && gc.fallback)
            e->trigger_layer(gc.fallback_bank ? gc.fallback_bank : "GORE", gc.fallback, gc.pos, gc.game_time, shape);
    }
    std::vector<companion_teleport::AudioCue> tp_cues;
    companion_teleport::drain_audio_cues(tp_cues);
    for (const auto &tc : tp_cues) {
        if (!tc.arrival) {
            const SoundEngine::HostLayer shape{tc.seed, 1.06f, 0.85f, 0.0f};
            e->trigger_layer("COMMON", "S_TUNNEL", tc.pos, tc.game_time, shape);
        } else {
            const SoundEngine::HostLayer shape{tc.seed, 1.08f, 0.65f, 0.0f};
            e->trigger_layer("COMMON", "S_SHIELD2", tc.pos, tc.game_time, shape);
        }
    }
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
    g_ambience_gain.store(std::pow(p, 1.45f), std::memory_order_relaxed);  // cinematic curve: 75% is ~-3.6 dB, 50% ~-8.7 dB
}

void sound_engine_set_start_delay(double seconds) { host().delay.store(seconds, std::memory_order_relaxed); }

// A map still being loaded when the program ends uses function-local statics made after host(): they are destroyed before
// ~HostEngine joins the loader, which then crashed the exit (0xC0000005 when the game was closed within a second of the title).
void sound_engine_shutdown() {
    g_load_cancel.store(true, std::memory_order_relaxed);  // a load still decoding stops at its next clip
    std::thread loader;
    {auto &h = host(); std::lock_guard<std::mutex> lock(h.m); loader = std::move(h.loader);}
    if (loader.joinable()) { raise_thread(loader); loader.join(); }
}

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
