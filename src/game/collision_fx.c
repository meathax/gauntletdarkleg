/* Effect starters: small wrappers that start one particular effect (a hit flash, a
 * burst, a plume, an aura ...) and tune its slot with the setters of
 * collision_effects.c.  Part of module "collision" (0x80074DFC .. 0x80075FE0).
 * The names describe what the routine starts; the callers are in the player,
 * missile and item code. */
#include "gdl_fp.h"
#include "collision.h"
#include "effects.h"
#include "engine/mb_tree.h"
#include "engine/mb_core.h"
#include "engine/mb_psys.h"
#include "math/gdl_math.h"
#include "libm/gdl_libm.h"
#include "math/gdl_fpx.h"

static inline float fb(uint32_t bits) { return gdl_bits_float(bits); }

/* 0x80074DFC
 * Give an effect a trail quad: `texture` selects the quad's texture, word +8 and
 * byte +2 of the quad are set from the next two arguments.  The width falls
 * back to the effect radius when it is not positive. */
void EffectAddTrail(int32_t id, int32_t texture, uint32_t word8, uint32_t byte2, float width, float trail_param)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    Effect *e;
    gaddr poly;

    if (id < 0)
        return;
    e = EffectSlot(id);
    e->flags = e->flags | EFFECT_HAS_TRAIL;
    poly = MBPolyInstanceAdd(0, 4, texture, 0);
    e->trail = poly;
    if (poly != 0) {
        GVAR(uint32_t, poly + 8) = word8;
        GVAR(uint8_t, e->trail + 2) = (uint8_t)byte2;
    }
    {
        /* the width test comes first: trail_param is stored in the delay slot of its branch */
        FX_DECL(fx);
        int positive = FX_LT(fx, 0x80074E88u, 0.0f, width);

        e->trail_param = trail_param;
        if (positive)
            e->trail_width = width;
        else
            e->trail_width = e->radius;
        FX_SYNC(fx);
    }
}

/* 0x80074F84
 * Start effect `type` at `pos`, move it with `motion_pos` (EffectSetMotion with no
 * velocity, lifetime 0 and radius 0), then set its sound and the two user words.
 * Returns the slot or -1. */
int32_t EffectStartAt(uint32_t type, gaddr pos, gaddr motion_pos, float duration, uint32_t flags, int32_t sound,
                      uint32_t user_b8, uint32_t user_bc)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    int32_t id = EffectStart(type, pos, duration, flags, 0x800);
    Effect *e;

    if (id < 0)
        return -1;
    EffectSetMotion(id, motion_pos, 0, 0.0f, 0.0f);
    e = EffectSlot(id);
    e->sound = (int16_t)sound;
    e->user_b8 = user_b8;
    e->user_bc = user_bc;
    return id;
}

/* 0x80075028
 * EffectStartAt with flags, sound and both user words zero.  Nothing in the
 * executable calls this routine. */
int32_t EffectStartAtPlain(uint32_t type, gaddr pos, gaddr motion_pos, float duration)
{
    return EffectStartAt(type, pos, motion_pos, duration, 0, 0, 0, 0);
}

/* 0x80075050
 * Start effect `type` at `pos` with build flags 0x800 and nothing else. */
int32_t EffectStartSimple(uint32_t type, gaddr pos)
{
    return EffectStart(type, pos, 0.0f, 0, 0x800);
}

/* 0x80075078
 * Start the shot effect of a player (atree set per player) at `pos`, 30 s long, moving
 * along `dir` * speed with radius 1; `damage` goes into the slot, the element mode comes
 * from a per-player table and the owner is player `owner` + 1.  Returns the slot or -1. */
int32_t EffectStartPlayerShot(int32_t player, int32_t owner, gaddr pos, gaddr dir, float speed, float damage, float lifetime)
{
    GDL_SAVED_OWN(0x000F0000u); /* raw SW/LW: s0 s1 s2 s3 (saved_width_own.py) */
    int32_t id = EffectCreate(GVAR(gaddr, G_PLAYER_SHOT_TREE + (uint32_t)player * 4u), pos, 30.0f, 0x0101000Eu, 0x880);
    gaddr tmp;
    float *v;

    if (id < 0)
        return -1;
    tmp = gdl_guest_alloca(12);
    v = GPTR(float, tmp);
    v[0] = GPTR(float, dir)[0] * speed;
    v[1] = GPTR(float, dir)[1] * speed;
    v[2] = GPTR(float, dir)[2] * speed;
    EffectSetMotion(id, tmp, 0, lifetime, 1.0f);
    EffectSetParams(id, damage, GVAR(uint32_t, T_FX_SHOT_MODE + (uint32_t)player * 4u), 0.0f, 0.0f, owner + 1);
    return id;
}

/* 0x80075178
 * Start effect 0 (flags 0x10020000, all three sound and user words -1) with a duration
 * of `life`, put `p_a4` into the slot's +0xA4 and the hit counter, and add a smoke plume
 * along a fixed axis to its node (lifetime `life`, width 0.28, rate 2).  Returns the slot or -1. */
int32_t EffectStartPlume(gaddr pos, gaddr motion_pos, float life, float p_a4, int32_t keep_owner)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    int32_t id = EffectStartAt(0, pos, motion_pos, life, 0x10020000u, -1, 0xFFFFFFFFu, 0xFFFFFFFFu);
    Effect *e;

    if (id >= 0) {
        e = EffectSlot(id);
        e->param_a4 = p_a4;
        e->keep_owner = (int16_t)keep_owner;
        mb_psys_800bd434(0, e->node, life, fb(0x3E8F5C29u) /* 0.28 */, 2.0f, V_FX_AXIS);
    }
    return id;
}

/* 0x80075248
 * Start effect `type` (flags 0x2B, user word 4) and set its tuning: size 6 and mode 0x21,
 * except type 0x13 (size 4, mode 0x11) and type 0x15 (size 8, mode 0x800, node 3 units
 * lower).  With the special counter at 10, type 0x14 also sprays three plumes in random
 * directions.  The slot is not checked. */
int32_t EffectStartBurst(gaddr pos, float damage, int32_t type)
{
    GDL_SAVED_OWN(0x001F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 (saved_width_own.py) */
    int32_t id = EffectStartAt((uint32_t)type, pos, 0, 0.0f, 0x2B, 0, 4, 0);
    float size = 6.0f;
    uint32_t mode = 0x21;

    if (type == 0x13) {
        size = 4.0f;
        mode = 0x11;
    } else if (type == 0x15) {
        size = 8.0f;
        mode = 0x800;
    }
    if (type == 0x15) {
        MBNode *node = GPTR(MBNode, EffectSlot(id)->node);

        node->matrix[10] = node->matrix[10] - 3.0f;
    }
    EffectSetParams(id, damage, mode, size, 0.0f, 0);
    if (GVAR(int32_t, G_FX_SPECIAL_COUNT) == 10 && type == 0x14) {
        int32_t n = 0;
        gaddr tmp = gdl_guest_alloca(12);
        float *v = GPTR(float, tmp);

        do {
            float life, speed, yaw, tilt;

            n++;
            life = RandFloat(0.5f) + fb(0x3F19999Au);          /* 0.6 */
            speed = RandFloat(3.0f) + 6.0f;
            yaw = RandFloat(fb(0x40C90FDBu)) + fb(0xC0490FDBu); /* range 2 pi, minus pi */
            tilt = RandFloat(fb(0x3F060A92u));                  /* pi / 6 */
            VecRotateY(GPTR(float, V_FX_UP), v, yaw);
            tilt = tilt + fb(0x3F860A92u);                      /* + pi / 3 */
            VecTilt(v, v, -tilt);
            v[0] = v[0] * speed;
            v[1] = v[1] * speed;
            v[2] = v[2] * speed;
            EffectStartPlume(pos, tmp, life, 6.0f, 0xB4);
        } while (n < 3);
    }
    return id;
}

/* 0x800754B0
 * Start the aura (effect 0x12), two companion effects (0x16 at scale 0.8, 0x34 with +0xB4 = 0.5)
 * and scale them.  `damage` goes into the first slot.  Returns the first slot or -1. */
int32_t EffectStartAura(gaddr pos, float damage)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    int32_t id = EffectStart(0x12, pos, 0.0f, 0x29, 0x880);
    int32_t id2, id3;

    if (id < 0)
        return -1;
    EffectSlot(id)->user_b8 = 4;
    EffectSetParams(id, damage, 0x21, 6.0f, 0.0f, 0);
    EffectSetScale(id, fb(0x3F19999Au), 1.0f, fb(0x3F19999Au));
    id2 = EffectStartAt(0x16, pos, 0, 0.0f, 0, 0, 0, 0);
    EffectSetScale(id2, fb(0x3F4CCCCDu), 1.0f, fb(0x3F4CCCCDu));
    id3 = EffectStartAt(0x34, pos, 0, 0.0f, 0, 0, 0, 0);
    EffectSetParamB4(id3, 0.5f);
    return id;
}

/* 0x80075600
 * Start the burst of an element (table entry mode & 15, flags 0x12A) and scale it by
 * size / 35 (at most 1).  The slot is not checked. */
int32_t EffectStartBurstSmall(gaddr pos, float damage, float size, uint32_t mode, int32_t owner)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    float scale = size * fb(0x3CEA0EA1u); /* 1 / 35 */
    int32_t id = EffectStartAt(GVAR(uint32_t, T_FX_SOUND + (mode & 0xFu) * 4u), pos, 0, 0.0f, 0x12A, 0, 0, 0);

    EffectSetParams(id, damage, mode, size, 0.0f, owner + 1);
    if (!(scale <= 1.0f))
        scale = 1.0f;
    EffectSetScale(id, scale, 1.0f, scale);
    return id;
}

/* 0x800756F8
 * Start the thrown-object effect of an element (flags 0x20010E, duration 0.668), give it
 * the fixed velocity at 0x80155150 and radius 0.5, its sound and user word, its tuning and
 * a scale of size / 35 (at most 1) in +0x9C.  The slot is not checked. */
void EffectStartThrown(gaddr pos, gaddr motion_pos, float lifetime, float damage, float size, uint32_t mode, int32_t owner,
                       uint32_t user)
{
    GDL_SAVED_OWN(0x003F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 (saved_width_own.py) */
    float scale = size * fb(0x3CEA0EA1u); /* 1 / 35 */
    uint32_t off = (mode & 0xFu) * 4u;
    int32_t id;

    if (!(scale <= 1.0f))
        scale = 1.0f;
    id = EffectStart(GVAR(uint32_t, T_FX_THROWN + off), pos, fb(0x3F2AC083u), 0x0020010Eu, 0x800);
    EffectSetMotion(id, motion_pos, V_FX_THROWN_VEL, lifetime, 0.5f);
    EffectSetSoundUser(id, (int32_t)GVAR(uint32_t, T_FX_SOUND + off), user, user);
    EffectSetParams(id, damage, mode, size, 0.0f, owner + 1);
    EffectSlot(id)->param_9c = scale;
}

/* 0x80075860 */
int32_t EffectStartType18(gaddr pos)
{
    return EffectStart(0x18, pos, 0.0f, 0, 0x880);
}

/* 0x80075890
 * Start the ring effect of an element (flags 0x13A, duration 3, table entry mode & 15), with
 * radius `size`, scale size / 12 (at most 1) and node flags 0x90800 set on all its nodes.
 * The slot is not checked. */
int32_t EffectStartRing(gaddr pos, float damage, float size, uint32_t mode, int32_t owner)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    float scale = size * fb(0x3DAAAAABu); /* 1 / 12 */
    int32_t id = EffectStartAt(GVAR(uint32_t, T_FX_RING + (mode & 0xFu) * 4u), pos, 0, 3.0f, 0x13A, 0, 0, 0);

    EffectSetMotion(id, 0, 0, 0.0f, size);
    EffectSetParams(id, damage, mode, size, 0.0f, owner + 1);
    if (!(scale <= 1.0f))
        scale = 1.0f;
    EffectSetScale(id, scale, 1.0f, scale);
    MBNodeSetFlags(EffectSlot(id)->node, 0x90800u, 1);
    return id;
}

/* 0x800759D4
 * Start definition table[index] (no bounds check) with build flags 0x880800. */
int32_t EffectStartTable(gaddr pos, int32_t index)
{
    return EffectStart(GVAR(uint32_t, T_FX_TABLE + (uint32_t)index * 4u), pos, 0.0f, 0, 0x880800u);
}

/* 0x80075A18
 * Start two effects at `pos`: first the definition at 0x8012E200, coloured with
 * colour `colour` and full brightness, then definition table[first] at full
 * brightness (build flags 0x400880).  Returns the second slot (or -1). */
int32_t EffectStartPair(gaddr pos, int32_t first, int32_t colour)
{
    GDL_SAVED_OWN(0x003F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 (saved_width_own.py) */
    int32_t id = EffectStart(GVAR(uint32_t, T_FX_PAIR + 0x10), pos, 0.0f, 0, 0x80980);

    if (id >= 0) {
        MBNodeSetColour(EffectSlot(id)->node, GVAR(uint32_t, T_FX_COLOURS + (uint32_t)colour * 4u), 1);
        MBNodeSetBrightness(EffectSlot(id)->node, 0x1FF, 1);
    }
    id = EffectStart(GVAR(uint32_t, T_FX_PAIR + (uint32_t)first * 4u), pos, 0.0f, 0, 0x400880);
    if (id >= 0)
        MBNodeSetBrightness(EffectSlot(id)->node, 0x1FF, 1);
    return id;
}

/* 0x80075B58
 * Start effect 0x33 (duration `duration`, no flags), colour it with the player's colour, make it translucent (0x40) and attach
 * it to the player's node.  Returns the slot or -1. */
int32_t EffectStartPlayerAura(int32_t player, float duration)
{
    GDL_SAVED_OWN(0x000F0000u); /* raw SW/LW: s0 s1 s2 s3 (saved_width_own.py) */
    int32_t id = EffectStart(0x33, 0, duration, 0, 0x80980);

    if (id >= 0) {
        Effect *e = EffectSlot(id);

        MBNodeSetColour(e->node, GVAR(uint32_t, T_FX_COLOURS + (uint32_t)player * 4u), 1);
        MBNodeSetTransparency(e->node, 0x40, 1);
        EffectSetParent(id, GVAR(gaddr, G_PLAYER_NODE_BASE + (uint32_t)player * 0x964u));
    }
    return id;
}

/* 0x80075C40
 * Start definition index + 0x34 (index 1..3) when it has an atree set, else -1. */
int32_t EffectStartDefined(gaddr pos, int32_t index)
{
    if ((uint32_t)(index - 1) < 3u && EffectDefAt(index + 0x34)->tree != 0)
        return EffectStart((uint32_t)(index + 0x34), pos, 0.0f, 0, 0x800);
    return -1;
}

/* 0x80075CAC
 * Start definition index + 0x3A when it has an atree set (no range check), else -1. */
int32_t EffectStartDefinedHigh(gaddr pos, int32_t index)
{
    if (EffectDefAt(index + 0x3A)->tree == 0)
        return -1;
    return EffectStart((uint32_t)(index + 0x3A), pos, 0.0f, 0, 0x800);
}

/* 0x80075D0C
 * Start effect 0x3C at object `obj` + 0x24 (when definition 0x3C has an atree set), moving
 * at 20 times the vector at obj + 0x18 with radius 3, tuned for 50 damage with mode
 * 0x100020, spinning (0x3D, -1, 3.0).  Returns the slot, or -1 when nothing was started. */
int32_t EffectStartSpell(gaddr obj)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    int32_t id = -1;

    if (EffectDefAt(0x3C)->tree != 0) {
        gaddr tmp;
        float *v;
        const float *d = GPTR(const float, obj + 0x18);

        id = EffectStart(0x3C, obj + 0x24, 0.0f, 0x8C01, 0x20800);
        tmp = gdl_guest_alloca(12);
        v = GPTR(float, tmp);
        v[0] = d[0] * 20.0f;
        v[1] = d[1] * 20.0f;
        v[2] = d[2] * 20.0f;
        EffectSetMotion(id, tmp, 0, 0.0f, 3.0f);
        EffectSetParams(id, 50.0f, 0x100020, 0.0f, 0.0f, 0);
        EffectSetSpin(id, 0x3D, -1, 3.0f);
    }
    return id;
}

/* 0x80075E00
 * Build the scale node of an effect (EffectSetScalePercent scales it).  An effect without
 * the scale flag gets one COLCIR node at radius * 0.01.  With the flag and a facing cone
 * (gravity field above -1) it gets a group node at radius * 0.01 (y halved) holding
 * COLARC arcs, one pair per 15 degrees of the cone's half angle, fanned out in steps of
 * 0.2618 rad; otherwise a COLCIR node of scale 0.0001. */
void EffectBuildScaleNode(int32_t id)
{
    GDL_SAVED_OWN(0x000F0000u); /* raw SW/LW: s0 s1 s2 s3 (saved_width_own.py) */
    Effect *e = EffectSlot(id);
    float s;

    if ((e->flags & EFFECT_HAS_SCALE_NODE) == 0) {
        s = e->radius * fb(0x3C23D70Au); /* 0.01 */
    } else {
        if (-1.0f < e->gravity) {
            int32_t n = RoundToInt(gdl_acosf(e->gravity) * 180.0f * fb(0x3EA2F983u) /* 1 / pi */ / 15.0f) << 1;
            float angle = fb(0x3E060A92u);
            gaddr node;
            MBNode *m;

            s = e->radius * fb(0x3C23D70Au);
            node = MBNewObjectNodeByName(0, 0, e->node, 0x401808u);
            e->scale_node = node;
            m = GPTR(MBNode, e->scale_node);
            m->scale[0] = s;
            m = GPTR(MBNode, e->scale_node);
            m->scale[1] = s * 0.5f;
            m = GPTR(MBNode, e->scale_node);
            m->scale[2] = s;
            if (n == 0)
                return;
            do {
                n -= 2;
                MatRotateY(angle, GPTR(MBNode, MBNewObjectNodeByName(0x8012E3D0u, 0, e->scale_node, 0x401808u))->matrix);
                MatRotateY(-angle, GPTR(MBNode, MBNewObjectNodeByName(0x8012E3D0u, 0, e->scale_node, 0x401808u))->matrix);
                angle = angle + fb(0x3E860A92u);
            } while (n != 0);
            return;
        }
        s = fb(0x38D1B717u); /* 0.0001 */
    }
    {
        gaddr node = MBNewObjectNodeByName(0x8012E3D8u, 0, e->node, 0x401808u);
        MBNode *m = GPTR(MBNode, node);

        m->scale[0] = s;
        m->scale[1] = s;
        m->scale[2] = s;
        e->scale_node = node;
    }
}
