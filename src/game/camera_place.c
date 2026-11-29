/* Module "camera": the sideways and backwards shift of the gameplay camera's eye that keeps the tracked objects
 * in the picture.  See camera.h. */
#include <stdint.h>
#include "gdl_guest.h"
#include "gdl_fp.h"
#include "camera.h"
#include "math/gdl_math.h"

#define I32(a) GVAR(int32_t, a)
#define U32(a) GVAR(uint32_t, a)
#define F32(a) GVAR(float, a)
#define FV(a) GPTR(float, a)

static float from_bits(uint32_t u) { return gdl_bits_float(u); }
static gaddr cam_rec(int32_t cam) { return G_GAME_CAMERAS + (uint32_t)cam * CAM_STRIDE; }
/* abs.s: clears the sign bit (also of a zero) */
static float abs_s(float x) { return gdl_bits_float(gdl_fbits(x) & 0x7FFFFFFFu); }

#define STR_PLACE_OFS1 0x8012BC4Cu    /* "dx=%5.2f, dy=%5.2f HorzOff=%5.2f, VertOff=%5.2f" */
#define STR_PLACE_OFS2 0x8012BC7Cu    /* "Offx=%5.2f,Offz=%5.2f,  Timer=%d" */
#define FN_TEXT_PRINTF 0x8004C1C4u    /* TextPrintf(x, y, font, colour, fmt, ...): original code (see place_text) */
#define FN_DEMO_RECORD 0x80091ADCu    /* demo_record_80091adc(12 words): records the placement for the demo recorder */

/* TextPrintf at (-0x100, y), font 1, white, as the original routine: format and up to four argument words on the
 * stack.  (The decompiled TextPrintf is not used here: after two calls in a row its text queue differs from the
 * original's in the harness, a point for module text.) */
static void place_text(int32_t y, gaddr fmt, uint32_t w0, uint32_t w1, uint32_t w2, uint32_t w3, uint32_t words)
{
    gdl_guest_regs r = { { (uint32_t)-0x100, (uint32_t)y, 1, 0xFFFFFF } };

    r.stack[0] = fmt;
    r.stack[1] = w0;
    r.stack[2] = w1;
    r.stack[3] = w2;
    r.stack[4] = w3;
    r.stack_words = words;
    gdl_guest_call(FN_TEXT_PRINTF, &r);
}

/* 0x80057028
 * Eye placement of the gameplay camera (camera 0 in mode 3, in levels whose state word is negative): while the
 * tracked objects' screen box (taken from the passes of CameraUpdateAll) is more than 16 pixels (6 pixels once an
 * offset is active) off the centre of the picture the sideways (G_CAM_SIDE_OFS) and backwards (G_CAM_BACK_OFS)
 * offsets grow by 0.02 per frame, within 4 pixels of it they decay (CameraSideOffsetDecay / BackOffsetDecay);
 * the offsets move the eye (…Apply) into a step vector `out`, and the result is only kept (as the new eye and
 * look-at point) when the tracked objects fit the screen better with it (CameraFitExtent).  Debug text and the
 * demo recorder get the values. */
void CameraPlaceEye(int32_t cam)
{
    GDL_SAVED_OWN(0x003F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 (saved_width_own.py) */
    gaddr c = cam_rec(cam);
    gaddr level = GVAR(gaddr, G_LEVEL_INFO);
    gaddr box, frame, out, fixed = G_CAM_FIXED_TARGET;
    int32_t used_at_entry = I32(G_CAM_OFS_USED);
    int32_t n, i;
    float xmin = from_bits(0x447A0000u), xmax = from_bits(0xC47A0000u);
    float ymax = from_bits(0xC47A0000u), ymin = from_bits(0x447A0000u);
    float dx = 0.0f, dy = 0.0f;
    float zero = 0.0f;

    if (level == 0)
        return;
    box = GVAR(gaddr, level + LEVEL_BOX);
    if (cam != 0)
        return;
    if (I32(G_CUR_CAMERA) != 0)
        return;
    if (I32(c + CAM_MODE) != 3)
        return;
    if (0 <= I32(G_CAM_D16C) || I32(G_CAM_D16C) == 0x1E)
        return;
    frame = gdl_guest_frame(0xB8);
    out = frame + 0x40;
    U32(out) = 0;
    U32(out + 4) = 0;
    U32(out + 8) = 0;
    if (F32(G_CAM_SIDE_OFS) == zero && F32(G_CAM_BACK_OFS) == zero) {
        float dist = F32(box + 0x30);

        I32(G_CAM_OFS_COUNTER) = 0;
        I32(G_CAM_OFS_USED) = 0;
        F32(G_CAM_DIST_MAX) = dist;
    } else {
        I32(G_CAM_OFS_USED) = 1;
        I32(G_CAM_OFS_COUNTER) = I32(G_CAM_OFS_COUNTER) + I32(G_FIELDS_THIS_FRAME);
    }
    n = I32(G_CAM_TRACKED_COUNT);
    if (n <= 0)
        goto no_update;
    for (i = 0; i < CAM_TRACKED_MAX; i++) {
        gaddr t = G_CAM_TRACKED + (uint32_t)i * TRK_STRIDE;

        if (U32(t) != 0) {
            float x = F32(t + 0x24), y = F32(t + 0x28), top = F32(t + 0x30);

            if (!(xmin <= x))
                xmin = x;
            if (!(x <= xmax))
                xmax = x;
            if (!(y <= ymax))
                ymax = y;
            if (!(ymin <= top))
                ymin = top;
        }
    }
    n = I32(G_CAM_TRACKED_COUNT);
    if (n == 1)
        ymin = ymax;
    {
        int32_t w = I32(G_SCREEN_WIDTH), h = I32(G_SCREEN_HEIGHT);
        int32_t half_w = (w + (int32_t)((uint32_t)w >> 31)) >> 1;
        int32_t v = h - 0x40;
        int32_t half_v = (v + (int32_t)((uint32_t)v >> 31)) >> 1;
        float half = from_bits(0x3F000000u);

        dx = (xmin + xmax) * half - (float)half_w;
        dy = (ymax + ymin) * half - (float)(h - half_v);
    }
    if (n <= 0)
        goto no_update;
    if (F32(c + 0x94) <= F32(box + 0x30))
        goto no_update;
    if (I32(G_CAM_EDGE_KIND) == 0 && I32(G_CAMERA_CEE8) != 0 && I32(G_CAM_OFS_USED) == 0)
        goto no_update;
    if (F32(G_CAM_EDGE_T) < from_bits(0x3F19999Au))
        goto no_update;
    {
        float ax = abs_s(dx), ay;
        float step = from_bits(0x3CA3D70Au);   /* 0.02 */
        float slow = from_bits(0x3C23D70Au);   /* 0.01 */
        float side = F32(G_CAM_SIDE_OFS), back;

        if ((from_bits(0x41800000u) <= ax && side == zero) || (from_bits(0x40C00000u) <= ax && side != zero)) {
            if (zero <= dx)
                F32(G_CAM_SIDE_OFS) = F32(G_CAM_SIDE_OFS) + step;
            else
                F32(G_CAM_SIDE_OFS) = F32(G_CAM_SIDE_OFS) - step;
        } else if (ax < from_bits(0x40800000u)) {
            CameraSideOffsetDecay(slow);
        }
        ay = abs_s(dy);
        back = F32(G_CAM_BACK_OFS);
        if ((from_bits(0x41800000u) <= ay && back == zero) || (from_bits(0x40C00000u) <= ay && back != zero)) {
            if (zero <= dy)
                F32(G_CAM_BACK_OFS) = F32(G_CAM_BACK_OFS) - step;
            else
                F32(G_CAM_BACK_OFS) = F32(G_CAM_BACK_OFS) + step;
        } else if (ay < from_bits(0x40800000u)) {
            CameraBackOffsetDecay(slow);
        }
    }
    goto apply;
no_update:
    if (from_bits(0x40C00000u) <= dx)
        CameraSideOffsetDecay(from_bits(0x3CA3D70Au));
    if (from_bits(0x40C00000u) <= dy)
        CameraBackOffsetDecay(from_bits(0x3CA3D70Au));
apply:
    if (F32(G_CAM_SIDE_OFS) != zero)
        CameraSideOffsetApply(F32(c + 0x80), FV(out));
    if (F32(G_CAM_BACK_OFS) != zero)
        CameraBackOffsetApply(F32(c + 0x80), FV(out));
    if (F32(G_CAM_SIDE_OFS) == zero && F32(G_CAM_BACK_OFS) == zero) {
        I32(G_CAM_OFS_USED) = 0;
        I32(G_CAM_OFS_COUNTER) = 0;
    } else {
        float zmin = from_bits(0x4B189680u), zmax = from_bits(0xCB189680u);
        float ox, oy, oz, mid;
        float p[3];

        for (i = 0; i < CAM_TRACKED_MAX; i++) {
            gaddr t = G_CAM_TRACKED + (uint32_t)i * TRK_STRIDE;

            if (0 < I32(t)) {
                float z = F32(GVAR(gaddr, t + 4) + 0x3C);

                if (!(zmin <= z))
                    zmin = z;
                if (!(z <= zmax))
                    zmax = z;
            }
        }
        ox = F32(out);
        oy = F32(out + 4);
        oz = F32(out + 8);
        F32(fixed) = ox + F32(c + 0x4C);
        F32(fixed + 4) = oy + F32(c + 0x50);
        F32(fixed + 8) = oz + F32(c + 0x54);
        p[0] = ox + F32(c + 0xF8);
        p[1] = oy + F32(c + 0xFC);
        mid = (zmax + zmin) * from_bits(0x3F000000u);
        p[2] = oz + F32(c + 0x100);
        p[1] = mid;
        F32(c + 0xFC) = mid;
        F32(c + 0x120) = mid;
        VecMoveToward(p, FV(fixed), F32(c + 0x94));
    }
    if (I32(G_CAM_OFS_USED) != 0) {
        float fit_now = CameraFitExtent(cam, FV(c + 0x4C));
        float fit_new = CameraFitExtent(cam, FV(fixed));

        if (fit_now < fit_new) {
            F32(fixed) = F32(c + 0x4C);
            I32(G_CAM_OFS_COUNTER) = 0;
            F32(fixed + 4) = F32(c + 0x50);
            F32(G_CAM_SIDE_OFS) = 0.0f;
            I32(G_CAM_OFS_USED) = 0;
            F32(G_CAM_BACK_OFS) = 0.0f;
            U32(out) = 0;
            U32(out + 4) = 0;
            U32(out + 8) = 0;
            F32(fixed + 8) = F32(c + 0x54);
        } else {
            F32(c + 0x4C) = F32(fixed);
            F32(c + 0x50) = F32(fixed + 4);
            F32(c + 0x54) = F32(fixed + 8);
            F32(c + 0xF8) = F32(c + 0xF8) + F32(out);
            F32(c + 0xFC) = F32(c + 0xFC) + F32(out + 4);
            F32(c + 0x100) = F32(c + 0x100) + F32(out + 8);
        }
    }
    if (I32(G_CAM_PRINT_MODE) == 3 && I32(G_CAM_OFS_USED) != 0) {
        place_text(0, STR_PLACE_OFS1, gdl_fbits(dx), gdl_fbits(dy), U32(G_CAM_SIDE_OFS), U32(G_CAM_BACK_OFS), 5);
        place_text(8, STR_PLACE_OFS2, U32(out), U32(out + 8), U32(G_CAM_OFS_COUNTER), 0, 4);
    }
    {
        gdl_guest_regs r = { { (uint32_t)I32(G_CAM_OFS_USED), (uint32_t)I32(G_TRANSMITTER_CT), (uint32_t)I32(G_TRANSMITTER_C1), (uint32_t)I32(G_TRANSMITTER_C2) } };

        r.stack[0] = out;
        r.stack[1] = fixed;
        r.stack[2] = gdl_fbits(xmin);
        r.stack[3] = gdl_fbits(ymin);
        r.stack[4] = gdl_fbits(xmax);
        r.stack[5] = gdl_fbits(ymax);
        r.stack[6] = U32(G_CAMERA_CEE8);
        r.stack[7] = U32(G_CAM_EDGE_KIND);
        r.stack[8] = gdl_fbits(dx);
        r.stack[9] = gdl_fbits(dy);
        r.stack[10] = U32(G_CAM_SIDE_OFS);
        r.stack[11] = U32(G_CAM_BACK_OFS);
        r.stack_words = 12;
        gdl_guest_call(FN_DEMO_RECORD, &r);
    }
    if (used_at_entry == 0 && I32(G_CAM_OFS_USED) == 1) {
        I32(G_CAM_LAST_C1) = I32(G_TRANSMITTER_C1);
        I32(G_CAM_LAST_C2) = I32(G_TRANSMITTER_C2);
    }
    gdl_guest_frame_release();
}
