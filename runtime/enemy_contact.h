#ifndef GDL_ENEMY_CONTACT_H
#define GDL_ENEMY_CONTACT_H
// Forgiving player-vs-enemy collision hitboxes and smooth tangential sliding.
//
// In the original arcade game, player movement against creatures and critters
// (PlayerActionUpdate 0x80033D14, CreatureSegmentBlock 0x80032004,
// PlayerCritterHit 0x80032208) causes players to snag and get stuck for four
// compounding reasons:
//   1. CreatureSegmentBlock tests the full combined radius (player 1.5 +
//      creature 1.5 = 3.0 units for standard enemies — over twice their visual
//      body width, matching hero-vs-hero before player_contact_scale = 0.45f).
//   2. CreatureSegmentBlock has an `inside` shortcut (d2 < cr_r^2) that skips
//      MissileSegmentHit's directional `side=1` check, trapping a player who
//      overlaps an enemy even when walking directly away from it.
//   3. pa_hit_creatures hard-zeroes horizontal movement (mv.x = mv.z = 0) on
//      any contact instead of sliding tangentially around the enemy cylinder.
//   4. CritterBodySegmentHit passes side=0 and pa_collide hard-zeroes mv on
//      critter contact, gluing players to bosses even when walking away, while
//      LU(FR_CRITTER) is also required at full radius for melee hit detection.
//
// This header keeps melee targeting, auto-melee, Death grabs, thrown/carried
// bowling attacks, teleporter crushes, respawn clearance, and enemy attack AI
// (CreaturePlayerHit) intact while shrinking the movement-blocking radii,
// removing the 360-degree `inside` trap, and projecting blocked movement onto
// the enemy tangent (clamped against walls, cliffs/edges, and other enemies).
#include "player_contact.h"
#include "recomp.h"
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>

extern "C" void gdl_enemy_contact_reset(void);

namespace gdl::enemy_contact {

// Combined horizontal movement blocking radius scale against normal creatures
// (matches player_contact_scale = 0.45f: standard 3.0 -> 1.35 units).
inline constexpr float kCreatureRadiusScale = gdl::player_contact_scale;
// Combined horizontal movement blocking radius scale against boss/critter cores
// and hit zones (leaves LU(FR_CRITTER) untouched at full radius for melee hits).
inline constexpr float kCritterRadiusScale = 0.50f;

// Hooked instruction PCs (cached KSEG0 canonical form; match with pc & ~0x20000000u).
inline constexpr uint32_t kCreatureRadiusMulPc  = 0x8003210Cu; // mul.s $f0, $f6, $f6 (block 0x800320D0)
inline constexpr uint32_t kCreatureRadiusMulRaw = 0x46063002u;
inline constexpr uint32_t kCreatureInsideCmpPc  = 0x80032128u; // c.lt.s $f1, $f0     (block 0x80032124)
inline constexpr uint32_t kCreatureInsideCmpRaw = 0x4600083Cu;
inline constexpr uint32_t kCreatureStopBranchPc = 0x80034E2Cu; // bnel $s4, $v0, 0x80034F08 (block 0x80034E2C)
inline constexpr uint32_t kCreatureStopBranchRaw= 0x56820036u;
inline constexpr uint32_t kCreatureAfterStopPc  = 0x80034F18u; // lw $t1, 0x144($sp)  (block 0x80034F18)
inline constexpr uint32_t kCreatureAfterStopRaw = 0x8FA90144u;
inline constexpr uint32_t kCritterStopZeroPc    = 0x80034F50u; // sw $zero, 0x30($sp) (block 0x80034F50)
inline constexpr uint32_t kCritterStopZeroRaw   = 0xAFA00030u;
inline constexpr uint32_t kCritterAfterStopPc   = 0x80034F60u; // addiu $v0, $zero, 2 (block 0x80034F60)
inline constexpr uint32_t kCritterAfterStopRaw  = 0x24020002u;

// Caller return address of pa_hit_creatures -> CreatureSegmentBlock (0x80034D78 jal 0x80032004).
inline constexpr uint32_t kPlayerActionCreatureCaller = 0x80034D80u;

// Guest memory layout constants (verified against src/game/enemy.h, player_action.h, critter.h).
inline constexpr uint32_t kCreaturesBase     = 0x80220BB0u;
inline constexpr uint32_t kCreatureStride    = 0x368u;
inline constexpr uint32_t kCreatureMax       = 28u;
inline constexpr uint32_t kCreatureCountAddr = 0x8021CD28u;
inline constexpr uint32_t kDyingBlockAddr    = 0x8021CC6Cu;
inline constexpr uint32_t kWallNormalAddr    = 0x8015B878u;

inline constexpr uint32_t kCrKindOff   = 0x000u;
inline constexpr uint32_t kCrFxPosOff  = 0x048u;
inline constexpr uint32_t kCrStateOff  = 0x09Cu;
inline constexpr uint32_t kCrRadiusOff = 0x21Cu;
inline constexpr uint32_t kCrHeightOff = 0x220u;

inline constexpr uint32_t kPlRadiusOff = 0x7E0u;
inline constexpr uint32_t kPlHeightOff = 0x7E4u;
inline constexpr uint32_t kPlWallOff   = 0x854u;

inline constexpr uint32_t kCrtTypeOff    = 0x000u;
inline constexpr uint32_t kCrtCentreOff  = 0x04Cu;
inline constexpr uint32_t kCrtZonesOff   = 0x270u;
inline constexpr uint32_t kCtyFlagsOff   = 0x088u;
inline constexpr uint32_t kCtyHeightOff  = 0x08Cu;
inline constexpr uint32_t kCtyRadiusOff  = 0x090u;
inline constexpr uint32_t kCtyZoneCntOff = 0x0F4u;
inline constexpr uint32_t kCznStride     = 0x4Cu;
inline constexpr uint32_t kCznDefOff     = 0x00u;
inline constexpr uint32_t kCznActiveOff  = 0x04u;
inline constexpr uint32_t kCznPosOff     = 0x30u;
inline constexpr uint32_t kCznHealthOff  = 0x44u;
inline constexpr uint32_t kCznDamageOff  = 0x48u;
inline constexpr uint32_t kCzdRadiusOff  = 0x20u;

// PlayerActionUpdate stack frame offsets (src/game/player_action.c).
inline constexpr uint32_t kFrPosOff      = 0x020u;
inline constexpr uint32_t kFrMoveOff     = 0x030u;
inline constexpr uint32_t kFrWantOff     = 0x040u;
inline constexpr uint32_t kFrDestOff     = 0x050u;
inline constexpr uint32_t kFrCreatureOff = 0x128u;

struct Vec2 {
    float x = 0.0f;
    float z = 0.0f;
};

struct State {
    bool creature_pending = false;
    bool critter_pending = false;
    uint32_t sp = 0;
    float sx = 0.0f;
    float sz = 0.0f;
    void reset() { creature_pending = false; critter_pending = false; sp = 0; sx = 0.0f; sz = 0.0f; }
};

namespace detail {

// Use plain IEEE-754 single-precision sqrt(a*a + b*b) instead of std::hypot so
// cross-OS lockstep netplay (Windows, Linux, macOS) never diverges by 1 ULP.
inline float hypot2(float a, float b) { return std::sqrt(a * a + b * b); }

inline bool valid_ram_addr(uint32_t addr, size_t bytes, size_t ram_size, size_t &off) {
    if ((addr & 0xC0000000u) != 0x80000000u) return false;
    off = size_t(addr & 0x1FFFFFFFu);
    return off + bytes <= ram_size;
}

inline uint32_t read_u32(const uint8_t *ram, size_t ram_size, uint32_t addr, bool *ok = nullptr) {
    size_t off = 0;
    if (!valid_ram_addr(addr, 4, ram_size, off)) {
        if (ok) *ok = false;
        return 0;
    }
    uint32_t v = 0;
    std::memcpy(&v, ram + off, 4);
    if (ok) *ok = true;
    return v;
}

inline int32_t read_i32(const uint8_t *ram, size_t ram_size, uint32_t addr, bool *ok = nullptr) {
    return int32_t(read_u32(ram, ram_size, addr, ok));
}

inline int16_t read_i16(const uint8_t *ram, size_t ram_size, uint32_t addr, bool *ok = nullptr) {
    size_t off = 0;
    if (!valid_ram_addr(addr, 2, ram_size, off)) {
        if (ok) *ok = false;
        return 0;
    }
    int16_t v = 0;
    std::memcpy(&v, ram + off, 2);
    if (ok) *ok = true;
    return v;
}

inline float read_f32(const uint8_t *ram, size_t ram_size, uint32_t addr, bool *ok = nullptr) {
    const uint32_t bits = read_u32(ram, ram_size, addr, ok);
    float f = 0.0f;
    std::memcpy(&f, &bits, 4);
    return f;
}

inline void write_f32(uint8_t *ram, size_t ram_size, uint32_t addr, float v) {
    size_t off = 0;
    if (!valid_ram_addr(addr, 4, ram_size, off)) return;
    std::memcpy(ram + off, &v, 4);
}

inline bool normal_creature_probe(const uint8_t *ram, size_t ram_size, uint32_t sp) {
    // CreatureSegmentBlock (0x80032004) saves caller $s3 (s->code) at sp+0x5C,
    // caller $s4 (s->action) at sp+0x60, and caller $ra at sp+0x6C.
    bool ok_ra = false, ok_code = false, ok_act = false;
    const uint32_t caller = read_u32(ram, ram_size, sp + 0x6Cu, &ok_ra) & ~0x20000000u;
    if (!ok_ra || caller != kPlayerActionCreatureCaller) return false;
    const int32_t code = read_i32(ram, ram_size, sp + 0x5Cu, &ok_code);
    const int32_t action = read_i32(ram, ram_size, sp + 0x60u, &ok_act);
    if (!ok_code || !ok_act) return false;
    // Preserve teleporter-landing crush (code != 0) and thrown/carried bowling attacks.
    if (code != 0 || action == 0x70 || action == 0x76) return false;
    return true;
}

struct WorldBoundary {
    bool has_wall = false;
    float wnx = 0.0f;
    float wnz = 0.0f;
    bool has_edge = false;
    float bnx = 0.0f;
    float bnz = 0.0f;
};

inline WorldBoundary read_world_boundary(
    const uint8_t *ram, size_t ram_size, uint32_t player,
    float mvx, float mvz, float wx, float wz)
{
    WorldBoundary wb{};
    const float mv_len = hypot2(mvx, mvz);
    const uint32_t wall = read_u32(ram, ram_size, player + kPlWallOff);
    if (wall != 0) {
        const float wnx0 = read_f32(ram, ram_size, kWallNormalAddr);
        const float wnz0 = read_f32(ram, ram_size, kWallNormalAddr + 8u);
        const float wlen = hypot2(wnx0, wnz0);
        if (std::isfinite(wlen) && wlen > 1e-4f) {
            wb.has_wall = true;
            wb.wnx = wnx0 / wlen;
            wb.wnz = wnz0 / wlen;
        }
    }
    const float bx = mvx - wx;
    const float bz = mvz - wz;
    const float blen = hypot2(bx, bz);
    if (std::isfinite(blen) && blen > 1e-3f) {
        const float bnx = bx / blen;
        const float bnz = bz / blen;
        // Only treat b = mv - want as a boundary normal when mv itself wasn't
        // merely scaled down along the same direction (e.g. uphill slope clamp).
        if (mvx * bnx + mvz * bnz >= -1e-3f * mv_len) {
            wb.has_edge = true;
            wb.bnx = bnx;
            wb.bnz = bnz;
        }
    }
    return wb;
}

// Clamp candidate velocity (sx, sz) against active world boundary normals:
// the touched wall normal (when PA_WALL != 0) and any lateral correction that
// walls / cliffs / screen-edge / solid items already applied to FR_WANT -> FR_MOVE.
inline void apply_world_boundary_guard(
    const WorldBoundary &wb,
    float mvx, float mvz,
    bool has_primary, float pnx, float pnz,
    float &sx, float &sz)
{
    if (wb.has_wall) {
        const float vw = sx * wb.wnx + sz * wb.wnz;
        if (vw < 0.0f) {
            sx -= vw * wb.wnx;
            sz -= vw * wb.wnz;
            if ((has_primary && (sx * pnx + sz * pnz) < -1e-4f) ||
                (sx * mvx + sz * mvz) <= 1e-5f) {
                sx = 0.0f;
                sz = 0.0f;
                return;
            }
        }
    }
    if (wb.has_edge) {
        const float vb = sx * wb.bnx + sz * wb.bnz;
        if (vb < 0.0f) {
            sx -= vb * wb.bnx;
            sz -= vb * wb.bnz;
            if ((has_primary && (sx * pnx + sz * pnz) < -1e-4f) ||
                (wb.has_wall && (sx * wb.wnx + sz * wb.wnz) < -1e-4f) ||
                (sx * mvx + sz * mvz) <= 1e-5f) {
                sx = 0.0f;
                sz = 0.0f;
            }
        }
    }
}

// Prevent a slid step from pushing inward into any other active creature.
inline void apply_other_creatures_guard(
    const uint8_t *ram, size_t ram_size, uint32_t player,
    const WorldBoundary &wb,
    float px, float py, float pz, int32_t skip_idx,
    float mvx, float mvz,
    bool has_primary, float pnx, float pnz,
    float &sx, float &sz)
{
    if (sx == 0.0f && sz == 0.0f) return;
    const float player_r = read_f32(ram, ram_size, player + kPlRadiusOff);
    const float player_h = read_f32(ram, ram_size, player + kPlHeightOff);
    const int32_t raw_count = read_i32(ram, ram_size, kCreatureCountAddr);
    const uint32_t count = raw_count > 0 ? std::min(uint32_t(raw_count), kCreatureMax) : 0u;
    const bool dying_block = read_i32(ram, ram_size, kDyingBlockAddr) != 0;

    for (uint32_t k = 0; k < count; ++k) {
        if (int32_t(k) == skip_idx) continue;
        const uint32_t cr = kCreaturesBase + k * kCreatureStride;
        const int32_t st = read_i32(ram, ram_size, cr + kCrStateOff);
        if (st != 1 && st != 8 && !(st == 10 && dying_block)) continue;
        if (read_i32(ram, ram_size, cr + kCrKindOff) == 0x1C) continue;
        const float cr_r = read_f32(ram, ram_size, cr + kCrRadiusOff);
        const float cr_h = read_f32(ram, ram_size, cr + kCrHeightOff);
        if (!(cr_r > 0.0f) || !std::isfinite(cr_r)) continue;
        const float cy = read_f32(ram, ram_size, cr + kCrFxPosOff + 4u);
        if (std::fabs(cy - py) >= player_h + cr_h) continue;
        const float cx = read_f32(ram, ram_size, cr + kCrFxPosOff);
        const float cz = read_f32(ram, ram_size, cr + kCrFxPosOff + 8u);
        const float r = (player_r + cr_r) * kCreatureRadiusScale;
        const float ndx = (px + sx) - cx;
        const float ndz = (pz + sz) - cz;
        if (ndx * ndx + ndz * ndz >= r * r) continue;
        const float rx = px - cx;
        const float rz = pz - cz;
        const float rlen = hypot2(rx, rz);
        if (!(rlen > 1e-4f)) continue;
        const float nx = rx / rlen;
        const float nz = rz / rlen;
        const float vn = sx * nx + sz * nz;
        if (vn < 0.0f) {
            sx -= vn * nx;
            sz -= vn * nz;
            if ((has_primary && (sx * pnx + sz * pnz) < -1e-4f) ||
                (wb.has_wall && (sx * wb.wnx + sz * wb.wnz) < -1e-4f) ||
                (wb.has_edge && (sx * wb.bnx + sz * wb.bnz) < -1e-4f) ||
                (sx * mvx + sz * mvz) <= 1e-5f) {
                sx = 0.0f;
                sz = 0.0f;
                return;
            }
        }
    }
}

inline Vec2 finalize_slide(float mvx, float mvz, float sx, float sz) {
    if (!std::isfinite(sx) || !std::isfinite(sz)) return {0.0f, 0.0f};
    const float slen = hypot2(sx, sz);
    const float mlen = hypot2(mvx, mvz);
    if (slen < 1e-5f || mlen < 1e-5f) return {0.0f, 0.0f};
    if (slen > mlen) {
        const float k = mlen / slen;
        sx *= k;
        sz *= k;
    }
    return {sx, sz};
}

} // namespace detail

// Compute the tangential slide when player movement (mvx, mvz) from (px, py, pz)
// is blocked by creature `hit_idx` at `cr_addr`.
inline Vec2 compute_creature_slide(
    const uint8_t *ram, size_t ram_size, uint32_t player,
    uint32_t cr_addr, int32_t hit_idx,
    float px, float py, float pz,
    float mvx, float mvz, float wx, float wz)
{
    if (!std::isfinite(mvx) || !std::isfinite(mvz)) return {0.0f, 0.0f};
    if (mvx == 0.0f && mvz == 0.0f) return {0.0f, 0.0f};

    bool ok_x = false, ok_z = false;
    const float cx = detail::read_f32(ram, ram_size, cr_addr + kCrFxPosOff, &ok_x);
    const float cz = detail::read_f32(ram, ram_size, cr_addr + kCrFxPosOff + 8u, &ok_z);
    if (!ok_x || !ok_z || !std::isfinite(cx) || !std::isfinite(cz)) return {0.0f, 0.0f};

    const float rx = px - cx;
    const float rz = pz - cz;
    const float rlen = detail::hypot2(rx, rz);
    float sx = mvx, sz = mvz;
    float pnx = 0.0f, pnz = 0.0f;
    bool has_primary = false;

    if (rlen > 1e-4f) {
        pnx = rx / rlen;
        pnz = rz / rlen;
        const float vn = mvx * pnx + mvz * pnz;
        if (vn < 0.0f) {
            sx = mvx - vn * pnx;
            sz = mvz - vn * pnz;
            has_primary = true;
        }
    }

    const detail::WorldBoundary wb = detail::read_world_boundary(ram, ram_size, player, mvx, mvz, wx, wz);
    detail::apply_world_boundary_guard(wb, mvx, mvz, has_primary, pnx, pnz, sx, sz);
    detail::apply_other_creatures_guard(ram, ram_size, player, wb, px, py, pz, hit_idx, mvx, mvz, has_primary, pnx, pnz, sx, sz);
    return detail::finalize_slide(mvx, mvz, sx, sz);
}

// Compute forgiving movement/slide when PlayerCritterHit matched `crit_addr`.
// Leaves LU(FR_CRITTER) intact for boss melee attacks while allowing movement
// outside the tightened inner core, free escape away from the boss, and
// tangential sliding along the inner core.
inline Vec2 compute_critter_slide(
    const uint8_t *ram, size_t ram_size, uint32_t player,
    uint32_t crit_addr,
    float px, float py, float pz,
    float mvx, float mvz, float wx, float wz)
{
    if (!std::isfinite(mvx) || !std::isfinite(mvz)) return {0.0f, 0.0f};
    if (mvx == 0.0f && mvz == 0.0f) return {0.0f, 0.0f};

    bool ok_type = false;
    const uint32_t type = detail::read_u32(ram, ram_size, crit_addr + kCrtTypeOff, &ok_type);
    if (!ok_type || type == 0) return {mvx, mvz};

    const float player_r = detail::read_f32(ram, ram_size, player + kPlRadiusOff);
    const uint32_t flags = detail::read_u32(ram, ram_size, type + kCtyFlagsOff);

    float sx = mvx, sz = mvz;
    float pnx = 0.0f, pnz = 0.0f;
    bool has_primary = false;

    auto constrain_cylinder = [&](float cx, float cy, float cz, float obs_r, float obs_h) -> bool {
        if (!(obs_r > 0.0f) || !std::isfinite(obs_r)) return true;
        if (std::fabs(cy - py) >= obs_h) return true;
        const float r_block = (player_r + obs_r) * kCritterRadiusScale;
        const float ndx = (px + sx) - cx;
        const float ndz = (pz + sz) - cz;
        if (ndx * ndx + ndz * ndz >= r_block * r_block) return true;
        const float rx = px - cx;
        const float rz = pz - cz;
        const float rlen = detail::hypot2(rx, rz);
        if (!(rlen > 1e-4f)) return true; // dead center overlap: allow escape
        const float nx = rx / rlen;
        const float nz = rz / rlen;
        const float vn = sx * nx + sz * nz;
        if (vn < 0.0f) {
            sx -= vn * nx;
            sz -= vn * nz;
            if (!has_primary) {
                pnx = nx;
                pnz = nz;
                has_primary = true;
            } else if ((sx * pnx + sz * pnz) < -1e-4f || (sx * mvx + sz * mvz) <= 1e-5f) {
                sx = 0.0f;
                sz = 0.0f;
                return false;
            }
        }
        return true;
    };

    // Check active live hit zones on segmented bosses first.
    if (flags & 2u) {
        const int16_t raw_nz = detail::read_i16(ram, ram_size, type + kCtyZoneCntOff);
        const uint32_t zones = detail::read_u32(ram, ram_size, crit_addr + kCrtZonesOff);
        const int nz = raw_nz > 0 ? std::min(int(raw_nz), 32) : 0;
        if (zones != 0) {
            for (int i = 0; i < nz; ++i) {
                const uint32_t z = zones + uint32_t(i) * kCznStride;
                if (detail::read_u32(ram, ram_size, z + kCznActiveOff) == 0) continue;
                const float hp = detail::read_f32(ram, ram_size, z + kCznHealthOff);
                const float dmg = detail::read_f32(ram, ram_size, z + kCznDamageOff);
                if (hp <= dmg) continue;
                const uint32_t def = detail::read_u32(ram, ram_size, z + kCznDefOff);
                if (def == 0) continue;
                const float zr = detail::read_f32(ram, ram_size, def + kCzdRadiusOff);
                const float zx = detail::read_f32(ram, ram_size, z + kCznPosOff);
                const float zy = detail::read_f32(ram, ram_size, z + kCznPosOff + 4u);
                const float zz = detail::read_f32(ram, ram_size, z + kCznPosOff + 8u);
                if (!constrain_cylinder(zx, zy, zz, zr, player_r + zr)) break;
            }
        }
    }

    // Check the critter's main body cylinder as well.
    if (sx != 0.0f || sz != 0.0f) {
        const float body_r = detail::read_f32(ram, ram_size, type + kCtyRadiusOff);
        const float body_h = detail::read_f32(ram, ram_size, type + kCtyHeightOff);
        const float cx = detail::read_f32(ram, ram_size, crit_addr + kCrtCentreOff);
        const float cy = detail::read_f32(ram, ram_size, crit_addr + kCrtCentreOff + 4u);
        const float cz = detail::read_f32(ram, ram_size, crit_addr + kCrtCentreOff + 8u);
        constrain_cylinder(cx, cy, cz, body_r, player_r + body_h);
    }

    if (has_primary) {
        const detail::WorldBoundary wb = detail::read_world_boundary(ram, ram_size, player, mvx, mvz, wx, wz);
        detail::apply_world_boundary_guard(wb, mvx, mvz, has_primary, pnx, pnz, sx, sz);
        detail::apply_other_creatures_guard(ram, ram_size, player, wb, px, py, pz, -1, mvx, mvz, has_primary, pnx, pnz, sx, sz);
    }
    return detail::finalize_slide(mvx, mvz, sx, sz);
}

// Per-instruction hook called from gdl_step_predecoded when gdl_enemy_contact != 0.
inline void step(State &st, recomp_context *ctx, uint8_t *ram, size_t ram_size, uint32_t pc, uint32_t raw) {
    const uint32_t canon = pc & ~0x20000000u;
    const uint32_t sp = uint32_t(ctx->r29);

    if (canon == kCreatureRadiusMulPc && raw == kCreatureRadiusMulRaw) {
        if (detail::normal_creature_probe(ram, ram_size, sp))
            GDL_FPR_S(ctx, 6) *= kCreatureRadiusScale;
        return;
    }

    if (canon == kCreatureInsideCmpPc && raw == kCreatureInsideCmpRaw) {
        if (detail::normal_creature_probe(ram, ram_size, sp))
            GDL_FPR_S(ctx, 0) = 0.0f; // disable 360-degree `inside` trap; keep MissileSegmentHit side=1
        return;
    }

    if (canon == kCreatureStopBranchPc && raw == kCreatureStopBranchRaw) {
        st.creature_pending = false;
        // Taken iff s->action ($s4 = r20) != 0x76 ($v0 = r2): enters dead-stop zeroing.
        if (ctx->r20 != ctx->r2) {
            const uint32_t player = uint32_t(ctx->r18); // $s2
            const uint32_t cr = uint32_t(ctx->r17);     // $s1
            const int32_t hit_idx = detail::read_i32(ram, ram_size, sp + kFrCreatureOff);
            const float px = detail::read_f32(ram, ram_size, sp + kFrPosOff);
            const float py = detail::read_f32(ram, ram_size, sp + kFrPosOff + 4u);
            const float pz = detail::read_f32(ram, ram_size, sp + kFrPosOff + 8u);
            const float mvx = detail::read_f32(ram, ram_size, sp + kFrMoveOff);
            const float mvz = detail::read_f32(ram, ram_size, sp + kFrMoveOff + 8u);
            const float wx = detail::read_f32(ram, ram_size, sp + kFrWantOff);
            const float wz = detail::read_f32(ram, ram_size, sp + kFrWantOff + 8u);
            const Vec2 slide = compute_creature_slide(ram, ram_size, player, cr, hit_idx, px, py, pz, mvx, mvz, wx, wz);
            if (slide.x != 0.0f || slide.z != 0.0f) {
                st.creature_pending = true;
                st.sp = sp;
                st.sx = slide.x;
                st.sz = slide.z;
            }
        }
        return;
    }

    if (canon == kCreatureAfterStopPc && raw == kCreatureAfterStopRaw) {
        if (st.creature_pending) {
            st.creature_pending = false;
            if (st.sp == sp) {
                detail::write_f32(ram, ram_size, sp + kFrMoveOff, st.sx);
                detail::write_f32(ram, ram_size, sp + kFrMoveOff + 8u, st.sz);
                // Keep FR_DEST consistent with the slid step for the critter probe that follows.
                const float px = detail::read_f32(ram, ram_size, sp + kFrPosOff);
                const float py = detail::read_f32(ram, ram_size, sp + kFrPosOff + 4u);
                const float pz = detail::read_f32(ram, ram_size, sp + kFrPosOff + 8u);
                const float mvy = detail::read_f32(ram, ram_size, sp + kFrMoveOff + 4u);
                detail::write_f32(ram, ram_size, sp + kFrDestOff, px + st.sx);
                detail::write_f32(ram, ram_size, sp + kFrDestOff + 4u, py + mvy);
                detail::write_f32(ram, ram_size, sp + kFrDestOff + 8u, pz + st.sz);
            }
        }
        return;
    }

    if (canon == kCritterStopZeroPc && raw == kCritterStopZeroRaw) {
        st.critter_pending = false;
        const uint32_t crit = uint32_t(ctx->r2);    // $v0 = LU(FR_CRITTER)
        const uint32_t player = uint32_t(ctx->r18); // $s2
        if (crit != 0) {
            const float px = detail::read_f32(ram, ram_size, sp + kFrPosOff);
            const float py = detail::read_f32(ram, ram_size, sp + kFrPosOff + 4u);
            const float pz = detail::read_f32(ram, ram_size, sp + kFrPosOff + 8u);
            const float mvx = detail::read_f32(ram, ram_size, sp + kFrMoveOff);
            const float mvz = detail::read_f32(ram, ram_size, sp + kFrMoveOff + 8u);
            const float wx = detail::read_f32(ram, ram_size, sp + kFrWantOff);
            const float wz = detail::read_f32(ram, ram_size, sp + kFrWantOff + 8u);
            const Vec2 slide = compute_critter_slide(ram, ram_size, player, crit, px, py, pz, mvx, mvz, wx, wz);
            if (slide.x != 0.0f || slide.z != 0.0f) {
                st.critter_pending = true;
                st.sp = sp;
                st.sx = slide.x;
                st.sz = slide.z;
            }
        }
        return;
    }

    if (canon == kCritterAfterStopPc && raw == kCritterAfterStopRaw) {
        if (st.critter_pending) {
            st.critter_pending = false;
            if (st.sp == sp) {
                detail::write_f32(ram, ram_size, sp + kFrMoveOff, st.sx);
                detail::write_f32(ram, ram_size, sp + kFrMoveOff + 8u, st.sz);
            }
        }
        return;
    }
}

} // namespace gdl::enemy_contact
#endif
