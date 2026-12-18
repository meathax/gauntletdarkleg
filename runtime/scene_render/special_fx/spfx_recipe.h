#pragma once
// Recipes of special_fx (docs/spfx_recipes.md): per-effect tuning as DATA in assets/fx/tune/*.json, so the category agents
// shape their effects without code. A recipe is matched by category + class + tier + part (each may be "*" or absent); the
// match with the most fixed fields wins, a tie goes to the later file / later entry. The values are clamped to the weight class
// of the emitter (clamp_recipe): a recipe can shape an effect but never exceed its weight's budget (§3).
//
//   {"version":1,"recipes":[{"category":"magic","class":"*","tier":"area","part":"blast_flipbook",
//     "layers":["emissive","lights","particles","decals","ribbons","distortion","echo","screen"]   (or {"ribbons":false,...}),
//     "particles":[{"kind":"arc","share":0.6},{"kind":"spark","share":0.4}],
//     "count":0.8,"size":1.2,"life":1.0,"speed":1.0,"light_intensity":1.0,"light_radius":0.9,
//     "palette":{"core":[1,1,1],"rim":[0.4,0.8,1],"smoke":[0.2,0.2,0.3],"hue_shift":0},
//     "decal":"scorch","decal_size":0.8,"ribbon":true,"ribbon_width":1.0,"ribbon_length":1.0,
//     "ring":1.0,"haze":0.5,"echo":false,"flash":0.8,"notes":"..."}]}

#include "spfx_api.h"
#include "spfx_classify.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

namespace gdl::spfx {

struct RecipeEntry {
    int8_t category = -1;        // Category, -1 any
    int8_t cls = -2;             // -2 any, -1 shared art, 0..7
    int16_t tier = -1;           // SpfxTier, -1 any
    std::string part;            // "" any (part name of the effect map)
    SpfxRecipe recipe;
    std::string origin;          // file:index (logs)
    int specificity() const { return (category >= 0) + (cls != -2) + (tier >= 0) + (!part.empty()); }
};

inline uint32_t layer_bit_from_text(std::string_view s) {
    const std::string l = lower(s);
    if (l == "emissive" || l == "l1") return kLayerEmissive;
    if (l == "lights" || l == "light" || l == "l2") return kLayerLights;
    if (l == "particles" || l == "l3") return kLayerParticles;
    if (l == "ribbons" || l == "ribbon" || l == "l4") return kLayerRibbons;
    if (l == "distortion" || l == "l5") return kLayerDistortion;
    if (l == "decals" || l == "decal" || l == "l6") return kLayerDecals;
    if (l == "echo" || l == "echoes" || l == "l7") return kLayerEcho;
    if (l == "screen" || l == "flash" || l == "l8") return kLayerScreen;
    return 0;
}

// Clamps a recipe to weight class `w` (and category `c`): budgeted multipliers 0..1, shape multipliers 0.25..2, features the
// weight has no budget for switched off (decal / ring / haze / flash / echo), shares normalised.
inline SpfxRecipe clamp_recipe(SpfxRecipe r, uint8_t w, Category c) {
    w = std::min<uint8_t>(w, kW4);
    const WeightBudget& b = kBudget[w];
    auto unit = [](float& x) { x = std::isfinite(x) ? std::clamp(x, 0.0f, 1.0f) : 1.0f; };
    auto shape = [](float& x) { x = std::isfinite(x) ? std::clamp(x, 0.25f, 2.0f) : 1.0f; };
    unit(r.count); unit(r.light_intensity); unit(r.light_radius); unit(r.decal_size); unit(r.ribbon_length);
    unit(r.ring); unit(r.haze); unit(r.flash); unit(r.shafts_strength); unit(r.emissive);
    r.cap_boost = std::isfinite(r.cap_boost) ? std::clamp(r.cap_boost, 1.0f, 1.5f) : 1.0f;
    r.hero_rim = std::isfinite(r.hero_rim) ? std::clamp(r.hero_rim, 0.0f, r.cap_boost) : 0.0f;  // (fxfinal) cap_boost lifts the rim light / sheen cap
    unit(r.hold); unit(r.lift_floor); unit(r.normalize); unit(r.floor); unit(r.volley_share);
    auto px = [](float& x) { x = std::isfinite(x) ? std::clamp(x, 0.0f, 4.0f) : 0.0f; };
    px(r.ribbon_min_px); px(r.min_px);
    r.move_particles = std::isfinite(r.move_particles) ? std::clamp(r.move_particles, 1.0f, 4.0f) : 1.0f;
    r.move_decals = std::clamp<int8_t>(r.move_decals, 0, 8); r.move_rings = std::clamp<int8_t>(r.move_rings, 0, 8);
    shape(r.size); shape(r.life); shape(r.speed); shape(r.ribbon_width); shape(r.tether_width);
    if (!std::isfinite(r.hue_shift)) r.hue_shift = 0.0f;
    r.hue_shift = std::clamp(r.hue_shift, -180.0f, 180.0f);
    for (float* col : {r.core, r.rim, r.smoke}) for (int k = 0; k < 3; ++k) col[k] = std::isfinite(col[k]) ? std::clamp(col[k], 0.0f, 1.0f) : 1.0f;
    if (b.decal_size <= 0.0f) { r.decal_size = 0.0f; r.layers &= ~kLayerDecals; }
    if (!b.distortion) { r.ring = 0.0f; r.haze = 0.0f; }
    else if (b.distortion < 3) r.haze = 0.0f;                  // haze only with W4's "ring + haze"
    if (b.flash_cover <= 0.0f) r.flash = 0.0f;
    if (w < kW3) r.shafts = 0;                                 // god-ray shafts only at W3/W4
    if (w == kW0) r.ribbon = r.ribbon > 0 ? 0 : r.ribbon;       // ribbons start at W1
    const bool echo_ok = w >= kW3 || c == Category::kCombo || c == Category::kPowerUp;
    if (!echo_ok) r.echo = r.echo > 0 ? 0 : r.echo;
    r.kind_count = std::min(r.kind_count, kRecipeKinds);
    float sum = 0.0f;
    for (uint32_t k = 0; k < r.kind_count; ++k) { r.kinds[k].share = std::isfinite(r.kinds[k].share) ? std::max(r.kinds[k].share, 0.0f) : 0.0f; sum += r.kinds[k].share; }
    if (r.kind_count && sum > 0.0f) for (uint32_t k = 0; k < r.kind_count; ++k) r.kinds[k].share /= sum;
    else r.kind_count = 0;
    return r;
}

// Hue rotation of an rgb colour (degrees), luma kept roughly (rotation about the grey axis).
inline void hue_rotate(float c[3], float deg) {
    if (deg == 0.0f) return;
    const float a = deg * 3.14159265f / 180.0f, cs = std::cos(a), sn = std::sin(a), k = 1.0f / 3.0f, sq = std::sqrt(k);
    const float m[3][3] = {{cs + (1 - cs) * k, k * (1 - cs) - sq * sn, k * (1 - cs) + sq * sn},
                           {k * (1 - cs) + sq * sn, cs + k * (1 - cs), k * (1 - cs) - sq * sn},
                           {k * (1 - cs) - sq * sn, k * (1 - cs) + sq * sn, cs + k * (1 - cs)}};
    float o[3];
    for (int r = 0; r < 3; ++r) o[r] = std::clamp(m[r][0] * c[0] + m[r][1] * c[1] + m[r][2] * c[2], 0.0f, 1.0f);
    std::memcpy(c, o, sizeof o);
}
inline void apply_palette(const SpfxRecipe& r, SpfxPalette& p) {
    if (r.palette_mask & 1) std::memcpy(p.core, r.core, 12);
    if (r.palette_mask & 2) std::memcpy(p.rim, r.rim, 12);
    if (r.palette_mask & 4) std::memcpy(p.smoke, r.smoke, 12);
    if (r.hue_shift != 0.0f) { hue_rotate(p.core, r.hue_shift); hue_rotate(p.rim, r.hue_shift); hue_rotate(p.smoke, r.hue_shift); }
    if (r.palette_mask || r.hue_shift != 0.0f) { p.core_luma = 0.2126f * p.core[0] + 0.7152f * p.core[1] + 0.0722f * p.core[2]; p.valid = true; }
}

class RecipeBook {
public:
    // Reads every *.json of `dir` in name order (later files and entries win ties). Returns the number of recipes.
    size_t load_dir(const std::filesystem::path& dir) {
        entries_.clear(); dir_ = dir; stamp_ = 0;
        std::error_code ec;
        std::vector<std::filesystem::path> files;
        for (const auto& de : std::filesystem::directory_iterator(dir, ec))
            if (de.is_regular_file(ec) && lower(de.path().extension().string()) == ".json") files.push_back(de.path());
        std::sort(files.begin(), files.end(), [](const auto& a, const auto& b) { return a.filename().string() < b.filename().string(); });
        for (const auto& f : files) {
            std::ifstream in(f, std::ios::binary);
            std::stringstream ss; ss << in.rdbuf();
            load_text(ss.str(), f.filename().string());
            std::error_code e2;
            stamp_ ^= static_cast<uint64_t>(std::filesystem::last_write_time(f, e2).time_since_epoch().count()) + std::filesystem::file_size(f, e2);
        }
        return entries_.size();
    }
    // Adds the recipes of one tune file's text (tests, hot reload). Returns false on a parse error.
    bool load_text(const std::string& text, const std::string& origin) {
        json::Parser ps{text.data(), text.data() + text.size()};
        json::Value root = ps.value();
        const json::Value* list = ps.ok && root.type == json::Value::kObject ? root.get("recipes") : nullptr;
        if (!list || list->type != json::Value::kArray) { std::fprintf(stderr, "spfx: tune file %s: no \"recipes\" array, skipped\n", origin.c_str()); return false; }
        int index = 0;
        for (const json::Value& v : list->arr) add(v, origin + ":" + std::to_string(index++));
        return true;
    }
    size_t size() const { return entries_.size(); }
    const RecipeEntry& entry(size_t i) const { return entries_[i]; }
    const std::filesystem::path& dir() const { return dir_; }
    uint64_t stamp() const { return stamp_; }

    // The best recipe for an emitter (unclamped), nullptr = default. part = the effect map's part name of the emitter.
    const RecipeEntry* match(Category c, int8_t cls, uint8_t tier, std::string_view part) const {
        const RecipeEntry* best = nullptr;
        int best_s = -1;
        for (const RecipeEntry& e : entries_) {
            if (e.category >= 0 && e.category != static_cast<int8_t>(c)) continue;
            if (e.cls != -2 && e.cls != cls) continue;
            if (e.tier >= 0 && e.tier != tier) continue;
            if (!e.part.empty() && e.part != part) continue;
            const int s = e.specificity();
            if (s >= best_s) { best_s = s; best = &e; }       // >=: the later entry wins a tie
        }
        return best;
    }

private:
    void add(const json::Value& v, const std::string& origin) {
        if (v.type != json::Value::kObject) return;
        RecipeEntry e;
        e.origin = origin;
        auto str = [&](const char* k) -> std::string { const json::Value* x = v.get(k); return x && x->type == json::Value::kString ? x->str : std::string(); };
        auto num = [&](const char* k, float& out) { const json::Value* x = v.get(k); if (x && x->type == json::Value::kNumber) out = static_cast<float>(x->num); };
        auto flag = [&](const char* k, int8_t& out) { const json::Value* x = v.get(k); if (x && x->type == json::Value::kBool) out = x->b ? 1 : 0; };
        const std::string cat = str("category");
        if (!cat.empty() && cat != "*") e.category = static_cast<int8_t>(category_from_text(cat));
        if (const json::Value* x = v.get("class")) {
            if (x->type == json::Value::kNumber) e.cls = static_cast<int8_t>(std::clamp(x->num, -1.0, 7.0));
            else if (x->type == json::Value::kString && x->str != "*" && !x->str.empty()) { const int8_t c = class_from_name(upper(x->str) + "_"); e.cls = c;
                if (c < 0) std::fprintf(stderr, "spfx: recipe %s: unknown class \"%s\" (war val wiz arc dwf kni sor jes or \"*\"), matched as shared art\n", origin.c_str(), x->str.c_str()); }
        }
        if (const json::Value* x = v.get("tier")) {
            if (x->type == json::Value::kNumber) e.tier = static_cast<int16_t>(x->num);
            else if (x->type == json::Value::kString && x->str != "*" && !x->str.empty()) e.tier = tier_from_text(x->str);
        }
        const std::string part = lower(str("part"));
        if (part != "*") e.part = part;
        SpfxRecipe& r = e.recipe;
        if (const json::Value* x = v.get("layers")) {
            if (x->type == json::Value::kArray) { r.layers = 0; for (const json::Value& y : x->arr) if (y.type == json::Value::kString) r.layers |= layer_bit_from_text(y.str); }
            else if (x->type == json::Value::kObject) for (const auto& kv : x->obj) { const uint32_t bit = layer_bit_from_text(kv.first); if (kv.second.type == json::Value::kBool) { if (kv.second.b) r.layers |= bit; else r.layers &= ~bit; } }
        }
        if (const json::Value* x = v.get("particles"); x && x->type == json::Value::kArray)
            for (const json::Value& y : x->arr) {
                if (y.type != json::Value::kObject || r.kind_count >= kRecipeKinds) continue;
                const json::Value* k = y.get("kind"); const json::Value* sh = y.get("share");
                if (!k || k->type != json::Value::kString) continue;
                SpfxRecipeKind& rk = r.kinds[r.kind_count++];
                std::snprintf(rk.name, sizeof rk.name, "%s", lower(k->str).c_str());
                rk.share = sh && sh->type == json::Value::kNumber ? static_cast<float>(sh->num) : 1.0f;
            }
        num("count", r.count); num("size", r.size); num("life", r.life); num("speed", r.speed);
        num("light_intensity", r.light_intensity); num("light_radius", r.light_radius);
        num("emissive", r.emissive); num("hero_rim", r.hero_rim); num("move_particles", r.move_particles);
        num("hold", r.hold); num("lift_floor", r.lift_floor); num("ribbon_min_px", r.ribbon_min_px); num("min_px", r.min_px); num("normalize", r.normalize);
        num("floor", r.floor); num("cap_boost", r.cap_boost); num("volley_share", r.volley_share);
        auto count8 = [&](const char* k, int8_t& out) { const json::Value* x = v.get(k); if (x && x->type == json::Value::kNumber) out = static_cast<int8_t>(std::clamp(x->num, -1.0, 100.0)); };
        count8("move_decals", r.move_decals); count8("move_rings", r.move_rings);
        if (const json::Value* pal = v.get("palette"); pal && pal->type == json::Value::kObject) {
            auto col = [&](const char* k, float out[3], uint8_t bit) {
                const json::Value* c = pal->get(k);
                if (!c || c->type != json::Value::kArray || c->arr.size() < 3) return;
                for (int i = 0; i < 3; ++i) out[i] = c->arr[i].type == json::Value::kNumber ? static_cast<float>(c->arr[i].num) : 0.0f;
                r.palette_mask |= bit;
            };
            col("core", r.core, 1); col("rim", r.rim, 2); col("smoke", r.smoke, 4);
            if (const json::Value* h = pal->get("hue_shift"); h && h->type == json::Value::kNumber) r.hue_shift = static_cast<float>(h->num);
        }
        num("hue_shift", r.hue_shift);
        if (const std::string d = lower(str("decal")); !d.empty()) std::snprintf(r.decal, sizeof r.decal, "%s", d.c_str());
        num("decal_size", r.decal_size);
        flag("ribbon", r.ribbon); num("ribbon_width", r.ribbon_width); num("ribbon_length", r.ribbon_length);
        num("ring", r.ring); num("haze", r.haze);
        flag("echo", r.echo);
        flag("tether", r.tether); num("tether_width", r.tether_width);
        flag("shafts", r.shafts); num("shafts_strength", r.shafts_strength);
        num("flash", r.flash);
        r.source = static_cast<int16_t>(std::min<size_t>(entries_.size(), 32767));
        entries_.push_back(std::move(e));
    }
    std::vector<RecipeEntry> entries_;
    std::filesystem::path dir_;
    uint64_t stamp_ = 0;
};

} // namespace gdl::spfx
