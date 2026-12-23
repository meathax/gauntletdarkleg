#pragma once
// The solid pieces a blast throws about (docs/scene_render.md, "Explosions"): closed forms of the game clock like the remains of
// the gore (scene/gore_motion.h, whose flight, hops and landing they use). Drawn as parts of fx/explosion/debris.gkit
// (art_sources/explosion/make_debris.py) by the mesh pass of the gore; the fire that some of them drag along is drawn with the
// blast (explosion_fx.h, "puffs").

#include "explosion_events.h"
#include "../scene/gore_ground.h"
#include "../scene/gore_motion.h"

namespace gdl::scene_render {

enum class BlastStuff : uint8_t { kStave, kSplinter, kHoop, kBolt, kStone, kGlass, kPot, kCount };
inline constexpr const char* kBlastStuffNames[static_cast<size_t>(BlastStuff::kCount)] = {"stave_", "splinter_", "hoop_", "bolt_", "stone_", "glass_", "pot_"};

struct BlastPiece {
    gdl::scene::GoreFragment f;
    BlastStuff stuff = BlastStuff::kStone;
    float pick = 0.0f;                 // 0..1: which of the parts of its kind
    float scale = 0.036f;              // world units for a centimetre of the kit: a barrel is 2.7 units high
    bool mirror = false;
    float burn = 0.0f;                 // seconds it burns, 0 = not at all
    float life = 12.0f;                // seconds until it has gone
    float charred = 0.0f, frost = 0.0f, tint[4] = {};
};
inline constexpr float kBlastPieceFade = 1.6f;

// What is thrown and how: share of the pieces, speed over the ground, speed upwards, spin
struct BlastThrow { BlastStuff stuff; float share, out_lo, out_hi, up_lo, up_hi, spin, bounce, burning; };
inline std::pair<const BlastThrow*, size_t> blast_throws(BlastKind k) {
    using S = BlastStuff;
    static constexpr BlastThrow barrel[] = {{S::kStave, 0.30f, 6.0f, 15.0f, 7.0f, 15.0f, 11.0f, 0.30f, 0.60f}, {S::kSplinter, 0.28f, 9.0f, 21.0f, 5.0f, 15.0f, 17.0f, 0.34f, 0.45f},
                                            {S::kHoop, 0.10f, 6.0f, 12.0f, 9.0f, 15.0f, 9.0f, 0.42f, 0.0f}, {S::kBolt, 0.08f, 9.0f, 18.0f, 6.0f, 14.0f, 20.0f, 0.42f, 0.0f},
                                            {S::kStone, 0.24f, 4.0f, 12.0f, 7.0f, 16.0f, 12.0f, 0.28f, 0.0f}};
    static constexpr BlastThrow bomb[] = {{S::kStone, 0.65f, 3.0f, 9.0f, 5.0f, 12.0f, 14.0f, 0.28f, 0.0f}, {S::kSplinter, 0.35f, 5.0f, 12.0f, 4.0f, 10.0f, 18.0f, 0.34f, 0.7f}};
    // the shards of the jug are wet with what was in it: each drags burning liquid along
    static constexpr BlastThrow flask[] = {{S::kPot, 0.52f, 7.0f, 19.0f, 2.0f, 10.0f, 15.0f, 0.26f, 1.0f}, {S::kGlass, 0.48f, 4.0f, 14.0f, 2.0f, 9.0f, 22.0f, 0.36f, 0.0f}};
    static constexpr BlastThrow rubble[] = {{S::kStone, 1.0f, 3.0f, 9.0f, 5.0f, 12.0f, 14.0f, 0.30f, 0.0f}};
    switch (k) {
        case BlastKind::kBarrel: case BlastKind::kToxic: case BlastKind::kKamikaze: return {barrel, std::size(barrel)};
        case BlastKind::kPotion: case BlastKind::kAcid: return {flask, std::size(flask)};
        case BlastKind::kCold: return {rubble, std::size(rubble)};
        default: return {bomb, std::size(bomb)};
    }
}

inline std::vector<BlastPiece> blast_pieces(const Blast& b, bool high, const gdl::scene::GroundProbe& ground) {
    using gdl::scene::GoreMaterial;
    const BlastLook& look = blast_look(b.kind);
    const unsigned count = look.debris[high ? 1 : 0];
    const auto [throws, kinds] = blast_throws(b.kind);
    const bool fire = look.hue == BlastHue::kPetrol, down = b.ground && b.pos[1] - b.floor < 1.5f * b.radius;
    std::vector<BlastPiece> out;
    out.reserve(count);
    const float turn = 6.2831853f * blast_unit(b.seed, 401u);
    float acc[8] = {};
    for (unsigned n = 0; n < count; ++n) {
        // kinds in turn by their share, directions spread round the circle
        size_t k = 0;
        for (size_t i = 0; i < kinds; ++i) { acc[i] += throws[i].share; if (acc[i] > acc[k]) k = i; }
        acc[k] -= 1.0f;
        const BlastThrow& t = throws[k];
        const auto r = [&](uint32_t salt) { return blast_unit(b.seed + n * 7919u, salt); };
        BlastPiece p;
        p.stuff = t.stuff; p.pick = r(1); p.mirror = r(2) < 0.5f;
        const float a = turn + 2.3999632f * static_cast<float>(n) + 0.9f * (r(3) - 0.5f), c = std::cos(a), s = std::sin(a);
        const float hard = std::clamp(std::sqrt(b.radius / 3.0f), 0.62f, 1.15f), q = r(4);
        const float across = (t.out_lo + (t.out_hi - t.out_lo) * q * q) * hard, up = (t.up_lo + (t.up_hi - t.up_lo) * r(5)) * hard;
        auto& f = p.f;
        const float in = 0.30f * b.radius;
        f.origin[0] = b.pos[0] + c * in; f.origin[2] = b.pos[2] + s * in;
        f.origin[1] = down ? b.floor + (0.12f + 0.62f * r(6)) * b.radius : b.pos[1] + (r(6) - 0.5f) * 0.5f * b.radius;
        if (t.stuff == BlastStuff::kStone && down) f.origin[1] = b.floor + 0.15f;           // struck out of the floor
        f.velocity[0] = c * across; f.velocity[1] = up; f.velocity[2] = s * across;
        f.gravity = 24.0f; f.bounce = t.bounce; f.born = b.born; f.seed = blast_hash(b.seed, 1000u + n);
        for (int i = 0; i < 3; ++i) {
            f.rotation[i] = 6.2831853f * r(10u + i);
            const float w = 2.0f * r(20u + i) - 1.0f;
            f.spin[i] = t.spin * (w < 0.0f ? -1.0f : 1.0f) * (0.25f + 0.75f * std::fabs(w));
        }
        switch (t.stuff) {
            case BlastStuff::kStave: f.shape = 2; f.radius = 0.55f; f.material = GoreMaterial::kWood; break;
            case BlastStuff::kSplinter: f.shape = 2; f.radius = 0.35f; f.material = GoreMaterial::kWood; break;
            case BlastStuff::kHoop: f.shape = 2; f.radius = 0.50f; f.material = GoreMaterial::kBone; break;     // iron rings on for a while
            case BlastStuff::kBolt: f.shape = 2; f.radius = 0.12f; f.material = GoreMaterial::kBone; break;
            default: f.shape = 3; f.radius = 0.16f; f.material = GoreMaterial::kStone; break;
        }
        // the small ones a little larger than life: they have to be seen from the game's camera
        p.scale = 0.036f * (t.stuff == BlastStuff::kStave || t.stuff == BlastStuff::kHoop ? 0.85f + 0.30f * r(7) : 1.05f + 0.45f * r(7));
        if (b.radius < 1.8f) p.scale *= 0.75f;
        p.life = 10.0f + 4.0f * r(8);
        const bool wood = t.stuff == BlastStuff::kStave || t.stuff == BlastStuff::kSplinter;
        if ((fire || t.stuff == BlastStuff::kPot) && r(9) < t.burning) p.burn = 0.9f + 1.9f * r(15);
        if (wood) p.charred = fire ? 0.16f + 0.40f * r(16) : 0.10f * r(16);
        if (look.hue == BlastHue::kCold) p.frost = 0.45f + 0.45f * r(17);
        if (look.hue == BlastHue::kAcid) { p.tint[0] = 0.34f; p.tint[1] = 0.62f; p.tint[2] = 0.13f; p.tint[3] = 0.20f + 0.25f * r(18); }
        gdl::scene::GroundHit hit;
        const auto contact = [&](float floor) { return gdl::scene::gore_contact_time(f.origin[1], f.velocity[1], f.gravity, floor + gdl::scene::gore_rest_lift(f)); };
        const gdl::scene::Ground g = gdl::scene::ground_arc(ground, f.origin, f.velocity, f.origin[1] + 1.5f, contact, hit);
        f.fall = g == gdl::scene::Ground::kVoid || (g == gdl::scene::Ground::kUnknown && !b.ground);
        f.floor_y = g == gdl::scene::Ground::kHit ? hit.y : b.ground ? b.floor : f.origin[1] - 40.0f;
        out.push_back(p);
    }
    return out;
}

// Where a piece is, and how it lies, `age` seconds after the blast. False: it has gone.
inline bool blast_piece_pose(const BlastPiece& p, const gdl::scene::GoreFragmentPath& path, float age, gdl::scene::GoreFragmentPose& pose) {
    const auto& f = p.f;
    if (age < 0.0f || age >= p.life || (f.fall && age > path.contact + 2.5f)) return false;
    pose = gdl::scene::gore_fragment_pose(f, path, age);
    if (f.fall && age >= path.contact)
        for (int k = 0; k < 3; ++k) pose.position[k] = f.origin[k] + f.velocity[k] * age - (k == 1 ? 0.5f * f.gravity * age * age : 0.0f);
    return true;
}

} // namespace gdl::scene_render
