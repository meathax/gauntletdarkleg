// Gore Off / legacy-equivalence probe (not part of any build target): drives the gore tracker through a scripted
// set of creature hits and deaths and prints one hash of every retained remain. Built once against the committed
// scene_gore sources and once against the working tree, it proves that the gore Off path (with the death spectacle
// and battle-mark enhancements that still spawn remains at Off) is unchanged by the next-generation destruction work.
//   clang++ -std=c++20 -I<runtime> -I<runtime>/scene destruction_off_probe.cpp scene_capture.cpp scene_geometry.cpp
//           scene_gore.cpp scene_limbs.cpp
#include "scene_capture.h"
#include "scene_gore.h"

#include <cstdio>
#include <cstring>
#include <vector>

using namespace gdl::scene;

namespace {
template <class T> void put(std::vector<uint8_t>& ram, uint32_t a, T v) { std::memcpy(ram.data() + a - kGuestBase, &v, sizeof v); }

uint64_t h = 1469598103934665603ull;
void mix(const void* p, size_t n) {
    const auto* b = static_cast<const uint8_t*>(p);
    for (size_t i = 0; i < n; ++i) { h ^= b[i]; h *= 1099511628211ull; }
}
void mixf(const float* f, size_t n) { mix(f, n * sizeof(float)); }

void hash_state(const GoreState& s) {
    for (const auto& p : s.pools) { mixf(p.center, 3); mix(&p.radius_x, 4); mix(&p.radius_z, 4); mix(&p.angle, 4); mixf(p.colour, 3); mix(&p.born, 4); mix(&p.grow, 4); mix(&p.seed, 4); }
    for (const auto& p : s.marks) { mixf(p.center, 3); mix(&p.radius_x, 4); mix(&p.born, 4); mix(&p.seed, 4); }
    for (const auto& f : s.fragments) { mixf(f.origin, 3); mixf(f.velocity, 3); mix(&f.radius, 4); mix(&f.born, 4); mix(&f.flight, 4); mix(&f.seed, 4); mix(&f.shape, 1); mix(&f.material, 1); }
    for (const auto& d : s.drops) { mixf(d.origin, 3); mixf(d.velocity, 3); mix(&d.radius, 4); mix(&d.born, 4); mix(&d.seed, 4); }
    for (const auto& r : s.ribbons) { mixf(r.origin, 3); mixf(r.velocity, 3); mix(&r.born, 4); mix(&r.seed, 4); }
    for (const auto& b : s.bursts) { mixf(b.origin, 3); mixf(b.colour, 3); mix(&b.radius, 4); mix(&b.born, 4); mix(&b.kind, 1); }
    for (const auto& b : s.impacts) { mixf(b.origin, 3); mix(&b.radius, 4); mix(&b.born, 4); mix(&b.kind, 1); }
    for (const auto& sp : s.splashes) { mixf(sp.center, 3); mix(&sp.radius, 4); mix(&sp.born, 4); }
    const size_t sizes[] = {s.pools.size(), s.marks.size(), s.fragments.size(), s.drops.size(), s.ribbons.size(),
                            s.bursts.size(), s.impacts.size(), s.splashes.size(), s.elemental.size()};
    mix(sizes, sizeof sizes);
}
} // namespace

int main() {
    std::vector<uint8_t> ram(kGuestRamSize);
    put<uint32_t>(ram, 0x8021CC00u, 0x400Fu);
    put<int32_t>(ram, 0x8021CE90u, 3);
    put<uint32_t>(ram, 0x8022BFF0u, 0x80510000u);
    put<uint32_t>(ram, 0x8022C070u, 0x80420000u);
    for (unsigned i = 0; i < 5; ++i) put<uint32_t>(ram, 0x8022FE90u + 4u * i, 100u + i * 10u);
    // one hero at the origin (the attacker of every blow)
    put<uint32_t>(ram, 0x8021E3F0u + 0xC8u, 1u);
    put<float>(ram, 0x8021E3F0u + 0x34u, 0.0f); put<float>(ram, 0x8021E3F0u + 0x38u, 5.0f); put<float>(ram, 0x8021E3F0u + 0x3Cu, 0.0f);
    GuestRam guest(ram.data());
    const unsigned enh[] = {0u, kDeathSpectacle | kBattleMarks | kDamageReactions, kDeathSpectacle | kBattleMarks | kDamageReactions | kDismemberment};
    std::printf("probe");
    for (unsigned e : enh) {
        GoreTracker t;
        t.set_level(GoreLevel::kOff);
        t.set_enhancements(e);
        GoreState out;
        FrameState f;
        f.game_state = 0x400F; f.dt = 1.0f / 30.0f;
        h = 1469598103934665603ull;
        const unsigned n = 6;
        put<int32_t>(ram, 0x8021CD28u, static_cast<int32_t>(n));
        for (unsigned round = 0; round < 6; ++round) {
            for (unsigned i = 0; i < n; ++i) {
                const uint32_t cr = 0x80220BB0u + i * 0x368u;
                put<uint32_t>(ram, cr, (round * 7u + i * 5u) % 41u);
                put<uint32_t>(ram, cr + 4u, 0x80280010u + i * 0x100u);
                put<float>(ram, cr + 0x2Cu, 4.0f + 3.0f * i); put<float>(ram, cr + 0x30u, 5.0f); put<float>(ram, cr + 0x34u, -3.0f + i);
                put<float>(ram, cr + 0x220u, 1.5f + 0.4f * i);
                put<int16_t>(ram, cr + 0x2ECu, i == 3 ? int16_t(0x12) : int16_t(4));
                put<int32_t>(ram, cr + 0x1D0u, static_cast<int32_t>(100u + ((round + i) % 5u) * 10u));
                put<float>(ram, cr + 0x1E4u, 40.0f);
                put<int32_t>(ram, cr + 0x9Cu, 1);
            }
            f.game_time += 0.1f; t.observe(guest, f, out); hash_state(out);
            for (unsigned i = 0; i < n; ++i) put<float>(ram, 0x80220BB0u + i * 0x368u + 0x1E4u, 25.0f);   // a hit
            f.game_time += 0.1f; t.observe(guest, f, out); hash_state(out);
            for (unsigned i = 0; i < n; ++i) {                                                           // the kills
                put<float>(ram, 0x80220BB0u + i * 0x368u + 0x1E4u, i % 2 ? -30.0f : 0.0f);
                put<int32_t>(ram, 0x80220BB0u + i * 0x368u + 0x9Cu, 10);
            }
            f.game_time += 0.1f; t.observe(guest, f, out); hash_state(out);
            for (unsigned i = 0; i < n; ++i) put<int32_t>(ram, 0x80220BB0u + i * 0x368u + 0x9Cu, 0);   // retired
            f.game_time += 0.1f; t.observe(guest, f, out); hash_state(out);
        }
        for (unsigned k = 0; k < 40; ++k) { f.game_time += 0.25f; t.observe(guest, f, out); hash_state(out); }
        std::printf(" %016llx", static_cast<unsigned long long>(h));
    }
    std::printf("\n");
    return 0;
}
