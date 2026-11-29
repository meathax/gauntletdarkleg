/* Module "critter" (0x80092FA4 .. 0x8009C044), part 14 (wave 1, round 2): the effects of a boss move's events.
 * CritterEventFx starts one effect of an event record (the type's table at +0x44 of the header, 0x48 bytes per
 * event) and sets it up; CritterEventRun runs the event of a move: its kind picks the attack helper (player
 * choice / grab / throw / cone / generators ...) and then the effect.  See critter.h.
 *
 * Callees that the harness models for this module (ItemNode, MBNodeReparent, Killfx, the shape constructors ...)
 * are called through their guest addresses, like the other critter files do. */
#include "gdl_fp.h"
#include "game/critter.h"
#include "game/effects.h"
#include "game/collision.h"
#include "game/boss_hud.h"
#include "game/missiles.h"
#include "game/player.h"
#include "engine/mb_assets.h"
#include "math/gdl_math.h"
#include "libm/gdl_libm.h"

#define I16(a) GVAR(int16_t, a)
#define U16(a) GVAR(uint16_t, a)
#define U32(a) GVAR(uint32_t, a)
#define F32(a) GVAR(float, a)

#define G_EFFECTS_EV    0x8022D610u /* Effect[48], 0xD8 bytes each (effects.h G_EFFECTS) */
#define G_STAGE_EV      0x8021D494u /* int32: 2 = the level runs (model viewer below) */
#define G_FLAGS_EV      0x8021CCF0u /* uint32: bit 1: effect nodes are built */
#define G_FX_TIME_EV    0x8021CF4Cu /* float [I]: added to the critter's +0x284 for the effect's +0x54 */
#define G_ZERO_VEC_EV   0x80158CF4u /* float[3] 0, 0, 0 */
#define FN_KILLFX_EV    0x800954B8u /* CritterKillfx(crit, fx, pos, a3, stack: -1): modelled for this module */
#define FN_BUILD_SCALE_EV 0x80075E00u /* EffectBuildScaleNode(id) */
#define FN_ITEM_NODE_EV 0x8003D2F0u /* ItemNode(item): modelled */
#define FN_REPARENT_EV  0x800ABAF0u /* MBNodeReparent(node, parent): modelled */
#define FN_PICK_EV      0x8009B04Cu /* CritterPlayerPick(crit, event, 1): modelled */
#define FN_SHAPE_UNIFORM_EV 0x800761E8u /* ShapeNodeSetScaleUniform(shape, scale, 1) */
#define FN_SHAPE_SCALE2_EV  0x80076218u /* ShapeNodeSetScale2(shape, a, b, c, stack: float, 1) */
#define FN_SHAPE_CIRCLE_EV  0x80076374u /* ShapeCircleNew(f12, f14, a2, a3, stack: ptr, 0) */
#define FN_SHAPE_CYL_EV     0x800763B4u /* ShapeCylinderNew(f12, f14, a2, a3, stack: node, ptr, 0) */
#define FN_LOOT_EV          0x8009DD08u /* BossLootDrop(pos, velocity, spread): modelled */
#define FN_ACOSF_EV         0x80115334u /* acosf(x) */
#define EFF(i) (G_EFFECTS_EV + (uint32_t)(i) * 0xD8u)

/* 0x80095864  Start the effect of event `idx` of a critter's move event table.  `local` selects how the event
 * position (+0x20) is placed: local != 0: the vector as it is, plus `off` (which is first put into the critter's
 * space); local = 0: the vector turned by the critter matrix (+0xC; or taken as a point when `off` is 0), plus `off`.
 * Event kind +0 and flags (+2: 0x4000 only while the critter's +0x284 is 0 or the kind is 1) pick the effect flags
 * (+0x50 of the effect record), then the optional parts: floor snap (entry flag 0x10 and no sound entry), turns
 * (+0x14 about y, +0x1C about x), life (+0x2C), tint / sound user (+0x3E), spin (+0x40 / +0x42 / +0x44), speed
 * (+0x30 .. +0x34 scaled by the critter's fight scale +0xF4 clamped to 0.5 .. 1.5) with the direction (the
 * critter's heading +0x24, the player's, or up) and the motion; at the end the effect node scale (stage 2 and
 * flag 2).  Returns the effect, -1 when none was started (or none may start). */
int32_t CritterEventFx(gaddr crit, int32_t idx, int32_t local, gaddr off)
{
    GDL_SAVED_OWN(0x007F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(0x78);
    gaddr P = frame + 0x18u, Q = frame + 0x28u, R = frame + 0x38u;
    gaddr hdr = U32(U32(crit) + 0x10Cu);
    gaddr ev = U32(hdr + 0x44u) + (uint32_t)idx * 0x48u;
    gaddr sfx, rec;
    int32_t fx;
    uint32_t flags;
    int32_t k;
    float f20;

    if ((U16(ev + 2u) & 0x4000u) != 0 && 0.0f < F32(crit + 0x284u) && I16(ev) != 1) {
        gdl_guest_frame_release();
        return -1;
    }
    if (local != 0) {
        U32(P) = U32(ev + 0x20u);
        U32(P + 4u) = U32(ev + 0x24u);
        U32(P + 8u) = U32(ev + 0x28u);
        if (off != 0) {
            MatInverseTransformPoint(GPTR(const float, off), GPTR(float, off), GPTR(const float, crit + 0xCu));
            F32(P) = F32(off) + F32(P);
            F32(P + 4u) = F32(off + 4u) + F32(P + 4u);
            F32(P + 8u) = F32(off + 8u) + F32(P + 8u);
        }
    } else if (off == 0) {
        MatTransformPoint(GPTR(const float, ev + 0x20u), GPTR(float, P), GPTR(const float, crit + 0xCu));
    } else {
        MatRotateVec2(GPTR(const float, ev + 0x20u), GPTR(float, P), GPTR(const float, crit + 0xCu));
        F32(P) = F32(off) + F32(P);
        F32(P + 4u) = F32(off + 4u) + F32(P + 4u);
        F32(P + 8u) = F32(off + 8u) + F32(P + 8u);
    }
    {
        gdl_guest_regs r = { { 0 } };

        r.a[0] = crit;
        r.a[1] = (uint32_t)(int32_t)I16(ev + 0x3Cu);
        r.a[2] = P;
        r.a[3] = (uint32_t)local;
        r.stack[0] = 0xFFFFFFFFu;
        r.stack_words = 1;
        gdl_guest_call(FN_KILLFX_EV, &r);
        fx = (int32_t)r.v0;
    }
    if (fx < 0) {
        gdl_guest_frame_release();
        return fx;
    }
    sfx = U32(hdr + 0x4Cu) + (uint32_t)(int32_t)I16(ev + 0x3Cu) * 0x48u;
    flags = 0x801u;
    k = (int32_t)(int16_t)(U16(ev) - 1u);
    if ((uint32_t)k < 8u) {
        switch (k) {
        case 0:
            flags = 0x807u;
            if ((U16(ev + 2u) & 0x4000u) != 0 && 0.0f < F32(crit + 0x284u))
                F32(EFF(fx) + 0x54u) = F32(G_FX_TIME_EV) + F32(crit + 0x284u);
            break;
        case 1:
            flags |= 0x30u;
            break;
        case 2: case 4: case 5: case 7:
            flags |= 0x20u;
            break;
        default:
            break;
        }
    }
    if ((U32(ev + 4u) & 0x20000u) != 0)
        flags |= 0x20000u;
    if ((U16(ev + 2u) & 0x40u) != 0)
        flags &= 0xFFFFFFF9u;
    if ((U16(ev + 2u) & 0x1000u) != 0)
        flags &= 0xFFFFFFFEu;
    if ((U16(ev + 2u) & 0x2000u) != 0)
        flags |= 0x400u;
    rec = EFF(fx);
    U32(rec + 0x50u) |= flags;
    if ((U32(sfx) & 0x10u) != 0 && I16(ev + 0x3Eu) < 0)
        EffectSnapToFloor(fx, U32(rec) + 0x3Cu);
    if (F32(ev + 0x14u) != 0.0f)
        MatRotateY(F32(ev + 0x14u), GPTR(float, U32(EFF(fx)) + 0x3Cu));
    if (F32(ev + 0x1Cu) != 0.0f)
        MatRotateX(F32(ev + 0x1Cu), GPTR(float, U32(EFF(fx)) + 0x3Cu));
    if (!(0.0f <= F32(ev + 0x2Cu))) {
        gdl_guest_frame_release();
        return fx;
    }
    rec = EFF(fx);
    F32(rec + 0x98u) = F32(ev + 0x2Cu);
    F32(rec + 0x88u) = F32(ev + 0x18u);
    F32(rec + 0xA4u) = F32(ev + 0xCu);
    U32(rec + 0xA0u) = U32(ev + 4u);
    if (I16(ev + 0x3Eu) >= 0) {
        gaddr s = U32(hdr + 0x4Cu) + (uint32_t)(int32_t)I16(ev + 0x3Eu) * 0x48u;

        EffectSetSoundUser(fx, (int32_t)U32(s + 8u), U32(s + 0xCu), U32(s + 0xCu));
        if ((U32(s) & 0x10u) != 0)
            U32(rec + 0x50u) |= 0x200000u;
    }
    if (I16(ev + 0x40u) >= 0) {
        gaddr tab = U32(hdr + 0x4Cu);
        uint32_t a1 = U32(tab + (uint32_t)(int32_t)I16(ev + 0x40u) * 0x48u + 8u), a2 = 0;

        if (I16(ev + 0x42u) >= 0)
            a2 = U32(tab + (uint32_t)(int32_t)I16(ev + 0x42u) * 0x48u + 8u);
        f20 = F32(ev + 0x44u);
        if (f20 <= 0.0f)
            f20 = 15.0f;
        EffectSetSpin(fx, (int32_t)a1, (int32_t)a2, f20);
        if ((U16(ev + 2u) & 0x800u) != 0)
            U32(EFF(fx) + 0x50u) |= 0x8000u;
        if ((U32(ev + 4u) & 0x4000000u) != 0) {
            F32(EFF(fx) + 0x64u) = f20;
            U32(EFF(fx) + 0x50u) &= 0xFFFFFFDFu;
        }
    }
    if (0.0f < F32(ev + 0x30u)) {
        float scale = F32(crit + 0xF4u), t, d, kf;

        if (scale < 0.5f) {
            t = 0.5f;
        } else {
            t = 1.5f;
            if (!(1.5f < scale))
                t = scale;
        }
        d = F32(ev + 0x34u) - F32(ev + 0x30u);
        kf = (t - 0.5f) * 0.75f;
        f20 = F32(ev + 0x30u) + (d * kf);
        if ((U16(ev + 2u) & 4u) != 0) {
            U32(Q) = U32(crit + 0x24u);
            U32(Q + 4u) = U32(crit + 0x28u);
            U32(Q + 8u) = U32(crit + 0x2Cu);
        } else if ((U16(ev + 2u) & 1u) != 0 && I16(crit + 0x10Cu) >= 0) {
            PlayerGetDir((int32_t)I16(crit + 0x10Cu), Q);
            F32(Q) = F32(Q) - F32(U32(EFF(fx)) + 0x60u);
            F32(Q + 4u) = F32(Q + 4u) - F32(U32(EFF(fx)) + 0x64u);
            F32(Q + 8u) = F32(Q + 8u) - F32(U32(EFF(fx)) + 0x68u);
        } else {
            U32(Q) = U32(crit + 0x24u);
            F32(Q + 4u) = -0.5f;
            U32(Q + 8u) = U32(crit + 0x2Cu);
        }
        if ((U16(ev + 2u) & 8u) == 0)
            MissileAimArc(GPTR(float, Q), f20, 1.0f / f20, gdl_bits_float(U32(ev + 0x38u)), 0.0f);
        else
            VecNormalizeApprox(GPTR(float, Q));
        if (I16(ev) == 1) {
            if (F32(ev + 0x14u) != 0.0f)
                VecRotateY(GPTR(const float, Q), GPTR(float, Q), F32(ev + 0x14u));
            if ((U16(ev + 2u) & 8u) != 0 && F32(ev + 0x1Cu) != 0.0f)
                VecTilt(GPTR(const float, Q), GPTR(float, Q), F32(ev + 0x1Cu));
        }
        F32(Q) = F32(Q) * f20;
        F32(Q + 4u) = F32(Q + 4u) * f20;
        F32(Q + 8u) = F32(Q + 8u) * f20;
        if ((U32(sfx) & 8u) != 0) {
            float c1 = gdl_bits_float(0x3FC90FDBu);

            F32(R) = RandFloat(c1);
            U32(R + 4u) = 0;
            F32(R + 8u) = RandFloat(c1);
            EffectSetMotion(fx, Q, R, gdl_bits_float(U32(ev + 0x38u)), gdl_bits_float(U32(ev + 8u)));
        } else {
            EffectSetMotion(fx, Q, 0, gdl_bits_float(U32(ev + 0x38u)), gdl_bits_float(U32(ev + 8u)));
        }
    } else {
        EffectSetMotion(fx, 0, 0, gdl_bits_float(U32(ev + 0x38u)), gdl_bits_float(U32(ev + 8u)));
    }
    if ((int32_t)U32(G_STAGE_EV) >= 2 && (U32(G_FLAGS_EV) & 2u) != 0)
        gdl_call_i4(FN_BUILD_SCALE_EV, (uint32_t)fx, 0, 0, 0);
    gdl_guest_frame_release();
    return fx;
}

/* 0x80095FA4  Run the event `idx` of a critter's move (the event table at header +0x44): by its kind (+0, 0..9) the
 * attack helper runs and then, when `fx` is set, the event's effect (CritterEventFx).  0: pick the player to hit
 * (CritterPlayerPick) and the effect there; 1: the effect placed in the critter's space (+0x1D8); 4: the cone
 * attack (CritterConeAttack); 5: the effect at every boss-level generator, its node moved under the generator's;
 * 6: the same for the generator chosen by CritterGeneratorFind (its timer +0x80237A70[i] set from the effect's
 * word 0x18); 7: the grab (`phase` 1) or the throw (2); 8: the effect at the critter's aim position (+0x194);
 * 9: a loot drop with a spread from acos(+0x18).  Kinds 0, 4 and 7 (phase 1) also build the critter's shape
 * object (+0xB8) in stage 2 or update it.  Any other kind: the effect in the critter's space only. */
void CritterEventRun(gaddr crit, int32_t idx, int32_t phase, int32_t fx)
{
    GDL_SAVED_OWN(0x00FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(0x60);
    gaddr ev = U32(U32(U32(crit) + 0x10Cu) + 0x44u) + (uint32_t)idx * 0x48u;
    int32_t kind = (int32_t)(int16_t)I16(ev);
    int32_t e;

    (void)frame;
    if ((uint32_t)kind >= 10u) {
        if (fx != 0)
            CritterEventFx(crit, idx, 1, 0);
        gdl_guest_frame_release();
        return;
    }
    switch (kind) {
    case 0:
    case 7:
        if (kind == 7) {
            if (phase != 1) {
                if (phase == 2)
                    CritterGrabRelease(crit, ev);
                gdl_guest_frame_release();
                return;
            }
            CritterGrabPlayer(crit, ev);
            if (fx != 0)
                CritterEventFx(crit, idx, 0, crit + 0x1D8u);
        } else {
            gdl_call_i4(FN_PICK_EV, crit, ev, 1, 0);
            if (fx != 0)
                CritterEventFx(crit, idx, 1, 0);
        }
        if (U32(crit + 0xB8u) != 0) {
            gdl_call_i4(FN_SHAPE_UNIFORM_EV, U32(crit + 0xB8u), U32(ev + 0xCu), 1, 0);
        } else if ((int32_t)U32(G_STAGE_EV) >= 2 && (U32(G_FLAGS_EV) & 2u) != 0) {
            gdl_guest_regs r = { { 0 } };

            r.f12 = U32(ev + 0xCu);
            r.f14 = U32(ev + 0x1Cu);
            r.a[2] = U32(ev + 0x14u);
            r.a[3] = U32(crit + 0xB4u);
            r.stack[0] = ev + 0x20u;
            r.stack[1] = 0;
            r.stack_words = 2;
            gdl_guest_call(FN_SHAPE_CIRCLE_EV, &r);
            U32(crit + 0xB8u) = r.v0;
        }
        break;
    case 1:
        if (fx != 0)
            CritterEventFx(crit, idx, 0, crit + 0x1D8u);
        break;
    case 4:
        CritterConeAttack(crit, ev);
        if (fx != 0)
            CritterEventFx(crit, idx, 1, 0);
        if (U32(crit + 0xB8u) != 0) {
            gdl_guest_regs r = { { 0 } };

            r.a[0] = U32(crit + 0xB8u);
            r.a[1] = U32(ev + 8u);
            r.a[2] = U32(ev + 0xCu);
            r.a[3] = U32(ev + 0x1Cu);
            r.stack[0] = U32(ev + 0x14u);
            r.stack[1] = 1;
            r.stack_words = 2;
            gdl_guest_call(FN_SHAPE_SCALE2_EV, &r);
        } else if ((int32_t)U32(G_STAGE_EV) >= 2 && (U32(G_FLAGS_EV) & 2u) != 0) {
            gdl_guest_regs r = { { 0 } };

            r.f12 = U32(ev + 8u);
            r.f14 = U32(ev + 0xCu);
            r.a[2] = U32(ev + 0x1Cu);
            r.a[3] = U32(ev + 0x14u);
            r.stack[0] = U32(crit + 0xB4u);
            r.stack[1] = ev + 0x20u;
            r.stack[2] = 0;
            r.stack_words = 3;
            gdl_guest_call(FN_SHAPE_CYL_EV, &r);
            U32(crit + 0xB8u) = r.v0;
        }
        break;
    case 5:
        if (fx != 0 && (int32_t)U32(G_CRT_GEN_COUNT) > 0) {
            int32_t i = 0;

            do {
                e = CritterEventFx(crit, idx, 0, G_ZERO_VEC_EV);
                if (e >= 0) {
                    gaddr node = EffectNode(e);

                    gdl_call_i4(FN_REPARENT_EV, node, gdl_call_i4(FN_ITEM_NODE_EV, U32(G_CRT_GENS + (uint32_t)i * 4u), 0, 0, 0), 0, 0);
                }
                i++;
            } while (i < (int32_t)U32(G_CRT_GEN_COUNT));
        }
        break;
    case 6:
        if (fx != 0 && U32(G_CRT_GEN_COUNT) != 0) {
            int32_t g = CritterGeneratorFind((int32_t)I16(crit + 0x10Cu));

            U32(G_CRT_GEN_PICK) = (uint32_t)g;
            if (g >= 0) {
                e = CritterEventFx(crit, idx, 0, G_ZERO_VEC_EV);
                if (e >= 0) {
                    gaddr node = EffectNode(e);
                    int32_t w;

                    gdl_call_i4(FN_REPARENT_EV, node,
                                gdl_call_i4(FN_ITEM_NODE_EV, U32(G_CRT_GENS + U32(G_CRT_GEN_PICK) * 4u), 0, 0, 0), 0, 0);
                    w = CritterEffectWord18(e);
                    F32(G_CRT_GEN_TIMERS + U32(G_CRT_GEN_PICK) * 4u) = (float)(w - 1) * gdl_bits_float(0x3D088880u);
                }
            }
        }
        break;
    case 8:
        if (fx != 0)
            CritterEventFx(crit, idx, 0, crit + 0x194u);
        break;
    case 9:
        if (fx != 0) {
            gdl_guest_regs ar = { { 0 } };
            float f20;
            gaddr V = frame + 0x20u;

            ar.f12 = U32(ev + 0x18u);
            gdl_guest_call(FN_ACOSF_EV, &ar); /* guest acosf: its domain error path passes a stack word */
            f20 = gdl_bits_float(ar.f0);

            U32(V) = U32(crit + 0x1FCu);
            U32(V + 4u) = U32(crit + 0x200u);
            U32(V + 8u) = U32(crit + 0x204u);
            VecRotateY(GPTR(const float, V), GPTR(float, V), F32(ev + 0x14u));
            VecTilt(GPTR(const float, V), GPTR(float, V), F32(ev + 0x1Cu));
            F32(V) = F32(V) * F32(ev + 0x30u);
            F32(V + 4u) = F32(V + 4u) * F32(ev + 0x30u);
            F32(V + 8u) = F32(V + 8u) * F32(ev + 0x30u);
            {
                gdl_guest_regs r = { { crit + 0x1D8u, V, gdl_fbits(f20), 0 } };

                gdl_guest_call(FN_LOOT_EV, &r);
            }
        }
        break;
    default: /* 2, 3 */
        if (fx != 0)
            CritterEventFx(crit, idx, 1, 0);
        break;
    }
    gdl_guest_frame_release();
}
