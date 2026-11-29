/* Module game_debug (0x80079F44 .. 0x80080B70), part 2: the world lighting tweak screen, the timed lighting effects
 * (WorldTimedEffectsUpdate runs every frame) and the lights reset. */
#include <math.h>
#include "gdl_fp.h"
#include "debug_a.h"

#define G_WD_SWITCHES_RAW  0x8021CCF4u /* u32: raw switch word of the debug buttons (0x800 steps the tweak page) */
#define G_WD_GAME_FLAGS    0x8021CCF0u /* u32: 1 = lighting held, 2 = debug text */
#define G_WD_TWEAK_PAGE    0x8015515Cu /* int: tweak page 0 or 1 */
#define G_WD_BOSS_CAM      0x80157168u /* u32: non-zero = boss camera in charge */
#define G_WD_EDGE_KIND     0x8021CEFCu /* int: kind of the last camera edge event */
#define G_WD_LISTENER      0x8021CF04u /* int: index of the camera the sound listener uses */
#define G_WD_CAMERA_0      0x8022C290u /* GameCamera[4], 0x140 bytes each */
#define G_WD_LOWRES        0x8021CC7Cu /* int: low resolution mode */
#define G_WD_TWEAK_LIGHT   0x8021CFD8u /* float[] of tweak values: see the accessors below (0x8021CFD8 .. 0x8021D020) */

/* tweak values (float unless stated) */
#define W_LOD_STEP     0x8021CFDCu /* +4: LOD bias target */
#define W_LOD_BIAS     0x8021CFE4u /* +C: LOD bias applied */
#define W_LOD_LAST     0x8021CFECu /* +14: last target */
#define W_PRELIT_OFF_A 0x8021CFE0u
#define W_PRELIT_OFF_B 0x8021CFE8u
#define W_PRELIT_SCL_B 0x8021CFF0u
#define W_FLAT_B       0x8021CFF4u
#define W_LIT_SCL_A    0x8021CFFCu
#define W_COLOR1_A     0x8021D000u
#define W_COLOR1_B     0x8021D004u
#define W_FLAT_A       0x8021D00Cu
#define W_LIT_OFF_B    0x8021D010u
#define W_LIT_SCL_B    0x8021D014u
#define W_PRELIT_SCL_A 0x8021D018u
#define W_LIT_OFF_A    0x8021D01Cu
#define W_INTENSITY    0x8021D020u /* inten */

#define FN_SET_LIT_SCALE     0x800A6078u /* MBSetShadeLitScale(float) */
#define FN_SET_LIT_OFFSET    0x800A6090u /* MBSetShadeLitOffset(float) */
#define FN_SET_PRELIT_SCALE  0x800A60A8u /* MBSetShadePrelitScale(float) */
#define FN_SET_PRELIT_OFFSET 0x800A60C0u /* MBSetShadePrelitOffset(float) */
#define FN_SET_FLAT_A        0x800A60D8u /* MBSetShadeFlatA(float) */
#define FN_SET_TYPE7_COLOR1  0x800A6118u /* MBSetType7Color1(float) */
#define FN_SET_LOD_BIAS      0x800A10D0u /* MBSetLodBias(float) */
#define FN_LIGHTS_INIT       0x800A5E10u /* MBLightsInit() */
#define FN_TWEAK_FLOAT       0x80079EA0u /* DebugTweakFloat(minus_mask, plus_mask, &value, step, 0, flag) */
#define FN_SINF              0x80116C4Cu /* sinf */
#define FN_SQRTF             0x801170E4u /* sqrtf (called when the instruction result is NaN) */
#define FN_LIGHT_TEXT_PSHADE 0x8012E454u
#define FN_LIGHT_TEXT_AMBIENT 0x8012E40Cu

static void call_f(gaddr fn, float x) { gdl_call_f1(fn, x); }

/* bridged DebugTweakFloat(minus_mask, plus_mask, value address, step, 0, flag) */
static void tweak(uint32_t minus, uint32_t plus, gaddr value, float step, uint32_t flag)
{
    gdl_guest_regs r = { { 0 } };

    r.a[0] = minus;
    r.a[1] = plus;
    r.a[2] = value;
    r.a[3] = gdl_fbits(step);
    r.stack[0] = 0;
    r.stack[1] = flag;
    r.stack_words = 2;
    gdl_guest_call(FN_TWEAK_FLOAT, &r);
}

static void text_line(uint32_t fmt, uint32_t a3, const uint32_t *words, unsigned n)
{
    gdl_guest_regs r = { { 0 } };
    unsigned i;

    r.a[0] = 1;
    r.a[1] = 30;
    r.a[2] = fmt;
    r.a[3] = a3;
    for (i = 0; i < n; i++)
        r.stack[i] = words[i];
    r.stack_words = n;
    gdl_guest_call(FN_DBG_TEXT_LINE, &r);
}

/* 0x80079F44
 * The lighting tweak screen: the switch bit 0x800 steps the page (0, 1, 0, ...).  Page 0 tweaks the lit shading
 * (offset and scale) and the LOD bias, page 1 the prelit shading and the intensity, each through DebugTweakFloat
 * with its button masks; with the debug text flag the current values are printed on line 30. */
void game_debug_PshadeNshadeInten_9f44(void)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    uint32_t words[5];
    float f0, f1, f2, f3, f4;

    if (DBG_U32(G_WD_SWITCHES_RAW) & 0x800u) {
        int32_t page = DBG_I32(G_WD_TWEAK_PAGE) + 1;

        DBG_I32(G_WD_TWEAK_PAGE) = page;
        if (!(page < 2))
            DBG_I32(G_WD_TWEAK_PAGE) = 0;
    }
    if (DBG_I32(G_WD_TWEAK_PAGE) != 1) {
        float step = gdl_bits_float(0x3CA3D70Au);

        tweak(0x10000u, 0x20000u, W_LIT_OFF_B, step, 0);
        tweak(0x800000u, 0x1000000u, W_LIT_SCL_B, step, 0);
        tweak(0x80000000u, 0x400000u, W_LOD_STEP, gdl_bits_float(0x3E800000u), 1);
        if (DBG_F32(W_LOD_STEP) < gdl_bits_float(0xC1200000u))
            DBG_F32(W_LOD_STEP) = gdl_bits_float(0x41200000u);
        if (DBG_U32(G_WD_GAME_FLAGS) & 2u) {
            f2 = DBG_F32(W_LIT_OFF_A);
            f0 = DBG_F32(W_LIT_OFF_B);
            f1 = DBG_F32(W_LIT_SCL_A);
            f2 = f2 + f0;
            f4 = DBG_F32(W_LIT_SCL_B);
            f3 = DBG_F32(W_LOD_STEP);
            f1 = f1 + f4;
            words[0] = gdl_fbits(f2);
            words[1] = gdl_fbits(f4);
            words[2] = gdl_fbits(f1);
            words[3] = gdl_fbits(f3);
            words[4] = gdl_fbits(DBG_F32(W_LOD_LAST) - f3);
            text_line(FN_LIGHT_TEXT_AMBIENT, gdl_fbits(f0), words, 5);
        }
    } else {
        float step = gdl_bits_float(0x3CA3D70Au);

        tweak(0x10000u, 0x20000u, W_PRELIT_OFF_B, step, 0);
        tweak(0x800000u, 0x1000000u, W_FLAT_B, step, 0);
        tweak(0x80000000u, 0x400000u, W_INTENSITY, step, 0);
        if (DBG_U32(G_WD_GAME_FLAGS) & 2u) {
            f1 = DBG_F32(W_PRELIT_OFF_A);
            f0 = DBG_F32(W_PRELIT_OFF_B);
            f2 = DBG_F32(W_FLAT_B);
            f1 = f1 + f0;
            f0 = DBG_F32(W_FLAT_A);
            f3 = DBG_F32(W_INTENSITY);
            f0 = f0 + f2;
            words[0] = gdl_fbits(f1);
            words[1] = gdl_fbits(f2);
            words[2] = gdl_fbits(f0);
            words[3] = gdl_fbits(f3);
            text_line(FN_LIGHT_TEXT_PSHADE, gdl_fbits(DBG_F32(W_PRELIT_OFF_B)), words, 4);
        }
    }
}

/* sqrt.s, then the library routine when the result is not a number */
static float sqrt_or_lib(float x)
{
    float r = sqrtf(x);

    if (r != r)
        r = gdl_call_f1(FN_SQRTF, x);
    return r;
}

/* 0x8007A1C8
 * Per-frame lighting: (reset == 0 and debug flag 2) run the tweak screen; with game flag 1 held (and the game state
 * not 0x8009) the shading scales are fixed (lit and prelit scale 0, flat A and type-7 colour 0.2); otherwise the timed
 * effect value decays (x0.6 per step once its hold time has passed, to 0 below 0.05), the applied value follows it
 * (at most +0.05, at least -0.25 per call) and the six shading parameters are set to (tweak A + tweak B) * (inten +
 * applied value * inten).  Then, unless the boss camera is in charge, the LOD bias follows the distance the listener's
 * camera has moved: the offset (camera position minus target, moved by the sines of the camera angles) limited to
 * 1.5, easing the bias by at most 0.1 per call; the screen-edge event kind forces 0. */
void WorldTimedEffectsUpdate(int32_t reset)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    float f1, f2, step, scale;

    if (reset == 0 && (DBG_U32(G_WD_GAME_FLAGS) & 2u))
        game_debug_PshadeNshadeInten_9f44();
    if (DBG_U32(0x8021CC00u) != 0x8009u && (DBG_U32(G_WD_GAME_FLAGS) & 1u)) {
        float zero = 0.0f, tenth;

        call_f(FN_SET_LIT_SCALE, zero);
        call_f(FN_SET_PRELIT_SCALE, zero);
        tenth = gdl_bits_float(0x3E4CCCCDu);
        call_f(FN_SET_FLAT_A, tenth);
        call_f(FN_SET_TYPE7_COLOR1, tenth);
    } else {
        float hold_value = DBG_F32(0x8020134Cu);

        if (hold_value != 0.0f) {
            if (DBG_F32(0x80201348u) < DBG_F32(0x8021CF58u)) {
                float d = hold_value * gdl_bits_float(0x3F19999Au);

                DBG_F32(0x8020134Cu) = d;
                if (fabsf(d) < gdl_bits_float(0x3D4CCCCDu))
                    DBG_F32(0x8020134Cu) = 0.0f;
            }
        }
        f1 = DBG_F32(0x8020134Cu);
        if (f1 != DBG_F32(0x80201350u)) {
            f1 = f1 - DBG_F32(0x80201350u);
            if (f1 < gdl_bits_float(0xBE800000u)) {
                f1 = gdl_bits_float(0xBE800000u);
            } else if (!(f1 <= gdl_bits_float(0x3D4CCCCDu))) {
                f1 = gdl_bits_float(0x3D4CCCCDu);
            }
            DBG_F32(0x80201350u) = DBG_F32(0x80201350u) + f1;
        }
        {
            float applied = DBG_F32(0x80201350u);
            float inten = DBG_F32(W_INTENSITY);

            scale = inten + applied * inten;
        }
        call_f(FN_SET_LIT_SCALE, (DBG_F32(W_LIT_SCL_A) + DBG_F32(W_LIT_SCL_B)) * scale);
        call_f(FN_SET_LIT_OFFSET, (DBG_F32(W_LIT_OFF_A) + DBG_F32(W_LIT_OFF_B)) * scale);
        call_f(FN_SET_PRELIT_SCALE, (DBG_F32(W_PRELIT_SCL_A) + DBG_F32(W_PRELIT_SCL_B)) * scale);
        call_f(0x800A60C0u, (DBG_F32(W_PRELIT_OFF_A) + DBG_F32(W_PRELIT_OFF_B)) * scale);
        call_f(FN_SET_TYPE7_COLOR1, (DBG_F32(W_COLOR1_A) + DBG_F32(W_COLOR1_B)) * scale);
        call_f(FN_SET_FLAT_A, (DBG_F32(W_FLAT_A) + DBG_F32(W_FLAT_B)) * scale);
    }
    if (DBG_U32(G_WD_BOSS_CAM) != 0)
        return;
    if (DBG_I32(G_WD_EDGE_KIND) != 0) {
        f2 = 0.0f;
    } else {
        float local_x, local_y, local_z, sx, sy, dx, dy, dz, len, a, b;
        gaddr cam = G_WD_CAMERA_0 + (uint32_t)DBG_I32(G_WD_LISTENER) * 320u;

        local_x = DBG_F32(cam + 0x110);
        local_y = DBG_F32(cam + 0x114);
        local_z = DBG_F32(cam + 0x118);
        dx = DBG_F32(cam + 0xF8) - DBG_F32(cam + 0x4C);
        dy = DBG_F32(cam + 0xFC) - DBG_F32(cam + 0x50);
        dz = DBG_F32(cam + 0x100) - DBG_F32(cam + 0x54);
        {
            float t = dy * dy;

            t = t + dx * dx;
            t = t + dz * dz;
            len = sqrt_or_lib(t);
        }
        cam = G_WD_CAMERA_0 + (uint32_t)DBG_I32(G_WD_LISTENER) * 320u;
        sx = gdl_call_f1(FN_SINF, DBG_F32(cam + 0x8C));
        a = local_x + len * sx;
        local_x = a;
        cam = G_WD_CAMERA_0 + (uint32_t)DBG_I32(G_WD_LISTENER) * 320u;
        sy = gdl_call_f1(FN_SINF, DBG_F32(cam + 0x88));
        b = local_y + len * sy;
        {
            float t = b * b;

            t = t + local_x * local_x;
            t = t + local_z * local_z;
            len = sqrt_or_lib(t);
        }
        f2 = gdl_bits_float(0x3FC00000u);
        if (len <= gdl_bits_float(0x3FC00000u))
            f2 = len;
    }
    f1 = DBG_F32(W_LOD_STEP) + f2;
    f2 = f1 - DBG_F32(W_LOD_BIAS);
    DBG_F32(W_LOD_LAST) = f1;
    if (f2 < gdl_bits_float(0xBDCCCCCDu)) {
        step = gdl_bits_float(0xBDCCCCCDu);
    } else {
        step = gdl_bits_float(0x3DCCCCCDu);
        if (f2 <= step)
            step = f2;
    }
    {
        float bias = DBG_F32(W_LOD_BIAS) + step;

        DBG_F32(W_LOD_BIAS) = bias;
        call_f(FN_SET_LOD_BIAS, bias);
    }
}

/* 0x8007A598
 * Reset the lights.  MBLightsInit is called; with a non-zero argument the tweak values return to their defaults
 * (offsets 0, scales 1, LOD target 1.5 ...).  The timed effect is then run once (reset), and the LOD bias and the
 * effect state are reset (the LOD target is -0.5, +0.5 in low resolution). */
void game_debug_8007a598(int32_t full)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    float one = 1.0f, target;

    gdl_call_i4(FN_LIGHTS_INIT, (uint32_t)full, 0, 0, 0);
    if (full != 0) {
        DBG_U32(0x8021CFF8u) = 0;
        DBG_U32(W_LIT_SCL_B) = 0;
        DBG_U32(W_LIT_OFF_B) = 0;
        DBG_U32(W_PRELIT_OFF_B) = 0;
        DBG_U32(W_PRELIT_SCL_B) = 0;
        DBG_U32(0x8021D008u) = 0;
        DBG_U32(W_COLOR1_B) = 0;
        DBG_U32(W_FLAT_B) = 0;
        DBG_F32(W_INTENSITY) = one;
        DBG_F32(W_LIT_SCL_A) = gdl_bits_float(0x3FC00000u);
        DBG_F32(W_LIT_OFF_A) = gdl_bits_float(0x3ECCCCCDu);
        DBG_F32(W_PRELIT_OFF_A) = gdl_bits_float(0x3ECCCCCDu);
        DBG_F32(W_PRELIT_SCL_A) = one;
        DBG_F32(W_COLOR1_A) = one;
        DBG_F32(W_FLAT_A) = one;
    }
    WorldTimedEffectsUpdate(1);
    target = gdl_bits_float(0xBF000000u);
    if (DBG_I32(G_WD_LOWRES) != 0)
        target = gdl_bits_float(0x3F000000u);
    DBG_F32(W_LOD_STEP) = target;
    DBG_F32(W_LOD_BIAS) = target;
    DBG_U32(W_LOD_LAST) = 0;
    DBG_U32(0x80201348u) = 0;
    DBG_U32(0x8020134Cu) = 0;
    DBG_U32(0x80201350u) = 0;
}
