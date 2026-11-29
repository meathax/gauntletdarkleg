/* Module "critter" (0x80092FA4 .. 0x8009C044), part 11: small helpers of the
 * boss attack effects (the move-event effects of critter_80095fa4 and
 * critter_CritterKillfx_54b8, still original code).  See critter.h. */
#include "gdl_fp.h"
#include "game/critter.h"
#include "game/collision.h"
#include "engine/mb_psys.h"
#include "engine/mb_tree.h"
#include "engine/mb_assets.h"
#include "game/camera.h"
#include "game/items.h"

#define I16(a) GVAR(int16_t, a)
#define U32(a) GVAR(uint32_t, a)
#define F32(a) GVAR(float, a)

#define FN_PSYS_CREATE_CRT 0x800BCBD0u /* mb_psys_800bcbd0(matrix, parent, 0, 1): psys node or 0 (modelled in the harness) */
#define FN_FX_SOUND_CRT    0x8004BE34u /* game_sound_8004be34(sound, volume, position) (modelled in the harness) */
#define G_STAGE_CRT   0x8021D494u /* int32 (game mode word of the level: 2 = model viewer) */
#define G_EFFECTS_CRT 0x8022D610u /* Effect[48] (effects.h G_EFFECTS), 0xD8 bytes each */

/* 0x80095078  The int16 at +0x18 of running effect `id` (its type), -1 for
 * no effect (id < 0). */
int32_t CritterEffectWord18(int32_t id)
{
    if (id < 0)
        return -1;
    return I16(G_EFFECTS_CRT + (uint32_t)id * 0xD8u + 0x18u);
}

/* 0x800952A4  Start the critter's flash (+0xC4) from flash definition
 * `def`: base +0x08, period +0x40 seconds at 30 frames a second
 * (truncated), rate +0x44, repeats +0x30. */
void CritterFlashStart(gaddr crit, gaddr def)
{
    FlashStateInit(GPTR(FlashState, crit + CRT_FLASH_STATE), (int32_t)U32(def + 8u), (int32_t)(F32(def + 0x40u) * 30.0f),
                   F32(def + 0x44u), I16(def + 0x30u));
}

/* 0x800950AC  Start the particle system of SFXX entry `def` for a critter (flags 0x0F000000 of the entry select
 * this kind): a psys node under `crit`'s parent node (+0xB4, else the model node +8), or, when the entry has flag
 * 0x4000 and `player` >= 0, under the node of effect `player` (effect record word 0).  Entry flag 0x02000000
 * makes a "second kind" system (parameter 3 = 1.0 and node flags 0x880), any other value (also 0x01000000) the
 * plain one.  The node gets the position +0x34..+0x3C, texture +8, a size from +0x44 (x 30), a rate from +0x40
 * and a scale +0x32 / 100.  No node: DebugPrintf (STR_CRT_NO_PSYS). */
void CritterPsysStart(gaddr crit, gaddr def, int32_t player)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    uint32_t tex = U32(def + 8u);
    float rate = F32(def + 0x40u);
    uint32_t kind = U32(def) & 0x0F000000u;
    float size = F32(def + 0x44u) * 30.0f;
    float scale = (float)(int32_t)I16(def + 0x32u) * 0.01f;
    gaddr parent, node;

    gdl_guest_frame(0x40);
    if ((U32(def) & 0x4000u) == 0 || player < 0) {
        parent = U32(crit + 0xB4u);
        if (parent == 0)
            parent = U32(crit + 8u);
    } else {
        parent = U32(G_EFFECTS_CRT + (uint32_t)player * 0xD8u);
    }
    if (kind == 0x02000000u) {
        node = gdl_call_i4(FN_PSYS_CREATE_CRT, G_MAT_IDENTITY_CRT, parent, 0, 1);
        if (node == 0) {
            gdl_call_i4(FN_DEBUG_PRINTF_CRT, STR_CRT_NO_PSYS, 0, 0, 0);
            gdl_guest_frame_release();
            return;
        }
        mb_psys_800bc36c(node, gdl_bits_float(0x3E4CCCCDu), gdl_bits_float(0x3E4CCCCDu));
        MBNodeSetFlags(node, 0x880u, 1);
        MBPsysSetPParm(node, 3, 1.0f, 1.0f, 1.0f, 0.0f);
    } else {
        node = gdl_call_i4(FN_PSYS_CREATE_CRT, G_MAT_IDENTITY_CRT, parent, 0, 1);
        mb_psys_800bc36c(node, 0.5f, 0.5f);
        if (node == 0) {
            gdl_call_i4(FN_DEBUG_PRINTF_CRT, STR_CRT_NO_PSYS, 0, 0, 0);
            gdl_guest_frame_release();
            return;
        }
    }
    U32(node + 0x60u) = U32(def + 0x34u);
    U32(node + 0x64u) = U32(def + 0x38u);
    U32(node + 0x68u) = U32(def + 0x3Cu);
    mb_psys_800bc870(node, tex);
    mb_psys_800bc52c(node, size, size, size, size);
    mb_psys_800bc1ec(node, rate, gdl_bits_float(0x3D0B4396u));
    mb_psys_800bc5ec(node, scale);
    gdl_guest_frame_release();
}

/* 0x800954B8  Play the attack effect `fx` (index into the type's SFXX table, type +0x10C -> +0x4C, 0x48 bytes
 * each) for a critter and follow its chain (entry +4 = the next effect, -1 none).  Entry flags: 0x400 hides the
 * model (not in mode 2) and flags its parent; 0x0F000000 a particle system (CritterPsysStart, `player` is its
 * effect index); 0x100 the flash (CritterFlashStart); 0x200 one effect at every hit zone that is not off (zone
 * definition +0x44 bit 0); the others one effect (CritterEffectStart) at the entry position +0x34 (flags 0x801:
 * as it is, `a3` forced 1; 0x80: plus the critter's +0x208; 0x40: the entry offset in the node (+0xB4) space or the
 * critter position, plus `pos`, `a3` 0; else plus `pos`).  Then the entry's sound (+0xC, volume 0xE0), camera shake
 * (flag 2), level event (0x20) and, for flag 0x40000, the effect is stored as the record's last effect (+0x276,
 * -1 none: else "> 1 killfx" is printed).  Returns the last effect started, -1 none. */
int32_t CritterKillfx(gaddr crit, int32_t fx, gaddr pos, int32_t a3, int32_t player)
{
    GDL_SAVED_OWN(0x00FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 (saved_width_own.py) */
    gaddr frame, def, p, m;
    uint32_t flags;
    int32_t result = -1, i, s6 = a3;

    frame = gdl_guest_frame(0x80);
    m = frame + 0x18u; /* world matrix of the node (translation at +0x24) */
    p = frame + 0x48u; /* the effect position */
    if (fx < 0) {
        gdl_guest_frame_release();
        return -1;
    }
    def = U32(U32(U32(crit) + 0x10Cu) + 0x4Cu) + (uint32_t)fx * 0x48u;
    flags = U32(def);
    if ((flags & 0x400u) != 0) {
        if (U32(G_STAGE_CRT) == 2u) {
            gdl_guest_frame_release();
            return -1;
        }
        MBNodeSetFlags(U32(crit + 0xA4u), 1, 0);
        MBNodeSetFlags(U32(U32(crit + 0xA4u) + 0x1Cu), 2, 2);
    }
    if ((flags & 0x0F000000u) != 0) {
        CritterPsysStart(crit, def, player);
    } else if ((flags & 0x100u) != 0) {
        CritterFlashStart(crit, def);
    } else if ((flags & 0x200u) != 0) {
        for (i = 0; i < (int32_t)I16(U32(crit) + 0xF4u); i++) {
            gaddr zone = U32(crit + CRT_ZONES) + (uint32_t)i * CZN_SIZE;

            if ((GVAR(uint16_t, U32(zone) + 0x44u) & 1u) == 0) {
                F32(p) = F32(zone + 0x30u) + F32(def + 0x34u);
                F32(p + 4u) = F32(zone + 0x34u) + F32(def + 0x38u);
                F32(p + 8u) = F32(zone + 0x38u) + F32(def + 0x3Cu);
                result = CritterEffectStart(crit, def, p, 0, flags);
            }
        }
    } else {
        if ((flags & 0x801u) != 0) {
            U32(p) = U32(def + 0x34u);
            U32(p + 4u) = U32(def + 0x38u);
            U32(p + 8u) = U32(def + 0x3Cu);
            s6 = 1;
        } else if ((flags & 0x80u) != 0) {
            F32(p) = F32(crit + 0x208u) + F32(def + 0x34u);
            F32(p + 4u) = F32(crit + 0x20Cu) + F32(def + 0x38u);
            F32(p + 8u) = F32(crit + 0x210u) + F32(def + 0x3Cu);
            s6 = 0;
        } else if ((flags & 0x40u) != 0) {
            if (U32(crit + 0xB4u) != 0) {
                MBNodeWorldMatrix(U32(crit + 0xB4u), GPTR(float, m), GPTR(const float, def + 0x34u));
                U32(p) = U32(m + 0x24u);
                U32(p + 4u) = U32(m + 0x28u);
                U32(p + 8u) = U32(m + 0x2Cu);
            } else {
                U32(p) = U32(crit + 0x30u);
                U32(p + 4u) = U32(crit + 0x34u);
                U32(p + 8u) = U32(crit + 0x38u);
            }
            s6 = 0;
            if (pos != 0) {
                F32(p) = F32(pos) + F32(p);
                F32(p + 4u) = F32(pos + 4u) + F32(p + 4u);
                F32(p + 8u) = F32(pos + 8u) + F32(p + 8u);
            }
        } else if (pos != 0) {
            F32(p) = F32(pos) + F32(def + 0x34u);
            F32(p + 4u) = F32(pos + 4u) + F32(def + 0x38u);
            F32(p + 8u) = F32(pos + 8u) + F32(def + 0x3Cu);
        } else {
            U32(p) = U32(def + 0x34u);
            U32(p + 4u) = U32(def + 0x38u);
            U32(p + 8u) = U32(def + 0x3Cu);
        }
        result = CritterEffectStart(crit, def, p, s6, flags);
    }
    if ((int32_t)U32(def + 0xCu) >= 0)
        gdl_call_i4(FN_FX_SOUND_CRT, U32(def + 0xCu), 0xE0, p, 0);
    if ((flags & 2u) != 0)
        CameraShakeStart(0, 0, 0x5A, gdl_bits_float(0x3DCCCCCDu), 0x64);
    if ((flags & 0x20u) != 0)
        ItemLevelEvent();
    if ((U32(def) & 0x40000u) != 0) {
        if (I16(crit + 0x276u) < 0)
            I16(crit + 0x276u) = (int16_t)result;
        else
            gdl_call_i4(FN_DEBUG_PRINTF_CRT, STR_CRT_ONE_KILLFX, 0, 0, 0);
    }
    if ((int32_t)U32(def + 4u) >= 0)
        CritterKillfx(crit, (int32_t)U32(def + 4u), pos, s6, result);
    gdl_guest_frame_release();
    return result;
}
