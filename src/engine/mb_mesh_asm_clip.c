/* MB renderer, mesh drawing: the hand-written assembly polygon clipper (0x800C1AC0 and the fragments it jumps to).
 *
 * The clipped assembly walkers keep the transformed vertices of a strip in a ring of four 64-byte records (ctx+0x154) and call
 * the clipper through G_MESH_CLIPPER (0x80157E80 holds 0x800C1AC0) when the triangle formed by the last three records is not
 * wholly inside.  This is NOT the C polygon clipper MBMeshClipTriangle (0x800BA818, mb_draw_clipc.c): it has no trace ring and
 * its packet and list structures differ.
 *
 * The routine is written in assembly with a private register convention between its fragments; this file keeps the registers
 * as named variables and the fragments as static functions (the three subroutines 0x800C1858, 0x800C18EC, 0x800C1A18 and the
 * FIFO room request 0x800C2970).  The sections of the code:
 *
 *   1. 0x800C1AC0  fill the records of the three vertices (a vertex whose marker word +0 is 0 is filled from the caches),
 *                  and make the polygon list [oldest, middle, newest, 0].
 *   2. 0x800C1D78  for each of the five planes in ctx+0xF4 (near, right, left, top, bottom): if every vertex of the polygon
 *                  is outside, the polygon is dropped; otherwise the run of vertices outside the plane is replaced by two new
 *                  vertices on it (vertex records from ring+0x100 up, 0x40 bytes each) and the polygon is rebuilt in the
 *                  other list block.
 *   3. 0x800C1F0C  one packet to the Glide FIFO: header, then x, y, w, and 4 (mode 0: 3) texture words a vertex.
 *
 * Every vertex record: +0 marker (its own address when filled), +4 position slot, +8 uv slot, +0xC shade slot, +0x10 x, +0x14 y,
 * +0x18 z (the clip-space position), +0x1C W, +0x20 outcode, +0x24..+0x34 the five interpolated words.
 *
 * Quirks of the original that are kept:
 *   - The second new vertex of a plane is only computed when something needs it (clip_finish_pending): the polygon list of the
 *     next plane is first tested without it, and the packet writer finishes it.  A vertex under construction keeps the address
 *     of its list slot in its +4 word (its position slot is lost; the ring never reads it again).
 *   - Outcode bit 0 (near) of a new vertex is the condition code fcc3 that cfc1 returns: whatever the walker's last compare
 *     left there (the walker's "z < near" compare of its newest vertex).  The clipper never sets it and never uses the bit
 *     again.  MBMeshAsmClipTriRegs takes it as an input; MBMeshAsmClipTri uses 0.
 *   - W of a vertex at z == 0 is the context's largest W (ctx+0x140) instead of 1 / z.
 *   - The packet loop stores the last computed W (register f5) into t0+0x1C once a vertex: when no plane produced a new vertex
 *     (t0 = ring+0x100, an unused record) the word receives f5 as the caller left it (dead data: a record that is only
 *     written before it is read).  MBMeshAsmClipTriRegs takes that register as an input; MBMeshAsmClipTri uses 0.
 *
 * Floating point: the three fragments (0x800C1858, 0x800C18EC, 0x800C1A18) follow the precise single-precision contract (see the
 * comment at struct Clip): per-instruction events at the raw PCs, raw instruction order, and the register bank published at a trap.
 * The whole routine below does not report its own FP instructions yet (report == 0).
 *
 * The register convention of the walker fragments is not touched here; this routine is entered with a0 = ctx (standard ABI). */
#include "gdl_fp.h"
#include <xmmintrin.h>
#include "mb_mesh_asm.h"

#define U32(a) GVAR(uint32_t, (a))
#define F32(a) GVAR(float, (a))

/* mesh context fields not named in MBMeshCtx (mb_draw.h) */
#define CTX_GC 0x08u
#define CTX_COUNT_ADV 0x98u     /* strip_bytes: receives the size reserved in the FIFO (0x154 / 0x124) */
#define CTX_FIFO_PTR 0x18u      /* pad_18: receives the FIFO write pointer after the packet */
#define CTX_MODE 0xB0u
#define CTX_OUTSIDE 0xF4u
#define CTX_HDR_FC 0xFCu
#define CTX_RING_INDEX 0x104u
#define CTX_UV_OFS_S 0x10Cu
#define CTX_UV_OFS_T 0x110u
#define CTX_UV_SCALE_S 0x114u
#define CTX_UV_SCALE_T 0x118u
#define CTX_V_HALFW 0x124u
#define CTX_V_HALFH 0x128u
#define CTX_V_WSCALE 0x12Cu
#define CTX_V_XCENTER 0x130u
#define CTX_V_YCENTER 0x134u
#define CTX_V_NEAR 0x138u
#define CTX_ONE 0x13Cu          /* 1.0 */
#define CTX_MAX_W 0x140u        /* the largest W (0x477FFF00) */
#define CTX_POS_CACHE 0x148u
#define CTX_SHADE_CACHE 0x14Cu
#define CTX_UV_CACHE 0x150u
#define CTX_RING 0x154u
#define CTX_LIST_BLOCK 0x158u
#define CTX_LIST_XOR 0x15Cu     /* the two list blocks are blk and blk ^ this */

#define GC_FIFO_PTR 0x374u
#define GC_FIFO_ROOM 0x37Cu


#define VERTEX_NEW_BASE 0x100u  /* new vertex records start here in the ring: ring + 0x100, +0x140, ... */
#define PKT_HDR_UV 0x00C2A00Bu  /* packet header for 7-word vertices (mode != 0) before the count and flag are or-ed in */
#define PKT_HDR_PLAIN 0x00C0A80Bu /* ... for 6-word vertices (mode == 0) */
#define PKT_RESERVE_UV 0x154u   /* FIFO bytes reserved: 4 + 12 * 28 */
#define PKT_RESERVE_PLAIN 0x124u /* 4 + 12 * 24 */

static uint64_t clip_sx32(uint32_t v) { return (uint64_t)(int64_t)(int32_t)v; }

/* ---- Precise single-precision FP (the contract of src/libc/dtoa_guest.c, in single precision) ----
 * The fragments are reported instruction by instruction: every ADD/SUB/MUL/RECIP/DIV/C.cond is given to
 * gdl_guest_fp_instruction at its raw PC with the causes the host raised for exactly that operation (the guest runs in the
 * host's MXCSR rounding mode; a compare with a NaN operand is Invalid).  An instruction whose cause is enabled traps before it
 * writes its result, so the register bank the guest sees at the trap is published first.  Every register, memory word and
 * condition code the original has changed up to that point is in the state below because the C follows the raw order (loads
 * included).  NEG.S raises no event of its own: the NaN it can see was already reported by the C.UEQ.S on the same operand.
 * A call from the whole routine (report == 0) does not report. */
typedef struct Clip {
    gaddr ctx;
    uint32_t fcc3;  /* condition code 3 at the entry: outcode bit 0 of every new vertex */
    uint32_t fcc;
    gaddr t0;       /* record the next new vertex is built in (ring + 0x100 + 0x40 * n) */
    gaddr a, b;     /* the edge: a is outside the plane, b inside (s7, t8) */
    gaddr a2;       /* record the last fragment handled (a2) */
    int32_t s6;     /* 0: no vertex pending, -1: edge prepared (the f registers hold it), 1: vertex built and linked, W not yet stored */
    uint32_t plane; /* 0..4 (s2) */
    uint64_t t9, gp;
    float f5;       /* 1 / z of the last vertex built, or the largest W */
    float dz, dx, dy, d24, d28, d2c, d30, d34;      /* f7 f8 f9 f10 f11 f12 f13 f14: b - a, then the new vertex */
    float az, ax, ay, a24, a28, a2c, a30, a34;      /* f15 f17 f19 f22 f20 f16 f18 f21: the vertex a */
    float t, f24, f25;                               /* f23, f24, f25 */
    int report;                                      /* report the FP instructions (the fragment entries) */
    const MBAsmClipFragmentRegs *frag;               /* the registers the fragment was entered with */
} Clip;

static float clip_frag_float(uint32_t bits) { float f; __builtin_memcpy(&f, &bits, sizeof f); return f; }
static uint32_t clip_frag_bits(float f) { uint32_t bits; __builtin_memcpy(&bits, &f, sizeof bits); return bits; }
static Clip clip_fragment_load(const MBAsmClipFragmentRegs *in)
{
    Clip r = { 0 };
    r.ctx = (uint32_t)in->gpr[4]; r.a2 = (uint32_t)in->gpr[6]; r.t0 = (uint32_t)in->gpr[8];
    r.plane = (uint32_t)in->gpr[18]; r.s6 = (int32_t)in->gpr[22]; r.a = (uint32_t)in->gpr[23]; r.b = (uint32_t)in->gpr[24];
    r.t9 = in->gpr[25]; r.gp = in->gpr[28]; r.fcc = in->fcc & 0xFFu; r.fcc3 = (r.fcc >> 3) & 1u;
    r.f5 = clip_frag_float((uint32_t)in->fpr[5]);
    r.dz = clip_frag_float((uint32_t)in->fpr[7]); r.dx = clip_frag_float((uint32_t)in->fpr[8]); r.dy = clip_frag_float((uint32_t)in->fpr[9]);
    r.d24 = clip_frag_float((uint32_t)in->fpr[10]); r.d28 = clip_frag_float((uint32_t)in->fpr[11]); r.d2c = clip_frag_float((uint32_t)in->fpr[12]);
    r.d30 = clip_frag_float((uint32_t)in->fpr[13]); r.d34 = clip_frag_float((uint32_t)in->fpr[14]);
    r.az = clip_frag_float((uint32_t)in->fpr[15]); r.a2c = clip_frag_float((uint32_t)in->fpr[16]); r.ax = clip_frag_float((uint32_t)in->fpr[17]);
    r.a30 = clip_frag_float((uint32_t)in->fpr[18]); r.ay = clip_frag_float((uint32_t)in->fpr[19]); r.a28 = clip_frag_float((uint32_t)in->fpr[20]);
    r.a34 = clip_frag_float((uint32_t)in->fpr[21]); r.a24 = clip_frag_float((uint32_t)in->fpr[22]);
    r.t = clip_frag_float((uint32_t)in->fpr[23]); r.f24 = clip_frag_float((uint32_t)in->fpr[24]); r.f25 = clip_frag_float((uint32_t)in->fpr[25]);
    r.report = 1;
    r.frag = in;
    return r;
}
static void clip_fragment_store(MBAsmClipFragmentRegs *out, const Clip *r)
{
#define PUT_FPR(reg, value) out->fpr[reg] = (out->fpr[reg] & UINT64_C(0xFFFFFFFF00000000)) | clip_frag_bits(value)
    out->gpr[8] = clip_sx32(r->t0); out->gpr[6] = clip_sx32(r->a2); out->gpr[22] = clip_sx32((uint32_t)r->s6);
    out->gpr[25] = r->t9; out->gpr[28] = r->gp;
    PUT_FPR(5, r->f5); PUT_FPR(7, r->dz); PUT_FPR(8, r->dx); PUT_FPR(9, r->dy);
    PUT_FPR(10, r->d24); PUT_FPR(11, r->d28); PUT_FPR(12, r->d2c); PUT_FPR(13, r->d30); PUT_FPR(14, r->d34);
    PUT_FPR(15, r->az); PUT_FPR(16, r->a2c); PUT_FPR(17, r->ax); PUT_FPR(18, r->a30); PUT_FPR(19, r->ay);
    PUT_FPR(20, r->a28); PUT_FPR(21, r->a34); PUT_FPR(22, r->a24); PUT_FPR(23, r->t); PUT_FPR(24, r->f24); PUT_FPR(25, r->f25);
#undef PUT_FPR
    out->fcc = r->fcc & 0xFFu;
}

/* the bank the guest sees when the instruction about to be reported traps */
static void clip_trap_publish(const Clip *r)
{
    MBAsmClipFragmentRegs out = *r->frag;
    const int fr1 = (gdl_guest_cp0_read32(12u) & 0x04000000u) != 0;

    clip_fragment_store(&out, r);
    for (unsigned i = 1; i < 32u; ++i)
        gdl_guest_gpr_out_set(i, out.gpr[i]);
    for (unsigned i = 0; i < 32u; ++i)
        if (fr1 || !(i & 1u))
            gdl_guest_fpr_out_set(i, out.fpr[i]);
}
/* the FCR31 enable bits (V 11, Z 10, O 9, U 8, I 7) as GDL_FP_* cause bits */
static uint32_t clip_enabled_causes(void)
{
    const uint32_t e = gdl_guest_fcr31_read32();
    return (((e >> 11) & 1u) ? GDL_FP_INVALID : 0u) | (((e >> 10) & 1u) ? GDL_FP_DIVZERO : 0u) |
           (((e >> 9) & 1u) ? GDL_FP_OVERFLOW : 0u) | (((e >> 8) & 1u) ? GDL_FP_UNDERFLOW : 0u) |
           (((e >> 7) & 1u) ? GDL_FP_INEXACT : 0u);
}
static void clip_fp_report(const Clip *r, uint32_t causes, uint32_t pc)
{
    if (!r->report)
        return;
    if (causes != 0u && r->frag != 0 && (causes & clip_enabled_causes()) != 0u)
        clip_trap_publish(r);
    gdl_guest_fp_instruction(causes, pc);
}
/* the host operation, out of line so that the exception flags belong to this one instruction */
__attribute__((noinline)) static float clip_s_add(float a, float b) { return a + b; }
__attribute__((noinline)) static float clip_s_sub(float a, float b) { return a - b; }
__attribute__((noinline)) static float clip_s_mul(float a, float b) { return a * b; }
__attribute__((noinline)) static float clip_s_div(float a, float b) { return a / b; }
static float clip_fp_arith(const Clip *r, float (*op)(float, float), float a, float b, uint32_t pc)
{
    const unsigned before = _mm_getcsr();
    unsigned flags;
    uint32_t causes = 0u;
    float v;

    _mm_setcsr(before & ~0x3Fu);
    v = op(a, b);
    flags = _mm_getcsr() & 0x3Fu;
    _mm_setcsr(before);
    if (flags & 0x01u) causes |= GDL_FP_INVALID;
    if (flags & 0x04u) causes |= GDL_FP_DIVZERO;
    if (flags & 0x08u) causes |= GDL_FP_OVERFLOW;
    if (flags & 0x10u) causes |= GDL_FP_UNDERFLOW;
    if (flags & 0x20u) causes |= GDL_FP_INEXACT;
    clip_fp_report(r, causes, pc);
    return v;
}
static float fp_add(const Clip *r, float a, float b, uint32_t pc) { return clip_fp_arith(r, clip_s_add, a, b, pc); }
static float fp_sub(const Clip *r, float a, float b, uint32_t pc) { return clip_fp_arith(r, clip_s_sub, a, b, pc); }
static float fp_mul(const Clip *r, float a, float b, uint32_t pc) { return clip_fp_arith(r, clip_s_mul, a, b, pc); }
static float fp_div(const Clip *r, float a, float b, uint32_t pc) { return clip_fp_arith(r, clip_s_div, a, b, pc); }
static float fp_recip(const Clip *r, float a, uint32_t pc) { return clip_fp_arith(r, clip_s_div, 1.0f, a, pc); }
/* MADD.S fd = fs * ft + fr: the product is rounded first (not fused); one event with the causes of both steps */
static float fp_madd(const Clip *r, float fs, float ft, float fr, uint32_t pc)
{
    const unsigned before = _mm_getcsr();
    unsigned flags;
    uint32_t causes = 0u;
    float p, v;

    _mm_setcsr(before & ~0x3Fu);
    p = clip_s_mul(fs, ft);
    v = clip_s_add(p, fr);
    flags = _mm_getcsr() & 0x3Fu;
    _mm_setcsr(before);
    if (flags & 0x01u) causes |= GDL_FP_INVALID;
    if (flags & 0x04u) causes |= GDL_FP_DIVZERO;
    if (flags & 0x08u) causes |= GDL_FP_OVERFLOW;
    if (flags & 0x10u) causes |= GDL_FP_UNDERFLOW;
    if (flags & 0x20u) causes |= GDL_FP_INEXACT;
    clip_fp_report(r, causes, pc);
    return v;
}
/* C.cond.S into fcc[cc]: Invalid when either operand is a NaN; the condition code is written only when the instruction does not
 * trap.  ordered is the condition for ordered operands, unordered its value for a NaN operand. */
static void fp_compare(Clip *r, unsigned cc, int ordered, int unordered, float a, float b, uint32_t pc)
{
    const int nan = a != a || b != b;
    const int value = nan ? unordered : ordered;

    clip_fp_report(r, nan ? GDL_FP_INVALID : 0u, pc);
    r->fcc = (r->fcc & ~(UINT32_C(1) << cc)) | ((uint32_t)(value != 0) << cc);
    if (r->report)
        gdl_guest_fcc_write(cc, (uint32_t)(value != 0));
}

/* The outcode of a new vertex (x, y, z) from the compares into fcc4..fcc7 and the xor with 0xA (cfc1 / srl 27 / xori 0xA); pc is
 * the address of the NEG.S (0x800C18C8 or 0x800C1A88). */
static uint32_t new_outcode(Clip *r, uint32_t pc)
{
    uint32_t code;

    r->f24 = -r->dz;                                                    /* neg.s */
    fp_compare(r, 6, r->dy <= r->dz, 0, r->dy, r->dz, pc + 4u);       /* c.le.s fcc6, y, z */
    fp_compare(r, 4, r->dx <= r->dz, 0, r->dx, r->dz, pc + 8u);       /* c.le.s fcc4, x, z */
    fp_compare(r, 7, r->dy < r->f24, 0, r->dy, r->f24, pc + 12u);     /* c.lt.s fcc7, y, -z */
    fp_compare(r, 5, r->dx < r->f24, 0, r->dx, r->f24, pc + 16u);     /* c.lt.s fcc5, x, -z */
    code = r->fcc3 & 1u;
    if (!((r->fcc >> 4) & 1u)) code |= MB_MESH_OUT_RIGHT;
    if ((r->fcc >> 5) & 1u) code |= MB_MESH_OUT_LEFT;
    if (!((r->fcc >> 6) & 1u)) code |= MB_MESH_OUT_TOP;
    if ((r->fcc >> 7) & 1u) code |= MB_MESH_OUT_BOTTOM;
    return code;
}

/* 0x800C18EC (with the plane routines 0x800C1900 .. 0x800C197C and the common part 0x800C1980)
 * Prepare the vertex where the edge a -> b crosses plane r->plane: t = num / den in r->t, the differences b - a in
 * dz .. d34 and the values of a in az .. a34.  A vertex that is waiting for its W (s6 != 0) is completed first: the last W is
 * stored and t0 moves to the next record.  The original jumps through the table at ctx+0x198 + 4 * plane; the plane routines
 * are:  0 near: num = near - a.z, den = b.z - a.z;  1 right: num = a.x - a.z, den = num - (b.x - b.z);  2 left (x + z), 3 top
 * (y - z), 4 bottom (y + z) likewise.  den == 0 gives t = 1.0.  Leaves s6 = -1.
 * The loads and operations are in the raw order (the registers keep their names: t = f23, f24, dz = f7 ...), so that the
 * registers at an FP trap are the original's. */
static void clip_edge(Clip *r)
{
    gaddr ctx = r->ctx, a = r->a, b = r->b;
    int den_zero;

    r->t9 = clip_sx32(U32(ctx + 0x198u + 4u * r->plane));  /* 0x800C18F4 */
    r->az = F32(a + 0x18);                                  /* 0x800C18FC, the delay slot of the jump */
    switch (r->plane) {
    case 0:                                                 /* 0x800C1900 */
        r->t = F32(ctx + CTX_V_NEAR);
        r->f24 = F32(b + 0x18);
        r->t = fp_sub(r, r->t, r->az, 0x800C1908u);
        r->f24 = fp_sub(r, r->f24, r->az, 0x800C1910u);
        break;
    case 1:                                                 /* 0x800C1914 */
        r->t = F32(a + 0x10);
        r->f24 = F32(b + 0x10);
        r->dz = F32(b + 0x18);
        r->t = fp_sub(r, r->t, r->az, 0x800C1920u);
        r->f24 = fp_sub(r, r->f24, r->dz, 0x800C1924u);
        r->f24 = fp_sub(r, r->t, r->f24, 0x800C192Cu);
        break;
    case 2:                                                 /* 0x800C1930 */
        r->t = F32(a + 0x10);
        r->f24 = F32(b + 0x10);
        r->dz = F32(b + 0x18);
        r->t = fp_add(r, r->t, r->az, 0x800C193Cu);
        r->f24 = fp_add(r, r->f24, r->dz, 0x800C1940u);
        r->f24 = fp_sub(r, r->t, r->f24, 0x800C1948u);
        break;
    case 3:                                                 /* 0x800C194C */
        r->t = F32(a + 0x14);
        r->f24 = F32(b + 0x14);
        r->dz = F32(b + 0x18);
        r->t = fp_sub(r, r->t, r->az, 0x800C1958u);
        r->f24 = fp_sub(r, r->f24, r->dz, 0x800C195Cu);
        r->f24 = fp_sub(r, r->t, r->f24, 0x800C1964u);
        break;
    default:                                                /* 0x800C1968 */
        r->t = F32(a + 0x14);
        r->f24 = F32(b + 0x14);
        r->dz = F32(b + 0x18);
        r->t = fp_add(r, r->t, r->az, 0x800C1974u);
        r->f24 = fp_add(r, r->f24, r->dz, 0x800C1978u);
        r->f24 = fp_sub(r, r->t, r->f24, 0x800C197Cu);
        break;
    }
    /* 0x800C1980 */
    r->dx = F32(b + 0x10);
    r->f25 = fp_sub(r, r->t, r->t, 0x800C1984u);
    r->ax = F32(a + 0x10);
    r->dy = F32(b + 0x14);
    r->dx = fp_sub(r, r->dx, r->ax, 0x800C1990u);
    r->ay = F32(a + 0x14);
    r->dz = F32(b + 0x18);
    r->dy = fp_sub(r, r->dy, r->ay, 0x800C199Cu);
    r->az = F32(a + 0x18);
    r->d24 = F32(b + 0x24);
    r->dz = fp_sub(r, r->dz, r->az, 0x800C19A8u);
    r->a24 = F32(a + 0x24);
    r->d28 = F32(b + 0x28);
    r->d24 = fp_sub(r, r->d24, r->a24, 0x800C19B4u);
    r->a28 = F32(a + 0x28);
    r->d2c = F32(b + 0x2C);
    r->d28 = fp_sub(r, r->d28, r->a28, 0x800C19C0u);
    r->a2c = F32(a + 0x2C);
    r->d30 = F32(b + 0x30);
    r->d2c = fp_sub(r, r->d2c, r->a2c, 0x800C19CCu);
    r->a30 = F32(a + 0x30);
    /* c.ueq.s fcc0, den, 0: den == 0 or unordered */
    den_zero = !(r->f24 < r->f25) && !(r->f24 > r->f25);
    fp_compare(r, 0, den_zero, 1, r->f24, r->f25, 0x800C19D4u);
    r->d34 = F32(b + 0x34);
    r->d30 = fp_sub(r, r->d30, r->a30, 0x800C19DCu);
    r->a34 = F32(a + 0x34);                                 /* 0x800C19E4, the delay slot of the branch */
    if (!den_zero) {
        r->t = fp_div(r, r->t, r->f24, 0x800C19E8u);
        r->d34 = fp_sub(r, r->d34, r->a34, 0x800C19F0u);
    } else {                                                /* 0x800C1A04 */
        r->d34 = fp_sub(r, r->d34, r->a34, 0x800C1A04u);
        r->t = F32(ctx + CTX_ONE);
    }
    if (r->s6 != 0) {                                       /* 0x800C19F4 */
        F32(r->t0 + 0x1C) = r->f5;
        r->t0 = r->t0 + 0x40;
    }
    r->s6 = -1;
}

/* The first part of 0x800C1858 / 0x800C1A18 (and of the inline copy at 0x800C1F14): the vertex t0 = a + t * (b - a), written to
 * its record without W and outcode; f5 = 1 / z, or the largest W when z == 0.  base is the address of the routine. */
static void clip_build(Clip *r, uint32_t base)
{
    gaddr t0 = r->t0;
    int z_zero;

    r->f25 = fp_sub(r, r->t, r->t, base);
    r->dz = fp_mul(r, r->dz, r->t, base + 0x04u);
    r->dx = fp_mul(r, r->dx, r->t, base + 0x08u);
    r->dy = fp_mul(r, r->dy, r->t, base + 0x0Cu);
    r->d24 = fp_mul(r, r->d24, r->t, base + 0x10u);
    r->d28 = fp_mul(r, r->d28, r->t, base + 0x14u);
    r->d2c = fp_mul(r, r->d2c, r->t, base + 0x18u);
    r->d30 = fp_mul(r, r->d30, r->t, base + 0x1Cu);
    r->d34 = fp_mul(r, r->d34, r->t, base + 0x20u);
    r->dz = fp_add(r, r->dz, r->az, base + 0x24u);
    r->dx = fp_add(r, r->dx, r->ax, base + 0x28u);
    r->dy = fp_add(r, r->dy, r->ay, base + 0x2Cu);
    r->d24 = fp_add(r, r->d24, r->a24, base + 0x30u);
    /* c.ueq.s fcc0, z, 0 */
    z_zero = !(r->dz < r->f25) && !(r->dz > r->f25);
    fp_compare(r, 0, z_zero, 1, r->dz, r->f25, base + 0x34u);
    r->d28 = fp_add(r, r->d28, r->a28, base + 0x3Cu);       /* the delay slot of the branch */
    if (z_zero)
        r->f5 = F32(r->ctx + CTX_MAX_W);                    /* 0x800C2198 / 0x800C21A0 */
    else
        r->f5 = fp_recip(r, r->dz, base + 0x40u);
    r->d2c = fp_add(r, r->d2c, r->a2c, base + 0x44u);
    r->d30 = fp_add(r, r->d30, r->a30, base + 0x48u);
    r->d34 = fp_add(r, r->d34, r->a34, base + 0x4Cu);
    F32(t0 + 0x18) = r->dz;
    F32(t0 + 0x10) = r->dx;
    F32(t0 + 0x14) = r->dy;
    F32(t0 + 0x24) = r->d24;
    F32(t0 + 0x28) = r->d28;
    F32(t0 + 0x2C) = r->d2c;
    F32(t0 + 0x30) = r->d30;
    F32(t0 + 0x34) = r->d34;
}

/* 0x800C1858: build the vertex that was prepared (clip_edge) and, in the same call, prepare the next edge (the code falls
 * into 0x800C18EC): clip_edge then stores the W of this vertex and moves on to the next record. */
static void clip_build_then_edge(Clip *r)
{
    uint32_t code;
    clip_build(r, 0x800C1858u);
    code = new_outcode(r, 0x800C18C8u);
    r->gp = clip_sx32(code);
    U32(r->t0 + 0x20) = code;
    clip_edge(r);
}

/* 0x800C1A18: build the prepared vertex, link it into the polygon list slot saved in its +4 word and give it its outcode;
 * returns with s6 = 1 (built, W not yet stored) and a2 = the record. */
static void clip_finish_pending(Clip *r)
{
    gaddr t0 = r->t0, slot;
    uint32_t code;

    clip_build(r, 0x800C1A18u);
    code = new_outcode(r, 0x800C1A88u);
    slot = U32(t0 + 4);
    U32(slot + 8) = t0;
    r->a2 = t0;
    r->gp = clip_sx32(code);
    U32(t0 + 0x20) = code;
    r->s6 = 1;
}

/* 0x800C2970: ask for room in the FIFO (the bytes in t3, the ring and the last record in a1 / a2 as the original leaves
 * them: the model logs them as file and line). */
static void fifo_make_room(uint32_t bytes, gaddr a1, gaddr a2, uint32_t a3)
{
    gdl_call_i4(FN_GR_MAKE_ROOM, bytes, a1, a2, a3);
}

void MBMeshAsmClipBuildThenEdgeEntry(MBAsmClipFragmentRegs *regs) { Clip r = clip_fragment_load(regs); clip_build_then_edge(&r); clip_fragment_store(regs, &r); }
void MBMeshAsmClipEdgeDispatchEntry(MBAsmClipFragmentRegs *regs) { Clip r = clip_fragment_load(regs); clip_edge(&r); clip_fragment_store(regs, &r); }
void MBMeshAsmClipFinishPendingEntry(MBAsmClipFragmentRegs *regs) { Clip r = clip_fragment_load(regs); clip_finish_pending(&r); clip_fragment_store(regs, &r); }

/* Fill the record of a vertex that no earlier triangle filled (marker word 0) from the position, shade and uv caches: position
 * (+0x10 x, +0x14 y, +0x18 z, +0x1C W, +0x20 outcode), the uv with the texture animation (+0x24, +0x28), and the two words
 * +0x2C / +0x30 by mesh mode (mode < 3: the shade pair, 3: the clip-space x, y, above 3: the raw uv).  The original has this
 * code three times (one copy per vertex); pc is the address of the first MADD.S of the copy. */
static void fill_vertex(const Clip *r, gaddr ctx, gaddr rec, int32_t mode3, uint32_t pc)
{
    gaddr pos_cache = U32(ctx + CTX_POS_CACHE), shade_cache = U32(ctx + CTX_SHADE_CACHE), uv_cache = U32(ctx + CTX_UV_CACHE);
    uint32_t pos_slot = U32(rec + 4), uv_slot = U32(rec + 8), shade_slot, code;
    gaddr pos = (pos_slot << 5) + pos_cache, uv, shade;
    float x = F32(pos + 0x0C), y = F32(pos + 0x10), z = F32(pos + 0x14), w = F32(pos + 8), s, t, u, v, f26, f27;

    code = U32(pos + 0x18);
    F32(rec + 0x10) = x;
    F32(rec + 0x14) = y;
    F32(rec + 0x18) = z;
    F32(rec + 0x1C) = w;
    U32(rec + 0x20) = code;
    shade_slot = U32(rec + 0xC);
    uv = (uv_slot << 3) + uv_cache;
    s = F32(uv);
    t = F32(uv + 4);
    u = fp_madd(r, F32(ctx + CTX_UV_SCALE_S), s, F32(ctx + CTX_UV_OFS_S), pc);          /* madd.s f0, f6, f3, f0 */
    v = fp_madd(r, F32(ctx + CTX_UV_SCALE_T), t, F32(ctx + CTX_UV_OFS_T), pc + 8u);     /* madd.s f1, f4, f2, f1 */
    shade = (shade_slot << 3) + shade_cache;
    f26 = F32(shade);
    f27 = F32(shade + 4);
    F32(rec + 0x24) = u;
    F32(rec + 0x28) = v;
    if (mode3 >= 0) {
        f26 = x;
        f27 = y;
        if (mode3 != 0) {
            f26 = F32(uv);
            f27 = F32(uv + 4);
        }
    }
    F32(rec + 0x2C) = f26;
    F32(rec + 0x30) = f27;
    U32(rec) = rec;
}

/* 0x800C1AC0
 * Clip the triangle of the three newest ring records (list [ring[idx-2], ring[idx-1], ring[idx]]) against the planes in
 * c->outside and write what is left to the Glide FIFO as one packet of up to 12 vertices.  Nothing is written when the
 * polygon is wholly outside one plane.  Also sets c->strip_bytes (+0x98) to the size reserved in the FIFO and c->pad_18 (+0x18) to
 * the new write pointer.  The plane routines are picked by the plane number here; the original jumps through the table at
 * ctx+0x198 + 4 * plane.
 *
 * The control flow is the original's (the registers keep their names in the comments: s0 blk, s1 bit, s4 / t9 the cursors of the
 * polygon list, s5 mask, t1 out, t2 nbytes); the list is a sequence of record addresses ended by a 0 word and the scans wrap round
 * the end of the list, which is why the cursors and the labels are not loops of their own. */
void MBMeshAsmClipTriRegs(MBMeshCtx *c, const MBAsmClipRegs *in)
{
    /* Entering 0x800C1AC0 saves these registers in the guest frame and every exit restores the 32-bit values. */
    gdl_guest_saved_mark(0x40FF0000u);
    gaddr ctx = gdl_guest(c);
    Clip r;
    gaddr blk, out, ring, gc, s4, t9, v0;
    uint32_t idx, mask, bit, s7, gp, nbytes, reserve, room, hdr, mode, flag;
    int32_t mode3;
    float f0, f1, f2, f3, f4, f7, f8, f9, f10, f11, f12, f13;

    blk = U32(ctx + CTX_LIST_BLOCK);
    idx = U32(ctx + CTX_RING_INDEX);
    r.s6 = 0;
    r.report = 1;   /* every FP instruction is reported at its raw PC; a trap compares memory (no register bank: r.frag 0) */
    r.fcc = 0;
    r.frag = 0;
    r.ctx = ctx;
    r.f5 = in->f5;
    r.fcc3 = in->fcc3;
    U32(blk + 0xC) = 0;
    mode3 = (int32_t)(U32(ctx + CTX_MODE) - 3u);
    ring = U32(ctx + CTX_RING);
    r.a2 = (idx << 6) + ring;
    U32(blk + 8) = r.a2;
    if (U32(r.a2) == 0)
        fill_vertex(&r, ctx, r.a2, mode3, 0x800C1BBCu);
    idx = (idx - 1) & 3;
    r.a2 = (idx << 6) + ring;
    U32(blk + 4) = r.a2;
    if (U32(r.a2) == 0)
        fill_vertex(&r, ctx, r.a2, mode3, 0x800C1C78u);
    idx = (idx - 1) & 3;
    r.a2 = (idx << 6) + ring;
    U32(blk) = r.a2;
    if (U32(r.a2) == 0)
        fill_vertex(&r, ctx, r.a2, mode3, 0x800C1D34u);

    /* 0x800C1D78 */
    out = blk + 0x40;
    r.t0 = ring + VERTEX_NEW_BASE;
    nbytes = 0xC0;
    bit = 1;
    mask = U32(ctx + CTX_OUTSIDE);
    r.plane = 0;
    s7 = 0;
    t9 = 0;
    goto plane_start;

all_outside: /* 0x800C1D94: every vertex of the list is outside the plane; the pending vertex may save the polygon */
    if (r.s6 >= 0)
        return;
    clip_finish_pending(&r);
    gp = U32(r.a2 + 0x20);
    s7 &= gp;
    t9 = blk - 4;
    if (s7 != 0)
        return;
    r.a2 = U32(blk);
    goto find_outside;

next_plane: /* 0x800C1DBC */
    r.plane++;
    bit <<= 1;
    if (r.plane == 5)
        goto planes_done;
plane_start: /* 0x800C1DCC */
    s7 = mask & bit;
    r.a2 = U32(blk);
    if (s7 == 0)
        goto next_plane;
    s4 = blk + 4;
    do { /* s7 keeps the plane bit only while every vertex has it in its outcode */
        gp = U32(r.a2 + 0x20);
        r.a2 = U32(s4);
        s4 += 4;
        s7 &= gp;
    } while (r.a2 != 0);
    r.a2 = U32(blk);
    t9 = blk - 4;
    if (s7 != 0)
        goto all_outside;

find_outside: /* 0x800C1DFC: t9 = the slot before the vertex in a2; looks for the first vertex outside */
    for (;;) {
        gp = U32(r.a2 + 0x20);
        r.a2 = U32(t9 + 8);
        gp &= bit;
        t9 += 4;
        if (gp != 0)
            goto first_outside;
        if (r.a2 == 0)
            break;
    }
    /* 0x800C1E18: none outside; the pending vertex is the last chance */
    t9 += 4;
    if (r.s6 >= 0)
        goto next_plane;
    s4 = blk - 4;
    clip_finish_pending(&r);
    gp = U32(r.a2 + 0x20) & bit;
    r.a2 = U32(blk);
    if (gp != 0)
        goto run_scan;
    goto next_plane;

first_outside: /* 0x800C1E40: t9 = slot of the first vertex outside */
    if (r.s6 < 0)
        clip_finish_pending(&r);
    r.a2 = U32(t9 + 4);
    s4 = t9;
    if (r.a2 == 0) {
        r.a2 = U32(blk);
        s4 = blk - 4;
    }
run_scan: /* 0x800C1E5C: t9 = slot of the last outside vertex, s4 = slot before the vertex in a2 */
    for (;;) {
        gp = U32(r.a2 + 0x20);
        r.a2 = U32(s4 + 8);
        gp &= bit;
        s4 += 4;
        if (gp == 0)
            break;
        t9 = s4;
        if (r.a2 == 0) {
            r.a2 = U32(blk);
            s4 = blk - 4;
        }
    }
    /* 0x800C1E84: the edge from the last outside vertex (a) to the first one inside (b) makes the first new vertex, the head of
     * the new list */
    r.b = U32(s4);
    r.a = U32(t9);
    U32(out + 4) = r.b;
    clip_edge(&r);
    nbytes = 0xC0;
    U32(out) = r.t0;
    t9 = s4;
    if (r.a2 == 0) {
        r.a2 = U32(blk);
        t9 = blk - 4;
    }
    for (;;) { /* 0x800C1EAC: copy the vertices inside to the new list, up to the next one outside */
        gp = U32(r.a2 + 0x20);
        r.a2 = U32(t9 + 8);
        gp &= bit;
        t9 += 4;
        if (gp != 0)
            break;
        s7 = U32(t9);
        out += 4;
        U32(out + 4) = s7;
        nbytes += 0x40;
        s4 = t9;
        if (r.a2 == 0) {
            r.a2 = U32(blk);
            t9 = blk - 4;
        }
    }
    /* 0x800C1EE4: the edge from that vertex (a) back to the last inside vertex (b): the second new vertex.  clip_build_then_edge
     * builds the first one and prepares this edge; the vertex itself is built later (its list slot is remembered in its +4) */
    r.a = U32(t9);
    r.b = U32(s4);
    U32(out + 0xC) = 0;
    clip_build_then_edge(&r);
    U32(r.t0 + 4) = out;
    U32(out + 8) = 0;
    out = blk; /* the old list becomes the next output; the new one the current */
    blk = U32(ctx + CTX_LIST_XOR);
    blk = out ^ blk;
    goto next_plane;

planes_done: /* 0x800C1F0C: finish the pending vertex (no outcode needed any more) and write the packet */
    out = U32(r.t0 + 4);
    if (r.s6 < 0) {
        clip_build(&r, 0x800C1F14u);
        U32(out + 8) = r.t0;
    }
    flag = U32(ctx + CTX_HDR_FC) & 0x01000000u;
    mode = U32(ctx + CTX_MODE);
    gc = U32(ctx + CTX_GC);
    if (mode != 0) {
        hdr = PKT_HDR_UV | nbytes | flag;
        reserve = PKT_RESERVE_UV;
    } else {
        hdr = PKT_HDR_PLAIN | nbytes | flag;
        reserve = PKT_RESERVE_PLAIN;
    }
    room = U32(gc + GC_FIFO_ROOM) - reserve;
    if ((int32_t)room < 0)
        fifo_make_room(reserve, ring, r.a2, idx);
    v0 = U32(gc + GC_FIFO_PTR);
    room = U32(gc + GC_FIFO_ROOM);
    f3 = F32(ctx + CTX_V_HALFH);
    f0 = F32(ctx + CTX_V_YCENTER);
    f4 = F32(ctx + CTX_V_HALFW);
    f1 = F32(ctx + CTX_V_XCENTER);
    f2 = F32(ctx + CTX_V_WSCALE);
    r.a2 = U32(blk);
    U32(v0) = hdr;
    room -= 4;
    v0 += 4;
    do {
        const uint32_t pc = mode != 0 ? 0x800C2014u : 0x800C20DCu;   /* the first MUL.S of the loop body */

        f7 = F32(r.a2 + 0x1C);
        f10 = F32(r.a2 + 0x10);
        f11 = F32(r.a2 + 0x14);
        f8 = F32(r.a2 + 0x24);
        f9 = F32(r.a2 + 0x28);
        blk += 4;
        f10 = fp_mul(&r, f10, f7, pc);
        f11 = fp_mul(&r, f11, f7, pc + 4u);
        f7 = fp_mul(&r, f7, f2, pc + 8u);
        f10 = fp_madd(&r, f4, f10, f1, pc + 0xCu);
        f11 = fp_madd(&r, f3, f11, f0, pc + 0x10u);
        if (mode != 0) {
            f12 = F32(r.a2 + 0x2C);
            f13 = F32(r.a2 + 0x30);
            room -= 0x1C;
            r.a2 = U32(blk);
            f8 = fp_mul(&r, f8, f7, pc + 0x18u);
            f9 = fp_mul(&r, f9, f7, pc + 0x1Cu);
            f12 = fp_mul(&r, f12, f7, pc + 0x20u);
            f13 = fp_mul(&r, f13, f7, pc + 0x24u);
            F32(v0) = f10;
            F32(v0 + 4) = f11;
            F32(v0 + 8) = f7;
            F32(v0 + 0xC) = f8;
            F32(v0 + 0x10) = f9;
            F32(v0 + 0x14) = f12;
            F32(v0 + 0x18) = f13;
            v0 += 0x1C;
        } else {
            f12 = F32(r.a2 + 0x34);
            room -= 0x18;
            r.a2 = U32(blk);
            f8 = fp_mul(&r, f8, f7, pc + 0x18u);
            f9 = fp_mul(&r, f9, f7, pc + 0x1Cu);
            F32(v0) = f10;
            F32(v0 + 4) = f11;
            F32(v0 + 8) = f12;
            F32(v0 + 0xC) = f7;
            F32(v0 + 0x10) = f8;
            F32(v0 + 0x14) = f9;
            v0 += 0x18;
        }
        F32(r.t0 + 0x1C) = r.f5;
    } while (r.a2 != 0);
    U32(gc + GC_FIFO_PTR) = v0;
    U32(gc + GC_FIFO_ROOM) = room;
    U32(ctx + CTX_COUNT_ADV) = reserve;
    U32(ctx + CTX_FIFO_PTR) = v0;
}

/* 0x800C1AC0
 * The entry the game calls (a0 = the mesh context only): the registers the original reads without being given them are
 * taken as 0. */
void MBMeshAsmClipTri(MBMeshCtx *c)
{
    /* outcode bit 0 of a new vertex is condition code 3 (FCR31 bit 27) as the caller left it: read the live guest FCR31
     * (the C walkers and clipper keep the condition codes exactly, gdl_guest_fp_ops.h).  f5 stays 0 (dead data, above). */
    MBAsmClipRegs in = { 0.0f, 0 };

    in.fcc3 = (gdl_guest_fcr31_read32() >> 27) & 1u;
    MBMeshAsmClipTriRegs(c, &in);
}
