// Live capture handler and frame exchange. See scene_live.h.
#include "scene_live.h"

#include <algorithm>
#include <chrono>

namespace gdl::scene {

SceneLive::SceneLive(bool include_culled) : include_culled_(include_culled) {
    for (Published& p : slots_) p.frame.reserve_default();
}

void SceneLive::pc_event(recomp_context*, uint8_t* rdram, uint32_t pc, void* user) {
    if (!user) return;
    SceneLive* live = static_cast<SceneLive*>(user);
    if (pc == kCapturePc) { if (rdram) live->capture_event(rdram); }
    else if (pc == kPresentPc) {
        // exact presents from now on: the first one must not count the captures before it as unpresented history
        if (!live->present_events_) { live->present_events_ = true; live->events_since_present_ = 1; }
        live->presents_.fetch_add(1, std::memory_order_relaxed);
        if (rdram && live->events_since_present_ > 0) {
            // the field at which the capture before this event is shown (the counter is read, nothing else)
            std::memcpy(&live->present_vbl_, rdram + (0x8021CC94u - kGuestBase), 4);
            live->present_vbl_valid_ = true;
        }
        live->on_present();
    } else if (pc == kSystemSwapPc) {
        live->source_a_presents_.fetch_add(1, std::memory_order_relaxed);
        live->on_source_a_present();
    }
}

void SceneLive::copy_snapshot(uint32_t slot, const uint8_t* rdram) {
    Published& p = slots_[slot];
    constexpr size_t kPages = kGuestRamSize / 4096;
    if (!written_query_) { std::memcpy(p.ram.data(), rdram, kGuestRamSize); pages_copied_.fetch_add(kPages, std::memory_order_relaxed); return; }
    if (!written_started_) {
        for (auto& s : stale_) s.assign(kPages, 1);
        written_.resize(kPages);
        written_started_ = true;
    }
    const size_t n = written_query_(rdram, kGuestRamSize, written_.data(), written_.size());
    if (n == SIZE_MAX) { for (auto& s : stale_) std::fill(s.begin(), s.end(), uint8_t(1)); }   // record lost: copy all
    else for (size_t i = 0; i < n; ++i) if (written_[i] < kPages) for (auto& s : stale_) s[written_[i]] = 1;
    std::vector<uint8_t>& stale = stale_[slot];
    uint64_t copied = 0;
    for (size_t page = 0; page < kPages;) {
        if (!stale[page]) { ++page; continue; }
        size_t end = page;
        while (end < kPages && stale[end]) stale[end++] = 0;
        std::memcpy(p.ram.data() + page * 4096, rdram + page * 4096, (end - page) * 4096);
        copied += end - page;
        page = end;
    }
    pages_copied_.fetch_add(copied, std::memory_order_relaxed);
    if (verify_snapshots_) {
        uint64_t differing = 0;
        for (size_t i = 0; i < kGuestRamSize; ++i) differing += p.ram[i] != rdram[i];
        snapshot_mismatches_.fetch_add(differing, std::memory_order_relaxed);
    }
}

void SceneLive::set_ram_snapshot(RamSnapshot mode) {
    ram_mode_ = mode;
    for (Published& p : slots_) { if (mode != RamSnapshot::kOff) p.ram.resize(kGuestRamSize); else p.ram.clear(); p.has_ram = false; }
    known_.assign(mode == RamSnapshot::kOnNewData ? (1u << 16) : 0, 0);
    known_count_ = 0;
    table_hash_ = 0;
    last_new_ = 0;
}

bool SceneLive::know(uint64_t key) {
    const uint32_t mask = static_cast<uint32_t>(known_.size()) - 1;
    if (known_count_ + 1 >= known_.size()) return false;   // table full: report "new" instead of probing forever (refers_to_new_data clears it next frame)
    uint32_t i = static_cast<uint32_t>((key * 0x9E3779B97F4A7C15ull) >> 40) & mask;
    for (;; i = (i + 1) & mask) {
        if (known_[i] == key) return true;
        if (known_[i] == 0) { known_[i] = key; ++known_count_; return false; }
    }
}

// True when the frame refers to model data the consumer cannot have: anything not seen since the model
// tables last changed. Keys: kind in the top bits, guest address or texture id below (never 0).
bool SceneLive::refers_to_new_data(const SceneFrame& f, const uint8_t* rdram) {
    // model tables: count, base pointers (0x80247F30) and texture tables (0x80249B30)
    const uint32_t models = f.state.model_count < 0x700u ? f.state.model_count : 0x700u;
    uint64_t h = 0xCBF29CE484222325ull ^ f.state.model_count;
    const uint8_t* bases = rdram + (0x80247F30u - kGuestBase);
    const uint8_t* texs = rdram + (0x80249B30u - kGuestBase);
    for (uint32_t m = 0; m < models; ++m) {
        uint32_t a, b;
        std::memcpy(&a, bases + 4 * m, 4); std::memcpy(&b, texs + 4 * m, 4);
        h = (h ^ a) * 0x100000001B3ull; h = (h ^ b) * 0x100000001B3ull;
        // texture records of the model (0x50 bytes each, count at model base + 0x64): the scroll flag (+3,
        // bit 0x20) and slot (+0x1A) are set by the game after the load; the renderer keeps them per texture
        if (a < kGuestBase || a - kGuestBase > kGuestRamSize - 0x68u) continue;
        uint32_t count;
        std::memcpy(&count, rdram + (a - kGuestBase) + 0x64, 4);
        if (b < kGuestBase || count > 0x4000u || b - kGuestBase > kGuestRamSize - count * 0x50u - 0x50u) continue;
        const uint8_t* rec = rdram + (b - kGuestBase);
        for (uint32_t i = 0; i < count; ++i, rec += 0x50) h = (h ^ ((rec[3] & 0x20) ? 0x100u | rec[0x1A] : 0u)) * 0x100000001B3ull;
    }
    bool fresh = h != table_hash_;
    table_hash_ = h;
    if (ram_mode_ != RamSnapshot::kOnNewData) return fresh;
    if (fresh || known_count_ > known_.size() / 2) { std::fill(known_.begin(), known_.end(), 0); known_count_ = 0; fresh = true; }
    auto add = [&](uint64_t kind, uint32_t v) { if (v && !know((kind << 32) | v)) fresh = true; };
    for (const SceneObject& o : f.objects) { add(1, o.lodrec); add(2, o.objdef); add(3, o.tex_override); }
    for (const BlitRecord& b : f.blits) add(4, b.tex);
    for (const Poly& q : f.polys) add(4, q.tex);
    for (const SpriteNode& sp : f.sprites) add(4, sp.blit.tex);
    for (const ParticleSystem& ps : f.psys) add(5, ps.texture_record);
    return fresh;
}

void SceneLive::capture_event(const uint8_t* rdram) {
    Published& p = slots_[write_];
    const auto t0 = std::chrono::steady_clock::now();
    if (vbl_gap_threshold_) {
        // no present event: a long distance in fields stands for presented frames without a capture
        uint32_t vbl;
        std::memcpy(&vbl, rdram + (0x8021CC94u - kGuestBase), 4);
        if (have_vbl_ && vbl - last_vbl_ > vbl_gap_threshold_) { capture_.mark_gap(); ++gaps_pending_; gaps_.fetch_add(1, std::memory_order_relaxed); }
        last_vbl_ = vbl; have_vbl_ = true;
    }
    capture_.set_enhancements(enhancements_.load(std::memory_order_acquire));
    capture_.set_gore_level(static_cast<GoreLevel>(gore_level_.load(std::memory_order_acquire)));
    capture_.capture(rdram, p.frame, include_culled_.load(std::memory_order_relaxed));
    const uint64_t this_sequence = sequence_ + 1;
    p.has_ram = false;
    if (ram_mode_ != RamSnapshot::kOff) {
        if (ram_mode_ == RamSnapshot::kEvery) p.has_ram = true;
        else {
            if (refers_to_new_data(p.frame, rdram)) last_new_ = this_sequence;
            p.has_ram = last_new_ > acked_.load(std::memory_order_acquire);    // until the consumer holds a snapshot that new
        }
        if (p.has_ram) { copy_snapshot(write_, rdram); snapshots_.fetch_add(1, std::memory_order_relaxed); }
    }
    const auto t1 = std::chrono::steady_clock::now();
    p.capture_time_ns = std::chrono::duration_cast<std::chrono::nanoseconds>(t1.time_since_epoch()).count();
    p.capture_cost_ns = static_cast<uint32_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(t1 - t0).count());
    p.sequence = ++sequence_;
    p.vbl_count = p.frame.state.vbl_count;
    p.gaps_before = gaps_pending_;
    p.prev_present_vbl = present_vbl_valid_ ? present_vbl_ : 0;
    present_vbl_valid_ = false;
    p.dropped_before = 0;
    gaps_pending_ = 0;
    ++events_since_present_;
    if (sink_) sink_(p, rdram, sink_user_);
    // publish: the written buffer becomes the hand-over buffer, the old hand-over buffer is ours
    write_ = middle_.exchange(write_ | kDirty, std::memory_order_acq_rel) & 3;
    captures_.fetch_add(1, std::memory_order_relaxed);
}

void SceneLive::on_present() {
    if (events_since_present_ == 0) {
        // a presented frame that did not pass the capture point: nothing may pair across it
        capture_.mark_gap();
        ++gaps_pending_;
        gaps_.fetch_add(1, std::memory_order_relaxed);
    }
    events_since_present_ = 0;
}

void SceneLive::on_source_a_present() {
    capture_.mark_gap();
    ++gaps_pending_;
    gaps_.fetch_add(1, std::memory_order_relaxed);
    events_since_present_ = 0;
    present_vbl_valid_ = false;
}

void SceneLive::on_level_change() {
    capture_.reset();
    capture_.mark_gap();
    ++gaps_pending_;
}

const SceneLive::Published* SceneLive::acquire() {
    if (!(middle_.load(std::memory_order_acquire) & kDirty)) return nullptr;
    read_ = middle_.exchange(read_, std::memory_order_acq_rel) & 3;
    Published& p = slots_[read_];
    p.dropped_before = static_cast<uint32_t>(p.sequence - last_seen_ - 1);
    last_seen_ = p.sequence;
    return &p;
}

} // namespace gdl::scene
