/* Billboard orientation of the MB renderer: turn an object's 3x4 matrix to
 * face the camera (node flag modes 1..8). */
#include "gdl_fp.h"
#include "mb_core.h"
#include "libm/gdl_libm.h"
#include "math/gdl_math.h"

/* 0x800A1670
 * Rotate m (the object's matrix after concatenation with the view) about Y so
 * that it faces the camera.  The direction to the camera is the negated
 * translation (m[9..11]).  angle == 0: yaw only, by the difference of the
 * direction's heading and the matrix's own heading.  Otherwise the yaw and the
 * pitch of the direction are corrected by the matrix's own yaw and pitch (the
 * direction of its Y axis seen from above), and the matrix is turned by both;
 * the angle value only selects the mode (the modes 1, 3, 5, 6 and 7 differ in
 * the angle the caller passes in). */
void MBBillboardYaw(float *m, float angle)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    float dir[3];

    dir[0] = -m[9];
    dir[1] = -m[10];
    dir[2] = -m[11];
    if (angle == 0.0f) {
        float own_yaw = gdl_atan2f(m[6], m[8]);
        float want_yaw = gdl_atan2f(dir[0], dir[2]);

        want_yaw = want_yaw - own_yaw;
        MatRotateY(want_yaw, m);
    } else {
        float own_yaw = gdl_atan2f(m[2], m[8]);
        float len, own_pitch;
        float yaw_pitch[2];

        own_yaw = -own_yaw;
        len = ApproxLength2D(m[2], m[8]);
        own_pitch = gdl_atan2f(m[4], len);
        own_pitch = -own_pitch;
        VecToYawPitch(dir, &yaw_pitch[0], &yaw_pitch[1]);
        yaw_pitch[0] = yaw_pitch[0] - own_yaw;
        yaw_pitch[1] = yaw_pitch[1] - own_pitch;
        MatRotateY(yaw_pitch[0], m);
        MatRotateX(yaw_pitch[1], m);
    }
}

/* 0x800A1770
 * Billboard mode 8: rebuild the matrix's first three rows from its own Z
 * axis (words 6..8) and the direction to the camera (the negated translation).
 * X = normalize(cross(-t, z)); the rows are then X, z x X and z.  When the two
 * directions are almost parallel (length of the cross product below 0.01) the
 * up axis is fixed to (0, 1, 0) instead. */
void MBBillboardUpright(float *m)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    float t[3];
    float len;

    t[0] = (-m[10]) * m[8] - (-m[11]) * m[7];
    t[1] = (-m[11]) * m[6] - (-m[9]) * m[8];
    t[2] = (-m[9]) * m[7] - (-m[10]) * m[6];
    len = VecNormalizeApprox(t);
    if (len < gdl_bits_float(0x3C23D70Au)) { /* 0.01 */
        ((uint32_t *)m)[5] = 0;
        ((uint32_t *)m)[3] = 0;
        m[4] = 1.0f;
        m[0] = 1.0f * m[8] - m[7] * m[5];
        m[1] = m[5] * m[6] - m[3] * m[8];
        m[2] = m[3] * m[7] - m[6] * 1.0f;
    } else {
        m[0] = t[0];
        m[1] = t[1];
        m[2] = t[2];
        m[5] = m[6] * m[1] - m[7] * m[0];
        m[3] = m[7] * t[2] - m[8] * t[1];
        m[4] = m[8] * m[0] - m[6] * t[2];
    }
}
