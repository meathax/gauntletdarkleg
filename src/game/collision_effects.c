/* Effect API, second half: setters on an effect slot and wrappers that start
 * one particular effect.  The slot allocator (EffectStart, 0x800746F0) is in
 * module "effects". */
#include "gdl_fp.h"
#include "collision.h"

#define FN_ATAN2F 0x80115448u      /* float atan2f(float y, float x) */
#define FN_MAT_ROTATE_Y 0x800C67D0u /* MatRotateY(float angle, float *matrix): not decompiled yet */

/* 0x80074C70
 * Set the sound word, both user words (to the same value) and the float at
 * +0x64 of an effect slot.  Nothing in the executable calls this routine. */
void EffectSetUser(int32_t id, int32_t sound, uint32_t user, float p64)
{
    Effect *e;

    if (id < 0)
        return;
    e = EffectSlot(id);
    e->sound = (int16_t)sound;
    e->user_b8 = user;
    e->user_bc = user;
    e->param_64 = p64;
}

/* 0x80074CB0
 * Set the five tuning values of an effect slot.  A mode whose low nibble is
 * above 4 loses bits 2 and 3. */
void EffectSetParams(int32_t id, float p98, uint32_t mode, float pa4, float size_rate, int32_t pa8)
{
    Effect *e;

    if (id < 0)
        return;
    e = EffectSlot(id);
    e->param_98 = p98;
    if ((mode & 0xF) >= 5)
        mode &= ~0xCu;
    e->mode = mode;
    e->param_a4 = pa4;
    e->size_rate = size_rate;
    e->param_a8 = (int16_t)pa8;
}

/* 0x80074D14
 * Give an effect a position (the effect node is turned to face along it:
 * heading atan2(x, z)), a velocity, a lifetime and a radius.  Null pointers
 * and negative values leave the field alone. */
void EffectSetMotion(int32_t id, gaddr pos, gaddr vel, float lifetime, float radius)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    Effect *e;

    if (id < 0)
        return;
    e = EffectSlot(id);
    if (pos != 0) {
        const float *p = GPTR(float, pos);
        float heading = gdl_call_f2(FN_ATAN2F, p[0], p[2]);
        float x = p[0];
        gaddr node = e->node;

        e->pos[0] = x;
        e->pos[1] = p[1];
        e->pos[2] = p[2];
        if (node != 0) {
            gdl_guest_regs r = { { 0, node + 0x3C } };
            r.f12 = gdl_fbits(heading);
            gdl_guest_call(FN_MAT_ROTATE_Y, &r);
        }
    }
    if (vel != 0) {
        const float *v = GPTR(float, vel);
        e->vel[0] = v[0];
        e->vel[1] = v[1];
        e->vel[2] = v[2];
    }
    if (0.0f <= lifetime)
        e->lifetime = lifetime;
    if (0.0f <= radius)
        e->radius = radius;
}

/* 0x80074EC0
 * Give an effect a spin: two 16-bit words and a rate. */
void EffectSetSpin(int32_t id, int32_t spin_a, int32_t spin_b, float rate)
{
    Effect *e;
    uint32_t flags;

    if (id < 0)
        return;
    e = EffectSlot(id);
    flags = e->flags;
    e->spin_a = (int16_t)spin_a;
    e->spin_b = (int16_t)spin_b;
    e->spin_rate = rate;
    e->flags = flags | EFFECT_SPIN;
}

/* 0x80074F08 */
void EffectSetParamB4(int32_t id, float value)
{
    if (id < 0)
        return;
    EffectSlot(id)->param_b4 = value;
}

/* 0x80074F3C
 * Attach an owner word and a lifetime to an effect. */
void EffectSetOwner(int32_t id, uint32_t owner, float lifetime)
{
    Effect *e;
    uint32_t flags;

    if (id < 0)
        return;
    e = EffectSlot(id);
    flags = e->flags;
    e->owner = owner;
    e->lifetime = lifetime;
    e->flags = flags | EFFECT_HAS_OWNER;
}

/* 0x80075FE4
 * Scale the model of an effect to `percent` per cent; the vertical scale is
 * halved for an effect whose gravity field is above -1.  The index is not
 * checked. */
void EffectSetScalePercent(int32_t id, float percent)
{
    Effect *e = EffectSlot(id);
    float scale, scale_y;

    if ((e->flags & EFFECT_HAS_SCALE_NODE) == 0)
        return;
    scale = percent * gdl_bits_float(0x3C23D70Au); /* 0.01 */
    scale_y = scale;
    if (!(e->gravity <= -1.0f))
        scale_y = scale * 0.5f;
    GPTR(MBNode, e->scale_node)->scale[0] = scale;
    GPTR(MBNode, e->scale_node)->scale[1] = scale_y;
    GPTR(MBNode, e->scale_node)->scale[2] = scale;
}

/* 0x80076560
 * Arm a flash: the phase starts one step before zero. */
void FlashStateInit(FlashState *s, int32_t base, int32_t period, float rate, int32_t repeats)
{
    s->period = (float)period;
    s->base = base;
    s->phase = -rate;
    s->rate = rate;
    s->repeats = repeats;
    s->level = 999.0f;
}
