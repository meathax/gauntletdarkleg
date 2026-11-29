/* Particle systems, part 5 (0x800BF5C0 .. 0x800C013C): emission helpers: a sine/cosine pair, the emitter direction,
 * slot allocation in the velocity and origin tables, and the random direction inside the emitter cone.  See mb_psys.h. */
#include "gdl_fp.h"
#include "mb_psys.h"
#include "math/gdl_math.h"

#define FN_GAME_RANDOM 0x800CD6E8u /* GameRandom(): 15 useful bits */

/* 0x800BF5C0: sine and cosine of an angle in 0..pi (radians) by the series x - x^3/6 + x^5/120 - x^7/5040, evaluated in
 * Horner form with the multiply-adds of the original.  The cosine is written to *cos_out, the sine returned. */
float MBPsysRandomCone_helper_f5c0(float *cos_out, float x)
{
    float half_pi = gdl_bits_float(0x3FC90FDBu);
    float pi = gdl_bits_float(0x40490FDBu);
    float c = half_pi - x;
    float s = x;
    if (half_pi < x) s = pi - x;
    float k7 = gdl_bits_float(0xB9500D01u), k5 = gdl_bits_float(0x3C088889u), k3 = gdl_bits_float(0xBE2AAAABu);
    float c2 = c * c;
    float s2 = s * s;
    float t = k5 + c2 * k7;
    t = k3 + c2 * t;
    float c3 = c2 * t;
    float u = k5 + s2 * k7;
    u = k3 + s2 * u;
    float s3 = s2 * u;
    *cos_out = c + c * c3;
    return s + s * s3;
}

/* 0x800BF640: the emitter axis (+0x44) turned by a 3x3 matrix (rows of three floats, used as the original does:
 * result x = axis.y*m[3] + axis.x*m[0] + axis.z*m[6], and so on) and scaled to the speed (+0x80); a result that is far
 * from unit length (squared length outside 0.7 .. 1.3) is normalised first. */
void MBPsysEmitterDirection(gaddr psys, gaddr matrix, gaddr out)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    float ay = GVAR(float, psys + 0x48), ax = GVAR(float, psys + 0x44), az = GVAR(float, psys + 0x4C);
    float x = ay * GVAR(float, matrix + 12);
    x = x + ax * GVAR(float, matrix);
    x = x + az * GVAR(float, matrix + 24);
    float y = ay * GVAR(float, matrix + 16);
    y = y + ax * GVAR(float, matrix + 4);
    y = y + az * GVAR(float, matrix + 28);
    float z = ay * GVAR(float, matrix + 20);
    z = z + ax * GVAR(float, matrix + 8);
    z = z + az * GVAR(float, matrix + 32);
    float len2 = y * y;
    len2 = len2 + x * x;
    len2 = len2 + z * z;
    float scale;
    if (len2 < gdl_bits_float(0x3F333333u) || gdl_bits_float(0x3FA66666u) < len2)
        scale = InvSqrtLookup(len2) * GVAR(float, psys + 0x80);
    else
        scale = GVAR(float, psys + 0x80);
    GVAR(float, out) = x * scale;
    GVAR(float, out + 4) = y * scale;
    GVAR(float, out + 8) = z * scale;
}

/* 0x800BF740: two vectors perpendicular to `axis` (not necessarily unit length): out1 is perpendicular to it by
 * construction, out2 completes the frame.  The axis is taken as nearly vertical when x and y are both under 0.1 and z is
 * not zero. */
void mb_psys_800bf740(gaddr out1, gaddr out2, gaddr axis)
{
    float x = GVAR(float, axis), y = GVAR(float, axis + 4), z = GVAR(float, axis + 8);
    int z_zero = (GVAR(uint32_t, axis + 8) & 0x7FFFFFFFu) == 0;
    if (psys_f32_lt(x, gdl_bits_float(0x3DCCCCCDu)) && psys_f32_lt(y, gdl_bits_float(0x3DCCCCCDu)) && !z_zero) {
        float yx = y * x;
        GVAR(float, out1) = -z;
        GVAR(float, out1 + 4) = 0.0f;
        GVAR(float, out1 + 8) = x;
        float zz = -(z * z);
        GVAR(float, out2) = yx;
        float yz = y * z;
        GVAR(float, out2 + 4) = -(x * x - zz);
        GVAR(float, out2 + 8) = yz;
    } else {
        float zx = z * x;
        GVAR(float, out1 + 4) = -x;
        GVAR(float, out1) = y;
        GVAR(uint32_t, out1 + 8) = 0;
        float xx = -(x * x);
        float zy = z * y;
        GVAR(float, out2) = zx;
        GVAR(float, out2 + 4) = zy;
        GVAR(float, out2 + 8) = -(y * y - xx);
    }
}

/* 0x800BF7E4: picks a slot of n at random (the 15-bit game random number scaled to n) whose use count (the byte array
 * `counts`) is under 255, searching downwards from the pick with wrap-around; counts it and returns its index (0 when every
 * slot is full). */
int32_t mb_psys_800bf7e4(int32_t n, gaddr counts)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    uint32_t r = gdl_call_i4(FN_GAME_RANDOM, 0, 0, 0, 0);
    float scale = (float)n * gdl_bits_float(0x38000100u);
    int32_t pick = (int32_t)((float)(int32_t)(r & 0x7FFF) * scale);
    if (!(pick < n)) pick = n - 1;
    uint8_t cur = GVAR(uint8_t, counts + pick);
    if (cur != 0xFF) {
        GVAR(uint8_t, counts + pick) = (uint8_t)(cur + 1);
        return pick;
    }
    int32_t j = pick;
    for (;;) {
        j -= 1;
        if (j == -1) j = n - 1;
        if (j == pick) return 0;
        cur = GVAR(uint8_t, counts + j);
        if (cur != 0xFF) break;
    }
    GVAR(uint8_t, counts + j) = (uint8_t)(cur + 1);
    return j;
}

/* 0x800BF8A4 MBPsysAllocSlot: the next free slot of a table, as a count-down cursor (u16 at `cursor`): returns the old value and
 * steps down, wrapping to size - 1 at zero; -1 when the cursor is at `limit` (the table is exhausted). */
int64_t MBPsysAllocSlot(uint32_t size, gaddr cursor, int64_t limit)
{
    int64_t old = GVAR(uint16_t, cursor);
    if (old == limit) return -1;
    uint32_t next = old != 0 ? (uint32_t)old - 1 : size - 1;
    GVAR(uint16_t, cursor) = (uint16_t)next;
    return old;
}

/* 0x800BF908 (fragment, the emit-velocity function that does nothing) */
int32_t mb_psys_800bf908(void) { return 0; }

/* 0x800BF8D0: gives a system the do-nothing velocity function and a single fixed velocity (the emitter direction, written
 * to the first slot of the velocity table); the "emit velocity per particle" bit is cleared. */
int32_t mb_psys_800bf8d0(gaddr psys, gaddr matrix)
{
    GVAR(uint32_t, psys + 0x64) = 0x800BF908u;
    GVAR(uint16_t, psys + 0x2C) &= 0xFFF7u;
    MBPsysEmitterDirection(psys, matrix, GVAR(uint32_t, psys + 0xC));
    return 0;
}

#define G_PSYS_FIXED_SLOT 0x80157F20u /* s16: slot of the velocity table holding the fixed velocity, negative = none yet */

/* 0x800BF910: the same on demand: takes a velocity slot once (kept in 0x80157F20) and writes the emitter direction to it. */
int64_t mb_psys_800bf910(gaddr psys, gaddr matrix)
{
    GDL_SAVED_OWN(0x000F0000u); /* raw SW/LW: s0 s1 s2 s3 (saved_width_own.py) */
    int64_t slot = GVAR(int16_t, G_PSYS_FIXED_SLOT);
    if (slot < 0) {
        slot = MBPsysAllocSlot(GVAR(uint16_t, psys + 0x30), psys + 0x1C, GVAR(uint16_t, psys + 0x1E));
        if (slot >= 0) {
            MBPsysEmitterDirection(psys, matrix, GVAR(uint32_t, psys + 0xC) + (uint32_t)slot * 12);
            GVAR(int16_t, G_PSYS_FIXED_SLOT) = (int16_t)slot;
        }
    }
    return slot;
}

/* 0x800BF9A4: a random velocity in a small cube (0.1 each way) normalised through the approximate length, in a slot taken at
 * random from the use counts of the velocity table (+0x14); a table entry nothing refers to directly. */
int64_t mb_psys_800bf9a4(gaddr psys)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    int64_t slot = mb_psys_800bf7e4(GVAR(uint16_t, psys + 0x30), GVAR(uint32_t, psys + 0x14));
    if (slot >= 0 && GVAR(uint8_t, GVAR(uint32_t, psys + 0x14) + (uint32_t)slot) < 2) {
        gaddr vel = GVAR(uint32_t, psys + 0xC) + (uint32_t)slot * 12;
        float k = gdl_bits_float(0x36CCCE67u), tenth = gdl_bits_float(0x3DCCCCCDu);
        float x = (float)(int32_t)(gdl_call_i4(FN_GAME_RANDOM, 0, 0, 0, 0) & 0x7FFF) * k - tenth;
        float y = (float)(int32_t)(gdl_call_i4(FN_GAME_RANDOM, 0, 0, 0, 0) & 0x7FFF) * k - tenth;
        float z = (float)(int32_t)(gdl_call_i4(FN_GAME_RANDOM, 0, 0, 0, 0) & 0x7FFF) * k - tenth;
        float len = ApproxLength2D(ApproxLength2D(x, z), y);
        if (0.0f < len) {
            len = 1.0f / len;
            GVAR(float, vel + 8) = z * len;
            GVAR(float, vel + 4) = y * len;
            GVAR(float, vel) = x * len;
        } else {
            GVAR(float, vel + 8) = z;
            GVAR(float, vel + 4) = y;
            GVAR(float, vel) = x;
        }
    }
    return slot;
}

/* 0x800BFAE0: a random unit vector on the upper hemisphere (x, y uniform in -1..1, z = sqrt(1 - x^2 - y^2), negated when
 * bit 1 of the bits of x is set) in a velocity slot that has been used once; -1 when the slot is full. */
int64_t mb_psys_800bfae0(gaddr psys)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    int64_t slot = MBPsysAllocSlot(GVAR(uint16_t, psys + 0x30), psys + 0x1C, -1);
    gaddr use = GVAR(uint32_t, psys + 0x14) + (uint32_t)slot;
    uint8_t n = GVAR(uint8_t, use);
    if (n == 0) {
        GVAR(uint8_t, use) = 1;
        gaddr vel = GVAR(uint32_t, psys + 0xC) + (uint32_t)slot * 12;
        float k = gdl_bits_float(0x38800100u), one = 1.0f;
        float x = (float)(int32_t)(gdl_call_i4(FN_GAME_RANDOM, 0, 0, 0, 0) & 0x7FFF) * k - one;
        float y = (float)(int32_t)(gdl_call_i4(FN_GAME_RANDOM, 0, 0, 0, 0) & 0x7FFF) * k - one;
        float rest = -(x * x - one);
        float z = ApproxSqrt01(-(y * y - rest));
        GVAR(float, vel) = x;
        GVAR(float, vel + 8) = z;
        GVAR(float, vel + 4) = y;
        if (GVAR(uint32_t, vel) & 2) GVAR(float, vel + 8) = -z;
        return slot;
    }
    if (n == 0xFF) return -1;
    GVAR(uint8_t, use) = (uint8_t)(n + 1);
    return slot;
}

/* 0x800BFCBC MBPsysRandomCone: a random direction inside the cone of half-angle `cone` around `axis`: polar angle uniform up
 * to the cone angle (15-bit random * cone / 32768), azimuth uniform over the circle (15-bit random * 2*pi / 65536, mirrored
 * by random bit 2), expressed in the frame (axis, perp1, perp2).  Stack arguments: the two perpendicular vectors. */
void MBPsysRandomCone(gaddr out, gaddr matrix, float cone, gaddr axis, gaddr perp1, gaddr perp2)
{
    GDL_SAVED_OWN(0x000F0000u); /* raw SW/LW: s0 s1 s2 s3 (saved_width_own.py) */
    float scale = cone * gdl_bits_float(0x38000100u);
    uint32_t r1 = gdl_call_i4(FN_GAME_RANDOM, 0, 0, 0, 0) & 0x7FFF;
    float c_theta, c_phi;
    float s_theta = MBPsysRandomCone_helper_f5c0(&c_theta, (float)(int32_t)r1 * scale);
    uint32_t r2 = gdl_call_i4(FN_GAME_RANDOM, 0, 0, 0, 0) & 0x7FFF;
    float s_phi = MBPsysRandomCone_helper_f5c0(&c_phi, (float)(int32_t)r2 * gdl_bits_float(0x38C9116Du));
    uint32_t r3 = gdl_call_i4(FN_GAME_RANDOM, 0, 0, 0, 0);
    if (r3 & 4) s_phi = -s_phi;
    float c2 = c_phi * s_theta;
    s_phi = s_phi * s_theta;
    for (int i = 0; i < 3; i++) {
        float v = c2 * GVAR(float, perp1 + 4 * i);
        v = v + c_theta * GVAR(float, axis + 4 * i);
        v = v + s_phi * GVAR(float, perp2 + 4 * i);
        GVAR(float, out + 4 * i) = v;
    }
}

/* the common part of 0x800BFBF0 and 0x800BFDF8: emitter direction, a frame around it, a random direction in the cone */
static void emit_cone_velocity(gaddr psys, gaddr matrix, gaddr slot_addr, gaddr frame)
{
    gaddr perp1 = frame + 24, perp2 = frame + 40, axis = frame + 56;
    MBPsysEmitterDirection(psys, matrix, axis);
    mb_psys_800bf740(perp1, perp2, axis);
    MBPsysRandomCone(slot_addr, matrix, GVAR(float, psys + 0x40), axis, perp1, perp2);
}

/* 0x800BFBF0: a velocity in the cone for a slot picked at random among the ones used under twice. */
int64_t mb_psys_800bfbf0(gaddr psys, gaddr matrix)
{
    GDL_SAVED_OWN(0x001F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(96);
    int64_t slot = mb_psys_800bf7e4(GVAR(uint16_t, psys + 0x30), GVAR(uint32_t, psys + 0x14));
    if (slot >= 0 && GVAR(uint8_t, GVAR(uint32_t, psys + 0x14) + (uint32_t)slot) < 2)
        emit_cone_velocity(psys, matrix, GVAR(uint32_t, psys + 0xC) + (uint32_t)slot * 12, frame);
    gdl_guest_frame_release();
    return slot;
}

/* 0x800BFDF8 MBPsysEmitVelocity: the velocity function of an ordinary system (+0x64): allocates a velocity slot and fills it
 * with a random direction in the emitter cone.  Returns the slot or -1. */
int64_t MBPsysEmitVelocity(gaddr psys, gaddr matrix)
{
    GDL_SAVED_OWN(0x001F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(96);
    int64_t slot = MBPsysAllocSlot(GVAR(uint16_t, psys + 0x30), psys + 0x1C, GVAR(uint16_t, psys + 0x1E));
    if (slot >= 0)
        emit_cone_velocity(psys, matrix, GVAR(uint32_t, psys + 0xC) + (uint32_t)slot * 12, frame);
    gdl_guest_frame_release();
    return slot;
}

#define G_PSYS_FIXED_ORIGIN 0x80157F22u /* s16: slot of the origin table holding the emitter position, negative = none yet */

/* 0x800BFEB0 (fragment): the "single origin" variant: the origin function becomes the do-nothing one (0x800BFEEC) and the
 * first origin slot gets the emitter position (translation of the matrix); returns 0. */
int32_t mb_psys_800bfeb0(gaddr psys, gaddr matrix)
{
    gaddr table = GVAR(uint32_t, psys + 0x10);
    GVAR(uint32_t, psys + 0x68) = 0x800BFEECu;
    GVAR(uint16_t, psys + 0x2C) &= 0xFFF7u;
    GVAR(float, table) = GVAR(float, matrix + 0x24);
    GVAR(float, table + 4) = GVAR(float, matrix + 0x28);
    GVAR(float, table + 8) = GVAR(float, matrix + 0x2C);
    return 0;
}
/* 0x800BFEEC (fragment): the do-nothing origin function */
int32_t mb_psys_800bfeec(void) { return 0; }

/* 0x800BFEF4 MBPsysEmitOrigin: the origin function of an ordinary system (+0x68): one slot of the origin table is shared by
 * the particles of a frame; it holds the emitter position (matrix +0x24).  Returns the slot or -1. */
int64_t MBPsysEmitOrigin(gaddr psys, gaddr matrix)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    int64_t slot = GVAR(int16_t, G_PSYS_FIXED_ORIGIN);
    if (slot < 0) {
        slot = MBPsysAllocSlot(GVAR(uint16_t, psys + 0x32), psys + 0x20, GVAR(uint16_t, psys + 0x22));
        if (slot >= 0) {
            gaddr org = GVAR(uint32_t, psys + 0x10) + (uint32_t)slot * 12;
            GVAR(uint32_t, org) = GVAR(uint32_t, matrix + 0x24);
            GVAR(uint32_t, org + 4) = GVAR(uint32_t, matrix + 0x28);
            GVAR(uint32_t, org + 8) = GVAR(uint32_t, matrix + 0x2C);
            GVAR(int16_t, G_PSYS_FIXED_ORIGIN) = (int16_t)slot;
            return slot;
        }
    }
    return slot;
}

/* 0x800C0010: a random point in the box `box` (size per axis, centred) transformed by the 3x4 matrix. */
void mb_psys_800c0010(gaddr out, gaddr m, gaddr box)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    float k = gdl_bits_float(0x38000100u), half = gdl_bits_float(0x3F000000u);
    float x = ((float)(int32_t)(gdl_call_i4(FN_GAME_RANDOM, 0, 0, 0, 0) & 0x7FFF) * k - half) * GVAR(float, box);
    float y = ((float)(int32_t)(gdl_call_i4(FN_GAME_RANDOM, 0, 0, 0, 0) & 0x7FFF) * k - half) * GVAR(float, box + 4);
    float z = ((float)(int32_t)(gdl_call_i4(FN_GAME_RANDOM, 0, 0, 0, 0) & 0x7FFF) * k - half) * GVAR(float, box + 8);
    float v = y * GVAR(float, m + 12);
    v = v + x * GVAR(float, m);
    v = v + z * GVAR(float, m + 24);
    GVAR(float, out) = v + GVAR(float, m + 36);
    v = y * GVAR(float, m + 16);
    v = v + x * GVAR(float, m + 4);
    v = v + z * GVAR(float, m + 28);
    GVAR(float, out + 4) = v + GVAR(float, m + 40);
    v = y * GVAR(float, m + 20);
    v = v + x * GVAR(float, m + 8);
    v = v + z * GVAR(float, m + 32);
    GVAR(float, out + 8) = v + GVAR(float, m + 44);
}

/* 0x800BFF8C: an origin in a box around the emitter for a slot picked at random among the counts of the origin table (+0x18). */
int64_t mb_psys_800bff8c(gaddr psys, gaddr matrix)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    int64_t slot = mb_psys_800bf7e4(GVAR(uint16_t, psys + 0x32), GVAR(uint32_t, psys + 0x18));
    if (slot >= 0 && GVAR(uint8_t, GVAR(uint32_t, psys + 0x18) + (uint32_t)slot) < 2)
        mb_psys_800c0010(GVAR(uint32_t, psys + 0x10) + (uint32_t)slot * 12, matrix, psys + 0x50);
    return slot;
}

/* 0x800C013C: the same for a freshly allocated origin slot. */
int64_t mb_psys_800c013c(gaddr psys, gaddr matrix)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    int64_t slot = MBPsysAllocSlot(GVAR(uint16_t, psys + 0x32), psys + 0x20, GVAR(uint16_t, psys + 0x22));
    if (slot >= 0) mb_psys_800c0010(GVAR(uint32_t, psys + 0x10) + (uint32_t)slot * 12, matrix, psys + 0x50);
    return slot;
}
