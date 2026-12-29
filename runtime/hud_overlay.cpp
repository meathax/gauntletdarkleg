// SPDX-License-Identifier: BSD-3-Clause
// HD HUD textures over the arcade picture (runtime/hud_overlay.h, docs/HD_HUD_TEXTURES.md "Arcade renderer").
//
// Raster side (simulation thread, hud_overlay_hook.h): the software rasteriser offers every independent textured
// triangle. A screen-aligned one (equal 1/w, axis-aligned edges, as MBDrawBlit draws them) whose texture is in the HD
// HUD pack starts the overlay for the frame; it and every later screen-aligned textured triangle of the frame are taken,
// so the game's drawing order is kept. The texture is read from TMU memory and identified like the pack's keys (FNV-1a
// of the decoded texels), so only the player's own game data matches. A taken triangle keeps its tests, cost and
// statistics in the rasteriser but stores no colour. When the swap completes the frame's list goes on screen.
// Main thread: draw() shows that list at output resolution with the pack image (the arcade texels until it is loaded)
// and the triangle's Voodoo state: texture x colour0, alpha texture x colour0 (or one), the blend factors.
#include "hud_overlay.h"
#include "hud_overlay_hook.h"

#include "import/texture_cache.h"
#include "scene/scene_geometry.h"

#include "perf_hub.h"
#include <SDL3/SDL.h>

#include <algorithm>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

namespace gdl::hud_overlay {
namespace {

struct Entry {
    uint16_t w = 0, h = 0;
    std::vector<uint8_t> rgba;                 // arcade texels, R G B A
    bool in_pack = false;
    std::atomic<int> hd{0};                    // 0 pending, 1 ready, 2 none
    std::vector<uint8_t> hd_rgba;              // pack image (w * scale) x (h * scale), valid once hd == 1
    uint32_t scale = 0;
};

enum class Blend : uint8_t { none, alpha, add };

struct Tri {
    std::shared_ptr<Entry> tex;
    float x[3], y[3], u[3], v[3];              // y down, frame pixels; normalized texture coordinates
    float colour[4];
    Blend blend = Blend::alpha;
};

// Pack images are decoded off the simulation thread, one at a time.
class Loader {
public:
    void push(std::shared_ptr<Entry> e) {
        { std::lock_guard lock(mutex_); jobs_.push_back(std::move(e)); }
        cv_.notify_one();
        if (!thread_.joinable()) thread_ = std::thread([this] { run(); });
    }
    ~Loader() {
        { std::lock_guard lock(mutex_); stop_ = true; }
        cv_.notify_one();
        if (thread_.joinable()) thread_.join();
    }
private:
    void run() {
        gdl::perf::name_thread("hud_textures");
        for (;;) {
            std::shared_ptr<Entry> e;
            {
                std::unique_lock lock(mutex_);
                cv_.wait(lock, [&] { return stop_ || !jobs_.empty(); });
                if (stop_) return;
                e = std::move(jobs_.front());
                jobs_.pop_front();
            }
            std::vector<uint8_t> hd;
            uint32_t scale = 4;
            const bool ok = gdl::textures::replacement(e->rgba.data(), e->w, e->h, hd, true, &scale) && scale > 0 &&
                            hd.size() >= size_t(e->w) * scale * e->h * scale * 4;
            if (ok) { e->hd_rgba = std::move(hd); e->scale = scale; }
            e->hd.store(ok ? 1 : 2, std::memory_order_release);
        }
    }
    std::mutex mutex_;
    std::condition_variable cv_;
    std::deque<std::shared_ptr<Entry>> jobs_;
    std::thread thread_;
    bool stop_ = false;
};

struct Slot {                                  // one texture address / mode, re-checked when texture memory changes
    uint64_t writes = 0, raw_hash = 0;
    std::shared_ptr<Entry> entry;
};

struct Raster {                                // simulation thread only
    uint64_t revision = 0;
    bool pack = false;
    std::unordered_map<uint64_t, Slot> slots;                   // base, tLOD, mode, NCC
    std::unordered_map<uint64_t, std::shared_ptr<Entry>> by_raw; // texel bytes + format (identical uploads share)
    std::vector<Tri> frame;
    bool taking = false;
    Loader loader;
};

struct Shown {                                 // simulation thread -> main thread
    std::mutex mutex;
    std::vector<Tri> tris;
    uint64_t version = 0;
};

Raster& raster() { static Raster r; return r; }
Shown& shown() { static Shown s; return s; }

bool usable(Raster& r) {
    if (!presenting.load(std::memory_order_relaxed) || !gdl::textures::hud_enabled.load()) return false;
    const uint64_t rev = gdl::textures::revision.load();
    if (rev != r.revision) {
        r.revision = rev;
        r.slots.clear();
        r.by_raw.clear();
        const auto idx = gdl::textures::index(true);
        r.pack = idx && !idx->files.empty();
    }
    return r.pack;
}

uint64_t fnv(const uint8_t* p, size_t n, uint64_t h = 1469598103934665603ull) {
    for (size_t i = 0; i < n; ++i) { h ^= p[i]; h *= 1099511628211ull; }
    return h;
}

// TMU 0's texture at its largest level (Voodoo 2 addressing: texBaseAddr << 3 names level 0, smaller levels follow).
struct Layout { uint32_t offset = 0, w = 0, h = 0, w0 = 0, h0 = 0, format = 0, bytes = 0; };
bool layout(const RasterTriangle& t, Layout& out) {
    // Split (odd/even) and multi-base levels are not read; tLOD bits 25/26 only reorder texture writes.
    if (t.tlod & ((1u << 19) | (1u << 24))) return false;
    const uint32_t lodmin = (t.tlod & 0x3F) >> 2, aspect = (t.tlod >> 21) & 3;
    const bool s_wider = (t.tlod >> 20) & 1;
    if (lodmin > 8) return false;
    out.format = (t.texture_mode >> 8) & 15;
    if (out.format == 5 || out.format == 6 || out.format == 14) return false;   // palette formats: palette not in memory
    const uint32_t bpp = out.format >= 8 ? 2 : 1;
    out.w0 = s_wider ? 256 : 256 >> aspect;
    out.h0 = s_wider ? 256 >> aspect : 256;
    uint64_t at = uint64_t(t.tex_base & 0x7FFFF) << 3;
    for (uint32_t l = 0; l < lodmin; ++l) at += uint64_t(std::max(1u, out.w0 >> l)) * std::max(1u, out.h0 >> l) * bpp;
    out.w = std::max(1u, out.w0 >> lodmin);
    out.h = std::max(1u, out.h0 >> lodmin);
    out.bytes = out.w * out.h * bpp;
    // Addresses wrap at the end of texture memory (the rasteriser masks them): textures placed near the top whose
    // virtual level 0 lies beyond it are read across the wrap.
    if (!t.tmem_size || (t.tmem_size & (t.tmem_size - 1)) || out.bytes > t.tmem_size) return false;
    out.offset = uint32_t(at & (t.tmem_size - 1));
    return true;
}

std::shared_ptr<Entry> texture(Raster& r, const RasterTriangle& t, Layout& lay) {
    if (!layout(t, lay)) return nullptr;
    const bool yiq = lay.format == 1 || lay.format == 9;
    uint64_t sk = fnv(reinterpret_cast<const uint8_t*>(&t.tex_base), 4, 1469598103934665603ull ^ t.tmu);
    sk = fnv(reinterpret_cast<const uint8_t*>(&t.tlod), 4, sk);
    sk = fnv(reinterpret_cast<const uint8_t*>(&lay.format), 4, sk);
    if (yiq) sk = fnv(reinterpret_cast<const uint8_t*>(t.ncc), 48, sk);
    Slot& slot = r.slots[sk];
    if (slot.entry && slot.writes == t.texture_writes) return slot.entry;
    const uint8_t* raw = t.tmem + lay.offset;
    std::vector<uint8_t> wrapped;
    if (lay.offset + lay.bytes > t.tmem_size) {
        const uint32_t first = t.tmem_size - lay.offset;
        wrapped.resize(lay.bytes);
        std::memcpy(wrapped.data(), raw, first);
        std::memcpy(wrapped.data() + first, t.tmem, lay.bytes - first);
        raw = wrapped.data();
    }
    uint64_t rh = fnv(raw, lay.bytes, sk);
    slot.writes = t.texture_writes;
    if (slot.entry && slot.raw_hash == rh) return slot.entry;
    slot.raw_hash = rh;
    if (const auto it = r.by_raw.find(rh); it != r.by_raw.end()) return slot.entry = it->second;
    std::vector<uint8_t> rgba;
    if (!gdl::scene::decode_texels(raw, size_t(lay.w) * lay.h, lay.format, yiq ? t.ncc : nullptr, rgba) ||
        rgba.size() < size_t(lay.w) * lay.h * 4) {
        slot.entry = nullptr;
        return nullptr;
    }
    auto e = std::make_shared<Entry>();
    e->w = uint16_t(lay.w);
    e->h = uint16_t(lay.h);
    e->rgba = std::move(rgba);
    const auto idx = gdl::textures::index(true);
    e->in_pack = idx && idx->files.count(gdl::textures::identity(e->rgba.data(), e->w, e->h)) != 0;
    static const bool trace = std::getenv("GDL_HUD_OVERLAY_TRACE") != nullptr;
    if (trace)
        std::fprintf(stderr, "HUD overlay texture: tmu %u base %05x tlod %08x mode %08x %ux%u fmt %u %s %s\n", t.tmu, t.tex_base,
                     t.tlod, t.texture_mode, lay.w, lay.h, lay.format,
                     gdl::textures::identity(e->rgba.data(), e->w, e->h).c_str(), e->in_pack ? "pack" : "-");
    if (e->in_pack) r.loader.push(e);
    else e->hd.store(2, std::memory_order_release);
    if (r.by_raw.size() > 4096) r.by_raw.clear();
    r.by_raw.emplace(rh, e);
    return slot.entry = e;
}

bool on_triangle(const RasterTriangle& t) {
    Raster& r = raster();
    if (!usable(r)) return false;
    // GDL_HUD_OVERLAY_TRACE: a triangle the frame's overlay leaves to the rasteriser (drawn under the overlay).
    auto reject = [&](const char* why) {
        static const bool trace = std::getenv("GDL_HUD_OVERLAY_TRACE") != nullptr;
        if (trace && r.taking) {
            static std::unordered_map<std::string, int> seen;
            char line[200];
            std::snprintf(line, sizeof line, "%s cp %08x am %08x fbz %08x tm %08x tlod %08x base %05x tmu %u", why, t.fbz_color_path,
                          t.alpha_mode, t.fbz_mode, t.texture_mode, t.tlod, t.tex_base, t.tmu);
            if (seen[line]++ == 0) std::fprintf(stderr, "HUD overlay leaves: %s (%.1f,%.1f %.1f,%.1f %.1f,%.1f)\n", line,
                                                t.x[0], t.y[0], t.x[1], t.y[1], t.x[2], t.y[2]);
        }
        return false;
    };
    // Screen-aligned textured triangles only: what MBDrawBlit emits (one 1/w, edges along x and y).
    if (t.oow[0] != t.oow[1] || t.oow[1] != t.oow[2] || !(t.oow[0] > 0.0f)) return reject("w");
    const int same_x = (t.x[0] == t.x[1]) + (t.x[1] == t.x[2]) + (t.x[0] == t.x[2]);
    const int same_y = (t.y[0] == t.y[1]) + (t.y[1] == t.y[2]) + (t.y[0] == t.y[2]);
    if (same_x != 1 || same_y != 1) return reject("shape");
    if (!(t.fbz_color_path & (1u << 27))) return reject("untextured");   // texture mapping off
    if ((t.fbz_color_path & 3) != 1) return reject("rgb select");         // rgb "other" is not the texture
    if (t.fbz_mode & 2) return reject("chroma");                      // chroma key: not represented by the pack's alpha
    Blend blend = Blend::none;
    if (t.alpha_mode & 0x10) {
        const uint32_t src = (t.alpha_mode >> 8) & 15, dst = (t.alpha_mode >> 12) & 15;
        if (src == 1 && dst == 5) blend = Blend::alpha;
        else if (src == 1 && dst == 4) blend = Blend::add;
        else if (src == 4 && dst == 0) blend = Blend::none;
        else return reject("blend");
    }
    Layout lay;
    const auto entry = texture(r, t, lay);
    if (!entry) return reject("texture");
    if (!r.taking && !entry->in_pack) return false;
    if (!r.taking) {
        r.taking = true;
        static bool told = false;
        if (!told) { told = true; std::fprintf(stderr, "HD HUD overlay active on the arcade renderer\n"); }
    }
    // Colour: texture x colour0 (cc_localselect) or the texture alone; alpha: texture x colour0, or a constant from
    // a zeroed "other" (fbzColorPath bit 17) and the output inversion (bit 25): 0 -> nothing visible, 1 -> opaque.
    Tri tri;
    tri.tex = entry;
    const bool c0 = (t.fbz_color_path >> 4) & 1;
    tri.colour[0] = c0 ? float((t.color0 >> 16) & 0xFF) / 255.0f : 1.0f;
    tri.colour[1] = c0 ? float((t.color0 >> 8) & 0xFF) / 255.0f : 1.0f;
    tri.colour[2] = c0 ? float(t.color0 & 0xFF) / 255.0f : 1.0f;
    float alpha = float(t.color0 >> 24) / 255.0f;
    if (t.fbz_color_path & (1u << 17)) {
        if (!(t.fbz_color_path & (1u << 25))) return true;   // alpha zero: blended away, nothing to draw
        alpha = 1.0f;
        if (blend == Blend::alpha) blend = Blend::none;
    }
    tri.colour[3] = alpha;
    tri.blend = blend;
    const bool flip = (t.fbz_mode >> 17) & 1;
    for (int i = 0; i < 3; ++i) {
        tri.x[i] = t.x[i];
        tri.y[i] = flip ? float(t.yorigin + 1) - t.y[i] : t.y[i];
        tri.u[i] = t.sow[i] / t.oow[i] / float(lay.w0);
        tri.v[i] = t.tow[i] / t.oow[i] / float(lay.h0);
    }
    r.frame.push_back(std::move(tri));
    return true;
}

void on_swap() {
    Raster& r = raster();
    r.taking = false;
    // GDL_HUD_OVERLAY_DUMP=N: list every N-th frame's overlay (diagnostic).
    static const unsigned dump_every = [] { const char* v = std::getenv("GDL_HUD_OVERLAY_DUMP"); return v ? unsigned(std::atoi(v)) : 0u; }();
    static unsigned swaps = 0;
    if (dump_every && ++swaps % dump_every == 0 && !r.frame.empty()) {
        std::fprintf(stderr, "HUD overlay frame %u: %zu triangles\n", swaps, r.frame.size());
        for (const Tri& t : r.frame)
            std::fprintf(stderr, "  %3ux%-3u %s x %.1f..%.1f y %.1f..%.1f u %.3f..%.3f v %.3f..%.3f c %.2f %.2f %.2f %.2f b %d\n", t.tex->w,
                         t.tex->h, gdl::textures::identity(t.tex->rgba.data(), t.tex->w, t.tex->h).c_str(),
                         std::min({t.x[0], t.x[1], t.x[2]}), std::max({t.x[0], t.x[1], t.x[2]}), std::min({t.y[0], t.y[1], t.y[2]}),
                         std::max({t.y[0], t.y[1], t.y[2]}), std::min({t.u[0], t.u[1], t.u[2]}), std::max({t.u[0], t.u[1], t.u[2]}),
                         std::min({t.v[0], t.v[1], t.v[2]}), std::max({t.v[0], t.v[1], t.v[2]}), t.colour[0], t.colour[1], t.colour[2],
                         t.colour[3], int(t.blend));
    }
    Shown& s = shown();
    std::lock_guard lock(s.mutex);
    if (r.frame.empty() && s.tris.empty()) return;
    s.tris.swap(r.frame);
    r.frame.clear();
    ++s.version;
}

struct DrawCache {
    SDL_Renderer* renderer = nullptr;
    struct Tex { std::shared_ptr<Entry> entry; SDL_Texture* texture = nullptr; bool hd = false; uint64_t used = 0; };
    std::unordered_map<const Entry*, Tex> textures;
    uint64_t tick = 0, version = 0;
    std::vector<Tri> tris;
};
DrawCache& cache() { static DrawCache c; return c; }

SDL_Texture* texture_for(DrawCache& c, const std::shared_ptr<Entry>& e) {
    auto& t = c.textures[e.get()];
    const bool hd = e->hd.load(std::memory_order_acquire) == 1;
    t.used = c.tick;
    if (t.texture && t.hd == hd) return t.texture;
    if (t.texture) SDL_DestroyTexture(t.texture);
    const int w = hd ? int(e->w * e->scale) : e->w, h = hd ? int(e->h * e->scale) : e->h;
    t.texture = SDL_CreateTexture(c.renderer, SDL_PIXELFORMAT_RGBA32, SDL_TEXTUREACCESS_STATIC, w, h);
    if (t.texture) {
        SDL_UpdateTexture(t.texture, nullptr, hd ? e->hd_rgba.data() : e->rgba.data(), w * 4);
        SDL_SetTextureScaleMode(t.texture, SDL_SCALEMODE_LINEAR);
    }
    t.entry = e;
    t.hd = hd;
    return t.texture;
}

void draw(SDL_Renderer* renderer, float dx, float dy, float dw, float dh, int frame_w, int frame_h) {
    if (!presenting.load(std::memory_order_relaxed)) return;
    DrawCache& c = cache();
    if (c.renderer != renderer) {   // a new renderer: the old one's textures went with it
        c.textures.clear();
        c.renderer = renderer;
        device_reset.store(false, std::memory_order_relaxed);
    } else if (device_reset.exchange(false, std::memory_order_relaxed)) {   // same renderer, device reset: recreate
        for (auto& item : c.textures) if (item.second.texture) SDL_DestroyTexture(item.second.texture);
        c.textures.clear();
    }
    ++c.tick;
    {
        Shown& s = shown();
        std::lock_guard lock(s.mutex);
        if (s.version != c.version) { c.tris = s.tris; c.version = s.version; }
    }
    if (c.tris.empty() || dw <= 0 || dh <= 0 || frame_w <= 0 || frame_h <= 0) return;
    SDL_Rect old_clip{};
    const bool had_clip = SDL_RenderClipEnabled(renderer);
    if (had_clip) SDL_GetRenderClipRect(renderer, &old_clip);
    const SDL_Rect clip{int(dx), int(dy), int(dw + 0.5f), int(dh + 0.5f)};
    SDL_SetRenderClipRect(renderer, &clip);
    const float sx = dw / float(frame_w), sy = dh / float(frame_h);
    for (const Tri& t : c.tris) {
        SDL_Texture* tex = texture_for(c, t.tex);
        if (!tex) continue;
        SDL_SetTextureBlendMode(tex, t.blend == Blend::none ? SDL_BLENDMODE_NONE
                                     : t.blend == Blend::add ? SDL_BLENDMODE_ADD : SDL_BLENDMODE_BLEND);
        SDL_Vertex v[3];
        for (int i = 0; i < 3; ++i) {
            v[i].position = {dx + t.x[i] * sx, dy + t.y[i] * sy};
            v[i].color = {t.colour[0], t.colour[1], t.colour[2], t.colour[3]};
            v[i].tex_coord = {t.u[i], t.v[i]};
        }
        SDL_RenderGeometry(renderer, tex, v, 3, nullptr, 0);
    }
    SDL_SetRenderClipRect(renderer, had_clip ? &old_clip : nullptr);
    if ((c.tick & 255) == 0)   // textures not drawn for about a minute go
        for (auto it = c.textures.begin(); it != c.textures.end();) {
            if (c.tick - it->second.used > 3600) { if (it->second.texture) SDL_DestroyTexture(it->second.texture); it = c.textures.erase(it); }
            else ++it;
        }
}

struct Install {
    Install() {
        const char* v = std::getenv("GDL_HUD_OVERLAY");
        if (v && std::string(v) == "0") return;
        raster_triangle_hook = &on_triangle;
        raster_swap_hook = &on_swap;
        draw_hook = &draw;
    }
} install;

} // namespace
} // namespace gdl::hud_overlay
