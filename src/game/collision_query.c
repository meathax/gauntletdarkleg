/* World collision queries: entry points that set up one kind of trace and
 * call the common routine (CollTrace, 0x80077074, collision_trace.c); the flash state
 * stepper that sits between the effect API and the collision code. */
#include "gdl_fp.h"
#include "collision.h"
#include "math/gdl_math.h"
#include "math/gdl_fpx.h"

static uint32_t coll_trace(gaddr from, gaddr to, gaddr result, uint32_t flags, uint32_t radius_bits, uint32_t kind)
{
    return (uint32_t)CollTrace(from, to, result, flags, gdl_bits_float(radius_bits), (int32_t)kind);
}

/* Copy the vector at +0x24 of the shared result to *out after a hit, clear it after a miss. */
static void coll_copy_hit_vector(gaddr out, uint32_t hit)
{
    if (out == 0)
        return;
    if (hit == 0) {
        GVAR(uint32_t, out) = 0;
        GVAR(uint32_t, out + 4) = 0;
        GVAR(uint32_t, out + 8) = 0;
    } else {
        GVAR(float, out) = GVAR(float, G_COLL_RESULT + 0x24);
        GVAR(float, out + 4) = GVAR(float, G_COLL_RESULT + 0x28);
        GVAR(float, out + 8) = GVAR(float, G_COLL_RESULT + 0x2C);
    }
}

/* 0x80077900
 * Vertical probe at pos: a trace from pos.y + from_dy down (or up) to
 * pos.y + to_dy with the given radius against surfaces whose normal.y is at
 * least 0.5 (floors).  `result` (0 = the default buffer) receives the hit;
 * its word +0x34 is cleared first.  with_objects adds bit 0x10 to the trace
 * mask.  Returns the result of the trace. */
int32_t CollProbeVertical(gaddr pos, gaddr result, float radius, float from_dy, float to_dy, int32_t with_objects, uint32_t kind)
{
    gaddr mark = gdl_guest_stack_save(); /* the two vectors are released on return: callers loop over this */
    gaddr from = gdl_guest_alloca(16), to = gdl_guest_alloca(16);
    const float *p = GPTR(float, pos);
    int32_t hit;
    float *f = GPTR(float, from), *t = GPTR(float, to);
    float y, ty;
    FX_DECL(fx);

    if (result == 0)
        result = G_COLL_PROBE_RESULT;
    GVAR(uint32_t, result + 0x34) = 0;
    f[0] = p[0];
    y = p[1];
    f[1] = y;
    f[2] = p[2];
    t[0] = p[0];
    y = FX_ADD(fx, 0x80077948u, y, from_dy);
    ty = p[1];
    t[1] = ty;
    ty = FX_ADD(fx, 0x80077964u, ty, to_dy);
    GVAR(int32_t, G_COLL_TRACE_MASK) = 7; /* stored after both additions */
    f[1] = y;
    t[2] = p[2];
    t[1] = ty;
    if (with_objects != 0)
        GVAR(int32_t, G_COLL_TRACE_MASK) = 0x17;
    GVAR(float, G_COLL_TRACE_MIN_NY) = 0.5f;
    GVAR(float, G_COLL_TRACE_MAX_NY) = 2.0f;
    FX_SYNC(fx);
    hit = (int32_t)coll_trace(from, to, result, 0x23C, gdl_fbits(radius), kind);
    gdl_guest_stack_restore(mark);
    return hit;
}

/* 0x800779D0
 * Height of the floor under pos: a probe from 4 above to 10 below pos with
 * objects included.  Returns the hit height (word +0x28 of the default probe
 * result), or `fallback` when nothing is hit. */
float CollFloorHeight(gaddr pos, float fallback, float radius, uint32_t kind)
{
    if (CollProbeVertical(pos, 0, radius, 4.0f, -10.0f, 1, kind) == 0)
        return fallback;
    return GVAR(float, G_COLL_PROBE_RESULT + 0x28);
}

/* 0x80077A28
 * Trace against steep surfaces only (normal.y within +-0.866) with radius
 * 0.1.  Returns 1 on a hit; *out (optional) receives the vector at +0x24 of
 * the result, or zeros after a miss. */
int32_t CollTraceWalls(gaddr from, gaddr to, gaddr out, uint32_t kind)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    uint32_t hit;

    GVAR(int32_t, G_COLL_TRACE_MASK) = 0x20;
    if (out != 0)
        GVAR(int32_t, G_COLL_TRACE_MASK) = 0x22;
    GVAR(float, G_COLL_TRACE_MIN_NY) = gdl_bits_float(0xBF5DB22Du); /* -0.866 */
    GVAR(float, G_COLL_TRACE_MAX_NY) = gdl_bits_float(0x3F5DB22Du);
    hit = coll_trace(from, to, G_COLL_RESULT, 1, 0x3DCCCCCDu /* 0.1 */, kind);
    coll_copy_hit_vector(out, hit);
    return hit != 0;
}

/* 0x80077AF0
 * Trace of a moving body (flags 0x13A, kind 1) against steep surfaces.
 * Returns the result of the trace. */
int32_t CollTraceMove1(gaddr from, gaddr to, gaddr out, uint32_t radius_bits)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    uint32_t hit;

    GVAR(int32_t, G_COLL_TRACE_MASK) = 7;
    GVAR(float, G_COLL_TRACE_MIN_NY) = gdl_bits_float(0xBF5DB22Du);
    GVAR(float, G_COLL_TRACE_MAX_NY) = gdl_bits_float(0x3F5DB22Du);
    hit = coll_trace(from, to, G_COLL_RESULT, 0x13A, radius_bits, 1);
    coll_copy_hit_vector(out, hit);
    return (int32_t)hit;
}

/* 0x80077BA0
 * As CollTraceMove1 with kind 2. */
int32_t CollTraceMove2(gaddr from, gaddr to, gaddr out, uint32_t radius_bits)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    uint32_t hit;

    GVAR(int32_t, G_COLL_TRACE_MASK) = 7;
    GVAR(float, G_COLL_TRACE_MIN_NY) = gdl_bits_float(0xBF5DB22Du);
    GVAR(float, G_COLL_TRACE_MAX_NY) = gdl_bits_float(0x3F5DB22Du);
    hit = coll_trace(from, to, G_COLL_RESULT, 0x13A, radius_bits, 2);
    coll_copy_hit_vector(out, hit);
    return (int32_t)hit;
}

/* 0x80077DA8
 * Trace against every surface (no slope limit), flags 0x23E, kind 4. */
int32_t CollTraceAll(gaddr from, gaddr to, gaddr out, uint32_t radius_bits)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    uint32_t hit;

    GVAR(int32_t, G_COLL_TRACE_MASK) = 7;
    GVAR(float, G_COLL_TRACE_MIN_NY) = -2.0f;
    GVAR(float, G_COLL_TRACE_MAX_NY) = 2.0f;
    hit = coll_trace(from, to, G_COLL_RESULT, 0x23E, radius_bits, 4);
    coll_copy_hit_vector(out, hit);
    return (int32_t)hit;
}

/* 0x80077E50
 * Trace used by the camera collision debug display: every surface, radius
 * 0.1, result in its own buffer.  Returns 1 on a hit. */
int32_t CollTraceCameraDebug(gaddr from, gaddr to)
{
    GVAR(int32_t, G_COLL_TRACE_MASK) = 3;
    GVAR(float, G_COLL_TRACE_MIN_NY) = -2.0f;
    GVAR(float, G_COLL_TRACE_MAX_NY) = 2.0f;
    return coll_trace(from, to, G_COLL_DEBUG_RESULT, 0x3E, 0x3DCCCCCDu, 0) != 0;
}

/* 0x80079418
 * Does the current trace (G_COLL_TRACE_FROM to G_COLL_TRACE_TO) pass down
 * through a collision triangle?  Both ends are taken into the frame of the
 * triangle (origin at its first corner, +Y along its normal).  The trace
 * must start on or above the plane, must not rise, and its ends must not be
 * strictly on the same side.  The crossing point is found by the ratio of
 * the two heights (when the trace is longer than 0.01 in the plane) and
 * tested against the three edges.  On a hit the crossing point, in world
 * coordinates, is written to *hit (optional).  Returns 1 on a hit. */
int32_t CollTraceCrossesTri(const CollTri *tri, gaddr hit)
{
    GDL_SAVED_OWN(0x000F0000u); /* raw SW/LW: s0 s1 s2 s3 (saved_width_own.py) */
    FX_DECL(fx);
    const float *from = GPTR(float, G_COLL_TRACE_FROM);
    const float *to = GPTR(float, G_COLL_TRACE_TO);
    float rel[3], a[3], b[3];
    float ya, yb, dx, dz, x, z, x1, z1, x2, z2, side;

    rel[0] = FX_SUB(fx, 0x80079448u, from[0], tri->origin[0]);
    rel[1] = FX_SUB(fx, 0x8007945Cu, from[1], tri->origin[1]);
    rel[2] = FX_SUB(fx, 0x80079474u, from[2], tri->origin[2]);
    FX_SYNC(fx);
    VecAlignFromNormal(rel, a, tri->normal, tri->k);
    if (FX_LT(fx, 0x8007949Cu, a[1], 0.0f))
        FX_RETURN(fx, 0);
    rel[0] = FX_SUB(fx, 0x800794B4u, to[0], tri->origin[0]);
    rel[1] = FX_SUB(fx, 0x800794C8u, to[1], tri->origin[1]);
    rel[2] = FX_SUB(fx, 0x800794D8u, to[2], tri->origin[2]);
    FX_SYNC(fx);
    VecAlignFromNormal(rel, b, tri->normal, tri->k);
    ya = a[1];
    yb = b[1];
    if (FX_LT(fx, 0x800794FCu, ya, yb))
        FX_RETURN(fx, 0);
    if (FX_LT(fx, 0x80079508u, 0.0f, ya) && FX_LT(fx, 0x80079514u, 0.0f, yb))
        FX_RETURN(fx, 0);
    if (FX_LT(fx, 0x80079520u, ya, 0.0f) && FX_LT(fx, 0x8007952Cu, yb, 0.0f))
        FX_RETURN(fx, 0);
    dx = FX_SUB(fx, 0x80079540u, b[0], a[0]);
    dz = FX_SUB(fx, 0x8007954Cu, b[2], a[2]);
    FX_SYNC(fx);
    if (FX_LT(fx, 0x80079568u, gdl_bits_float(0x3C23D70Au), ApproxLength2D(dx, dz))) { /* 0.01 */
        float ha = FX_ABS(a[1]);
        float sum = FX_ADD(fx, 0x80079584u, ha, FX_ABS(b[1]));
        float t;

        if (FX_EQ(fx, 0x8007958Cu, sum, 0.0f))
            t = FX_MUL(fx, 0x800795A0u, ha, 1000.0f);
        else
            t = FX_DIV(fx, 0x80079594u, ha, sum);
        x = FX_MADD(fx, 0x800795ACu, dx, t, a[0]);
        z = FX_MADD(fx, 0x800795B4u, dz, t, a[2]);
    } else {
        x = a[0];
        z = a[2];
    }
    /* the edge tests (corners in 1/64 units); z2 is converted in the delay slot after the first test */
    z1 = FX_MUL(fx, 0x800795D4u, FX_CVT_S_W(fx, 0x800795D0u, (int32_t)tri->z1), 0.015625f);
    x1 = FX_MUL(fx, 0x800795E4u, FX_CVT_S_W(fx, 0x800795E0u, (int32_t)tri->x1), 0.015625f);
    side = FX_MSUB(fx, 0x800795F4u, x1, z, FX_MUL(fx, 0x800795E8u, z1, x));
    x2 = FX_MUL(fx, 0x80079600u, FX_CVT_S_W(fx, 0x800795FCu, (int32_t)tri->x2), 0.015625f);
    {
        int out = FX_LT(fx, 0x80079608u, 0.0f, side);

        z2 = FX_MUL(fx, 0x80079618u, FX_CVT_S_W(fx, 0x80079610u, (int32_t)tri->z2), 0.015625f);
        if (out)
            FX_RETURN(fx, 0);
    }
    {
        float u = FX_SUB(fx, 0x8007961Cu, x, x1);
        float ez = FX_SUB(fx, 0x80079620u, z2, z1);
        float v = FX_SUB(fx, 0x80079624u, z, z1);
        float c = FX_MUL(fx, 0x80079628u, ez, u);

        side = FX_MSUB(fx, 0x80079630u, FX_SUB(fx, 0x8007962Cu, x2, x1), v, c);
    }
    if (FX_LT(fx, 0x80079634u, 0.0f, side))
        FX_RETURN(fx, 0);
    {
        float u = FX_SUB(fx, 0x80079640u, x, x2);
        float v = FX_SUB(fx, 0x80079644u, z, z2);
        float c = FX_MUL(fx, 0x8007964Cu, -z2, u);

        side = FX_MSUB(fx, 0x80079654u, -x2, v, c);
    }
    if (FX_LT(fx, 0x80079658u, 0.0f, side))
        FX_RETURN(fx, 0);
    if (hit != 0) {
        float *out = GPTR(float, hit);
        FX_SYNC(fx);
        VecAlignToNormal(x, 0.0f, z, out, tri->normal, tri->k);
        out[0] = FX_ADD(fx, 0x80079694u, out[0], tri->origin[0]);
        out[1] = FX_ADD(fx, 0x800796A4u, out[1], tri->origin[1]);
        out[2] = FX_ADD(fx, 0x800796B4u, out[2], tri->origin[2]);
    }
    FX_RETURN(fx, 1);
}

/* ---- flash ---- */

#define FN_MB_NODE_SET_TEX_OVERRIDE 0x800AC53Cu /* (node, sel, tex_override, recurse) */
#define FN_MB_NODE_SET_BRIGHTNESS 0x800AC5F8u   /* (node, brightness, recurse) */
#define G_FLASH_BASE_A 0x8021CF98u /* int: a base that selects override -3 instead of -4 */
#define G_FLASH_BASE_B 0x8021CF90u /* int: second such base */
#define G_FIELDS_THIS_FRAME 0x8021CC98u /* int */

/* 0x800763EC
 * Show the current step of a flash on a node tree: the texture override
 * base + phase and the brightness of the flash, or no override when the
 * flash is idle.  While the tree is updated, flag 0x10 is set on `guard`
 * (optional node). */
void FlashApplyToNode(const FlashState *s, gaddr node, gaddr guard)
{
    GDL_SAVED_OWN(0x000F0000u); /* raw SW/LW: s0 s1 s2 s3 (saved_width_own.py) */
    uint32_t saved = 0;
    int32_t brightness;

    if (guard != 0) {
        saved = GVAR(uint32_t, guard + 4);
        GVAR(uint32_t, guard + 4) = saved | 0x10;
    }
    if (0.0f < s->period) {
        int32_t base = s->base;
        int32_t sel = -4;
        if (base == GVAR(int32_t, G_FLASH_BASE_A) || base == GVAR(int32_t, G_FLASH_BASE_B))
            sel = -3;
        gdl_call_i4(FN_MB_NODE_SET_TEX_OVERRIDE, node, (uint32_t)sel, (uint32_t)(s->base + (int32_t)s->phase), 1);
        brightness = (int32_t)s->level;
    } else {
        gdl_call_i4(FN_MB_NODE_SET_TEX_OVERRIDE, node, 0xFFFFFFFFu, 0, 1);
        brightness = 0;
    }
    gdl_call_i4(FN_MB_NODE_SET_BRIGHTNESS, node, (uint32_t)brightness, 1, 0);
    if (guard != 0)
        GVAR(uint32_t, guard + 4) = saved;
}

/* 0x800764DC
 * Advance a flash by the fields of this frame and show it on the node tree.
 * When the phase reaches the period the flash starts again if repeats are
 * left, otherwise it ends.  Returns 0 when the flash is idle (nothing is
 * touched), else 1. */
int32_t FlashEffectStep(FlashState *s, gaddr node, gaddr guard)
{
    int32_t fields;
    float period, phase, step;

    if (!(0.0f < s->period))
        return 0;
    fields = GVAR(int32_t, G_FIELDS_THIS_FRAME);
    step = (fields == 1 && GVAR(int32_t, 0x8021CC34u) == 1) ? 0.5f : (float)(fields >> 1);
    phase = s->rate * step + s->phase;
    period = s->period;
    s->phase = phase;
    if (period <= phase) {
        int32_t repeats = s->repeats;
        if (repeats == 0) {
            s->period = 0.0f;
        } else {
            s->phase = 0.0f;
            s->repeats = repeats - 1;
        }
    }
    FlashApplyToNode(s, node, guard);
    return 1;
}
