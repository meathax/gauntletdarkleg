#pragma once
// Place light: props take the light of the place where they stand (part of the lighting mood, scene_relight.h).
//
// The arcade draws whatever has no light map at a level of its own: bone piles, straw and carcasses with the full level of their
// texture, chests, barrels and pickups with one shade for the whole level. Under the mood the light-mapped world falls to a low
// fill with pools of light in it, and one constant per level for all props left them four to seven times as bright as the floor
// they stood on, in the darkest corner as much as under a lamp: white bones with a halo in a black cave.
//
// Here every solid prop gets a level of its own, from the light maps the artists painted: the mean baked light of the floor round
// its foot (LightSources::place_light, a world grid of the light maps), sent through the same curve as the floor itself. The prop
// is then drawn at about that level (a little above it in the dark: most props are darker in paint than the floor and show their
// sides, not their tops), in the hue of that light, brighter on top than on its undersides and darker where it meets the floor.
// The traced and the unshadowed effect lights are added on top as before. Things a player looks for or fears keep a floor under
// that level, by the class of their item record: pickups most, then switches, exits, generators, hazards, barrels and chests;
// plain scenery least.
//
// Not touched: the light-mapped world, heroes, enemies and every body the game lights itself (the mood's rule for actors),
// anything that is its own light or has no baked light to take part in (kKeepBit, luminous names, liquids, additive draws,
// translucent art, ice, glass and gems: see_through), levels without light maps, the exact arcade mode and every frame
// outside play. With the mood off nothing here runs. A place is looked up when a prop appears, when it has moved and when more of
// the level's light maps have been read; colour, level and contact zone follow over about a quarter of a second of game time, so
// nothing pops when a prop or the camera moves, a level loads or a piece of it streams in. Split-screen panes share the state.
// The grid holds the arcade's own flat light maps (GeometryCache's meshes, the texels as stored), never the gain by which a
// rounded mesh evens them out (scene/mesh_round.h).
//
// GDL_SCENE_PROP_LIGHT=0 switches it off (props as before), GDL_SCENE_PROP_LIGHT_LOG=1 prints every prop once,
// GDL_SCENE_PROP_LIGHT_TUNE="gain=1.3,hue=0.8,.." overrides a constant of PropTune (development).

#include "scene_light_sources.h"
#include "scene_relight.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace gdl::scene_render {

// DrawCB::place (cbuffer Draw place_*): what the place does to one draw; all zero = nothing
struct PropPlace {
    uint32_t mul = 0;            // rgb multiplier of the draw's own arcade light, 3 x 10 bits, 256 = 1; bit 30: painted, keep its colours (relight_painted)
    float foot = 0;              // world height the prop stands on
    float inv_zone = 0;          // 1 / height of the darker zone above it (0: hangs, floats or lies flat)
    float share = 0;             // 0..1: how much of the world's treatment it takes (cold key, cloud shadow, shape)
    // for the ray-traced hits (GeoRecord::c0[3], shade_hit): the strongest channel of mul / 4 as a fraction below 1, 0 = none
    float fraction() const {
        const uint32_t m = std::max({mul & 1023u, (mul >> 10) & 1023u, (mul >> 20) & 1023u});
        return static_cast<float>(m) * (1.0f / 1024.0f);
    }
};
static_assert(sizeof(PropPlace) == 16);

struct PropTune {
    float gain = 1.0f;           // x level of every prop
    float low = 1.0f;            // x the least it is drawn at
    float knee = 0.66f;          // floor level above which a prop is drawn at the level of the floor ...
    float lift = 0.58f;          // ... and the exponent below it: 0.14 -> 0.27, 0.25 -> 0.38, 0.45 -> 0.53
    float hue = 0.85f;           // share of the light map's colour it takes
    float reach = 4.5f;          // the floor this far beyond the foot-print counts (a hero is about 9 tall)
    float ease = 7.0f;           // 1 / s
};

class PropLight {
public:
    // what a prop is to the player, from the class of its item record (docs/game_state_map.md section 3)
    enum Kind : uint8_t { kScenery, kPickup, kContainer, kGenerator, kSwitch, kHazard, kExit, kMover, kKinds, kActor };

    void configure(bool mood_on) {
        const char* e = std::getenv("GDL_SCENE_PROP_LIGHT");
        on_ = mood_on && !(e && *e && std::atoi(e) == 0);
        const char* l = std::getenv("GDL_SCENE_PROP_LIGHT_LOG");
        log_ = l ? std::atoi(l) : 0;
        if (const char* t = std::getenv("GDL_SCENE_PROP_LIGHT_TUNE")) {
            struct Field { const char* name; float PropTune::* p; };
            static const Field fields[] = {{"gain", &PropTune::gain}, {"low", &PropTune::low}, {"knee", &PropTune::knee}, {"lift", &PropTune::lift}, {"hue", &PropTune::hue}, {"reach", &PropTune::reach}, {"ease", &PropTune::ease}};
            std::string_view s(t);
            while (!s.empty()) {
                const size_t comma = s.find(','), eq = s.find('=');
                if (eq != s.npos && eq < comma)
                    for (const Field& f : fields)
                        if (s.substr(0, eq) == f.name) tune_.*(f.p) = static_cast<float>(std::atof(std::string(s.substr(eq + 1, comma == s.npos ? s.npos : comma - eq - 1)).c_str()));
                if (comma == s.npos) break;
                s.remove_prefix(comma + 1);
            }
        }
    }
    bool on() const { return on_; }
    bool active() const { return active_; }

    // once per rendered pane, after the mood's values of the frame are known; everything: no budget (offline tools)
    void begin_frame(const gdl::scene::GuestRam& ram, const gdl::scene::SceneFrame& f, const LightSources& grid, bool play, const relight::Values& values,
                     unsigned level_id, bool everything) {
        if (level_id != level_) { nodes_.clear(); looks_.clear(); level_ = level_id; items_at_ = 0; waited_ = false; }
        active_ = on_ && play && grid.cells_read() > 0;
        if (!active_) { waited_ |= on_ && play; return; }
        late_ = waited_; waited_ = false;            // this level's props were shown at the mood's constant until now: they start from it
        now_ = f.state.game_time; v_ = values; ++frame_;
        for (int k = 0; k < 4; ++k) shade_[k] = f.state.shade[k] / 255.0f;       // lit scale, lit offset, pre-lit scale, pre-lit offset
        shade_[0] *= std::clamp(f.state.light_intensity, 0.0f, 1.0f);
        actors_.clear();
        if (f.heroes_valid) for (const auto& h : f.heroes) if (h.present && h.node) actors_.push_back(h.node);
        for (uint32_t i = 0, n_ = std::min(ram.u32(0x8021CD28u), 64u); i < n_; ++i)                  // the creature records: +4 node, +0x9C in play
            if (const uint32_t cr = 0x80220BB0u + i * 0x368u; ram.ok(cr, 0xA0u) && ram.u32(cr + 0x9Cu) && ram.u32(cr + 4u)) actors_.push_back(ram.u32(cr + 4u));
        const relight::Level* lv = relight::find_level(level_id);
        usual_ = lv && lv->lm_share > 0.02f ? lv->lm50 : 0.5f;       // no floor in reach of a prop: the level's median baked light
        budget_ = everything ? 1u << 20 : 8u;          // a look-up costs about 0.03 ms
        // the item array: node -> class. It changes with a new level and when things are dropped or picked up: every few frames is enough
        const uint32_t base = ram.u32(0x8021CDA8u);
        const int32_t n = static_cast<int32_t>(ram.u32(0x8021CDA0u));
        if (base != items_at_ || n != items_n_ || (frame_ & 7u) == 0) {
            items_at_ = base; items_n_ = n;
            kinds_.clear();
            if (n > 0 && n <= 4096 && ram.ok(base, static_cast<uint32_t>(n) * 0xD8u))
                for (int32_t i = 0; i < n; ++i) {
                    const uint32_t it = base + static_cast<uint32_t>(i) * 0xD8u;
                    if (ram.u16(it + 0xACu) == 0xFFFFu) continue;
                    const uint32_t info = ram.u32(it), node = ram.u32(it + 4);
                    if (!node || !ram.ok(info, 0x38u)) continue;
                    const uint32_t cls = ram.u32(info);
                    kinds_.push_back({node, cls == 1 ? kPickup : cls == 2 ? kContainer : cls == 3 ? kGenerator : cls == 5 ? kSwitch : cls == 8 ? kHazard : cls == 9 || cls == 11 ? kExit : cls == 4 ? kActor :
                                             cls == 7 || cls == 12 ? kSwitch : cls == 10 ? kContainer : kScenery});       // 7 gates and doors, 10 breakable things
                }
            std::sort(kinds_.begin(), kinds_.end());
        }
        if ((frame_ & 255u) == 0)
            for (auto it = nodes_.begin(); it != nodes_.end();) it = frame_ - it->second.frame > 600u ? nodes_.erase(it) : std::next(it);
    }

    // how a draw state colours a surface without the vertex shade: the level of its constant (0..1), or -1 when the shade of the
    // vertices does it (the colour combine of voodoo_combine, scene_shaders.h)
    template <class State> static float constant_level(const State& st) {
        const uint32_t other = st.fbz & 3u, by = (st.fbz >> 10) & 7u;
        if ((by == 3u && ((st.fbz >> 5) & 3u) != 1u) || (by == 2u && ((st.fbz >> 2) & 3u) == 0u) || (by == 1u && !(st.fbz & 0x10u))) return -1.0f;
        const float* c = by == 1u ? st.c0 : other == 2u ? st.c1 : nullptr;
        return c ? std::max({c[0], c[1], c[2]}) : 1.0f;
    }

    static constexpr float kWorldStraw = 0.8f;       // PropPlace::share of light-mapped batches: only the straw rule reads it (relight_matter)

    // What light goes through or what sparkles by itself keeps the mood's level: textures that are translucent for a good part of
    // their texels (the ice spikes of ice-i1 write depth like a solid) and the material pack's ice, glass, gems, runes and liquids
    // (profile ids of tools/materials/profiles.py, 0 = not in the pack)
    static bool see_through(float partial_share, unsigned profile) { return partial_share >= 0.35f || profile == 9u || (profile >= 16u && profile <= 21u); }

    // floats: an unlit card that hangs free above the floor; with a soft edge it is an apparition (the golden mirror of town-g5)
    struct Lit { bool on = false, floats = false; PropPlace place; float level = 1.0f, fades = 1.0f; };
    // The place light of one object. lo / hi: bounds of its mesh in object space; shade_mode: scene_state.h shade_mode(); constant:
    // constant_level() of its draw state; model: one of the port's 3D models in place of an item's card; traced: false for a draw
    // after the ray-tracing composite, which gets none of the light that reaches the floor beside it
    Lit at(const gdl::scene::GuestRam& ram, const LightSources& grid, const gdl::scene::SceneObject& o, const gdl::scene::Mesh& mesh, const float lo[3], const float hi[3],
           unsigned shade_mode, float constant, bool model, bool traced) {
        Lit out;
        if (!active_) return out;
        // ---- where it stands
        const auto& w = o.world;
        float c[3], e[3];
        for (int j = 0; j < 3; ++j) {
            c[j] = w[9 + j]; e[j] = 0;
            for (int k = 0; k < 3; ++k) { c[j] += w[3 * k + j] * 0.5f * (lo[k] + hi[k]); e[j] += std::abs(w[3 * k + j]) * 0.5f * (hi[k] - lo[k]); }
        }
        if (o.billboard_applied) { c[0] = w[9]; c[2] = w[11]; }       // a card turns with the camera, its place does not
        const float foot[3] = {c[0], c[1] - e[1], c[2]}, height = 2.0f * e[1], wide = std::max(e[0], e[2]);
        if (!(std::abs(foot[0]) < 3e5f && std::abs(foot[1]) < 3e5f && std::abs(foot[2]) < 3e5f)) return out;
        const uint64_t key = (static_cast<uint64_t>(o.node) << 32) | o.generation;
        auto [it, fresh] = nodes_.try_emplace(key);
        Node& s = it->second;
        const uint32_t turn = frame_ + (o.node >> 4);
        if (fresh) s.born = frame_;
        if (fresh || (turn & (frame_ - s.born < 90u ? 7u : 31u)) == 0) if (s.kind != kActor) s.kind = kind_of(ram, o, s.item);       // a dropped thing gets its record a moment later; a fallen enemy stays one
        // what looks like a barrel is lit as a barrel: some of a level's props have no item record, though their twins next to them do
        if (s.item && s.kind != kScenery && s.kind != kActor) looks_[&mesh] = s.kind;
        else if (!s.item && s.kind == kScenery && !looks_.empty()) { if (const auto like = looks_.find(&mesh); like != looks_.end()) s.kind = like->second; }
        if (s.kind == kActor) return out;                             // heroes and enemies: the rule of the mood for actors
        const Kind kind = s.kind;
        if ((shade_mode == 1 || shade_mode == 3) && !model && !s.item) return out;       // bodies the game lights, and their wounds
        // ---- the baked light there, eased
        const float dt = now_ - s.time;
        float d2 = 0;
        for (int a = 0; a < 3; ++a) d2 += (foot[a] - s.at[a]) * (foot[a] - s.at[a]);
        // new, moved, or more of the level's light maps have been read since: look it up (a budget per frame: the rest a frame later)
        const bool more = s.cells != grid.cells_read() && (turn & (s.known ? 63u : 7u)) == 0;
        if ((!s.asked || d2 > 1.0f || more) && budget_ > 0) {
            --budget_;
            LightSources::PlaceLight p;
            const bool found = grid.place_light(foot, wide + tune_.reach, p);
            const float far_ = smooth(20.0f, 45.0f, wide);        // a structure across half the level has no one place: the level's usual light
            for (int a = 0; a < 3; ++a) { s.want[a] = found ? p.rgb[a] + (usual_ - p.rgb[a]) * far_ : usual_; s.at[a] = foot[a]; }
            s.floor = found ? p.floor_y : -1e6f;
            s.known = found; s.asked = true; s.cells = grid.cells_read();
        } else if (fresh) for (int a = 0; a < 3; ++a) s.want[a] = s.rgb[a] = usual_;
        const bool runs = o.step > 0.08f && std::max(wide, e[1]) < 3.0f && kind == kScenery;       // a thrown thing: it must be seen coming
        const float sink = std::clamp(s.floor - foot[1], 0.0f, 0.3f * height);                       // sunk into the ground a little
        const float stands = height > 0.8f && std::abs(foot[1] - s.floor) < 2.5f + 0.1f * height ? 1.0f : 0.0f;
        const bool anew = fresh || dt < 0.0f || dt > 0.5f;                    // not shown for a while: no fade from an old value
        const float ease = anew ? 1.0f : 1.0f - std::exp(-dt * tune_.ease);
        for (int a = 0; a < 3; ++a) s.rgb[a] += (s.want[a] - s.rgb[a]) * ease;
        s.run += ((runs ? 1.0f : 0.0f) - s.run) * ease;
        s.sink += (sink - s.sink) * ease;
        s.zone += (stands - s.zone) * ease;
        s.untraced += ((traced ? 0.0f : 1.0f) - s.untraced) * ease;
        s.time = now_; s.frame = frame_;
        // ---- its level: what the floor there is drawn at, through the mood's own curve
        struct Rule { float gain, low, share, paint; };
        static constexpr Rule rules[kKinds] = {         // against the floor (lifted), the least, share of the world's treatment, 1 = known by its colours (below 1: less of the hue of the place)
            {1.0f, 0.25f, 1.0f, 0}, {1.35f, 0.50f, 0.35f, 1}, {1.25f, 0.46f, 0.5f, 1}, {1.2f, 0.48f, 0.5f, 0.4f},           // scenery, pickup, barrel / chest, generator
            {1.35f, 0.48f, 0.5f, 1}, {1.25f, 0.46f, 0.5f, 1}, {1.3f, 0.48f, 0.5f, 1}, {1.25f, 0.44f, 0.4f, 0}};         // switch / gate, hazard, exit, thrown
        Rule r = rules[kind];
        if (s.run > 0.0f) { const Rule& m = rules[kMover]; r.gain += (m.gain - r.gain) * s.run; r.low += (m.low - r.low) * s.run; r.share += (m.share - r.share) * s.run; }
        const float y = std::max({s.rgb[0], s.rgb[1], s.rgb[2], 0.02f});
        const float ground = relight::curve_at(v_, std::min(y, 1.0f));
        const float here = ground < tune_.knee ? tune_.knee * std::pow(std::max(ground, 0.001f) / tune_.knee, tune_.lift) : ground;
        const float top = std::max({v_.unshaded, ground, tune_.low * r.low});        // not above the level the mood gives every prop, but in a pool of light
        const float aim = std::clamp(here * tune_.gain * r.gain, tune_.low * r.low, top);
        if (fresh && late_) s.level = std::max(v_.unshaded, tune_.low * r.low);
        else s.level += (aim - s.level) * ease;                       // eased as well: what a thing is can change (a drop becomes a pickup)
        s.share = fresh ? r.share : s.share + (r.share - s.share) * ease;
        s.paint = fresh ? r.paint : s.paint + (r.paint - s.paint) * ease;
        float level = s.level + 0.5f * s.untraced * std::max(v_.unshaded - s.level, 0.0f);
        const float pulse = std::clamp(static_cast<float>(o.bright) / 255.0f, 0.0f, 1.0f);                // the game makes it flash or glow
        level += std::max(0.80f - level, 0.0f) * pulse;               // plain to see anywhere, and still a body with a lit side
        // ---- against the light the draw carries: its own shade
        // (the highest of late: a scene the game fades by its shade constants fades with its props)
        s.own = anew ? own_level(s, mesh, shade_mode, constant) : std::max(own_level(s, mesh, shade_mode, constant), s.own * std::exp(-0.4f * dt));
        const float own = s.own;
        const float k = std::clamp(level / own, 0.0f, 2.0f);          // paint alone never asks for more: what the game itself darkens stays dark (battle-h2)
        const float hue = tune_.hue * (0.25f + 0.75f * s.share) * (1.0f - 0.5f * pulse) * (1.0f - s.paint);      // painted things: the level alone
        uint32_t bits = s.paint > 0.5f ? 1u << 30 : 0u;
        for (int a = 0; a < 3; ++a) bits |= static_cast<uint32_t>(std::clamp(k * (1.0f + (s.rgb[a] / y - 1.0f) * hue) * 256.0f + 0.5f, 1.0f, 1023.0f)) << (10 * a);
        out.on = true; out.level = level; out.fades = kind == kScenery ? 1.0f : 0.5f;
        out.floats = kind == kScenery && !s.item && shade_mode == 0 && mesh.mesh_type == 9 && s.asked && foot[1] - s.floor > 3.0f;
        out.place.mul = bits;
        out.place.foot = foot[1] + s.sink;
        out.place.inv_zone = s.zone > 0.02f ? 1.0f / (s.zone * std::clamp(0.35f * height, 0.5f, 3.0f)) : 0.0f;      // grows from the ground
        out.place.share = s.share * (1.0f - 0.5f * pulse);
        if (log_ && !s.logged) {
            s.logged = true;
            std::fprintf(stderr, "prop light: node %08X type %d shade %u kind %d at %.1f %.1f %.1f size %.1f x %.1f baked %.3f %.3f %.3f%s -> ground %.3f level %.3f own %.3f (x %.2f) floor %+.1f bright %d\n",
                         o.node, mesh.mesh_type, shade_mode, static_cast<int>(kind), foot[0], foot[1], foot[2], 2 * wide, height, s.rgb[0], s.rgb[1], s.rgb[2],
                         s.known ? "" : " (none in reach)", ground, level, own, k, s.floor < -1e5f ? 0.0f : s.floor - foot[1], static_cast<int>(o.bright));
        }
        return out;
    }

    // Thin art (webs, nets, drapes, fringes) is blended over what is behind it: darkened to the level of a dark place it fades out
    // instead of getting darker (the great web of forest-d5, 29 % of its texels partly transparent). From an eighth of soft texels
    // on a draw goes back towards the mood's level, paint and all; parts of solid gameplay objects half way.
    PropPlace thin(const Lit& l, float partial_share) const {
        PropPlace p = l.place;
        float t = std::clamp((partial_share - 0.12f) / 0.16f, 0.0f, 1.0f);
        t *= t * (3.0f - 2.0f * t) * l.fades;
        if (t <= 0.0f || !p.mul) return p;
        const float up = 1.0f + t * (std::max(v_.unshaded, l.level) / std::max(l.level, 0.01f) - 1.0f);
        const float top = p.fraction() * 1024.0f;
        uint32_t bits = p.mul & (1u << 30);
        for (int a = 0; a < 3; ++a) {
            const float m = static_cast<float>((p.mul >> (10 * a)) & 1023u);
            bits |= static_cast<uint32_t>(std::clamp((m + (top - m) * t) * up + 0.5f, 1.0f, 1023.0f)) << (10 * a);
        }
        p.mul = bits; p.share *= 1.0f - t;
        return p;
    }

    // a trap: what the game draws after the scene stays there, in front of the mist (scene_renderer.cpp solid_obj)
    bool warns(const gdl::scene::GuestRam& ram, const gdl::scene::SceneObject& o) const { bool item = false; return active_ && kind_of(ram, o, item) == kHazard; }

    void flush() { nodes_.clear(); kinds_.clear(); looks_.clear(); items_at_ = 0; items_n_ = 0; active_ = false; level_ = ~0u; }
    size_t tracked() const { return nodes_.size(); }

private:
    struct Item { uint32_t node; Kind kind; bool operator<(const Item& o) const { return node < o.node; } };
    struct Node {
        float rgb[3] = {}, want[3] = {}, at[3] = {}, floor = -1e6f;
        float time = 0, run = 0, sink = 0, zone = 0, untraced = 0, level = 0, share = 0, own = 0, paint = 0;
        uint32_t frame = 0, born = 0;
        size_t cells = 0;
        const gdl::scene::Mesh* mesh = nullptr;      // compared only, never read: `painted` belongs to it
        float painted = 1;                           // mean painted vertex shade, 0..1
        Kind kind = kScenery;
        bool item = false, known = false, asked = false, logged = false;
    };
    bool on_ = false, active_ = false, waited_ = false, late_ = false;
    int log_ = 0;
    PropTune tune_;
    relight::Values v_;
    float now_ = 0, usual_ = 0.5f, shade_[4] = {};
    unsigned level_ = ~0u, budget_ = 0;
    uint32_t frame_ = 0, items_at_ = 0;
    int32_t items_n_ = 0;
    std::vector<uint32_t> actors_;               // nodes of the heroes and creatures in play
    std::vector<Item> kinds_;
    std::unordered_map<const gdl::scene::Mesh*, Kind> looks_;     // compared only: what the items of this level look like
    std::unordered_map<uint64_t, Node> nodes_;

    static float smooth(float a, float b, float x) { const float t = std::clamp((x - a) / (b - a), 0.0f, 1.0f); return t * t * (3.0f - 2.0f * t); }
    // item class of a draw: its own node or one of its next parents is the item's node
    Kind kind_of(const gdl::scene::GuestRam& ram, const gdl::scene::SceneObject& o, bool& item) const {
        item = false;
        uint32_t node = o.node;
        for (int depth = 0; node && depth < 16; ++depth) {
            if (std::find(actors_.begin(), actors_.end(), node) != actors_.end()) return kActor;
            const auto it = std::lower_bound(kinds_.begin(), kinds_.end(), Item{node, kScenery});
            if (it != kinds_.end() && it->node == node) { item = true; return it->kind; }
            if (depth == 0) node = o.parent;
            else if (ram.ok(node, 0x1Cu)) node = ram.u32(node + 0x18u);
            else break;
        }
        return kScenery;
    }
    // the level the draw's own shade gives it: what the multiplier of the place is taken against
    float own_level(Node& s, const gdl::scene::Mesh& mesh, unsigned shade_mode, float constant) const {
        float own = 1.0f;
        if (constant >= 0.0f) own = constant;
        else if (shade_mode == 1 || shade_mode == 3) own = std::min(0.45f * shade_[0] + shade_[1] * v_.actor_ambient, 1.0f);   // key light on an average facing
        else if (shade_mode == 2 || shade_mode == 4) {
            if (s.mesh != &mesh) { s.mesh = &mesh; s.painted = painted_shade(mesh); }
            own = shade_mode == 4 ? s.painted * shade_[2] + shade_[3] : shade_[3] + shade_[2] * (1.0f - s.painted);
            own += 0.5f * std::max(1.0f - own, 0.0f);       // a mesh painted dark keeps half of that: it is the artist's light too
        }
        return std::clamp(own, 0.12f, 1.0f);
    }
    static float painted_shade(const gdl::scene::Mesh& mesh) {
        if (mesh.shade.empty()) return 1.0f;
        double sum = 0; int peak = 0;
        for (int16_t v : mesh.shade) { sum += std::max<int>(v, 0); peak = std::max<int>(peak, v); }
        // a mesh painted dark but for a few bright spots is taken nearer to the spots: they must not burn out
        return std::max(static_cast<float>(sum / (255.0 * static_cast<double>(mesh.shade.size()))), 0.6f * static_cast<float>(peak) / 255.0f);
    }
};

} // namespace gdl::scene_render
