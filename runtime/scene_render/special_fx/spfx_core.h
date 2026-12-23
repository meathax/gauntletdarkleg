#pragma once
// Core of special_fx (docs/EFFECTS_OVERHAUL_PLAN.md Phase 1): emitters from the recognised draws, owner and weight from
// the hero state, culling, the budget scaler, the L1 emissive decision per draw and the L2 light list. CPU only; the
// renderer glue is spfx_core.inl, the GPU light pass spfx_lights.h.
//
// Per frame: begin() -> add() for every recognised draw (the renderer walks its draw list once) -> finish(). finish()
// assigns owners, culls, scales to the caps (§3), builds the lights and the screen accents and fills SpfxFrame, which the
// layers read in prepare(). gain_of() answers the main pass for each batch it draws.
//
// Besides the drawn art, finish() adds VIRTUAL emitters (source 4, kEmitterVirtual) made by the effect map's trigger rules
// (EffectMap::triggers(), docs/spfx_recipes.md section 3) from hero state changes: an action entered or left, rage crossing a
// threshold, a power-up flag rising, a bounce. Art whose map entry has "context" takes the category / weight / recipe of
// its owner's running team-combo or turbo action (kEmitterContext).

#include "spfx_api.h"
#include "spfx_budget.h"
#include "spfx_classify.h"
#include "spfx_colorlog.h"
#include "spfx_palette.h"
#include "spfx_recipe.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <set>
#include <unordered_map>
#include <vector>

namespace gdl::spfx {

struct DrawInput {                 // one recognised draw of the frame
    uint32_t node = 0, generation = 0, tex = 0;
    uint32_t key = 0;              // batch index (objects) / poly or system index
    uint8_t source = 0;            // SpfxEmitter::source
    uint8_t additive = 0;          // 1 additive (ONE or SRC_ALPHA / ONE), 2 alpha-blended translucent, 0 other
    bool depth_write = false;
    const float* world = nullptr;  // Mat34 of the object (null for world-space draws)
    float centre[3] = {};          // world
    float radius = 0.0f;
    float brightness = 0.0f;       // luma of the current frame's mean texel x the draw's alpha (flip-book brightness)
    SpfxPalette palette;
    uint32_t sample_count = 0;
    float samples[kMaxSamples][3] = {};
    bool hidden_by_pickup_fx = false;   // scene_pickup_fx draws this item (pfx_hides): no L1 lift, no L2 light
};

// L2 light calibration. Light colour: at most (1 - kLightWhite) = 60 % saturated. Brightness: the raster pass adds
// albedo x light x falloff x N.L with light = peak x kLightGain, so a light at its weight's peak (§3: W2 1.0, W3 1.8, W4 3.0
// relative units) raises the lit surface by about 33 % / 60 % / 100 % at its centre, never more than kLightMaxGain per light.
inline constexpr float kLightWhite = 0.4f, kLightGain = 0.33f, kLightMaxGain = 1.0f;
// (fxcore4) L1 hot threshold (default and the lowest lift_floor reaches) and the reference lift per unit gain of typical hot
// effect art (l1_lift at kL1Threshold, measured on the combo cards and blasts): the budget of a lift_floor emitter.
inline constexpr float kL1Threshold = 0.45f, kL1FloorThreshold = 0.10f, kL1RefLift = 1.0f;   // l1_lift at 0.45: red card 1.18, blue 1.10, yellow 0.155

// (fxperf) Per-frame map of 64-bit keys to 16-bit values (open addressing, linear probing): insert-if-absent, find, and an
// O(1) clear by generation stamp. Replaces an std::unordered_map that freed and allocated one node per batch every frame.
class SpfxFrameMap {
public:
    static constexpr uint16_t kNone = 0xFFFFu;
    void clear() { if (++gen_ == 0) { for (Slot& s : slots_) s.gen = 0; gen_ = 1; } n_ = 0; }
    bool empty() const { return n_ == 0; }
    // as std::unordered_map::emplace: an existing key keeps its value
    void emplace(uint64_t k, uint16_t v) {
        if ((n_ + 1) * 2 > slots_.size()) grow();
        for (size_t i = slot(k);; i = (i + 1) & (slots_.size() - 1)) {
            Slot& s = slots_[i];
            if (s.gen != gen_) { s.key = k; s.val = v; s.gen = gen_; ++n_; return; }
            if (s.key == k) return;
        }
    }
    uint16_t find(uint64_t k) const {
        if (!n_) return kNone;
        for (size_t i = slot(k);; i = (i + 1) & (slots_.size() - 1)) {
            const Slot& s = slots_[i];
            if (s.gen != gen_) return kNone;
            if (s.key == k) return s.val;
        }
    }
    // every live value v -> f(v) (kNone: the key stays, but finds nothing; as erasing it)
    template <class F> void remap(F&& f) { if (n_) for (Slot& s : slots_) if (s.gen == gen_ && s.val != kNone) s.val = f(s.val); }
private:
    struct Slot { uint64_t key = 0; uint32_t gen = 0; uint16_t val = 0; };
    size_t slot(uint64_t k) const { k ^= k >> 33; k *= 0xFF51AFD7ED558CCDull; k ^= k >> 33; return static_cast<size_t>(k) & (slots_.size() - 1); }
    void grow() {
        std::vector<Slot> old;
        old.swap(slots_);
        slots_.assign(old.empty() ? 1024 : old.size() * 2, Slot{});
        const uint32_t g = gen_;
        gen_ = 1; n_ = 0;
        for (const Slot& s : old) if (s.gen == g) emplace(s.key, s.val);
    }
    std::vector<Slot> slots_;
    uint32_t gen_ = 1;
    size_t n_ = 0;
};

// (fxcore3) Open-addressing set of 64-bit keys (linear probing, power-of-two table, no erase): the scan asks it once per
// drawn object per frame, where std::unordered_set's node lookups were the largest single share of the core CPU.
class SpfxFlatSet {
public:
    bool count(uint64_t k) const {
        if (keys_.empty()) return false;
        k = fix(k);
        for (size_t i = slot(k);; i = (i + 1) & (keys_.size() - 1)) { if (keys_[i] == k) return true; if (!keys_[i]) return false; }
    }
    void insert(uint64_t k) {
        if ((n_ + 1) * 2 > keys_.size()) grow();
        k = fix(k);
        for (size_t i = slot(k);; i = (i + 1) & (keys_.size() - 1)) { if (keys_[i] == k) return; if (!keys_[i]) { keys_[i] = k; ++n_; return; } }
    }
    size_t size() const { return n_; }
    void clear() { std::fill(keys_.begin(), keys_.end(), 0ull); n_ = 0; }
private:
    static uint64_t fix(uint64_t k) { return k ? k : 0x9E3779B97F4A7C15ull; }   // 0 marks a free slot
    size_t slot(uint64_t k) const { k ^= k >> 33; k *= 0xFF51AFD7ED558CCDull; k ^= k >> 33; return static_cast<size_t>(k) & (keys_.size() - 1); }
    void grow() {
        std::vector<uint64_t> old;
        old.swap(keys_);
        keys_.assign(old.empty() ? 1024 : old.size() * 2, 0ull);
        n_ = 0;
        for (uint64_t k : old) if (k) insert(k);
    }
    std::vector<uint64_t> keys_;
    size_t n_ = 0;
};

class SpfxCore {
public:
    SpfxCore() { reset_trigger_history(); }
    // Mapping of the debug environment: GDL_SPFX_LOG (1 per frame, 2 + every emitter), GDL_SPFX_LAYERS (enabled layer mask).
    void configure(uint8_t quality, bool flash, bool distortion) {
        quality_ = quality ? 1 : 0;
        flash_ = flash; distortion_ = distortion;
        if (const char* l = std::getenv("GDL_SPFX_LOG")) log_ = std::atoi(l);
        if (const char* m = std::getenv("GDL_SPFX_LAYERS")) layers_ = static_cast<uint32_t>(std::strtoul(m, nullptr, 0));
        if (const char* u = std::getenv("GDL_SPFX_UNIT")) unit_override_ = static_cast<float>(std::atof(u));
        if (const char* t = std::getenv("GDL_SPFX_TUNE_RELOAD")) tune_reload_ = *t && *t != '0';
        prof_ = std::getenv("GDL_SPFX_PROF") != nullptr;
        if (const char* a = std::getenv("GDL_SPFX_ADAPT_TEST")) adapt_test_ = static_cast<float>(std::atof(a));
    }
    uint32_t layer_mask() const { return layers_; }
    // (fxperf) adaptive_quality pressure 0..1 for the next frames (§7.6, SpfxAdapt); GDL_SPFX_ADAPT_TEST=p forces it (tests)
    void set_adaptive(float pressure) { adapt_pressure_ = adapt_test_ >= 0.0f ? adapt_test_ : pressure; }
    bool layer_on(uint32_t id) const { return (layers_ & id) != 0; }
    int log_level() const { return log_; }
    EffectMap& map() { return map_; }
    // Recipes (spfx_recipe.h): assets/fx/tune/*.json. GDL_SPFX_TUNE_RELOAD=1 re-reads them at every begin() (tuning).
    size_t load_tune(const std::filesystem::path& dir) { recipe_cache_.clear(); return book_.load_dir(dir); }
    RecipeBook& recipes() { return book_; }

    // ---- classification cache: per texture id (texture-name directory) and per object id (object-name directory) of a
    // model; names come once per model. names(model, names_out, dir_out) -> false when they are not available yet.
    template <class Names>
    const ClassResult* class_of(uint32_t tid, Names&& names) { return lookup(models_, unnamed_, tid, names, "tex"); }
    template <class Names>
    const ClassResult* object_class_of(uint32_t obj_id, Names&& names) { return lookup(objects_, unnamed_obj_, obj_id, names, "obj"); }
    uint32_t tentative() const { return tentative_; }   // lookups that may still change (names not read yet)
    bool object_model_has_effects(uint32_t model) const { auto it = objects_.find(model); return it == objects_.end() || it->second.any; }
    bool model_has_effects(uint32_t model) const { auto it = models_.find(model); return it == models_.end() || it->second.any; }
    void flush() { memo_mc_[0] = memo_mc_[1] = nullptr; models_.clear(); unnamed_.clear(); objects_.clear(); unnamed_obj_.clear(); tracks_.clear(); flashes_.clear(); flash_once_.clear();
                   virtuals_.clear(); reset_trigger_history(); for (HeroPrev& hp : prev_) hp.valid = false; }

    // ---- frame
    void begin(const SpfxView& view, const SpfxHero heroes[4], uint64_t frame_no) {
        if (tune_reload_ && !book_.dir().empty()) { recipe_cache_.clear(); book_.load_dir(book_.dir()); }
        t0_ = std::chrono::steady_clock::now();
        view_ = view;
        f_.emitter_count = 0; f_.light_count = 0;
        f_.used = SpfxCapsUsed{};
        f_.frame = frame_no;
        f_.quality = quality_;
        f_.flash_enabled = flash_; f_.distortion_enabled = distortion_;
        f_.adapt = spfx_adapt_of(adapt_pressure_);
        // the frame clock is game time: paused frames freeze the effects, a jump back restarts them
        float dt = 0.0f;
        if (last_time_ > -1e8f) {
            const float d = view.game_time - last_time_;
            if (d < -0.5f || d > 2.0f) { tracks_.clear(); flashes_.clear(); flash_once_.clear(); virtuals_.clear(); reset_trigger_history(); for (HeroPrev& hp : prev_) hp.valid = false; }
            else dt = std::clamp(d, 0.0f, 0.1f);
        }
        last_time_ = view.game_time;
        f_.game_time = view.game_time; f_.dt = dt;
        if (!view.later_pane) { f_.spawn_dt = dt; f_.picture = frame_no; }
        float height = 0.0f; int heights = 0;
        for (int p = 0; p < 4; ++p) {
            f_.heroes[p] = heroes[p];
            if (heroes[p].present && heroes[p].height > 0.1f && heroes[p].height < 100.0f) { height += heroes[p].height; ++heights; }
        }
        // "u" of the budget table: half the heroes' body height (a character is about two units tall)
        const float u = heights ? height / heights / 2.0f : 1.25f;
        f_.unit = unit_override_ > 0.0f ? unit_override_ : std::clamp(u, 0.5f, 8.0f);
        keys_.clear();
        adds_ = 0;
    }

    // A recognised draw. Returns false when the emitter list is full.
    bool add(const DrawInput& in, const ClassResult& c) {
        ++adds_;
        const uint64_t id = (static_cast<uint64_t>(in.node ? in.node : in.tex) << 32) ^ (static_cast<uint64_t>(in.generation) << 20) ^
                            (static_cast<uint64_t>(in.source) << 16) ^ (in.key & 0xFFFFu);
        // several batches of one object with the same art family fold into one emitter (one flip-book = one effect)
        const uint64_t fold = (static_cast<uint64_t>(in.node) << 32) ^ (static_cast<uint64_t>(c.entry) << 8) ^ in.source ^ (static_cast<uint64_t>(in.generation) << 18);
        if (in.node) {
            for (uint32_t i = 0; i < f_.emitter_count; ++i) {
                SpfxEmitter& e = f_.emitters[i];
                if (fold_[i] != fold) continue;
                // grow the existing emitter: radius over both, brighter frame wins, more samples
                float d2 = 0.0f;
                for (int k = 0; k < 3; ++k) { const float d = in.centre[k] - e.centre[k]; d2 += d * d; }
                e.radius = std::max(e.radius, std::sqrt(d2) + in.radius);
                e.intensity = std::max(e.intensity, in.brightness);
                e.brightness = std::max(e.brightness, in.brightness);
                for (uint32_t s = 0; s < in.sample_count && e.sample_count < kMaxSamples; ++s) std::memcpy(e.samples[e.sample_count++], in.samples[s], 12);
                keys_.emplace(batch_key(in.node, in.key, in.source), static_cast<uint16_t>(i));
                return true;
            }
        }
        if (f_.emitter_count >= kMaxEmitters) return false;
        const uint32_t i = f_.emitter_count++;
        fold_[i] = fold;
        SpfxEmitter& e = f_.emitters[i];
        e = SpfxEmitter{};
        // (id ^ fold cancelled the node: every node of one map entry shared one track, history and "new" flag)
        uint64_t h = fold * 0x9E3779B97F4A7C15ull; h ^= h >> 29;
        e.id = (id ^ h) & ~(1ull << 63);           // bit 63 is reserved for virtual emitters
        e.category = c.category; e.element = c.element; e.cls = c.cls; e.tier = c.tier; e.part = c.part; e.weight = c.weight;
        e.entry = c.entry; e.source = in.source; e.additive = in.additive;
        e.node = in.node; e.tex = in.tex;
        if (in.world) std::memcpy(e.world, in.world, sizeof e.world);
        std::memcpy(e.centre, in.centre, sizeof e.centre);
        e.radius = in.radius;
        e.intensity = in.brightness;
        e.brightness = in.brightness;
        e.palette = in.palette;
        if (!e.palette.valid) { element_colour(c.element, e.palette.rim); element_colour(c.element, e.palette.core); for (float& k : e.palette.core) k = 0.5f + 0.5f * k; }
        e.sample_count = std::min(in.sample_count, kMaxSamples);
        std::memcpy(e.samples, in.samples, sizeof(float) * 3 * e.sample_count);
        if (e.sample_count) e.flags |= kEmitterHasMesh;
        if (in.hidden_by_pickup_fx) { e.flags |= kEmitterPickupHidden; e.hidden_by_pickup_fx = true; }
        slot_[i] = c.slot;
        for (int k = 0; k < 4; ++k) actions_[i][k] = c.actions_mask[k];
        cflags_[i] = c.flags;
        ctx_[i] = c.context; ctx_tier_[i] = c.context_tier; ctx_part_[i] = c.context_part;
        alt_n_[i] = c.alt_n; std::memcpy(alt_[i], c.alt_entry, sizeof alt_[i]);
        vowner_[i] = -1;
        keys_.emplace(batch_key(in.node, in.key, in.source), static_cast<uint16_t>(i));
        return true;
    }

    // Owners, weights, culling, the scaler, lights, accents.
    void finish() {
        const float dt = f_.dt;
        // ---- hero action -> weight / category
        for (SpfxHero& h : f_.heroes) {
            h.action_weight = 0xFF; h.action_category = Category::kNone;
            if (h.present) h.action_weight = action_weight(h.action, &h.action_category);
        }
        // ---- trigger rules: hero state changes -> virtual emitters (appended after the drawn ones)
        pmark(0);
        update_triggers();
        add_virtuals();
        pmark(1);
        // ---- per emitter: view position, cull, owner, weight, track
        uint32_t live = 0;
        std::fill(remap_, remap_ + kMaxEmitters, static_cast<uint16_t>(0xFFFFu));
        for (uint32_t i = 0; i < f_.emitter_count; ++i) {
            SpfxEmitter& e = f_.emitters[i];   // (fxperf) in place: slot i is never read again (live <= i)
            for (int r = 0; r < 3; ++r) e.view_centre[r] = view_.view[r][0] * e.centre[0] + view_.view[r][1] * e.centre[1] + view_.view[r][2] * e.centre[2] + view_.view[r][3];
            // cull before any work: behind the camera, outside the 3D window, past the draw distance
            bool culled = e.view_centre[2] <= view_.near_z * 1.5f;
            if (!culled && view_.far_z > 0.0f && e.view_centre[2] - e.radius > view_.far_z) culled = true;
            if (!culled) {
                float px = 0, py = 0;
                spfx_project(view_, e.view_centre, px, py);
                e.screen_radius = e.radius * view_.vproj[1] / e.view_centre[2] * (static_cast<float>(view_.height) / view_.game_h);
                const float m = e.screen_radius + 8.0f;
                const float wx0 = static_cast<float>(view_.window[0]), wy0 = static_cast<float>(view_.window[1]);
                const float wx1 = static_cast<float>(view_.window[2] ? view_.window[2] : view_.width), wy1 = static_cast<float>(view_.window[3] ? view_.window[3] : view_.height);
                if (px + m < wx0 || px - m > wx1 || py + m < wy0 || py - m > wy1) culled = true;
            }
            if (culled) { ++f_.used.culled; continue; }
            // owner: the class art set of a player (class + colour slot), else the nearest hero whose action is of this category
            int8_t owner = vowner_[i];
            const bool boss_art = (cflags_[i] & kClassFlagBoss) != 0;   // (boss_fx) a boss attack belongs to no hero
            if (owner < 0 && e.cls >= 0) {
                float best = 1e30f;
                for (int p = 0; p < 4; ++p) {
                    const SpfxHero& h = f_.heroes[p];
                    if (!h.present || h.cls != e.cls) continue;
                    const float d = dist2(h.centre, e.centre) * ((slot_[i] >= 0 && h.slot != slot_[i]) ? 16.0f : 1.0f);
                    if (d < best) { best = d; owner = static_cast<int8_t>(p); }
                }
            }
            if (owner < 0 && !boss_art) {
                float best = 1e30f;
                const float reach = (e.radius + 6.0f * f_.unit);
                for (int p = 0; p < 4; ++p) {
                    const SpfxHero& h = f_.heroes[p];
                    if (!h.present || h.action_category != e.category || e.category == Category::kNone) continue;
                    const float d = dist2(h.centre, e.centre);
                    if (d < reach * reach && d < best) { best = d; owner = static_cast<int8_t>(p); }
                }
            }
            if (owner < 0 && !boss_art && e.category != Category::kNone && e.category != Category::kPowerUp) {
                // shared art centred on a hero (the Turbo+Magic ring and shields ride on the caster after the action ended)
                float best = 1e30f;
                const float reach = std::max(0.5f * e.radius, 1.5f * f_.unit);
                for (int p = 0; p < 4; ++p) {
                    const SpfxHero& h = f_.heroes[p];
                    if (!h.present) continue;
                    const float d = dist2(h.centre, e.centre);
                    if (d < reach * reach && d < best) { best = d; owner = static_cast<int8_t>(p); }
                }
            }
            e.owner = owner;
            if (owner >= 0) {
                const SpfxHero& h = f_.heroes[owner];
                std::memcpy(e.accent, h.slot_rgb, sizeof e.accent);
                // (fxcore5) power shots: the first conditional entry of this name whose flag test holds for the owner replaces
                // the matched entry (3WAY / 5WAY / RAPID / REFLECT / SUPER share the throw object; +0xF4 kind-5 bits)
                if (alt_n_[i] && !(e.flags & kEmitterVirtual))
                    for (uint32_t k = 0; k < alt_n_[i]; ++k) {
                        const FlagTest& ft = map_.alt_cond(alt_[i][k]);
                        if (!ft.on(word_of(h, ft.word))) continue;
                        ClassResult b; b.cls = e.cls; b.element = e.element; b.slot = slot_[i];
                        const ClassResult a = map_.alt_result(alt_[i][k], b);
                        e.category = a.category; e.element = a.element; e.tier = a.tier; e.part = a.part; e.weight = a.weight; e.entry = a.entry;
                        for (int q = 0; q < 4; ++q) actions_[i][q] = a.actions_mask[q];
                        cflags_[i] = a.flags;
                        ctx_[i] = a.context; ctx_tier_[i] = a.context_tier; ctx_part_[i] = a.context_part;
                        break;
                    }
                // context: the owner (or, for a team combo, the partner) runs a combo / turbo action -> its category and weight
                if (ctx_[i] && !(e.flags & kEmitterVirtual)) {
                    int32_t a = -1;
                    if (context_applies(ctx_[i], h.action)) a = h.action;
                    else if (h.partner >= 0 && h.partner < 4 && f_.heroes[h.partner].present && context_applies(ctx_[i], f_.heroes[h.partner].action) &&
                             action_weight(f_.heroes[h.partner].action, nullptr) != 0xFF && f_.heroes[h.partner].action >= 0x47) a = f_.heroes[h.partner].action;
                    Category cc = Category::kNone;
                    const uint8_t cw = a >= 0 ? action_weight(a, &cc) : 0xFF;
                    if (cw != 0xFF && cc != Category::kNone) {
                        e.category = cc; e.weight = cw;
                        if (ctx_tier_[i] != 0xFF) e.tier = ctx_tier_[i];
                        if (ctx_part_[i] != 0xFF) e.part = ctx_part_[i];
                        e.flags |= kEmitterContext;
                    }
                }
                const bool actions_ok = !(actions_[i][0] | actions_[i][1] | actions_[i][2] | actions_[i][3]) ||
                                        (h.action >= 0 && h.action < 128 && (actions_[i][h.action >> 5] >> (h.action & 31) & 1u));
                // the running action fixes the weight of its own category's art (turbo A/B/C, combo finishers, magic blasts)
                if (!(e.flags & (kEmitterVirtual | kEmitterContext)) && h.action_weight != 0xFF && h.action_category == e.category && actions_ok &&
                    (e.category == Category::kTurbo || e.category == Category::kCombo || e.category == Category::kMagic)) {
                    if (e.category != Category::kMagic || e.weight >= kW3 || h.action_weight <= kW1) e.weight = std::max<uint8_t>(e.weight, h.action_weight);
                    e.flags |= kEmitterOwnerAction;
                }
            } else if (slot_[i] >= 0) {
                std::memcpy(e.accent, slot_colour(slot_[i]), sizeof e.accent);
            }
            // track: stable id, age, history (newest first), smoothed brightness range and scale
            Track& t = tracks_[e.id];
            if (t.frames == 0) { t.first = f_.game_time; t.scale = 0.0f; t.bright_max = 0.0f; e.flags |= kEmitterNew; }
            ++t.frames;
            t.seen = f_.frame;
            e.age = std::max(0.0f, f_.game_time - t.first);
            if (t.n == 0 || f_.game_time - t.hist_t[0] > 1.0f / 120.0f) {
                const uint32_t n = std::min(t.n + 1, kTrail);
                for (uint32_t k = n - 1; k > 0; --k) { std::memcpy(t.hist[k], t.hist[k - 1], 12); t.hist_t[k] = t.hist_t[k - 1]; }
                std::memcpy(t.hist[0], e.centre, 12); t.hist_t[0] = f_.game_time; t.n = n;
            }
            e.history_count = t.n;
            std::memcpy(e.history, t.hist, sizeof e.history);
            std::memcpy(e.history_time, t.hist_t, sizeof e.history_time);
            if (t.n >= 2 && t.hist_t[0] > t.hist_t[t.n - 1]) {
                const float span = t.hist_t[0] - t.hist_t[std::min<uint32_t>(t.n - 1, 3)];
                const uint32_t k = std::min<uint32_t>(t.n - 1, 3);
                if (span > 1e-4f) for (int c = 0; c < 3; ++c) e.velocity[c] = (t.hist[0][c] - t.hist[k][c]) / span;
                if (e.velocity[0] * e.velocity[0] + e.velocity[1] * e.velocity[1] + e.velocity[2] * e.velocity[2] > 1.0f) e.flags |= kEmitterMoving;
            }
            // intensity: this frame's brightness against the brightest frame of this emitter so far (flip-book envelope)
            t.bright_max = std::max(t.bright_max * (dt > 0 ? std::exp(-dt * 0.7f) : 1.0f), e.intensity);
            e.intensity = t.bright_max > 1e-4f ? std::clamp(e.intensity / t.bright_max, 0.0f, 1.0f) : 0.0f;
            track_of_[live] = &t;
            cflags_[live] = cflags_[i];
            remap_[i] = static_cast<uint16_t>(live);
            if (live != i) f_.emitters[live] = e;
            ++live;
        }
        // keys of culled emitters point nowhere; live ones are renumbered
        keys_.remap([&](uint16_t old) -> uint16_t { return old >= kMaxEmitters ? SpfxFrameMap::kNone : remap_[old]; });
        f_.emitter_count = live;
        pmark(2);
        // ---- rate scaling: concurrent emitters of one stream (same owner, entry) share the particles, 1/sqrt(n)
        for (uint32_t i = 0; i < live; ++i) {
            uint32_t n = 0;
            for (uint32_t j = 0; j < live; ++j) n += (f_.emitters[j].entry == f_.emitters[i].entry && f_.emitters[j].owner == f_.emitters[i].owner);
            rate_[i] = rate_scale(n);
        }
        // ---- recipes (the weights are final here) and the moves: one shared budget per move (fxcore3)
        for (uint32_t i = 0; i < live; ++i) {
            SpfxEmitter& e = f_.emitters[i];
            recipes_[i] = recipe_for(e);
            e.recipe = &recipes_[i];
            const SpfxRecipe& rc = recipes_[i];
            // (fxcore4) hold: a virtual / follower emitter keeps (1 - hold) x its fall-off + hold over its life (1 = flat)
            if ((e.flags & kEmitterVirtual) && rc.hold > 0.0f) e.intensity = rc.hold + (1.0f - rc.hold) * e.intensity;
            // (fxcore4) lift_floor: the L1 hot threshold drops from 0.45 towards 0.10, so mid-bright texels of soft pale art
            // lift too; the gain is cut so the estimated added light (l1_lift of the art's peak histogram) never exceeds what
            // the weight's gain adds to typical hot effect art (kL1RefLift), or the art's own lift at the default threshold
            // when that is more. Lifts only (gain >= 0): no original texel darkens.
            l1_thr_[i] = kL1Threshold; l1_k_[i] = 1.0f;
            if (rc.lift_floor > 0.0f && e.palette.valid) {
                const float t = kL1Threshold - (kL1Threshold - kL1FloorThreshold) * rc.lift_floor;
                const float a0 = l1_lift(e.palette, kL1Threshold), a1 = l1_lift(e.palette, t);
                if (a1 > 1e-5f) { l1_thr_[i] = t; l1_k_[i] = std::min(1.0f, std::max(a0, kL1RefLift) / a1); }
            }
        }
        for (uint32_t i = 0; i < live; ++i) {   // (fxcore5) the decal state before the move budget strips it (floor lever)
            dec_on0_[i] = (recipes_[i].layers & kLayerDecals) && recipes_[i].decal_size > 0.0f;
            dec_size0_[i] = recipes_[i].decal_size;
        }
        pmark(3);
        group_moves(live);
        normalise(live);
        // (fxfinal) volley_share: per-shot intensity x n^-share, n = live same-owner pieces of the same part (3WAY / 5WAY)
        for (uint32_t i = 0; i < live; ++i) {
            const float vs = recipes_[i].volley_share;
            if (!(vs > 0.0f)) continue;
            const SpfxEmitter& e = f_.emitters[i];
            uint32_t n = 0;
            for (uint32_t j = 0; j < live; ++j) {
                const SpfxEmitter& o = f_.emitters[j];
                n += (o.owner == e.owner && o.part == e.part && o.category == e.category && o.tier == e.tier);
            }
            const float v = n > 1 ? std::pow(static_cast<float>(n), -vs) : 1.0f;
            l1_k_[i] *= v; rate_[i] *= v; norm_l_[i] *= v; f_.emitters[i].move_share *= v;   // move_share: the ribbon budget
            if (log_ >= 2) std::fprintf(stderr, "spfx volley: #%u n %u factor %.3f\n", i, n, v);
        }
        pmark(4);
        // ---- the scaler (§3): demand per weight for each capped resource; the strictest resource sets the weight scale
        const GlobalCaps& cap = kCaps[quality_];
        uint64_t gkey[kMaxEmitters]; float gpeak[kMaxEmitters]; uint8_t gw[kMaxEmitters]; uint32_t ngroups = 0;
        float light[kWeightCount] = {}, parts[kWeightCount] = {}, cover[kWeightCount] = {}, rings[kWeightCount] = {}, decals[kWeightCount] = {};
        const float screen = static_cast<float>(std::max(1u, view_.width) * std::max(1u, view_.height));
        for (uint32_t i = 0; i < live; ++i) {
            const SpfxEmitter& e = f_.emitters[i];
            const uint8_t w = std::min<uint8_t>(e.weight, kW4);
            if (!(cflags_[i] & kClassFlagNoLight) && !(e.flags & kEmitterPickupHidden)) {
                // one light per group (build_lights): only the group's brightest piece counts against the light cap
                const uint64_t key = light_group(e);
                const float pk = light_peak(w, e.intensity);
                uint32_t g = 0;
                while (g < ngroups && gkey[g] != key) ++g;
                if (g == ngroups) { gkey[g] = key; gpeak[g] = pk; gw[g] = w; ++ngroups; }
                else if (pk > gpeak[g]) { gpeak[g] = pk; gw[g] = w; }
            }
            parts[w] += particle_demand(w, quality_) * rate_[i];
            cover[w] += coverage_of(e, w, rate_[i], screen);
            if (kBudget[w].distortion && e.age < kBudget[w].distortion_frames / 60.0f && recipes_[i].ring > 0.0f) rings[w] += 1.0f;
            if (kBudget[w].decal_size > 0.0f && (recipes_[i].layers & kLayerDecals)) decals[w] += 1.0f;
        }
        for (uint32_t g = 0; g < ngroups; ++g) light[gw[g]] += gpeak[g];
        float s_light[kWeightCount] = {1, 1, 1, 1, 1}, s_parts[kWeightCount] = {1, 1, 1, 1, 1}, s_cover[kWeightCount] = {1, 1, 1, 1, 1};
        float s_rings[kWeightCount] = {1, 1, 1, 1, 1}, s_decals[kWeightCount] = {1, 1, 1, 1, 1};
        scale_to_cap(light, cap.light_sum, s_light);
        scale_to_cap(parts, static_cast<float>(cap.particles), s_parts);
        scale_to_cap(cover, cap.coverage, s_cover);
        scale_to_cap(rings, static_cast<float>(cap.rings), s_rings);
        scale_to_cap(decals, static_cast<float>(cap.decals), s_decals);
        float wscale[kWeightCount];
        for (int w = 0; w < kWeightCount; ++w) {
            wscale[w] = std::min({s_light[w], s_parts[w], s_cover[w]});
            if (w == kW4) wscale[w] = std::max(wscale[w], kW4Floor);
            f_.used.weight_scale[w] = wscale[w];
            light_scale_[w] = w == kW4 ? std::max(s_light[w], kW4Floor) : s_light[w];   // lights answer to the light cap only
        }
        for (uint32_t i = 0; i < live; ++i) {
            SpfxEmitter& e = f_.emitters[i];
            Track& t = *track_of_[i];
            const float target = wscale[std::min<uint8_t>(e.weight, kW4)];
            t.scale = (e.flags & kEmitterNew) ? target : smooth_scale(t.scale, target, dt);
            if (e.weight >= kW4) t.scale = std::max(t.scale, kW4Floor);
            e.scale = t.scale;
            e.particle_scale = e.scale * rate_[i];
            if (f_.adapt.particles < 1.0f) e.particle_scale *= f_.adapt.particles;   // (fxperf) adaptive_quality, §7.6 step 2
            // the recipe (clamped to the final weight, set above); its palette override is applied here for every layer
            std::memcpy(art_rim_[i], e.palette.rim, sizeof art_rim_[i]);   // (fxcore5) colour log: the art's own rim
            apply_palette(recipes_[i], e.palette);
            const uint8_t w = std::min<uint8_t>(e.weight, kW4);
            f_.used.particles += static_cast<uint32_t>(particle_demand(w, quality_) * e.particle_scale);
            f_.used.coverage += coverage_of(e, w, e.particle_scale, screen);
            if (kBudget[w].distortion && e.age < kBudget[w].distortion_frames / 60.0f && f_.distortion_enabled && recipes_[i].ring > 0.0f) ++f_.used.rings;
            if (kBudget[w].decal_size > 0.0f && (recipes_[i].layers & kLayerDecals)) ++f_.used.decals;
        }
        f_.used.rings = std::min(f_.used.rings, cap.rings);
        f_.used.decals = std::min(f_.used.decals, cap.decals);
        pmark(5);
        build_lights();
        build_accents();
        if (std::FILE* cl = spfx_color_log()) color_log(cl);
        pmark(6);
        // forget emitters not seen for a second
        if ((f_.frame & 31u) == 0)
            for (auto it = tracks_.begin(); it != tracks_.end();) it = (f_.frame - it->second.seen > 90u) ? tracks_.erase(it) : std::next(it);
        pmark(7);
        cpu_ms_ = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0_).count();   // begin() .. here, scan included
        cpu_sum_ += cpu_ms_; ++cpu_n_;
        if (log_ >= 1) log_frame();
        if (log_ >= 1 && f_.adapt.pressure > 0.0f)
            std::fprintf(stderr, "spfx adapt: pressure %.2f shadowed x%.2f (cap %u used %u) particles x%.2f distortion step %u decals x%.2f\n", f_.adapt.pressure,
                         f_.adapt.shadowed, static_cast<unsigned>(kCaps[quality_].shadowed_lights * f_.adapt.shadowed), f_.used.shadowed, f_.adapt.particles,
                         f_.adapt.distortion_step, f_.adapt.decals);
    }

    // L1: emissive gain and soft-fade length for one batch of the main pass; false when the draw is not an emitter.
    bool gain_of(uint32_t node, uint32_t key, uint8_t source, float& gain, float& threshold, float& fade) const {
        if (!layer_on(kLayerEmissive) || keys_.empty()) return false;
        const uint16_t found = keys_.find(batch_key(node, key, source));
        if (found >= f_.emitter_count) return false;
        const SpfxEmitter& e = f_.emitters[found];
        if (!e.additive || (cflags_[found] & kClassFlagNoEmissive) || (e.flags & kEmitterPickupHidden)) return false;
        if (e.recipe && !(e.recipe->layers & kLayerEmissive)) return false;
        static constexpr float kGain[kWeightCount] = {0.30f, 0.45f, 0.65f, 0.85f, 1.05f};
        gain = kGain[std::min<uint8_t>(e.weight, kW4)] * (quality_ ? 1.25f : 1.0f) * e.scale * (e.additive == 2 ? 0.6f : 1.0f);
        if (e.recipe) gain *= e.recipe->emissive;   // recipe strength lever (0..1, clamped by clamp_recipe)
        threshold = l1_thr_[found];             // kL1Threshold, lower with lift_floor (finish(), budget-clamped gain)
        gain *= l1_k_[found];
        fade = 1.5f * f_.unit;
        return gain > 0.01f;
    }

    const SpfxFrame& frame() const { return f_; }
    SpfxFrame& frame() { return f_; }
    void set_scan_ms(double ms) { scan_ms_ = ms; }
    double cpu_ms() const { return cpu_ms_; }
    uint32_t adds() const { return adds_; }
    double cpu_mean_ms() const { return cpu_n_ ? cpu_sum_ / cpu_n_ : 0.0; }
    // GDL_SPFX_PROF (profiling only): ms of finish() sections triggers / emitters / recipes / moves / scaler / lights, track gc
    const double* prof_ms() const { return pms_; }

private:
    // (fxperf) entries are classified on first use of their index (lazy; any = true until known): a level's first frame
    // used to classify every name of every model it touched (thousands), most of them never drawn. Same result per index
    // as classifying them all at once (classify() depends on the name, the directory and the map only). GDL_SPFX_LOG >= 3
    // (the per-model class listing) still classifies a model at once.
    struct ModelClasses {
        bool any = false, lazy = false;
        std::vector<ClassResult> entries;
        std::vector<uint8_t> done;
        std::vector<std::string> names;
        std::string dir;
    };
    const ClassResult* entry_of(ModelClasses& mc, size_t index) {
        if (!mc.any || index >= mc.entries.size()) return nullptr;
        if (mc.lazy && !mc.done[index]) {
            const std::string& n = mc.names[index];
            ClassResult r = n.empty() ? ClassResult{} : map_.classify(n, mc.dir);
            if (r.flags & kClassFlagHud) r.hit = false;           // 2D gauge art: not a 3D emitter
            mc.entries[index] = r;
            mc.done[index] = 1;
        }
        return mc.entries[index].hit ? &mc.entries[index] : nullptr;
    }
    uint32_t memo_model_[2] = {};
    ModelClasses* memo_mc_[2] = {};
    template <class Names>
    const ClassResult* lookup(std::unordered_map<uint32_t, ModelClasses>& table, std::unordered_map<uint32_t, uint32_t>& unnamed, uint32_t id, Names& names,
                              const char* what) {
        const uint32_t model = id >> 16;
        // (fxperf) the batches of one object (and consecutive objects) mostly ask the same model: one-entry memo per table
        // (std::unordered_map nodes never move; flush() resets the memo)
        const int t = &table == &objects_ ? 1 : 0;
        if (memo_mc_[t] && memo_model_[t] == model) return entry_of(*memo_mc_[t], id & 0xFFFFu);
        auto it = table.find(model);
        if (it == table.end()) {
            std::vector<std::string> list;
            std::string dir;
            const auto tn0 = std::chrono::steady_clock::now();
            const bool have_names = names(model, list, dir);
            const auto tn1 = std::chrono::steady_clock::now();
            if (!have_names) {
                // not available (yet): asked again a few times, then the model counts as one without effect art
                if (++unnamed[model] < 4) { ++tentative_; return nullptr; }
                if (log_ >= 4) std::fprintf(stderr, "spfx names: %s model %u %s: (no name directory)\n", what, model, dir.c_str());
                it = table.emplace(model, ModelClasses{}).first;
                memo_model_[t] = model; memo_mc_[t] = &it->second;
                return nullptr;
            }
            ModelClasses mc;
            if (log_ >= 3) {
                for (const std::string& n : list) {
                    ClassResult r = n.empty() ? ClassResult{} : map_.classify(n, dir);
                    if (r.flags & kClassFlagHud) r.hit = false;           // 2D gauge art: not a 3D emitter
                    mc.any = mc.any || r.hit;
                    mc.entries.push_back(r);
                }
            } else {
                mc.any = true; mc.lazy = true;
                mc.entries.resize(list.size());
                mc.done.assign(list.size(), 0);
            }
            if (log_ >= 4) {
                std::fprintf(stderr, "spfx names: %s model %u %s:", what, model, dir.c_str());
                for (const std::string& n : list) if (!n.empty()) std::fprintf(stderr, " %s", n.c_str());
                std::fprintf(stderr, "\n");
            }
            if (log_ >= 3)
                for (size_t i = 0; i < list.size(); ++i)
                    if (mc.entries[i].hit) std::fprintf(stderr, "spfx class: %s model %u %s/%s -> %s %s cls %d w%u tier %s part %s entry %04X\n", what, model, dir.c_str(), list[i].c_str(),
                        category_name(mc.entries[i].category), element_name(mc.entries[i].element), mc.entries[i].cls, mc.entries[i].weight,
                        tier_name(mc.entries[i].tier), map_.part_name(mc.entries[i].part).c_str(), mc.entries[i].entry);
            if (mc.lazy) { mc.names = std::move(list); mc.dir = dir; }
            it = table.emplace(model, std::move(mc)).first;
            if (prof_) std::fprintf(stderr, "spfxnames %s model %u names %zu: read %.3f ms classify %.3f ms\n", what, model, it->second.entries.size(),
                                    std::chrono::duration<double, std::milli>(tn1 - tn0).count(), std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - tn1).count());
        }
        memo_model_[t] = model; memo_mc_[t] = &it->second;
        return entry_of(it->second, id & 0xFFFFu);
    }
    struct Track {
        float first = 0, scale = 0, bright_max = 0;
        uint64_t seen = 0;
        uint32_t frames = 0, n = 0;
        float hist[kTrail][3] = {}, hist_t[kTrail] = {};
    };
    // Screen fraction the added particles of an emitter can cover: its particle budget x the footprint of one particle
    // (about 0.3 u across), never more than the effect's own disc (x 1.5).
    float coverage_of(const SpfxEmitter& e, uint8_t w, float scale, float screen) const {
        const float px_per_unit = e.view_centre[2] > 0.0f ? view_.vproj[1] / e.view_centre[2] * (static_cast<float>(view_.height) / view_.game_h) : 0.0f;
        float part = 0.15f * f_.unit * px_per_unit;
        // (fxcore4) min_px: a particle never drawn below min_px (pixels at 1080p) covers at least that disc
        if (e.recipe && e.recipe->min_px > 0.0f) part = std::max(part, 0.5f * e.recipe->min_px * static_cast<float>(view_.height) / 1080.0f);
        const float disc = 3.14159f * (1.5f * e.screen_radius) * (1.5f * e.screen_radius);
        const float parts = cover_demand(w, quality_) * (kBudget[w].particles_per_second ? 0.5f : 1.0f) * 3.14159f * part * part;
        return std::min(disc, parts) / screen * scale;
    }
    static uint64_t batch_key(uint32_t node, uint32_t key, uint8_t source) { return (static_cast<uint64_t>(node) << 24) ^ (static_cast<uint64_t>(source) << 20) ^ key; }
    static float dist2(const float a[3], const float b[3]) { float s = 0; for (int k = 0; k < 3; ++k) { const float d = a[k] - b[k]; s += d * d; } return s; }

    // (fxcore3) One shared budget per move: the pieces of one move (owner + category + tier, as the light groups, or one
    // shot volley / one unowned cluster) born within kMoveWindow of the move's first piece share ONE particle budget
    // (x the leader's recipe move_particles, 1..4, never above the piece count); only the move_decals / move_rings oldest
    // pieces may lay a decal or start a ring (default one each). A move of 39 turbo-C props no longer fills the decal cap and
    // starves W0..W2. Single-piece effects are unchanged (share 1, rank 0).
    static constexpr float kMoveWindow = 0.75f;

    // (fxcore4) Per-move weight-target normaliser (recipe `normalize`, 0..1, default 0 = off). For every move (the pieces of
    // group_moves; a single piece is a move of one) it estimates the added light the move will put on screen (fraction of the
    // screen's luminance, from this frame's emitter data):
    //   L1        sum over its drawn additive pieces of the L1 gain x l1_lift(art, threshold) x the piece's screen disc
    //   particles sum of the pieces' particle counts (budget x share x count x footprint) x kind brightness x particle disc
    //   light     the move's one light: peak x kLightGain x albedo x its lit disc
    // and the same for the TARGET: one single-piece budget of the move's weight on reference art (kL1RefLift, the move's whole
    // disc, full footprint) with the move's own recipe multipliers and intensity. gain = (target / estimate)^normalize, clamped
    // to 0.5..2, scales the move's L1 gain, particle count and light peak, each capped at its §3 budget (particles never above
    // the single-piece budget of a piece, the light never above the weight's peak); the global caps stay with the scaler, which
    // runs after this. W4 floor (normalize > 0): a W4 move gets the full single-piece particle budget, the full W4 light peak
    // and its first piece a full ring, even when its art is dim or small. GDL_SPFX_LOG=2 prints "spfx norm:" per move.
    static constexpr float kAlbedo = 0.25f, kLitShare = 0.3f;   // light estimate: mean albedo, mean falloff x N.L over the disc
    // calibration of the three terms against measured added luminance (fxcore4 fit, see the report) and the reference art
    static constexpr float kCalL1 = 0.0024f, kCalParts = 0.03f, kCalLight = 0.32f;
    static constexpr float kNormRefBright = 0.25f, kNormRefRel = 0.3f;
    // (fxcore5) Per-move FLOOR (recipe `floor`, 0..1, default 0 = off). The same per-move estimate, now with the L6 decals
    // (each decal-laying piece: kCalDecal x its decal's screen square) next to L1, L3 and the L2 light, against
    // floor x the common target of the move's weight (kFloorTarget: the std added-light targets of the balance pass, as a
    // fraction of the view's luma; kFloorCal maps the estimate to that measure). gain = clamp(target / estimate, 1, 2): it
    // only LIFTS (never below the move's own look). It scales the move's L1 gain, particle count (capped at the single-piece
    // budget; the rest into particle brightness <= 2), light peak (capped at the weight's peak), decal size (capped at the
    // weight's size) and how many of its pieces lay a decal (move_decals x gain, at most 8; the live-decal cap still holds).
    // W4 floor as with normalize. When the caps stop the move short of its target, GDL_SPFX_LOG=2 prints
    // "spfx floor: ... capped" with the share of the target it reaches. normalize and floor together: the larger gain.
    // calibration of the floor estimate (fxcore5 fit on 5 traced moves, turbo C kni / dwf, COMBODWF3, dwf class combo and
    // setup, std, own-category isolation + decal-masked + light-masked renders): L1 and particles x3 (ribbons, rings and
    // echoes ride on them), the light x0.27 (the L2 estimate is one light at full lit disc), decals as kCalDecal. The fit is
    // rough: estimate / measured 0.5..1.7 on those moves (docs/spfx_recipes.md)
    static constexpr float kCalDecal = 0.014f;
    static constexpr float kFloorCal = 1.0f, kFloorArt = 3.0f, kFloorLight = 0.27f;
    static constexpr float kFloorTarget[kWeightCount] = {0.14e-3f, 0.17e-3f, 2.6e-3f, 8.0e-3f, 14.0e-3f};
    void normalise(uint32_t live) {
        for (uint32_t i = 0; i < live; ++i) norm_l_[i] = norm_p_[i] = 1.0f;
        bool any = log_ >= 2;
        for (uint32_t i = 0; i < live && !any; ++i) any = recipes_[i].normalize > 0.0f || recipes_[i].floor > 0.0f;
        if (!any) return;
        const float screen = static_cast<float>(std::max(1u, view_.width) * std::max(1u, view_.height));
        const float vh = static_cast<float>(std::max(1u, view_.height));
        auto ppu = [&](float z) { return z > 1e-3f ? view_.vproj[1] / z * vh / std::max(view_.game_h, 1.0f) : 0.0f; };
        static constexpr float kGainL1[kWeightCount] = {0.30f, 0.45f, 0.65f, 0.85f, 1.05f};
        static constexpr float kBright[kWeightCount] = {0.45f, 0.6f, 0.75f, 0.9f, 1.0f};   // spfx_layer_particles.h kBright
        struct Move { float l1s = 0, parts_s = 0, l1 = 0, parts = 0, light = 0, area = 0, t_parts = 0, t_light = 0, dec = 0, gain = 1; uint8_t w = 0; uint16_t n = 0; };
        Move mv[kMaxEmitters];
        float foot_[kMaxEmitters];
        for (uint32_t i = 0; i < live; ++i) {
            const SpfxEmitter& e = f_.emitters[i];
            const SpfxRecipe& rc = recipes_[i];
            Move& m = mv[mid_[i]];
            const uint8_t w = std::min<uint8_t>(e.weight, kW4);
            m.w = std::max(m.w, w); ++m.n;
            const float k = ppu(e.view_centre[2]);
            const float disc = std::min(3.14159f * e.screen_radius * e.screen_radius, screen) / screen;
            const float foot = std::clamp(0.35f + 0.65f * e.screen_radius / (0.22f * vh), 0.35f, 1.0f);   // as the particle layer
            foot_[i] = foot;
            pl1_[i] = ppart_[i] = plight_[i] = pdec_[i] = 0.0f;
            if (!(e.flags & kEmitterVirtual)) m.area += disc;
            // L1 (the drawn additive art only): the art's own light on screen (draw brightness x disc) x the lift per unit of
            // art brightness (l1_lift / mean peak of the art); target: reference art (kNormRefBright, kNormRefRel) on the disc
            if (e.additive && !(cflags_[i] & kClassFlagNoEmissive) && !(e.flags & kEmitterPickupHidden) && (rc.layers & kLayerEmissive) && layer_on(kLayerEmissive)) {
                float mp = 0.0f; for (int b = 0; b < 16; ++b) mp += e.palette.peak_hist[b] * (b + 0.5f) / 16.0f;
                const float la = e.palette.valid && mp > 0.0f ? l1_lift(e.palette, l1_thr_[i]) / mp : kNormRefRel;   // no histogram: neutral
                pl1_[i] = kCalL1 * kGainL1[w] * (quality_ ? 1.25f : 1.0f) * (e.additive == 2 ? 0.6f : 1.0f) * rc.emissive * l1_k_[i] * la * std::min(e.brightness, 1.0f) * disc;
                m.l1 += pl1_[i];
                m.l1s += pl1_[i] / (quality_ ? 1.25f : 1.0f);   // (fxfinal) standard share: the floor ignores the high extras
            }
            // particles: the layer's count x brightness x the disc of one particle (0.15 u)
            const float pd = 0.15f * f_.unit * k, part = 3.14159f * pd * pd / screen;
            const float pb = (rc.layers & kLayerParticles) ? particle_demand(w, quality_) * rate_[i] * rc.count * foot : 0.0f;
            ppart_[i] = kCalParts * pb * kBright[w] * part;
            m.parts += ppart_[i];
            m.parts_s += ppart_[i] * particle_demand(w, 0) / std::max(particle_demand(w, quality_), 1e-6f);
            // light: the brightest piece of the move
            if (!(cflags_[i] & kClassFlagNoLight) && !(e.flags & kEmitterPickupHidden) && (rc.layers & kLayerLights)) {
                const float r = kBudget[w].light_radius * f_.unit * k;
                const float lit = kCalLight * std::min(3.14159f * r * r, screen) / screen * kAlbedo * kLitShare * kLightGain;
                const float inten = 0.35f + 0.65f * std::clamp(e.intensity, 0.0f, 1.0f);
                plight_[i] = light_peak(w, e.intensity) * inten * rc.light_intensity * lit * rc.light_radius * rc.light_radius;
                m.light = std::max(m.light, plight_[i]);
                m.t_light = std::max(m.t_light, light_peak(w, e.intensity) * inten * rc.light_intensity * lit);
            }
            // (fxcore5) L6 decal: a decal-laying piece of a weight with decals (as spfx_layer_decals.h: categorised art, not
            // power-ups or blood) adds its decal's screen square
            if (kBudget[w].decal_size > 0.0f && (rc.layers & kLayerDecals) && rc.decal_size > 0.0f && e.category != Category::kNone &&
                e.category != Category::kPowerUp && e.element != Element::kBlood && !(e.flags & kEmitterPickupHidden) && layer_on(kLayerDecals)) {
                const float side = 2.0f * 0.75f * kBudget[w].decal_size * rc.decal_size * f_.unit * k;
                pdec_[i] = kCalDecal * std::min(side * side, screen) / screen;
                m.dec += pdec_[i];
            }
            if (log_ >= 2 && e.additive && e.palette.valid)
                std::fprintf(stderr, "spfx l1: #%u %s %s W%u tex %08X lift %.4f at the default threshold, %.4f at %.2f, gain factor %.3f, brightness %.3f disc %.4f\n", i, category_name(e.category),
                             tier_name(e.tier), w, e.tex, l1_lift(e.palette, kL1Threshold), l1_lift(e.palette, l1_thr_[i]), l1_thr_[i], l1_k_[i], e.brightness, disc);
            if (mid_[i] == i) {   // the move's lead: the target particle budget (one piece's, full footprint)
                m.t_parts = (rc.layers & kLayerParticles) ? kCalParts * particle_demand(w, quality_) * rc.count * kBright[w] * part : 0.0f;
            }
        }
        for (uint32_t i = 0; i < live; ++i) {
            if (mid_[i] != i) continue;
            Move& m = mv[i];
            const SpfxRecipe& lr = recipes_[i];
            // normalize (fxcore4): unchanged; its estimate keeps the three fxcore4 terms
            const float est = m.l1 + m.parts + m.light;
            const float tgt = kCalL1 * kGainL1[m.w] * (quality_ ? 1.25f : 1.0f) * lr.emissive * kNormRefRel * kNormRefBright * m.area * ((lr.layers & kLayerEmissive) ? 1.0f : 0.0f) +
                              m.t_parts + m.t_light;
            const float nz = lr.normalize;
            float g = 1.0f;
            if (nz > 0.0f && est > 1e-9f && tgt > 0.0f) g = std::clamp(std::pow(tgt / est, nz), kNormMin, kNormMax);
            else if (nz > 0.0f && est <= 1e-9f && tgt > 0.0f) g = kNormMax;
            // floor (fxcore5): the full estimate (decals included) against floor x the weight's common target; lifts only
            const float fest = kFloorCal * (kFloorArt * (m.l1s + m.parts_s) + kFloorLight * m.light + m.dec);   // (fxfinal) standard share
            const float ftgt = lr.floor * lr.cap_boost * kFloorTarget[m.w];   // (fxfinal) cap_boost also scales the floor target (moves the estimate reads high)
            float gf = 1.0f;
            const float cb = lr.cap_boost, fmax = kNormMax * cb;   // (fxfinal) cap_boost scales the floor gain limit
            if (lr.floor > 0.0f) gf = fest > 1e-9f ? std::clamp(ftgt / fest, 1.0f, fmax) : fmax;
            m.gain = lr.floor > 0.0f ? std::max(nz > 0.0f ? g : 1.0f, gf) : g;
            if (log_ >= 2) {
                const SpfxEmitter& e = f_.emitters[i];
                std::fprintf(stderr, "spfx norm: move %u %s %s W%u owner %d pieces %u est %.6f (l1 %.6f parts %.6f light %.6f decals %.6f) target %.6f gain %.3f normalize %.2f floor %.2f floor_target %.6f floor_gain %.3f\n",
                             i, category_name(e.category), tier_name(e.tier), m.w, e.owner, m.n, est, m.l1, m.parts, m.light, m.dec, tgt, g, nz, lr.floor, ftgt, gf);
            }
        }
        // per-move reach after the gain (floor log): L1 x gain, particles x their capped gain x brightness, the light at its
        // capped gain, the decals as restored
        float r_sum[kMaxEmitters] = {}, r_light[kMaxEmitters] = {};
        for (uint32_t i = 0; i < live; ++i) {
            const SpfxRecipe& lr = recipes_[mid_[i]];
            const bool fl = lr.floor > 0.0f;
            if (!(lr.normalize > 0.0f) && !fl) continue;
            const SpfxEmitter& e = f_.emitters[i];
            SpfxRecipe& rc = recipes_[i];
            const Move& m = mv[mid_[i]];
            const float g = m.gain;
            const bool w4 = m.w >= kW4;
            // L1 gain (0.5..2 x)
            l1_k_[i] *= g;
            // particles: never above the piece's single-piece budget (share x 1 at full footprint); W4: exactly that
            const float cf = std::max(rc.count * foot_[i], 1e-3f);
            const float cb = rc.cap_boost;   // (fxfinal) per-move cap scale, 1 by default
            float gp = std::min(g, cb / cf);
            if (w4) gp = std::max(gp, 1.0f / cf);
            if (fl && gp < 1.0f) gp = 1.0f;   // the floor never lowers a piece
            if (rc.count > 0.0f) { rate_[i] *= gp; norm_p_[i] = gp; }
            // the up-gain the capped count could not carry goes into particle brightness (not a §3 budget; coverage unchanged)
            if (g > 1.0f && rc.count > 0.0f) f_.emitters[i].norm_bright = std::clamp(g / std::max(gp, 1e-3f), 1.0f, kNormMax * cb);
            // light: never above the weight's peak; W4: at least the full peak
            const float lk = std::max((0.35f + 0.65f * std::clamp(e.intensity, 0.0f, 1.0f)) * rc.light_intensity, 1e-3f);
            norm_l_[i] = std::min(g, cb / lk);
            if (w4) norm_l_[i] = std::max(norm_l_[i], 1.0f / lk);
            if (fl && norm_l_[i] < 1.0f) norm_l_[i] = 1.0f;
            // W4: the first piece starts a full ring
            if (w4 && e.move_rank == 0 && (rc.layers & kLayerDistortion)) rc.ring = 1.0f;
            float dk = 1.0f;
            if (fl && g > 1.0f && dec_on0_[i]) {
                // decals: size towards the weight's size (area x gain), and up to move_decals x gain pieces lay one
                const uint32_t n_dec = std::min<uint32_t>(8u, static_cast<uint32_t>(std::ceil(std::max<int8_t>(lr.move_decals, 0) * g - 1e-3f)));
                if (e.move_rank < n_dec) {
                    const float ds = std::min(cb, dec_size0_[i] * std::sqrt(g));
                    if (!((rc.layers & kLayerDecals) && rc.decal_size > 0.0f)) {
                        // a piece group_moves had stripped: its decal estimate as it would lay it
                        const float k = ppu(e.view_centre[2]);
                        const float side = 2.0f * 0.75f * kBudget[std::min<uint8_t>(e.weight, kW4)].decal_size * ds * f_.unit * k;
                        pdec_[i] = kCalDecal * std::min(side * side, screen) / screen;
                    } else {
                        dk = (ds * ds) / std::max(rc.decal_size * rc.decal_size, 1e-6f);
                    }
                    rc.layers |= kLayerDecals; rc.decal_size = ds;
                }
            }
            const uint16_t l = mid_[i];
            r_sum[l] += kFloorArt * (pl1_[i] * g + ppart_[i] * (rc.count > 0.0f ? gp * f_.emitters[i].norm_bright : 1.0f)) + ((rc.layers & kLayerDecals) ? pdec_[i] * dk : 0.0f);
            r_light[l] = std::max(r_light[l], plight_[i] * norm_l_[i]);
        }
        if (log_ >= 2)
            for (uint32_t i = 0; i < live; ++i) {
                if (mid_[i] != i || !(recipes_[i].floor > 0.0f)) continue;
                const Move& m = mv[i];
                const float ftgt = recipes_[i].floor * recipes_[i].cap_boost * kFloorTarget[m.w];
                const float reach = kFloorCal * (r_sum[i] + kFloorLight * r_light[i]);
                const SpfxEmitter& e = f_.emitters[i];
                std::fprintf(stderr, "spfx floor: move %u %s %s W%u owner %d pieces %u est %.6f target %.6f gain %.3f reach %.6f (%.0f %% of the target)%s\n", i,
                             category_name(e.category), tier_name(e.tier), m.w, e.owner, m.n, kFloorCal * (kFloorArt * (m.l1 + m.parts) + kFloorLight * m.light + m.dec), ftgt, m.gain, reach,
                             ftgt > 0.0f ? 100.0f * reach / ftgt : 0.0f, reach < 0.97f * ftgt ? " capped: the caps stop it short of the target" : "");
            }
    }
    void group_moves(uint32_t live) {
        uint64_t key[kMaxEmitters];
        float born[kMaxEmitters];
        uint16_t order[kMaxEmitters];
        // born in steps of 1e-4 s: "born together" has to be an exact equality for std::sort (a tolerance test is not a
        // strict weak ordering: a ~ b, b ~ c, a < c can form a cycle through the radius tie-break)
        int64_t born_q[kMaxEmitters];
        for (uint32_t i = 0; i < live; ++i) {
            SpfxEmitter& e = f_.emitters[i];
            e.move_size = 1; e.move_rank = 0; e.move_share = 1.0f;
            key[i] = light_group(e); born[i] = f_.game_time - e.age; order[i] = static_cast<uint16_t>(i);
            const double bq = std::isfinite(born[i]) ? std::floor(static_cast<double>(born[i]) * 1e4 + 0.5) : 0.0;
            born_q[i] = static_cast<int64_t>(std::clamp(bq, -9.0e15, 9.0e15));
            mid_[i] = static_cast<uint16_t>(i);
        }
        // one sort gives the moves and the ranks inside them: same key, then older (earlier born) first, then the larger piece,
        // then the earlier index (stable for a steady set)
        std::sort(order, order + live, [&](uint16_t a, uint16_t b) {
            if (key[a] != key[b]) return key[a] < key[b];
            if (born_q[a] != born_q[b]) return born_q[a] < born_q[b];
            const float ra = f_.emitters[a].radius, rb = f_.emitters[b].radius;
            if (ra != rb) return ra > rb;
            return a < b;
        });
        for (uint32_t k = 0; k < live;) {
            const uint16_t lead = order[k];
            uint32_t n = 1;   // a move: same key, born within kMoveWindow of its first piece
            while (k + n < live && key[order[k + n]] == key[lead] && born[order[k + n]] - born[lead] <= kMoveWindow) ++n;
            if (n > 1) {
                const SpfxRecipe& lr = recipes_[lead];
                const float share = std::min(lr.move_particles, static_cast<float>(n)) / static_cast<float>(n);
                const uint32_t decals = static_cast<uint32_t>(std::max<int8_t>(lr.move_decals, 0)), rings = static_cast<uint32_t>(std::max<int8_t>(lr.move_rings, 0));
                for (uint32_t r = 0; r < n; ++r) {
                    const uint16_t i = order[k + r];
                    SpfxEmitter& e = f_.emitters[i];
                    e.move_size = static_cast<uint8_t>(std::min<uint32_t>(n, 255));
                    e.move_rank = static_cast<uint8_t>(std::min<uint32_t>(r, 255));
                    e.move_share = share;
                    rate_[i] = share;                // replaces the 1/sqrt(n) stream share (same pieces, stricter)
                    mid_[i] = lead;
                    SpfxRecipe& rc = recipes_[i];
                    if (r >= decals) { rc.decal_size = 0.0f; rc.layers &= ~kLayerDecals; }
                    if (r >= rings) { rc.ring = 0.0f; rc.haze = 0.0f; }
                }
            }
            k += n;
        }
    }
    // (boss_fx) the light of a boss attack: x1.5 (the boss fight of the ray-traced path uses x1.6) and a flicker of +-10 % at
    // about 8 Hz, per emitter phase; an eye / mouth glow (kClassFlagPulse) breathes +-30 % at about 1.3 Hz instead. Presentation only.
    static constexpr float kBossLightGain = 1.5f, kBossLightRadius = 1.25f;
    static float boss_light_gain(uint8_t cflags, uint64_t id, float time) {
        if (!(cflags & kClassFlagBoss)) return 1.0f;
        const float phase = static_cast<float>(id & 0xFFFFu) * (6.2831853f / 65536.0f);
        if (cflags & kClassFlagPulse) return kBossLightGain * (1.0f + 0.3f * std::sin(time * 8.2f + phase));
        return kBossLightGain * (1.0f + 0.1f * std::sin(time * 50.0f + phase));
    }
    // One light group per effect: the pieces of one move (a turbo C is a dozen props, a blast 13 flip-books) light the scene
    // as ONE light, not one per piece. Owned art groups by owner + category + tier, unowned art by map entry and a 4 u cell.
    uint64_t light_group(const SpfxEmitter& e) const {
        // shots: one light per volley (3WAY / 5WAY): same owner (or same map entry when unowned) and born in the same
        // 2-frame (1/30 s) window
        if (e.category == Category::kShot && !(e.flags & kEmitterVirtual)) {
            const uint64_t born = static_cast<uint64_t>(static_cast<int64_t>(std::floor((f_.game_time - e.age) * 30.0f + 0.5f))) & 0xFFFFFFull;
            return (1ull << 62) | (e.owner >= 0 ? (static_cast<uint64_t>(e.owner) << 56) | (static_cast<uint64_t>(e.tier) << 48) : (1ull << 61) | (static_cast<uint64_t>(e.entry) << 32)) | born;
        }
        if (e.owner >= 0) return (1ull << 63) | (static_cast<uint64_t>(e.owner) << 40) | (static_cast<uint64_t>(e.category) << 32) | e.tier;
        const float cell = 4.0f * f_.unit;
        auto q = [&](float v) { return static_cast<uint64_t>(static_cast<int64_t>(std::floor(v / cell)) & 0xFFFF); };
        return (static_cast<uint64_t>(e.entry) << 48) | (q(e.centre[0]) << 32) | (q(e.centre[1]) << 16) | q(e.centre[2]);
    }
    void build_lights() {
        f_.light_count = 0;
        if (!layer_on(kLayerLights)) return;
        struct Group { uint64_t key; float peak, wsum, pos[3], vpos[3]; uint32_t best; float best_peak; uint8_t w; float rr; bool rim; };
        Group groups[kMaxEmitters];
        uint32_t n = 0;
        for (uint32_t i = 0; i < f_.emitter_count; ++i) {
            const SpfxEmitter& e = f_.emitters[i];
            if ((cflags_[i] & kClassFlagNoLight) || (e.flags & kEmitterPickupHidden)) continue;
            if (e.recipe && !(e.recipe->layers & kLayerLights)) continue;
            const float peak = boss_light_gain(cflags_[i], e.id, f_.game_time) * light_peak(e.weight, e.intensity) * light_scale_[std::min<uint8_t>(e.weight, kW4)] * (0.35f + 0.65f * e.intensity) * (e.recipe ? e.recipe->light_intensity : 1.0f) * norm_l_[i];
            if (peak < 0.03f) continue;
            const uint64_t key = light_group(e);
            uint32_t g = 0;
            while (g < n && groups[g].key != key) ++g;
            if (g == n) { groups[n++] = Group{key, 0.0f, 0.0f, {}, {}, i, -1.0f, 0, 1.0f, false}; }
            Group& G = groups[g];
            G.peak = std::max(G.peak, peak);                 // the group's light is its brightest piece, not their sum
            for (int c = 0; c < 3; ++c) { G.pos[c] += e.centre[c] * peak; G.vpos[c] += e.view_centre[c] * peak; }
            G.wsum += peak;
            if (peak > G.best_peak) { G.best_peak = peak; G.best = i; G.w = std::min<uint8_t>(e.weight, kW4); G.rr = e.recipe ? std::max(e.recipe->light_radius, 0.05f) : 1.0f; }
        }
        // (fxcore3) hero rim light of a virtual aura (recipe hero_rim > 0): one light per hero on the body (60 % of its height),
        // 0.9 u towards the camera, up to the W1 peak x hero_rim, so a W0 rage aura visibly lights its owner (its own light sits
        // at the feet and lights mostly the floor)
        // (fxcore5) the strongest power-up aura and the strongest other aura (rage) of a hero add up, capped at the most one
        // aura reaches (W1 peak x light scale); the light takes the power-up aura's colour. One kind alone: as before.
        float rim_pk[4][2] = {};
        int16_t rim_best[4][2] = {{-1, -1}, {-1, -1}, {-1, -1}, {-1, -1}};
        for (uint32_t i = 0; i < f_.emitter_count; ++i) {
            const SpfxEmitter& e = f_.emitters[i];
            if (!(e.flags & kEmitterVirtual) || !e.recipe || !(e.recipe->hero_rim > 0.0f) || !(e.recipe->layers & kLayerLights)) continue;
            if (e.owner < 0 || e.owner > 3 || !f_.heroes[e.owner].present) continue;
            const float peak = kBudget[kW1].light_peak * e.recipe->hero_rim * (0.35f + 0.65f * e.intensity) * light_scale_[kW0];
            if (peak < 0.03f) continue;
            const int kd = e.category == Category::kPowerUp ? 0 : 1;
            if (peak > rim_pk[e.owner][kd]) { rim_pk[e.owner][kd] = peak; rim_best[e.owner][kd] = static_cast<int16_t>(i); }
        }
        for (uint32_t i = 0; i < f_.emitter_count && n < kMaxEmitters; ++i) {
            const SpfxEmitter& e = f_.emitters[i];
            if (!(e.flags & kEmitterVirtual) || !e.recipe || !(e.recipe->hero_rim > 0.0f) || !(e.recipe->layers & kLayerLights)) continue;
            if (e.owner < 0 || e.owner > 3 || !f_.heroes[e.owner].present) continue;
            const SpfxHero& h = f_.heroes[e.owner];
            float peak = kBudget[kW1].light_peak * e.recipe->hero_rim * (0.35f + 0.65f * e.intensity) * light_scale_[kW0];
            if (peak < 0.03f) continue;
            if (rim_best[e.owner][0] >= 0 && rim_best[e.owner][1] >= 0) {
                if (static_cast<int16_t>(i) != rim_best[e.owner][0]) continue;   // composed: one light, at the power-up aura
                peak = std::min(rim_pk[e.owner][0] + rim_pk[e.owner][1], kBudget[kW1].light_peak * light_scale_[kW0]);
            }
            const float hh = h.height > 0.1f && h.height < 100.0f ? h.height : 2.0f * f_.unit;
            float p[3] = {h.feet[0], h.feet[1] + 0.6f * hh, h.feet[2]}, d[3], dl = 0.0f;
            for (int c = 0; c < 3; ++c) { d[c] = view_.camera_pos[c] - p[c]; dl += d[c] * d[c]; }
            dl = std::sqrt(dl);
            if (dl > 1e-3f) for (int c = 0; c < 3; ++c) p[c] += d[c] / dl * std::min(0.9f * f_.unit, 0.5f * dl);
            const uint64_t key = (0xB1ull << 56) | static_cast<uint64_t>(e.owner);
            uint32_t g = 0;
            while (g < n && groups[g].key != key) ++g;
            if (g == n) groups[n++] = Group{key, 0.0f, 0.0f, {}, {}, i, -1.0f, kW0, 1.2f, true};
            Group& G = groups[g];
            if (peak <= G.peak) continue;
            G.peak = G.best_peak = G.wsum = peak; G.best = i;
            for (int c = 0; c < 3; ++c) {
                G.pos[c] = p[c] * peak;
                G.vpos[c] = (view_.view[c][0] * p[0] + view_.view[c][1] * p[1] + view_.view[c][2] * p[2] + view_.view[c][3]) * peak;
            }
        }
        std::sort(groups, groups + n, [](const Group& a, const Group& b) { return a.peak > b.peak; });
        n = std::min<uint32_t>(n, kMaxLights);
        // the global cap on the sum of light peaks (§3) holds for the lights themselves: a further proportional scale
        float sum = 0.0f;
        for (uint32_t k = 0; k < n; ++k) sum += groups[k].peak;
        const float cap_scale = sum > kCaps[quality_].light_sum ? kCaps[quality_].light_sum / sum : 1.0f;
        for (uint32_t k = 0; k < n; ++k) {
            const Group& G = groups[k];
            const SpfxEmitter& e = f_.emitters[G.best];
            SpfxLight& l = f_.lights[f_.light_count++];
            // position: the peak-weighted centre of the group's pieces, pulled back to within the brightest piece's own radius
            // (never past the weight's light radius) of that piece's centre: a wide card or a spread group cannot move the light
            // off the effect (a 48-unit COMBO_REDPP ray fan, the setup cards of two players)
            const float wr = kBudget[G.w].light_radius * f_.unit * G.rr * ((cflags_[G.best] & kClassFlagBoss) ? kBossLightRadius : 1.0f);
            for (int c = 0; c < 3; ++c) { l.world_pos[c] = G.pos[c] / G.wsum; l.view_pos[c] = G.vpos[c] / G.wsum; }
            if (!G.rim) {
                const float lim = std::min(e.radius, wr);
                float d2 = 0.0f;
                for (int c = 0; c < 3; ++c) { const float d = l.world_pos[c] - e.centre[c]; d2 += d * d; }
                if (d2 > lim * lim) {
                    const float pull = d2 > 1e-12f ? lim / std::sqrt(d2) : 0.0f;
                    for (int c = 0; c < 3; ++c) { l.world_pos[c] = e.centre[c] + (l.world_pos[c] - e.centre[c]) * pull; l.view_pos[c] = e.view_centre[c] + (l.view_pos[c] - e.view_centre[c]) * pull; }
                }
            }
            // colour from the art: core and rim blended, normalised to a peak of 1 and kept at most 60 % saturated (a pure red rim
            // gives 1, 0.4, 0.4), so a light warms or cools what it falls on without repainting it; the slot accent never colours it
            float mix[3], top = 0.0f;
            for (int c = 0; c < 3; ++c) { mix[c] = std::max(0.5f * e.palette.rim[c] + 0.5f * e.palette.core[c], 0.0f); top = std::max(top, mix[c]); }
            for (int c = 0; c < 3; ++c) l.rgb[c] = top > 1e-4f ? kLightWhite + (1.0f - kLightWhite) * (mix[c] / top) : 1.0f;
            l.intensity = G.peak * cap_scale;
            // range: the weight's radius (section 3) x the recipe's light radius, shrunk with the light scaler; never the mesh radius
            l.range = std::min(wr * (0.6f + 0.4f * light_scale_[G.w]), wr);
            l.emitter = G.best;
        }
        f_.used.light_sum = sum * cap_scale;
        f_.used.lights = f_.light_count;
        // shadowed lights (high only): the nearest ones to the camera inside the cap
        uint32_t cap = kCaps[quality_].shadowed_lights;
        if (f_.adapt.shadowed < 1.0f) cap = static_cast<uint32_t>(static_cast<float>(cap) * f_.adapt.shadowed);   // (fxperf) §7.6 step 1
        if (cap) {
            uint32_t order[kMaxLights];
            for (uint32_t k = 0; k < f_.light_count; ++k) order[k] = k;
            std::sort(order, order + f_.light_count, [&](uint32_t a, uint32_t b) { return f_.lights[a].view_pos[2] < f_.lights[b].view_pos[2]; });
            for (uint32_t k = 0; k < std::min(cap, f_.light_count); ++k) f_.lights[order[k]].shadowed = true;
            f_.used.shadowed = std::min(cap, f_.light_count);
        }
    }
    // Screen accents (L8 reads them): a flash at the birth of each W3 / W4 effect (2 / 3 frames, <= 15 % / 25 % of the
    // screen), a kick (0.3 / 0.6). All capped at kCaps.flash, zero with special_fx_flash off or reduced motion.
    void build_accents() {
        f_.flash = 0.0f; f_.kick = 0.0f; f_.tint = 0.0f;
        if (!f_.flash_enabled) { flashes_.clear(); flash_once_.clear(); return; }
        for (uint32_t i = 0; i < f_.emitter_count; ++i) {
            const SpfxEmitter& e = f_.emitters[i];
            if (!(e.flags & kEmitterNew) || e.weight < kW3 || !(e.flags & kEmitterOwnerAction) || (e.flags & kEmitterContext)) continue;
            const float rf = e.recipe ? ((e.recipe->layers & kLayerScreen) ? e.recipe->flash : 0.0f) : 1.0f;
            if (rf <= 0.0f) continue;
            // one flash per move: the pieces of one effect (card, sphere, class prop, shield...) are born over a few frames;
            // only the first, or a heavier one (the W4 finisher after the W3 setup), flashes within kFlashOnce seconds
            const uint64_t fk = e.owner >= 0 ? ((static_cast<uint64_t>(e.owner) << 8) | static_cast<uint64_t>(e.category) | (1ull << 63)) : light_group(e);
            {
                auto fit = flash_once_.find(fk);
                if (fit != flash_once_.end() && f_.game_time >= fit->second.first && f_.game_time - fit->second.first < kFlashOnce && e.weight <= fit->second.second) continue;
                if (flash_once_.size() > 64) flash_once_.clear();
                flash_once_[fk] = {f_.game_time, e.weight};
            }
            const WeightBudget& b = kBudget[std::min<uint8_t>(e.weight, kW4)];
            Flash fl;
            fl.start = f_.game_time; fl.life = b.flash_frames / 60.0f; fl.cover = b.flash_cover * e.scale * rf; fl.kick = b.kick * e.scale * rf;
            std::memcpy(fl.rgb, e.palette.core, 12);
            float px = 0, py = 0;
            spfx_project(view_, e.view_centre, px, py);
            fl.uv[0] = px / std::max(1u, view_.width); fl.uv[1] = py / std::max(1u, view_.height);
            if (flashes_.size() < 16) flashes_.push_back(fl);
        }
        float best = 0.0f;
        for (auto it = flashes_.begin(); it != flashes_.end();) {
            const float age = f_.game_time - it->start;
            if (age < 0.0f || age > std::max(it->life, 0.25f)) { it = flashes_.erase(it); continue; }
            const float k = age < it->life ? 1.0f - age / std::max(it->life, 1e-3f) : 0.0f;
            const float c = it->cover * k;
            f_.flash += c;
            if (c > best) { best = c; std::memcpy(f_.flash_rgb, it->rgb, 12); f_.flash_centre[0] = it->uv[0]; f_.flash_centre[1] = it->uv[1]; }
            const float kk = it->kick * std::exp(-age * 18.0f);
            if (kk > f_.kick) { f_.kick = kk; f_.kick_dir[0] = it->uv[0] - 0.5f; f_.kick_dir[1] = it->uv[1] - 0.5f; }
            ++it;
        }
        f_.flash = std::min(f_.flash, kCaps[quality_].flash);
        f_.used.flash = f_.flash;
    }
    // (fxcore5) per-piece colour log (spfx_colorlog.h): F and E records of this frame
    void color_log(std::FILE* cl) const {
        std::fprintf(cl, "F %llu %.4f %u\n", static_cast<unsigned long long>(f_.frame), f_.game_time, static_cast<unsigned>(quality_));
        for (uint32_t i = 0; i < f_.emitter_count; ++i) {
            const SpfxEmitter& e = f_.emitters[i];
            float mix[3];
            for (int c = 0; c < 3; ++c) mix[c] = std::max(0.5f * e.palette.rim[c] + 0.5f * e.palette.core[c], 0.0f);
            std::fprintf(cl, "E %llu %u %s %d %s %s %u %d %u %u %u %.3f %.1f %04X %d art %.3f %.3f %.3f rim %.3f %.3f %.3f core %.3f %.3f %.3f light %.3f %.3f %.3f\n",
                         static_cast<unsigned long long>(f_.frame), i, category_name(e.category), e.cls, tier_name(e.tier), map_.part_name(e.part).empty() ? "-" : map_.part_name(e.part).c_str(),
                         e.weight, e.owner, mid_[i], e.move_rank, e.flags, e.intensity, e.screen_radius, e.entry, e.recipe ? e.recipe->source : -1,
                         art_rim_[i][0], art_rim_[i][1], art_rim_[i][2], e.palette.rim[0], e.palette.rim[1], e.palette.rim[2],
                         e.palette.core[0], e.palette.core[1], e.palette.core[2], mix[0], mix[1], mix[2]);
        }
        std::fflush(cl);
    }
    void log_frame() {
        std::fprintf(stderr, "spfx: frame %llu t %.3f emitters %u (draws %u, culled %u) lights %u (sum %.2f, shadowed %u) particles %u cover %.3f rings %u decals %u flash %.2f kick %.2f scale %.2f %.2f %.2f %.2f %.2f unit %.2f cpu %.4f ms (scan %.4f)\n",
                     static_cast<unsigned long long>(f_.frame), f_.game_time, f_.emitter_count, adds_, f_.used.culled, f_.light_count, f_.used.light_sum, f_.used.shadowed,
                     f_.used.particles, f_.used.coverage, f_.used.rings, f_.used.decals, f_.flash, f_.kick, f_.used.weight_scale[0], f_.used.weight_scale[1],
                     f_.used.weight_scale[2], f_.used.weight_scale[3], f_.used.weight_scale[4], f_.unit, cpu_ms_, scan_ms_);
        if (log_ < 2) return;
        for (uint32_t i = 0; i < f_.emitter_count; ++i) {
            const SpfxEmitter& e = f_.emitters[i];
            float sx = -1.0f, sy = -1.0f;   // screen position (target pixels): the draw-presence guard reads it
            spfx_project(view_, e.view_centre, sx, sy);
            std::fprintf(stderr, "spfx:   scr %.0f %.0f\n", sx, sy);
            std::fprintf(stderr, "spfx:   #%u %s %s cls %d tier %u W%u owner %d node %08X tex %08X src %u add %u age %.2f int %.2f scale %.2f r %.2f (%.0f px) at %.1f %.1f %.1f z %.1f rim %.2f %.2f %.2f entry %04X recipe %d%s%s%s\n",
                         i, category_name(e.category), element_name(e.element), e.cls, e.tier, e.weight, e.owner, e.node, e.tex, e.source, e.additive, e.age, e.intensity, e.scale,
                         e.radius, e.screen_radius, e.centre[0], e.centre[1], e.centre[2], e.view_centre[2], e.palette.rim[0], e.palette.rim[1], e.palette.rim[2], e.entry,
                         e.recipe ? e.recipe->source : -1, (e.flags & kEmitterNew) ? " new" : "", (e.flags & kEmitterVirtual) ? " virtual" : "",
                         (e.flags & kEmitterContext) ? " context" : "");
        }
        for (int p = 0; p < 4; ++p) {
            const SpfxHero& h = f_.heroes[p];
            if (h.present) std::fprintf(stderr, "spfx:   hero %d kind %d slot %d action 0x%02X (W%d %s) rage %.0f centre %.1f %.1f %.1f feet %.1f %.1f %.1f height %.2f partner %d\n", p, h.kind, h.slot,
                                        h.action, h.action_weight == 0xFF ? -1 : h.action_weight, category_name(h.action_category), h.rage, h.centre[0], h.centre[1], h.centre[2],
                                        h.feet[0], h.feet[1], h.feet[2], h.height, h.partner);
        }
    }

    struct Flash { float start = 0, life = 0, cover = 0, kick = 0; float rgb[3] = {1, 1, 1}; float uv[2] = {0.5f, 0.5f}; };

    // ---- trigger rules -> virtual emitters
    struct HeroPrev {
        bool valid = false, vel_ok = false;
        int32_t action = 0;
        float rage = 0.0f;
        uint32_t power = 0, weapon = 0, f8 = 0;
        int32_t kinds[10] = {};
        float health = 0.0f, hit_damage = 0.0f;
        int32_t gold = 0, potions = 0;
        float pos[3] = {}, vel[2] = {};
    };
    struct Virtual {
        uint64_t id = 0;
        uint16_t rule = 0;
        int8_t owner = -1, hero = -1;   // owner = the hero whose change fired the rule; hero = the anchor hero
        float start = 0.0f, life = 0.4f;
        float last_on = 0.0f;           // level rules: last time the condition held
        bool level = false;
        float pos[3] = {};
    };
    struct Pickup { uint64_t id; float pos[3]; };
    std::vector<Pickup> pickups_, pickups_now_;   // power-up art seen last frame / this frame (item_collected)
    static uint32_t word_of(const SpfxHero& h, uint8_t w) { return w == kWordF4 ? h.power_flags : w == kWordF8 ? h.flags_f8 : h.weapon_flags; }
    static uint32_t word_prev(const HeroPrev& p, uint8_t w) { return w == kWordF4 ? p.power : w == kWordF8 ? p.f8 : p.weapon; }
    static constexpr size_t kMaxVirtuals = 32;
    static constexpr float kOneShotMaxLife = 2.0f;   // longer non-level rules stay streams (rate-based)
    static bool in_set(const uint32_t set[4], int32_t a) { return a >= 0 && a < 128 && (set[a >> 5] >> (a & 31) & 1u); }
    static bool set_empty(const uint32_t set[4]) { return !(set[0] | set[1] | set[2] | set[3]); }
    void anchor_point(const TriggerRule& r, int hero, float out[3]) const {
        const SpfxHero& h = f_.heroes[hero];
        // the ground position +0x34 (fxcore3: +0x44 is ~4.4 u above the feet, above the head of a 2.5 u hero); the centre
        // anchors are half the body height above it
        std::memcpy(out, h.feet, 12);
        if (r.anchor == kAnchorHeroCentre || r.anchor == kAnchorPartnerCentre)
            out[1] += 0.5f * (h.height > 0.1f && h.height < 100.0f ? h.height : 2.0f * f_.unit);
    }
    // Detects the hero state changes of this frame (only when game time moved: a repeated or paused frame fires nothing)
    // and starts the virtual emitters of the matching rules.
    void update_triggers() {
        const std::vector<TriggerRule>& rules = map_.triggers();
        if (!(f_.dt > 0.0f) || rules.empty()) return;
        pickups_now_.clear();
        for (uint32_t i = 0; i < f_.emitter_count; ++i) {
            const SpfxEmitter& e = f_.emitters[i];
            if (e.category == Category::kPowerUp && e.source == 0 && !(e.flags & kEmitterVirtual) && pickups_now_.size() < 64) {
                Pickup q; q.id = e.id; std::memcpy(q.pos, e.centre, 12); pickups_now_.push_back(q);
            }
        }
        for (int p = 0; p < 4; ++p) {
            const SpfxHero& h = f_.heroes[p];
            HeroPrev& hp = prev_[p];
            if (!h.present) { hp.valid = false; continue; }
            float vel[2] = {(h.centre[0] - hp.pos[0]) / f_.dt, (h.centre[2] - hp.pos[2]) / f_.dt};
            const float sp = std::sqrt(vel[0] * vel[0] + vel[1] * vel[1]);
            const bool vel_ok = hp.valid && sp < 60.0f * f_.unit;            // not a respawn / teleport
            if (hp.valid)
                for (size_t ri = 0; ri < rules.size() && ri < EffectMap::kMaxTriggers; ++ri) {
                    const TriggerRule& r = rules[ri];
                    if (r.cls != -2 && r.cls != h.cls) continue;
                    bool fire = false;
                    switch (r.kind) {
                    case kTrigActionEnter: fire = h.action != hp.action && in_set(r.actions, h.action) && (set_empty(r.during) || in_set(r.during, hp.action)); break;
                    case kTrigActionExit: fire = h.action != hp.action && in_set(r.actions, hp.action) && (set_empty(r.during) || in_set(r.during, h.action)); break;
                    case kTrigRageCross: fire = hp.rage < r.rage - 1e-3f && h.rage >= r.rage - 1e-3f; break;
                    case kTrigRageAbove: fire = h.rage >= r.rage - 1e-3f; break;
                    case kTrigPowerRise: fire = ((h.power_flags & ~hp.power) & r.mask) != 0; break;
                    case kTrigWeaponRise: fire = ((h.weapon_flags & ~hp.weapon) & r.mask) != 0; break;
                    case kTrigPowerKind:
                        for (int k = 0; k < 10 && !fire; ++k) {
                            const int32_t kind = h.power_kinds[k];
                            if (!kind || (r.power_kind && kind != r.power_kind)) continue;
                            bool had = false;
                            for (int j = 0; j < 10; ++j) had = had || hp.kinds[j] == kind;
                            fire = !had;
                        }
                        break;
                    case kTrigBounce: {
                        if (!hp.vel_ok || !vel_ok) break;
                        const float s0 = std::sqrt(hp.vel[0] * hp.vel[0] + hp.vel[1] * hp.vel[1]), min = r.bounce_speed * f_.unit;
                        fire = s0 > min && sp > min && hp.vel[0] * vel[0] + hp.vel[1] * vel[1] < -0.3f * s0 * sp;
                        break;
                    }
                    case kTrigFlagRise: fire = r.flag.on(word_of(h, r.flag.word)) && !r.flag.on(word_prev(hp, r.flag.word)); break;
                    case kTrigFlagFall: fire = !r.flag.on(word_of(h, r.flag.word)) && r.flag.on(word_prev(hp, r.flag.word)); break;
                    case kTrigFlagActive: fire = r.flag.on(word_of(h, r.flag.word)); break;
                    case kTrigPowerActive: for (int k = 0; k < 10 && !fire; ++k) fire = h.power_kinds[k] == r.power_kind; break;
                    case kTrigCounterRise: fire = r.counter == kCounterGold ? h.gold > hp.gold : h.potions > hp.potions; break;
                    case kTrigHitTaken: fire = hero_took_hit(h.health,hp.health,h.hit_damage,hp.hit_damage); break;
                    case kTrigItemCollected:
                        // power-up art seen last frame, gone now, within 2 u of this hero's feet
                        for (const Pickup& q : pickups_) {
                            bool still = false;
                            for (const Pickup& n : pickups_now_) still = still || n.id == q.id;
                            if (still) continue;
                            const float dx = q.pos[0] - h.centre[0], dz = q.pos[2] - h.centre[2];
                            if (dx * dx + dz * dz < 4.0f * f_.unit * f_.unit && std::fabs(q.pos[1] - h.centre[1]) < 3.0f * f_.unit) { fire = true; std::memcpy(item_pos_, q.pos, 12); break; }
                        }
                        break;
                    default: break;
                    }
                    if (fire && r.has_while) fire = r.while_flag.on(word_of(h, r.while_flag.word));
                    if (fire && r.level) {
                        // level rule: one emitter per (rule, hero) kept alive while the condition holds
                        bool found = false;
                        for (Virtual& v : virtuals_) if (v.level && v.rule == ri && v.owner == p) { v.last_on = f_.game_time; found = true; }
                        if (found) continue;
                    }
                    if (fire && r.kind != kTrigActionEnter && r.kind != kTrigActionExit && !set_empty(r.during)) fire = in_set(r.during, h.action);
                    if (!fire) continue;
                    if (!r.level && f_.game_time - fired_[ri][p] < std::max(r.cooldown, 0.15f) && fired_[ri][p] > -1e8f) continue;
                    int anchor = p;
                    if (r.anchor == kAnchorPartnerCentre || r.anchor == kAnchorPartnerFeet) {
                        anchor = h.partner;
                        if (anchor < 0 || anchor > 3 || !f_.heroes[anchor].present) continue;
                    }
                    fired_[ri][p] = f_.game_time;
                    Virtual v;
                    v.rule = static_cast<uint16_t>(ri); v.owner = static_cast<int8_t>(p); v.hero = static_cast<int8_t>(anchor);
                    v.start = f_.game_time; v.life = r.life;
                    v.level = r.level; v.last_on = f_.game_time;
                    anchor_point(r, anchor, v.pos);
                    if (r.anchor == kAnchorItem && r.kind == kTrigItemCollected) std::memcpy(v.pos, item_pos_, 12);
                    uint64_t x = 0x9E3779B97F4A7C15ull * (ri + 1) ^ (static_cast<uint64_t>(p) << 56) ^ static_cast<uint64_t>(static_cast<int64_t>(f_.game_time * 1000.0f));
                    x ^= x >> 31; x *= 0xBF58476D1CE4E5B9ull; x ^= x >> 29;
                    v.id = x | (1ull << 63);
                    if (virtuals_.size() >= kMaxVirtuals) virtuals_.erase(virtuals_.begin());
                    virtuals_.push_back(v);
                    if (log_ >= 2) std::fprintf(stderr, "spfx: trigger %zu (%s) fired for hero %d action 0x%02X -> 0x%02X rage %.0f, %s %s W%u life %.2f\n", ri, r.id.c_str(), p, hp.action, h.action,
                                                h.rage, category_name(r.category), tier_name(r.tier), r.weight, r.life);
                }
            hp.valid = true; hp.vel_ok = vel_ok;
            hp.vel[0] = vel[0]; hp.vel[1] = vel[1];
            hp.action = h.action; hp.rage = h.rage; hp.power = h.power_flags; hp.weapon = h.weapon_flags; hp.f8 = h.flags_f8;
            hp.health = h.health; hp.hit_damage = h.hit_damage; hp.gold = h.gold; hp.potions = h.potions;
            std::memcpy(hp.kinds, h.power_kinds, sizeof hp.kinds);
            std::memcpy(hp.pos, h.centre, 12);
        }
        pickups_.swap(pickups_now_);
    }
    // The live virtual emitters join the frame's emitter list (no batch key: L1 never sees them; the owner is fixed).
    void add_virtuals() {
        const std::vector<TriggerRule>& rules = map_.triggers();
        for (auto it = virtuals_.begin(); it != virtuals_.end();) {
            const float age = f_.game_time - it->start;
            const float off = f_.game_time - it->last_on;   // level rules: time since the condition last held
            if (it->rule >= rules.size() || age < 0.0f || (it->level ? off > it->life : age > it->life)) { it = virtuals_.erase(it); continue; }
            if (f_.emitter_count >= kMaxEmitters) { ++it; continue; }
            const TriggerRule& r = rules[it->rule];
            const uint32_t i = f_.emitter_count++;
            SpfxEmitter& e = f_.emitters[i];
            e = SpfxEmitter{};
            e.id = it->id;
            const SpfxHero& h = f_.heroes[it->owner];
            e.category = r.category; e.cls = h.cls; e.tier = r.tier; e.part = r.part; e.weight = std::min<uint8_t>(r.weight, kW4);
            e.element = r.element_owner || r.element == Element::kNone ? class_element(h.cls) : r.element;
            if (e.element == Element::kNone) e.element = Element::kLight;
            e.entry = static_cast<uint16_t>(0x4000u | it->rule);
            e.source = 4; e.additive = 0;
            if (r.follow && it->hero >= 0 && f_.heroes[it->hero].present) anchor_point(r, it->hero, it->pos);
            std::memcpy(e.centre, it->pos, 12);
            e.world[0] = e.world[4] = e.world[8] = 1.0f;
            std::memcpy(e.world + 9, it->pos, 12);
            static constexpr float kRadius[kWeightCount] = {0.5f, 0.75f, 1.0f, 1.5f, 2.0f};
            e.radius = (r.radius > 0.0f ? r.radius : kRadius[e.weight]) * f_.unit;
            e.intensity = std::max(0.02f, 1.0f - (it->level ? off : age) / std::max(it->life, 1e-3f));
            element_colour(e.element, e.palette.rim); element_colour(e.element, e.palette.core);
            for (float& k : e.palette.core) k = 0.5f + 0.5f * k;
            e.palette.core_luma = 0.2126f * e.palette.core[0] + 0.7152f * e.palette.core[1] + 0.0722f * e.palette.core[2];
            e.flags = kEmitterVirtual | kEmitterOwnerAction;
            if (!it->level && it->life > 0.0f && it->life <= kOneShotMaxLife) { e.flags |= kEmitterOneShot; e.life = it->life; }
            fold_[i] = ~e.id;
            slot_[i] = -1;
            for (int k = 0; k < 4; ++k) actions_[i][k] = 0;
            cflags_[i] = r.flags;
            ctx_[i] = 0; ctx_tier_[i] = ctx_part_[i] = 0xFF;
            alt_n_[i] = 0;
            vowner_[i] = it->owner;
            ++it;
        }
    }
    // cooldown stamps and last frame's power-up art: they are game-time values, so a restart (game time jumps back) or a flush
    // must forget them, or a rule stays on cooldown (negative elapsed time) until the clock passes its old firing time
    void reset_trigger_history() { for (auto& row : fired_) for (float& t : row) t = -1e9f; pickups_.clear(); pickups_now_.clear(); }
    HeroPrev prev_[4];
    float item_pos_[3] = {};
    float fired_[EffectMap::kMaxTriggers][4] = {};
    std::vector<Virtual> virtuals_;
    uint8_t ctx_[kMaxEmitters] = {}, ctx_tier_[kMaxEmitters] = {}, ctx_part_[kMaxEmitters] = {};
    uint8_t alt_n_[kMaxEmitters] = {};               // (fxcore5) conditional name entries (power shots) of each drawn emitter
    uint16_t alt_[kMaxEmitters][6] = {};
    int8_t vowner_[kMaxEmitters] = {};
    SpfxFrame f_;
    SpfxView view_;
    EffectMap map_;
    RecipeBook book_;
    std::unordered_map<uint64_t, const RecipeEntry*> recipe_cache_;   // (category, class, tier, part) -> best entry
    SpfxRecipe recipes_[kMaxEmitters];
    float l1_thr_[kMaxEmitters] = {}, l1_k_[kMaxEmitters] = {};   // (fxcore4) L1 hot threshold and lift_floor gain factor
    uint16_t mid_[kMaxEmitters] = {};                               // (fxcore4) the move (its lead emitter) of each emitter
    float norm_l_[kMaxEmitters] = {}, norm_p_[kMaxEmitters] = {};   // (fxcore4) normaliser light / particle factors
    float pl1_[kMaxEmitters] = {}, ppart_[kMaxEmitters] = {}, plight_[kMaxEmitters] = {}, pdec_[kMaxEmitters] = {};   // (fxcore5) per-piece estimate terms
    bool dec_on0_[kMaxEmitters] = {};
    float art_rim_[kMaxEmitters][3] = {};   // (fxcore5) colour log
    float dec_size0_[kMaxEmitters] = {};
    static constexpr float kNormMin = 0.5f, kNormMax = 2.0f;
    bool tune_reload_ = false;
    SpfxRecipe recipe_for(const SpfxEmitter& e) {
        const uint64_t key = (static_cast<uint64_t>(e.category) << 32) | (static_cast<uint64_t>(static_cast<uint8_t>(e.cls)) << 24) |
                             (static_cast<uint64_t>(e.tier) << 8) | e.part;
        auto it = recipe_cache_.find(key);
        if (it == recipe_cache_.end()) it = recipe_cache_.emplace(key, book_.match(e.category, e.cls, e.tier, map_.part_name(e.part))).first;
        // (fxfinal) shared team-combo setup card (cls -1) of a hero's move: a recipe written for that hero's class (not a wildcard) wins
        if (e.cls < 0 && e.category == Category::kCombo && e.tier == kTierSetup && e.owner >= 0 && e.owner < 4 && f_.heroes[e.owner].present && f_.heroes[e.owner].cls >= 0) {
            const int8_t hc = f_.heroes[e.owner].cls;
            const uint64_t k2 = key | (1ull << 62) | (static_cast<uint64_t>(static_cast<uint8_t>(hc)) << 48);
            auto it2 = recipe_cache_.find(k2);
            if (it2 == recipe_cache_.end()) {
                const RecipeEntry* m = book_.match(e.category, hc, e.tier, map_.part_name(e.part));
                it2 = recipe_cache_.emplace(k2, m && m->cls == hc ? m : nullptr).first;
            }
            if (it2->second) return clamp_recipe(it2->second->recipe, e.weight, e.category);
        }
        return clamp_recipe(it->second ? it->second->recipe : SpfxRecipe{}, e.weight, e.category);
    }
    std::unordered_map<uint32_t, ModelClasses> models_;
    std::unordered_map<uint32_t, uint32_t> unnamed_;
    std::unordered_map<uint32_t, ModelClasses> objects_;
    std::unordered_map<uint32_t, uint32_t> unnamed_obj_;
    std::unordered_map<uint64_t, Track> tracks_;
    SpfxFrameMap keys_;   // (node, batch, source) -> emitter of this frame (L1 lookup)
    std::vector<Flash> flashes_;
    std::unordered_map<uint64_t, std::pair<float, uint8_t>> flash_once_;   // (owner, category) -> time and weight of its last flash
    static constexpr float kFlashOnce = 1.0f;
    uint64_t fold_[kMaxEmitters] = {};
    int8_t slot_[kMaxEmitters] = {};
    uint32_t actions_[kMaxEmitters][4] = {};
    uint8_t cflags_[kMaxEmitters] = {};
    uint16_t remap_[kMaxEmitters] = {};
    float rate_[kMaxEmitters] = {};
    float light_scale_[kWeightCount] = {1, 1, 1, 1, 1};
    Track* track_of_[kMaxEmitters] = {};
    float last_time_ = -1e9f;
    uint8_t quality_ = 0;
    bool flash_ = true, distortion_ = true;
    int log_ = 0;
    uint32_t layers_ = 0xFFFFFFFFu;
    float unit_override_ = 0.0f;
    uint32_t adds_ = 0;
    uint32_t tentative_ = 0;
    double scan_ms_ = 0, cpu_ms_ = 0, cpu_sum_ = 0;
    bool prof_ = false;
    float adapt_pressure_ = 0.0f, adapt_test_ = -1.0f;
    double pms_[8] = {};
    std::chrono::steady_clock::time_point pt_;
    void pmark(int k) {
        if (!prof_) return;
        const auto n = std::chrono::steady_clock::now();
        if (k) pms_[k - 1] = std::chrono::duration<double, std::milli>(n - pt_).count();
        pt_ = n;
    }
    uint64_t cpu_n_ = 0;
    std::chrono::steady_clock::time_point t0_;
};

} // namespace gdl::spfx
