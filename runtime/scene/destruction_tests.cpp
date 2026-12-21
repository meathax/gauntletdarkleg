// CTest target: destruction
#include "scene_capture.h"
#include "scene_gore.h"
#include "destruction_profile.h"
#include "../destruction_audio.h"

#include <cstdio>
#include <cstring>
#include <memory>
#include <set>
#include <stdexcept>
#include <string>
#include <vector>

using namespace gdl::scene;

namespace {
int failures = 0;
void check(bool ok, const char* what) {
    std::printf("%s %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++failures;
}
template <class T> void put(std::vector<uint8_t>& ram, uint32_t a, T v) { std::memcpy(ram.data() + a - kGuestBase, &v, sizeof v); }

constexpr uint32_t kCreatures = 0x80220BB0u, kStride = 0x368u;

struct World {
    std::vector<uint8_t> ram = std::vector<uint8_t>(kGuestRamSize);
    GuestRam guest{nullptr};
    FrameState f;
    World() {
        guest = GuestRam(ram.data());
        put<uint32_t>(ram, 0x8021CC00u, 0x400Fu);
        put<int32_t>(ram, 0x8021CE90u, 3);
        put<uint32_t>(ram, 0x8022BFF0u, 0x80510000u);
        put<uint32_t>(ram, 0x8022C070u, 0x80420000u);
        for (unsigned i = 0; i < 5; ++i) put<uint32_t>(ram, 0x8022FE90u + 4u * i, 100u + i * 10u);
        put<uint32_t>(ram, 0x8021E3F0u + 0xC8u, 1u);   // one hero at the origin
        put<float>(ram, 0x8021E3F0u + 0x38u, 5.0f);
        f.game_state = 0x400F; f.dt = 1.0f / 30.0f; f.game_time = 10.0f;
    }
    void creature(unsigned slot, uint32_t kind, int state, float x, float health = 40.0f, uint32_t node_salt = 0) {
        const uint32_t cr = kCreatures + slot * kStride;
        put<uint32_t>(ram, cr, kind);
        put<uint32_t>(ram, cr + 4u, 0x80280010u + slot * 0x100u + node_salt);
        put<float>(ram, cr + 0x2Cu, x); put<float>(ram, cr + 0x30u, 5.0f); put<float>(ram, cr + 0x34u, -6.0f);
        put<float>(ram, cr + 0x220u, 2.2f);
        put<int16_t>(ram, cr + 0x2ECu, int16_t(4));
        put<int32_t>(ram, cr + 0x1D0u, 100);
        put<float>(ram, cr + 0x1E4u, health);
        put<int32_t>(ram, cr + 0x9Cu, state);
    }
    void count(unsigned n) { put<int32_t>(ram, 0x8021CD28u, static_cast<int32_t>(n)); }
    void step(GoreTracker& t, GoreState& out, float dt = 1.0f / 30.0f) { f.game_time += dt; t.observe(guest, f, out); }
};

// one creature: alive, then killed (health 0 and death state), then its record retired
void kill(World& w, GoreTracker& t, GoreState& out, unsigned slot, uint32_t kind, float x) {
    w.creature(slot, kind, 1, x);
    w.step(t, out);
    w.creature(slot, kind, 10, x, 0.0f);
    w.step(t, out);
}
} // namespace

int main() {
    // ---- profiles (section 13: all 41 entries resolve, unknown types fall back)
    {
        bool names = true, fallback = true;
        std::set<int> sigs;
        for (uint32_t k = 0; k < 41; ++k) {
            names = names && std::string(destruction_profile(k).name) == gore_profile(k).name;
            sigs.insert(static_cast<int>(destruction_profile(k).signature));
            const auto& p = destruction_profile(k);
            names = names && p.separation >= 0.04f && p.separation <= 0.10f && (p.boss == (k >= 30)) &&
                    (!p.boss || (p.finale > 1.5f && p.finale <= 3.0f));
        }
        for (uint32_t k : {41u, 99u, 0xFFFFFFFFu})
            fallback = fallback && destruction_profile(k).signature == DestructionSignature::kRubble;
        check(names, "41 destruction profiles match the gore profiles; separation 40-100 ms; boss finales <= 3 s");
        check(fallback, "unknown enemy types use the statue fallback");
        check(sigs.size() == 39, "every enemy has its own signature (Skorne's two forms share one, Wolf/Dog share the quadruped)");
    }
    // ---- attack classification and overkill (section 5)
    {
        check(classify_attack(BlowSource::kProjectile, 0, false) == AttackClass::kProjectile &&
              classify_attack(BlowSource::kMelee, 0, false) == AttackClass::kMelee &&
              classify_attack(BlowSource::kNearestPlayer, 0, false) == AttackClass::kUnknown &&
              classify_attack(BlowSource::kMelee, 0, true) == AttackClass::kExplosive &&
              classify_attack(BlowSource::kProjectile, 1, false) == AttackClass::kFire &&
              classify_attack(BlowSource::kNone, 3, false) == AttackClass::kIce, "attack classes from verified evidence only");
        check(overkill_intensity(1.0f, 2.0f, 0, false, 1) == 0.0f && overkill_intensity(2.0f, 2.0f, 0, false, 1) > 0.7f &&
              overkill_intensity(2.0f, 8.0f, 0, false, 1) < overkill_intensity(2.0f, 1.0f, 0, false, 1) &&
              overkill_intensity(1.0f, 2.0f, 0, false, 5) > 0.0f, "overkill: excess damage, size and chain kills");
        const auto& rat = destruction_profile(3);
        check(select_destruction_variant(rat, AttackClass::kMelee, 1.0f, 0.3f, 7) == rat.overkill &&
              select_destruction_variant(rat, AttackClass::kExplosive, 0.0f, 0.3f, 7) == DeathStyle::kBlast,
              "variant: overkill past the level threshold, explosive attacks blast");
    }
    // ---- budgets (sections 9 and 11): Carnage is a superset of Extreme
    {
        const GoreBudget e = gore_budget(GoreLevel::kExtreme), c = gore_budget(GoreLevel::kCarnage);
        check(c.fragments >= e.fragments && c.drops >= e.drops && c.pools >= e.pools && c.ribbons >= e.ribbons &&
              c.death_pools > e.death_pools && c.overkill_threshold < e.overkill_threshold && c.linger && c.aftershocks,
              "Carnage budget is a superset of Extreme");
        check(c.fragments == 2048 && c.drops == 5376 && c.ribbons == 288,
              "40% spray reduction keeps fragment budget intact while scaling drop/ribbon budgets");
        check(static_cast<int>(GoreLevel::kCarnage) == 5, "kCarnage keeps the existing level numbers");
    }
    // ---- spray scaling across all levels (40% reduced, monotonic, fragments preserved)
    {
        auto sample_kill = [](GoreLevel lvl) {
            World w; auto tracker = std::make_unique<GoreTracker>(); tracker->set_level(lvl);
            GoreState out; w.count(1);
            kill(w, *tracker, out, 0, 4, 6.0f);
            return std::pair<size_t, size_t>{out.drops.size(), out.fragments.size()};
        };
        const auto low = sample_kill(GoreLevel::kLow);
        const auto med = sample_kill(GoreLevel::kMedium);
        const auto high = sample_kill(GoreLevel::kHigh);
        const auto ext = sample_kill(GoreLevel::kExtreme);
        const auto carn = sample_kill(GoreLevel::kCarnage);
        check(low.first > 0 && low.first < med.first && med.first < high.first && high.first < ext.first && ext.first < carn.first,
              "blood spray rises monotonically from Low to Carnage");
        check(low.second > 0 && low.second < med.second && med.second < high.second && high.second < ext.second && ext.second < carn.second,
              "solid enemy fragments stay intact and scale monotonically");
    }
    gdl::hd_gore_audio_active.store(true);
    // ---- one confirmed death -> one sequence; retirement, a repeated capture and slot reuse
    {
        World w; auto tracker = std::make_unique<GoreTracker>(); auto& t = *tracker; t.set_level(GoreLevel::kHigh); GoreState out;
        w.count(1);
        gdl::destruction_audio_reset();
        kill(w, t, out, 0, 4, 6.0f);
        check(out.deaths.size() == 1 && out.deaths[0].id != 0, "a confirmed death starts one sequence with a stable id");
        const uint64_t id = out.deaths[0].id;
        const size_t frags = t.state().fragments.size();
        w.creature(0, 4, 0, 6.0f, 0.0f);            // record retired
        w.step(t, out);
        t.observe(w.guest, w.f, out);               // the same capture observed again
        check(out.deaths.size() == 1 && out.deaths[0].id == id && t.state().fragments.size() == frags,
              "retirement and a repeated capture never duplicate the death");
        for (int k = 0; k < 60; ++k) w.step(t, out);
        check(out.deaths.empty(), "finished sequences retire");
        check(gdl::destruction_audio_stats().cues >= 3, "stages queue layered destruction cues");
        w.creature(0, 4, 1, 6.0f, 40.0f, 0x10);       // a new creature in the same slot
        w.step(t, out);
        w.creature(0, 4, 10, 6.0f, 0.0f, 0x10);
        w.step(t, out);
        check(out.deaths.size() == 1 && out.deaths[0].id != id, "slot reuse is a new death identity");
    }
    // ---- staged timing, light and fluids for a demon (infernal flash, embers, shockwave beat)
    {
        World w; auto tracker = std::make_unique<GoreTracker>(); auto& t = *tracker; t.set_level(GoreLevel::kExtreme); GoreState out;
        w.count(1);
        kill(w, t, out, 0, 2, 6.0f);
        const float born = out.deaths.at(0).born;
        bool light = false;
        for (const auto& l : out.fx.lights) light = light || (l.kind == GoreLightKind::kInfernal && l.born == born);
        check(light, "hit stage: the demon's infernal flash");
        bool sep = true;
        for (const auto& fr : out.fragments) sep = sep && fr.born >= born + 0.039f;
        check(sep, "fragments separate in the 40-100 ms stage, not before");
        check(!out.fx.sheets.empty() && !out.fx.droplets.empty() && !out.fx.pulses.empty() && !out.fx.decals.empty(),
              "directional sheet, large droplets, wound pulses and wall-decal requests");
        bool follows = false;
        for (const auto& p : out.fx.pulses) for (const auto& f : out.fragments) {
            if (p.born != f.born || p.gravity != f.gravity || p.settle <= 0) continue;
            bool match = p.rest[1] == p.floor_y;
            for (int j = 0; j < 3; ++j)
                match &= p.wound[j] == f.origin[j] && p.wound_vel[j] == f.velocity[j];
            follows |= match;
        }
        check(follows, "the wound follows a flying fragment to its first contact");
        bool embers = false;
        for (const auto& fr : out.fragments) embers = embers || (fr.material == GoreMaterial::kCharred && fr.element == 1);
        check(embers, "demon signature embers");
        unsigned before = static_cast<unsigned>(out.fx.lights.size());
        for (int k = 0; k < 4; ++k) w.step(t, out);   // past the 120 ms rupture beat
        (void)before;
        bool shock = false;
        for (const auto& b : out.bursts) shock = shock || (b.kind == 0 && b.born > born + 0.1f);
        check(shock, "secondary rupture shockwave at its beat");
    }
    {
        auto mist = [](int element) {
            World w; auto tracker = std::make_unique<GoreTracker>(); tracker->set_level(GoreLevel::kCarnage);
            GoreState out; w.count(1);
            w.creature(0, 2, 1, 6); w.step(*tracker, out);
            w.creature(0, 2, 10, 6, 0);
            put<int32_t>(w.ram, kCreatures + 0x1D0u, 100 + 10 * element);
            w.step(*tracker, out);
            for (const auto& b : out.bursts) if (b.kind == kGoreMistBurst) return b.plume;
            return GorePlume{};
        };
        const auto frost = mist(3), smoke = mist(1), acid = mist(4);
        check(frost.lift < acid.lift && acid.lift < 1 && smoke.lift > 1 && acid.duration > smoke.duration,
              "frost stays low, acid lingers and fire rises");
    }
    // ---- chain kills (section 7)
    {
        auto cloud_radius = [](unsigned count) {
            World w; auto tracker = std::make_unique<GoreTracker>(); tracker->set_level(GoreLevel::kCarnage);
            GoreState out; w.count(count);
            for (unsigned i = 0; i < count; ++i) w.creature(i, 4, 1, 6);
            w.step(*tracker, out);
            for (unsigned i = 0; i < count; ++i) w.creature(i, 4, 10, 6, 0);
            w.step(*tracker, out);
            float radius = 0;
            for (const auto& b : out.bursts) if (b.kind == kGoreMistBurst) radius = std::max(radius, b.radius);
            return radius;
        };
        const float single = cloud_radius(1), crowd = cloud_radius(10);
        // A ten-grunt chain triggers the 18% overkill size bonus before merging.
        check(single > 0 && crowd > single * 1.18f && crowd <= single * 1.18f * 1.40f + 0.001f,
              "overlapping kills grow a shared mist cloud within one body's spread budget");
    }
    {
        World w; auto tracker = std::make_unique<GoreTracker>(); auto& t = *tracker; t.set_level(GoreLevel::kHigh); GoreState out;
        w.count(4);
        for (unsigned i = 0; i < 4; ++i) w.creature(i, 4, 1, i < 3 ? 6.0f + i : 60.0f);
        w.step(t, out);
        for (unsigned i = 0; i < 4; ++i) w.creature(i, 4, 10, i < 3 ? 6.0f + i : 60.0f, 0.0f);
        w.step(t, out);
        unsigned grouped = 0, alone = 0, leaders = 0;
        uint16_t group = 0;
        for (const auto& d : out.deaths) {
            if (d.chain_group) { ++grouped; group = d.chain_group; leaders += d.chain_index == 0; }
            else ++alone;
        }
        bool same = true;
        for (const auto& d : out.deaths) if (d.chain_group) same = same && d.chain_group == group && d.chain_size == 3;
        check(out.deaths.size() == 4 && grouped == 3 && alone == 1 && leaders == 1 && same,
              "nearby simultaneous deaths form one chain; a distant one stays alone");
    }
    {
        DeathSequencer waves;
        DeathContext c;
        c.id = 1; c.born = 10; c.overkill = true;
        auto* lead = waves.begin(c, 1, 8);
        c.id = 2; c.center[0] = 5;
        auto* far = waves.begin(c, 1, 8);
        c.id = 3; c.center[0] = 1;
        auto* near = waves.begin(c, 1, 8);
        check(lead && far && near && far->stage_time(DeathStage::kSeparation) > near->stage_time(DeathStage::kSeparation)
              && near->ctx.wave_delay > 0 && far->ctx.wave_delay <= 0.14f, "chain ripples follow distance, independent of record order");
        check(lead && near && far && lead->ctx.pool_group && lead->ctx.pool_group == near->ctx.pool_group &&
              lead->ctx.pool_group == far->ctx.pool_group, "a chain shares the first pool's identity");
        check(death_kick(c, 10.03f, 1)[0] < 0 && death_kick(c, 10.03f, -1)[0] > 0 &&
              death_kick(c, 10.3f, 1)[0] == 0 && far && death_kick(far->ctx, 10.14f, 1)[0] == 0,
              "camera impulse follows the blow, decays and ignores chain followers");
        DebrisWaves shock;
        c.attack = AttackClass::kExplosive;
        shock.consider(c, 10.14f);
        check(shock.lift(10.14f, 2, 0, 0, 9) > 0 && shock.lift(10.14f, 2, 4, 0, 9) == 0 &&
              shock.lift(10.14f, 2, 0, 0, 10.1f) == 0, "blasts respect floors and ignore freshly launched debris");
        check(debris_heave(0.01f, 2, 5) == 0 && debris_heave(0.18f, 2, 5) > 0 &&
              debris_heave(0.45f, 2, 5) == 0 && debris_heave(0.18f, 6, 5) == 0, "blast lifts local debris and settles it");
    }
    // ---- determinism: the same script gives the same remains
    {
        auto run = [] {
            World w; auto tracker = std::make_unique<GoreTracker>(); auto& t = *tracker; t.set_level(GoreLevel::kCarnage); GoreState out;
            w.count(3);
            for (uint32_t k = 0; k < 41; ++k) { kill(w, t, out, k % 3, k, 4.0f + (k % 3) * 2.0f); w.creature(k % 3, k, 0, 0); w.step(t, out); }
            double sum = 0;
            for (const auto& fr : out.fragments) sum += fr.origin[0] * 3 + fr.velocity[1] + fr.born + fr.seed % 97;
            for (const auto& d : out.drops) sum += d.velocity[0] + d.born;
            return sum + out.pools.size() + out.fx.decals.size() * 7;
        };
        check(run() == run(), "deterministic destruction for every enemy type at Carnage");
    }
    // ---- bounded budgets under sustained Carnage
    {
        World w; auto tracker = std::make_unique<GoreTracker>(); auto& t = *tracker; t.set_level(GoreLevel::kCarnage); GoreState out;
        w.count(1);
        for (unsigned i = 0; i < 200; ++i) { kill(w, t, out, 0, 24 + (i % 2) * 2, 6.0f); w.creature(0, 24, 0, 0); w.step(t, out); }
        const GoreBudget b = gore_budget(GoreLevel::kCarnage);
        check(out.fragments.size() <= b.fragments && out.drops.size() <= b.drops && out.pools.size() <= b.pools &&
              out.bursts.size() <= b.bursts && out.fx.lights.size() <= GoreFx::kMaxLights &&
              out.fx.decals.size() <= GoreFx::kMaxDecals && out.deaths.size() <= kMaxDeathSequences,
              "Carnage workload stays inside its budgets");
    }
    // ---- gore Off: no sequences, records or staged audio
    {
        World w; auto tracker = std::make_unique<GoreTracker>(); auto& t = *tracker; t.set_level(GoreLevel::kOff); t.set_enhancements(kDeathSpectacle | kDismemberment); GoreState out;
        w.count(1);
        gdl::destruction_audio_reset();
        kill(w, t, out, 0, 2, 6.0f);
        for (int k = 0; k < 10; ++k) w.step(t, out);
        check(out.deaths.empty() && out.fx.empty() && gdl::destruction_audio_stats().cues == 0, "gore Off runs no next-generation destruction");
    }
    // ---- level change clears the event state
    {
        World w; auto tracker = std::make_unique<GoreTracker>(); auto& t = *tracker; t.set_level(GoreLevel::kHigh); GoreState out;
        w.count(1);
        kill(w, t, out, 0, 2, 6.0f);
        put<int32_t>(w.ram, 0x8021CE90u, 4);
        w.step(t, out);
        check(out.deaths.empty() && out.fx.empty(), "a scene transition clears stale sequences and records");
    }
    // ---- bosses: finale only at the confirmed terminal disappearance of the main record
    {
        auto boss_world = [](World& w, float health, bool present) {
            constexpr uint32_t rec = 0x80236990u, type = 0x80300000u, file = 0x80300400u;
            put<int32_t>(w.ram, 0x8021D16Cu, 30);                  // Dragon level
            put<uint32_t>(w.ram, 0x8021D15Cu, present ? 1u : 0u);
            put<uint32_t>(w.ram, type + 0xFCu, file);
            put<int16_t>(w.ram, file + 0x18u, int16_t(4));
            put<float>(w.ram, type + 0x8Cu, 6.0f);
            put<uint32_t>(w.ram, rec, present ? type : 0u);
            put<uint32_t>(w.ram, rec + 0x08u, 0x80320000u);
            put<float>(w.ram, rec + 0x23Cu, health);
            put<float>(w.ram, rec + 0x4Cu, 10.0f); put<float>(w.ram, rec + 0x50u, 8.0f); put<float>(w.ram, rec + 0x54u, -4.0f);
        };
        auto boss_deaths = [](const GoreState& s) { unsigned n = 0; for (const auto& d : s.deaths) n += d.boss; return n; };
        {   // Starting a capture on an already-dead record supplies no valid kill or body.
            World w; auto tracker = std::make_unique<GoreTracker>(); auto& t = *tracker; t.set_level(GoreLevel::kCarnage); GoreState out;
            boss_world(w, 0.0f, true); w.step(t, out);
            boss_world(w, 0.0f, false);
            for (int k = 0; k < 16; ++k) w.step(t, out);
            check(out.deaths.empty(), "an initially dead boss cannot replay a stale finale");
        }
        auto sprays = [&](int parts, float separation) {
            World w; auto tracker = std::make_unique<GoreTracker>(); auto& t = *tracker; t.set_level(GoreLevel::kCarnage); GoreState out;
            for (float health : {500.0f, 490.0f}) {
                boss_world(w, health, true);
                constexpr uint32_t rec = 0x80236990u;
                put<uint32_t>(w.ram, 0x8021D15Cu, uint32_t(parts));
                std::memcpy(w.ram.data() + rec - kGuestBase + 0x288, w.ram.data() + rec - kGuestBase, 0x288);
                put<float>(w.ram, rec + 0x288 + 0x4C, 10.0f + separation);
                w.step(t, out);
            }
            return out.drops.size();
        };
        const auto single = sprays(1, 0);
        check(single && sprays(2, 0) == single && sprays(2, 4) > single, "overlapping wounds share a spray, distant wounds do not");
        for (int kind = 30; kind <= 40; ++kind) {
            World w; auto tracker = std::make_unique<GoreTracker>(); auto& t = *tracker;
            t.set_level(GoreLevel::kCarnage); GoreState out;
            auto sample = [&](float health, bool present) {
                boss_world(w, health, present);
                put<int32_t>(w.ram, 0x8021D16Cu, kind);
                w.step(t, out);
            };
            sample(500, true); sample(0, true); sample(0, false);
            for (int k = 0; k < 70 && out.deaths.empty(); ++k) w.step(t, out);
            bool intact = t.dismember_events().empty();
            for (const auto& piece : out.fragments) intact &= piece.organ == Organ::None;
            check(intact, "boss death and finale leave no anatomy or severed limbs");
            bool moving = false;
            const auto& profile = destruction_profile(kind);
            if (boss_deaths(out) == 1) {
                const float first = out.deaths.back().born + profile.rupture;
                for (const auto& a : out.bursts) for (const auto& b : out.bursts) {
                    if (a.kind || b.kind || std::fabs(a.born - first) > 0.001f ||
                        std::fabs(b.born - first - profile.aftershock_gap) > 0.001f) continue;
                    moving |= std::hypot(a.origin[0] - b.origin[0], a.origin[1] - b.origin[1], a.origin[2] - b.origin[2]) > 0.01f;
                }
            }
            bool finale = false;
            if (boss_deaths(out) == 1) for (const auto& b : out.bursts) {
                float elapsed = b.born - out.deaths.back().born;
                finale |= b.kind == 0 && elapsed >= 2.0f && elapsed < profile.finale;
            }
            check(finale, (std::string(profile.name) + " has a final shockwave after two seconds").c_str());
            check(moving, (std::string(profile.name) + " finale has spatially distinct timed ruptures").c_str());
        }
        {   // killed, disappears, stays gone: one finale after the confirmation window
            World w; auto tracker = std::make_unique<GoreTracker>(); auto& t = *tracker; t.set_level(GoreLevel::kHigh); GoreState out;
            boss_world(w, 500.0f, true); w.step(t, out); w.step(t, out);
            boss_world(w, 0.0f, true); w.step(t, out);
            check(boss_deaths(out) == 0, "the kill itself keeps the original finale (no premature destruction)");
            boss_world(w, 0.0f, false); w.step(t, out);
            check(boss_deaths(out) == 0, "disappearance waits for confirmation");
            for (int k = 0; k < 12; ++k) w.step(t, out);
            check(boss_deaths(out) == 1 && out.deaths.back().kind == 30, "confirmed terminal disappearance fires one finale");
            for (int k = 0; k < 30; ++k) w.step(t, out);
            unsigned finales = 0;
            for (const auto& d : out.deaths) finales += d.boss;
            check(finales <= 1, "the finale never repeats");
        }
        {   // killed, disappears, a new form appears inside the window: phase change, no finale
            World w; auto tracker = std::make_unique<GoreTracker>(); auto& t = *tracker; t.set_level(GoreLevel::kHigh); GoreState out;
            boss_world(w, 500.0f, true); w.step(t, out); w.step(t, out);
            boss_world(w, 0.0f, true); w.step(t, out);
            boss_world(w, 0.0f, false); w.step(t, out);
            boss_world(w, 800.0f, true); put<uint32_t>(w.ram, 0x80236990u + 0x08u, 0x80330000u); w.step(t, out);
            for (int k = 0; k < 20; ++k) w.step(t, out);
            check(boss_deaths(out) == 0, "a phase change (new boss form) cancels the finale");
        }
        {   // disappears while alive (temporary disappearance): no finale
            World w; auto tracker = std::make_unique<GoreTracker>(); auto& t = *tracker; t.set_level(GoreLevel::kHigh); GoreState out;
            boss_world(w, 500.0f, true); w.step(t, out); w.step(t, out);
            boss_world(w, 500.0f, false); for (int k = 0; k < 20; ++k) w.step(t, out);
            check(boss_deaths(out) == 0, "temporary disappearance never triggers a finale");
        }
    }
    std::printf("%s (%d failures)\n", failures ? "FAILED" : "PASS destruction tests", failures);
    return failures ? 1 : 0;
}
