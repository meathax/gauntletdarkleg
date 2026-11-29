// Live scene recorder: GDL_SCENE_RECORD=<file> makes the game write every captured SceneFrame
// (the PC event at 0x80015528, return of MBDrawFrame) to <file> in the format of scene_stream.h.
//
// This file registers itself: a static object whose constructor reads the environment and calls
// gdl_set_pc_event_handler(&SceneLive::pc_event, &live). It must therefore be linked into the
// executable as an object file (not through a static library, which would drop it).
//
// Environment:
//   GDL_SCENE_RECORD=<file>          switch; nothing is registered without it
//   GDL_SCENE_RECORD_RAM=<mode>      when guest RAM is copied (SceneLive::RamSnapshot) and written as a RAM record:
//                                    periodic (default, see below), demand (when a capture refers to data not seen before), tables (when
//                                    the model tables change), every (every capture: the reference for tests; RAM
//                                    records are written for the captures of GDL_SCENE_RECORD_RAM_WINDOW=first:last
//                                    and every 300th, and the guest thread WAITS for the writer inside the window),
//                                    periodic (no snapshot in SceneLive; live RAM every GDL_SCENE_RECORD_RAM_EVERY
//                                    captures, default 300, and on a change of game state or model count), none
//   GDL_SCENE_RECORD_CULLED=1        also record the objects the game culled (for the port-side wide cull)
//   GDL_SCENE_RECORD_GAP_FIELDS=<n>  a capture more than n fields after the previous one counts as a gap (default 6; 0 = off)
//   GDL_SCENE_RECORD_VERIFY=1        every event: compare guest RAM read through the rdram pointer with the
//                                    runtime's gdl_load32 (result in <file>.stats.txt)
//
// PC event handlers are additive (gdl_set_pc_event_handler appends, up to 8), so the recorder can
// run next to GDL_PC_EVENT_STATS=1. The handler receives both configured events: 0x80015528
// (capture) and 0x800FB548 (the swap of the vblank handler: present marker only, see scene_live.h).
//
// Threads: the guest thread captures (SceneLive), copies the frame into a pre-reserved ring slot
// and returns; a writer thread drains the ring to the file. A full ring drops the capture and
// counts it; the guest thread never waits and never allocates after start-up.
#include "scene_live.h"
#include "scene_stream.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <thread>
#include <vector>

extern "C" {
void gdl_set_pc_event_handler(void (*handler)(recomp_context*, uint8_t*, uint32_t, void*), void* user);
uint32_t gdl_load32(recomp_context*, uint8_t*, uint64_t address);
}

namespace {

using namespace gdl::scene;

int64_t now_ns() { return std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count(); }

class SceneRecorder {
public:
    SceneRecorder() {
        const char* path = std::getenv("GDL_SCENE_RECORD");
        if (!path || !*path) return;
        path_ = path;
        file_ = std::fopen(path, "wb");
        if (!file_) { std::fprintf(stderr, "scene record: cannot write %s\n", path); return; }
        std::setvbuf(file_, nullptr, _IOFBF, 4 << 20);
        stream_write_header(file_);
        if (const char* v = std::getenv("GDL_SCENE_RECORD_RAM_EVERY")) ram_every_ = std::atoi(v);
        uint32_t gap_fields = 6;
        if (const char* v = std::getenv("GDL_SCENE_RECORD_GAP_FIELDS")) gap_fields = static_cast<uint32_t>(std::atoi(v));
        verify_ = std::getenv("GDL_SCENE_RECORD_VERIFY") != nullptr;
        live_ = new SceneLive(std::getenv("GDL_SCENE_RECORD_CULLED") != nullptr);
        live_->set_vbl_gap_threshold(gap_fields);
        std::string mode = "periodic";
        if (const char* v = std::getenv("GDL_SCENE_RECORD_RAM")) mode = v;
        if (mode == "none") ram_every_ = -1;
        else if (mode == "periodic") { if (ram_every_ < 0) ram_every_ = 300; }
        else {
            ram_every_ = -1;                 // the legacy copy from live RAM is off; SceneLive supplies the snapshots
            snapshot_mode_ = mode == "every" ? SceneLive::RamSnapshot::kEvery : mode == "tables" ? SceneLive::RamSnapshot::kOnTableChange
                                                                                                : SceneLive::RamSnapshot::kOnNewData;
            live_->set_ram_snapshot(snapshot_mode_);
            if (const char* v = std::getenv("GDL_SCENE_RECORD_RAM_WINDOW")) {
                unsigned long long a = 0, b = 0;
                if (std::sscanf(v, "%llu:%llu", &a, &b) == 2) { window_first_ = a; window_last_ = b; }
            }
        }
        live_->set_sink(&SceneRecorder::sink, this);
        ring_ = new Slot[kRing];
        for (uint32_t i = 0; i < kRing; ++i) ring_[i].frame.reserve_default();
        for (RamSlot& r : ram_) r.bytes.resize(kGuestRamSize);
        cost_capture_.reserve(kCostSamples);
        cost_total_.reserve(kCostSamples);
        start_ns_ = now_ns();
        writer_ = std::thread([this] { writer(); });
        active_ = true;
        if (verify_) gdl_set_pc_event_handler(&SceneRecorder::verify_event, this);
        else gdl_set_pc_event_handler(&SceneLive::pc_event, live_);
    }

    ~SceneRecorder() {
        if (!active_) return;
        // the handler stays registered (a null registration would remove every handler); the simulation has
        // ended when static destructors run, and live_ / ring_ are deliberately not freed
        live_->set_sink(nullptr, nullptr);
        stop_.store(true, std::memory_order_release);
        writer_.join();
        StreamEnd end;
        end.frames = written_; end.dropped = dropped_; end.ram_keyframes = ram_written_; end.ram_skipped = ram_skipped_;
        stream_write_end(file_, end);
        const bool ok = !std::ferror(file_) && !write_error_;
        std::fclose(file_);
        report(ok);
    }

private:
    static constexpr uint32_t kRing = 64;            // pre-reserved frames between the guest thread and the writer
    static constexpr size_t kCostSamples = 1 << 17;  // per-capture timings kept for the report (36 minutes at 60 per second)
    struct Slot { StreamFrameMeta meta; SceneFrame frame; };
    struct RamSlot { std::vector<uint8_t> bytes; uint64_t sequence = 0; std::atomic<int> state{0}; };   // 0 free, 1 filled

    // ---- guest thread
    static void sink(const SceneLive::Published& p, const uint8_t* rdram, void* user) { static_cast<SceneRecorder*>(user)->on_capture(p, rdram); }

    void on_capture(const SceneLive::Published& p, const uint8_t* rdram) {
        // RAM key frame first, so that the writer finds it when it reaches this frame
        const FrameState& st = p.frame.state;
        if (p.has_ram) {
            const bool every = snapshot_mode_ == SceneLive::RamSnapshot::kEvery;
            const bool in_window = p.sequence >= window_first_ && p.sequence <= window_last_;
            if (!every || in_window || p.sequence % 300 == 1) {
                RamSlot* free_slot = nullptr;
                for (;;) {
                    for (RamSlot& r : ram_) if (r.state.load(std::memory_order_acquire) == 0) { free_slot = &r; break; }
                    if (free_slot || !(every && in_window)) break;
                    std::this_thread::sleep_for(std::chrono::microseconds(200));     // test mode only: wait for the writer
                }
                if (free_slot) {
                    std::memcpy(free_slot->bytes.data(), p.ram.data(), kGuestRamSize);
                    free_slot->sequence = p.sequence;
                    free_slot->state.store(1, std::memory_order_release);
                    ++ram_taken_;
                    if (!every) live_->ack(p.sequence);      // the stream now holds a snapshot this new
                } else {
                    ++ram_skipped_;                          // not acknowledged: the next capture carries one again
                }
            }
        }
        if (ram_every_ >= 0) {
            if (!have_key_ || st.game_state != key_game_state_ || st.model_count != key_model_count_ ||
                (ram_every_ > 0 && p.sequence - key_sequence_ >= static_cast<uint64_t>(ram_every_))) {
                RamSlot* free_slot = nullptr;
                for (RamSlot& r : ram_) if (r.state.load(std::memory_order_acquire) == 0) { free_slot = &r; break; }
                if (free_slot) {
                    std::memcpy(free_slot->bytes.data(), rdram, kGuestRamSize);
                    free_slot->sequence = p.sequence;
                    free_slot->state.store(1, std::memory_order_release);
                    have_key_ = true; key_game_state_ = st.game_state; key_model_count_ = st.model_count; key_sequence_ = p.sequence;
                    ++ram_taken_;
                } else {
                    ++ram_skipped_;       // tried again at the next capture
                }
            }
        }
        const uint32_t head = head_.load(std::memory_order_relaxed);
        if (head - tail_.load(std::memory_order_acquire) >= kRing) {
            ++dropped_; ++dropped_pending_;
        } else {
            Slot& s = ring_[head % kRing];
            s.frame = p.frame;            // reuses the reserved capacity
            s.meta.sequence = p.sequence;
            s.meta.serial = p.frame.serial;
            s.meta.capture_time_ns = p.capture_time_ns - start_ns_;
            s.meta.vbl_count = p.vbl_count;
            s.meta.gaps_before = p.gaps_before;
            s.meta.capture_cost_ns = p.capture_cost_ns;
            s.meta.movie_frame = p.frame.movie_frame;
            s.meta.dropped_before = dropped_pending_;
            s.meta.prev_present_vbl = p.prev_present_vbl;
            dropped_pending_ = 0;
            head_.store(head + 1, std::memory_order_release);
        }
        ++captures_;
        if (cost_capture_.size() < kCostSamples) {
            cost_capture_.push_back(p.capture_cost_ns);
            cost_total_.push_back(static_cast<uint32_t>(std::min<int64_t>(now_ns() - p.capture_time_ns + p.capture_cost_ns, 0xFFFFFFFFll)));
        }
    }

    // GDL_SCENE_RECORD_VERIFY: the rdram pointer against the runtime's own accessor.
    static void verify_event(recomp_context* ctx, uint8_t* rdram, uint32_t pc, void* user) {
        SceneRecorder* r = static_cast<SceneRecorder*>(user);
        if (pc == SceneLive::kCapturePc && rdram) {
            static const uint32_t globals[] = {0x8021CC94u, 0x8021CC98u, 0x8021CC00u, 0x8021CF58u, 0x8021CF5Cu, 0x80157EE8u, 0x8021D1E8u,
                                               0x8021D1F0u, 0x8021D1F8u, 0x80244EC4u, 0x8021CF04u, 0x8024AF60u, 0x8024AFC4u, 0x80000000u,
                                               0x80000180u, 0x807FFFFCu};
            auto check = [&](uint32_t a) {
                uint32_t direct;
                std::memcpy(&direct, rdram + (a - kGuestBase), 4);
                const uint32_t through = gdl_load32(ctx, rdram, a);
                ++r->verify_words_;
                if (direct != through) {
                    if (r->verify_mismatch_++ == 0) { r->verify_first_address_ = a; r->verify_first_direct_ = direct; r->verify_first_runtime_ = through; }
                }
            };
            for (uint32_t a : globals) check(a);
            // and a moving sample across all of RAM: 256 words per event
            for (uint32_t k = 0; k < 256; ++k) {
                r->verify_cursor_ = (r->verify_cursor_ + 0x9E3779B1u) & (kGuestRamSize - 4);
                check(kGuestBase + r->verify_cursor_);
            }
            ++r->verify_events_;
        }
        SceneLive::pc_event(ctx, rdram, pc, r->live_);
    }

    // ---- writer thread
    void writer() {
        for (;;) {
            const bool stopping = stop_.load(std::memory_order_acquire);
            uint32_t tail = tail_.load(std::memory_order_relaxed);
            const uint32_t head = head_.load(std::memory_order_acquire);
            const bool idle = tail == head;
            for (; tail != head; ++tail) {
                Slot& s = ring_[tail % kRing];
                write_ram_upto(s.meta.sequence);
                if (!stream_write_frame(file_, s.meta, s.frame)) write_error_ = true;
                ++written_;
                tail_.store(tail + 1, std::memory_order_release);
            }
            if (stopping && idle) break;
            if (idle) std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        write_ram_upto(~0ull);
    }

    void write_ram_upto(uint64_t sequence) {
        for (;;) {
            RamSlot* best = nullptr;
            for (RamSlot& r : ram_)
                if (r.state.load(std::memory_order_acquire) == 1 && r.sequence <= sequence && (!best || r.sequence < best->sequence)) best = &r;
            if (!best) return;
            if (!stream_write_ram(file_, best->sequence, best->bytes.data())) write_error_ = true;
            ++ram_written_;
            best->state.store(0, std::memory_order_release);
        }
    }

    static void summarise(std::vector<uint32_t>& v, double& mean, double& p99, double& worst) {
        mean = p99 = worst = 0;
        if (v.empty()) return;
        double sum = 0;
        for (uint32_t x : v) sum += x;
        std::sort(v.begin(), v.end());
        mean = sum / v.size() / 1000.0;
        p99 = v[std::min(v.size() - 1, static_cast<size_t>(v.size() * 0.99))] / 1000.0;
        worst = v.back() / 1000.0;
    }

    void report(bool ok) {
        double m1, p1, w1, m2, p2, w2;
        summarise(cost_capture_, m1, p1, w1);
        summarise(cost_total_, m2, p2, w2);
        std::string text;
        char line[512];
        std::snprintf(line, sizeof line, "scene record: %llu captures, %llu frames written, %llu dropped (ring full), %llu gaps, RAM key frames %llu written / %llu postponed, file %s\n",
                      static_cast<unsigned long long>(captures_), static_cast<unsigned long long>(written_), static_cast<unsigned long long>(dropped_),
                      static_cast<unsigned long long>(live_->gaps()), static_cast<unsigned long long>(ram_written_),
                      static_cast<unsigned long long>(ram_skipped_), ok ? "complete" : "WRITE ERROR");
        text += line;
        std::snprintf(line, sizeof line, "scene record: present events (PC 0x800FB548) seen: %llu%s\n", static_cast<unsigned long long>(live_->presents()),
                      live_->presents() ? "; gaps come from them and from the vblank interval" : "; gaps are inferred from the vblank interval");
        text += line;
        std::snprintf(line, sizeof line, "scene record: system-text swap events (PC 0x800DD24C) seen: %llu; RAM snapshots taken by the capture: %llu\n",
                      static_cast<unsigned long long>(live_->source_a_presents()), static_cast<unsigned long long>(live_->snapshots()));
        text += line;
        std::snprintf(line, sizeof line, "scene record: capture cost on the guest thread, microseconds: capture only mean %.1f, 99th percentile %.1f, worst %.1f; "
                                         "capture + copy to the ring (+ RAM key frame when taken) mean %.1f, 99th percentile %.1f, worst %.1f (%zu samples)\n",
                      m1, p1, w1, m2, p2, w2, cost_total_.size());
        text += line;
        if (verify_) {
            std::snprintf(line, sizeof line, "scene record: rdram check: %llu events, %llu words compared with gdl_load32, %llu mismatches",
                          static_cast<unsigned long long>(verify_events_), static_cast<unsigned long long>(verify_words_),
                          static_cast<unsigned long long>(verify_mismatch_));
            text += line;
            if (verify_mismatch_) {
                std::snprintf(line, sizeof line, " (first: address %08X, through rdram %08X, through the runtime %08X)", verify_first_address_,
                              verify_first_direct_, verify_first_runtime_);
                text += line;
            }
            text += "\n";
        }
        std::fputs(text.c_str(), stderr);
        if (std::FILE* f = std::fopen((path_ + ".stats.txt").c_str(), "wb")) { std::fputs(text.c_str(), f); std::fclose(f); }
    }

    bool active_ = false, verify_ = false;
    std::string path_;
    std::FILE* file_ = nullptr;
    SceneLive* live_ = nullptr;
    Slot* ring_ = nullptr;
    std::atomic<uint32_t> head_{0}, tail_{0};
    RamSlot ram_[2];
    std::thread writer_;
    std::atomic<bool> stop_{false};
    int64_t start_ns_ = 0;
    int ram_every_ = 300;
    SceneLive::RamSnapshot snapshot_mode_ = SceneLive::RamSnapshot::kOff;
    uint64_t window_first_ = 1, window_last_ = 0;
    // guest thread
    bool have_key_ = false;
    uint32_t key_game_state_ = 0, key_model_count_ = 0, dropped_pending_ = 0;
    uint64_t key_sequence_ = 0, captures_ = 0, dropped_ = 0, ram_taken_ = 0, ram_skipped_ = 0;
    std::vector<uint32_t> cost_capture_, cost_total_;
    uint64_t verify_events_ = 0, verify_words_ = 0, verify_mismatch_ = 0;
    uint32_t verify_cursor_ = 0, verify_first_address_ = 0, verify_first_direct_ = 0, verify_first_runtime_ = 0;
    // writer thread
    uint64_t written_ = 0, ram_written_ = 0;
    bool write_error_ = false;
};

SceneRecorder g_scene_recorder;

} // namespace
