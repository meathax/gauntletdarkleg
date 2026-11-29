/* Module "item_effects" (0x800408C0 .. 0x8004444C): items met by traces,
 * players, creatures and damage.  See item_effects.h. */
#include <math.h>
#include "gdl_fp.h"
#include "game/world.h" /* world module called as C (harness owner round 5) */
#include "game/item_effects.h"
#include "game/texmod.h" /* TexmodSpecialsTick (harness owner round 5) */
#include "game/gdl_game.h"
#include "game/collision.h"
#include "game/effects.h"
#include "game/anim.h"
#include "game/player.h"
#include "engine/gdl_engine.h"
#include "engine/mb_tree.h"
#include "math/gdl_math.h"
#include "libm/gdl_libm.h"
#include "libc/gdl_libc.h"
#include "game/frame_misc.h"
#include "game/level_logic.h"
#include "game/pickups_hud.h"
#include "ui/text.h"
#include "engine/mb_assets.h"
#include "engine/mb_core.h"
#define GDL_FP_OPS_CAUSE_MASK (GDL_FP_INVALID | GDL_FP_DIVZERO | GDL_FP_OVERFLOW)
#include "gdl_guest_fp_ops.h"

#define I32(a) GVAR(int32_t, a)
#define U32(a) GVAR(uint32_t, a)
#define I16(a) GVAR(int16_t, a)
#define F32(a) GVAR(float, a)
#define AT_I32(base, off) GVAR(int32_t, (base) + (off))
#define AT_U32(base, off) GVAR(uint32_t, (base) + (off))
#define AT_I16(base, off) GVAR(int16_t, (base) + (off))
#define AT_U16(base, off) GVAR(uint16_t, (base) + (off))
#define AT_I8(base, off) GVAR(int8_t, (base) + (off))
#define AT_U8(base, off) GVAR(uint8_t, (base) + (off))
#define AT_F32(base, off) GVAR(float, (base) + (off))

/* Precise FP (the contract of src/include/gdl_guest_fp_ops.h, interpreter default mode: V, Z and O).  The game runs
 * with the Invalid, Divide-by-zero and Overflow traps enabled: every FP instruction of ItemTraceDist, ItemDamage and
 * SoundSlotStart is written as one helper call naming its raw PC, in the raw order, so a trap happens at the same
 * instruction with the same memory.  As in the verifier's default mode, a NaN operand of an arithmetic instruction
 * raises Invalid (the host raises nothing for a quiet NaN); ABS.S / NEG.S raise no event (a NaN only accrues V). */
static inline uint32_t ie_nan(float a, float b, float c)
{
    return (gfp_isnan(a) || gfp_isnan(b) || gfp_isnan(c)) ? GDL_FP_INVALID : 0u;
}
static inline float ie_arith(float (*op)(float, float), float a, float b, uint32_t pc)
{
    uint32_t c = ie_nan(a, b, 0.0f);
    const float r = gfp_host(op, a, b, &c);
    gfp_report(c, pc);
    return r;
}
static inline float ie_add(float a, float b, uint32_t pc) { return ie_arith(gfp_h_add, a, b, pc); }
static inline float ie_sub(float a, float b, uint32_t pc) { return ie_arith(gfp_h_sub, a, b, pc); }
static inline float ie_mul(float a, float b, uint32_t pc) { return ie_arith(gfp_h_mul, a, b, pc); }
/* MADD.S fd = a * b + c, MSUB.S fd = a * b - c: the product rounded first, one event for both steps */
static inline float ie_madd(float a, float b, float c, uint32_t pc)
{
    uint32_t k = ie_nan(a, b, c);
    const float r = gfp_host(gfp_h_add, gfp_host(gfp_h_mul, a, b, &k), c, &k);
    gfp_report(k, pc);
    return r;
}
static inline float ie_msub(float a, float b, float c, uint32_t pc)
{
    uint32_t k = ie_nan(a, b, c);
    const float r = gfp_host(gfp_h_sub, gfp_host(gfp_h_mul, a, b, &k), c, &k);
    gfp_report(k, pc);
    return r;
}

static inline float fbits(uint32_t u) { return gdl_bits_float(u); }
static inline gaddr item_addr(int32_t index) { return U32(G_ITEMS) + (uint32_t)index * ITEM_STRIDE; }
static inline const ItemDef *item_def(gaddr item) { return ItemDefAt(ItemAt(item)->def); }

/* missiles_8008b014(event, player, position): the game-event / effect dispatcher */
static int32_t missile_event(int32_t event, int32_t player, gaddr pos)
{
    return (int32_t)gdl_call_i4(FN_IE_MISSILE, (uint32_t)event, (uint32_t)player, pos, 0);
}

/* 0x800408C0
 * Trace the segment from -> to (swept by radius) against the collision
 * triangles of a mesh item (IT_TRI_BASE / IT_TRI_COUNT), in the space of the
 * item node's matrix.  Returns the hit distance (< 0: no hit); on a hit the
 * point and the triangle normal are given back in world space when asked.
 * Every FP instruction is reported at its raw PC (precise FP, see ie_arith). */
float ItemTraceMesh(gaddr item, const float *from, const float *to, float radius, float *hit, float *normal)
{
    GDL_SAVED_OWN(0x003F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 (saved_width_own.py) */
    Item *it = ItemAt(item);
    const float *m = GPTR(const float, it->node + 0x3C); /* the node's world matrix */
    gaddr tri_out = gdl_guest_alloca(16), hit_out = gdl_guest_alloca(16);
    float lo_y, hi_y, result;
    int32_t stamp;

    if (IT_TRI_BASE(it) < 0)
        gdl_call_i4(FN_FATAL_ERROR_I, STR_COL_OBJECT_IDX, 0, 0, 0);
    if (gfp_lt(from[1], to[1], 0x80040928u)) {
        lo_y = ie_sub(from[1], radius, 0x80040934u);
        hi_y = ie_add(to[1], radius, 0x8004093Cu);
    } else {
        lo_y = ie_sub(to[1], radius, 0x80040930u);
        hi_y = ie_add(from[1], radius, 0x80040940u);
    }
    stamp = I32(G_COLL_STAMP) + 1;
    I32(G_COLL_STAMP) = stamp;
    if (stamp >= 0x100)
        I32(G_COLL_STAMP) = 1;
    U32(G_COLL_TRACE_MASK) = 0;
    GVAR(uint8_t, G_COLL_MARK) = GVAR(uint8_t, G_COLL_STAMP);
    MatInverseTransformPoint(from, GPTR(float, G_COLL_TRACE_FROM), m);
    MatInverseTransformPoint(to, GPTR(float, G_COLL_TRACE_TO), m);
    {
        /* the height window of the triangles, in 1/64 units of the item space; the normal limits are stored
         * between the multiplies, as the original does */
        float l = ie_sub(lo_y, m[10], 0x800409B8u), h = ie_sub(hi_y, m[10], 0x800409CCu);
        int16_t lo, hi;
        l = ie_mul(l, m[4], 0x800409D0u);
        h = ie_mul(h, m[4], 0x800409E4u);
        F32(G_COLL_TRACE_MIN_NY) = -0.5f;
        l = ie_mul(l, 64.0f, 0x800409F4u);
        F32(G_COLL_TRACE_MAX_NY) = 2.0f;
        h = ie_mul(h, 64.0f, 0x80040A08u);
        lo = (int16_t)gfp_trunc_w(l, 0x80040A0Cu);
        hi = (int16_t)gfp_trunc_w(h, 0x80040A20u);
        result = CollTraceTriList(IT_TRI_BASE(it), IT_TRI_COUNT(it), radius, tri_out, 0, hit_out, lo, hi, 0);
    }
    if (gfp_le(0.0f, result, 0x80040A40u)) {
        if (normal != 0)
            MatRotateVec(GPTR(const float, GVAR(gaddr, tri_out) + 8), normal, m);
        if (hit != 0)
            MatTransformPoint(GPTR(const float, hit_out), hit, m);
    }
    return result;
}

/* 0x80040AAC
 * Index of an item that blocks the segment from -> to: barrels (class 2,
 * subtype 0x2B, not yet broken) and class-10 decorations other than
 * subtypes 0x28, 0x31, 0x33..0x35 (0x29 only while it still stands).  With a
 * target, an item farther (2D) from `from` than the target does not count.
 * The first blocking item found is kept: the distance it is compared with
 * stays 0 (an original slip; later items never replace it).  With `first`
 * the search stops there.  -1: nothing blocks. */
int32_t ItemLineBlocker(const float *from, const float *to, const float *target, float radius, int32_t first)
{
    GDL_SAVED_OWN(0x40FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 fp (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(0x78);
    float *d = GPTR(float, frame + 0x20); /* also the output vector of the segment test */
    float best = 0.0f, limit;
    int32_t found = -1, i;

    if (target != 0) {
        d[1] = 0.0f;
        d[0] = target[0] - from[0];
        d[2] = target[2] - from[2];
        limit = ApproxLength2D(d[0], d[2]);
    } else {
        limit = fbits(0x6258D727u); /* 1e21 */
    }
    for (i = 0; i < I32(G_ITEM_COUNT); i++) {
        gaddr a = item_addr(i);
        Item *it = ItemAt(a);
        const ItemDef *def;
        int32_t blocks;

        if ((int16_t)it->flags == -1)
            continue;
        def = ItemDefAt(it->def);
        if (def->type == 2) {
            if (def->subtype != 0x2B)
                continue;
            if (ITEM_STATE(it) == 2)
                continue;
        } else if (def->type == 10) {
            uint32_t k = (uint32_t)def->subtype - 0x28u;
            if (k < 14u) {
                if (k == 0 || k == 9 || k == 11 || k == 12 || k == 13) /* 0x28, 0x31, 0x33, 0x34, 0x35 */
                    continue;
                if (k == 1 && (it->strength <= 0 || it->u.gen.stage <= 0))
                    continue;
            }
        } else {
            continue;
        }
        def = ItemDefAt(it->def);
        if (DEF_SHAPE(def) == 4) {
            float r = ItemTraceMesh(a, from, to, radius, 0, 0);
            blocks = !((float)(int32_t)r < 0.0f);
        } else {
            gdl_guest_regs g = { { a + 0x48, gdl_guest(from), gdl_guest(to), frame + 0x20 } };
            g.stack[0] = gdl_fbits(def->size_x + radius);
            g.stack[1] = gdl_fbits(ItemDefAt(it->def)->size_z + radius);
            g.stack[2] = 0;
            g.stack_words = 3;
            gdl_guest_call(FN_IE_SEGMENT_HITS, &g);
            blocks = (int32_t)g.v0;
        }
        if (blocks != 0) {
            float dist;
            d[0] = ITEM_BASE_POS(it)[0] - from[0];
            d[1] = 0.0f;
            d[2] = ITEM_BASE_POS(it)[2] - from[2];
            dist = ApproxLength2D(d[0], d[2]);
            if (found >= 0 && best <= dist)
                continue;
            if (limit < dist)
                continue;
            found = i;
        }
        if (found < 0)
            continue;
        if (first != 0)
            break;
    }
    gdl_guest_frame_release();
    return found;
}

/* box test of 0x80040D38: the projection of (x, z) on the item's x axis (matrix[0], matrix[2]) or z axis (matrix[6],
 * matrix[8]), as the original computes it: the z product first, then the limit (the definition's half extent plus the
 * radius), then the x product added (one MADD.S); pcs are the MUL.S, ADD.S and MADD.S */
static float box_proj(const Item *it, int axis, float x, float z, const ItemDef *def, float radius, float *limit,
                      uint32_t pc_mul, uint32_t pc_add, uint32_t pc_madd)
{
    const float p = ie_mul(z, it->matrix[axis + 2], pc_mul);
    *limit = ie_add(axis ? DEF_BOX_B(def) : DEF_BOX_A(def), radius, pc_add);
    return ie_madd(x, it->matrix[axis], p, pc_madd);
}

/* 0x80040D38
 * Distance at which the segment from -> to (swept by radius) meets an item,
 * or -1 when it does not: only active, shown items whose class allows a hit
 * now (open chests, standing barrels and generators, closed doors ...); the
 * hit volume is the definition's shape (cylinder, sphere, box, mesh).  The
 * distance is measured in the ground plane from the item's base minus its
 * radius.  When asked, `hit` receives the point where the moving body stops:
 * `to` for triggers, posts and transporters, otherwise `to` pushed out of a
 * box face or mesh surface, or `from` moved along the item's side.
 * Every FP instruction is reported at its raw PC (precise FP, see ie_arith). */
float ItemTraceDist(gaddr item, const float *from, const float *to, float *hit, float radius)
{
    GDL_SAVED_OWN(0x007F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 (saved_width_own.py) */
    Item *it = ItemAt(item);
    const ItemDef *def;
    int32_t shape, ok = 1, inside;
    float size, reach, dist, lim, base[3], d[3], dir_a[3], dir_b[3], mesh_hit[3], mesh_n[3];

    if ((int16_t)it->flags == -1)
        return -1.0f;
    if (it->flags & 0x100)
        return -1.0f;
    def = ItemDefAt(it->def);
    if (def->type == -1)
        return -1.0f;
    if (ITEM_HIDDEN(it) != 0)
        return -1.0f;
    shape = DEF_SHAPE(def);
    size = def->size_x;
    if (shape == 0)
        return -1.0f;
    if ((it->flags & 0x4040) == 0)
        return -1.0f;
    switch (def->type) {
    case 1: /* a chest: not while its content is out */
        if (IT_LINK(it) != 0)
            ok = 0;
        break;
    case 2: /* a barrel: not once broken */
        if (def->subtype == 0x2B && ITEM_STATE(it) == 2)
            ok = 0;
        break;
    case 3: /* a destroyed generator: only a tall one */
        if ((int8_t)it->dead_flag < 0)
            ok = gfp_lt(3.0f, def->size_z, 0x80040EACu);
        break;
    case 4: { /* a placed creature: a cylinder of the radius at +D0 */
        float v = IT_SIZE_D0(it);
        size = v;
        if (!gfp_le(0.0f, v, 0x80040EC0u))
            size = 0.0f;
        shape = 1;
        break;
    }
    case 5: /* a trigger: not when chained; the radius at +D0, or twice the size for subtype 0x1B */
        if (it->u.trig.flags & 0x200) {
            ok = 0;
        } else {
            float v = IT_SIZE_D0(it);
            if (gfp_lt(0.0f, v, 0x80040F20u)) {
                size = v;
                shape = 1;
            } else if (def->subtype == 0x1B) {
                shape = 1;
                size = ie_add(size, size, 0x80040F48u);
            }
        }
        break;
    case 7: /* a door: closed, or opening for less than 31 fields */
        if (ITEM_STATE(it) >= 2)
            ok = 0;
        else if (ITEM_STATE(it) == 1 && it->timer >= 31)
            ok = 0;
        break;
    case 8: /* a post: only in states 2 and 4 while solid */
        if (ITEM_STATE(it) == 2 || ITEM_STATE(it) == 4) {
            if ((it->flags & 1) == 0)
                ok = 0;
        } else {
            ok = 0;
        }
        break;
    case 10: { /* decorations 0x2B..0x2D only while intact */
        uint32_t sub = (uint32_t)ItemDefAt(it->def)->subtype;
        if (sub < 0x2Eu && !(sub < 0x2Bu))
            ok = ITEM_STATE(it) < 1;
        break;
    }
    case 13:
        ok = 0;
        break;
    default:
        break;
    }
    if (!ok)
        return -1.0f;
    { /* the ground-plane distance from `to` to the item's base against reach = radius + size (squared) */
        const float dz = ie_sub(ITEM_BASE_POS(it)[2], to[2], 0x80040F5Cu);
        float dz2, dx, reach2, dd;
        reach = ie_add(radius, size, 0x80040F64u);
        dz2 = ie_mul(dz, dz, 0x80040F68u);
        dx = ie_sub(ITEM_BASE_POS(it)[0], to[0], 0x80040F70u);
        reach2 = ie_mul(reach, reach, 0x80040F74u);
        dd = ie_madd(dx, dx, dz2, 0x80040F78u);
        if (gfp_lt(reach2, dd, 0x80040F7Cu))
            return -1.0f;
    }
    CopyVec48((const float *)it, base);
    d[0] = ie_sub(to[0], base[0], 0x80040F9Cu);
    d[1] = ie_sub(to[1], base[1], 0x80040FACu);
    d[2] = ie_sub(to[2], base[2], 0x80040FBCu);
    lim = ie_add(def->size_z, radius, 0x80040FC8u);
    {
        const float ady = gfp_abs(d[1]);
        if (gfp_lt(lim, ady, 0x80040FD0u))
            return -1.0f;
    }
    dist = ApproxLength2D(d[0], d[2]);
    if (gfp_lt(reach, dist, 0x80040FE8u))
        return -1.0f;
    if (shape == 2) {
        const float len = ApproxLength2D(dist, d[1]);
        ok = gfp_le(len, reach, 0x8004103Cu);
    } else if (shape < 3) {
        if (shape != 1)
            ok = 0;
    } else if (shape == 3) {
        float a = gfp_abs(box_proj(it, 0, d[0], d[2], def, radius, &lim, 0x80041058u, 0x8004105Cu, 0x80041064u));
        if (gfp_lt(lim, a, 0x8004106Cu)) {
            ok = 0;
        } else {
            a = gfp_abs(box_proj(it, 6, d[0], d[2], def, radius, &lim, 0x80041080u, 0x80041084u, 0x8004108Cu));
            ok = gfp_le(a, lim, 0x80041094u);
        }
    } else if (shape == 4) {
        const float t = ItemTraceMesh(item, from, to, radius, mesh_hit, mesh_n);
        ok = gfp_le(0.0f, t, 0x800410C4u);
    } else {
        ok = 0;
    }
    if (!ok)
        return -1.0f;
    dist = ie_sub(dist, size, 0x800410D8u);
    if (!gfp_le(0.0f, dist, 0x800410E8u))
        dist = 0.0f;
    {
        int32_t type = item_def(item)->type;
        if (type == 5 || type == 8 || type == 9 || type == 11) {
            if (hit != 0) {
                hit[0] = to[0];
                hit[1] = to[1];
                hit[2] = to[2];
            }
            return dist;
        }
    }
    /* was `from` already inside the volume (and not moving out of it)? */
    dir_a[0] = ie_sub(from[0], base[0], 0x80041148u);
    dir_a[1] = 0.0f;
    dir_a[2] = ie_sub(from[2], base[2], 0x8004115Cu);
    inside = 0;
    if (shape == 3) {
        float fa, fb, ta, tb, p;
        int below;
        fa = box_proj(it, 0, dir_a[0], dir_a[2], def, radius, &lim, 0x800411A8u, 0x800411ACu, 0x800411B4u);
        {
            const float afa = gfp_abs(fa);
            if (gfp_lt(lim, afa, 0x800411BCu))
                goto tested;
        }
        fb = box_proj(it, 6, dir_a[0], dir_a[2], def, radius, &lim, 0x800411D0u, 0x800411D4u, 0x800411DCu);
        {
            const float afb = gfp_abs(fb);
            if (gfp_lt(lim, afb, 0x800411E4u))
                goto tested;
        }
        /* the same projections of `to`: moving from one side of an axis to the other leaves the box */
        dir_a[0] = ie_sub(to[0], base[0], 0x800411F4u);
        dir_a[1] = 0.0f;
        dir_a[2] = ie_sub(to[2], base[2], 0x80041204u);
        p = ie_mul(dir_a[2], it->matrix[2], 0x80041210u);
        below = gfp_lt(fa, dir_a[1], 0x8004121Cu);
        ta = ie_madd(dir_a[0], it->matrix[0], p, 0x80041224u); /* in the delay slot: done on both paths */
        if (below && gfp_lt(fa, ta, 0x80041228u))
            goto tested;
        if (gfp_lt(dir_a[1], fa, 0x80041234u) && gfp_lt(ta, fa, 0x80041240u))
            goto tested;
        p = ie_mul(dir_a[2], it->matrix[8], 0x80041250u);
        below = gfp_lt(fb, dir_a[1], 0x80041258u);
        tb = ie_madd(dir_a[0], it->matrix[6], p, 0x80041260u);
        if (below && gfp_lt(fb, tb, 0x80041264u))
            goto tested;
        if (gfp_lt(dir_a[1], fb, 0x80041270u) && gfp_lt(tb, fb, 0x8004127Cu))
            goto tested;
        inside = 1;
    } else if (shape == 1) {
        inside = 1;
    } else if (shape == 4) {
        inside = 0;
    } else {
        const float len = ApproxLength2D(dir_a[0], dir_a[2]);
        inside = !gfp_lt(reach, len, 0x800412A0u);
    }
tested:
    if (inside) {
        /* inside and moving toward the centre: no hit */
        float p, dot;
        dir_a[0] = ie_sub(to[0], from[0], 0x800412B8u);
        dir_a[1] = 0.0f;
        dir_a[2] = ie_sub(to[2], from[2], 0x800412CCu);
        dir_b[0] = ie_sub(base[0], from[0], 0x800412DCu);
        dir_b[1] = 0.0f;
        dir_b[2] = ie_sub(base[2], from[2], 0x800412F0u);
        VecNormalizeXZApprox(dir_a);
        VecNormalizeXZApprox(dir_b);
        p = ie_mul(dir_a[2], dir_b[2], 0x8004130Cu);
        dot = ie_madd(dir_a[0], dir_b[0], p, 0x8004131Cu);
        if (gfp_lt(dot, 0.0f, 0x80041320u))
            return -1.0f;
    }
    if (hit == 0)
        return dist;
    if (shape == 3) {
        /* push `to` out through the box face it is least deep behind */
        float ex, ez, a, b, pa, pb, s;
        int a_pos;
        ex = ie_sub(to[0], base[0], 0x80041368u);
        dir_a[1] = 0.0f;
        ez = ie_sub(to[2], base[2], 0x8004137Cu);
        a = box_proj(it, 0, ex, ez, def, radius, &lim, 0x8004138Cu, 0x80041390u, 0x80041398u);
        {
            const float aa = gfp_abs(a);
            pa = ie_sub(lim, aa, 0x800413A0u);
        }
        b = box_proj(it, 6, ex, ez, def, radius, &lim, 0x800413ACu, 0x800413B0u, 0x800413B8u);
        {
            const float ab = gfp_abs(b);
            pb = ie_sub(lim, ab, 0x800413C0u);
        }
        a_pos = gfp_cmp(0.0f < pa, 0, 0.0f, pa, 1u, 0x800413C8u); /* C.LT.S into fcc1 */
        if (!a_pos && !gfp_lt(0.0f, pb, 0x800413D4u))
            goto from_point;
        if (gfp_lt(pa, pb, 0x800413E0u) && a_pos) {
            /* along the x axis by the x depth (NEG.S in the delay slot of the likely branch) */
            static const uint32_t pos_pc[3] = { 0x80041404u, 0x80041414u, 0x80041428u };
            static const uint32_t neg_pc[3] = { 0x80041430u, 0x80041440u, 0x80041454u };
            const int pos = gfp_lt(0.0f, a, 0x800413F4u);
            const uint32_t *pc = pos ? pos_pc : neg_pc;
            s = pos ? pa : gfp_neg(pa);
            hit[0] = ie_madd(it->matrix[0], s, to[0], pc[0]);
            hit[1] = ie_madd(it->matrix[1], s, to[1], pc[1]);
            hit[2] = ie_madd(it->matrix[2], s, to[2], pc[2]);
            return dist;
        }
        if (gfp_lt(pb, pa, 0x80041458u) && gfp_lt(0.0f, pb, 0x80041468u)) {
            /* along the z axis by the z depth */
            static const uint32_t pos_pc[3] = { 0x80041488u, 0x80041498u, 0x800414ACu };
            static const uint32_t neg_pc[3] = { 0x800414B8u, 0x800414C8u, 0x800414DCu };
            const int pos = gfp_lt(0.0f, b, 0x80041474u);
            const uint32_t *pc = pos ? pos_pc : neg_pc;
            s = pos ? pb : gfp_neg(pb);
            hit[0] = ie_madd(it->matrix[6], s, to[0], pc[0]);
            hit[1] = ie_madd(it->matrix[7], s, to[1], pc[1]);
            hit[2] = ie_madd(it->matrix[8], s, to[2], pc[2]);
            return dist;
        }
    from_point:
        hit[0] = from[0];
        hit[1] = from[1];
        hit[2] = from[2];
    } else if (shape == 4) {
        /* push `to` out along the surface normal by the radius; the original also forms the (unused) y difference */
        float e0, e2, p, s, t0, t2;
        int out;
        e0 = ie_sub(mesh_hit[0], to[0], 0x80041520u);
        (void)ie_sub(mesh_hit[1], to[1], 0x80041530u);
        e2 = ie_sub(mesh_hit[2], to[2], 0x80041540u);
        t0 = to[0];
        p = ie_mul(e2, mesh_n[2], 0x80041554u);
        hit[0] = t0;
        hit[1] = to[1];
        t2 = to[2];
        s = ie_madd(e0, mesh_n[0], p, 0x80041568u);
        s = ie_add(s, radius, 0x8004156Cu);
        out = gfp_lt(0.0f, s, 0x80041574u);
        hit[2] = t2;
        if (out) {
            hit[0] = ie_madd(mesh_n[0], s, hit[0], 0x80041588u);
            hit[2] = ie_madd(mesh_n[2], s, hit[2], 0x8004159Cu);
        }
    } else {
        /* slide `from` along the tangent of the cylinder (dir_b becomes the side direction) */
        float p, t, side0, side2;
        if (!inside) {
            dir_a[0] = ie_sub(to[0], from[0], 0x800415B0u);
            dir_a[1] = 0.0f;
            dir_a[2] = ie_sub(to[2], from[2], 0x800415C4u);
            dir_b[0] = ie_sub(base[0], from[0], 0x800415D4u);
            dir_b[1] = 0.0f;
            dir_b[2] = ie_sub(base[2], from[2], 0x800415E8u);
        }
        p = ie_mul(dir_a[0], dir_b[2], 0x800415F8u);
        t = ie_msub(dir_a[2], dir_b[0], p, 0x80041608u);
        if (gfp_lt(0.0f, t, 0x8004160Cu)) {
            side0 = gfp_neg(dir_b[2]);
            side2 = dir_b[0];
        } else {
            side2 = gfp_neg(dir_b[0]);
            side0 = dir_b[2];
        }
        dir_b[0] = side0;
        dir_b[2] = side2;
        VecNormalizeXZApprox(dir_b);
        p = ie_mul(dir_a[2], dir_b[2], 0x80041640u);
        t = ie_madd(dir_a[0], dir_b[0], p, 0x80041650u);
        hit[0] = ie_madd(dir_b[0], t, from[0], 0x80041654u);
        hit[1] = ie_madd(dir_b[1], t, from[1], 0x80041664u);
        hit[2] = ie_madd(dir_b[2], t, from[2], 0x80041674u);
    }
    return dist;
}

/* 0x800416B8
 * The item met by the segment from -> to among the items of the collision
 * grid around `to`: the nearest one when `nearest` is set, otherwise the
 * first one found.  `hit` is written by every item tested (ItemTraceDist).
 * 0: none. */
gaddr ItemTraceNearest(const float *from, const float *to, float *hit, float radius, int32_t nearest)
{
    GDL_SAVED_OWN(0x007F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 (saved_width_own.py) */
    float best = 100000.0f;
    gaddr found = 0;

    CollGridObjectQueryBegin(to, radius);
    for (;;) {
        int32_t k = CollGridObjectQueryNext();
        gaddr a;
        float d;
        if (k < 0)
            break;
        a = item_addr(k);
        d = ItemTraceDist(a, from, to, hit, radius);
        if (!(0.0f <= d))
            continue;
        if (!(d < best))
            continue;
        found = a;
        best = d;
        if (nearest == 0)
            break;
    }
    return found;
}

/* 0x800417C0
 * True for a generator of level 0 whose kind is one of the special ones
 * (kinds below -1, 11, 13, 15..19, 21..23). */
int32_t GeneratorIsSpecial(gaddr item)
{
    int8_t level = AT_I8(item, 0xCA);
    int16_t kind = AT_I16(item, 0xC4);

    if (level != 0)
        return 0;
    if (kind < -1)
        return 1;
    switch (kind) {
    case 11: case 17: case 16: case 19: case 13: case 18: case 15: case 21: case 23:
        return 1;
    default:
        return kind == 22;
    }
}

/* 0x80041848
 * Can an attack hit this item?  Chests of subtype 4 (when their timer is
 * not running), barrels, generators and doors unless special, placed
 * creatures, posts of subtype 5 in states 1/2 (asked to go to state 3), and
 * most class-10 decorations (subtype 0x34 instead plays its breaking sound
 * once and marks itself; it is never "hit"). */
int32_t ItemIsHittable(gaddr item, int32_t attacker)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    Item *it = ItemAt(item);
    const ItemDef *def = ItemDefAt(it->def);

    switch (def->type) {
    case 1:
        if (it->timer > 0)
            return 0;
        return def->subtype == 4;
    case 2:
    case 3:
    case 7:
        return GeneratorIsSpecial(item) == 0;
    case 4:
        return 1;
    case 8:
        if (def->subtype != 5)
            return 0;
        if ((uint32_t)AT_U8(item, 0xB0) - 1u < 2u) {
            ITEM_WANT(it) = 3;
            return 1;
        }
        return 0;
    case 10:
        switch (def->subtype) {
        case 0x1E: case 0x28: case 0x31: case 0x33: case 0x35:
            return 0;
        case 0x29:
            return it->u.gen.stage > 0;
        case 0x34:
            if (attacker < 0)
                return 0;
            if (it->flags & 1)
                return 0;
            gdl_call_i4(FN_IE_SOUND_BREAK, item + 0x2C, 0, 0, 0);
            ItemAt(item)->flags |= 1;
            return 0;
        default:
            return 1;
        }
    default:
        return 0;
    }
}

/* 0x8004197C
 * As ItemTraceNearest, over the items an attack can hit (ItemIsHittable). */
gaddr ItemTraceNearestHittable(const float *from, const float *to, float *hit, float radius, int32_t nearest, int32_t attacker)
{
    GDL_SAVED_OWN(0x00FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 (saved_width_own.py) */
    float best = 100000.0f;
    gaddr found = 0;

    CollGridObjectQueryBegin(to, radius);
    for (;;) {
        int32_t k = CollGridObjectQueryNext();
        gaddr a;
        float d;
        if (k < 0)
            break;
        a = item_addr(k);
        if (ItemIsHittable(a, attacker) == 0)
            continue;
        d = ItemTraceDist(a, from, to, hit, radius);
        if (!(0.0f <= d))
            continue;
        if (!(d < best))
            continue;
        found = a;
        best = d;
        if (nearest == 0)
            break;
    }
    return found;
}

/* 0x80041AA0
 * Index (0..3: red, blue, yellow, green) of the potion an item is, 0 when it
 * is none.  No caller in the game. */
int32_t ItemPotionIndex(gaddr item)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    int32_t i;

    for (i = 0; i < 4; i++) {
        if (gdl_strcmp(GPTR(const char, GVAR(gaddr, G_POTION_NAMES + 4u * (uint32_t)i)),
                       GPTR(const char, ItemAt(item)->def + 0x28)) == 0)
            return i;
    }
    return 0;
}

/* 0x80043648
 * A door asks for a key: -1 (open) when the player carries one (it is used
 * up) or when doors need no keys, 0 otherwise. */
int32_t PlayerUseKey(gaddr player)
{
    int32_t keys = AT_I32(player, PL_KEYS);

    if (keys > 0) {
        AT_I32(player, PL_KEYS) = keys - 1;
        return -1;
    }
    return I32(G_KEYS_FREE) == 0 ? 0 : -1;
}

/* 0x80043674
 * Per-frame item update: unless paused, the item objects (EnemyUpdateAll),
 * the texture animations of the item, weapon, power-up and player files,
 * then the texture modifiers. */
void ItemsUpdate(void)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    int32_t i;

    if ((I32(G_PAUSED) | I32(G_HELP_PAUSE)) != 0)
        return;
    EnemyUpdateAll();
    if (U32(G_ITEMS_TREE_COMMON) != 0)
        AnimFileTexAnimsTick(U32(G_ITEMS_TREE_COMMON));
    if (U32(G_ITEMS_TREE_LEVEL) != 0)
        AnimFileTexAnimsTick(U32(G_ITEMS_TREE_LEVEL));
    if (U32(G_WEAPONS_TREE) != 0)
        AnimFileTexAnimsTick(U32(G_WEAPONS_TREE));
    if (U32(G_POWERUPS_TREE) != 0)
        AnimFileTexAnimsTick(U32(G_POWERUPS_TREE));
    for (i = 0; i < 4; i++)
        PlayerFilesTexAnimsTick(i);
    TexmodSpecialsTick();
}

/* 0x80043730
 * The demo number of the attract post the player stands on (class 9, not
 * subtype 0x32); otherwise 0, or -1 while a character is being selected.  In
 * game states with bit 0x8000 a non-zero result also raises event 0x61. */
int32_t PlayerHeldPost(gaddr player)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    gaddr held = AT_U32(player, PL_HELD);
    int32_t v = I32(G_CHARACTER_SELECT) == 0 ? 0 : -1;


    if (held != 0) {
        const ItemDef *def = item_def(held);
        if (def->type == 9 && def->subtype != 0x32)
            v = AT_I16(held, 0xC4);
    }
    if ((U32(G_GAME_STATE) & 0x8000) && v != 0)
        missile_event(0x61, AT_I32(player, 0), player + 0x44);
    return v;
}

/* 0x800437C0
 * The destination of the transporter the player stands on, when it is free,
 * hidden or on screen; 0 otherwise. */
gaddr PlayerTransporter(gaddr player)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    gaddr held = AT_U32(player, PL_HELD), dest;

    if (held == 0)
        return 0;
    if (item_def(held)->type != 11)
        return 0;
    dest = ItemAt(held)->u.transporter.link;
    if ((int16_t)ItemAt(dest)->flags == -1)
        return dest;
    if (ITEM_HIDDEN(ItemAt(dest)) != 0)
        return dest;
    return EnemyIsOnScreen(dest) != 0 ? dest : 0;
}

/* 0x80044218
 * Clear the 12 positional sound slots. */
void SoundSlotsReset(void)
{
    int32_t i;

    for (i = 0; i < 12; i++) {
        gaddr s = G_SOUND_SLOTS + (uint32_t)i * 0x20u;
        AT_I32(s, SS_SOUND) = -1;
        AT_I32(s, SS_SOUND2) = -1;
        AT_I32(s, SS_ID) = 0;
        AT_I32(s, SS_START) = 0;
        AT_I32(s, SS_ARG) = 0;
        AT_I32(s, SS_VOLUME) = 0x7F;
        AT_I32(s, SS_ARG2) = 0;
        AT_I32(s, SS_END) = -1;
    }
}

/* 0x8004426C
 * Sound table index of a sound id (bank in the high half, number in the low
 * 12 bits): the bank's first index plus the number. */
int32_t SoundIndex(int32_t id)
{
    gaddr banks = AT_U32(U32(G_SOUND_STATE), 0x10);

    return AT_I16(banks + (uint32_t)(id >> 16) * 0x2Cu, 0x26) + (id & 0xFFF);
}

/* ------------------------------------------------------------------------- */

static inline gaddr def_addr(int32_t index) { return AT_U32(G_LEVEL_HEADER, LH_ITEM_DEFS) + (uint32_t)index * ITEMDEF_STRIDE; }
static void call1(gaddr fn, uint32_t a0) { gdl_call_i4(fn, a0, 0, 0, 0); }
static void call2(gaddr fn, uint32_t a0, uint32_t a1) { gdl_call_i4(fn, a0, a1, 0, 0); }
static void call3(gaddr fn, uint32_t a0, uint32_t a1, uint32_t a2) { gdl_call_i4(fn, a0, a1, a2, 0); }

/* 0x80041B0C
 * A container gives up its content (the definition index at +C4; a random
 * definition is resolved to one of its choices, stored back).  A chest of
 * subtype 0x30 holding treasure 1/1 becomes the death icon (rebuilt on the
 * chest tree); subtypes 0x2F/0x30 keep the amount only.  Otherwise the
 * content item is spawned, at the container's holder node for treasure, or
 * at the container's matrix; its +B3 is the releasing player's number (the
 * first byte at `tag`), or -1 (-2 from a barrel).  Treasure items and the
 * container are linked through +D0; a key (1/14) takes the key number. */
void ItemReleaseContents(gaddr item, gaddr tag)
{
    GDL_SAVED_OWN(0x00FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 (saved_width_own.py) */
    gaddr own = ItemAt(item)->def, content, spawned;
    int16_t k = IT_CONTENT(ItemAt(item));

    if (k < 0)
        return;
    content = def_addr(k);
    while (AT_I32(content, 0) == -1) {
        int32_t index = (int32_t)((uint32_t)(item - U32(G_ITEMS)) * 0x684BDA13u) >> 3; /* item number (/0xD8) */
        uint32_t choice = ItemRandom((uint32_t)index, AT_U32(content, 4), 1);
        uint16_t def_index = AT_U16(content + 8 + choice * 2u, 0);
        AT_U16(item, 0xC4) = def_index;
        content = def_addr((int16_t)def_index);
    }
    if (AT_I32(own, 4) == 0x30) {
        if (AT_I32(content, 0) == 1 && AT_I32(content, 4) == 1) {
            if (U32(G_CHEST_TREE) != 0) {
                gaddr tree;
                if (AT_U32(item, 0x54) != 0)
                    AtreeFreeTree(GPTR(gaddr, item + 0x54));
                tree = gdl_call_i4(FN_IE_ATREE_BUILD, U32(G_CHEST_TREE), item + 0x54, 0, AT_U32(own, 0x38) | 0x800);
                AT_U32(item, 0x54) = tree;
                MBNodeReparent(AT_U32(tree, 0), ItemAt(item)->node);
            }
            ItemAt(item)->def = U32(G_DEATH_ICON_DEF);
            AT_I32(item, 0xC8) = AT_I16(content, 0x40);
            return;
        }
    }
    if (AT_I32(own, 4) == 0x2F) {
        AT_I32(item, 0xC8) = AT_I16(content, 0x40);
        return;
    }
    if (AT_I32(content, 0) == 1 && AT_U32(item, 0xCC) != 0) {
        spawned = ItemSpawn(content, 0);
        MBNodeReparent(AT_U32(spawned, 4), AT_U32(item, 0xCC));
        AT_U32(item, 0xD0) = spawned;
        AT_U32(spawned, 0xD0) = item;
        AT_U8(spawned, 0xB3) = tag != 0 ? AT_U8(tag, 0) : 0xFF;
    } else {
        spawned = ItemSpawn(content, item + 8);
        if (AT_I32(own, 4) == 0x2B) {
            AT_U8(spawned, 0xB3) = tag != 0 ? AT_U8(tag, 0) : 0xFE;
        } else {
            if (AT_I32(content, 0) == 1)
                AT_U32(spawned, 0xD0) = item;
            AT_U8(spawned, 0xB3) = tag != 0 ? AT_U8(tag, 0) : 0xFF;
        }
    }
    if (AT_I32(content, 0) == 1 && AT_I32(content, 4) == 14)
        AT_I32(spawned, 0xC8) = AT_I16(item, 0xD4);
}

/* the "released by another player" sound of PlayerCollectItem */
static void collect_other_sound(gaddr player, gaddr item)
{
    int8_t owner = AT_I8(item, 0xB3);
    if (owner >= 0 && owner != AT_I32(player, 0))
        call2(FN_SND_PICKUP_OTHER, (uint32_t)(int32_t)owner, AT_U32(player, 0));
}

/* game event raised for a power-up: by subtype and its flag word, -1 none */
static int32_t powerup_event(int32_t sub, uint32_t f)
{
    switch (sub) {
    case 5:
        if (f & 0x80000) return 0x25;
        if (f & 0x400000) return 0x2F;
        if (f & 0x200000) return 0x26;
        if (f & 0x100000) return 0x30;
        if (f & 0x10000000) return 0x56;
        if (f & 0x20000000) return 0x57;
        switch (f & 0xF) {
        case 1: return 0x28;
        case 2: return 0x29;
        case 3: return 0x2A;
        case 4: return 0x2B;
        default: return -1;
        }
    case 6:
        if (f & 0x100000) return 0x36;
        if (f & 0x10000) return 0x23;
        if (f & 0x80000) return 0x31;
        if (f & 0x20000) return 0x34;
        if (f & 0x200000) return 0x5B;
        return (f & 0x400000) ? 0x5C : -1;
    case 7:
        return 0x20;
    case 8:
        return 0x21;
    case 9:
        if (f & 4) return 0x24;
        if (f & 2) return 0x27;
        if (f & 8) return 0x33;
        if (f & 1) return 0x35;
        if (f & 0x10) return 0x51;
        if (f & 0x20) return 0x52;
        if (f & 0x40) return 0x53;
        if (f & 0x80) return 0x54;
        if (f & 0x100) return 0x58;
        if (f & 0x200) return 0x59;
        if (f & 0x400) return 0x5D;
        if (f & 0x2000) return 0x62;
        if (f & 0x1000) return 0x63;
        if (f & 0x8000) return 0x64;
        if (f & 0x4000) return 0x64;
        return (f & 0x80000) ? 0x71 : -1;
    default:
        return -1;
    }
}

/* 0x80041D70
 * A player collects a pick-up (selected by the definition's subtype): gold,
 * keys (up to G_KEYS_MAX; a partial take leaves the rest), food (health;
 * negative food burns), potions (into the inventory, up to G_POTIONS_MAX),
 * power-ups 5..9 (PlayerPowerAdd and their game event), runestones (500 gold
 * to a player who already has the stone) and the exit.  A collected item
 * starts its timer (15 fields, 8 when nobody released it) and so does the
 * container it came from. */
void PlayerCollectItem(gaddr player, gaddr item)
{
    GDL_SAVED_OWN(0x003F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 (saved_width_own.py) */
    gaddr def;
    int32_t done = 0, ticks;

    if (item == 0)
        return;
    def = AT_U32(item, 0);
    if (def == 0)
        return;
    if (player == 0)
        return;
    switch (AT_I32(def, 4)) {
    case 1: /* gold */
        PlayerAddGold(AT_I32(player, 0), -AT_I32(item, 0xC8));
        if (I32(G_LEVEL_MODE) == 12) {
            int32_t left = I32(G_TREASURE_COUNT) - 1;
            I32(G_TREASURE_COUNT) = left;
            if (left == 0)
                missile_event(0x70, AT_I32(player, 0), player + 0x44);
        } else {
            missile_event(0x11, AT_I32(player, 0), player + 0x44);
            collect_other_sound(player, item);
        }
        call2(FN_SND_GOLD, AT_U32(player, 0), AT_U32(item, 0xC8));
        done = 1;
        PickupPopupAdd(AT_I32(player, 0), AT_U32(def, 4), AT_I32(item, 0xC8));
        AT_I16(player, PL_FLASH) = 1;
        AT_I32(player, PL_GOLD_PICKUPS) = AT_I32(player, PL_GOLD_PICKUPS) + 1;
        break;
    case 2: { /* keys */
        int32_t keys = AT_I32(player, PL_KEYS), max = I32(G_KEYS_MAX);
        if (!(max < keys + AT_I32(item, 0xC8))) {
            missile_event(I32(G_CLASS7_COUNT) != 0 ? 8 : 2, AT_I32(player, 0), player + 0x44);
            AT_I32(player, PL_KEYS) = AT_I32(player, PL_KEYS) + AT_I32(item, 0xC8);
            collect_other_sound(player, item);
            call1(FN_SND_KEY, AT_U32(player, 0));
            done = 1;
            PickupPopupAdd(AT_I32(player, 0), AT_U32(def, 4), AT_I32(item, 0xC8));
            AT_I16(player, PL_FLASH) = 1;
            AT_I32(player, PL_KEYS_GOT) = AT_I32(player, PL_KEYS_GOT) + AT_I32(item, 0xC8);
            break;
        }
        if (keys < max) {
            int32_t take = max - keys;
            missile_event(I32(G_CLASS7_COUNT) != 0 ? 8 : 2, AT_I32(player, 0), player + 0x44);
            AT_I32(player, PL_KEYS) = AT_I32(player, PL_KEYS) + take;
            AT_I32(item, 0xC8) = AT_I32(item, 0xC8) - take;
            call1(FN_SND_KEY, AT_U32(player, 0));
            PickupPopupAdd(AT_I32(player, 0), AT_U32(def, 4), AT_I32(item, 0xC8));
            AT_I16(player, PL_FLASH) = 1;
            AT_I32(player, PL_KEYS_GOT) = AT_I32(player, PL_KEYS_GOT) + take;
            break;
        }
        missile_event(4, AT_I32(player, 0), player + 0x44);
        break;
    }
    case 3: { /* food */
        float amount;
        int32_t event = -1;
        if ((AT_U32(player, 0xFC) & 0x400) && gdl_strcmp(GPTR(const char, def + 0x28), GPTR(const char, STR_CHICKEN)) == 0)
            AT_I32(item, 0xC8) = -50;
        if (AT_I32(item, 0xC8) == 100)
            event = 0xF;
        else if (AT_I32(item, 0xC8) == 50)
            event = 0x10;
        else if (AT_I32(item, 0xC8) < 0)
            event = 0x1C;
        if (event >= 0)
            missile_event(event, AT_I32(player, 0), player + 0x44);
        amount = (float)AT_I32(item, 0xC8);
        {
            float health = AT_F32(player, PL_HEALTH) + amount;
            float pace = AT_F32(player, 0x8B4) + amount;
            float food = AT_F32(player, PL_FOOD_8BC) - amount;
            AT_F32(player, PL_HEALTH) = health;
            AT_F32(player, 0x8B4) = pace;
            AT_F32(player, PL_FOOD_8BC) = food;
        }
        collect_other_sound(player, item);
        PickupPopupAdd(AT_I32(player, 0), AT_U32(def, 4), AT_I32(item, 0xC8));
        if (amount < 0.0f) {
            AT_I16(player, PL_FLASH) = 3;
            call1(FN_SND_BAD_FOOD, AT_U32(player, 0));
            done = 1;
            break;
        }
        AT_I16(player, PL_FLASH) = 1;
        {
            const char *name = GPTR(const char, def + 0x28);
            int32_t kind;
            if (gdl_strcmp(name, GPTR(const char, STR_PINEAPPLE)) == 0)
                kind = 3;
            else if (gdl_strcmp(name, GPTR(const char, STR_APPLE)) == 0)
                kind = 1;
            else
                kind = gdl_strcmp(name, GPTR(const char, STR_BANANA)) == 0 ? 2 : 0;
            call2(FN_SND_FOOD, AT_U32(player, 0), (uint32_t)kind);
        }
        done = 1;
        break;
    }
    case 4: /* potions */
        if (AT_I32(player, PL_POTION_COUNT) < I32(G_POTIONS_MAX)) {
            int32_t max = I32(G_POTIONS_MAX), n = 0;
            uint32_t value = AT_U32(def, 0x3C);
            if (AT_I32(item, 0xC8) > 0) {
                do {
                    int32_t count = AT_I32(player, PL_POTION_COUNT);
                    if (!(count < max))
                        break;
                    AT_U32(player + (uint32_t)count * 4u, PL_POTIONS) = value;
                    AT_I32(player, PL_POTION_COUNT) = AT_I32(player, PL_POTION_COUNT) + 1;
                    AT_I32(player, PL_POTIONS_GOT) = AT_I32(player, PL_POTIONS_GOT) + 1;
                    n++;
                } while (n < AT_I32(item, 0xC8));
            }
            missile_event(7, AT_I32(player, 0), player + 0x44);
            collect_other_sound(player, item);
            call1(FN_SND_POTION, AT_U32(player, 0));
            done = 1;
            PickupPopupAdd(AT_I32(player, 0), AT_U32(def, 4), 0);
            AT_I16(player, PL_FLASH) = (int16_t)done;
            break;
        }
        missile_event(3, AT_I32(player, 0), player + 0x44);
        break;
    case 5: case 6: case 7: case 8: case 9: { /* power-ups */
        uint32_t flags = AT_U32(item, 0xC4);
        int32_t event;
        if (AT_I32(def, 4) == 9 && (flags & 0xF000) && (AT_U32(player, 0xFC) & 0xF000))
            goto timer; /* a second weapon power-up is refused */
        PlayerPowerAdd(player, AT_I32(def, 4), (float)AT_I32(item, 0xC8), flags, AT_F32(item, 0xCC));
        event = powerup_event(AT_I32(def, 4), flags);
        if (event >= 0)
            missile_event(event, AT_I32(player, 0), player + 0x44);
        call3(FN_SND_POWERUP, AT_U32(player, 0), AT_U32(def, 4), flags);
        done = 1;
        PickupPopupAdd(AT_I32(player, 0), AT_U32(def, 4), 0);
        AT_I16(player, PL_FLASH) = (int16_t)done;
        break;
    }
    case 10: { /* runestone */
        uint32_t held = 0;
        int32_t p, count = 0, bit;
        for (p = 0; p < 4; p++) {
            gaddr r = PlayerAddr(p);
            uint32_t mask = 1u << (AT_I16(AT_U32(item, 0), 0x40) & 31);
            uint32_t runes = AT_U32(r, PL_RUNES);
            if (runes & mask) {
                if (AT_I32(r, 0xC8) == 1) {
                    call2(FN_SND_GOLD, (uint32_t)p, 500);
                    PickupPopupAdd(p, 1, 500);
                    PlayerAddGold(p, -500);
                    missile_event(0x5A, AT_I32(player, 0), player + 0x44);
                }
            } else {
                AT_U32(r, PL_RUNES) = runes | mask;
            }
        }
        call1(FN_SND_RUNESTONE, AT_U32(player, 0));
        I32(G_ITEM_ICON_TIMER) = 300;
        U32(G_EXIT_ITEM) = 0;
        for (p = 0; p < 4; p++) {
            gaddr r = PlayerAddr(p);
            if (AT_I32(r, 0xC8) == 1 || AT_I32(r, 0xC8) == 6)
                held |= AT_U32(r, PL_RUNES);
        }
        for (bit = 0; bit < 13; bit++)
            if (held & (1u << bit))
                count++;
        done = 1;
        call1(FN_SND_RUNES, (uint32_t)count);
        goto timer;
    }
    case 13: /* the exit */
        done = 1;
        AT_I32(player, PL_EXIT_TAKEN) = 1;
        missile_event(I32(G_LEVEL_MODE) + 0x71, AT_I32(player, 0), player + 0x44);
        break;
    default:
        break;
    }
timer:
    ticks = AT_I8(item, 0xB3) == -1 ? 8 : 15;
    if (!done)
        return;
    ItemSetTimer(item, ticks);
    if (AT_U32(item, 0xD0) != 0) {
        gaddr node = AT_U32(item, 4);
        if (AT_U32(node, 0x18) != U32(G_ITEM_ROOT_NODE)) {
            MBNodeReparent(node, U32(G_ITEM_ROOT_NODE));
            WorldAttachToNode(item + 4);
        }
        ItemSetTimer(AT_U32(item, 0xD0), ticks);
    }
}

/* 0x800426BC
 * A player touches an item (selected by its class).  Returns 0, 1 (the item
 * blocks the player) or 2 (pass through).  Chests and pick-ups: a player
 * walking onto a container notes it (+0x83C) for the pick-up; a locked chest
 * (flag 0x10) opens with a key and releases its content; generators block
 * unless special; placed creatures are armed; triggers mark the players on
 * them along the chain (and announce themselves when 2+ players play);
 * doors open with a key when approached from the front; traps hurt (with a
 * knock-back for flags 0x30) at most once per their timer; posts note the
 * player; decorations play their sound once. */
int32_t PlayerTouchItem(gaddr player, gaddr item)
{
    GDL_SAVED_OWN(0x003F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(0x88);
    gaddr ppos = frame + 0x18, ipos = frame + 0x28, push = frame + 0x58;
    gaddr def = AT_U32(item, 0);
    int32_t r = 0;

    PlayerGetPos(AT_I32(player, 0), ppos);
    CopyVec48(GPTR(const float, item), GPTR(float, ipos));
    switch (AT_I32(def, 0)) {
    case 1: /* a container: note it */
        if (AT_U32(player, PL_TOUCH) == 0)
            AT_U32(player, PL_TOUCH) = item;
        break;
    case 2:
        r = 1;
        if (AT_I8(item, 0xB0) == 2) {
            if (AT_I32(def, 4) == 0x2F) { /* a dead player's gold */
                missile_event(0x11, AT_I32(player, 0), player + 0x44);
                PlayerAddGold(AT_I32(player, 0), -AT_I32(item, 0xC8));
                call1(FN_SND_POTION, AT_U32(player, 0));
                PickupPopupAdd(AT_I32(player, 0), (uint32_t)r, AT_I32(item, 0xC8));
                ItemSetTimer(item, 8);
                AT_I32(player, PL_GOLD_PICKUPS) = AT_I32(player, PL_GOLD_PICKUPS) + r;
                break;
            }
            if (AT_U32(item, 0xD0) == 0)
                goto out;
            r = 0;
            if (AT_U32(player, PL_TOUCH) == 0)
                AT_U32(player, PL_TOUCH) = AT_U32(item, 0xD0);
            break;
        }
        {
            uint16_t fl = ItemAt(item)->flags;
            if (!(fl & 0x10))
                goto out;
            if (AT_I8(item, 0xB0) != 0)
                goto out;
            if (fl & 1)
                goto out;
        }
        if (PlayerUseKey(player) == 0) { /* locked */
            if (missile_event(2, AT_I32(player, 0), player + 0x44) != 0)
                goto out;
            if (AT_I32(def, 4) == 0x30)
                missile_event(0x17, AT_I32(player, 0), player + 0x44);
            goto out;
        }
        call1(FN_SND_CHEST, ipos);
        {
            int16_t content = AT_I16(item, 0xC4);
            ItemAt(item)->flags |= 1;
            AT_U8(item, 0xB3) = AT_U8(player, 0);
            if (content >= 0) {
                ItemReleaseContents(item, player);
                goto out;
            }
        }
        break;
    case 3:
        if (GeneratorIsSpecial(item) == 0)
            r = 1;
        break;
    case 4:
        if (0.0f <= IT_SIZE_D0(ItemAt(item))) {
            AT_U8(item, 0xB2) = 1;
            ItemAt(item)->flags |= 1;
            AT_U32(item, 0xCC) |= 1;
        }
        r = 0;
        break;
    case 5: { /* a trigger */
        uint16_t tfl = AT_U16(item, 0xC8);
        gaddr t;
        if (tfl & 0x100) {
            gaddr floor = AT_U32(player, PL_FLOOR), wobj = AT_U32(item, 0xC4);
            if (floor != wobj) {
                int found = 0;
                int16_t k = AT_I16(wobj, 0x2E);
                while (k >= 0) {
                    gaddr w = U32(G_LEVEL_HEADER) + (uint32_t)k * 0x3Cu;
                    if (w == floor) {
                        found = 1;
                        break;
                    }
                    k = AT_I16(w, 0x2C);
                }
                if (!found) {
                    r = 0;
                    break;
                }
            }
            if (AT_U8(item, 0xB6) == 0 && !(I32(G_SOUND_PLAYERS) < 2) && (AT_U16(item, 0xC8) & 0x400))
                missile_event(0x7E, AT_I32(player, 0), player + 0x44);
        } else {
            if (AT_U8(item, 0xB6) == 0 && !(I32(G_SOUND_PLAYERS) < 2) && (tfl & 0x400))
                missile_event(0x7F, AT_I32(player, 0), player + 0x44);
        }
        for (t = item; t != 0; t = AT_U32(t, 0xCC))
            AT_U8(t, 0xB6) = (uint8_t)(AT_U8(t, 0xB6) | (1u << (AT_U32(player, 0) & 31)));
        break;
    }
    case 7: { /* a door */
        const float *p = GPTR(const float, ppos), *q = GPTR(const float, ipos);
        float a0, a2, b0, b2;
        if (AT_I8(item, 0xB0) != 0) {
            r = 1;
            break;
        }
        if (ItemAt(item)->flags & 1) {
            r = 1;
            break;
        }
        a0 = p[0] - AT_F32(player, PL_PREV_POS);
        b0 = q[0] - p[0];
        a2 = p[2] - AT_F32(player, PL_PREV_POS + 8);
        b2 = q[2] - p[2];
        if (a0 * b0 + a2 * b2 < 0.0f) { /* moving away */
            r = 1;
            break;
        }
        if (PlayerUseKey(player) != 0) {
            ItemAt(item)->flags |= 1;
            call2(FN_SND_DOOR, ipos, AT_U32(def, 4));
            r = 0;
            break;
        }
        missile_event(1, AT_I32(player, 0), item + 0x2C);
        r = 1;
        break;
    }
    case 8: { /* a trap */
        int32_t sound = 2, kind;
        uint32_t flags;
        float amount;
        gaddr vec = 0;
        if (AT_U32(player, 0xFC) & 1)
            break;
        if (!(AT_F32(player, PL_TRAP_TIME) <= F32(G_GAME_TIME)))
            break;
        kind = AT_I32(def, 4);
        amount = (float)AT_I16(def, 0x40);
        flags = AT_U32(def, 0x3C) | 0x80;
        if (kind == 0 || kind == 3 || kind == 4)
            sound = 3;
        if (flags & 0x30) {
            GVAR(float, push) = -AT_F32(item, 0x20);
            GVAR(float, push + 4) = -AT_F32(item, 0x24);
            GVAR(float, push + 8) = -AT_F32(item, 0x28);
            vec = push;
        }
        PlayerDamage(AT_I32(player, 0), amount, sound, flags, vec);
        if (I32(G_LEVEL_MODE) == 3 && kind == 1 && gdl_strcmp(GPTR(const char, def + 0x28), GPTR(const char, G_TRAP_NAME_LV3)) == 0)
            kind = 6;
        call2(FN_SND_TRAP, ppos, (uint32_t)kind);
        AT_F32(player, PL_TRAP_TIME) = F32(G_GAME_TIME) + (float)(ItemAt(item)->timer + 1) * fbits(0x3D088889u); /* 1/30 */
        missile_event(0x15, AT_I32(player, 0), player + 0x44);
        break;
    }
    case 9: /* a post: note the player */
        r = 2;
        AT_U32(item, 0xC8) |= 1u << (AT_U32(player, 0) & 31);
        break;
    case 10:
        switch (AT_I32(def, 4)) {
        case 0x28:
        case 0x35:
            if (ItemAt(item)->flags & 1)
                break;
            call1(FN_IE_SOUND_BREAK, item + 0x2C);
            ItemAt(item)->flags |= 1;
            break;
        case 0x29:
            r = AT_I16(item, 0xC6) > 0;
            break;
        case 0x31:
            if (ItemAt(item)->flags & 1)
                break;
            call1(FN_SND_DECOR31, item + 0x2C);
            ItemAt(item)->flags |= 1;
            break;
        case 0x33:
        case 0x34:
            break;
        default:
            r = 1;
            break;
        }
        break;
    case 11:
        r = 2;
        break;
    case 12:
        if (AT_I32(AT_U32(item, 0), 4) != 2)
            break;
        if (ItemAt(item)->flags & 1)
            break;
        ItemAt(item)->flags |= 1;
        break;
    default:
        break;
    }
out:
    gdl_guest_frame_release();
    return r;
}

/* 0x80042CEC
 * Does an item stop a creature (creature index, or -1 for none)?  Barrels
 * do unless the creature is kind 26, generators unless special (kind 26
 * passes low ones, kind 17 never), doors, placed creatures; posts stop all
 * but kinds 26/27 and hurt kinds 0 and 3 in states 2/4 by the definition's
 * amount (and then do not stop them); most class-10 decorations stop.
 * Chests, triggers, attract posts and transporters never do. */
int32_t CreatureTouchItem(int32_t creature, gaddr item)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    gaddr def = AT_U32(item, 0);
    gaddr cr = creature >= 0 ? CREATURE(creature) : 0;

    switch (AT_I32(def, 0)) {
    case 1: case 5: case 9: case 11: case 12:
        return 0;
    case 2:
        if (cr == 0)
            return 1;
        return AT_I32(cr, CR_KIND) != 0x1A;
    case 3: {
        int32_t r;
        if (cr == 0)
            return 1;
        r = GeneratorIsSpecial(item) == 0;
        if (AT_I32(cr, CR_KIND) == 0x1A && !(3.0f < AT_F32(AT_U32(item, 0), 0x10)))
            r = 0;
        if (AT_I16(item, 0xC4) == 0x11)
            r = 0;
        return r;
    }
    case 8: {
        int32_t kind;
        if (cr == 0)
            return 1;
        kind = AT_I32(cr, CR_KIND);
        if ((uint32_t)(kind - 0x1A) < 2u)
            return 0;
        if (kind != 3 && kind != 0)
            return 1;
        if (AT_I8(item, 0xB0) != 2 && AT_I8(item, 0xB0) != 4)
            return 0;
        {
            gdl_guest_regs g = { { cr, gdl_fbits((float)AT_I16(def, 0x40)), 0xFFFFFFFFu, 0 } };
            g.stack[0] = cr + 0x3C;
            g.stack[1] = 0;
            g.stack[2] = 2;
            g.stack_words = 3;
            gdl_guest_call(FN_IE_CREATURE_HIT, &g);
        }
        return 0;
    }
    case 10:
        switch (AT_I32(def, 4)) {
        case 0x28: case 0x31: case 0x33: case 0x34: case 0x35:
            return 0;
        default:
            return 1;
        }
    default:
        return 1;
    }
}

/* 0x80042EB4
 * The item that stops a creature moving from -> to (radius: half the
 * creature's size), 0 for none.  The item found last time (+0x268) is
 * checked first; otherwise, unless `refresh` asked for a new search and its
 * delay (+0x30C, counted down by the fields of the frame) still runs, the
 * nearest item around `to` is tried, and the delay set from its distance
 * and the creature's speed (+0xA0), at most 30. */
int32_t CreatureBlockingItem(int32_t creature, const float *from, const float *to, int32_t refresh)
{
    GDL_SAVED_OWN(0x003F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 (saved_width_own.py) */
    gaddr cr = CREATURE(creature), found = 0;
    int32_t r = 0;
    float radius = AT_F32(cr, 0x21C) * 0.5f;

    if (refresh == 0) {
        if (AT_U32(cr, 0x268) != 0) {
            if (0.0f <= ItemTraceDist(AT_U32(cr, 0x268), from, to, 0, radius))
                found = AT_U32(cr, 0x268);
            goto touch;
        }
    } else {
        AT_I32(cr, 0x30C) = AT_I32(cr, 0x30C) - I32(G_FIELDS_THIS_FRAME);
    }
    if (AT_I32(cr, 0x30C) > 0)
        goto touch;
    {
        float near;
        found = ItemNearestTarget(to, radius, 0, 0, &near);
        near = near - radius;
        if (0.0f < near) {
            int32_t delay = (int32_t)(near * (AT_F32(cr, 0xA0) * 0.5f));
            AT_I32(cr, 0x30C) = delay < 31 ? delay : 30;
        }
        if (found != 0 && ItemTraceDist(found, from, to, 0, radius) < 0.0f)
            found = 0;
    }
touch:
    if (found != 0)
        r = CreatureTouchItem(creature, found);
    AT_U32(cr, 0x268) = r != 0 ? found : 0;
    return r;
}

/* 0x80043058
 * Damage to an item (the attack's element in `element`): the item's armour
 * (+B7) is taken off (at least 1 is dealt) and its strength lowered.  Chests
 * of subtype 4 burst into a magic attack; a container of a kind-27 creature
 * hit by element 0x200 turns into an apple; a container at strength 0 (flag
 * 0x200) releases its content (a barrel explodes); a generator shows its
 * damage stage (stage 0: destroyed, the creatures targeting it forget it);
 * placed creatures are triggered; decorations break (exploding and poison
 * barrels spawn their blast).  Returns the strength left, -1 for items
 * without armour, -2 for a barrel that just blew up; a hit effect is
 * started where something was hurt. */
float ItemDamage(gaddr item, float damage, uint32_t element)
{
    GDL_SAVED_OWN(0x00FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(0x78);
    gaddr name = frame + 0x18, pos = frame + 0x38;
    gaddr def = AT_U32(item, 0);
    int32_t destroyed, left, effect;

    if (AT_I8(item, 0xB7) >= 0) {
        int32_t n;
        uint16_t s;
        const float armour = gfp_cvt_s_w(AT_I8(item, 0xB7), 0x800430A4u);
        damage = ie_sub(damage, armour, 0x800430A8u);
        if (gfp_le(damage, 0.0f, 0x800430B0u))
            damage = 1.0f;
        n = RoundToInt(damage);
        s = (uint16_t)(AT_U16(item, 0xB8) - (uint32_t)n);
        AT_U16(item, 0xB8) = s;
        if ((int16_t)s < 0)
            AT_U16(item, 0xB8) = 0;
    }
    destroyed = AT_I16(item, 0xB8) == 0;
    if (AT_I8(item, 0xB7) >= 0) {
        left = gfp_trunc_w(gfp_cvt_s_w(AT_I16(item, 0xB8), 0x80043104u), 0x80043108u);
        effect = 1;
    } else {
        left = -1;
        effect = 0;
    }
    CopyVec48(GPTR(const float, item), GPTR(float, pos));
    GVAR(float, pos + 4) = ie_add(GVAR(float, pos + 4), 2.0f, 0x8004312Cu);
    switch (AT_I32(AT_U32(item, 0), 0)) {
    case 1:
        if (left < 0)
            break;
        if (AT_I32(def, 4) != 4)
            break;
        PlayerMagicAttack(-1, item + 0x3C, fbits(0x3F4CCCCDu), AT_U32(AT_U32(item, 0), 0x3C), 0);
        ItemFree(item);
        break;
    case 2: {
        gaddr content = 0;
        if (AT_I16(item, 0xC4) >= 0)
            content = def_addr(AT_I16(item, 0xC4));
        if (content != 0 && (element & 0x200) && EnemyTypeFromName(GPTR(const char, content + 0x28)) == 0x1B &&
            AT_I32(def, 4) != 0x2B) {
            AT_I32(def, 4) = 1;
            AT_I16(item, 0xC4) = (int16_t)ItemDefFind(1, 3, STR_APPLE);
            call1(FN_SND_TRANSFORM, pos);
            effect = 1;
            AT_I16(item, 0xC6) = (int16_t)gfp_trunc_w(ie_mul(damage, 3.0f, 0x8004321Cu), 0x80043224u);
        }
        if (destroyed) {
            uint16_t fl = ItemAt(item)->flags;
            if ((fl & 0x200) && !(fl & 1)) {
                ItemAt(item)->flags = (uint16_t)(fl | 1);
                ItemReleaseContents(item, 0);
                if (AT_I32(def, 4) == 0x2B) {
                    call1(FN_SND_BARREL, pos);
                    missile_event(0x1B, -1, pos);
                }
            }
        }
        break;
    }
    case 3: {
        int32_t stage = 0;
        if (left < 0)
            break;
        if (!destroyed) {
            int32_t full = AT_I16(AT_U32(item, 0), 0x44), now = AT_I16(item, 0xB8);
            stage = 1;
            if (full < now)
                stage = (full * 2 < now) ? 3 : 2;
        }
        if (stage != AT_I8(item, 0xCA)) {
            int32_t model;
            AT_I8(item, 0xCA) = (int8_t)stage;
            if (stage != 0)
                AT_U8(item, 0xC7) = AT_U8(G_GENERATOR_RATES + (uint32_t)(stage - 1) * 4u, 0);
            if ((uint32_t)AT_U8(item, 0xCB) - 0x1Cu < 2u)
                AT_U8(item, 0xCB) = 0;
            if (AT_I8(item, 0xCB) == 0x1E)
                AT_U8(item, 0xCB) = 0;
            ItemGeneratorName(name, item);
            model = ItemFindModel(name);
            if (model < 0) {
                ItemFree(item);
            } else {
                MBSetObject(GPTR(MBNode, AT_U32(item, 4)), model);
                if (stage != 0) {
                    call1(FN_SND_GEN_HIT, pos);
                    break;
                }
                AT_I8(item, 0xB7) = -1;
                ItemAt(item)->flags &= 0xFFFE;
            }
        }
        if (stage != 0) {
            call1(FN_SND_GEN_HIT, pos);
            break;
        }
        call1(FN_SND_GEN_DEAD, pos);
        if (AT_I16(item, 0xC4) == 1 || AT_I16(item, 0xC4) == 4)
            call2(FN_IE_EFFECT_AT, 0x17, item + 0x2C);
        {
            int32_t i, n = I32(G_CREATURE_COUNT);
            for (i = 0; i < n; i++) {
                gaddr c = CREATURE(i);
                if (AT_U32(c, 0x26C) == item)
                    AT_U32(c, 0x26C) = 0;
            }
        }
        break;
    }
    case 4:
        AT_U8(item, 0xB2) = 1;
        ItemAt(item)->flags |= 1;
        AT_U32(item, 0xCC) |= 1;
        break;
    case 10: {
        gaddr blast_name = 0;
        int32_t sub;
        if (left < 0)
            break;
        if (effect && !destroyed && AT_I32(AT_U32(item, 0), 4) != 0x29) {
            MBNodeSetTexOverride(AT_U32(item, 4), -2, U32(G_ITEM_TEX_OVERRIDE), 0);
            MBNodeSetFlags(AT_U32(item, 4), 0x8000, 0);
        }
        sub = AT_I32(AT_U32(item, 0), 4);
        switch (sub) {
        case 0x29:
            if (AT_I16(item, 0xC6) >= 0) {
                ItemUpdateDamage(item);
                destroyed = 0;
            }
            break;
        case 0x2A:
            call2(FN_SND_DECOR2A, pos, (uint32_t)(int32_t)AT_I16(item, 0xB8));
            break;
        case 0x2C:
        case 0x2D:
            if (!destroyed) {
                call1(FN_SND_DECOR_HIT, pos);
                break;
            }
            effect = 0;
            left = -2;
            destroyed = 0;
            ItemAt(item)->flags |= 1;
            {
                gdl_guest_regs g = { { pos, gdl_fbits(30.0f), sub == 0x2C ? 0x14u : 0x15u, 0 } };
                gdl_guest_call(FN_IE_BLAST, &g);
            }
            call1(sub == 0x2C ? FN_SND_BAREXP : FN_SND_BARPOI, pos);
            blast_name = sub == 0x2C ? STR_BAREXP0 : STR_BARPOI0;
            MBNewObjectNodeByName(blast_name, AT_U32(item, 4) + 0x3C, AT_U32(AT_U32(item, 4), 0x18), 0x80800);
            break;
        default:
            if (!destroyed) {
                call1(FN_SND_DECOR_HIT, pos);
                break;
            }
            destroyed = 0;
            ItemAt(item)->flags |= 1;
            call1(FN_SND_BARREL, pos);
            break;
        }
        if (destroyed)
            ItemFree(item);
        break;
    }
    default:
        break;
    }
    if (effect) {
        int32_t e = EffectStartHitPlain(pos, element, destroyed);
        if (e >= 0)
        {
            const gaddr node = AT_U32(G_EFFECTS + (uint32_t)e * 0xD8u, 0);
            const int32_t bias = gfp_trunc_w(ie_mul(AT_F32(def, 0xC), -64.0f, 0x800435F0u), 0x80043600u);
            MBNodeSetDepthBias(node, (int16_t)bias, 1);
        }
    }
    gdl_guest_frame_release();
    return gfp_cvt_s_w(left, 0x80043614u);
}

/* 0x8004382C
 * Aim assist: the nearest item (within `range`, on screen, standing,
 * hittable: barrels 0x2B..0x2D, generators, decorations other than 0x29)
 * inside a cone around `dir` whose half angle is angle / 2 widening with
 * distance.  Barrels count at 0.9 times their distance, other non-generators
 * at 1.2 times.  The direction to it (unit) goes to `out_dir`, the item to
 * `out_item` (0 when none).  Returns the (weighted) distance, `range` when
 * nothing was found. */
float ItemAimAssist(const float *pos, const float *dir, float angle, float range, float *out_dir, gaddr *out_item)
{
    GDL_SAVED_OWN(0x40FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 fp (saved_width_own.py) */
    float c = gdl_cosf(angle * 0.5f), slope, best = range, best_dir[3];
    int32_t found = -1;

    slope = (1.0f - c) / range;
    CollGridObjectQueryBegin(pos, range);
    for (;;) {
        int32_t k = CollGridObjectQueryNext();
        gaddr it, def;
        float d[3], dist, flat;
        if (k < 0)
            break;
        it = item_addr(k);
        if ((int16_t)ItemAt(it)->flags == -1)
            continue;
        if (ItemAt(it)->flags & 0x100)
            continue;
        if (AT_I8(it, 0xB7) < 0)
            continue;
        def = AT_U32(it, 0);
        if (AT_I32(def, 0) == -1)
            continue;
        if (AT_I8(it, 0xB5) != 0)
            continue;
        if (EnemyIsOnScreen(it) == 0)
            continue;
        if (item_def(it)->type != 3) {
            if (item_def(it)->type != 2 && item_def(it)->type != 10)
                continue;
            if (item_def(it)->type == 2) {
                int32_t sub = AT_I32(def, 4);
                if (sub != 0x2B && sub != 0x2C && sub != 0x2D)
                    continue;
            }
            if (item_def(it)->type == 10 && AT_I32(def, 4) == 0x29)
                continue;
            if ((uint32_t)AT_I32(def, 4) - 0x2Bu < 3u && AT_I8(it, 0xB0) > 0)
                continue;
        }
        d[0] = AT_F32(it, 0x48) - pos[0];
        d[1] = AT_F32(it, 0x4C) - pos[1];
        d[2] = AT_F32(it, 0x50) - pos[2];
        if (AT_F32(def, 0x10) + AT_F32(def, 0x10) < fabsf(d[1]))
            continue;
        dist = VecNormalizeApprox(d);
        if (item_def(it)->type != 3) {
            if (AT_I32(def, 4) == 0x2C)
                dist = dist * fbits(0x3F666666u);
            else if (AT_I32(def, 4) == 0x2D)
                dist = dist * fbits(0x3F666666u);
            else
                dist = dist * fbits(0x3F99999Au);
        }
        if (range < dist)
            continue;
        flat = ApproxLength2D(d[0], d[2]);
        if (d[0] * dir[0] + d[2] * dir[2] < (dist * slope + c) * flat)
            continue;
        if (!(dist < best))
            continue;
        found = k;
        best = dist;
        best_dir[0] = d[0];
        best_dir[1] = d[1];
        best_dir[2] = d[2];
    }
    if (found >= 0) {
        out_dir[0] = best_dir[0];
        out_dir[1] = best_dir[1];
        out_dir[2] = best_dir[2];
        if (out_item != 0)
            *out_item = item_addr(found);
    } else if (out_item != 0) {
        *out_item = 0;
    }
    return best;
}

/* 0x80043BAC
 * The nearest shown, on-screen item within `radius` of `pos` (to *out_item,
 * 0 for none); returns its distance, -1 when there is none. */
float ItemNearestOnScreen(const float *pos, gaddr *out_item, float radius)
{
    GDL_SAVED_OWN(0x003F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 (saved_width_own.py) */
    float best = -1.0f;
    gaddr found = 0;

    CollGridObjectQueryBegin(pos, radius);
    for (;;) {
        int32_t k = CollGridObjectQueryNext();
        gaddr it;
        float d[3], dist;
        if (k < 0)
            break;
        it = item_addr(k);
        if ((int16_t)ItemAt(it)->flags == -1)
            continue;
        if (AT_I8(it, 0xB5) != 0)
            continue;
        if (EnemyIsOnScreen(it) == 0)
            continue;
        d[0] = AT_F32(it, 0x48) - pos[0];
        d[1] = AT_F32(it, 0x4C) - pos[1];
        d[2] = AT_F32(it, 0x50) - pos[2];
        dist = VecNormalizeApprox(d);
        if (best < 0.0f || dist < best) {
            found = it;
            best = dist;
        }
    }
    *out_item = found;
    return best;
}

/* 0x80043CDC
 * Class, subtype, amount (made positive except for food 1/3), pick-up flags
 * and name of an item definition.  For a random definition (class -1) the
 * values its choices share, 0 (no name) for those that differ. */
void ItemDefDescribe(gaddr def, int32_t *type, int32_t *subtype, int32_t *amount, uint32_t *flags, gaddr *name)
{
    GDL_SAVED_OWN(0x40FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 fp (saved_width_own.py) */
    if (AT_I32(def, 0) == -1) {
        int32_t i, n = AT_I32(def, 4);
        int32_t t, s, a, b_t, b_s, b_a;
        uint32_t f, b_f;
        gaddr nm, b_nm;
        gaddr choice = def;
        ItemDefDescribe(def_addr(AT_I16(def, 8)), &t, &s, &a, &f, &nm);
        for (i = 1; i < n; i++) {
            choice += 2;
            ItemDefDescribe(def_addr(AT_I16(choice, 8)), &b_t, &b_s, &b_a, &b_f, &b_nm);
            if (b_t != t)
                t = 0;
            if (b_s != s)
                s = 0;
            if (b_a != a)
                a = 0;
            if (b_f != f)
                f = 0;
            if (nm == 0 || b_nm == 0)
                nm = 0;
            else if (gdl_strcmp(GPTR(const char, nm), GPTR(const char, b_nm)) != 0)
                nm = 0;
        }
        *type = t;
        *subtype = s;
        *amount = a;
        *flags = f;
        *name = nm;
    } else {
        int16_t v;
        *type = AT_I32(def, 0);
        *subtype = AT_I32(def, 4);
        v = AT_I16(def, 0x40);
        *amount = v;
        if (AT_I32(def, 0) != 1 || AT_I32(def, 4) != 3)
            *amount = (int32_t)fabsf((float)v);
        *flags = AT_U32(def, 0x3C);
        *name = def + 0x28;
    }
}

/* 0x80043EF8
 * Debug label of the item nearest to `pos` (within 20, on screen): class,
 * name and amount; for triggers and rotators the kind of world object
 * driven.  Drawn at the item's screen position. */
void ItemDebugLabel(const float *pos)
{
    GDL_SAVED_OWN(0x001F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(0x60);
    gaddr item = 0, name;
    int32_t type, sub, amount, x, y;
    uint32_t flags;
    uint32_t *args = GPTR(uint32_t, frame + 0x10);

    ItemNearestOnScreen(pos, &item, 20.0f);
    if (item == 0)
        goto out;
    ItemDefDescribe(AT_U32(item, 0), &type, &sub, &amount, &flags, &name);
    ViewWorldToScreenInt(0, &x, &y, GPTR(const float, item + 0x2C));
    if (type == 2 && AT_I16(item, 0xC4) >= 0)
        ItemDefDescribe(def_addr(AT_I16(item, 0xC4)), &type, &sub, &amount, &flags, &name);
    if ((uint32_t)(x - 0x21) >= 0x1BFu)
        goto out;
    if (y < 0 || y >= 0x180)
        goto out;
    if (type == 1) {
        args[0] = STR_LABEL_FMT1;
        args[1] = U32(0x80129168u);
        args[2] = U32(G_POWERUP_NAMES + (uint32_t)sub * 4u);
        args[3] = (uint32_t)amount;
        args[4] = (uint32_t)(int32_t)AT_I8(item, 0xB4);
        TextPrintf(-x, 0x180 - y, 0, 0xFFFFFF, STR_LABEL_FMT1);
    } else if (type == 5 || type == 12) {
        gaddr fmt;
        if (AT_U32(item, 0xC4) == 0)
            goto out;
        if (type == 12)
            fmt = STR_LABEL_ROT;
        else if (sub == 0x14 || sub == 0x16)
            fmt = STR_LABEL_ROT + 8;
        else if (sub == 0x15 || sub == 0x17)
            fmt = STR_LABEL_ROT + 0x10;
        else if ((uint32_t)(sub - 0x19) < 2u)
            fmt = STR_LABEL_ROT + 0x18;
        else if ((uint32_t)(sub - 0x1B) < 3u)
            fmt = STR_LABEL_ROT + 0x20;
        else
            fmt = STR_LABEL_ROT + 0x28;
        gdl_call_i4(FN_IE_SPRINTF, G_TEXT_BUF, fmt, (uint32_t)y, 0);
        args[0] = STR_LABEL_FMT2;
        args[1] = G_TEXT_BUF;
        args[2] = AT_U32(item, 0xC4);
        args[3] = (uint32_t)(int32_t)AT_I8(item, 0xB4);
        TextPrintf(-x, 0x180 - y, 0, 0xFFFFFF, STR_LABEL_FMT2);
    } else {
        args[0] = STR_LABEL_FMT3;
        args[1] = U32(G_TYPE_NAMES + (uint32_t)type * 4u);
        args[2] = (uint32_t)(int32_t)AT_I8(item, 0xB4);
        TextPrintf(-x, 0x180 - y, 0, 0xFFFFFF, STR_LABEL_FMT3);
    }
out:
    (void)amount;
    gdl_guest_frame_release();
}

/* fill a positional sound slot (0x800442A4); cmp_pc is the C.LT.S of the length test, one per path of the original
 * (0x8004434C for a given slot, 0x800443FC in the search); the end computation is shared code */
static void sound_slot_fill(gaddr s, int32_t id, int32_t arg, int32_t volume, int32_t arg2, uint32_t cmp_pc)
{
    int32_t index = SoundIndex(id);
    float length;

    AT_I32(s, SS_SOUND) = index;
    AT_I32(s, SS_SOUND2) = index;
    AT_I32(s, SS_ID) = id;
    AT_I32(s, SS_ARG) = arg;
    AT_U32(s, SS_START) = U32(G_VBL_COUNT);
    if (volume >= 0)
        AT_I32(s, SS_VOLUME) = volume;
    AT_I32(s, SS_ARG2) = arg2;
    length = AT_F32(AT_U32(U32(G_SOUND_STATE), 0x14) + (uint32_t)AT_I32(s, SS_SOUND) * 0x1Cu, 0x14);
    if (gfp_lt(0.0f, length, cmp_pc)) {
        const float start = gfp_cvt_s_w(AT_I32(s, SS_START), 0x8004436Cu);
        const float end = ie_madd(length, 60.0f, start, 0x80044370u);
        AT_I32(s, SS_END) = gfp_trunc_w(end, 0x80044374u);
    } else
        AT_I32(s, SS_END) = -1;
}

/* 0x800442A4
 * Start a positional sound in a slot (0..11), or in the first free one of
 * slots 6..11 when `slot` is negative (nothing when all are busy).  The end
 * vblank is the start plus the sound's length (in seconds, 60 vblanks each),
 * -1 for a sound without length.  A negative volume keeps the slot's. */
void SoundSlotStart(int32_t slot, int32_t id, int32_t arg, int32_t volume, int32_t arg2)
{
    GDL_SAVED_OWN(0x00FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 (saved_width_own.py) */
    int32_t i;

    if (slot >= 0) {
        sound_slot_fill(G_SOUND_SLOTS + (uint32_t)slot * 0x20u, id, arg, volume, arg2, 0x8004434Cu);
        return;
    }
    for (i = 6; i < 12; i++) {
        gaddr s = G_SOUND_SLOTS + (uint32_t)i * 0x20u;
        if (AT_I32(s, SS_SOUND) < 0) {
            sound_slot_fill(s, id, arg, volume, arg2, 0x800443FCu);
            return;
        }
    }
}
