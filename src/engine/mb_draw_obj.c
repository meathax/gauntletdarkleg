/* MB renderer, mesh drawing: MBDrawMeshObject, the C path for one mesh object.  It sets the Glide colour/alpha
 * combine, blend, depth and fog state for the object from its flags, fills the mesh context (the object matrix scaled
 * by the view, the stream cursors, the shade routine and mode of the mesh type) and runs the stream walker of the mesh
 * type: the unclipped walkers when the view has no clip flag and the debug page is off, the clipped walkers
 * otherwise.  Afterwards the blend, alpha test, lod, depth and fog state the object changed is put back. */
#include <math.h>
#include "gdl_fp.h"
#include "mb_draw.h"
#include "gdl_guest_fp_ops.h" /* every FP instruction is reported at its raw PC (precise FP traps) */

#define U8(a) GVAR(uint8_t, (a))
#define U16(a) GVAR(uint16_t, (a))
#define S16(a) GVAR(int16_t, (a))
#define U32(a) GVAR(uint32_t, (a))
#define F32(a) GVAR(float, (a))

/* ---- Glide routines called through the bridge (the Glide 2 API of the game's build) ---- */
#define FN_GR_ALPHA_COMBINE 0x800FE798u     /* grAlphaCombine(function, factor, local, other, invert) */
#define FN_GR_COLOR_COMBINE 0x800FF360u     /* grColorCombine(function, factor, local, other, invert) */
#define FN_GR_CONSTANT_COLOR_VALUE 0x800FF668u /* grConstantColorValue(color) */
#define FN_GR_DEPTH_BIAS_LEVEL 0x800FF810u  /* grDepthBiasLevel(level) */
#define FN_GR_DEPTH_BUFFER_FUNCTION_ 0x800FF8A0u /* grDepthBufferFunction(function) */
#define FN_GR_DEPTH_MASK_ 0x800FFA10u       /* grDepthMask(enable) */
#define FN_GR_FOG_MODE_ 0x800FFBD0u         /* grFogMode(mode) */
#define FN_GR_ALPHA_BLEND_FUNCTION_ 0x800FE6A4u /* grAlphaBlendFunction(rgb_sf, rgb_df, alpha_sf, alpha_df) */
#define FN_GR_ALPHA_TEST_FUNCTION_ 0x800FEA4Cu  /* grAlphaTestFunction(function) */
#define FN_GR_ALPHA_TEST_REFERENCE_ 0x800FEAE8u /* grAlphaTestReferenceValue(value) */
#define FN_MB_DEBUG_BEFORE 0x800B0BBCu      /* debug page: shows the object (matrix, object record) */
#define FN_MB_DEBUG_HOOK 0x800B1084u        /* debug page: non-zero when the debug page took over the draw */
#define FN_LIB_SQRTF 0x801170E4u            /* library sqrtf, called when sqrt.s gives a NaN */

#define G_MB_DEBUG_REC 0x80157BACu          /* gaddr: debug record of the object (Glide state the draw used) */
#define G_MB_FOG_SAVED 0x8015729Cu          /* u32: fog mode of the frame */
#define G_MB_WALKER_UV_CLIP 0x80157E7Cu     /* gaddr: walker of type 7 with clipping */
#define G_MB_WALKER_UV 0x80157E78u          /* gaddr: walker of type 7 without clipping */
#define G_MB_DRAWN_SELECTOR 0x801571DCu     /* u32: set to 2 after a type 7 mesh */
#define G_MB_CLIP_ANY 0x80244F14u           /* u32: the view's clip flags (G_MB_CLIP_FLAGS) */
#define G_MB_LIGHT_TERMS 0x80244EA0u        /* float[]: shading terms of the frame (offset, scale) used by the colour set-up */
#define G_MB_ATEX_ROWS 0x8023FFA0u          /* float[4] rows (16 bytes): texture animation records by index */
#define G_MB_ATEX_NONE 0x8023FE60u          /* the animation record meaning none */

#define CTX() U32(G_MB_ASM_CTX)
#define VIEW() U32(G_MB_CUR_VIEW)
#define MESH_TYPE_COUNT 14

/* The shade and walker routines the mesh types install in the context. */
#define SHADE_BYTE_CMD 0x800B8408u
#define SHADE_CONST 0x800B8464u
#define SHADE_BYTE_AUX 0x800B8484u
#define SHADE_TYPE_E 0x800B84F4u
#define SHADE_TYPE_10 0x800B8694u
#define SHADE_LIT 0x800B86B0u
#define SHADE_TYPE_F 0x800B8728u

static void gr_call1(gaddr fn, uint32_t a)
{
    gdl_guest_regs r = { { a, 0, 0, 0 } };
    r.stack_words = 0;
    gdl_guest_call(fn, &r);
}

static void gr_call4(gaddr fn, uint32_t a, uint32_t b, uint32_t c, uint32_t d)
{
    gdl_guest_regs r = { { a, b, c, d } };
    r.stack_words = 0;
    gdl_guest_call(fn, &r);
}

/* grAlphaCombine / grColorCombine: five arguments, the last one on the stack. */
static void gr_combine(gaddr fn, uint32_t a, uint32_t b, uint32_t c, uint32_t d)
{
    gdl_guest_regs r = { { a, b, c, d } };
    r.stack[0] = 0;
    r.stack_words = 1;
    gdl_guest_call(fn, &r);
}

/* Call a walker routine through its address in the context table: one of the C walkers or a guest routine. */
static void call_walker(gaddr fn, gaddr ctx)
{
    MBMeshCtx *c = GPTR(MBMeshCtx, ctx);

    switch (fn) {
    case 0x800B6998u: MBMeshRunInlineUv(c); break;
    case 0x800B6BFCu: MBMeshRunInlineUvClip(c); break;
    default: gdl_call_i4(fn, ctx, 0, 0, 0); break;
    }
}

/* The type of the object after the two remaps: type 10 becomes E, types 2 and 3 become F. */
static int32_t remap_type(int32_t type)
{
    if (type == 10)
        return 14;
    if (type == 2)
        return 15;
    return type == 3 ? 15 : type;
}

/* Pack a colour intensity 1..255 into grey RGB (0xIIIIII); larger gives white, smaller black. */
static uint32_t grey(int32_t v)
{
    if (v <= 0)
        return 0;
    if (v < 256)
        return (uint32_t)v | ((uint32_t)v << 16) | ((uint32_t)v << 8);
    return 0xFFFFFFu;
}


/* The light terms of a lit mesh (types 2 and 3): the light selected for the object's position, taken into model space
 * with the matrix rows, normalised (and negated), and its strength.  Installs shade routine 0x800B86B0, mode 0.
 * The original has two copies (clipped path 0x800B5A88, unclipped 0x800B5E14); pc[] holds the raw PCs of one copy's
 * FP instructions in order.  MADD.S is a * b + c, product rounded first.  The stores sit where the original has them
 * (+0xCC in the delay slot after the NaN test; the three scaled terms after their three multiplies; +0xB4/+0xB0/+0xC0
 * after the strength product), so a trap leaves the context as the original leaves it. */
enum { LP_M1, LP_C4A, LP_C4, LP_M4, LP_C8A, LP_C8, LP_M7, LP_C8SQ, LP_CCA, LP_CC, LP_S1, LP_S, LP_SQRT, LP_NAN, LP_INV,
       LP_X4, LP_XC, LP_X8, LP_STR, LP_N };
static const uint32_t lit_pc_clip[LP_N] = { 0x800B5AA0u, 0x800B5AB0u, 0x800B5ABCu, 0x800B5AC8u, 0x800B5AD4u, 0x800B5AD8u,
    0x800B5AE4u, 0x800B5AECu, 0x800B5AF8u, 0x800B5B00u, 0x800B5B04u, 0x800B5B08u, 0x800B5B0Cu, 0x800B5B10u, 0x800B5B30u,
    0x800B5B3Cu, 0x800B5B44u, 0x800B5B50u, 0x800B5B70u };
static const uint32_t lit_pc_fast[LP_N] = { 0x800B5E2Cu, 0x800B5E3Cu, 0x800B5E48u, 0x800B5E54u, 0x800B5E60u, 0x800B5E64u,
    0x800B5E70u, 0x800B5E78u, 0x800B5E84u, 0x800B5E8Cu, 0x800B5E90u, 0x800B5E94u, 0x800B5E98u, 0x800B5E9Cu, 0x800B5EBCu,
    0x800B5EC8u, 0x800B5ED0u, 0x800B5ED8u, 0x800B5EF4u };
static void lit_setup(const float *m, gaddr ctx, const uint32_t *pc)
{
    gaddr light = MBLightSelect(m + 9);
    float l0 = F32(light + 0x28), l1 = F32(light + 0x2C), l2 = F32(light + 0x30);
    float t, c8, cc, c8sq, s, root, inv, x4, xc, x8, str;
    int ok;

    t = gfp_mul(m[1], l1, pc[LP_M1]);
    t = gfp_madd(m[0], l0, t, pc[LP_C4A]);
    F32(ctx + 0xC4) = gfp_madd(m[2], l2, t, pc[LP_C4]);
    t = gfp_mul(m[4], l1, pc[LP_M4]);
    t = gfp_madd(m[3], l0, t, pc[LP_C8A]);
    c8 = gfp_madd(m[5], l2, t, pc[LP_C8]);
    F32(ctx + 0xC8) = c8;
    t = gfp_mul(m[7], l1, pc[LP_M7]);
    c8sq = gfp_mul(c8, c8, pc[LP_C8SQ]);
    t = gfp_madd(m[6], l0, t, pc[LP_CCA]);
    cc = gfp_madd(m[8], l2, t, pc[LP_CC]);
    s = gfp_madd(F32(ctx + 0xC4), F32(ctx + 0xC4), c8sq, pc[LP_S1]);
    s = gfp_madd(cc, cc, s, pc[LP_S]);
    root = gfp_sqrt(s, pc[LP_SQRT]);
    ok = gfp_eq(root, root, pc[LP_NAN]);
    F32(ctx + 0xCC) = cc;
    if (!ok) /* sqrt.s gave a NaN (an operand of V masked): the library square root */
        root = gdl_call_f1(FN_LIB_SQRTF, s);
    inv = gfp_div(-1.0f, root, pc[LP_INV]);
    x4 = gfp_mul(F32(ctx + 0xC4), inv, pc[LP_X4]);
    xc = gfp_mul(F32(ctx + 0xCC), inv, pc[LP_XC]);
    x8 = gfp_mul(F32(ctx + 0xC8), inv, pc[LP_X8]);
    F32(ctx + 0xCC) = xc;
    F32(ctx + 0xC4) = x4;
    F32(ctx + 0xC8) = x8;
    str = gfp_mul(F32(ctx + 0xC0), F32(light + 0x38), pc[LP_STR]);
    U32(ctx + 0xB4) = SHADE_LIT;
    U32(ctx + 0xB0) = 0;
    F32(ctx + 0xC0) = str;
}

/* (float)shade_ofs + term: CVT.S.W then ADD.S at the raw PCs */
static float ofs_add(float term, int32_t shade_ofs, uint32_t pc_cvt, uint32_t pc_add)
{
    return gfp_add(term, gfp_cvt_s_w(shade_ofs, pc_cvt), pc_add);
}

/* 0x800B4E74
 * Draw one mesh object: `m` is its 3x4 matrix (nine rotation floats, then the position, with the view depth W at
 * index 11 for the colour fade), `obj` the mesh header (type at +0x1C, stream offsets at +0xC/+0x10/+0x14) and `inst`
 * the instance record (flags +4, alpha +2, colour +8, texture selector +0x28, lod bias +0xC, shade offset +0xE).
 * Returns 0.  An unknown mesh type loops forever in the unclipped path (as the original does) and is reported with
 * status code 0x81 in the clipped one. */
int32_t MBDrawMeshObject(const float *m, gaddr obj, gaddr inst)
{
    GDL_SAVED_OWN(0x40FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 fp (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(96), ctx, view, rec;
    uint32_t flags, color_a, s0 = 0, s7 = 0, ac0, ac1, ac2, cc_fn, cc_factor, cc_local, cc_other;
    int32_t type, shade_ofs;
    float w;
    int fast;

    U32(frame + 104) = inst; /* the original keeps its third argument in the caller's home slot */
    color_a = (uint32_t)(255 - S16(inst + 2)) << 24;
    if ((int32_t)U32(G_MB_DEBUG_PAGE) > 0)
        gdl_call_i4(FN_MB_DEBUG_BEFORE, gdl_guest(m), inst, inst, 0);
    ctx = CTX();
    type = (int32_t)U32(obj + 0x1C);
    U32(ctx + 0x9C) = U32(G_MB_MODEL_TEXTURES + ((uint32_t)U16(inst + 0x12) << 2));
    U32(ctx + 0xA8) = (uint32_t)(int32_t)S16(inst + 0x2C);
    flags = (U32(inst + 4) & 0x70B195C0u) | (U32(obj + 4) & 1u) | ((U32(obj + 4) >> 7) & 0x2Eu);
    U32(ctx + 0xAC) = U32(inst + 0x28);
    if ((int32_t)U32(ctx + 0xA8) < -1) { /* a node texture override: bind it */
        uint32_t sel = U32(inst + 0x28);

        rec = U32(G_MB_MODEL_TEXTURES + (((uint32_t)((int32_t)sel >> 16)) << 2)) + (sel & 0xFFFFu) * 0x50u;
        U32(ctx + 0xA0) = rec;
        if (rec != U32(G_MB_CUR_TEXTURE))
            MBSetTexture(rec);
        if ((int32_t)U32(ctx + 0xA8) == -3)
            type = remap_type(type);
    }
    if (flags & 8) { /* additive: the lit types become the unlit types */
        type = remap_type(type);
        U32(obj + 0x1C) = (uint32_t)type;
        U32(obj + 4) = U32(obj + 4) & 0xFFFFFBFFu;
    }
    shade_ofs = S16(inst + 0xE);
    w = m[11];
    {
        int32_t bias = S16(inst + 0xC);
        float fb = gfp_cvt_s_w(bias, 0x800B5040u);

        if (!gfp_eq(fb, 0.0f, 0x800B5044u) && !gfp_eq(w, 0.0f, 0x800B5050u))
            bias = gfp_trunc_w(gfp_div(gfp_mul(fb, F32(VIEW() + 0xCC), 0x800B5064u), w, 0x800B5068u), 0x800B506Cu);
        gr_call1(FN_GR_DEPTH_BIAS_LEVEL, (uint32_t)(int32_t)(int16_t)(uint16_t)(U16(VIEW() + 200) + (uint32_t)bias));
    }
    if (flags & 0x9120) { /* the flags choose the colour state */
        if (flags & 0x8000) {
            ac0 = 1; ac1 = 0; ac2 = 1; cc_fn = 1; cc_factor = 0; cc_local = 1; cc_other = 2;
            s0 = 0xFFFFFFFFu; s7 = 0xFFFFFFFFu;
        } else if (flags & 0x20) {
            ac0 = 1; ac1 = 0; ac2 = 1; cc_fn = 1; cc_factor = 0; cc_local = 1; cc_other = 2;
            s0 = 0xFF00FFFFu; s7 = 0xFF00FFFFu;
        } else if (flags & 0x100) {
            ac0 = 3; ac1 = 4; ac2 = 0; cc_fn = 3; cc_factor = 5; cc_local = 1; cc_other = 2;
            s0 = U32(inst + 8) | color_a; s7 = s0;
        } else {
            ac0 = 3; ac1 = 4; ac2 = 1; cc_fn = 3; cc_factor = 1; cc_local = 1; cc_other = 1;
            s0 = grey(gfp_trunc_w(ofs_add(F32(0x80244EB0u), shade_ofs, 0x800B5188u, 0x800B518Cu), 0x800B5198u)) | color_a; s7 = s0;
        }
    } else { /* the colour state of the mesh type */
        switch (type) {
        case 3:
            ac0 = 3; ac1 = 8; ac2 = 0; cc_fn = 2; cc_factor = 0; cc_local = 1; cc_other = 2;
            F32(ctx + 0xC0) = F32(G_MB_LIGHT_TERMS);
            F32(ctx + 0xD4) = ofs_add(F32(G_MB_LIGHT_TERMS + 4), shade_ofs, 0x800B53F0u, 0x800B53F4u);
            break;
        case 5:
        case 11:
            ac0 = 3; ac1 = 4; ac2 = 0; cc_fn = 3; cc_factor = 3; cc_local = 1; cc_other = 1;
            F32(ctx + 0xC0) = gfp_mul(F32(G_MB_LIGHT_TERMS + 8), gdl_bits_float(0x3B808081u), 0x800B5368u);
            F32(ctx + 0xD4) = ofs_add(F32(G_MB_LIGHT_TERMS + 12), shade_ofs, 0x800B5390u, 0x800B5394u);
            break;
        case 7:
            ac0 = 3; ac1 = 4; ac2 = 1; cc_fn = 4; cc_factor = 5; cc_local = 1; cc_other = 2;
        {
            float f7 = ofs_add(F32(G_MB_LIGHT_TERMS + 24), shade_ofs, 0x800B5250u, 0x800B5254u); /* the sum first, */

            s0 = (uint32_t)gfp_trunc_w(F32(G_MB_LIGHT_TERMS + 20), 0x800B525Cu);            /* then both truncations */
            s7 = grey(gfp_trunc_w(f7, 0x800B5264u));
        }
            break;
        case 9:
        case 12:
            ac0 = 3; ac1 = 4; ac2 = 1; cc_fn = 3; cc_factor = 1; cc_local = 1; cc_other = 1;
            s0 = (uint32_t)gfp_trunc_w(ofs_add(F32(G_MB_LIGHT_TERMS + 8), shade_ofs, 0x800B52D8u, 0x800B52DCu), 0x800B52E8u);
            break;
        case 14:
        case 15:
            ac0 = 3; ac1 = 4; ac2 = 1; cc_fn = 3; cc_factor = 1; cc_local = 1; cc_other = 1;
            s0 = (uint32_t)gfp_trunc_w(F32(G_MB_LIGHT_TERMS + 28), 0x800B5328u);
            break;
        default:
            ac0 = 3; ac1 = 4; ac2 = 0; cc_fn = 3; cc_factor = 3; cc_local = 1; cc_other = 1;
            F32(ctx + 0xC0) = F32(G_MB_LIGHT_TERMS);
            F32(ctx + 0xD4) = ofs_add(F32(G_MB_LIGHT_TERMS + 4), shade_ofs, 0x800B544Cu, 0x800B5450u);
            break;
        }
        if (flags & 0x100400) { /* a fade with the distance W: the alpha complement is replaced */
            float f;

            if (flags & 0x400) {
                f = gfp_mul(w, 16.0f, 0x800B548Cu);
                if (gfp_lt(f, 0.0f, 0x800B5494u))
                    f = 32.0f;
            } else {
                f = gfp_mul(gfp_sub(w, 5.0f, 0x800B54B8u), 16.0f, 0x800B54C4u);
                if (!gfp_le(0.0f, f, 0x800B54CCu))
                    f = 0.0f;
            }
            if (!gfp_le(f, 255.0f, 0x800B54DCu))
                f = 255.0f;
            color_a = (uint32_t)gfp_trunc_w(f, 0x800B54E4u) << 24;
        }
        s0 = grey((int32_t)s0) | color_a;
    }
    if (flags & 0x800000) {
        gr_call4(FN_GR_ALPHA_BLEND_FUNCTION_, 1, 4, 4, 0);
        gr_call1(FN_GR_FOG_MODE_, 0);
    }
    if (flags & 0x40000000) {
        gr_call4(FN_GR_ALPHA_BLEND_FUNCTION_, 2, 0, 4, 0);
        gr_call1(FN_GR_FOG_MODE_, 0);
    }
    if (flags & 0x20000000) {
        gr_call1(FN_GR_ALPHA_TEST_FUNCTION_, 4);
        gr_call1(FN_GR_ALPHA_TEST_REFERENCE_, 0x80);
        gr_call4(FN_GR_ALPHA_BLEND_FUNCTION_, 4, 0, 4, 0);
    }
    ctx = CTX();
    if (flags & 0x10000000) { /* texture animation record of the instance */
        gaddr row = G_MB_ATEX_ROWS + (uint32_t)U8(inst + 0x2E) * 16u;

        F32(ctx + 0x114) = F32(row);
        F32(ctx + 0x118) = F32(row + 8);
        F32(ctx + 0x10C) = F32(row + 4);
        U32(ctx + 0x11C) = 0;
        F32(ctx + 0x110) = F32(row + 12);
    } else {
        U32(ctx + 0x11C) = G_MB_ATEX_NONE;
    }
    view = VIEW();
    if (flags & 2) {
        U32(ctx + 0x144) = ((uint32_t)gfp_trunc_w(gfp_mul(gfp_sub(F32(view + 0xD8), 1.0f, 0x800B5648u), 4.0f, 0x800B5658u), 0x800B5664u) << 12) & 0x3F000u;
    } else if (flags & 4) {
        U32(ctx + 0x144) = ((uint32_t)gfp_trunc_w(gfp_madd(F32(view + 0xD8), 4.0f, 4.0f, 0x800B56A0u), 0x800B56A4u) << 12) & 0x3F000u;
    }
    if (flags & 0x40)
        gr_call1(FN_GR_DEPTH_BUFFER_FUNCTION_, 7);
    if ((flags & 0x80) || (flags & 0x10001) == 0x10001)
        gr_call1(FN_GR_DEPTH_MASK_, 0);
    if (flags & 0x200000)
        U32(ctx + 0x160) = U32(ctx + 0x160) & 0xFFFFFFF9u;
    if (flags & 0x20) {
        cc_fn = 1; cc_factor = 0; cc_local = 1; cc_other = 2;
        s0 = 0xFF00FFFFu;
        ac0 = 1; ac1 = 0; ac2 = 1;
    }
    gr_combine(FN_GR_ALPHA_COMBINE, ac0, ac1, ac2, 2);
    gr_combine(FN_GR_COLOR_COMBINE, cc_fn, cc_factor, cc_local, cc_other);
    gr_call1(FN_GR_CONSTANT_COLOR_VALUE, s0);
    if ((int32_t)U32(G_MB_DEBUG_PAGE) > 0) { /* the debug record keeps the state the draw set */
        U32(U32(G_MB_DEBUG_REC) + 32) = ac0;
        U32(U32(G_MB_DEBUG_REC) + 36) = ac1;
        U32(U32(G_MB_DEBUG_REC) + 40) = ac2;
        U32(U32(G_MB_DEBUG_REC) + 44) = 2;
        U32(U32(G_MB_DEBUG_REC) + 48) = 0;
        U32(U32(G_MB_DEBUG_REC) + 28) = 0;
        U32(U32(G_MB_DEBUG_REC) + 8) = cc_fn;
        U32(U32(G_MB_DEBUG_REC) + 12) = cc_factor;
        U32(U32(G_MB_DEBUG_REC) + 16) = cc_local;
        U32(U32(G_MB_DEBUG_REC) + 20) = cc_other;
        U32(U32(G_MB_DEBUG_REC) + 24) = 0;
        U32(U32(G_MB_DEBUG_REC) + 4) = 0;
        U32(U32(G_MB_DEBUG_REC) + 52) = s0;
    }
    ctx = CTX();
    U32(ctx + 0x0C) = obj + U32(obj + 0x14);
    U32(ctx + 0x94) = 0;
    U32(ctx + 0x7C) = gdl_guest(m);
    F32(ctx + 0x54) = m[2];
    F32(ctx + 0x60) = m[5];
    U32(ctx + 0xE4) = 2;
    F32(ctx + 0x78) = w;
    U32(ctx + 0x104) = 0;
    U32(ctx + 0xEC) = 0;
    U32(ctx + 0xF0) = 0;
    F32(ctx + 0x6C) = m[8];
    fast = U32(G_MB_CLIP_ANY) == 0 && (int32_t)U32(G_MB_DEBUG_PAGE) < 1;
    view = VIEW();
    if (fast) { /* the view scales of the unclipped path include the screen scale; its y scale is formed after m[9] * x */
        float fx = gfp_mul(F32(view + 300), F32(view + 228), 0x800B5C68u), fy, t9;

        F32(ctx + 0x4C) = gfp_mul(m[0], fx, 0x800B5C70u);
        F32(ctx + 0x58) = gfp_mul(m[3], fx, 0x800B5C84u);
        F32(ctx + 0x64) = gfp_mul(m[6], fx, 0x800B5C90u);
        t9 = gfp_mul(m[9], fx, 0x800B5C9Cu);
        fy = gfp_mul(F32(view + 304), F32(view + 232), 0x800B5CA0u);
        F32(ctx + 0x70) = t9;
        F32(ctx + 0x50) = gfp_mul(m[1], fy, 0x800B5CACu);
        F32(ctx + 0x5C) = gfp_mul(m[4], fy, 0x800B5CB8u);
        F32(ctx + 0x68) = gfp_mul(m[7], fy, 0x800B5CC4u);
        F32(ctx + 0x74) = gfp_mul(m[10], fy, 0x800B5CD0u);
    } else {
        float fx = F32(view + 228), fy = F32(view + 232);

        F32(ctx + 0x4C) = gfp_mul(m[0], fx, 0x800B588Cu);
        F32(ctx + 0x58) = gfp_mul(m[3], fx, 0x800B589Cu);
        F32(ctx + 0x64) = gfp_mul(m[6], fx, 0x800B58A8u);
        F32(ctx + 0x70) = gfp_mul(m[9], fx, 0x800B58B4u);
        F32(ctx + 0x50) = gfp_mul(m[1], fy, 0x800B58C0u);
        F32(ctx + 0x5C) = gfp_mul(m[4], fy, 0x800B58CCu);
        F32(ctx + 0x68) = gfp_mul(m[7], fy, 0x800B58D8u);
        F32(ctx + 0x74) = gfp_mul(m[10], fy, 0x800B58E4u);
    }
    ctx = CTX();
    if (fast) {
        switch (type) {
        case 2:
        case 3:
            lit_setup(m, CTX(), lit_pc_fast);
            MBMeshRunInline(GPTR(MBMeshCtx, CTX()));
            break;
        case 5:
        case 12:
            U32(ctx + 0xB4) = SHADE_BYTE_CMD;
            U32(ctx + 0xB0) = 0;
            MBMeshRunInline(GPTR(MBMeshCtx, ctx));
            break;
        case 7:
            MBWriteColor01(s7, s0);
            U32(ctx + 0xB0) = 1;
            call_walker(U32(G_MB_WALKER_UV), ctx);
            U32(G_MB_CUR_TEXTURE) = 0xFFFFFFFFu;
            U32(G_MB_DRAWN_SELECTOR) = 2;
            break;
        case 9:
            U32(ctx + 0x10) = obj + U32(obj + 0xC);
            U32(ctx + 0xB4) = SHADE_CONST;
            U32(ctx + 0xB0) = 0;
            MBMeshRunIndexed(GPTR(MBMeshCtx, ctx));
            break;
        case 10:
        case 11:
            U32(ctx + 0x10) = obj + U32(obj + 0xC);
            U32(ctx + 0xB4) = type == 10 ? SHADE_TYPE_10 : SHADE_BYTE_AUX;
            U32(ctx + 0xB0) = 0;
            U32(ctx + 0x14) = obj + U32(obj + 0x10);
            MBMeshRunIndexed(GPTR(MBMeshCtx, ctx));
            break;
        case 13:
            U32(ctx + 0xB0) = 4;
            MBMeshRunTypeD(GPTR(MBMeshCtx, ctx));
            break;
        case 14:
            U32(ctx + 0x10) = obj + U32(obj + 0xC);
            U32(ctx + 0xB4) = SHADE_TYPE_E;
            U32(ctx + 0xB0) = 3;
            U32(ctx + 0x14) = obj + U32(obj + 0x10);
            MBMeshRunIndexedE(GPTR(MBMeshCtx, ctx));
            break;
        case 15:
            U32(ctx + 0xB4) = SHADE_TYPE_F;
            U32(ctx + 0xB0) = 2;
            MBMeshRunInline(GPTR(MBMeshCtx, ctx));
            break;
        default:
            for (;;) { /* an unknown mesh type hangs the game here */
            }
        }
    } else {
        switch (type) {
        case 2:
        case 3:
            lit_setup(m, CTX(), lit_pc_clip);
            if ((int32_t)U32(G_MB_DEBUG_PAGE) < 1 || gdl_call_i4(FN_MB_DEBUG_HOOK, 0, 0, 0, 0) == 0)
                MBMeshRunInlineClip(GPTR(MBMeshCtx, CTX()));
            break;
        case 5:
        case 12:
            U32(ctx + 0xB4) = SHADE_BYTE_CMD;
            U32(ctx + 0xB0) = 0;
            if ((int32_t)U32(G_MB_DEBUG_PAGE) < 1 || gdl_call_i4(FN_MB_DEBUG_HOOK, 0, 0, 0, 0) == 0)
                MBMeshRunInlineClip(GPTR(MBMeshCtx, CTX()));
            break;
        case 7:
            MBWriteColor01(s7, s0);
            U32(ctx + 0xB0) = 1;
            if ((int32_t)U32(G_MB_DEBUG_PAGE) > 0 && gdl_call_i4(FN_MB_DEBUG_HOOK, 0, 0, 0, 0) != 0)
                break;
            call_walker(U32(G_MB_WALKER_UV_CLIP), ctx);
            U32(G_MB_CUR_TEXTURE) = 0xFFFFFFFFu;
            U32(G_MB_DRAWN_SELECTOR) = 2;
            break;
        case 9:
            U32(ctx + 0x10) = obj + U32(obj + 0xC);
            U32(ctx + 0xB4) = SHADE_CONST;
            U32(ctx + 0xB0) = 0;
            if ((int32_t)U32(G_MB_DEBUG_PAGE) < 1 || gdl_call_i4(FN_MB_DEBUG_HOOK, 0, 0, 0, 0) == 0)
                MBMeshRunIndexedClip(GPTR(MBMeshCtx, CTX()));
            break;
        case 10:
            U32(ctx + 0x10) = obj + U32(obj + 0xC);
            U32(ctx + 0xB4) = SHADE_TYPE_10;
            U32(ctx + 0xB0) = 0;
            U32(ctx + 0x14) = obj + U32(obj + 0x10);
            MBMeshRunIndexedClip(GPTR(MBMeshCtx, ctx));
            break;
        case 11:
            U32(ctx + 0x10) = obj + U32(obj + 0xC);
            U32(ctx + 0xB4) = SHADE_BYTE_AUX;
            U32(ctx + 0xB0) = 0;
            U32(ctx + 0x14) = obj + U32(obj + 0x10);
            if ((int32_t)U32(G_MB_DEBUG_PAGE) < 1 || gdl_call_i4(FN_MB_DEBUG_HOOK, 0, 0, 0, 0) == 0)
                MBMeshRunIndexedClip(GPTR(MBMeshCtx, CTX()));
            break;
        case 13:
            U32(ctx + 0xB0) = 4;
            if ((int32_t)U32(G_MB_DEBUG_PAGE) < 1 || gdl_call_i4(FN_MB_DEBUG_HOOK, 0, 0, 0, 0) == 0)
                MBMeshRunTypeDClip(GPTR(MBMeshCtx, CTX()));
            break;
        case 14:
            U32(ctx + 0x10) = obj + U32(obj + 0xC);
            U32(ctx + 0xB4) = SHADE_TYPE_E;
            U32(ctx + 0xB0) = 3;
            U32(ctx + 0x14) = obj + U32(obj + 0x10);
            MBMeshRunIndexedEClip(GPTR(MBMeshCtx, ctx));
            break;
        case 15:
            U32(ctx + 0xB4) = SHADE_TYPE_F;
            U32(ctx + 0xB0) = 2;
            if ((int32_t)U32(G_MB_DEBUG_PAGE) < 1 || gdl_call_i4(FN_MB_DEBUG_HOOK, 0, 0, 0, 0) == 0)
                MBMeshRunInlineClip(GPTR(MBMeshCtx, CTX()));
            break;
        default:
            MBDrawStatusCode(0x81, 0);
            break;
        }
    }
    /* put the state back */
    if (flags & 0x40800000) {
        gr_call4(FN_GR_ALPHA_BLEND_FUNCTION_, 1, 5, 4, 0);
        gr_call1(FN_GR_FOG_MODE_, U32(G_MB_FOG_SAVED));
    }
    if (flags & 0x20000000) {
        gr_call1(FN_GR_ALPHA_TEST_FUNCTION_, 7);
        gr_call4(FN_GR_ALPHA_BLEND_FUNCTION_, 1, 5, 4, 0);
    }
    if (flags & 6) {
        MBSetLodBias(F32(VIEW() + 0xD8));
    }
    if (flags & 0x40)
        gr_call1(FN_GR_DEPTH_BUFFER_FUNCTION_, U32(VIEW() + 0xD0));
    if ((flags & 0x80) || (flags & 0x10001) == 0x10001)
        gr_call1(FN_GR_DEPTH_MASK_, 1);
    if (flags & 0x200000)
        U32(CTX() + 0x160) = U32(CTX() + 0x160) | 6u;
    gdl_guest_frame_release();
    return 0;
}
