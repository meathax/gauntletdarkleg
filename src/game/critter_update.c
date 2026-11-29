/* Module "critter" (0x80092FA4 .. 0x8009C044), part 2: the per-frame update
 * of one critter and its parts (matrices, hit zones, flashes, death, floor).
 * See critter.h. */
#include "gdl_fp.h"
#include "game/critter.h"
#include "game/collision.h"
#include "game/boss_hud.h"
#include "game/rt_movie.h"
#include "game/player.h"
#include "game/anim.h"
#include "engine/mb_assets.h"
#include "engine/mb_tree.h"
#include "math/gdl_math.h"

static inline float fbits(uint32_t u) { return gdl_bits_float(u); }
#define F_XP_SHARE fbits(0x3E4CCCCDu) /* 0.2 */
#define F_SHADOW_DY fbits(0x3DCCCCCDu) /* 0.1 */

#define I16(a) GVAR(int16_t, a)
#define U16(a) GVAR(uint16_t, a)
#define I32(a) GVAR(int32_t, a)
#define U32(a) GVAR(uint32_t, a)
#define F32(a) GVAR(float, a)

static inline gaddr crit_type(gaddr c) { return U32(c + CRT_TYPE); }
static inline gaddr zone_at(gaddr c, int32_t i) { return U32(c + CRT_ZONES) + (uint32_t)i * CZN_SIZE; }

/* base point (y + type +0xA8) and hit centre (y + type +0xAC) from the position */
static void crit_points(gaddr c)
{
    gaddr type = crit_type(c);
    float y;

    U32(c + CRT_BASE) = U32(c + CRT_POS);
    y = F32(c + CRT_POS + 4u) + F32(type + CTY_BASE_DY);
    U32(c + CRT_CENTRE) = U32(c + CRT_POS);
    U32(c + CRT_BASE + 8u) = U32(c + CRT_POS + 8u);
    F32(c + CRT_BASE + 4u) = y;
    y = F32(c + CRT_POS + 4u) + F32(type + CTY_CENTRE_DY);
    U32(c + CRT_CENTRE + 8u) = U32(c + CRT_POS + 8u);
    F32(c + CRT_CENTRE + 4u) = y;
}

/* 0x800941E4  Matrices of the hit zones: the world matrix of the zone's node
 * with the zone offset, or the critter matrix for a zone without a node. */
void CritterZonesFollow(gaddr crit)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    for (int32_t i = 0; i < I16(crit_type(crit) + CTY_ZONE_COUNT); i++) {
        gaddr z = zone_at(crit, i);
        gaddr node = U32(z + CZN_ACTIVE);

        if (node != 0)
            MBNodeWorldMatrix(node, GPTR(float, z + CZN_MATRIX), GPTR(const float, U32(z + CZN_DEF) + CZD_OFFSET));
        else
            MatCopy3x4(GPTR(const float, crit + CRT_MATRIX), GPTR(float, z + CZN_MATRIX));
    }
}

/* 0x800943F0  Flash and tint effects of one record per frame: the flash
 * state (FlashEffectStep, with flag 0x10 set on +0xC0's node during the step
 * and its flags put back after), white flashes of the hit zones and of the
 * model (frames left; the frame after the last one restores the texture
 * and brightness and marks the counter idle with -1), the tint (video
 * fields left; it blinks with bit 3 below 180 fields) and the brightness
 * fade (16 per frame down to 0). */
void CritterFlashUpdate(gaddr crit)
{
    GDL_SAVED_OWN(0x007F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 (saved_width_own.py) */
    gaddr guard;
    uint32_t saved = 0;
    int16_t v;

    FlashEffectStep(GPTR(FlashState, crit + CRT_FLASH_STATE), U32(crit + CRT_MODEL), U32(crit + CRT_FLASH_NODE));
    guard = U32(crit + CRT_FLASH_NODE);
    if (guard != 0) {
        saved = U32(guard + 4u);
        U32(guard + 4u) = saved | 0x10u;
    }
    for (int32_t i = 0; i < I16(crit_type(crit) + CTY_ZONE_COUNT); i++) {
        gaddr z = zone_at(crit, i);
        int32_t n = I32(z + CZN_FLASH);

        if (n > 0) {
            MBNodeSetTexOverride(U32(z + CZN_MESH), -4, U32(G_EFFECT_TEX_WHITE_CRT), 1);
            MBNodeSetBrightness(U32(z + CZN_MESH), 0xFF, 1);
            I32(z + CZN_FLASH) = I32(z + CZN_FLASH) - 1;
        } else if (n == 0) {
            MBNodeSetTexOverride(U32(z + CZN_MESH), -1, 0, 1);
            MBNodeSetBrightness(U32(z + CZN_MESH), 0, 1);
            I32(z + CZN_FLASH) = -1;
        }
    }
    v = I16(crit + CRT_WHITE);
    if (v > 0) {
        MBNodeSetTexOverride(U32(crit + CRT_MODEL), -4, U32(G_EFFECT_TEX_WHITE_CRT), 1);
        MBNodeSetBrightness(U32(crit + CRT_MODEL), 0xFF, 1);
        U16(crit + CRT_WHITE) = (uint16_t)(U16(crit + CRT_WHITE) - 1u);
    } else if (v == 0) {
        MBNodeSetTexOverride(U32(crit + CRT_MODEL), -1, 0, 1);
        MBNodeSetBrightness(U32(crit + CRT_MODEL), 0, 1);
        I16(crit + CRT_WHITE) = -1;
    }
    if (I16(crit + CRT_TINT) > 0) {
        uint32_t left = (uint32_t)U16(crit + CRT_TINT) - (uint32_t)U16(G_FIELDS_CRT);
        int16_t l16 = (int16_t)left;

        U16(crit + CRT_TINT) = (uint16_t)left;
        if (l16 <= 0) {
            MBNodeSetTexOverride(U32(crit + CRT_MODEL), -1, 0, 1);
            I16(crit + CRT_TINT) = 0;
        } else if (l16 < 180 && (left & 8u) != 0) {
            MBNodeSetTexOverride(U32(crit + CRT_MODEL), -1, 0, 1);
        } else {
            MBNodeSetTexOverride(U32(crit + CRT_MODEL), -4, U32(crit + CRT_TINT_TEX), 1);
        }
    }
    v = I16(crit + CRT_FADE);
    if (v > 0) {
        uint16_t f = (uint16_t)(U16(crit + CRT_FADE) - 0x10u);

        U16(crit + CRT_FADE) = f;
        if ((int16_t)f < 0) {
            I16(crit + CRT_FADE) = 0;
            v = 0;
        }
        MBNodeSetBrightness(U32(crit + CRT_MODEL), v, 1);
    }
    guard = U32(crit + CRT_FLASH_NODE);
    if (guard != 0)
        U32(guard + 4u) = saved;
}

/* 0x8009AF8C  Experience `xp` (truncated) to player `player`, or to every
 * player when `player` < 0; only players in play (state 1) get it. */
void CritterXpReward(int32_t player, float xp)
{
    GDL_SAVED_OWN(0x001F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 (saved_width_own.py) */
    int32_t end;
    gaddr p;

    if (player < 0) {
        player = 0;
        end = 4;
    } else {
        end = player + 1;
    }
    p = G_PLAYERS_CRT + (uint32_t)player * PLAYER_SIZE_CRT;
    if (player < end) {
        int32_t amount = (int32_t)xp; /* trunc.w.s */

        for (; player < end; player++, p += PLAYER_SIZE_CRT) {
            if (I32(p + 0xC8u) == 1)
                PlayerXpGain(player, amount, 0);
        }
    }
}

/* 0x80097E7C  A critter dies (once: its state becomes 1): every player in
 * play gets a fifth of the type's experience; for a main record every part
 * gets health 1 back (so the parts' own deaths do not count again) and the
 * boss camera is held (BossCamHoldSet). */
void CritterDie(gaddr crit)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    if (U32(crit + CRT_STATE) == 1u)
        return;
    U32(crit + CRT_STATE) = 1u;
    CritterXpReward(-1, F32(crit_type(crit) + CTY_XP) * F_XP_SHARE);
    if (U32(crit + CRT_PARENT) != 0)
        return;
    for (gaddr p = U32(crit + CRT_PART_NEXT); p != 0; p = U32(p + CRT_PART_NEXT))
        F32(p + CRT_HEALTH) = 1.0f;
    if (U32(crit + CRT_PARENT) == 0)
        BossCamHoldSet();
}

/* 0x800989B8  Per-frame update of one main critter record and its parts
 * (parts themselves return 0 at once): count the living parts, take the
 * node's world matrix and points, the zones, the hit record and the health
 * meter of the main record and of every part (which follows the main
 * matrix); a state-3 critter dies when two of its parts in a row from the
 * first are dead (its health is set to -1) or its health is gone; then the
 * behaviour (kind 4: CritterUpdate, which may end the critter: result 0;
 * other kinds below 7: CritterAnimate), the model's hide flag
 * from the move, the flashes, the texture animations of the critter file
 * (once a frame per file), the floor (the critter stands on it; a kind-4
 * critter of state 0 with flag 0x80 landing on a surface marked 0x10
 * starts the boss fight once; the shadow is laid on the floor), and the
 * node matrix.  Returns 1. */
int32_t CritterUpdateOne(gaddr crit)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    gaddr type, file, p;
    uint8_t alive = 0;

    if (U32(crit + CRT_PARENT) != 0)
        return 0;
    gdl_guest_frame(0x30);
    for (p = U32(crit + CRT_PART_NEXT); p != 0; p = U32(p + CRT_PART_NEXT)) {
        if (0.0f < F32(p + CRT_HEALTH))
            alive++;
    }
    GVAR(uint8_t, crit + CRT_PARTS_ALIVE) = alive;
    MBNodeWorldMatrix(U32(crit + CRT_NODE), GPTR(float, crit + CRT_MATRIX), 0);
    crit_points(crit);
    CritterZonesFollow(crit);
    CritterHitRecordExpire(crit);
    if (I16(crit + CRT_METER) >= 0)
        HealthMeterUpdate(I16(crit + CRT_METER), F32(crit + CRT_HEALTH));
    for (p = U32(crit + CRT_PART_NEXT); p != 0; p = U32(p + CRT_PART_NEXT)) {
        CritterPartFollow(crit, p);
        CritterZonesFollow(p);
        CritterHitRecordExpire(p);
        if (I16(p + CRT_METER) >= 0)
            HealthMeterUpdate(I16(p + CRT_METER), F32(p + CRT_HEALTH));
    }
    if (U32(crit + CRT_STATE) == 3u) {
        int32_t run = 1;

        for (p = U32(crit + CRT_PART_NEXT); p != 0; p = U32(p + CRT_PART_NEXT)) {
            if (run <= 0)
                run = 0;
            else if (F32(p + CRT_HEALTH) <= 0.0f)
                run++;
            else
                run = 0;
        }
        if (run >= 2)
            F32(crit + CRT_HEALTH) = -1.0f;
        if (F32(crit + CRT_HEALTH) <= 0.0f)
            CritterDie(crit);
    }
    {
        int16_t kind = I16(U32(crit_type(crit) + CTY_FILE) + 0x18u);

        if ((uint32_t)(int32_t)kind < 7u) {
            if (kind == 4) {
                if (CritterUpdate(crit) == 0) {
                    gdl_guest_frame_release();
                    return 0;
                }
            } else {
                CritterAnimate(crit);
            }
        }
    }
    {
        gaddr move = U32(crit_type(crit) + CTY_MOVES) + ((uint32_t)(int32_t)I16(crit + CRT_MOVE) << 7);
        gaddr model = U32(crit + CRT_MODEL);

        if (U16(move + 4u) & 8u) {
            if ((U32(model + 4u) & 0x40u) == 0)
                MBNodeSetFlags(model, 0x40u, 1);
        } else {
            if ((U32(model + 4u) & 0x40u) != 0)
                MBNodeClearFlags(model, 0x40u, 1);
        }
    }
    CritterFlashUpdate(crit);
    for (p = U32(crit + CRT_PART_NEXT); p != 0; p = U32(p + CRT_PART_NEXT))
        CritterFlashUpdate(p);
    file = U32(crit_type(crit) + CTY_FILE);
    if (I16(file + 0x1Eu) != I16(G_CRITTER_FRAME)) {
        gaddr anim = U32(file + 0x20u);

        if (anim != 0)
            AnimFileTexAnimsTick(anim);
        U16(U32(crit_type(crit) + CTY_FILE) + 0x1Eu) = U16(G_CRITTER_FRAME);
    }
    if (CollProbeVertical(crit + CRT_POS, 0, 5.0f, 4.0f, -1000.0f, 0, 2) != 0) {
        type = crit_type(crit);
        F32(crit + CRT_POS + 4u) = F32(G_COLL_PROBE_CRT + 0x28u) + F32(type + CTY_FLOOR_DY);
        if (I16(U32(type + CTY_FILE) + 0x18u) == 4 && U32(crit + CRT_STATE) == 0 && F32(G_CRT_FIGHT_DELAY) == 0.0f &&
            (U32(type + CTY_FLAGS) & 0x80u) != 0) {
            gaddr surf = U32(G_COLL_PROBE_CRT + 0x34u);
            int32_t mark = 0;

            if (surf != 0) {
                gaddr other = U32(surf + 0x18u);

                mark = GVAR(int8_t, surf + 0x16u);
                if (other != 0)
                    mark |= GVAR(int8_t, other + 0x16u);
            }
            if (mark & 0x10) {
                F32(G_CRT_FIGHT_DELAY) = F32(G_GAME_TIME_CRT) + 2.0f;
                BossFightStart(crit, 0);
            }
        }
        if (U32(crit + CRT_SHADOW) != 0) {
            MatCopy3x3(GPTR(const float, G_COLL_PROBE_CRT), GPTR(float, U32(crit + CRT_SHADOW) + 0x3Cu));
            U32(U32(crit + CRT_SHADOW) + 0x60u) = U32(crit + CRT_POS);
            U32(U32(crit + CRT_SHADOW) + 0x64u) = U32(crit + CRT_POS + 4u);
            U32(U32(crit + CRT_SHADOW) + 0x68u) = U32(crit + CRT_POS + 8u);
            F32(U32(crit + CRT_SHADOW) + 0x64u) = F32(G_COLL_PROBE_CRT + 0x28u) + F_SHADOW_DY;
        }
    }
    MatCopy3x4(GPTR(const float, crit + CRT_MATRIX), GPTR(float, U32(crit + CRT_NODE) + 0x3Cu));
    {
        gaddr node = U32(crit + CRT_NODE);

        MBMatrixToNodeSpace(GPTR(float, node + 0x3Cu), U32(node + 0x18u));
    }
    crit_points(crit);
    gdl_guest_frame_release();
    return 1;
}
