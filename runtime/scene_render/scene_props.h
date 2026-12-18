#pragma once
// 3D pickup models (`pickup_models` setting, GDL_SCENE_PROPS=0|1; docs/NEXTGEN_OPTIONS_props.md).
//
// The arcade draws keys, food and power-ups as small camera-facing cards (mesh type 9, two triangles, node type 2 under
// the item's type-10 node). With this option the card of an item whose type name has a model in the pack is drawn as a
// textured 3D model instead: same world position, same visibility, fade and draw order as the card, size fitted to the
// card, turning about the vertical axis in step with the card's own flipbook (flip_turn). The model is an ordinary opaque mesh of the scene renderer, so it is lit by
// the game's shading, the PBR material path (its maps come from a GDLMAT pack keyed by the content hash of the model's
// own albedo), and it enters the ray-traced / path-traced scene like any other object. Nothing of the game changes:
// pickup logic, item positions and the card's own state are untouched; with the option off the card is drawn as before.
//
// Pack "GDLPROP1" (little endian; written by tools/props3d/pack_props.py, all models are our own procedural art):
//   header   char magic[8] = "GDLPROP1", u32 version = 1 or 2, u32 count
//   per prop u32 name_count, char names[name_count][16] (item type names, +0x28 of the item type record),
//            float fit (model height / card height), float spin (radians per second, 0 = still), float lift (card
//            heights the model's base sits above the card's bottom edge), u32 flags,
//            u32 vertex_count, u32 index_count, vertex_count x 8 floats (x, y up, z, normal x, y, z, u, v; v down the image),
//            index_count x u32 (counter-clockwise from outside), u32 width, u32 height, width*height RGBA8 albedo
//            (version 2: u32 bytes, then a lossless WebP of the same width x height RGBA8 albedo, decoded bit-exact at load;
//            needs GDL_TEXTURE_WEBP, runtime/import/texture_webp.cmake)
// Header-only, no Direct3D (the unit test and the packer's checks can read it).
#include "../scene/scene_geometry.h"
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <memory>
#include <mutex>
#include <string>
#include <system_error>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <vector>
#if defined(GDL_TEXTURE_WEBP)
#include "webp/decode.h"
#endif

namespace gdl::scene_render {

constexpr uint32_t kPropTextureBase = 0xFFF00000u;      // texture id of prop i's albedo: kPropTextureBase | i
// PropModel::flags
constexpr uint32_t kPropCard = 1;         // replaces the item's camera-facing card (mesh type 9, <= 4 triangles)
constexpr uint32_t kPropIconMesh = 2;     // replaces the item's own 3D icon mesh (mesh type 11, > 4 triangles)
constexpr uint32_t kPropGameYaw = 4;      // turns with the replaced draw's own yaw (the game spins it) instead of its own spin
constexpr uint32_t kPropTurnBack = 8;     // a flipbook card whose pictures turn the other way round (the realm boss keys: near side to the picture's right)
constexpr uint32_t kPropRock = 64;        // swings about facing the camera (flat models: never edge-on) instead of turning right round (cards with a flipbook turn with it instead)
constexpr uint32_t kPropGrow = 16;        // the model swells from small to full size in a loop (growth potion)
constexpr uint32_t kPropShrink = 32;      // ... dwindles from full size to small (shrink potion)
constexpr uint32_t kPropFitBox = 128;     // icon-mesh models: fitted into the replaced meshes' height AND width (heaps, crossbow), not height alone
constexpr uint32_t kPropKeep = 256;       // the replaced draw is drawn as well, after the model (it also holds an effect: the blue potion's arcs)
constexpr uint32_t kPropBigCard = 512;    // replaces a camera-facing type-9 mesh of more than four triangles (the blue potion's bulged card)
// Part records (round 2): a record replaces ONE particular draw of its item, picked by its triangle count (prop_part_tris,
// flags bits 16..23; any mesh type), and follows that draw's own transform every frame, so whatever the game does to the
// draw (spin, tumble, scale pulses) the model does too. An item may have several part records (TURBOPUP: its gem and
// two cups); among draws with the same triangle count the k-th draw (by node address) takes the k-th such record, and
// a further draw with that count is hidden (the reflective armour's front plate) unless a record of that count keeps its
// draw (kPropKeep). Flags bits 24..27 name the draw explicitly (prop_part_index). Draws with other counts stay as they are
// (the crossbow's glowing bolt, the shadow cards).
constexpr uint32_t kPropPart = 1024;
constexpr uint32_t kPropWorld = 4096;     // the record is for a world item of class 2 / 10 (barrels, chests), not a pickup (class 1); the match rules are the same
constexpr uint32_t kPropPartBox = 2048;   // part: the model's bounds are mapped onto the draw's bounds axis by axis (fit scales about their centre);
                                          // without it: uniform, fit x the draw's height (its width when it is flat), on the bottom centre + lift
inline uint32_t prop_part_tris(uint32_t flags) { return (flags >> 16) & 0xFFu; }
inline uint32_t prop_part_index(uint32_t flags) { return (flags >> 24) & 0xFu; }   // part: take the n-th draw of that count (1-based; 0 = in record order)
inline float prop_pulse(uint32_t flags, float time) {
    if (!(flags & (kPropGrow | kPropShrink))) return 1.0f;
    const float u = time / 1.6f - std::floor(time / 1.6f);
    return (flags & kPropGrow) ? 0.4f + 0.6f * u : 1.0f - 0.6f * u;
}
inline bool is_prop_texture(uint32_t tid) { return (tid & 0xFFF00000u) == kPropTextureBase; }

struct PropModel {
    std::vector<std::string> names;
    float fit = 1.0f, spin = 0.0f, lift = 0.0f;
    float width = 1.0f;                  // turning diameter of the normalised mesh (its height is 1)
    float half_x = 0.5f, half_z = 0.5f;  // half extents of the normalised mesh along x and z (part records)
    uint32_t flags = 0;
    gdl::scene::Mesh mesh;               // object space, normalised: height 1, base at y = 0, centred on the vertical axis
    uint32_t tex_w = 0, tex_h = 0;
    std::vector<uint8_t> albedo;         // RGBA8
};

class PropLibrary {
public:
    bool open(const std::string& file, std::string* why = nullptr) {
        return load_pack(file, true, why);
    }
    bool append(const std::string& file, std::string* why = nullptr) {
        return load_pack(file, false, why);
    }
private:
    struct CachedPack {
        std::string canonical_path;
        uint64_t file_size = 0;
        int64_t mtime = 0;
        size_t base_index = 0;
        std::vector<std::shared_ptr<const PropModel>> models;
    };
    struct PackCache {
        std::mutex mutex;
        std::vector<CachedPack> entries;
    };
    static PackCache& pack_cache() {
        static PackCache cache;
        return cache;
    }
    void append_models(const std::vector<std::shared_ptr<const PropModel>>& batch) {
        models_.reserve(models_.size() + batch.size());
        for (const auto& m : batch) {
            const size_t idx = models_.size();
            for (const std::string& n : m->names) {
                by_name_.emplace(n, idx);
                if (m->flags & kPropPart) parts_by_name_[n].push_back(m.get());
            }
            models_.push_back(m);
        }
    }
    static std::filesystem::path path_from_utf8(const std::string& s) {
#if defined(__cpp_char8_t)
        return std::filesystem::path(std::u8string(reinterpret_cast<const char8_t*>(s.data()), s.size()));
#else
        return std::filesystem::u8path(s);
#endif
    }
    static std::string utf8_from_path(const std::filesystem::path& p) {
        const auto u8 = p.u8string();
        return std::string(reinterpret_cast<const char*>(u8.data()), u8.size());
    }
    bool load_pack(const std::string& file, bool clear_existing, std::string* why) {
        if (clear_existing) { models_.clear(); by_name_.clear(); parts_by_name_.clear(); }
        const size_t base_index = models_.size();
        const auto fspath = path_from_utf8(file);
        std::error_code ec_canon, ec_size, ec_time;
        const auto canon = std::filesystem::weakly_canonical(fspath, ec_canon);
        const std::string key_path = utf8_from_path(ec_canon ? fspath.lexically_normal() : canon);
        const uint64_t fsize = std::filesystem::file_size(fspath, ec_size);
        const auto ftime = std::filesystem::last_write_time(fspath, ec_time);
        const bool can_cache = !ec_size && !ec_time;
        const int64_t mtime = can_cache ? static_cast<int64_t>(ftime.time_since_epoch().count()) : 0;

        if (can_cache) {
            auto& cache = pack_cache();
            std::lock_guard<std::mutex> lock(cache.mutex);
            for (const auto& e : cache.entries) {
                if (e.base_index == base_index && e.file_size == fsize && e.mtime == mtime &&
                    e.canonical_path == key_path) {
                    append_models(e.models);
                    if (clear_existing || file_.empty()) file_ = file;
                    return true;
                }
            }
        }

        std::ifstream in(fspath, std::ios::binary);
        if (!in) return fail(why, "cannot open " + file);
        char magic[8]; uint32_t version = 0, count = 0;
        in.read(magic, 8); rd(in, version); rd(in, count);
        if (!in || std::memcmp(magic, "GDLPROP1", 8) != 0 || (version != 1 && version != 2) || count > 256) return fail(why, "not a GDLPROP1 pack");

        struct RawRecord {
            std::vector<std::string> names;
            float fit = 1.0f, spin = 0.0f, lift = 0.0f;
            uint32_t flags = 0;
            uint32_t nv = 0, ni = 0;
            std::vector<float> v;
            std::vector<uint32_t> idx;
            uint32_t tex_w = 0, tex_h = 0;
            std::vector<uint8_t> raw_tex;
        };
        std::vector<RawRecord> raw(count);
        for (uint32_t p = 0; p < count; ++p) {
            RawRecord& r = raw[p];
            uint32_t names = 0; rd(in, names);
            if (!in || names == 0 || names > 32) return fail(why, "bad prop record");
            r.names.reserve(names);
            for (uint32_t k = 0; k < names; ++k) {
                char n[17] = {}; in.read(n, 16);
                r.names.emplace_back(n);
            }
            rd(in, r.fit); rd(in, r.spin); rd(in, r.lift); rd(in, r.flags); rd(in, r.nv); rd(in, r.ni);
            if (!in || r.nv == 0 || r.nv > 200000 || r.ni == 0 || r.ni % 3 || r.ni > 600000) return fail(why, "bad prop mesh");
            r.v.resize(static_cast<size_t>(r.nv) * 8);
            r.idx.resize(r.ni);
            in.read(reinterpret_cast<char*>(r.v.data()), static_cast<std::streamsize>(r.v.size() * 4));
            in.read(reinterpret_cast<char*>(r.idx.data()), static_cast<std::streamsize>(r.idx.size() * 4));
            // every triangle index must name a vertex of this prop: the renderer and the bounds code index pos[] with them
            if (in && std::any_of(r.idx.begin(), r.idx.end(), [nv = r.nv](uint32_t i) { return i >= nv; })) return fail(why, "bad prop index");
            rd(in, r.tex_w); rd(in, r.tex_h);
            if (!in || r.tex_w == 0 || r.tex_h == 0 || r.tex_w > 4096 || r.tex_h > 4096) return fail(why, "bad prop texture");
            const size_t rgba_bytes = static_cast<size_t>(r.tex_w) * r.tex_h * 4;
            if (version == 1) {
                r.raw_tex.resize(rgba_bytes);
                in.read(reinterpret_cast<char*>(r.raw_tex.data()), static_cast<std::streamsize>(r.raw_tex.size()));
            } else {
                uint32_t bytes = 0; rd(in, bytes);
                if (!in || bytes == 0 || bytes > rgba_bytes + 4096) return fail(why, "bad prop texture");
                r.raw_tex.resize(bytes);
                in.read(reinterpret_cast<char*>(r.raw_tex.data()), bytes);
            }
            if (!in) return fail(why, "truncated prop pack");
        }

        std::vector<std::shared_ptr<const PropModel>> decoded(count);
        std::atomic<uint32_t> next_idx{0};
        std::atomic<bool> failed{false};
        std::mutex err_mutex;
        std::string err_msg;
        auto set_error = [&](const char* msg) {
            std::lock_guard<std::mutex> lock(err_mutex);
            if (err_msg.empty()) err_msg = msg;
            failed.store(true, std::memory_order_relaxed);
        };
        auto worker = [&]() {
            while (!failed.load(std::memory_order_relaxed)) {
                const uint32_t p = next_idx.fetch_add(1, std::memory_order_relaxed);
                if (p >= count) break;
                RawRecord& r = raw[p];
                auto m = std::make_shared<PropModel>();
                m->names = std::move(r.names);
                m->fit = r.fit; m->spin = r.spin; m->lift = r.lift; m->flags = r.flags;
                m->tex_w = r.tex_w; m->tex_h = r.tex_h;
                if (version == 1) {
                    m->albedo = std::move(r.raw_tex);
                } else {
                    m->albedo.resize(static_cast<size_t>(m->tex_w) * m->tex_h * 4);
#if defined(GDL_TEXTURE_WEBP)
                    int iw = 0, ih = 0;
                    if (!WebPGetInfo(r.raw_tex.data(), r.raw_tex.size(), &iw, &ih) || static_cast<uint32_t>(iw) != m->tex_w ||
                        static_cast<uint32_t>(ih) != m->tex_h ||
                        !WebPDecodeRGBAInto(r.raw_tex.data(), r.raw_tex.size(), m->albedo.data(), m->albedo.size(), static_cast<int>(m->tex_w * 4))) {
                        set_error("bad prop texture WebP");
                        return;
                    }
#else
                    set_error("prop pack version 2 needs WebP support (GDL_TEXTURE_WEBP)");
                    return;
#endif
                    std::vector<uint8_t>().swap(r.raw_tex);
                }
                build_mesh(*m, r.v, r.idx, static_cast<uint32_t>(base_index + p));
                std::vector<float>().swap(r.v);
                std::vector<uint32_t>().swap(r.idx);
                decoded[p] = std::move(m);
            }
        };

        if (count > 0) {
            const unsigned hw = std::thread::hardware_concurrency();
            const unsigned workers = std::min<unsigned>({count, 8u, hw ? hw : 4u});
            std::vector<std::thread> threads;
            if (workers > 1) {
                threads.reserve(workers - 1);
                for (unsigned t = 1; t < workers; ++t) threads.emplace_back(worker);
            }
            worker();
            for (auto& t : threads) t.join();
        }
        if (failed.load(std::memory_order_relaxed)) return fail(why, err_msg);

        if (can_cache) {
            auto& cache = pack_cache();
            std::lock_guard<std::mutex> lock(cache.mutex);
            cache.entries.erase(std::remove_if(cache.entries.begin(), cache.entries.end(), [&](const CachedPack& e) {
                return e.base_index == base_index && e.canonical_path == key_path;
            }), cache.entries.end());
            if (cache.entries.size() >= 8) cache.entries.erase(cache.entries.begin());
            cache.entries.push_back({key_path, fsize, mtime, base_index, decoded});
        }

        append_models(decoded);
        if (clear_existing || file_.empty()) file_ = file;
        return true;
    }
public:
    static constexpr float kPropLean = 0.7f;      // a card model leans back from the camera by this share of the camera's elevation (prop_world)
    size_t size() const { return models_.size(); }
    const std::string& file() const { return file_; }
    const PropModel* model(size_t i) const { return i < models_.size() ? models_[i].get() : nullptr; }
    const PropModel* by_name(const char* name) const {
        auto it = by_name_.find(name);
        return it == by_name_.end() ? nullptr : models_[it->second].get();
    }

    // A record named NAME@X (X = the realm's pack letter, A = realm 1) is used for item NAME in that realm only, before a
    // plain NAME record: the realm boss keys (BOSSKEY) are a different key in every realm (items/levelA5 .. K5 flipbooks).
    const PropModel* by_realm(const char* name, uint32_t realm) const {
        if (realm >= 1 && realm <= 26) {
            char v[24];
            std::snprintf(v, sizeof v, "%.16s@%c", name, static_cast<char>('A' + realm - 1));
            if (const PropModel* m = by_name(v)) return m;
        }
        return by_name(name);
    }
    // Per frame: every node of an item with a model -> (model, item node), from the item array (docs/game_state_map.md
    // section 3). The item's draws hang below its type-10 node: item -> holder (type 2) -> card / icon meshes, possibly
    // deeper (the hammer icon's head and handle are separate nodes), so the whole subtree is entered.
    template <class Ram> void scan_items(const Ram& ram, float game_time = -1.0f) {
        nodes_.clear(); icons_.clear(); cards_.clear(); inv_.clear(); part_draws_.clear(); part_items_.clear(); part_of_.clear();
        item_roots_.clear(); flips_.clear();
        if (models_.empty()) return;
        if (game_time >= 0.0f) {
            if (last_scan_time_ >= 0.0f && (game_time < last_scan_time_ - 0.05f || game_time - last_scan_time_ > 5.0f)) {
                spawn_times_.clear();
                has_scanned_ = false;
            }
            last_scan_time_ = game_time;
        }
        scan_flips(ram);
        const uint32_t base = ram.u32(0x8021CDA8u);
        const int32_t n = static_cast<int32_t>(ram.u32(0x8021CDA0u));
        const uint32_t realm = ram.u32(0x8021CE90u);                   // 1 = A (castle) .. 11 = K (sky); per-realm records: NAME@<letter>
        if (n <= 0 || n > 4096 || !ram.ok(base, static_cast<uint32_t>(n) * 0xD8u)) return;
        struct PendingItem {
            uint32_t node = 0;
            uint32_t cls = 0;
            const PropModel* m = nullptr;
            const std::vector<const PropModel*>* parts = nullptr;
        };
        std::vector<PendingItem> pending;
        pending.reserve(static_cast<size_t>(n));
        for (int32_t i = 0; i < n; ++i) {
            const uint32_t it = base + static_cast<uint32_t>(i) * 0xD8u;
            const uint16_t item_flags = ram.u16(it + 0xACu);
            if (static_cast<int16_t>(item_flags) == -1) continue;
            const uint32_t info = ram.u32(it), node = ram.u32(it + 4);
            if (!node || !ram.ok(node, 0x24u) || !ram.ok(info, 0x38u)) continue;
            item_roots_.insert(node);
            const uint32_t cls = ram.u32(info);
            char name[17] = {};
            for (unsigned k = 0; k < 16; ++k) name[k] = static_cast<char>(ram.u8(info + 0x28u + k));
            const PropModel* m = by_realm(name, realm);
            // class 1: pickups (keys, food, potions, power-ups, treasure); class 2 / 10: barrels and chests (records with kPropWorld;
            // the inventory log lists them too)
            const bool world = (cls == 2 || cls == 10) && ((m && (m->flags & kPropWorld)) || log_level() >= 2);
            if (cls != 1 && !world) continue;
            if (cls != 1 && m && !(m->flags & kPropWorld)) m = nullptr;
            if (cls == 1 && game_time >= 0.0f) {
                const bool from_container = ram.u32(it + 0xD0u) != 0 || ram.u8(it + 0xB3u) != 0xFFu;
                spawn_times_.try_emplace(node, (has_scanned_ && from_container) ? game_time : -1.0f);
            }
            if (log_level() >= 2) {                                    // inventory: every pickup item, with or without a model
                inv_[node] = name;
                enter_inv(ram, ram.u32(node + 0x1Cu), name, 0);
            }
            // Destructible world props replaced as a single icon mesh (barrels: BAROBJ, BAREXP, BARPOI): once hit/broken
            // (flags bit 0 set by ItemDamage, or ITEM_STATE +0xB0 / ITEM_WANT +0xB2 > 0), stop replacing them so the
            // arcade's own shattering pieces play out instead of fitting an intact 3D barrel to the collapsing debris.
            // Part-based world props (chests: kPropPart) stay replaced so their articulated lids open normally.
            if (m && (m->flags & (kPropWorld | kPropIconMesh)) == (kPropWorld | kPropIconMesh)) {
                const int8_t state = static_cast<int8_t>(ram.u8(it + 0xB0u));
                const int8_t want = static_cast<int8_t>(ram.u8(it + 0xB2u));
                if ((item_flags & 1u) != 0 || state > 0 || want > 0) m = nullptr;
            }
            if (!m) continue;
            auto pn = parts_by_name_.find(name);
            pending.push_back({node, cls, m, pn != parts_by_name_.end() ? &pn->second : nullptr});
        }
        // Enter world props (chests/barrels) first, then pickups (class 1), and never descend into another item's root node:
        // a pickup spawned inside a chest's holder node (+0xCC) keeps its own 3D model regardless of item-slot order.
        for (int pass = 0; pass < 2; ++pass) {
            for (const PendingItem& p : pending) {
                if ((p.cls == 1) != (pass == 1)) continue;
                nodes_[p.node] = {p.m, p.node};
                enter(ram, ram.u32(p.node + 0x1Cu), p.m, p.node, 0);
                if (p.parts) part_items_[p.node] = p.parts;
            }
        }
        if (game_time >= 0.0f) {
            for (auto it = spawn_times_.begin(); it != spawn_times_.end();) {
                if (!item_roots_.count(it->first)) it = spawn_times_.erase(it);
                else ++it;
            }
            has_scanned_ = true;
        }
        if (log_level() == 1) std::fprintf(stderr, "props: %d items, %zu nodes with a model\n", n, nodes_.size());
    }
    // Quick grow-in scale for container-released pickups that are not already scaled by the game's own MB_NODE_HAS_SCALE
    // opening animation (enemy_update.c item_pickup, which scales 0.2 -> 1.0 when the container has a NULL1 holder node).
    float pop_scale(const gdl::scene::SceneObject& o, float time) const {
        if (o.has_scale || time < 0.0f) return 1.0f;
        auto it = find(o);
        if (it == nodes_.end()) return 1.0f;
        auto st = spawn_times_.find(it->second.item);
        if (st == spawn_times_.end() || st->second < 0.0f) return 1.0f;
        constexpr float kPopDuration = 0.25f;
        const float dt = time - st->second;
        if (dt >= kPopDuration) return 1.0f;
        if (dt <= 0.0f) return 0.15f;
        const float u = dt / kPopDuration;
        const float ease = 1.0f - (1.0f - u) * (1.0f - u);
        return 0.15f + 0.85f * ease;
    }
    // The arcade's pickup cards are flipbooks: 15 pre-rendered pictures of the item turning once round (APPLE_, 3_KEYS_ ...
    // in /powerups), a free-running texture animation (AnimTexAnim; anim_tex.c AnimFileTexAnimsTick 0x8006F010) that every
    // `step` game ticks copies picture tex_base + current into the card's texture tex_target. flip_turn() gives the turns
    // the card's pictures have made, counted from the game tick (count x step ticks per turn) and kept in [0, kFlipCycles)
    // so a model turning at a fraction of that speed (kFlipSpeed) never jumps, and the turns per second: the model turns
    // at the picture rate times kFlipSpeed, all items of a type together, still while the game pauses (the tick stops).
    static constexpr float kFlipSpeed = 0.5f;     // the models turn at half the speed of the arcade's pictures (user, 2026-11-28)
    static constexpr uint32_t kFlipCycles = 2;    // 1 / kFlipSpeed: whole picture cycles per model turn
    bool flip_turn(const gdl::scene::Mesh& g, float& turn, float& rate) const {
        if (flips_.empty() || g.tris.empty()) return false;
        auto it = flips_.find(g.tris[0].tex);
        if (it == flips_.end()) return false;
        const Flip& f = it->second;
        const uint32_t period = static_cast<uint32_t>(f.count) * static_cast<uint32_t>(std::clamp(f.step, 1, 4096));   // ticks per picture cycle (step is a guest word: bounded so period * kFlipCycles cannot wrap to 0)
        turn = static_cast<float>(tick_ % (period * kFlipCycles)) / static_cast<float>(period);
        rate = dt_ > 0.0f ? 1.0f / (static_cast<float>(period) * dt_) : 0.0f;
        return true;
    }
    // A draw belongs to an item with a model when its parent node is the item or below it, or when the mesh hangs on the
    // item's own node (the treasure heaps).
    bool has_item(const gdl::scene::SceneObject& o) const { return find(o) != nodes_.end(); }
    // The carrier's replaced draw is drawn too (kPropKeep): in a ray-traced frame the model goes with the opaque draws
    // and the kept draw stays at its own place in the order.
    bool keeps(uint32_t node) const { return keep_.count(node) != 0; }
    bool any_carrier() const { return !carriers_.empty(); }
    // An effect card of an item whose other card carries a model (the red potion's flame, the yellow potion's sparkle):
    // returns the carrier card's height (0 = not one). The renderer moves such a card that far towards the camera, so the
    // solid model does not swallow the effect the arcade draws over the flat bottle.
    float effect_card(const gdl::scene::SceneObject& o, const gdl::scene::Mesh& g) const {
        auto it = find(o);
        if (it == nodes_.end() || g.mesh_type != 9) return 0.0f;
        const uint32_t fl = it->second.model->flags;
        auto c = cards_.find(it->second.item);
        if (c == cards_.end()) return 0.0f;
        if (c->second.node == o.node) return (fl & kPropKeep) ? c->second.h : 0.0f;      // the kept draw of the carrier itself
        return (g.tris.size() <= 4 && (fl & kPropCard)) ? c->second.h : 0.0f;
    }
    // The draw that carries an item's model (after finish()). Only it joins the opaque part of the draw order: the item's
    // other draws (shadow card, flame / sparkle cards) keep their own place and blending.
    bool carries(uint32_t node) const { return carriers_.count(node) != 0; }
    // GDL_SCENE_PROPS_LOG: 1 = item scan and matched draws, 2 = the inventory instead (note(): each distinct draw of every
    // pickup item type once: name, mesh type, triangles, billboard, world height, first texture, model or none)
    static int log_level() {
        static const int level = [] { const char* e = std::getenv("GDL_SCENE_PROPS_LOG"); return e ? std::max(1, std::atoi(e)) : 0; }();
        return level;
    }
    void note(const gdl::scene::SceneObject& o, const gdl::scene::Mesh& g) {
        auto it = inv_.find(o.parent);
        if (it == inv_.end()) it = inv_.find(o.node);
        if (it == inv_.end()) return;
        float lo = 1e30f, hi = -1e30f;
        for (size_t i = 0; i < g.vertex_count(); ++i) { lo = std::min(lo, g.pos[i * 3 + 1]); hi = std::max(hi, g.pos[i * 3 + 1]); }
        const auto& w = o.world;
        const float sy = std::sqrt(w[3] * w[3] + w[4] * w[4] + w[5] * w[5]);
        char key[200];
        std::snprintf(key, sizeof key, "%s type %d tris %zu bb %d/%d flags %08X h %.2f tex %08X model %s", it->second.c_str(), g.mesh_type,
                      g.tris.size(), o.billboard, o.billboard_applied, o.flags & 0xFF000000u, g.vertex_count() ? (hi - lo) * sy : 0.0f,
                      g.tris.empty() ? 0u : g.tris[0].tex & 0xFFFF0000u, by_name(it->second.c_str()) ? "yes" : "no");
        if (noted_.insert(key).second) std::fprintf(stderr, "props inventory: %s\n", key);
        else return;
        if (log_level() >= 3) {                                        // the draw's place, then its triangles: texture and corners (object space)
            std::fprintf(stderr, "props world: %s node %08X parent %08X x (%.2f %.2f %.2f) y (%.2f %.2f %.2f) z (%.2f %.2f %.2f) at (%.2f %.2f %.2f)\n", it->second.c_str(), o.node, o.parent,
                         w[0], w[1], w[2], w[3], w[4], w[5], w[6], w[7], w[8], w[9], w[10], w[11]);
            for (const auto& t : g.tris) {
                const float *a = &g.pos[t.i0 * 3], *b = &g.pos[t.i1 * 3], *c = &g.pos[t.i2 * 3];
                std::fprintf(stderr, "props tri: %s tex %08X (%.2f %.2f %.2f) (%.2f %.2f %.2f) (%.2f %.2f %.2f)\n", it->second.c_str(), t.tex,
                             a[0], a[1], a[2], b[0], b[1], b[2], c[0], c[1], c[2]);
            }
        }
    }

    // Draws of a model's item that it replaces (kPropCard: the two-triangle camera-facing card, mesh type 9 - keys,
    // food; kPropIconMesh: the item's own small 3D icon meshes, mesh type 11 with more than four triangles - power-up
    // icons, whose two-triangle type-11 shadow card stays).
    static bool replaces(const PropModel& m, const gdl::scene::SceneObject& o, const gdl::scene::Mesh& g) {
        if ((m.flags & kPropCard) && g.mesh_type == 9 && g.tris.size() <= 4) return true;
        if ((m.flags & kPropBigCard) && g.mesh_type == 9 && g.tris.size() > 4 && o.billboard_applied) return true;
        if (!(m.flags & kPropIconMesh) || g.mesh_type != 11 || g.tris.size() <= 4) return false;
        // a record for cards or icon meshes (items no level places at its start): card items lie on a flat 8-triangle type-11
        // shadow, which is not an icon mesh
        return !(m.flags & kPropCard) || !flat(g);
    }
    static bool flat(const gdl::scene::Mesh& g) {
        float lo[3] = {1e30f, 1e30f, 1e30f}, hi[3] = {-1e30f, -1e30f, -1e30f};
        for (size_t i = 0; i < g.vertex_count(); ++i)
            for (int k = 0; k < 3; ++k) { lo[k] = std::min(lo[k], g.pos[i * 3 + k]); hi[k] = std::max(hi[k], g.pos[i * 3 + k]); }
        return hi[1] - lo[1] <= 0.05f * std::max(hi[0] - lo[0], hi[2] - lo[2]);
    }
    // Icon meshes: one draw of the item carries the model, the others are hidden. gather() is called for every object of
    // the frame before drawing, finish() after: the carrier is the mesh with most triangles (then the lowest node), and
    // the bounds of all the item's icon meshes are measured in the carrier's own frame, so they do not change while the
    // game turns the icon. base = world point under the bounds' centre on their lowest side, height in world units.
    struct Icon {
        uint32_t carrier = 0; size_t tris = 0;
        std::vector<std::pair<std::array<float, 12>, const gdl::scene::Mesh*>> pieces;
        std::array<float, 12> cw{};
        float base[3] = {}, height = 0.0f, width = 0.0f, yaw = 0.0f;
    };
    void gather(const gdl::scene::SceneObject& o, const gdl::scene::Mesh& g) {
        auto it = find(o);
        if (it == nodes_.end()) return;
        if (auto pi = part_items_.find(it->second.item); pi != part_items_.end()) {
            // part records: every draw whose triangle count one of them selects (assigned in finish())
            for (const PropModel* p : *pi->second)
                if (prop_part_tris(p->flags) == g.tris.size()) { part_draws_[it->second.item].push_back({static_cast<uint32_t>(g.tris.size()), o.node}); break; }
            return;
        }
        if (!replaces(*it->second.model, o, g)) return;
        if (g.mesh_type == 9) {
            // Cards: an item can own several (the red potion carries a flame card above the bottle, the yellow potion a wide
            // glow card around it). The object is the lowest one, or among cards at one height (centres within 15 % of
            // their height) the smallest; it carries the model, the others are effects and are drawn as they are.
            float lo = 1e30f, hi = -1e30f, xl = 1e30f, xh = -1e30f;
            for (size_t i = 0; i < g.vertex_count(); ++i) {
                lo = std::min(lo, g.pos[i * 3 + 1]); hi = std::max(hi, g.pos[i * 3 + 1]);
                xl = std::min(xl, g.pos[i * 3]); xh = std::max(xh, g.pos[i * 3]);
            }
            const float y = o.world[10] + o.world[4] * 0.5f * (lo + hi);
            const float h = (hi - lo) * std::sqrt(o.world[3] * o.world[3] + o.world[4] * o.world[4] + o.world[5] * o.world[5]);
            const float area = (hi - lo) * (xh - xl);
            auto [c, fresh] = cards_.try_emplace(it->second.item, CardPick{o.node, y, h, area});
            if (!fresh) {
                const CardPick& b = c->second;
                const bool level = std::fabs(y - b.y) <= 0.15f * std::max(h, b.h);
                if (level ? (area < b.area - 1e-3f || (std::fabs(area - b.area) <= 1e-3f && o.node < b.node)) : y < b.y) c->second = {o.node, y, h, area};
            }
            return;
        }
        if (!(it->second.model->flags & kPropIconMesh)) return;
        Icon& ic = icons_[it->second.item];
        ic.pieces.push_back({o.world, &g});
        if (g.tris.size() > ic.tris || (g.tris.size() == ic.tris && (ic.carrier == 0 || o.node < ic.carrier))) {
            ic.tris = g.tris.size(); ic.carrier = o.node; ic.cw = o.world;
        }
    }
    void finish() {
        carriers_.clear(); keep_.clear();
        for (const auto& [item, c] : cards_) {
            auto n = nodes_.find(item);
            // a record for both cards and icon meshes (items no level places at its start, drawn either way): the icon
            // meshes win when the item has any; its cards then stay as they are
            if (n != nodes_.end() && (n->second.model->flags & kPropIconMesh) && icons_.count(item)) continue;
            carriers_.insert(c.node);
            if (n != nodes_.end() && (n->second.model->flags & kPropKeep)) keep_.insert(c.node);
        }
        for (auto& [item, draws] : part_draws_) {             // part records: which draw of a triangle count each record takes
            std::sort(draws.begin(), draws.end());
            const std::vector<const PropModel*>& recs = *part_items_[item];
            uint32_t count = ~0u; size_t k = 0;
            for (const auto& [tris, node] : draws) {
                if (tris != count) { count = tris; k = 0; }
                const PropModel* p = nullptr;                   // the record naming this draw (prop_part_index), else the next unnamed one
                bool keep_rest = false;
                for (size_t r = 0; r < recs.size() && !p; ++r)
                    if (prop_part_tris(recs[r]->flags) == tris && prop_part_index(recs[r]->flags) == k + 1) p = recs[r];
                for (size_t r = 0, seen = 0; r < recs.size(); ++r) {
                    if (prop_part_tris(recs[r]->flags) != tris) continue;
                    if (recs[r]->flags & kPropKeep) keep_rest = true;
                    if (!p && !prop_part_index(recs[r]->flags) && seen++ == k) p = recs[r];
                }
                ++k;
                // a draw of a selected count that no record takes: hidden (the reflective armour's front plate), unless a
                // record of that count keeps its draw (the halo: the model joins the arcade draws, it removes none)
                if (!p && keep_rest) continue;
                part_of_[node] = p;
                if (!p) continue;
                carriers_.insert(node);
                if (p->flags & kPropKeep) keep_.insert(node);
            }
        }
        for (const auto& [item, ic] : icons_) carriers_.insert(ic.carrier);
        for (auto& [item, ic] : icons_) {
            const auto& c = ic.cw;
            float ax[3][3], len[3];
            for (int k = 0; k < 3; ++k) {
                len[k] = std::sqrt(c[3 * k] * c[3 * k] + c[3 * k + 1] * c[3 * k + 1] + c[3 * k + 2] * c[3 * k + 2]);
                for (int j = 0; j < 3; ++j) ax[k][j] = len[k] > 0.0f ? c[3 * k + j] / len[k] : (j == k ? 1.0f : 0.0f);
            }
            float lo[3] = {1e30f, 1e30f, 1e30f}, hi[3] = {-1e30f, -1e30f, -1e30f};
            for (const auto& [w, g] : ic.pieces)
                for (size_t i = 0; i < g->vertex_count(); ++i) {
                    const float* p = &g->pos[i * 3];
                    float d[3];
                    for (int j = 0; j < 3; ++j) d[j] = w[j] * p[0] + w[3 + j] * p[1] + w[6 + j] * p[2] + w[9 + j] - c[9 + j];
                    for (int k = 0; k < 3; ++k) {
                        const float v = ax[k][0] * d[0] + ax[k][1] * d[1] + ax[k][2] * d[2];
                        lo[k] = std::min(lo[k], v); hi[k] = std::max(hi[k], v);
                    }
                }
            const float mid[3] = {0.5f * (lo[0] + hi[0]), lo[1], 0.5f * (lo[2] + hi[2])};
            for (int j = 0; j < 3; ++j) ic.base[j] = c[9 + j] + ax[0][j] * mid[0] + ax[1][j] * mid[1] + ax[2][j] * mid[2];
            ic.height = std::max(hi[1] - lo[1], 1e-3f);
            ic.width = std::max({hi[0] - lo[0], hi[2] - lo[2], 1e-3f});
            ic.yaw = std::atan2(-c[2], c[0]);
            ic.pieces.clear();
        }
    }
    // What to do with a draw: model to draw in its place (null = draw it as it is); hide = skip it (another draw of the
    // item carries the model). icon = the item's icon bounds when the model replaces icon meshes, else null.
    const PropModel* match(const gdl::scene::SceneObject& o, const gdl::scene::Mesh& g, bool& hide, const Icon*& icon) const {
        hide = false; icon = nullptr;
        auto it = find(o);
        if (it == nodes_.end()) return nullptr;
        const PropModel& m = *it->second.model;
        if (log_level() == 1) {
            float turn = 0.0f, rate = 0.0f;
            const bool fl = flip_turn(g, turn, rate);
            std::fprintf(stderr, "props: draw %08X of item %08X type %d tris %zu tex %08X flipbook %s %.3f turn %.3f/s\n", o.node,
                         it->second.item, g.mesh_type, g.tris.size(), g.tris.empty() ? 0u : g.tris[0].tex, fl ? "yes" : "no", turn, rate);
        }
        if (part_items_.count(it->second.item)) {
            auto p = part_of_.find(o.node);
            if (p == part_of_.end()) return nullptr;            // not a selected part (shadow, the crossbow's bolt): as it is
            if (!p->second) hide = true;                        // a further draw of a selected count
            return p->second;
        }
        if (!replaces(m, o, g)) return nullptr;
        if (g.mesh_type == 9) {
            auto c = cards_.find(it->second.item);
            if (c == cards_.end() || c->second.node != o.node) return nullptr;      // an effect card of the item: stays
            if ((m.flags & kPropIconMesh) && icons_.count(it->second.item)) return nullptr;   // the icon meshes carry it
        }
        if (g.mesh_type == 11) {
            auto ic = icons_.find(it->second.item);
            if (ic == icons_.end()) return nullptr;
            if (ic->second.carrier != o.node) { hide = true; return nullptr; }
            icon = &ic->second;
        }
        return &m;
    }

    // World matrix of a part record (kPropPart) in place of draw g whose world matrix is w.
    static std::array<float, 12> part_world(const PropModel& m, const std::array<float, 12>& w, const gdl::scene::Mesh& g) {
        float lo[3] = {1e30f, 1e30f, 1e30f}, hi[3] = {-1e30f, -1e30f, -1e30f};
        for (size_t i = 0; i < g.vertex_count(); ++i)
            for (int k = 0; k < 3; ++k) { lo[k] = std::min(lo[k], g.pos[i * 3 + k]); hi[k] = std::max(hi[k], g.pos[i * 3 + k]); }
        if (!(hi[0] >= lo[0])) for (int k = 0; k < 3; ++k) { lo[k] = -0.5f; hi[k] = 0.5f; }
        float len[3], ax[3][3];                                  // the draw's axes (unit) and their lengths
        for (int k = 0; k < 3; ++k) {
            len[k] = std::sqrt(w[3 * k] * w[3 * k] + w[3 * k + 1] * w[3 * k + 1] + w[3 * k + 2] * w[3 * k + 2]);
            for (int j = 0; j < 3; ++j) ax[k][j] = len[k] > 1e-6f ? w[3 * k + j] / len[k] : (j == k ? 1.0f : 0.0f);
        }
        auto at = [&](const float p[3], float out[3]) { for (int j = 0; j < 3; ++j) out[j] = w[j] * p[0] + w[3 + j] * p[1] + w[6 + j] * p[2] + w[9 + j]; };
        std::array<float, 12> o{};
        const float ext[3] = {(hi[0] - lo[0]) * len[0], (hi[1] - lo[1]) * len[1], (hi[2] - lo[2]) * len[2]};   // world extents
        if (m.flags & kPropPartBox) {
            const float model[3] = {2.0f * m.half_x, 1.0f, 2.0f * m.half_z};
            const float big = std::max({ext[0], ext[1], ext[2], 1e-4f});
            float s[3]; bool thin[3]; float thick = 1e30f;
            for (int k = 0; k < 3; ++k) {
                s[k] = ext[k] / std::max(model[k], 1e-4f);
                thin[k] = ext[k] < 0.25f * big;                 // a flat draw (card, plaque): that axis takes the smaller other scale
                if (!thin[k]) thick = std::min(thick, s[k]);
            }
            for (int k = 0; k < 3; ++k) s[k] = (thin[k] ? thick : s[k]) * m.fit;
            const float mid[3] = {0.5f * (lo[0] + hi[0]), 0.5f * (lo[1] + hi[1]), 0.5f * (lo[2] + hi[2])};
            float cw[3]; at(mid, cw);
            for (int j = 0; j < 3; ++j) {
                o[j] = s[0] * ax[0][j]; o[3 + j] = s[1] * ax[1][j]; o[6 + j] = s[2] * ax[2][j];
                o[9 + j] = cw[j] + ax[1][j] * s[1] * (m.lift - 0.5f);
            }
            return o;
        }
        const float wide = std::max(ext[0], ext[2]);
        const float size = m.fit * (ext[1] > 0.05f * wide ? std::min(ext[1], wide / m.width) : wide / m.width);
        const float base[3] = {0.5f * (lo[0] + hi[0]), lo[1], 0.5f * (lo[2] + hi[2])};
        float bw[3]; at(base, bw);
        for (int j = 0; j < 3; ++j) {
            o[j] = size * ax[0][j]; o[3 + j] = size * ax[1][j]; o[6 + j] = size * ax[2][j];
            o[9 + j] = bw[j] + ax[1][j] * m.lift * size;
        }
        return o;
    }

private:
    std::vector<std::shared_ptr<const PropModel>> models_;
    std::unordered_map<std::string, size_t> by_name_;
    std::unordered_map<std::string, std::vector<const PropModel*>> parts_by_name_;      // part records of each item type, in pack order
    std::unordered_map<uint32_t, const std::vector<const PropModel*>*> part_items_;      // item node -> its part records (this frame)
    std::unordered_map<uint32_t, std::vector<std::pair<uint32_t, uint32_t>>> part_draws_;   // item -> (triangle count, node) of selected draws
    std::unordered_map<uint32_t, const PropModel*> part_of_;                             // draw node -> its part record (null: hidden)
    struct NodeEntry { const PropModel* model; uint32_t item; };
    std::unordered_map<uint32_t, NodeEntry> nodes_;
    std::unordered_map<uint32_t, Icon> icons_;
    struct CardPick { uint32_t node; float y; float h; float area; };
    std::unordered_map<uint32_t, CardPick> cards_;        // item -> the card that carries the model
    std::unordered_map<uint32_t, std::string> inv_;       // log level 2: node -> item type name, all pickup items
    std::unordered_set<std::string> noted_;
    std::unordered_set<uint32_t> carriers_, keep_, item_roots_;
    std::unordered_map<uint32_t, float> spawn_times_;     // item root node -> game_time first seen (-1 = no synthetic pop-in)
    float last_scan_time_ = -1.0f;
    bool has_scanned_ = false;
    std::unordered_map<uint32_t, NodeEntry>::const_iterator find(const gdl::scene::SceneObject& o) const {
        auto it = nodes_.find(o.node);
        if (it != nodes_.end()) return it;
        if (item_roots_.count(o.node)) return nodes_.end();                                // an unmodeled item reparented under a container
        return nodes_.find(o.parent);
    }
    std::string file_;
    struct Flip { int32_t count, step, current; };
    std::unordered_map<uint32_t, Flip> flips_;            // card texture (tex_target) -> its free-running flipbook
    uint32_t tick_ = 0;                                    // G_GAME_TICK
    float dt_ = 0.0f;                                      // G_DT: seconds per logic frame
    template <class Ram> void scan_flips(const Ram& ram) {
        tick_ = ram.u32(0x8021CF54u);
        const uint32_t dt_bits = ram.u32(0x8021CF5Cu);
        std::memcpy(&dt_, &dt_bits, 4);
        if (!(dt_ > 0.0f && dt_ < 1.0f)) dt_ = 0.0f;
        // the files item_effects.c ticks: items (common, level), weapons, powerups
        for (const uint32_t file_ptr : {0x8021CD7Cu, 0x8021CD78u, 0x8021CD90u, 0x8021CD48u}) {
            const uint32_t file = ram.u32(file_ptr);
            if (!file || !ram.ok(file, 0x10u)) continue;
            const int32_t n = static_cast<int32_t>(ram.u32(file + 8u));
            const uint32_t tas = ram.u32(file + 0xCu);
            if (n <= 0 || n > 4096 || !ram.ok(tas, static_cast<uint32_t>(n) * 0x58u)) continue;
            for (int32_t i = 0; i < n; ++i) {
                const uint32_t ta = tas + static_cast<uint32_t>(i) * 0x58u;
                if (static_cast<int16_t>(ram.u16(ta)) != -1) continue;                  // owned by a sequence
                const int32_t target = static_cast<int32_t>(ram.u32(ta + 0x44u)), base = static_cast<int32_t>(ram.u32(ta + 0x48u));
                if (target < 0 || base < 0) continue;                                    // no target / a UV scroll
                const int32_t count = std::abs(static_cast<int32_t>(static_cast<int16_t>(ram.u16(ta + 0x4Cu))));
                const int32_t current = static_cast<int32_t>(ram.u32(ta + 0x54u));
                if (count < 4 || current < 0 || current >= count) continue;             // too few pictures for a turn
                flips_.try_emplace(static_cast<uint32_t>(target), Flip{count, static_cast<int32_t>(ram.u32(ta + 0x50u)), current});
            }
        }
    }

    template <class Ram> void enter(const Ram& ram, uint32_t child, const PropModel* m, uint32_t item, unsigned depth) {
        for (unsigned k = 0; child && k < 64 && depth < 8 && ram.ok(child, 0x24u); ++k, child = ram.u32(child + 0x20u)) {
            if (item_roots_.count(child)) continue;                                        // never descend into a child item (pickup inside a container)
            // Avoid multiplying child/sibling cycles, while allowing pickup ownership
            // to supersede a container's earlier traversal.
            auto [it, fresh] = nodes_.try_emplace(child, NodeEntry{m, item});
            if (!fresh && it->second.item == item && it->second.model == m) continue;
            it->second = {m, item};
            enter(ram, ram.u32(child + 0x1Cu), m, item, depth + 1);
        }
    }
    template <class Ram> void enter_inv(const Ram& ram, uint32_t child, const char* name, unsigned depth) {
        for (unsigned k = 0; child && k < 64 && depth < 8 && ram.ok(child, 0x24u); ++k, child = ram.u32(child + 0x20u)) {
            if (item_roots_.count(child)) continue;
            auto [it, fresh] = inv_.try_emplace(child, name);
            if (!fresh && it->second == name) continue;
            if (!fresh) it->second = name;
            enter_inv(ram, ram.u32(child + 0x1Cu), name, depth + 1);
        }
    }
    template <class T> static void rd(std::ifstream& in, T& v) { in.read(reinterpret_cast<char*>(&v), sizeof v); }
    static bool fail(std::string* why, const std::string& w) { if (why) *why = w; return false; }

    static void build_mesh(PropModel& m, const std::vector<float>& v, const std::vector<uint32_t>& idx, uint32_t index) {
        using namespace gdl::scene;
        Mesh& g = m.mesh;
        const size_t nv = v.size() / 8;
        float lo[3] = {1e30f, 1e30f, 1e30f}, hi[3] = {-1e30f, -1e30f, -1e30f};
        for (size_t i = 0; i < nv; ++i)
            for (int k = 0; k < 3; ++k) { lo[k] = std::min(lo[k], v[i * 8 + k]); hi[k] = std::max(hi[k], v[i * 8 + k]); }
        const float h = std::max(hi[1] - lo[1], 1e-4f);
        const float cx = 0.5f * (lo[0] + hi[0]), cz = 0.5f * (lo[2] + hi[2]);
        float r2 = 0.0f;
        for (size_t i = 0; i < nv; ++i) r2 = std::max(r2, (v[i * 8] - cx) * (v[i * 8] - cx) + (v[i * 8 + 2] - cz) * (v[i * 8 + 2] - cz));
        m.width = std::max(2.0f * std::sqrt(r2) / h, 1e-3f);
        m.half_x = std::max(0.5f * (hi[0] - lo[0]) / h, 1e-3f); m.half_z = std::max(0.5f * (hi[2] - lo[2]) / h, 1e-3f);
        g.path = kPathC;                 // shade from normals (shade mode 1), colour = texture x shade
        g.mesh_type = -1;
        g.complete = true;
        g.model = 0xFFFFu; g.lodrec = 0;
        g.pos.resize(nv * 3); g.uv.resize(nv * 2); g.uv2.assign(nv * 2, 0.0f); g.nrm.resize(nv * 3);
        g.shade.assign(nv, -1); g.vflags.assign(nv, kVertexHasNormal);
        const float big = static_cast<float>(std::max(m.tex_w, m.tex_h));
        for (size_t i = 0; i < nv; ++i) {
            const float* s = &v[i * 8];
            g.pos[i * 3 + 0] = (s[0] - cx) / h; g.pos[i * 3 + 1] = (s[1] - lo[1]) / h; g.pos[i * 3 + 2] = (s[2] - cz) / h;
            g.nrm[i * 3 + 0] = s[3]; g.nrm[i * 3 + 1] = s[4]; g.nrm[i * 3 + 2] = s[5];
            // Glide units: 0..256 spans the larger side of the texture
            g.uv[i * 2 + 0] = s[6] * 256.0f * m.tex_w / big;
            g.uv[i * 2 + 1] = s[7] * 256.0f * m.tex_h / big;
        }
        g.tris.reserve(idx.size() / 3);
        for (size_t t = 0; t + 2 < idx.size(); t += 3) {
            MeshTri tri{};
            tri.i0 = idx[t]; tri.i1 = idx[t + 1]; tri.i2 = idx[t + 2];
            tri.tex = kPropTextureBase | index; tri.tex2 = kNoTexture; tri.lightmap = -1;
            tri.cull = 1; tri.sign = 0;
            g.tris.push_back(tri);
        }
    }
};

} // namespace gdl::scene_render
