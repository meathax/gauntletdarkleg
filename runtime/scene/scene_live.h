#pragma once
// Live capture: the handler the port registers for the recompiler PC event at 0x80015528 (return
// of MBDrawFrame), and the exchange that hands captured frames to the render thread.
//
// Integration (three lines, in files owned by other agents; nothing here is wired in):
//
//     static gdl::scene::SceneLive g_scene_live;                                  // once
//     gdl_set_pc_event_handler(&gdl::scene::SceneLive::pc_event, &g_scene_live);  // at start-up
//     g_scene_live.on_present();                                                  // where the port handles the swap-buffer command
//
// and on the render thread: `if (const SceneLive::Published* p = g_scene_live.acquire()) { ... }`.
//
// Threads: pc_event() and on_present() must be called from the same thread (the one that runs
// guest code; both are consequences of guest execution). acquire() is called from one other
// thread. The exchange is a three-buffer swap on one atomic word: the producer always owns one
// buffer, the consumer one, the third is the most recent published frame. Two buffers are not
// enough for a wait-free hand-over of a structure this size without the reader ever seeing a
// frame that is being written. Nothing allocates after construction; the producer side costs
// one capture (about 30 microseconds) plus one atomic exchange.
//
// rdram must be the 8 MiB of guest RAM in guest byte order with guest address 0x80000000 at
// offset 0 (the layout of final.snap at file offset 824).

#include "scene_capture.h"

#include <atomic>
#include <cstdint>
#include <vector>

struct recomp_context;

namespace gdl::scene {

class SceneLive {
public:
    static constexpr uint32_t kCapturePc = 0x80015528u;
    // The grBufferSwap call of the vblank handler (the instruction at 0x800FB548), the second configured
    // event PC: pc_event() calls on_present() for it (nothing is captured there: it runs in the interrupt
    // handler). It marks a gap when two presents arrive without a capture between them. The swaps of the
    // system-text layer (0x800DD24C: page clears, start-up and test screens) raise no event, so the vblank
    // threshold of set_vbl_gap_threshold() stays in force next to it. Inert when the event is not configured.
    static constexpr uint32_t kPresentPc = 0x800FB548u;
    // The grBufferSwap call of the system-text wrapper (0x800DD224 .. 0x800DD24C): a present of a frame that
    // did not pass the capture point (page clears, start-up and test screens: source A). When it is configured
    // as an event PC, pc_event() marks a gap for it directly. Inert when the event is not configured.
    static constexpr uint32_t kSystemSwapPc = 0x800DD24Cu;

    struct Published {
        SceneFrame frame;
        uint64_t sequence = 0;       // 1, 2, 3, ... per published capture
        uint32_t vbl_count = 0;      // 0x8021CC94 at the capture: difference between two captures = fields of the logic frame
        uint32_t gaps_before = 0;    // presented frames without a capture event since the previous published capture
        uint32_t dropped_before = 0; // captures published but never acquired since the one the consumer saw last (set by acquire)
        int64_t capture_time_ns = 0; // std::chrono::steady_clock at the end of the capture (host time of the event)
        uint32_t capture_cost_ns = 0;// host time the capture took on the guest thread (including the RAM copy)
        // Guest RAM at this capture event, when has_ram is set (see RamSnapshot). The renderer reads models,
        // object records and texture records from RAM after the capture; it must read them from the newest
        // snapshot it has received, never from live RAM.
        bool has_ram = false;
        // Field (0x8021CC94) at which the previous capture was presented by the game (the 0x800FB548 event
        // that followed it), 0 when unknown (no present event configured, or no present in between).
        uint32_t prev_present_vbl = 0;
        std::vector<uint8_t> ram;
    };

    // Optional tap, called on the guest thread for every capture after it is complete and before
    // it is published. It must not block and must not touch guest state. Set before the first event.
    using Sink = void (*)(const Published& capture, const uint8_t* rdram, void* user);
    void set_sink(Sink sink, void* user) { sink_ = sink; sink_user_ = user; }
    // Gap detection without a present event (on_present() never called): a capture whose vblank
    // counter (0x8021CC94) is more than `fields` after the previous capture is treated as following
    // a presented frame without a capture (mark_gap, gaps_before = 1). 0 = off.
    void set_vbl_gap_threshold(uint32_t fields) { vbl_gap_threshold_ = fields; }
    // When guest RAM is copied into a published capture (3 x 8 MiB, allocated by set_ram_snapshot; call it
    // before the first event).
    //   kOff           never (the consumer reads live RAM: only safe while the simulation is stopped)
    //   kEvery         at every capture (about 1.1 ms each; the debug fallback and the reference for tests)
    //   kOnNewData     only when the capture refers to something the consumer cannot have yet: a LOD record,
    //                  object record, texture id, texture record or texture override never seen since the
    //                  model tables last changed, and then at every capture until the consumer has
    //                  acknowledged a snapshot at least that new (ack()). Model, object and texture records
    //                  are written when a model is loaded and not afterwards, so the newest snapshot the
    //                  consumer holds contains everything any later capture without a snapshot refers to.
    //   kOnTableChange only when the model tables (count, 0x80247F30, 0x80249B30) or the scroll flag / slot of any
    //                  texture record change, and until acknowledged. The consumer calls
    //                  SceneRenderer::refresh_texture_state() with every snapshot it takes over.
    enum class RamSnapshot : uint8_t { kOff, kEvery, kOnNewData, kOnTableChange };
    void set_ram_snapshot(RamSnapshot mode);
    void set_ram_snapshot(bool on) { set_ram_snapshot(on ? RamSnapshot::kEvery : RamSnapshot::kOff); }
    // Consumer (any thread): a capture with has_ram and this sequence number has been taken over.
    void ack(uint64_t sequence) { uint64_t cur = acked_.load(std::memory_order_relaxed); while (cur < sequence && !acked_.compare_exchange_weak(cur, sequence)) {} }
    uint64_t snapshots() const { return snapshots_.load(std::memory_order_relaxed); }
    // Incremental snapshots (2026-11-18, perf_pacing): `query` lists the 4 KiB pages of guest RAM written since
    // its previous call (and resets that record), SIZE_MAX when it cannot. With it, each of the three buffers
    // copies only the pages written since that buffer last held a snapshot; the result is the same bytes as a
    // full copy. verify = also compare every snapshot with live RAM and count differing bytes (diagnostic).
    using WrittenPages = size_t (*)(const void* base, size_t bytes, uint32_t* pages, size_t max);
    void set_written_pages_query(WrittenPages query, bool verify = false) { written_query_ = query; verify_snapshots_ = verify; }
    uint64_t pages_copied() const { return pages_copied_.load(std::memory_order_relaxed); }
    uint64_t snapshot_mismatches() const { return snapshot_mismatches_.load(std::memory_order_relaxed); }

    explicit SceneLive(bool include_culled = false);

    // ---- guest thread
    static void pc_event(recomp_context* ctx, uint8_t* rdram, uint32_t pc, void* user);
    void capture_event(const uint8_t* rdram);   // what pc_event does for kCapturePc
    void on_present();                          // every swap-buffer command; marks a gap when no capture preceded it
    void on_source_a_present();                 // a swap of a frame without a capture (system text): always a gap
    void on_level_change();                     // forget node identities (MBInitTree / model table change)
    void set_include_culled(bool on) { include_culled_.store(on, std::memory_order_relaxed); }
    void set_enhancements(unsigned features) { enhancements_.store(features, std::memory_order_release); }
    // Another motion for the heroes' bodies (hero_perform.h), stepped here on the guest thread. Set before the first event.
    void set_motion(BodyMotion* motion) { capture_.set_motion(motion); }
    void set_gore_level(gdl::scene::GoreLevel level) {
        gore_level_.store(static_cast<uint8_t>(level), std::memory_order_release);
    }

    // ---- render thread
    // Latest published capture, or nullptr when nothing new arrived since the last call. The
    // pointer stays valid until the next successful acquire(). To interpolate, the caller keeps its own copy
    // of the previous frame (SceneFrame assignment reuses capacity, so that copy does not allocate
    // in steady state).
    const Published* acquire();
    bool pending() const { return (middle_.load(std::memory_order_acquire) & kDirty) != 0; }

    // ---- statistics (any thread)
    uint64_t captures() const { return captures_.load(std::memory_order_relaxed); }
    uint64_t gaps() const { return gaps_.load(std::memory_order_relaxed); }
    uint64_t presents() const { return presents_.load(std::memory_order_relaxed); }   // present events seen (0: the event PC is not configured)
    uint64_t source_a_presents() const { return source_a_presents_.load(std::memory_order_relaxed); }   // 0x800DD24C events seen

private:
    static constexpr uint32_t kDirty = 4;       // bit set in middle_ when it holds an unseen frame
    Published slots_[3];
    std::atomic<uint32_t> middle_{1};           // index of the hand-over buffer (| kDirty)
    uint32_t write_ = 0;                        // guest thread
    uint32_t read_ = 2;                         // render thread
    uint64_t last_seen_ = 0;                    // render thread
    SceneCapture capture_;                      // guest thread
    uint64_t sequence_ = 0;                     // guest thread
    uint32_t events_since_present_ = 0;         // guest thread
    uint32_t gaps_pending_ = 0;                 // guest thread
    Sink sink_ = nullptr;                       // guest thread
    void* sink_user_ = nullptr;
    uint32_t vbl_gap_threshold_ = 0;            // guest thread
    uint32_t last_vbl_ = 0;                     // guest thread
    bool have_vbl_ = false;
    std::atomic<unsigned> enhancements_{0};
    std::atomic<uint8_t> gore_level_{static_cast<uint8_t>(gdl::scene::GoreLevel::kOff)};
    RamSnapshot ram_mode_ = RamSnapshot::kOff;  // guest thread
    std::vector<uint64_t> known_;               // guest thread: open-addressing set of the references seen (kOnNewData)
    uint32_t known_count_ = 0;
    uint64_t table_hash_ = 0;                   // guest thread: hash of the model tables at the previous capture
    uint64_t last_new_ = 0;                     // guest thread: sequence of the newest capture that referred to new data
    uint32_t present_vbl_ = 0;                  // guest thread: field of the present that followed the previous capture
    bool present_vbl_valid_ = false;
    bool know(uint64_t key);                    // inserts; true when the key was already there
    bool refers_to_new_data(const SceneFrame& f, const uint8_t* rdram);
    bool present_events_ = false;               // guest thread: a present event has been seen
    std::atomic<bool> include_culled_;
    WrittenPages written_query_ = nullptr;      // guest thread
    bool verify_snapshots_ = false;
    bool written_started_ = false;
    std::vector<uint8_t> stale_[3];             // per buffer: page written since this buffer's last snapshot
    std::vector<uint32_t> written_;
    void copy_snapshot(uint32_t slot, const uint8_t* rdram);
    std::atomic<uint64_t> pages_copied_{0}, snapshot_mismatches_{0};
    std::atomic<uint64_t> captures_{0}, gaps_{0}, presents_{0}, source_a_presents_{0}, snapshots_{0}, acked_{0};
};

} // namespace gdl::scene
