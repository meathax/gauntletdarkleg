/* MB renderer: view set-up and per-object culling. */
#include "gdl_fp.h"
#include "gdl_engine.h"
#include "libm/gdl_libm.h"
#include "guest_fp_ops.h"   /* FP instructions reported at their raw PCs (precise FP traps) */

#define G_SCREEN_W 0x8021D1F0u       /* int: frame-buffer width (512) */
#define G_SCREEN_H 0x8021D1F8u       /* int: frame-buffer height (384) */
#define G_MB_CLIP_STATE 0x80244F10u  /* words +8 and +0xC are cleared whenever the projection changes */
#define FN_TANF 0x80117430u          /* tanf: not decompiled yet */
#define FN_MB_ASM_CTX_SYNC_VIEW 0x800B4410u /* copies view fields into the assembly mesh context */

/* 0x800A4794
 * Cull one object.  matrix is the object's concatenated 3x4 (view space);
 * its translation is the sphere centre.  Returns 1 when the object is beyond
 * its maximum draw distance (compared squared), otherwise the result of
 * MBFrustumCullSphere (0 = visible). */
int32_t MBObjectCull(const MBObjectDef *object, const float *matrix)
{
    float max_distance = object->max_distance;
    float x = matrix[9], y = matrix[10], z = matrix[11];

    if (gfp_lt(0.0f, max_distance, 0x800A47B0u)) {   /* every FP instruction at its raw PC, in the original's order */
        float dist_sq = gfp_mul(y, y, 0x800A47BCu);
        float max_sq = gfp_mul(max_distance, max_distance, 0x800A47C0u);
        dist_sq = gfp_madd(x, x, dist_sq, 0x800A47C4u);
        dist_sq = gfp_madd(z, z, dist_sq, 0x800A47C8u);
        if (gfp_le(max_sq, dist_sq, 0x800A47CCu))
            return 1;
    }
    return MBFrustumCullSphere(x, y, z, object->radius);
}

/* 0x800AA794
 * Derive every projection term of the current view from the two full field
 * of view angles (radians).  The window size and viewport origin must already
 * be in the view (MBSetViewport). */
void MBViewComputeProjection(float hfov, float vfov)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    MBView *view = GPTR(MBView, GVAR(gaddr, G_MB_CUR_VIEW));
    float half_h = hfov * 0.5f;
    float half_v;
    float c, t, cot;

    GVAR(uint32_t, G_MB_CLIP_STATE + 8) = 0;
    GVAR(uint32_t, G_MB_CLIP_STATE + 0xC) = 0;
    view->hfov = hfov;

    c = gdl_cosf(half_h);
    t = gdl_sinf(half_h) / c;
    cot = 1.0f / t;
    half_v = vfov * 0.5f;
    view->cos_h = c;
    view->vfov = vfov;
    view->tan_h = t;
    view->cot_h = cot;

    c = gdl_cosf(half_v);
    t = gdl_sinf(half_v) / c;
    cot = 1.0f / t;
    view->cos_v = c;
    view->xcenter = view->vp_left + view->w * 0.5f;
    view->ycenter = view->vp_bottom + view->h * 0.5f;
    view->xscale = view->w * 0.5f * view->cot_h;
    view->tan_v = t;
    view->cot_v = cot;
    view->yscale = view->h * 0.5f * cot;

    /* the copies used by the assembly mesh path are computed again, as cos / sin */
    half_h = hfov * 0.5f;
    c = gdl_cosf(half_h);
    view->cot_h_mesh = c / gdl_sinf(half_h);
    c = gdl_cosf(half_v);
    view->cot_v_mesh = c / gdl_sinf(half_v);
    view->one = 1.0f;
    *(uint32_t *)view->pad_128 = 0;
    view->wscale_mesh = view->wscale;
    view->ycenter_mesh = view->vp_bottom + view->h * 0.5f;
    view->halfw = view->w * 0.5f;
    view->halfh = view->h * 0.5f;
    view->xcenter_mesh = view->w * 0.5f; /* without vp_left, unlike xcenter */

    gdl_call_i4(FN_MB_ASM_CTX_SYNC_VIEW, 0, 0, 0, 0);
}

/* 0x800AA938
 * Set the field of view from one angle.  A positive angle is the horizontal
 * field of view; the vertical one follows from the window height relative to
 * a 4:3 screen.  A negative angle gives the horizontal field of view as its
 * magnitude and derives the vertical one from the frame-buffer aspect. */
void MBSetFov(float fov)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    const MBView *view = GPTR(const MBView, GVAR(gaddr, G_MB_CUR_VIEW));
    float aspect = view->h / (float)GVAR(int32_t, G_SCREEN_H) * 0.75f;
    float hfov, tan_v;

    if (0.0f < fov) {
        hfov = fov;
        tan_v = aspect * gdl_call_f1(FN_TANF, hfov * 0.5f);
    } else {
        float t;
        hfov = -fov;
        t = gdl_call_f1(FN_TANF, hfov * 0.5f);
        tan_v = (float)GVAR(int32_t, G_SCREEN_H) / (float)GVAR(int32_t, G_SCREEN_W) * t;
    }
    {
        float half_v = gdl_atanf(tan_v);
        MBViewComputeProjection(hfov, half_v + half_v);
    }
}
