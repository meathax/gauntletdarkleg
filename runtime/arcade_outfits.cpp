// SPDX-License-Identifier: BSD-3-Clause
// Software renderer only. Resolve a texture to the outfit that owns its TMU address,
// then verify the actual upload against that outfit's pack before replacing colour.
#include "arcade_outfits.h"
#include "hud_overlay.h"
#include "import/texture_cache.h"
#include "scene/scene_geometry.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <mutex>
#include <thread>
#include <unordered_map>

namespace gdl::outfits {
namespace {

struct PendingResult {
    std::atomic<bool> done{false};
    std::shared_ptr<const Image> image;
};

struct DecodeJob {
    std::shared_ptr<const textures::Index> pack;
    unsigned width = 0, height = 0, format = 0, lod = 0;
    std::vector<uint8_t> raw;
    std::array<uint32_t, 12> ncc{};
    std::weak_ptr<PendingResult> target;
};

std::shared_ptr<const Image> decode_job(const DecodeJob& job) {
    std::vector<uint8_t> rgba;
    if (!scene::decode_texels(job.raw.data(), size_t(job.width) * job.height, job.format, job.ncc.data(), rgba)) return {};
    const auto key = textures::identity(rgba.data(), job.width, job.height);
    if (!job.pack->files.count(key)) return {};
    uint32_t scale = 4;
    if (!textures::decode_webp(job.pack->dir(key) / (job.pack->stem(key) + ".webp"), job.width, job.height, false, rgba, scale))
        return {};
    auto image = std::make_shared<Image>();
    image->lod = job.lod;
    unsigned w = job.width * scale, h = job.height * scale;
    Level top{w, h, {}};
    top.pixels.reserve(size_t(w) * h);
    for (size_t i = 0; i < rgba.size(); i += 4)
        top.pixels.push_back((uint32_t(rgba[i + 3]) << 24) | (rgba[i] << 16) | (rgba[i + 1] << 8) | rgba[i + 2]);
    image->levels.push_back(std::move(top));
    while (w > 1 || h > 1) {
        const auto& prev = image->levels.back().pixels;
        Level next{std::max(1u, w / 2), std::max(1u, h / 2), {}};
        next.pixels.reserve(size_t(next.w) * next.h);
        for (unsigned y = 0; y < h; y += 2) for (unsigned x = 0; x < w; x += 2) {
            const unsigned i = y * w + x, j = i + (h > 1 ? w : 0), dx = w > 1 ? 1 : 0;
            uint32_t pixel = 0;
            for (unsigned shift : {0u, 8u, 16u}) {
                auto channel = [shift](uint32_t p) { return (p >> shift) & 255; };
                const auto sum = channel(prev[i]) + channel(prev[i + dx]) + channel(prev[j]) + channel(prev[j + dx]);
                pixel |= ((sum + 2) / 4) << shift;
            }
            next.pixels.push_back(pixel);
        }
        w = next.w; h = next.h;
        image->levels.push_back(std::move(next));
    }
    if (std::getenv("GDL_TEXTURE_TRACE"))
        std::fprintf(stderr, "HD arcade outfit: %s %s\n", job.pack->pack.string().c_str(), key.c_str());
    return image;
}

class DecodeWorker {
public:
    std::atomic<uint64_t> completed_gen{0};

    ~DecodeWorker() { shutdown(); }

    bool enqueue(DecodeJob&& job) {
        std::lock_guard lock(mutex_);
        if (shut_down_) return false;
        if (!thread_.joinable()) {
            stopping_ = false;
            thread_ = std::thread([this] { run(); });
        }
        queue_.push_back(std::move(job));
        cv_.notify_one();
        return true;
    }

    void wait_idle() {
        std::unique_lock lock(mutex_);
        idle_cv_.wait(lock, [&] { return queue_.empty() && active_ == 0; });
    }

    void shutdown() {
        std::thread to_join;
        {
            std::lock_guard lock(mutex_);
            stopping_ = true;
            shut_down_ = true;
            queue_.clear();
            to_join = std::move(thread_);
        }
        cv_.notify_all();
        if (to_join.joinable()) to_join.join();
        idle_cv_.notify_all();
    }

private:
    void run() {
        for (;;) {
            DecodeJob job;
            {
                std::unique_lock lock(mutex_);
                cv_.wait(lock, [&] { return stopping_ || !queue_.empty(); });
                if (stopping_) return;
                job = std::move(queue_.front());
                queue_.pop_front();
                ++active_;
            }
            if (auto slot = job.target.lock()) {
                slot->image = decode_job(job);
                slot->done.store(true, std::memory_order_release);
                completed_gen.fetch_add(1, std::memory_order_release);
            }
            {
                std::lock_guard lock(mutex_);
                --active_;
                if (queue_.empty() && active_ == 0) idle_cv_.notify_all();
            }
        }
    }

    std::mutex mutex_;
    std::condition_variable cv_, idle_cv_;
    std::deque<DecodeJob> queue_;
    std::thread thread_;
    size_t active_ = 0;
    bool stopping_ = false, shut_down_ = false;
};

DecodeWorker& worker() {
    static DecodeWorker instance;
    return instance;
}

std::atomic<bool> g_async{true};

struct Binding {
    std::shared_ptr<const textures::Index> pack;
    unsigned width = 0, height = 0, format = 0, lod = 0;
    std::vector<uint8_t> raw;
    std::array<uint32_t, 12> ncc{};
    std::shared_ptr<const Image> image;
    std::shared_ptr<PendingResult> pending;
    bool current = false;
    bool verified = false;
};

struct ResolveKey {
    uint32_t base = 0, mode = 0, tlod = 0, tmu_gen = 0;
    const uint8_t* raw = nullptr;
    bool operator==(const ResolveKey& o) const {
        return base == o.base && mode == o.mode && tlod == o.tlod &&
               tmu_gen == o.tmu_gen && raw == o.raw;
    }
};

struct ResolveKeyHash {
    size_t operator()(const ResolveKey& k) const {
        uint64_t h = uint64_t(k.base) ^ (uint64_t(k.mode) << 32);
        h ^= (uint64_t(k.tlod) * 0x9e3779b97f4a7c15ull) ^ (uint64_t(k.tmu_gen) << 17);
        h ^= reinterpret_cast<std::uintptr_t>(k.raw);
        h ^= h >> 33;
        h *= 0xff51afd7ed558ccdull;
        h ^= h >> 33;
        return size_t(h);
    }
};

struct ResolveEntry {
    std::shared_ptr<const Image> image;
    uint64_t completed_gen = 0;
    bool settled = false;
};

struct LastHit {
    bool valid = false;
    bool settled = false;
    uint32_t base = 0, mode = 0, tlod = 0, tmu_gen = 0;
    const uint8_t* raw = nullptr;
    uint64_t completed_gen = 0;
    std::shared_ptr<const Image> image;
};

thread_local std::unordered_map<uint32_t, Binding> bindings;
thread_local std::array<LastHit, 2> last_hit{};
thread_local std::array<uint32_t, 2> cached_tmu_gen{0, 0};
thread_local std::array<bool, 2> cached_tmu_gen_valid{false, false};
thread_local std::array<std::unordered_map<ResolveKey, ResolveEntry, ResolveKeyHash>, 2> resolve_cache;

void invalidate_resolve_caches() {
    for (auto& h : last_hit) h = {};
    for (auto& c : resolve_cache) c.clear();
    cached_tmu_gen_valid = {false, false};
}

uint32_t address(unsigned unit, uint32_t base) { return (unit << 19) | (base & 0x7ffff); }

std::shared_ptr<const Image> resolve(unsigned unit, uint32_t base, uint32_t mode, uint32_t tlod,
                                     uint32_t tmu_gen, const uint8_t* raw, size_t available, const uint32_t* ncc) {
    if (unit >= 2) return {};
    const uint64_t cgen = worker().completed_gen.load(std::memory_order_acquire);
    auto& lh = last_hit[unit];
    if (lh.valid && lh.base == base && lh.mode == mode && lh.tlod == tlod &&
        lh.tmu_gen == tmu_gen && lh.raw == raw &&
        (lh.settled || lh.completed_gen == cgen)) {
        return lh.image;
    }
    auto& cache = resolve_cache[unit];
    if (!cached_tmu_gen_valid[unit] || cached_tmu_gen[unit] != tmu_gen) {
        cache.clear();
        cached_tmu_gen[unit] = tmu_gen;
        cached_tmu_gen_valid[unit] = true;
    }
    const ResolveKey key{base, mode, tlod, tmu_gen, raw};
    auto remember = [&](std::shared_ptr<const Image> img, bool settled) {
        if (cache.size() >= 1024) cache.clear();
        cache[key] = ResolveEntry{img, cgen, settled};
        lh = LastHit{true, settled, base, mode, tlod, tmu_gen, raw, cgen, img};
        return img;
    };
    if (const auto cit = cache.find(key); cit != cache.end()) {
        if (cit->second.settled || cit->second.completed_gen == cgen) {
            lh = LastHit{true, cit->second.settled, base, mode, tlod, tmu_gen, raw, cgen, cit->second.image};
            return cit->second.image;
        }
    }
    const auto it = bindings.find(address(unit, base));
    if (it == bindings.end()) return remember({}, true);
    Binding& b = it->second;
    const unsigned lod = (tlod & 63) >> 2, aspect = (tlod >> 21) & 3;
    const bool wide = (tlod >> 20) & 1;
    if (lod > 8 || b.format != ((mode >> 8) & 15) ||
        b.width != std::max(1u, 256u >> (lod + (wide ? 0 : aspect))) ||
        b.height != std::max(1u, 256u >> (lod + (wide ? aspect : 0))))
        return remember({}, true);
    const size_t bytes = size_t(b.width) * b.height * (b.format >= 8 ? 2 : 1);
    if (available < bytes) return remember({}, true);
    const bool yiq = b.format == 1 || b.format == 9;
    const bool texels_changed = !b.verified || b.lod != lod || b.raw.size() != bytes ||
        std::memcmp(b.raw.data(), raw, bytes) != 0 ||
        (yiq && std::memcmp(b.ncc.data(), ncc, sizeof(b.ncc)) != 0);
    if (texels_changed) {
        b.raw.assign(raw, raw + bytes);
        if (yiq) std::copy_n(ncc, 12, b.ncc.begin());
        else b.ncc.fill(0);
        b.lod = lod;
        b.verified = true;
        b.image.reset();
        b.pending.reset();
        DecodeJob job{b.pack, b.width, b.height, b.format, lod, b.raw, b.ncc, {}};
        if (!g_async.load(std::memory_order_acquire)) {
            b.image = decode_job(job);
            return remember(b.image, true);
        }
        auto slot = std::make_shared<PendingResult>();
        job.target = slot;
        if (worker().enqueue(std::move(job))) {
            b.pending = std::move(slot);
            return remember({}, false);
        }
        return remember({}, true);
    }
    if (b.pending) {
        if (b.pending->done.load(std::memory_order_acquire)) {
            b.image = std::move(b.pending->image);
            b.pending.reset();
            return remember(b.image, true);
        }
        return remember({}, false);
    }
    return remember(b.image, true);
}

} // namespace

void set_async(bool enabled) {
    g_async.store(enabled, std::memory_order_release);
    if (!enabled) worker().wait_idle();
}

void wait_idle() { worker().wait_idle(); }

void shutdown() { worker().shutdown(); }

void poll(const uint8_t* ram, size_t size) {
    static thread_local uint32_t last_field = 0;
    static thread_local uint64_t last_sig = 0, last_rev = 0;
    static thread_local bool have_sig = false;
    if (!ram || size < scene::kGuestRamSize || !hud_overlay::presenting.load() || !textures::characters_enabled.load()) {
        last_field = 0;
        have_sig = false;
        lookup = nullptr;
        if (!bindings.empty()) bindings.clear();
        invalidate_resolve_caches();
        return;
    }
    const scene::GuestRam guest(ram);
    // host_poll runs many times per field. Check at most once per game field,
    // and only rebuild bindings when the loaded model set or texture pack revision changed.
    const auto field = guest.u32(0x8021CC94);
    if (field && last_field == field) return;
    last_field = field;
    const uint64_t sig = scene::model_set_signature(guest);
    const uint64_t rev = textures::world_revision.load(std::memory_order_relaxed);
    if (have_sig && sig == last_sig && rev == last_rev) return;
    last_sig = sig;
    last_rev = rev;
    have_sig = true;
    const uint32_t count = std::min(guest.u32(0x8021D1E8), 256u);
    scene::TextureSource source(nullptr);
    for (auto& entry : bindings) entry.second.current = false;
    for (uint32_t model = 0; model < count; ++model) {
        const auto dir = source.model_dir(guest, model);
        if (dir.compare(0, 9, "/players/") != 0) continue;
        const auto pack = textures::character_index(dir.substr(1));
        if (!pack || pack->files.empty()) continue;
        scene::TextureDesc d;
        for (uint32_t i = 0; i < 256 && source.describe(guest, (model << 16) | i, d); ++i) {
            if (!d.width || !d.height || d.width > 256 || d.height > 256) continue;
            auto& b = bindings[address(d.tmu, d.tex_base_addr)];
            if (b.pack != pack || b.width != d.width || b.height != d.height || b.format != d.format)
                b = Binding{pack, d.width, d.height, d.format};
            b.current = true;
        }
    }
    for (auto it = bindings.begin(); it != bindings.end(); ) {
        if (!it->second.current) it = bindings.erase(it);
        else ++it;
    }
    invalidate_resolve_caches();
    lookup = bindings.empty() ? nullptr : &resolve;
}

} // namespace gdl::outfits
