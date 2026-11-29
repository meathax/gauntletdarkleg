/* MB renderer, assembly mesh path, part 2 (0x800C21AC .. 0x800C3F30): the two hand-written walkers of the type 7 meshes,
 *   MBMeshRunType7Asm      0x800C2A08  the walker that clips: a triangle with a vertex outside the view is cut by its own clipper
 *                                      (the second variant, entry 0x800C2410, with the subroutines 0x800C21AC / 0x800C2240 / 0x800C2368),
 *   MBMeshRunType7AsmClip  0x800C3718  the walker that only transforms: every vertex is projected and written, nothing is cut,
 * both with the FIFO room routine 0x800C2970 and every fragment the two run.  (Their names come from the addresses the walker
 * pointers 0x80157E7C / 0x80157E78 hold; the clipper 0x800C1AC0 behind 0x80157E80 is MBMeshAsmClipTri and is not called by either walker.)
 *
 * What the original is.  Both entries take only a0 = the mesh context (MBMeshCtx at 0x80208770) and follow the standard ABI, but the
 * rest is one program of about 1900 instructions whose fragments jump into each other (j, jr through the tables the context holds at
 * +0x1C0 .. +0x240, and a few jal / bltzal calls) with a private register convention, software-pipelined so that the loads of the next
 * item sit in the delay slots of the jumps.  The readable form keeps the original's structure: every fragment is one C function that
 * returns the address of the fragment to run next (run() is the dispatcher; the tables in the context decide where an item goes);
 * the registers they share live in the structure W and keep their MIPS names (some have a role name too: ctx, gc, fifo, cur, ring,
 * ring_pos and the three caches).  Every statement carries its original instruction.  Things to know:
 *   - the stream cursor (v1) is never written back to ctx+0xC; the FIFO write pointer (v0) is written back to gc+884 together with the
 *     room (gc+892) at the end of every packet; the position cache (ctx+0x148, 32-byte slots: +0 / +4 / +8 projected x, y, 1/w' scaled,
 *     +12 / +16 / +20 view x', y', w', +24 outcode), shade cache (+0x14C) and uv cache (+0x150) hold 8-byte slots (two floats);
 *     the vertex ring (ctx+0x154) has four 64-byte records (word 0 = 0 or its own address once the clipper has completed it, +4 / +8 / +12
 *     the slot addresses of position, uv and shade of the vertex), selected by bits 6..7 of a3, with the clipper's new vertices behind
 *     them (ring + 256 ..);
 *   - MADD.S is a rounded multiply followed by a rounded add (MADD_AT); CFC1 reads the condition codes (fcr31_bits); c.ueq / c.le / c.lt
 *     set fcc0 / fcc6 etc. (cc0 .. cc7); RECIP.S is a division; mtc1 followed by cvt.s.w is an int to float conversion;
 *   - every FP instruction is reported with its raw PC and its IEEE causes (guest_fp_ops.h: gfp_add / gfp_mul / MADD_AT / gfp_cmp /
 *     gfp_cvt_s_w ...), so that an enabled cause traps at the same instruction as the original, with the same memory; NEG.S raises no
 *     event (a NaN it sees was reported by the C.UEQ.S on the same register just before);
 *   - the room routine (0x800C2970) saves the caller-saved registers, calls _grCommandTransportMakeRoom(t3, a1, a2) with the registers
 *     it finds there (the callers never set a1 or a2 for it: the arguments are whatever the walker has in them) and returns the new FIFO
 *     pointer in v0; here it is a guest call (the routine has no C version);
 *   - the bltzal "calls" (conditional, link always) of the original are an "if (...) call()", their return address is stored in ra
 *     as the original does.
 * Inputs that are not arguments.  The original reads a2 and a3 (and, in the walker that only transforms, a1) that its caller does not set:
 * a3 (bits 6..7) is the first ring record of the walker that clips, a1 / a2 are the arguments the room routine logs.  The game passes
 * what its caller had in them (the port's call_walker passes 0); the Regs entries take them as parameters, the plain entries use 0.
 * The stream must start with a strip start that sets the packet headers (class 0x20 / 0x40): the walkers read registers (t4, t5, t6, s0)
 * that only such an item sets.
 *
 * The prologue (the matrix, the view terms and the cursor are loaded into registers) and the epilogue (the register restores of the
 * end item) are the original's; the 240-byte frame holds nothing but saved registers.  Every instruction of 0x800C21AC .. 0x800C3F30 is
 * covered by the tests (tools/decomp_verify/tests/test_mb_mesh_walk.c): the generated worlds and the exact captured states.
 * The words of the context's tables decide the control flow, so a context that does not hold the tables MBAsmCtxInit writes ends the
 * walk at the first unknown address instead of running arbitrary code. */
#include <string.h>
#include "gdl_fp.h"
#include "mb_draw.h"
#include "mb_mesh_asm.h"
#include "guest_fp_ops.h"   /* every FP instruction is reported at its raw PC (precise FP traps; the PCs are the statement prefixes) */

/* The entries (prototypes as src/engine/mb_mesh_asm.h declares them; the Regs entries take the registers the caller did not set, see above) */
void MBMeshRunType7Asm(MBMeshCtx *c);                                                  /* 0x800C2A08 */
void MBMeshRunType7AsmClip(MBMeshCtx *c);                                              /* 0x800C3718 */
void MBMeshRunType7AsmRegs(MBMeshCtx *c, uint32_t a1, uint32_t a2, uint32_t a3);       /* 0x800C2A08 with a1 .. a3 */
void MBMeshRunType7AsmClipRegs(MBMeshCtx *c, uint32_t a1, uint32_t a2, uint32_t a3);   /* 0x800C3718 with a1 .. a3 */

#define FN_GR_MAKE_ROOM_W 0x80105CF0u /* _grCommandTransportMakeRoom(bytes, file, line) */

#define M8(a) GVAR(uint8_t, (a))
#define M16(a) GVAR(uint16_t, (a))
#define M32(a) GVAR(uint32_t, (a))
#define MF(a) GVAR(float, (a))

/* The register file of the walkers: the original passes everything between its fragments in registers, with a
 * private convention (see the fragment headers), so the readable form keeps those registers in one structure. */
typedef struct W {
    uint32_t at, v0, v1, a0, a1, a2, a3, t0, t1, t2, t3, t4, t5, t6, t7, t8, t9, s0, s1, s2, s3, s4, s5, s6, s7, gp, fp, ra;
    float f[32];
    int cc[8];       /* FP condition codes fcc0..fcc7 */
    uint32_t stk[64]; /* the spill slots of the frame (sp + 0 ..), only ra of the clipper is kept there */
} W;

#define at (w->at)
#define v0 (w->v0)
#define v1 (w->v1)
#define a0 (w->a0)
#define a1 (w->a1)
#define a2 (w->a2)
#define a3 (w->a3)
#define t0 (w->t0)
#define t1 (w->t1)
#define t2 (w->t2)
#define t3 (w->t3)
#define t4 (w->t4)
#define t5 (w->t5)
#define t6 (w->t6)
#define t7 (w->t7)
#define t8 (w->t8)
#define t9 (w->t9)
#define s0 (w->s0)
#define s1 (w->s1)
#define s2 (w->s2)
#define s3 (w->s3)
#define s4 (w->s4)
#define s5 (w->s5)
#define s6 (w->s6)
#define s7 (w->s7)
#define gp (w->gp)
#define fp (w->fp)
#define ra (w->ra)
#define f0 (w->f[0])
#define f1 (w->f[1])
#define f2 (w->f[2])
#define f3 (w->f[3])
#define f4 (w->f[4])
#define f5 (w->f[5])
#define f6 (w->f[6])
#define f7 (w->f[7])
#define f8 (w->f[8])
#define f9 (w->f[9])
#define f10 (w->f[10])
#define f11 (w->f[11])
#define f12 (w->f[12])
#define f13 (w->f[13])
#define f14 (w->f[14])
#define f15 (w->f[15])
#define f16 (w->f[16])
#define f17 (w->f[17])
#define f18 (w->f[18])
#define f19 (w->f[19])
#define f20 (w->f[20])
#define f21 (w->f[21])
#define f22 (w->f[22])
#define f23 (w->f[23])
#define f24 (w->f[24])
#define f25 (w->f[25])
#define f26 (w->f[26])
#define f27 (w->f[27])
#define f28 (w->f[28])
#define f29 (w->f[29])
#define f30 (w->f[30])
#define f31 (w->f[31])
#define cc0 (w->cc[0])
#define cc1 (w->cc[1])
#define cc2 (w->cc[2])
#define cc3 (w->cc[3])
#define cc4 (w->cc[4])
#define cc5 (w->cc[5])
#define cc6 (w->cc[6])
#define cc7 (w->cc[7])
/* names of the registers that keep one role in every fragment of the walkers */
#define ctx a0         /* the mesh context (MBMeshCtx, 0x80208770) */
#define gc at          /* the Glide context (ctx+8): FIFO write pointer +884, room in bytes +892 */
#define fifo v0        /* the FIFO write pointer, written back to gc+884 at the end of every packet */
#define cur v1         /* the cursor in the mesh stream (ctx+0xC is read once and never written back) */
#define ring a1        /* the vertex ring (ctx+0x154): four 64-byte records */
#define ring_pos a3    /* byte offset of the next ring record, kept in bits 6..7 */
#define pos_cache t2   /* position cache (ctx+0x148): 32-byte entries */
#define shade_cache t0 /* shade cache (ctx+0x14C): 8-byte entries (shade s, t) */
#define uv_cache t1    /* uv cache (ctx+0x150): 8-byte entries */

static inline float bits_float(uint32_t u) { float f; __builtin_memcpy(&f, &u, 4); return f; }
static inline uint32_t float_bits(float f) { uint32_t u; __builtin_memcpy(&u, &f, 4); return u; }
/* MADD.S fd,fr,fs,ft = fs * ft + fr: the product is rounded, then added (never fused); one FP event at its PC */
static inline float MADD_AT(float fr, float fs, float ft, uint32_t pc) { return gfp_madd(fs, ft, fr, pc); }
/* CFC1 rt,31: the condition code bits (all that the code looks at: it shifts right by 27) */
static inline uint32_t fcr31_bits(const W *w)
{
    return ((uint32_t)w->cc[7] << 31) | ((uint32_t)w->cc[6] << 30) | ((uint32_t)w->cc[5] << 29) | ((uint32_t)w->cc[4] << 28) |
           ((uint32_t)w->cc[3] << 27) | ((uint32_t)w->cc[2] << 26) | ((uint32_t)w->cc[1] << 25) | ((uint32_t)w->cc[0] << 23);
}

static void clip2_new_vertex_a(W *w);
static void clip2_plane_setup(W *w);
static void clip2_new_vertex_b(W *w);
static void clip2_polygon(W *w);

/* 0x800C2970: make room in the FIFO.  Called with t3 = bytes wanted; the original saves every caller-saved register,
 * calls _grCommandTransportMakeRoom(t3, a1, a2, a3) with the registers it finds (the callers never set a1..a3 for
 * it) and returns with v0 = the new FIFO write pointer. */
static void room(W *w)
{
    gdl_guest_regs r = { { t3, a1, a2, a3 } };
    r.stack_words = 0;
    gdl_guest_call(FN_GR_MAKE_ROOM_W, &r);
    v0 = M32(at + 884);
}

void MBMeshAsmFifoMakeRoomEntry(MBAsmFifoRoomEntryRegs *state)
{
    static const struct { uint8_t reg; uint16_t off; } save[] = {
        { 31, 0xCC }, { 1, 0x88 }, { 2, 0x8C }, { 3, 0x90 }, { 4, 0x94 }, { 5, 0x98 },
        { 6, 0x9C }, { 7, 0xA0 }, { 8, 0xA4 }, { 9, 0xA8 }, { 10, 0xAC }, { 11, 0xB0 },
        { 12, 0xB4 }, { 13, 0xB8 }, { 14, 0xBC }, { 15, 0xC0 }, { 25, 0xC8 }
    };
    uint32_t sp = (uint32_t)state->gpr[29];
    const gaddr frame = gdl_guest_frame(0u);
    for (unsigned i = 0; i < sizeof save / sizeof save[0]; ++i) M32(sp + save[i].off) = (uint32_t)state->gpr[save[i].reg];
    gdl_guest_regs call = { 0 };
    gdl_guest_call_state returned = { 0 };
    call.a64[0] = state->gpr[11]; call.a64[1] = state->gpr[5]; call.a64[2] = state->gpr[6]; call.a64[3] = state->gpr[7];
    call.a64_mask = 0x0Fu; call.return_state = &returned; call.use_callsite = 1u;
    call.entry_r2 = state->gpr[2];
    gdl_guest_call_at(FN_GR_MAKE_ROOM_W, &call, call.entry_r2, 0x800C29BCu, frame);
    gdl_guest_frame_release();
    /* The fragment restores every saved volatile from its caller-owned frame.
     * T8 is the only GPR call-clobber that it deliberately leaves live. */
    state->gpr[24] = returned.gpr[24];
    for (unsigned i = 0; i < sizeof save / sizeof save[0]; ++i)
        state->gpr[save[i].reg] = (uint64_t)(int64_t)(int32_t)M32(sp + save[i].off);
    state->gpr[2] = (uint64_t)(int64_t)(int32_t)M32((uint32_t)state->gpr[1] + 0x374u);
    state->gpr[0] = 0;
}

/* w1_item_loop (0x800C2ACC .. 0x800C2AF4)
 * Fetch the next item of the stream at cur.  Byte 0 holds the item class (bits 5..7) and, for a vertex item (class 0), the vertex
 * format as a table offset (0, 4 .. 0x1C: the routine is *(ctx + 0x1C0 + byte 0)); bytes 1..3 are the cache slots of the vertex:
 * uv slot (s4 = byte 1 * 8 + uv cache), shade slot (s2 = byte 2 * 8 + shade cache), position slot (s1 = byte 3 * 32; the position
 * cache base is added by the vertex routine).  A non-zero class goes to w1_class_dispatch. */
static uint32_t w1_item_loop(W *w)
{
    int br;
    /* 800c2acc */ ra = M8(cur);   /* lbu ra,0(v1) */
    /* 800c2ad0 */ s1 = M8(cur + 3);   /* lbu s1,3(v1) */
    /* 800c2ad4 */ s5 = ra & 0xe0;   /* andi s5,ra,0xe0 */
    /* 800c2ad8 bne s5,zero,0x800c3130 ; lbu s2,2(v1) */
    br = s5 != 0;
    s2 = M8(cur + 2);
    if (br) return 0x800C3130;
    /* 800c2ae0 */ ra = ra + ctx;   /* add ra,ra,a0 */
    /* 800c2ae4 */ ra = M32(ra + 448);   /* lw ra,448(ra) */
    /* 800c2ae8 */ s4 = M8(cur + 1);   /* lbu s4,1(v1) */
    /* 800c2aec jr ra ; sll s1,s1,5 */
    { uint32_t jt = ra;
      s1 = s1 << 5;
      return jt; }
}

/* w1_vertex_fmt0 (0x800C2AF4 .. 0x800C2C04)
 * Vertex item, format 0 (24 bytes): header, position (3 floats), shade (2 s16) and uv (2 s16), all new.  The position is
 * transformed by the matrix in f7..f18 (f24 = x', f23 = y', f26 = w'), stored in the position slot (+12 x', +16 y', +20 w'); the
 * outcode (bit 0: w' < near, bit 1: x' > w', bit 2: x' < -w', bit 3: y' > w', bit 4: y' < -w') in s3 goes to +24; w' == 0 uses
 * the largest W (ctx+0x140) as 1/w' (f5).  The shade and uv pairs are converted to floats into their slots; f21 / f22 get the
 * texture animation: uv = uv * scale + offset (ctx+0x114 / 0x118 and 0x10C / 0x110).  The ending is shared by all formats with a new position: ra = (outcodes of the two
 * vertices before & this one) | t6; zero goes to w1_decide_new (a triangle is complete), otherwise to w1_vertex_stored. */
static uint32_t w1_vertex_fmt0(W *w)
{
    int br;
    /* 800c2af4 */ f20 = MF(cur + 4);   /* lwc1 f20,4(v1) */
    /* 800c2af8 */ f25 = gfp_sub(f17, f17, 0x800C2AF8u);   /* sub.s f25,f17,f17 */
    /* 800c2afc */ f19 = MF(cur + 8);   /* lwc1 f19,8(v1) */
    /* 800c2b00 */ f26 = MADD_AT(f18, f9, f20, 0x800C2B00u);   /* madd.s f26,f18,f9,f20 */
    /* 800c2b04 */ f5 = MF(cur + 12);   /* lwc1 f5,12(v1) */
    /* 800c2b08 */ f23 = MADD_AT(f17, f8, f20, 0x800C2B08u);   /* madd.s f23,f17,f8,f20 */
    /* 800c2b0c */ s1 = s1 + pos_cache;   /* add s1,s1,t2 */
    /* 800c2b10 */ f24 = MADD_AT(f16, f7, f20, 0x800C2B10u);   /* madd.s f24,f16,f7,f20 */
    /* 800c2b14 */ s2 = s2 << 3;   /* sll s2,s2,3 */
    /* 800c2b18 */ s2 = s2 + shade_cache;   /* add s2,s2,t0 */
    /* 800c2b1c */ f26 = MADD_AT(f26, f12, f19, 0x800C2B1Cu);   /* madd.s f26,f26,f12,f19 */
    /* 800c2b20 */ s4 = s4 << 3;   /* sll s4,s4,3 */
    /* 800c2b24 */ f23 = MADD_AT(f23, f11, f19, 0x800C2B24u);   /* madd.s f23,f23,f11,f19 */
    /* 800c2b28 */ s4 = s4 + uv_cache;   /* add s4,s4,t1 */
    /* 800c2b2c */ f24 = MADD_AT(f24, f10, f19, 0x800C2B2Cu);   /* madd.s f24,f24,f10,f19 */
    /* 800c2b30 */ s3 = (uint32_t)(int32_t)(int16_t)M16(cur + 16);   /* lh s3,16(v1) */
    /* 800c2b34 */ ra = (uint32_t)(int32_t)(int16_t)M16(cur + 18);   /* lh ra,18(v1) */
    /* 800c2b38 */ f26 = MADD_AT(f26, f15, f5, 0x800C2B38u);   /* madd.s f26,f26,f15,f5 */
    /* 800c2b3c */ f19 = bits_float(s3);   /* mtc1 s3,f19 */
    /* 800c2b40 */ f23 = MADD_AT(f23, f14, f5, 0x800C2B40u);   /* madd.s f23,f23,f14,f5 */
    /* 800c2b44 */ f20 = bits_float(ra);   /* mtc1 ra,f20 */
    /* 800c2b48 */ f24 = MADD_AT(f24, f13, f5, 0x800C2B48u);   /* madd.s f24,f24,f13,f5 */
    /* 800c2b4c */ ra = (uint32_t)(int32_t)(int16_t)M16(cur + 20);   /* lh ra,20(v1) */
    /* 800c2b50 */ s3 = (uint32_t)(int32_t)(int16_t)M16(cur + 22);   /* lh s3,22(v1) */
    /* 800c2b54 */ cc0 = gfp_cmp(f26 == f25, 1, f26, f25, 0u, 0x800C2B54u);   /* c.ueq.s f26,f25 */
    /* 800c2b58 bc1t 0x800c2bfc ; nop */
    if (cc0) goto L_800c2bfc;
    /* 800c2b60 */ f5 = gfp_recip(f26, 0x800C2B60u);   /* cop1 4600d155 (recip.s) */
L_800c2b64:;
    /* 800c2b64 */ f21 = bits_float(ra);   /* mtc1 ra,f21 */
    /* 800c2b68 */ f19 = gfp_cvt_s_w((int32_t)float_bits(f19), 0x800C2B68u);   /* cvt.s.w f19,f19 */
    /* 800c2b6c */ f22 = bits_float(s3);   /* mtc1 s3,f22 */
    /* 800c2b70 */ f20 = gfp_cvt_s_w((int32_t)float_bits(f20), 0x800C2B70u);   /* cvt.s.w f20,f20 */
    /* 800c2b74 */ MF(s1 + 20) = f26;   /* swc1 f26,20(s1) */
    /* 800c2b78 */ f21 = gfp_cvt_s_w((int32_t)float_bits(f21), 0x800C2B78u);   /* cvt.s.w f21,f21 */
    /* 800c2b7c */ MF(s1 + 16) = f23;   /* swc1 f23,16(s1) */
    /* 800c2b80 */ f22 = gfp_cvt_s_w((int32_t)float_bits(f22), 0x800C2B80u);   /* cvt.s.w f22,f22 */
    /* 800c2b84 */ MF(s1 + 12) = f24;   /* swc1 f24,12(s1) */
    /* 800c2b88 */ f30 = MF(ctx + 268);   /* lwc1 f30,268(a0) */
    /* 800c2b8c */ f29 = MF(ctx + 272);   /* lwc1 f29,272(a0) */
    /* 800c2b90 */ f28 = MF(ctx + 276);   /* lwc1 f28,276(a0) */
    /* 800c2b94 */ f27 = MF(ctx + 280);   /* lwc1 f27,280(a0) */
    /* 800c2b98 */ f25 = -f26;   /* neg.s f25,f26 */
    /* 800c2b9c */ MF(s2) = f19;   /* swc1 f19,0(s2) */
    /* 800c2ba0 */ cc6 = gfp_cmp(f23 <= f26, 0, f23, f26, 6u, 0x800C2BA0u);   /* c.le.s fcc6, f23,f26 */
    /* 800c2ba4 */ MF(s2 + 4) = f20;   /* swc1 f20,4(s2) */
    /* 800c2ba8 */ cc4 = gfp_cmp(f24 <= f26, 0, f24, f26, 4u, 0x800C2BA8u);   /* c.le.s fcc4, f24,f26 */
    /* 800c2bac */ MF(s4) = f21;   /* swc1 f21,0(s4) */
    /* 800c2bb0 */ cc7 = gfp_cmp(f23 < f25, 0, f23, f25, 7u, 0x800C2BB0u);   /* c.lt.s fcc7, f23,f25 */
    /* 800c2bb4 */ MF(s4 + 4) = f22;   /* swc1 f22,4(s4) */
    /* 800c2bb8 */ cc5 = gfp_cmp(f24 < f25, 0, f24, f25, 5u, 0x800C2BB8u);   /* c.lt.s fcc5, f24,f25 */
    /* 800c2bbc */ ra = s6 & t7;   /* and ra,s6,t7 */
    /* 800c2bc0 */ cc3 = gfp_cmp(f26 < f6, 0, f26, f6, 3u, 0x800C2BC0u);   /* c.lt.s fcc3, f26,f6 */
    /* 800c2bc4 */ cur = cur + 24;   /* addi v1,v1,24 */
    /* 800c2bc8 */ s3 = fcr31_bits(w);   /* cfc1 s3,31 */
    /* 800c2bcc */ ring_pos = ring_pos + 64;   /* addi a3,a3,64 */
    /* 800c2bd0 */ f21 = MADD_AT(f30, f28, f21, 0x800C2BD0u);   /* madd.s f21,f30,f28,f21 */
    /* 800c2bd4 */ s3 = s3 >> 27;   /* srl s3,s3,27 */
    /* 800c2bd8 */ f22 = MADD_AT(f29, f27, f22, 0x800C2BD8u);   /* madd.s f22,f29,f27,f22 */
    /* 800c2bdc */ s3 = s3 ^ 0xa;   /* xori s3,s3,0xa */
    /* 800c2be0 */ M32(s1 + 24) = s3;   /* sw s3,24(s1) */
    /* 800c2be4 */ ra = ra & s3;   /* and ra,ra,s3 */
    /* 800c2be8 */ ra = ra | t6;   /* or ra,ra,t6 */
    /* 800c2bec beq ra,zero,0x800c356c ; or s5,s3,t7 */
    br = ra == 0;
    s5 = s3 | t7;
    if (br) return 0x800C356C;
    /* 800c2bf4 j 0x800c33ec ; ori s6,t7,0x0 */
    s6 = t7;
    return 0x800C33EC;
L_800c2bfc:;
    /* 800c2bfc j 0x800c2b64 ; lwc1 f5,320(a0) */
    f5 = MF(ctx + 320);
    goto L_800c2b64;
}

/* w1_vertex_fmt1 (0x800C2C04 .. 0x800C2CFC)
 * Vertex item, format 1 (20 bytes): new position and new shade, uv taken from the cache.  Otherwise as format 0. */
static uint32_t w1_vertex_fmt1(W *w)
{
    int br;
    /* 800c2c04 */ f20 = MF(cur + 4);   /* lwc1 f20,4(v1) */
    /* 800c2c08 */ f25 = gfp_sub(f17, f17, 0x800C2C08u);   /* sub.s f25,f17,f17 */
    /* 800c2c0c */ f19 = MF(cur + 8);   /* lwc1 f19,8(v1) */
    /* 800c2c10 */ f26 = MADD_AT(f18, f9, f20, 0x800C2C10u);   /* madd.s f26,f18,f9,f20 */
    /* 800c2c14 */ f5 = MF(cur + 12);   /* lwc1 f5,12(v1) */
    /* 800c2c18 */ f23 = MADD_AT(f17, f8, f20, 0x800C2C18u);   /* madd.s f23,f17,f8,f20 */
    /* 800c2c1c */ s1 = s1 + pos_cache;   /* add s1,s1,t2 */
    /* 800c2c20 */ f24 = MADD_AT(f16, f7, f20, 0x800C2C20u);   /* madd.s f24,f16,f7,f20 */
    /* 800c2c24 */ s2 = s2 << 3;   /* sll s2,s2,3 */
    /* 800c2c28 */ s2 = s2 + shade_cache;   /* add s2,s2,t0 */
    /* 800c2c2c */ f26 = MADD_AT(f26, f12, f19, 0x800C2C2Cu);   /* madd.s f26,f26,f12,f19 */
    /* 800c2c30 */ s4 = s4 << 3;   /* sll s4,s4,3 */
    /* 800c2c34 */ f23 = MADD_AT(f23, f11, f19, 0x800C2C34u);   /* madd.s f23,f23,f11,f19 */
    /* 800c2c38 */ s4 = s4 + uv_cache;   /* add s4,s4,t1 */
    /* 800c2c3c */ f24 = MADD_AT(f24, f10, f19, 0x800C2C3Cu);   /* madd.s f24,f24,f10,f19 */
    /* 800c2c40 */ s3 = (uint32_t)(int32_t)(int16_t)M16(cur + 16);   /* lh s3,16(v1) */
    /* 800c2c44 */ ra = (uint32_t)(int32_t)(int16_t)M16(cur + 18);   /* lh ra,18(v1) */
    /* 800c2c48 */ f26 = MADD_AT(f26, f15, f5, 0x800C2C48u);   /* madd.s f26,f26,f15,f5 */
    /* 800c2c4c */ f19 = bits_float(s3);   /* mtc1 s3,f19 */
    /* 800c2c50 */ f23 = MADD_AT(f23, f14, f5, 0x800C2C50u);   /* madd.s f23,f23,f14,f5 */
    /* 800c2c54 */ f20 = bits_float(ra);   /* mtc1 ra,f20 */
    /* 800c2c58 */ f24 = MADD_AT(f24, f13, f5, 0x800C2C58u);   /* madd.s f24,f24,f13,f5 */
    /* 800c2c5c */ f21 = MF(s4);   /* lwc1 f21,0(s4) */
    /* 800c2c60 */ f22 = MF(s4 + 4);   /* lwc1 f22,4(s4) */
    /* 800c2c64 */ cc0 = gfp_cmp(f26 == f25, 1, f26, f25, 0u, 0x800C2C64u);   /* c.ueq.s f26,f25 */
    /* 800c2c68 bc1t 0x800c2cf4 ; nop */
    if (cc0) goto L_800c2cf4;
    /* 800c2c70 */ f5 = gfp_recip(f26, 0x800C2C70u);   /* cop1 4600d155 (recip.s) */
L_800c2c74:;
    /* 800c2c74 */ MF(s1 + 20) = f26;   /* swc1 f26,20(s1) */
    /* 800c2c78 */ f19 = gfp_cvt_s_w((int32_t)float_bits(f19), 0x800C2C78u);   /* cvt.s.w f19,f19 */
    /* 800c2c7c */ MF(s1 + 16) = f23;   /* swc1 f23,16(s1) */
    /* 800c2c80 */ f20 = gfp_cvt_s_w((int32_t)float_bits(f20), 0x800C2C80u);   /* cvt.s.w f20,f20 */
    /* 800c2c84 */ MF(s1 + 12) = f24;   /* swc1 f24,12(s1) */
    /* 800c2c88 */ f25 = -f26;   /* neg.s f25,f26 */
    /* 800c2c8c */ MF(s2) = f19;   /* swc1 f19,0(s2) */
    /* 800c2c90 */ cc6 = gfp_cmp(f23 <= f26, 0, f23, f26, 6u, 0x800C2C90u);   /* c.le.s fcc6, f23,f26 */
    /* 800c2c94 */ MF(s2 + 4) = f20;   /* swc1 f20,4(s2) */
    /* 800c2c98 */ cc4 = gfp_cmp(f24 <= f26, 0, f24, f26, 4u, 0x800C2C98u);   /* c.le.s fcc4, f24,f26 */
    /* 800c2c9c */ f28 = MF(ctx + 276);   /* lwc1 f28,276(a0) */
    /* 800c2ca0 */ cc7 = gfp_cmp(f23 < f25, 0, f23, f25, 7u, 0x800C2CA0u);   /* c.lt.s fcc7, f23,f25 */
    /* 800c2ca4 */ f27 = MF(ctx + 280);   /* lwc1 f27,280(a0) */
    /* 800c2ca8 */ cc5 = gfp_cmp(f24 < f25, 0, f24, f25, 5u, 0x800C2CA8u);   /* c.lt.s fcc5, f24,f25 */
    /* 800c2cac */ ra = s6 & t7;   /* and ra,s6,t7 */
    /* 800c2cb0 */ cc3 = gfp_cmp(f26 < f6, 0, f26, f6, 3u, 0x800C2CB0u);   /* c.lt.s fcc3, f26,f6 */
    /* 800c2cb4 */ cur = cur + 20;   /* addi v1,v1,20 */
    /* 800c2cb8 */ s3 = fcr31_bits(w);   /* cfc1 s3,31 */
    /* 800c2cbc */ ring_pos = ring_pos + 64;   /* addi a3,a3,64 */
    /* 800c2cc0 */ f30 = MF(ctx + 268);   /* lwc1 f30,268(a0) */
    /* 800c2cc4 */ f29 = MF(ctx + 272);   /* lwc1 f29,272(a0) */
    /* 800c2cc8 */ s3 = s3 >> 27;   /* srl s3,s3,27 */
    /* 800c2ccc */ s3 = s3 ^ 0xa;   /* xori s3,s3,0xa */
    /* 800c2cd0 */ M32(s1 + 24) = s3;   /* sw s3,24(s1) */
    /* 800c2cd4 */ f21 = MADD_AT(f30, f28, f21, 0x800C2CD4u);   /* madd.s f21,f30,f28,f21 */
    /* 800c2cd8 */ ra = ra & s3;   /* and ra,ra,s3 */
    /* 800c2cdc */ f22 = MADD_AT(f29, f27, f22, 0x800C2CDCu);   /* madd.s f22,f29,f27,f22 */
    /* 800c2ce0 */ ra = ra | t6;   /* or ra,ra,t6 */
    /* 800c2ce4 beq ra,zero,0x800c356c ; or s5,s3,t7 */
    br = ra == 0;
    s5 = s3 | t7;
    if (br) return 0x800C356C;
    /* 800c2cec j 0x800c33ec ; ori s6,t7,0x0 */
    s6 = t7;
    return 0x800C33EC;
L_800c2cf4:;
    /* 800c2cf4 j 0x800c2c74 ; lwc1 f5,320(a0) */
    f5 = MF(ctx + 320);
    goto L_800c2c74;
}

/* w1_vertex_fmt2 (0x800C2CFC .. 0x800C2DF4)
 * Vertex item, format 2 (20 bytes): new position and new uv, shade taken from the cache.  Otherwise as format 0. */
static uint32_t w1_vertex_fmt2(W *w)
{
    int br;
    /* 800c2cfc */ f20 = MF(cur + 4);   /* lwc1 f20,4(v1) */
    /* 800c2d00 */ f25 = gfp_sub(f17, f17, 0x800C2D00u);   /* sub.s f25,f17,f17 */
    /* 800c2d04 */ f19 = MF(cur + 8);   /* lwc1 f19,8(v1) */
    /* 800c2d08 */ f26 = MADD_AT(f18, f9, f20, 0x800C2D08u);   /* madd.s f26,f18,f9,f20 */
    /* 800c2d0c */ f5 = MF(cur + 12);   /* lwc1 f5,12(v1) */
    /* 800c2d10 */ f23 = MADD_AT(f17, f8, f20, 0x800C2D10u);   /* madd.s f23,f17,f8,f20 */
    /* 800c2d14 */ s1 = s1 + pos_cache;   /* add s1,s1,t2 */
    /* 800c2d18 */ f24 = MADD_AT(f16, f7, f20, 0x800C2D18u);   /* madd.s f24,f16,f7,f20 */
    /* 800c2d1c */ s2 = s2 << 3;   /* sll s2,s2,3 */
    /* 800c2d20 */ s2 = s2 + shade_cache;   /* add s2,s2,t0 */
    /* 800c2d24 */ f26 = MADD_AT(f26, f12, f19, 0x800C2D24u);   /* madd.s f26,f26,f12,f19 */
    /* 800c2d28 */ s4 = s4 << 3;   /* sll s4,s4,3 */
    /* 800c2d2c */ f23 = MADD_AT(f23, f11, f19, 0x800C2D2Cu);   /* madd.s f23,f23,f11,f19 */
    /* 800c2d30 */ s4 = s4 + uv_cache;   /* add s4,s4,t1 */
    /* 800c2d34 */ f24 = MADD_AT(f24, f10, f19, 0x800C2D34u);   /* madd.s f24,f24,f10,f19 */
    /* 800c2d38 */ f19 = MF(s2);   /* lwc1 f19,0(s2) */
    /* 800c2d3c */ f20 = MF(s2 + 4);   /* lwc1 f20,4(s2) */
    /* 800c2d40 */ f26 = MADD_AT(f26, f15, f5, 0x800C2D40u);   /* madd.s f26,f26,f15,f5 */
    /* 800c2d44 */ ra = (uint32_t)(int32_t)(int16_t)M16(cur + 16);   /* lh ra,16(v1) */
    /* 800c2d48 */ f23 = MADD_AT(f23, f14, f5, 0x800C2D48u);   /* madd.s f23,f23,f14,f5 */
    /* 800c2d4c */ s3 = (uint32_t)(int32_t)(int16_t)M16(cur + 18);   /* lh s3,18(v1) */
    /* 800c2d50 */ f24 = MADD_AT(f24, f13, f5, 0x800C2D50u);   /* madd.s f24,f24,f13,f5 */
    /* 800c2d54 */ f21 = bits_float(ra);   /* mtc1 ra,f21 */
    /* 800c2d58 */ f22 = bits_float(s3);   /* mtc1 s3,f22 */
    /* 800c2d5c */ cc0 = gfp_cmp(f26 == f25, 1, f26, f25, 0u, 0x800C2D5Cu);   /* c.ueq.s f26,f25 */
    /* 800c2d60 bc1t 0x800c2dec ; nop */
    if (cc0) goto L_800c2dec;
    /* 800c2d68 */ f5 = gfp_recip(f26, 0x800C2D68u);   /* cop1 4600d155 (recip.s) */
L_800c2d6c:;
    /* 800c2d6c */ MF(s1 + 20) = f26;   /* swc1 f26,20(s1) */
    /* 800c2d70 */ f21 = gfp_cvt_s_w((int32_t)float_bits(f21), 0x800C2D70u);   /* cvt.s.w f21,f21 */
    /* 800c2d74 */ MF(s1 + 16) = f23;   /* swc1 f23,16(s1) */
    /* 800c2d78 */ f22 = gfp_cvt_s_w((int32_t)float_bits(f22), 0x800C2D78u);   /* cvt.s.w f22,f22 */
    /* 800c2d7c */ MF(s1 + 12) = f24;   /* swc1 f24,12(s1) */
    /* 800c2d80 */ f25 = -f26;   /* neg.s f25,f26 */
    /* 800c2d84 */ f28 = MF(ctx + 276);   /* lwc1 f28,276(a0) */
    /* 800c2d88 */ cc6 = gfp_cmp(f23 <= f26, 0, f23, f26, 6u, 0x800C2D88u);   /* c.le.s fcc6, f23,f26 */
    /* 800c2d8c */ f27 = MF(ctx + 280);   /* lwc1 f27,280(a0) */
    /* 800c2d90 */ cc4 = gfp_cmp(f24 <= f26, 0, f24, f26, 4u, 0x800C2D90u);   /* c.le.s fcc4, f24,f26 */
    /* 800c2d94 */ MF(s4) = f21;   /* swc1 f21,0(s4) */
    /* 800c2d98 */ cc7 = gfp_cmp(f23 < f25, 0, f23, f25, 7u, 0x800C2D98u);   /* c.lt.s fcc7, f23,f25 */
    /* 800c2d9c */ MF(s4 + 4) = f22;   /* swc1 f22,4(s4) */
    /* 800c2da0 */ cc5 = gfp_cmp(f24 < f25, 0, f24, f25, 5u, 0x800C2DA0u);   /* c.lt.s fcc5, f24,f25 */
    /* 800c2da4 */ ra = s6 & t7;   /* and ra,s6,t7 */
    /* 800c2da8 */ cc3 = gfp_cmp(f26 < f6, 0, f26, f6, 3u, 0x800C2DA8u);   /* c.lt.s fcc3, f26,f6 */
    /* 800c2dac */ cur = cur + 20;   /* addi v1,v1,20 */
    /* 800c2db0 */ s3 = fcr31_bits(w);   /* cfc1 s3,31 */
    /* 800c2db4 */ ring_pos = ring_pos + 64;   /* addi a3,a3,64 */
    /* 800c2db8 */ f30 = MF(ctx + 268);   /* lwc1 f30,268(a0) */
    /* 800c2dbc */ f29 = MF(ctx + 272);   /* lwc1 f29,272(a0) */
    /* 800c2dc0 */ s3 = s3 >> 27;   /* srl s3,s3,27 */
    /* 800c2dc4 */ s3 = s3 ^ 0xa;   /* xori s3,s3,0xa */
    /* 800c2dc8 */ M32(s1 + 24) = s3;   /* sw s3,24(s1) */
    /* 800c2dcc */ f21 = MADD_AT(f30, f28, f21, 0x800C2DCCu);   /* madd.s f21,f30,f28,f21 */
    /* 800c2dd0 */ ra = ra & s3;   /* and ra,ra,s3 */
    /* 800c2dd4 */ f22 = MADD_AT(f29, f27, f22, 0x800C2DD4u);   /* madd.s f22,f29,f27,f22 */
    /* 800c2dd8 */ ra = ra | t6;   /* or ra,ra,t6 */
    /* 800c2ddc beq ra,zero,0x800c356c ; or s5,s3,t7 */
    br = ra == 0;
    s5 = s3 | t7;
    if (br) return 0x800C356C;
    /* 800c2de4 j 0x800c33ec ; ori s6,t7,0x0 */
    s6 = t7;
    return 0x800C33EC;
L_800c2dec:;
    /* 800c2dec j 0x800c2d6c ; lwc1 f5,320(a0) */
    f5 = MF(ctx + 320);
    goto L_800c2d6c;
}

/* w1_vertex_fmt3 (0x800C2DF4 .. 0x800C2ED4)
 * Vertex item, format 3 (16 bytes): new position; shade and uv taken from the cache.  Otherwise as format 0. */
static uint32_t w1_vertex_fmt3(W *w)
{
    int br;
    /* 800c2df4 */ f20 = MF(cur + 4);   /* lwc1 f20,4(v1) */
    /* 800c2df8 */ f25 = gfp_sub(f17, f17, 0x800C2DF8u);   /* sub.s f25,f17,f17 */
    /* 800c2dfc */ f19 = MF(cur + 8);   /* lwc1 f19,8(v1) */
    /* 800c2e00 */ f26 = MADD_AT(f18, f9, f20, 0x800C2E00u);   /* madd.s f26,f18,f9,f20 */
    /* 800c2e04 */ f5 = MF(cur + 12);   /* lwc1 f5,12(v1) */
    /* 800c2e08 */ f23 = MADD_AT(f17, f8, f20, 0x800C2E08u);   /* madd.s f23,f17,f8,f20 */
    /* 800c2e0c */ s1 = s1 + pos_cache;   /* add s1,s1,t2 */
    /* 800c2e10 */ f24 = MADD_AT(f16, f7, f20, 0x800C2E10u);   /* madd.s f24,f16,f7,f20 */
    /* 800c2e14 */ s2 = s2 << 3;   /* sll s2,s2,3 */
    /* 800c2e18 */ s2 = s2 + shade_cache;   /* add s2,s2,t0 */
    /* 800c2e1c */ f26 = MADD_AT(f26, f12, f19, 0x800C2E1Cu);   /* madd.s f26,f26,f12,f19 */
    /* 800c2e20 */ s4 = s4 << 3;   /* sll s4,s4,3 */
    /* 800c2e24 */ f23 = MADD_AT(f23, f11, f19, 0x800C2E24u);   /* madd.s f23,f23,f11,f19 */
    /* 800c2e28 */ s4 = s4 + uv_cache;   /* add s4,s4,t1 */
    /* 800c2e2c */ f24 = MADD_AT(f24, f10, f19, 0x800C2E2Cu);   /* madd.s f24,f24,f10,f19 */
    /* 800c2e30 */ f19 = MF(s2);   /* lwc1 f19,0(s2) */
    /* 800c2e34 */ f20 = MF(s2 + 4);   /* lwc1 f20,4(s2) */
    /* 800c2e38 */ f26 = MADD_AT(f26, f15, f5, 0x800C2E38u);   /* madd.s f26,f26,f15,f5 */
    /* 800c2e3c */ f21 = MF(s4);   /* lwc1 f21,0(s4) */
    /* 800c2e40 */ f23 = MADD_AT(f23, f14, f5, 0x800C2E40u);   /* madd.s f23,f23,f14,f5 */
    /* 800c2e44 */ f22 = MF(s4 + 4);   /* lwc1 f22,4(s4) */
    /* 800c2e48 */ f24 = MADD_AT(f24, f13, f5, 0x800C2E48u);   /* madd.s f24,f24,f13,f5 */
    /* 800c2e4c */ cc0 = gfp_cmp(f26 == f25, 1, f26, f25, 0u, 0x800C2E4Cu);   /* c.ueq.s f26,f25 */
    /* 800c2e50 bc1t 0x800c2ecc ; nop */
    if (cc0) goto L_800c2ecc;
    /* 800c2e58 */ f5 = gfp_recip(f26, 0x800C2E58u);   /* cop1 4600d155 (recip.s) */
L_800c2e5c:;
    /* 800c2e5c */ MF(s1 + 20) = f26;   /* swc1 f26,20(s1) */
    /* 800c2e60 */ MF(s1 + 16) = f23;   /* swc1 f23,16(s1) */
    /* 800c2e64 */ MF(s1 + 12) = f24;   /* swc1 f24,12(s1) */
    /* 800c2e68 */ f25 = -f26;   /* neg.s f25,f26 */
    /* 800c2e6c */ f28 = MF(ctx + 276);   /* lwc1 f28,276(a0) */
    /* 800c2e70 */ cc6 = gfp_cmp(f23 <= f26, 0, f23, f26, 6u, 0x800C2E70u);   /* c.le.s fcc6, f23,f26 */
    /* 800c2e74 */ f27 = MF(ctx + 280);   /* lwc1 f27,280(a0) */
    /* 800c2e78 */ cc4 = gfp_cmp(f24 <= f26, 0, f24, f26, 4u, 0x800C2E78u);   /* c.le.s fcc4, f24,f26 */
    /* 800c2e7c */ f30 = MF(ctx + 268);   /* lwc1 f30,268(a0) */
    /* 800c2e80 */ cc7 = gfp_cmp(f23 < f25, 0, f23, f25, 7u, 0x800C2E80u);   /* c.lt.s fcc7, f23,f25 */
    /* 800c2e84 */ f29 = MF(ctx + 272);   /* lwc1 f29,272(a0) */
    /* 800c2e88 */ cc5 = gfp_cmp(f24 < f25, 0, f24, f25, 5u, 0x800C2E88u);   /* c.lt.s fcc5, f24,f25 */
    /* 800c2e8c */ ra = s6 & t7;   /* and ra,s6,t7 */
    /* 800c2e90 */ cc3 = gfp_cmp(f26 < f6, 0, f26, f6, 3u, 0x800C2E90u);   /* c.lt.s fcc3, f26,f6 */
    /* 800c2e94 */ cur = cur + 16;   /* addi v1,v1,16 */
    /* 800c2e98 */ s3 = fcr31_bits(w);   /* cfc1 s3,31 */
    /* 800c2e9c */ ring_pos = ring_pos + 64;   /* addi a3,a3,64 */
    /* 800c2ea0 */ s3 = s3 >> 27;   /* srl s3,s3,27 */
    /* 800c2ea4 */ s3 = s3 ^ 0xa;   /* xori s3,s3,0xa */
    /* 800c2ea8 */ M32(s1 + 24) = s3;   /* sw s3,24(s1) */
    /* 800c2eac */ f21 = MADD_AT(f30, f28, f21, 0x800C2EACu);   /* madd.s f21,f30,f28,f21 */
    /* 800c2eb0 */ ra = ra & s3;   /* and ra,ra,s3 */
    /* 800c2eb4 */ f22 = MADD_AT(f29, f27, f22, 0x800C2EB4u);   /* madd.s f22,f29,f27,f22 */
    /* 800c2eb8 */ ra = ra | t6;   /* or ra,ra,t6 */
    /* 800c2ebc beq ra,zero,0x800c356c ; or s5,s3,t7 */
    br = ra == 0;
    s5 = s3 | t7;
    if (br) return 0x800C356C;
    /* 800c2ec4 j 0x800c33ec ; ori s6,t7,0x0 */
    s6 = t7;
    return 0x800C33EC;
L_800c2ecc:;
    /* 800c2ecc j 0x800c2e5c ; lwc1 f5,320(a0) */
    f5 = MF(ctx + 320);
    goto L_800c2e5c;
}

/* w1_vertex_fmt7 (0x800C2ED4 .. 0x800C2F44)
 * Vertex item, format 7 (4 bytes): everything (screen position, w', outcode, shade, uv) taken from the cache slots; the
 * ending goes to w1_decide_reused / w1_vertex_reused. */
static uint32_t w1_vertex_fmt7(W *w)
{
    int br;
    /* 800c2ed4 */ s1 = s1 + pos_cache;   /* add s1,s1,t2 */
    /* 800c2ed8 */ s4 = s4 << 3;   /* sll s4,s4,3 */
    /* 800c2edc */ s4 = s4 + uv_cache;   /* add s4,s4,t1 */
    /* 800c2ee0 */ s2 = s2 << 3;   /* sll s2,s2,3 */
    /* 800c2ee4 */ s2 = s2 + shade_cache;   /* add s2,s2,t0 */
    /* 800c2ee8 */ f23 = MF(s1);   /* lwc1 f23,0(s1) */
    /* 800c2eec */ f25 = MF(s1 + 4);   /* lwc1 f25,4(s1) */
    /* 800c2ef0 */ f5 = MF(s1 + 8);   /* lwc1 f5,8(s1) */
    /* 800c2ef4 */ s3 = M32(s1 + 24);   /* lw s3,24(s1) */
    /* 800c2ef8 */ f19 = MF(s2);   /* lwc1 f19,0(s2) */
    /* 800c2efc */ f20 = MF(s2 + 4);   /* lwc1 f20,4(s2) */
    /* 800c2f00 */ f21 = MF(s4);   /* lwc1 f21,0(s4) */
    /* 800c2f04 */ f22 = MF(s4 + 4);   /* lwc1 f22,4(s4) */
    /* 800c2f08 */ f28 = MF(ctx + 276);   /* lwc1 f28,276(a0) */
    /* 800c2f0c */ f27 = MF(ctx + 280);   /* lwc1 f27,280(a0) */
    /* 800c2f10 */ f30 = MF(ctx + 268);   /* lwc1 f30,268(a0) */
    /* 800c2f14 */ f29 = MF(ctx + 272);   /* lwc1 f29,272(a0) */
    /* 800c2f18 */ cur = cur + 4;   /* addi v1,v1,4 */
    /* 800c2f1c */ ring_pos = ring_pos + 64;   /* addi a3,a3,64 */
    /* 800c2f20 */ ra = s6 & t7;   /* and ra,s6,t7 */
    /* 800c2f24 */ ra = ra & s3;   /* and ra,ra,s3 */
    /* 800c2f28 */ f21 = MADD_AT(f30, f28, f21, 0x800C2F28u);   /* madd.s f21,f30,f28,f21 */
    /* 800c2f2c */ ra = ra | t6;   /* or ra,ra,t6 */
    /* 800c2f30 */ f22 = MADD_AT(f29, f27, f22, 0x800C2F30u);   /* madd.s f22,f29,f27,f22 */
    /* 800c2f34 beq ra,zero,0x800c3534 ; or s5,s3,t7 */
    br = ra == 0;
    s5 = s3 | t7;
    if (br) return 0x800C3534;
    /* 800c2f3c j 0x800c30f4 ; ori s6,t7,0x0 */
    s6 = t7;
    return 0x800C30F4;
}

/* w1_vertex_fmt6 (0x800C2F44 .. 0x800C2FCC)
 * Vertex item, format 6 (8 bytes): position and shade from the cache, new uv (2 s16 at +4). */
static uint32_t w1_vertex_fmt6(W *w)
{
    int br;
    /* 800c2f44 */ s1 = s1 + pos_cache;   /* add s1,s1,t2 */
    /* 800c2f48 */ s4 = s4 << 3;   /* sll s4,s4,3 */
    /* 800c2f4c */ s4 = s4 + uv_cache;   /* add s4,s4,t1 */
    /* 800c2f50 */ s2 = s2 << 3;   /* sll s2,s2,3 */
    /* 800c2f54 */ s2 = s2 + shade_cache;   /* add s2,s2,t0 */
    /* 800c2f58 */ ra = (uint32_t)(int32_t)(int16_t)M16(cur + 4);   /* lh ra,4(v1) */
    /* 800c2f5c */ s3 = (uint32_t)(int32_t)(int16_t)M16(cur + 6);   /* lh s3,6(v1) */
    /* 800c2f60 */ f21 = bits_float(ra);   /* mtc1 ra,f21 */
    /* 800c2f64 */ f22 = bits_float(s3);   /* mtc1 s3,f22 */
    /* 800c2f68 */ f23 = MF(s1);   /* lwc1 f23,0(s1) */
    /* 800c2f6c */ f25 = MF(s1 + 4);   /* lwc1 f25,4(s1) */
    /* 800c2f70 */ f5 = MF(s1 + 8);   /* lwc1 f5,8(s1) */
    /* 800c2f74 */ s3 = M32(s1 + 24);   /* lw s3,24(s1) */
    /* 800c2f78 */ f28 = MF(ctx + 276);   /* lwc1 f28,276(a0) */
    /* 800c2f7c */ f27 = MF(ctx + 280);   /* lwc1 f27,280(a0) */
    /* 800c2f80 */ f30 = MF(ctx + 268);   /* lwc1 f30,268(a0) */
    /* 800c2f84 */ f29 = MF(ctx + 272);   /* lwc1 f29,272(a0) */
    /* 800c2f88 */ f21 = gfp_cvt_s_w((int32_t)float_bits(f21), 0x800C2F88u);   /* cvt.s.w f21,f21 */
    /* 800c2f8c */ f19 = MF(s2);   /* lwc1 f19,0(s2) */
    /* 800c2f90 */ f22 = gfp_cvt_s_w((int32_t)float_bits(f22), 0x800C2F90u);   /* cvt.s.w f22,f22 */
    /* 800c2f94 */ f20 = MF(s2 + 4);   /* lwc1 f20,4(s2) */
    /* 800c2f98 */ cur = cur + 8;   /* addi v1,v1,8 */
    /* 800c2f9c */ ring_pos = ring_pos + 64;   /* addi a3,a3,64 */
    /* 800c2fa0 */ ra = s6 & t7;   /* and ra,s6,t7 */
    /* 800c2fa4 */ ra = ra & s3;   /* and ra,ra,s3 */
    /* 800c2fa8 */ ra = ra | t6;   /* or ra,ra,t6 */
    /* 800c2fac */ MF(s4) = f21;   /* swc1 f21,0(s4) */
    /* 800c2fb0 */ f21 = MADD_AT(f30, f28, f21, 0x800C2FB0u);   /* madd.s f21,f30,f28,f21 */
    /* 800c2fb4 */ MF(s4 + 4) = f22;   /* swc1 f22,4(s4) */
    /* 800c2fb8 */ f22 = MADD_AT(f29, f27, f22, 0x800C2FB8u);   /* madd.s f22,f29,f27,f22 */
    /* 800c2fbc beq ra,zero,0x800c3534 ; or s5,s3,t7 */
    br = ra == 0;
    s5 = s3 | t7;
    if (br) return 0x800C3534;
    /* 800c2fc4 j 0x800c30f4 ; ori s6,t7,0x0 */
    s6 = t7;
    return 0x800C30F4;
}

/* w1_vertex_fmt5 (0x800C2FCC .. 0x800C3054)
 * Vertex item, format 5 (8 bytes): position and uv from the cache, new shade (2 s16 at +4). */
static uint32_t w1_vertex_fmt5(W *w)
{
    int br;
    /* 800c2fcc */ s1 = s1 + pos_cache;   /* add s1,s1,t2 */
    /* 800c2fd0 */ s4 = s4 << 3;   /* sll s4,s4,3 */
    /* 800c2fd4 */ s4 = s4 + uv_cache;   /* add s4,s4,t1 */
    /* 800c2fd8 */ s2 = s2 << 3;   /* sll s2,s2,3 */
    /* 800c2fdc */ s2 = s2 + shade_cache;   /* add s2,s2,t0 */
    /* 800c2fe0 */ s3 = (uint32_t)(int32_t)(int16_t)M16(cur + 4);   /* lh s3,4(v1) */
    /* 800c2fe4 */ ra = (uint32_t)(int32_t)(int16_t)M16(cur + 6);   /* lh ra,6(v1) */
    /* 800c2fe8 */ f19 = bits_float(s3);   /* mtc1 s3,f19 */
    /* 800c2fec */ f20 = bits_float(ra);   /* mtc1 ra,f20 */
    /* 800c2ff0 */ f23 = MF(s1);   /* lwc1 f23,0(s1) */
    /* 800c2ff4 */ f25 = MF(s1 + 4);   /* lwc1 f25,4(s1) */
    /* 800c2ff8 */ f5 = MF(s1 + 8);   /* lwc1 f5,8(s1) */
    /* 800c2ffc */ s3 = M32(s1 + 24);   /* lw s3,24(s1) */
    /* 800c3000 */ f28 = MF(ctx + 276);   /* lwc1 f28,276(a0) */
    /* 800c3004 */ f27 = MF(ctx + 280);   /* lwc1 f27,280(a0) */
    /* 800c3008 */ f30 = MF(ctx + 268);   /* lwc1 f30,268(a0) */
    /* 800c300c */ f29 = MF(ctx + 272);   /* lwc1 f29,272(a0) */
    /* 800c3010 */ f19 = gfp_cvt_s_w((int32_t)float_bits(f19), 0x800C3010u);   /* cvt.s.w f19,f19 */
    /* 800c3014 */ f21 = MF(s4);   /* lwc1 f21,0(s4) */
    /* 800c3018 */ f20 = gfp_cvt_s_w((int32_t)float_bits(f20), 0x800C3018u);   /* cvt.s.w f20,f20 */
    /* 800c301c */ f22 = MF(s4 + 4);   /* lwc1 f22,4(s4) */
    /* 800c3020 */ cur = cur + 8;   /* addi v1,v1,8 */
    /* 800c3024 */ ring_pos = ring_pos + 64;   /* addi a3,a3,64 */
    /* 800c3028 */ ra = s6 & t7;   /* and ra,s6,t7 */
    /* 800c302c */ ra = ra & s3;   /* and ra,ra,s3 */
    /* 800c3030 */ ra = ra | t6;   /* or ra,ra,t6 */
    /* 800c3034 */ MF(s2) = f19;   /* swc1 f19,0(s2) */
    /* 800c3038 */ f21 = MADD_AT(f30, f28, f21, 0x800C3038u);   /* madd.s f21,f30,f28,f21 */
    /* 800c303c */ MF(s2 + 4) = f20;   /* swc1 f20,4(s2) */
    /* 800c3040 */ f22 = MADD_AT(f29, f27, f22, 0x800C3040u);   /* madd.s f22,f29,f27,f22 */
    /* 800c3044 beq ra,zero,0x800c3534 ; or s5,s3,t7 */
    br = ra == 0;
    s5 = s3 | t7;
    if (br) return 0x800C3534;
    /* 800c304c j 0x800c30f4 ; ori s6,t7,0x0 */
    s6 = t7;
    return 0x800C30F4;
}

/* w1_vertex_fmt4 (0x800C3054 .. 0x800C30F4)
 * Vertex item, format 4 (12 bytes): position from the cache, new shade (+4, +6) and new uv (+8, +10). */
static uint32_t w1_vertex_fmt4(W *w)
{
    int br;
    /* 800c3054 */ s1 = s1 + pos_cache;   /* add s1,s1,t2 */
    /* 800c3058 */ s4 = s4 << 3;   /* sll s4,s4,3 */
    /* 800c305c */ s4 = s4 + uv_cache;   /* add s4,s4,t1 */
    /* 800c3060 */ s2 = s2 << 3;   /* sll s2,s2,3 */
    /* 800c3064 */ s2 = s2 + shade_cache;   /* add s2,s2,t0 */
    /* 800c3068 */ s3 = (uint32_t)(int32_t)(int16_t)M16(cur + 4);   /* lh s3,4(v1) */
    /* 800c306c */ ra = (uint32_t)(int32_t)(int16_t)M16(cur + 6);   /* lh ra,6(v1) */
    /* 800c3070 */ f19 = bits_float(s3);   /* mtc1 s3,f19 */
    /* 800c3074 */ f20 = bits_float(ra);   /* mtc1 ra,f20 */
    /* 800c3078 */ ra = (uint32_t)(int32_t)(int16_t)M16(cur + 8);   /* lh ra,8(v1) */
    /* 800c307c */ s3 = (uint32_t)(int32_t)(int16_t)M16(cur + 10);   /* lh s3,10(v1) */
    /* 800c3080 */ f21 = bits_float(ra);   /* mtc1 ra,f21 */
    /* 800c3084 */ f22 = bits_float(s3);   /* mtc1 s3,f22 */
    /* 800c3088 */ f23 = MF(s1);   /* lwc1 f23,0(s1) */
    /* 800c308c */ f19 = gfp_cvt_s_w((int32_t)float_bits(f19), 0x800C308Cu);   /* cvt.s.w f19,f19 */
    /* 800c3090 */ f25 = MF(s1 + 4);   /* lwc1 f25,4(s1) */
    /* 800c3094 */ f20 = gfp_cvt_s_w((int32_t)float_bits(f20), 0x800C3094u);   /* cvt.s.w f20,f20 */
    /* 800c3098 */ s3 = M32(s1 + 24);   /* lw s3,24(s1) */
    /* 800c309c */ f21 = gfp_cvt_s_w((int32_t)float_bits(f21), 0x800C309Cu);   /* cvt.s.w f21,f21 */
    /* 800c30a0 */ f5 = MF(s1 + 8);   /* lwc1 f5,8(s1) */
    /* 800c30a4 */ f22 = gfp_cvt_s_w((int32_t)float_bits(f22), 0x800C30A4u);   /* cvt.s.w f22,f22 */
    /* 800c30a8 */ f28 = MF(ctx + 276);   /* lwc1 f28,276(a0) */
    /* 800c30ac */ f27 = MF(ctx + 280);   /* lwc1 f27,280(a0) */
    /* 800c30b0 */ f30 = MF(ctx + 268);   /* lwc1 f30,268(a0) */
    /* 800c30b4 */ f29 = MF(ctx + 272);   /* lwc1 f29,272(a0) */
    /* 800c30b8 */ MF(s4) = f21;   /* swc1 f21,0(s4) */
    /* 800c30bc */ MF(s4 + 4) = f22;   /* swc1 f22,4(s4) */
    /* 800c30c0 */ cur = cur + 12;   /* addi v1,v1,12 */
    /* 800c30c4 */ ring_pos = ring_pos + 64;   /* addi a3,a3,64 */
    /* 800c30c8 */ ra = s6 & t7;   /* and ra,s6,t7 */
    /* 800c30cc */ ra = ra & s3;   /* and ra,ra,s3 */
    /* 800c30d0 */ ra = ra | t6;   /* or ra,ra,t6 */
    /* 800c30d4 */ MF(s2) = f19;   /* swc1 f19,0(s2) */
    /* 800c30d8 */ f21 = MADD_AT(f30, f28, f21, 0x800C30D8u);   /* madd.s f21,f30,f28,f21 */
    /* 800c30dc */ MF(s2 + 4) = f20;   /* swc1 f20,4(s2) */
    /* 800c30e0 */ f22 = MADD_AT(f29, f27, f22, 0x800C30E0u);   /* madd.s f22,f29,f27,f22 */
    /* 800c30e4 beq ra,zero,0x800c3534 ; or s5,s3,t7 */
    br = ra == 0;
    s5 = s3 | t7;
    if (br) return 0x800C3534;
    /* 800c30ec j 0x800c30f4 ; ori s6,t7,0x0 */
    s6 = t7;
    return 0x800C30F4;
}

/* w1_vertex_reused (0x800C30F4 .. 0x800C3130)
 * End of a vertex whose position came from the cache and that completes no triangle: record the vertex in the ring (the
 * three slot addresses; word 0 = 0 marks it as not yet completed for the clipper), t6 counts down the first vertices of the strip,
 * s0 = 0 (no strip packet open), the outcode moves on (t7 = s3), bit 24 of t5 flips, and the next item is fetched (a class item
 * goes to w1_class_dispatch, a vertex to the routine of its format). */
static uint32_t w1_vertex_reused(W *w)
{
    int br;
    /* 800c30f4 */ t6 = (int32_t)t6 < 0;   /* slti t6,t6,0 */
    /* 800c30f8 */ s0 = 0x0;   /* ori s0,zero,0x0 */
    /* 800c30fc */ ra = M8(cur);   /* lbu ra,0(v1) */
    /* 800c3100 */ ring_pos = ring_pos & 0xc0;   /* andi a3,a3,0xc0 */
    /* 800c3104 */ a2 = ring_pos + ring;   /* add a2,a3,a1 */
    /* 800c3108 */ M32(a2 + 4) = s1;   /* sw s1,4(a2) */
    /* 800c310c */ s1 = M8(cur + 3);   /* lbu s1,3(v1) */
    /* 800c3110 */ s5 = ra & 0xe0;   /* andi s5,ra,0xe0 */
    /* 800c3114 */ M32(a2 + 8) = s4;   /* sw s4,8(a2) */
    /* 800c3118 */ M32(a2 + 12) = s2;   /* sw s2,12(a2) */
    /* 800c311c */ M32(a2) = 0;   /* sw zero,0(a2) */
    /* 800c3120 */ t7 = s3;   /* ori t7,s3,0x0 */
    /* 800c3124 */ s7 = 0x100 << 16;   /* lui s7,0x100 */
    /* 800c3128 beq s5,zero,0x800c3448 ; xor t5,t5,s7 */
    br = s5 == 0;
    t5 = t5 ^ s7;
    if (br) return 0x800C3448;
    return 0x800C3130;
}

/* w1_class_dispatch (0x800C3130 .. 0x800C3148)
 * A non-zero class: *(ctx + 0x1E0 + class / 8) is the routine: 0x20 / 0x40 strip start (w1_strip_start, entry 0x3148),
 * 0x60 / 0x80 strip start that keeps the packet headers (entry 0x3168), 0xA0 texture item, 0xC0 skip item (12 bytes), 0xE0 the end
 * (0x800C3388, the epilogue).  s3 = ctx + (byte 0 & 0x1C): the vertex routine of the strip start's own first vertex is found there. */
static uint32_t w1_class_dispatch(W *w)
{
    /* 800c3130 */ s2 = s5 >> 3;   /* srl s2,s5,3 */
    /* 800c3134 */ s2 = s2 + ctx;   /* add s2,s2,a0 */
    /* 800c3138 */ s2 = M32(s2 + 480);   /* lw s2,480(s2) */
    /* 800c313c */ ra = ra & 0x1c;   /* andi ra,ra,0x1c */
    /* 800c3140 jr s2 ; add s3,ra,a0 */
    { uint32_t jt = s2;
      s3 = ra + ctx;
      return jt; }
}

/* w1_strip_start (0x800C3148 .. 0x800C31C8)
 * Strip start item (20 bytes): +4 the byte count (x 2) the strip packets need, +8 the packet header word (entry 0x3148 only:
 * t4 = word with bits 3..9 cleared | 0x50 for the follow-on vertices, t5 = ... | 0xC8 for the first triangle; t6 = -1 counts the first
 * vertices; s0 = 0), +12 / +16 / +20 three more words.  Makes room for the byte count (room routine when short), writes the 16-byte
 * packet (ctx+0x18C header, +16, +20, +12) and jumps to the vertex routine of the item's own format with the cache slots of its
 * bytes 1..3; the first vertex item starts 20 bytes on (its header word is the packet's +20 word). */
static uint32_t w1_strip_start(W *w, uint32_t pc)
{
    int br;
    switch (pc) {
    case 0x800C3168: goto L_800c3168;
    default: break;
    }
    /* 800c3148 */ t4 = M32(cur + 8);   /* lw t4,8(v1) */
    /* 800c314c */ t5 = 0x3f8;   /* ori t5,zero,0x3f8 */
    /* 800c3150 */ t5 = ~t5;   /* nor t5,t5,zero */
    /* 800c3154 */ t4 = t5 & t4;   /* and t4,t5,t4 */
    /* 800c3158 */ t5 = t4 | 0xc8;   /* ori t5,t4,0xc8 */
    /* 800c315c */ t4 = t4 | 0x50;   /* ori t4,t4,0x50 */
    /* 800c3160 */ t6 = -1;   /* addi t6,zero,-1 */
    /* 800c3164 */ s0 = 0x0;   /* ori s0,zero,0x0 */
L_800c3168:;
    /* 800c3168 */ t3 = M32(cur + 4);   /* lw t3,4(v1) */
    /* 800c316c */ ra = M32(gc + 892);   /* lw ra,892(at) */
    /* 800c3170 */ t3 = t3 << 1;   /* sll t3,t3,1 */
    /* 800c3174 */ s3 = M32(s3 + 448);   /* lw s3,448(s3) */
    /* 800c3178 */ s2 = M8(cur + 2);   /* lbu s2,2(v1) */
    /* 800c317c */ s4 = M8(cur + 1);   /* lbu s4,1(v1) */
    /* 800c3180 */ ra = ra - t3;   /* sub ra,ra,t3 */
    /* 800c3184 regimm16 ra,0x800c2970 ; sll s1,s1,5 */
    br = (int32_t)ra < 0;
    s1 = s1 << 5;
    ra = 0x800C318C;
    if (br) room(w);
    /* 800c318c */ ra = M32(gc + 892);   /* lw ra,892(at) */
    /* 800c3190 */ s5 = M32(ctx + 396);   /* lw s5,396(a0) */
    /* 800c3194 */ s7 = M32(cur + 16);   /* lw s7,16(v1) */
    /* 800c3198 */ t8 = M32(cur + 20);   /* lw t8,20(v1) */
    /* 800c319c */ t9 = M32(cur + 12);   /* lw t9,12(v1) */
    /* 800c31a0 */ ra = ra - 16;   /* addi ra,ra,-16 */
    /* 800c31a4 */ M32(gc + 892) = ra;   /* sw ra,892(at) */
    /* 800c31a8 */ M32(fifo) = s5;   /* sw s5,0(v0) */
    /* 800c31ac */ M32(fifo + 4) = s7;   /* sw s7,4(v0) */
    /* 800c31b0 */ M32(fifo + 8) = t8;   /* sw t8,8(v0) */
    /* 800c31b4 */ M32(fifo + 12) = t9;   /* sw t9,12(v0) */
    /* 800c31b8 */ fifo = fifo + 16;   /* addi v0,v0,16 */
    /* 800c31bc */ M32(gc + 884) = fifo;   /* sw v0,884(at) */
    /* 800c31c0 jr s3 ; addi v1,v1,20 */
    { uint32_t jt = s3;
      cur = cur + 20;
      return jt; }
}

/* w1_skip_item (0x800C31C8 .. 0x800C31D0)
 * Skip item (class 0xC0): 12 bytes, nothing done. */
static uint32_t w1_skip_item(W *w)
{
    /* 800c31c8 j 0x800c2acc ; addi v1,v1,12 */
    cur = cur + 12;
    return 0x800C2ACC;
}

/* w1_texture_item (0x800C31D0 .. 0x800C3388)
 * Texture item (class 0xA0): bytes 1..3 are the index of an 80-byte texture record (ctx+0x9C).  When the model has a texture
 * animation table (ctx+0x11C) and the record has its flag 0x20 (+3), the record's animation entry (16 bytes, index at +26) sets the
 * uv terms ctx+0x10C .. 0x118 (two of its four floats are scaled: one by 256, the other by 256 >> (bits 21..22 of the record's +20), which
 * one depending on bit 20 of it), otherwise they become 0, 0, 1.0, 1.0 (ctx+0x13C).  Then the register packet for the texture: a
 * short one (16 bytes: ctx+0x188 header, the record's +16 | ctx+0x168 and +20 (bits 12..17 cleared) | ctx+0x144 words, +12) unless
 * bits 8..10 of the first word read 001, a long one (68 bytes: plus ctx+0x190 and the record's +32 .. +76 floats) in that case.
 * Room routine when short of room. */
static uint32_t w1_texture_item(W *w)
{
    int br;
    /* 800c31d0 */ t3 = M32(cur);   /* lw t3,0(v1) */
    /* 800c31d4 */ s2 = M32(ctx + 156);   /* lw s2,156(a0) */
    /* 800c31d8 */ ra = M32(gc + 892);   /* lw ra,892(at) */
    /* 800c31dc */ t3 = t3 >> 8;   /* srl t3,t3,8 */
    /* 800c31e0 */ s1 = t3 << 4;   /* sll s1,t3,4 */
    /* 800c31e4 */ t3 = t3 << 6;   /* sll t3,t3,6 */
    /* 800c31e8 */ s1 = s1 + t3;   /* add s1,s1,t3 */
    /* 800c31ec */ s1 = s1 + s2;   /* add s1,s1,s2 */
    /* 800c31f0 */ t3 = M32(ctx + 284);   /* lw t3,284(a0) */
    /* 800c31f4 */ s4 = M32(ctx + 360);   /* lw s4,360(a0) */
    /* 800c31f8 */ s2 = M32(s1 + 16);   /* lw s2,16(s1) */
    /* 800c31fc beq t3,zero,0x800c3290 ; lw s3,20(s1) */
    br = t3 == 0;
    s3 = M32(s1 + 20);
    if (br) goto L_800c3290;
    /* 800c3204 */ s5 = (uint32_t)(int32_t)(int16_t)M16(s1 + 26);   /* lh s5,26(s1) */
    /* 800c3208 */ f5 = MF(ctx + 316);   /* lwc1 f5,316(a0) */
    /* 800c320c */ s7 = (uint32_t)(int32_t)(int8_t)M8(s1 + 3);   /* lb s7,3(s1) */
    /* 800c3210 */ M32(ctx + 272) = 0;   /* sw zero,272(a0) */
    /* 800c3214 */ s7 = s7 & 0x20;   /* andi s7,s7,0x20 */
    /* 800c3218 */ MF(ctx + 276) = f5;   /* swc1 f5,276(a0) */
    /* 800c321c */ MF(ctx + 280) = f5;   /* swc1 f5,280(a0) */
    /* 800c3220 beq s7,zero,0x800c3290 ; sw zero,268(a0) */
    br = s7 == 0;
    M32(ctx + 268) = 0;
    if (br) goto L_800c3290;
    /* 800c3228 */ s5 = s5 << 4;   /* sll s5,s5,4 */
    /* 800c322c */ t3 = s5 + t3;   /* add t3,s5,t3 */
    /* 800c3230 */ f5 = MF(t3 + 4);   /* lwc1 f5,4(t3) */
    /* 800c3234 */ f19 = MF(t3 + 12);   /* lwc1 f19,12(t3) */
    /* 800c3238 */ f20 = MF(t3);   /* lwc1 f20,0(t3) */
    /* 800c323c */ f21 = MF(t3 + 8);   /* lwc1 f21,8(t3) */
    /* 800c3240 */ s5 = M32(s1 + 20);   /* lw s5,20(s1) */
    /* 800c3244 */ t3 = 0x100;   /* ori t3,zero,0x100 */
    /* 800c3248 */ s7 = s5 >> 21;   /* srl s7,s5,21 */
    /* 800c324c */ s7 = s7 & 0x3;   /* andi s7,s7,0x3 */
    /* 800c3250 */ t3 = t3 >> (s7 & 31);   /* srlv t3,t3,s7 */
    /* 800c3254 */ s5 = s5 << 11;   /* sll s5,s5,11 */
    /* 800c3258 bltz s5,0x800c3268 ; ori s5,zero,0x100 */
    br = (int32_t)s5 < 0;
    s5 = 0x100;
    if (br) goto L_800c3268;
    /* 800c3260 */ s5 = t3;   /* ori s5,t3,0x0 */
    /* 800c3264 */ t3 = 0x100;   /* ori t3,zero,0x100 */
L_800c3268:;
    /* 800c3268 */ f22 = bits_float(s5);   /* mtc1 s5,f22 */
    /* 800c326c */ f23 = bits_float(t3);   /* mtc1 t3,f23 */
    /* 800c3270 */ f22 = gfp_cvt_s_w((int32_t)float_bits(f22), 0x800C3270u);   /* cvt.s.w f22,f22 */
    /* 800c3274 */ f23 = gfp_cvt_s_w((int32_t)float_bits(f23), 0x800C3274u);   /* cvt.s.w f23,f23 */
    /* 800c3278 */ f5 = gfp_mul(f5, f22, 0x800C3278u);   /* mul.s f5,f5,f22 */
    /* 800c327c */ f19 = gfp_mul(f19, f23, 0x800C327Cu);   /* mul.s f19,f19,f23 */
    /* 800c3280 */ MF(ctx + 268) = f5;   /* swc1 f5,268(a0) */
    /* 800c3284 */ MF(ctx + 272) = f19;   /* swc1 f19,272(a0) */
    /* 800c3288 */ MF(ctx + 276) = f20;   /* swc1 f20,276(a0) */
    /* 800c328c */ MF(ctx + 280) = f21;   /* swc1 f21,280(a0) */
L_800c3290:;
    /* 800c3290 */ t3 = 0x3f;   /* ori t3,zero,0x3f */
    /* 800c3294 */ t3 = t3 << 12;   /* sll t3,t3,12 */
    /* 800c3298 */ t3 = ~(t3 | t3);   /* nor t3,t3,t3 */
    /* 800c329c */ s3 = s3 & t3;   /* and s3,s3,t3 */
    /* 800c32a0 */ t3 = M32(ctx + 324);   /* lw t3,324(a0) */
    /* 800c32a4 */ s3 = s3 | t3;   /* or s3,s3,t3 */
    /* 800c32a8 */ t3 = 68;   /* addi t3,zero,68 */
    /* 800c32ac */ ra = ra - t3;   /* sub ra,ra,t3 */
    /* 800c32b0 regimm16 ra,0x800c2970 ; or s2,s2,s4 */
    br = (int32_t)ra < 0;
    s2 = s2 | s4;
    ra = 0x800C32B8;
    if (br) room(w);
    /* 800c32b8 */ cur = cur + 4;   /* addi v1,v1,4 */
    /* 800c32bc */ s4 = M32(s1 + 12);   /* lw s4,12(s1) */
    /* 800c32c0 */ ra = s2 & 0x700;   /* andi ra,s2,0x700 */
    /* 800c32c4 */ ra = ra ^ 0x100;   /* xori ra,ra,0x100 */
    /* 800c32c8 bne ra,zero,0x800c3360 ; lw ra,892(at) */
    br = ra != 0;
    ra = M32(gc + 892);
    if (br) goto L_800c3360;
    /* 800c32d0 */ s5 = M32(ctx + 392);   /* lw s5,392(a0) */
    /* 800c32d4 */ ra = ra - 68;   /* addi ra,ra,-68 */
    /* 800c32d8 */ M32(fifo) = s5;   /* sw s5,0(v0) */
    /* 800c32dc */ M32(fifo + 4) = s2;   /* sw s2,4(v0) */
    /* 800c32e0 */ M32(fifo + 8) = s3;   /* sw s3,8(v0) */
    /* 800c32e4 */ M32(fifo + 12) = s4;   /* sw s4,12(v0) */
    /* 800c32e8 */ s2 = M32(ctx + 400);   /* lw s2,400(a0) */
    /* 800c32ec */ f5 = MF(s1 + 32);   /* lwc1 f5,32(s1) */
    /* 800c32f0 */ f19 = MF(s1 + 36);   /* lwc1 f19,36(s1) */
    /* 800c32f4 */ f20 = MF(s1 + 40);   /* lwc1 f20,40(s1) */
    /* 800c32f8 */ f21 = MF(s1 + 44);   /* lwc1 f21,44(s1) */
    /* 800c32fc */ M32(fifo + 16) = s2;   /* sw s2,16(v0) */
    /* 800c3300 */ MF(fifo + 20) = f5;   /* swc1 f5,20(v0) */
    /* 800c3304 */ MF(fifo + 24) = f19;   /* swc1 f19,24(v0) */
    /* 800c3308 */ MF(fifo + 28) = f20;   /* swc1 f20,28(v0) */
    /* 800c330c */ MF(fifo + 32) = f21;   /* swc1 f21,32(v0) */
    /* 800c3310 */ f5 = MF(s1 + 48);   /* lwc1 f5,48(s1) */
    /* 800c3314 */ f19 = MF(s1 + 52);   /* lwc1 f19,52(s1) */
    /* 800c3318 */ f20 = MF(s1 + 56);   /* lwc1 f20,56(s1) */
    /* 800c331c */ f21 = MF(s1 + 60);   /* lwc1 f21,60(s1) */
    /* 800c3320 */ f22 = MF(s1 + 64);   /* lwc1 f22,64(s1) */
    /* 800c3324 */ f23 = MF(s1 + 68);   /* lwc1 f23,68(s1) */
    /* 800c3328 */ f24 = MF(s1 + 72);   /* lwc1 f24,72(s1) */
    /* 800c332c */ f25 = MF(s1 + 76);   /* lwc1 f25,76(s1) */
    /* 800c3330 */ MF(fifo + 36) = f5;   /* swc1 f5,36(v0) */
    /* 800c3334 */ MF(fifo + 40) = f19;   /* swc1 f19,40(v0) */
    /* 800c3338 */ MF(fifo + 44) = f20;   /* swc1 f20,44(v0) */
    /* 800c333c */ MF(fifo + 48) = f21;   /* swc1 f21,48(v0) */
    /* 800c3340 */ MF(fifo + 52) = f22;   /* swc1 f22,52(v0) */
    /* 800c3344 */ MF(fifo + 56) = f23;   /* swc1 f23,56(v0) */
    /* 800c3348 */ MF(fifo + 60) = f24;   /* swc1 f24,60(v0) */
    /* 800c334c */ MF(fifo + 64) = f25;   /* swc1 f25,64(v0) */
    /* 800c3350 */ fifo = fifo + 68;   /* addi v0,v0,68 */
    /* 800c3354 */ M32(gc + 892) = ra;   /* sw ra,892(at) */
    /* 800c3358 j 0x800c2acc ; sw v0,884(at) */
    M32(gc + 884) = fifo;
    return 0x800C2ACC;
L_800c3360:;
    /* 800c3360 */ s5 = M32(ctx + 392);   /* lw s5,392(a0) */
    /* 800c3364 */ ra = ra - 16;   /* addi ra,ra,-16 */
    /* 800c3368 */ M32(fifo) = s5;   /* sw s5,0(v0) */
    /* 800c336c */ M32(fifo + 4) = s2;   /* sw s2,4(v0) */
    /* 800c3370 */ M32(fifo + 8) = s3;   /* sw s3,8(v0) */
    /* 800c3374 */ M32(fifo + 12) = s4;   /* sw s4,12(v0) */
    /* 800c3378 */ fifo = fifo + 16;   /* addi v0,v0,16 */
    /* 800c337c */ M32(gc + 892) = ra;   /* sw ra,892(at) */
    /* 800c3380 j 0x800c2acc ; sw v0,884(at) */
    M32(gc + 884) = fifo;
    return 0x800C2ACC;
}

/* w1_vertex_stored (0x800C33EC .. 0x800C3460)
 * A vertex that completes no triangle (one of the first two of a strip, or a triangle whose three outcodes share an outside
 * bit): project it to the screen (f23 = x'/w' * halfw + xcenter, f25 = y'/w' * halfh + ycenter, f5 = (1/w') * wscale are stored
 * in the position slot, +0 / +4 / +8), record the vertex in the ring, s0 = 0, t7 = s3, flip bit 24 of t5, next item.  The entry
 * 0x800C3448 is the fetch of the next item (as w1_item_loop) for w1_vertex_reused. */
static uint32_t w1_vertex_stored(W *w, uint32_t pc)
{
    int br;
    switch (pc) {
    case 0x800C3448: goto L_800c3448;
    default: break;
    }
    /* 800c33ec */ f25 = gfp_mul(f23, f5, 0x800C33ECu);   /* mul.s f25,f23,f5 */
    /* 800c33f0 */ t6 = (int32_t)t6 < 0;   /* slti t6,t6,0 */
    /* 800c33f4 */ f23 = gfp_mul(f24, f5, 0x800C33F4u);   /* mul.s f23,f24,f5 */
    /* 800c33f8 */ s0 = 0x0;   /* ori s0,zero,0x0 */
    /* 800c33fc */ f5 = gfp_mul(f5, f2, 0x800C33FCu);   /* mul.s f5,f5,f2 */
    /* 800c3400 */ ra = M8(cur);   /* lbu ra,0(v1) */
    /* 800c3404 */ f25 = MADD_AT(f0, f25, f3, 0x800C3404u);   /* madd.s f25,f0,f25,f3 */
    /* 800c3408 */ ring_pos = ring_pos & 0xc0;   /* andi a3,a3,0xc0 */
    /* 800c340c */ f23 = MADD_AT(f1, f23, f4, 0x800C340Cu);   /* madd.s f23,f1,f23,f4 */
    /* 800c3410 */ a2 = ring_pos + ring;   /* add a2,a3,a1 */
    /* 800c3414 */ M32(a2 + 4) = s1;   /* sw s1,4(a2) */
    /* 800c3418 */ s5 = ra & 0xe0;   /* andi s5,ra,0xe0 */
    /* 800c341c */ M32(a2 + 8) = s4;   /* sw s4,8(a2) */
    /* 800c3420 */ M32(a2 + 12) = s2;   /* sw s2,12(a2) */
    /* 800c3424 */ M32(a2) = 0;   /* sw zero,0(a2) */
    /* 800c3428 */ MF(s1 + 8) = f5;   /* swc1 f5,8(s1) */
    /* 800c342c */ MF(s1 + 4) = f25;   /* swc1 f25,4(s1) */
    /* 800c3430 */ MF(s1) = f23;   /* swc1 f23,0(s1) */
    /* 800c3434 */ s1 = M8(cur + 3);   /* lbu s1,3(v1) */
    /* 800c3438 */ t7 = s3;   /* ori t7,s3,0x0 */
    /* 800c343c */ s7 = 0x100 << 16;   /* lui s7,0x100 */
    /* 800c3440 bne s5,zero,0x800c3130 ; xor t5,t5,s7 */
    br = s5 != 0;
    t5 = t5 ^ s7;
    if (br) return 0x800C3130;
L_800c3448:;
    /* 800c3448 */ s2 = M8(cur + 2);   /* lbu s2,2(v1) */
    /* 800c344c */ ra = ra + ctx;   /* add ra,ra,a0 */
    /* 800c3450 */ ra = M32(ra + 448);   /* lw ra,448(ra) */
    /* 800c3454 */ s4 = M8(cur + 1);   /* lbu s4,1(v1) */
    /* 800c3458 jr ra ; sll s1,s1,5 */
    { uint32_t jt = ra;
      s1 = s1 << 5;
      return jt; }
}

/* w1_vertex_clip (0x800C3460 .. 0x800C34AC)
 * The triangle (this vertex and the two before it) is partly outside: project this vertex as above, record it in the ring,
 * call the clipper (clip2_polygon), then shift the outcodes (s6 = t7, t7 = s3), flip bit 24 of t5 and fetch the next item.  The entry
 * 0x800C3478 is the variant for a vertex whose position came from the cache (already projected). */
static uint32_t w1_vertex_clip(W *w, uint32_t pc)
{
    switch (pc) {
    case 0x800C3478: goto L_800c3478;
    default: break;
    }
    /* 800c3460 */ f5 = gfp_mul(f5, f2, 0x800C3460u);   /* mul.s f5,f5,f2 */
    /* 800c3464 */ f25 = MADD_AT(f0, f25, f3, 0x800C3464u);   /* madd.s f25,f0,f25,f3 */
    /* 800c3468 */ f23 = MADD_AT(f1, f23, f4, 0x800C3468u);   /* madd.s f23,f1,f23,f4 */
    /* 800c346c */ MF(s1 + 8) = f5;   /* swc1 f5,8(s1) */
    /* 800c3470 */ MF(s1 + 4) = f25;   /* swc1 f25,4(s1) */
    /* 800c3474 */ MF(s1) = f23;   /* swc1 f23,0(s1) */
L_800c3478:;
    /* 800c3478 */ ring_pos = ring_pos & 0xc0;   /* andi a3,a3,0xc0 */
    /* 800c347c */ a2 = ring_pos + ring;   /* add a2,a3,a1 */
    /* 800c3480 */ M32(a2 + 4) = s1;   /* sw s1,4(a2) */
    /* 800c3484 */ M32(a2 + 8) = s4;   /* sw s4,8(a2) */
    /* 800c3488 */ M32(a2 + 12) = s2;   /* sw s2,12(a2) */
    /* 800c348c jal 0x800c2410 ; sw zero,0(a2) */
    M32(a2) = 0;
    ra = 0x800C3494;
    clip2_polygon(w);
    /* 800c3494 */ s6 = t7;   /* ori s6,t7,0x0 */
    /* 800c3498 */ t7 = s3;   /* ori t7,s3,0x0 */
    /* 800c349c */ s7 = 0x100 << 16;   /* lui s7,0x100 */
    /* 800c34a0 */ s0 = 0x0;   /* ori s0,zero,0x0 */
    /* 800c34a4 j 0x800c2acc ; xor t5,t5,s7 */
    t5 = t5 ^ s7;
    return 0x800C2ACC;
}

/* w1_vertex_strip (0x800C34AC .. 0x800C3534)
 * The strip packet is open (s0 != 0) and the next triangle is completely inside: project this vertex, divide its uv by w',
 * write it as one 32-byte strip vertex (header t4, x, y, w, uv, shade) and go on.  The entry 0x800C34D0 skips the projection (cached
 * position). */
static uint32_t w1_vertex_strip(W *w, uint32_t pc)
{
    switch (pc) {
    case 0x800C34D0: goto L_800c34d0;
    default: break;
    }
    /* 800c34ac */ f19 = gfp_mul(f19, f5, 0x800C34ACu);   /* mul.s f19,f19,f5 */
    /* 800c34b0 */ f20 = gfp_mul(f20, f5, 0x800C34B0u);   /* mul.s f20,f20,f5 */
    /* 800c34b4 */ f25 = MADD_AT(f0, f25, f3, 0x800C34B4u);   /* madd.s f25,f0,f25,f3 */
    /* 800c34b8 */ f23 = MADD_AT(f1, f23, f4, 0x800C34B8u);   /* madd.s f23,f1,f23,f4 */
    /* 800c34bc */ f21 = gfp_mul(f21, f5, 0x800C34BCu);   /* mul.s f21,f21,f5 */
    /* 800c34c0 */ f22 = gfp_mul(f22, f5, 0x800C34C0u);   /* mul.s f22,f22,f5 */
    /* 800c34c4 */ MF(s1 + 8) = f5;   /* swc1 f5,8(s1) */
    /* 800c34c8 */ MF(s1 + 4) = f25;   /* swc1 f25,4(s1) */
    /* 800c34cc */ MF(s1) = f23;   /* swc1 f23,0(s1) */
L_800c34d0:;
    /* 800c34d0 */ M32(fifo) = t4;   /* sw t4,0(v0) */
    /* 800c34d4 */ MF(fifo + 4) = f23;   /* swc1 f23,4(v0) */
    /* 800c34d8 */ MF(fifo + 8) = f25;   /* swc1 f25,8(v0) */
    /* 800c34dc */ MF(fifo + 12) = f5;   /* swc1 f5,12(v0) */
    /* 800c34e0 */ MF(fifo + 16) = f21;   /* swc1 f21,16(v0) */
    /* 800c34e4 */ MF(fifo + 20) = f22;   /* swc1 f22,20(v0) */
    /* 800c34e8 */ MF(fifo + 24) = f19;   /* swc1 f19,24(v0) */
    /* 800c34ec */ MF(fifo + 28) = f20;   /* swc1 f20,28(v0) */
    /* 800c34f0 */ ra = M32(gc + 892);   /* lw ra,892(at) */
    /* 800c34f4 */ fifo = fifo + 32;   /* addi v0,v0,32 */
    /* 800c34f8 */ ra = ra - 32;   /* addi ra,ra,-32 */
    /* 800c34fc */ M32(gc + 884) = fifo;   /* sw v0,884(at) */
    /* 800c3500 */ M32(gc + 892) = ra;   /* sw ra,892(at) */
    /* 800c3504 */ t3 = t3 - 32;   /* addi t3,t3,-32 */
    /* 800c3508 */ ring_pos = ring_pos & 0xc0;   /* andi a3,a3,0xc0 */
    /* 800c350c */ a2 = ring_pos + ring;   /* add a2,a3,a1 */
    /* 800c3510 */ M32(a2 + 4) = s1;   /* sw s1,4(a2) */
    /* 800c3514 */ M32(a2 + 8) = s4;   /* sw s4,8(a2) */
    /* 800c3518 */ M32(a2 + 12) = s2;   /* sw s2,12(a2) */
    /* 800c351c */ M32(a2) = 0;   /* sw zero,0(a2) */
    /* 800c3520 */ s6 = t7;   /* ori s6,t7,0x0 */
    /* 800c3524 */ t7 = s3;   /* ori t7,s3,0x0 */
    /* 800c3528 */ s7 = 0x100 << 16;   /* lui s7,0x100 */
    /* 800c352c j 0x800c2acc ; xor t5,t5,s7 */
    t5 = t5 ^ s7;
    return 0x800C2ACC;
}

/* w1_decide_reused (0x800C3534 .. 0x800C356C)
 * Decision after a cached-position vertex: a non-zero union of the three outcodes (s5 = s3 | t7 | s6) goes to the clipper
 * path (0x800C3478), s0 != 0 to the strip vertex path (0x800C34D0), otherwise this is the first triangle: the room check for the
 * 88-byte packet (room routine through 0x800C2970 with the return address ctx+0x200 = 0x800C35B8) and w1_first_triangle. */
static uint32_t w1_decide_reused(W *w)
{
    int br;
    /* 800c3534 */ f19 = gfp_mul(f19, f5, 0x800C3534u);   /* mul.s f19,f19,f5 */
    /* 800c3538 */ s5 = s5 | s6;   /* or s5,s5,s6 */
    /* 800c353c bne s5,zero,0x800c3478 ; mul.s f20,f20,f5 */
    br = s5 != 0;
    f20 = gfp_mul(f20, f5, 0x800C3540u);
    if (br) return 0x800C3478;
    /* 800c3544 */ f21 = gfp_mul(f21, f5, 0x800C3544u);   /* mul.s f21,f21,f5 */
    /* 800c3548 bne s0,zero,0x800c34d0 ; mul.s f22,f22,f5 */
    br = s0 != 0;
    f22 = gfp_mul(f22, f5, 0x800C354Cu);
    if (br) return 0x800C34D0;
    /* 800c3550 */ ra = M32(gc + 892);   /* lw ra,892(at) */
    /* 800c3554 */ t3 = t3 + 56;   /* addi t3,t3,56 */
    /* 800c3558 */ ra = ra - t3;   /* sub ra,ra,t3 */
    /* 800c355c bgez ra,0x800c35b8 ; nop */
    if ((int32_t)ra >= 0) return 0x800C35B8;
    /* 800c3564 j 0x800c2970 ; lw ra,512(a0) */
    ra = M32(ctx + 512);
    room(w);
    return ra;
}

/* w1_decide_new (0x800C356C .. 0x800C35B8)
 * Decision after a new-position vertex that completes a triangle: s5 = s3 | t7 | s6 (union of the three outcodes) non-zero goes to
 * w1_vertex_clip, s0 != 0 to w1_vertex_strip, otherwise this is the first triangle of the strip: scale the uv by 1/w', project the
 * vertex, check the room for 56 more bytes and fall into w1_first_triangle. */
static uint32_t w1_decide_new(W *w)
{
    int br;
    /* 800c356c */ s5 = s5 | s6;   /* or s5,s5,s6 */
    /* 800c3570 */ f25 = gfp_mul(f23, f5, 0x800C3570u);   /* mul.s f25,f23,f5 */
    /* 800c3574 bne s5,zero,0x800c3460 ; mul.s f23,f24,f5 */
    br = s5 != 0;
    f23 = gfp_mul(f24, f5, 0x800C3578u);
    if (br) return 0x800C3460;
    /* 800c357c bne s0,zero,0x800c34ac ; mul.s f5,f5,f2 */
    br = s0 != 0;
    f5 = gfp_mul(f5, f2, 0x800C3580u);
    if (br) return 0x800C34AC;
    /* 800c3584 */ f19 = gfp_mul(f19, f5, 0x800C3584u);   /* mul.s f19,f19,f5 */
    /* 800c3588 */ ra = M32(gc + 892);   /* lw ra,892(at) */
    /* 800c358c */ f20 = gfp_mul(f20, f5, 0x800C358Cu);   /* mul.s f20,f20,f5 */
    /* 800c3590 */ f25 = MADD_AT(f0, f25, f3, 0x800C3590u);   /* madd.s f25,f0,f25,f3 */
    /* 800c3594 */ t3 = t3 + 56;   /* addi t3,t3,56 */
    /* 800c3598 */ f23 = MADD_AT(f1, f23, f4, 0x800C3598u);   /* madd.s f23,f1,f23,f4 */
    /* 800c359c */ ra = ra - t3;   /* sub ra,ra,t3 */
    /* 800c35a0 */ f21 = gfp_mul(f21, f5, 0x800C35A0u);   /* mul.s f21,f21,f5 */
    /* 800c35a4 regimm16 ra,0x800c2970 ; mul.s f22,f22,f5 */
    br = (int32_t)ra < 0;
    f22 = gfp_mul(f22, f5, 0x800C35A8u);
    ra = 0x800C35AC;
    if (br) room(w);
    /* 800c35ac */ MF(s1 + 8) = f5;   /* swc1 f5,8(s1) */
    /* 800c35b0 */ MF(s1 + 4) = f25;   /* swc1 f25,4(s1) */
    /* 800c35b4 */ MF(s1) = f23;   /* swc1 f23,0(s1) */
    return 0x800C35B8;
}

/* w1_first_triangle (0x800C35B8 .. 0x800C3718)
 * First triangle of a strip: one 88-byte packet, header t5 (bit 24 as flipped so far) and the three vertices (the older two
 * from the ring records 2 and 1 back, then this one), each 7 words (x, y, w, uv, shade); s0 = 1 (the strip packet is open); the
 * ring record of this vertex is recorded and the next item fetched. */
static uint32_t w1_first_triangle(W *w)
{
    /* 800c35b8 */ M32(fifo) = t5;   /* sw t5,0(v0) */
    /* 800c35bc */ ra = ring_pos + 128;   /* addi ra,a3,128 */
    /* 800c35c0 */ ra = ra & 0xc0;   /* andi ra,ra,0xc0 */
    /* 800c35c4 */ ra = ra + ring;   /* add ra,ra,a1 */
    /* 800c35c8 */ s0 = M32(ra + 4);   /* lw s0,4(ra) */
    /* 800c35cc */ s5 = M32(ra + 8);   /* lw s5,8(ra) */
    /* 800c35d0 */ ra = M32(ra + 12);   /* lw ra,12(ra) */
    /* 800c35d4 */ f26 = MF(ctx + 276);   /* lwc1 f26,276(a0) */
    /* 800c35d8 */ f29 = MF(ctx + 280);   /* lwc1 f29,280(a0) */
    /* 800c35dc */ f27 = MF(s5);   /* lwc1 f27,0(s5) */
    /* 800c35e0 */ f28 = MF(s5 + 4);   /* lwc1 f28,4(s5) */
    /* 800c35e4 */ f31 = MF(ctx + 268);   /* lwc1 f31,268(a0) */
    /* 800c35e8 */ f30 = MF(ctx + 272);   /* lwc1 f30,272(a0) */
    /* 800c35ec */ f24 = MF(s0 + 8);   /* lwc1 f24,8(s0) */
    /* 800c35f0 */ f27 = MADD_AT(f31, f26, f27, 0x800C35F0u);   /* madd.s f27,f31,f26,f27 */
    /* 800c35f4 */ f26 = MF(s0);   /* lwc1 f26,0(s0) */
    /* 800c35f8 */ f28 = MADD_AT(f30, f29, f28, 0x800C35F8u);   /* madd.s f28,f30,f29,f28 */
    /* 800c35fc */ f29 = MF(s0 + 4);   /* lwc1 f29,4(s0) */
    /* 800c3600 */ f27 = gfp_mul(f27, f24, 0x800C3600u);   /* mul.s f27,f27,f24 */
    /* 800c3604 */ f30 = MF(ra);   /* lwc1 f30,0(ra) */
    /* 800c3608 */ f28 = gfp_mul(f28, f24, 0x800C3608u);   /* mul.s f28,f28,f24 */
    /* 800c360c */ f31 = MF(ra + 4);   /* lwc1 f31,4(ra) */
    /* 800c3610 */ f30 = gfp_mul(f30, f24, 0x800C3610u);   /* mul.s f30,f30,f24 */
    /* 800c3614 */ ra = M32(a2 + 4);   /* lw ra,4(a2) */
    /* 800c3618 */ f31 = gfp_mul(f31, f24, 0x800C3618u);   /* mul.s f31,f31,f24 */
    /* 800c361c */ s0 = M32(a2 + 8);   /* lw s0,8(a2) */
    /* 800c3620 */ MF(fifo + 4) = f26;   /* swc1 f26,4(v0) */
    /* 800c3624 */ MF(fifo + 8) = f29;   /* swc1 f29,8(v0) */
    /* 800c3628 */ MF(fifo + 12) = f24;   /* swc1 f24,12(v0) */
    /* 800c362c */ MF(fifo + 16) = f27;   /* swc1 f27,16(v0) */
    /* 800c3630 */ MF(fifo + 20) = f28;   /* swc1 f28,20(v0) */
    /* 800c3634 */ MF(fifo + 24) = f30;   /* swc1 f30,24(v0) */
    /* 800c3638 */ MF(fifo + 28) = f31;   /* swc1 f31,28(v0) */
    /* 800c363c */ a2 = M32(a2 + 12);   /* lw a2,12(a2) */
    /* 800c3640 */ f26 = MF(ctx + 276);   /* lwc1 f26,276(a0) */
    /* 800c3644 */ f29 = MF(ctx + 280);   /* lwc1 f29,280(a0) */
    /* 800c3648 */ f27 = MF(s0);   /* lwc1 f27,0(s0) */
    /* 800c364c */ f28 = MF(s0 + 4);   /* lwc1 f28,4(s0) */
    /* 800c3650 */ f31 = MF(ctx + 268);   /* lwc1 f31,268(a0) */
    /* 800c3654 */ f30 = MF(ctx + 272);   /* lwc1 f30,272(a0) */
    /* 800c3658 */ f24 = MF(ra + 8);   /* lwc1 f24,8(ra) */
    /* 800c365c */ f27 = MADD_AT(f31, f26, f27, 0x800C365Cu);   /* madd.s f27,f31,f26,f27 */
    /* 800c3660 */ f26 = MF(ra);   /* lwc1 f26,0(ra) */
    /* 800c3664 */ f28 = MADD_AT(f30, f29, f28, 0x800C3664u);   /* madd.s f28,f30,f29,f28 */
    /* 800c3668 */ f29 = MF(ra + 4);   /* lwc1 f29,4(ra) */
    /* 800c366c */ f27 = gfp_mul(f27, f24, 0x800C366Cu);   /* mul.s f27,f27,f24 */
    /* 800c3670 */ f30 = MF(a2);   /* lwc1 f30,0(a2) */
    /* 800c3674 */ f28 = gfp_mul(f28, f24, 0x800C3674u);   /* mul.s f28,f28,f24 */
    /* 800c3678 */ f31 = MF(a2 + 4);   /* lwc1 f31,4(a2) */
    /* 800c367c */ f30 = gfp_mul(f30, f24, 0x800C367Cu);   /* mul.s f30,f30,f24 */
    /* 800c3680 */ ra = M32(gc + 892);   /* lw ra,892(at) */
    /* 800c3684 */ f31 = gfp_mul(f31, f24, 0x800C3684u);   /* mul.s f31,f31,f24 */
    /* 800c3688 */ t3 = t3 - 88;   /* addi t3,t3,-88 */
    /* 800c368c */ MF(fifo + 32) = f26;   /* swc1 f26,32(v0) */
    /* 800c3690 */ MF(fifo + 36) = f29;   /* swc1 f29,36(v0) */
    /* 800c3694 */ MF(fifo + 40) = f24;   /* swc1 f24,40(v0) */
    /* 800c3698 */ MF(fifo + 44) = f27;   /* swc1 f27,44(v0) */
    /* 800c369c */ MF(fifo + 48) = f28;   /* swc1 f28,48(v0) */
    /* 800c36a0 */ MF(fifo + 52) = f30;   /* swc1 f30,52(v0) */
    /* 800c36a4 */ MF(fifo + 56) = f31;   /* swc1 f31,56(v0) */
    /* 800c36a8 */ MF(fifo + 60) = f23;   /* swc1 f23,60(v0) */
    /* 800c36ac */ MF(fifo + 64) = f25;   /* swc1 f25,64(v0) */
    /* 800c36b0 */ MF(fifo + 68) = f5;   /* swc1 f5,68(v0) */
    /* 800c36b4 */ MF(fifo + 72) = f21;   /* swc1 f21,72(v0) */
    /* 800c36b8 */ MF(fifo + 76) = f22;   /* swc1 f22,76(v0) */
    /* 800c36bc */ MF(fifo + 80) = f19;   /* swc1 f19,80(v0) */
    /* 800c36c0 */ MF(fifo + 84) = f20;   /* swc1 f20,84(v0) */
    /* 800c36c4 */ fifo = fifo + 88;   /* addi v0,v0,88 */
    /* 800c36c8 */ ra = ra - 88;   /* addi ra,ra,-88 */
    /* 800c36cc */ s0 = 0x1;   /* ori s0,zero,0x1 */
    /* 800c36d0 */ M32(gc + 892) = ra;   /* sw ra,892(at) */
    /* 800c36d4 */ M32(gc + 884) = fifo;   /* sw v0,884(at) */
    /* 800c36d8 */ ring_pos = ring_pos & 0xc0;   /* andi a3,a3,0xc0 */
    /* 800c36dc */ a2 = ring_pos + ring;   /* add a2,a3,a1 */
    /* 800c36e0 */ s7 = 0x100 << 16;   /* lui s7,0x100 */
    /* 800c36e4 */ ra = ~s7;   /* nor ra,s7,zero */
    /* 800c36e8 */ t4 = t4 & ra;   /* and t4,t4,ra */
    /* 800c36ec */ s7 = s7 & t5;   /* and s7,s7,t5 */
    /* 800c36f0 */ t4 = t4 | s7;   /* or t4,t4,s7 */
    /* 800c36f4 */ M32(a2 + 4) = s1;   /* sw s1,4(a2) */
    /* 800c36f8 */ M32(a2 + 8) = s4;   /* sw s4,8(a2) */
    /* 800c36fc */ M32(a2 + 12) = s2;   /* sw s2,12(a2) */
    /* 800c3700 */ M32(a2) = 0;   /* sw zero,0(a2) */
    /* 800c3704 */ s6 = t7;   /* ori s6,t7,0x0 */
    /* 800c3708 */ t7 = s3;   /* ori t7,s3,0x0 */
    /* 800c370c */ s7 = 0x100 << 16;   /* lui s7,0x100 */
    /* 800c3710 j 0x800c2acc ; xor t5,t5,s7 */
    t5 = t5 ^ s7;
    return 0x800C2ACC;
}

/* w2_item_loop (0x800C37CC .. 0x800C37F4)
 * Fetch the next item (as w1_item_loop; the routine table is at ctx+0x204, the class table at ctx+0x224). */
static uint32_t w2_item_loop(W *w)
{
    int br;
    /* 800c37cc */ ra = M8(cur);   /* lbu ra,0(v1) */
    /* 800c37d0 */ s1 = M8(cur + 3);   /* lbu s1,3(v1) */
    /* 800c37d4 */ s5 = ra & 0xe0;   /* andi s5,ra,0xe0 */
    /* 800c37d8 bne s5,zero,0x800c3c34 ; lbu s2,2(v1) */
    br = s5 != 0;
    s2 = M8(cur + 2);
    if (br) return 0x800C3C34;
    /* 800c37e0 */ ra = ra + ctx;   /* add ra,ra,a0 */
    /* 800c37e4 */ ra = M32(ra + 516);   /* lw ra,516(ra) */
    /* 800c37e8 */ s4 = M8(cur + 1);   /* lbu s4,1(v1) */
    /* 800c37ec jr ra ; sll s1,s1,5 */
    { uint32_t jt = ra;
      s1 = s1 << 5;
      return jt; }
}

/* w2_vertex_fmt0 (0x800C37F4 .. 0x800C38B4)
 * Vertex item, format 0 (24 bytes): new position, shade and uv.  The position is transformed (f24 = x', f23 = y', f26 = w'), w' == 0
 * uses the largest W, the shade / uv pairs are converted and stored, uv gets the texture animation terms, then the vertex goes to
 * w2_emit_vertex (this walker does not clip and keeps no outcodes). */
static uint32_t w2_vertex_fmt0(W *w)
{
    /* 800c37f4 */ f20 = MF(cur + 4);   /* lwc1 f20,4(v1) */
    /* 800c37f8 */ f25 = gfp_sub(f17, f17, 0x800C37F8u);   /* sub.s f25,f17,f17 */
    /* 800c37fc */ f19 = MF(cur + 8);   /* lwc1 f19,8(v1) */
    /* 800c3800 */ f26 = MADD_AT(f18, f9, f20, 0x800C3800u);   /* madd.s f26,f18,f9,f20 */
    /* 800c3804 */ f5 = MF(cur + 12);   /* lwc1 f5,12(v1) */
    /* 800c3808 */ f23 = MADD_AT(f17, f8, f20, 0x800C3808u);   /* madd.s f23,f17,f8,f20 */
    /* 800c380c */ s1 = s1 + pos_cache;   /* add s1,s1,t2 */
    /* 800c3810 */ f24 = MADD_AT(f16, f7, f20, 0x800C3810u);   /* madd.s f24,f16,f7,f20 */
    /* 800c3814 */ s2 = s2 << 3;   /* sll s2,s2,3 */
    /* 800c3818 */ s2 = s2 + shade_cache;   /* add s2,s2,t0 */
    /* 800c381c */ f26 = MADD_AT(f26, f12, f19, 0x800C381Cu);   /* madd.s f26,f26,f12,f19 */
    /* 800c3820 */ s4 = s4 << 3;   /* sll s4,s4,3 */
    /* 800c3824 */ f23 = MADD_AT(f23, f11, f19, 0x800C3824u);   /* madd.s f23,f23,f11,f19 */
    /* 800c3828 */ s4 = s4 + uv_cache;   /* add s4,s4,t1 */
    /* 800c382c */ f24 = MADD_AT(f24, f10, f19, 0x800C382Cu);   /* madd.s f24,f24,f10,f19 */
    /* 800c3830 */ s3 = (uint32_t)(int32_t)(int16_t)M16(cur + 16);   /* lh s3,16(v1) */
    /* 800c3834 */ ra = (uint32_t)(int32_t)(int16_t)M16(cur + 18);   /* lh ra,18(v1) */
    /* 800c3838 */ f26 = MADD_AT(f26, f15, f5, 0x800C3838u);   /* madd.s f26,f26,f15,f5 */
    /* 800c383c */ f19 = bits_float(s3);   /* mtc1 s3,f19 */
    /* 800c3840 */ f23 = MADD_AT(f23, f14, f5, 0x800C3840u);   /* madd.s f23,f23,f14,f5 */
    /* 800c3844 */ f20 = bits_float(ra);   /* mtc1 ra,f20 */
    /* 800c3848 */ f24 = MADD_AT(f24, f13, f5, 0x800C3848u);   /* madd.s f24,f24,f13,f5 */
    /* 800c384c */ ra = (uint32_t)(int32_t)(int16_t)M16(cur + 20);   /* lh ra,20(v1) */
    /* 800c3850 */ s3 = (uint32_t)(int32_t)(int16_t)M16(cur + 22);   /* lh s3,22(v1) */
    /* 800c3854 */ cc0 = gfp_cmp(f26 == f25, 1, f26, f25, 0u, 0x800C3854u);   /* c.ueq.s f26,f25 */
    /* 800c3858 bc1t 0x800c38ac ; nop */
    if (cc0) goto L_800c38ac;
    /* 800c3860 */ f5 = gfp_recip(f26, 0x800C3860u);   /* cop1 4600d155 (recip.s) */
L_800c3864:;
    /* 800c3864 */ f21 = bits_float(ra);   /* mtc1 ra,f21 */
    /* 800c3868 */ f19 = gfp_cvt_s_w((int32_t)float_bits(f19), 0x800C3868u);   /* cvt.s.w f19,f19 */
    /* 800c386c */ f22 = bits_float(s3);   /* mtc1 s3,f22 */
    /* 800c3870 */ f20 = gfp_cvt_s_w((int32_t)float_bits(f20), 0x800C3870u);   /* cvt.s.w f20,f20 */
    /* 800c3874 */ f28 = MF(ctx + 276);   /* lwc1 f28,276(a0) */
    /* 800c3878 */ f21 = gfp_cvt_s_w((int32_t)float_bits(f21), 0x800C3878u);   /* cvt.s.w f21,f21 */
    /* 800c387c */ f27 = MF(ctx + 280);   /* lwc1 f27,280(a0) */
    /* 800c3880 */ f22 = gfp_cvt_s_w((int32_t)float_bits(f22), 0x800C3880u);   /* cvt.s.w f22,f22 */
    /* 800c3884 */ f30 = MF(ctx + 268);   /* lwc1 f30,268(a0) */
    /* 800c3888 */ f29 = MF(ctx + 272);   /* lwc1 f29,272(a0) */
    /* 800c388c */ MF(s4) = f21;   /* swc1 f21,0(s4) */
    /* 800c3890 */ MF(s4 + 4) = f22;   /* swc1 f22,4(s4) */
    /* 800c3894 */ MF(s2) = f19;   /* swc1 f19,0(s2) */
    /* 800c3898 */ f21 = MADD_AT(f30, f28, f21, 0x800C3898u);   /* madd.s f21,f30,f28,f21 */
    /* 800c389c */ MF(s2 + 4) = f20;   /* swc1 f20,4(s2) */
    /* 800c38a0 */ f22 = MADD_AT(f29, f27, f22, 0x800C38A0u);   /* madd.s f22,f29,f27,f22 */
    /* 800c38a4 j 0x800c3ed8 ; addi v1,v1,24 */
    cur = cur + 24;
    return 0x800C3ED8;
L_800c38ac:;
    /* 800c38ac j 0x800c3864 ; lwc1 f5,320(a0) */
    f5 = MF(ctx + 320);
    goto L_800c3864;
}

/* w2_vertex_fmt1 (0x800C38B4 .. 0x800C395C)
 * Vertex item, format 1 (20 bytes): new position and shade, uv from the cache. */
static uint32_t w2_vertex_fmt1(W *w)
{
    /* 800c38b4 */ f20 = MF(cur + 4);   /* lwc1 f20,4(v1) */
    /* 800c38b8 */ f25 = gfp_sub(f17, f17, 0x800C38B8u);   /* sub.s f25,f17,f17 */
    /* 800c38bc */ f19 = MF(cur + 8);   /* lwc1 f19,8(v1) */
    /* 800c38c0 */ f26 = MADD_AT(f18, f9, f20, 0x800C38C0u);   /* madd.s f26,f18,f9,f20 */
    /* 800c38c4 */ f5 = MF(cur + 12);   /* lwc1 f5,12(v1) */
    /* 800c38c8 */ f23 = MADD_AT(f17, f8, f20, 0x800C38C8u);   /* madd.s f23,f17,f8,f20 */
    /* 800c38cc */ s1 = s1 + pos_cache;   /* add s1,s1,t2 */
    /* 800c38d0 */ f24 = MADD_AT(f16, f7, f20, 0x800C38D0u);   /* madd.s f24,f16,f7,f20 */
    /* 800c38d4 */ s2 = s2 << 3;   /* sll s2,s2,3 */
    /* 800c38d8 */ s2 = s2 + shade_cache;   /* add s2,s2,t0 */
    /* 800c38dc */ f26 = MADD_AT(f26, f12, f19, 0x800C38DCu);   /* madd.s f26,f26,f12,f19 */
    /* 800c38e0 */ s4 = s4 << 3;   /* sll s4,s4,3 */
    /* 800c38e4 */ f23 = MADD_AT(f23, f11, f19, 0x800C38E4u);   /* madd.s f23,f23,f11,f19 */
    /* 800c38e8 */ s4 = s4 + uv_cache;   /* add s4,s4,t1 */
    /* 800c38ec */ f24 = MADD_AT(f24, f10, f19, 0x800C38ECu);   /* madd.s f24,f24,f10,f19 */
    /* 800c38f0 */ s3 = (uint32_t)(int32_t)(int16_t)M16(cur + 16);   /* lh s3,16(v1) */
    /* 800c38f4 */ ra = (uint32_t)(int32_t)(int16_t)M16(cur + 18);   /* lh ra,18(v1) */
    /* 800c38f8 */ f26 = MADD_AT(f26, f15, f5, 0x800C38F8u);   /* madd.s f26,f26,f15,f5 */
    /* 800c38fc */ f19 = bits_float(s3);   /* mtc1 s3,f19 */
    /* 800c3900 */ f23 = MADD_AT(f23, f14, f5, 0x800C3900u);   /* madd.s f23,f23,f14,f5 */
    /* 800c3904 */ f20 = bits_float(ra);   /* mtc1 ra,f20 */
    /* 800c3908 */ f24 = MADD_AT(f24, f13, f5, 0x800C3908u);   /* madd.s f24,f24,f13,f5 */
    /* 800c390c */ f21 = MF(s4);   /* lwc1 f21,0(s4) */
    /* 800c3910 */ f22 = MF(s4 + 4);   /* lwc1 f22,4(s4) */
    /* 800c3914 */ cc0 = gfp_cmp(f26 == f25, 1, f26, f25, 0u, 0x800C3914u);   /* c.ueq.s f26,f25 */
    /* 800c3918 bc1t 0x800c3954 ; nop */
    if (cc0) goto L_800c3954;
    /* 800c3920 */ f5 = gfp_recip(f26, 0x800C3920u);   /* cop1 4600d155 (recip.s) */
L_800c3924:;
    /* 800c3924 */ f19 = gfp_cvt_s_w((int32_t)float_bits(f19), 0x800C3924u);   /* cvt.s.w f19,f19 */
    /* 800c3928 */ f28 = MF(ctx + 276);   /* lwc1 f28,276(a0) */
    /* 800c392c */ f20 = gfp_cvt_s_w((int32_t)float_bits(f20), 0x800C392Cu);   /* cvt.s.w f20,f20 */
    /* 800c3930 */ f27 = MF(ctx + 280);   /* lwc1 f27,280(a0) */
    /* 800c3934 */ f30 = MF(ctx + 268);   /* lwc1 f30,268(a0) */
    /* 800c3938 */ f29 = MF(ctx + 272);   /* lwc1 f29,272(a0) */
    /* 800c393c */ MF(s2) = f19;   /* swc1 f19,0(s2) */
    /* 800c3940 */ f21 = MADD_AT(f30, f28, f21, 0x800C3940u);   /* madd.s f21,f30,f28,f21 */
    /* 800c3944 */ MF(s2 + 4) = f20;   /* swc1 f20,4(s2) */
    /* 800c3948 */ f22 = MADD_AT(f29, f27, f22, 0x800C3948u);   /* madd.s f22,f29,f27,f22 */
    /* 800c394c j 0x800c3ed8 ; addi v1,v1,20 */
    cur = cur + 20;
    return 0x800C3ED8;
L_800c3954:;
    /* 800c3954 j 0x800c3924 ; lwc1 f5,320(a0) */
    f5 = MF(ctx + 320);
    goto L_800c3924;
}

/* w2_vertex_fmt2 (0x800C395C .. 0x800C3A04)
 * Vertex item, format 2 (20 bytes): new position and uv, shade from the cache. */
static uint32_t w2_vertex_fmt2(W *w)
{
    /* 800c395c */ f20 = MF(cur + 4);   /* lwc1 f20,4(v1) */
    /* 800c3960 */ f25 = gfp_sub(f17, f17, 0x800C3960u);   /* sub.s f25,f17,f17 */
    /* 800c3964 */ f19 = MF(cur + 8);   /* lwc1 f19,8(v1) */
    /* 800c3968 */ f26 = MADD_AT(f18, f9, f20, 0x800C3968u);   /* madd.s f26,f18,f9,f20 */
    /* 800c396c */ f5 = MF(cur + 12);   /* lwc1 f5,12(v1) */
    /* 800c3970 */ f23 = MADD_AT(f17, f8, f20, 0x800C3970u);   /* madd.s f23,f17,f8,f20 */
    /* 800c3974 */ s1 = s1 + pos_cache;   /* add s1,s1,t2 */
    /* 800c3978 */ f24 = MADD_AT(f16, f7, f20, 0x800C3978u);   /* madd.s f24,f16,f7,f20 */
    /* 800c397c */ s2 = s2 << 3;   /* sll s2,s2,3 */
    /* 800c3980 */ s2 = s2 + shade_cache;   /* add s2,s2,t0 */
    /* 800c3984 */ f26 = MADD_AT(f26, f12, f19, 0x800C3984u);   /* madd.s f26,f26,f12,f19 */
    /* 800c3988 */ s4 = s4 << 3;   /* sll s4,s4,3 */
    /* 800c398c */ f23 = MADD_AT(f23, f11, f19, 0x800C398Cu);   /* madd.s f23,f23,f11,f19 */
    /* 800c3990 */ s4 = s4 + uv_cache;   /* add s4,s4,t1 */
    /* 800c3994 */ f24 = MADD_AT(f24, f10, f19, 0x800C3994u);   /* madd.s f24,f24,f10,f19 */
    /* 800c3998 */ f19 = MF(s2);   /* lwc1 f19,0(s2) */
    /* 800c399c */ f20 = MF(s2 + 4);   /* lwc1 f20,4(s2) */
    /* 800c39a0 */ f26 = MADD_AT(f26, f15, f5, 0x800C39A0u);   /* madd.s f26,f26,f15,f5 */
    /* 800c39a4 */ ra = (uint32_t)(int32_t)(int16_t)M16(cur + 16);   /* lh ra,16(v1) */
    /* 800c39a8 */ f23 = MADD_AT(f23, f14, f5, 0x800C39A8u);   /* madd.s f23,f23,f14,f5 */
    /* 800c39ac */ s3 = (uint32_t)(int32_t)(int16_t)M16(cur + 18);   /* lh s3,18(v1) */
    /* 800c39b0 */ f24 = MADD_AT(f24, f13, f5, 0x800C39B0u);   /* madd.s f24,f24,f13,f5 */
    /* 800c39b4 */ f21 = bits_float(ra);   /* mtc1 ra,f21 */
    /* 800c39b8 */ f22 = bits_float(s3);   /* mtc1 s3,f22 */
    /* 800c39bc */ cc0 = gfp_cmp(f26 == f25, 1, f26, f25, 0u, 0x800C39BCu);   /* c.ueq.s f26,f25 */
    /* 800c39c0 bc1t 0x800c39fc ; nop */
    if (cc0) goto L_800c39fc;
    /* 800c39c8 */ f5 = gfp_recip(f26, 0x800C39C8u);   /* cop1 4600d155 (recip.s) */
L_800c39cc:;
    /* 800c39cc */ f21 = gfp_cvt_s_w((int32_t)float_bits(f21), 0x800C39CCu);   /* cvt.s.w f21,f21 */
    /* 800c39d0 */ MF(s4) = f21;   /* swc1 f21,0(s4) */
    /* 800c39d4 */ f22 = gfp_cvt_s_w((int32_t)float_bits(f22), 0x800C39D4u);   /* cvt.s.w f22,f22 */
    /* 800c39d8 */ MF(s4 + 4) = f22;   /* swc1 f22,4(s4) */
    /* 800c39dc */ f28 = MF(ctx + 276);   /* lwc1 f28,276(a0) */
    /* 800c39e0 */ f27 = MF(ctx + 280);   /* lwc1 f27,280(a0) */
    /* 800c39e4 */ f30 = MF(ctx + 268);   /* lwc1 f30,268(a0) */
    /* 800c39e8 */ f29 = MF(ctx + 272);   /* lwc1 f29,272(a0) */
    /* 800c39ec */ f21 = MADD_AT(f30, f28, f21, 0x800C39ECu);   /* madd.s f21,f30,f28,f21 */
    /* 800c39f0 */ f22 = MADD_AT(f29, f27, f22, 0x800C39F0u);   /* madd.s f22,f29,f27,f22 */
    /* 800c39f4 j 0x800c3ed8 ; addi v1,v1,20 */
    cur = cur + 20;
    return 0x800C3ED8;
L_800c39fc:;
    /* 800c39fc j 0x800c39cc ; lwc1 f5,320(a0) */
    f5 = MF(ctx + 320);
    goto L_800c39cc;
}

/* w2_vertex_fmt3 (0x800C3A04 .. 0x800C3A94)
 * Vertex item, format 3 (16 bytes): new position, shade and uv from the cache. */
static uint32_t w2_vertex_fmt3(W *w)
{
    /* 800c3a04 */ f20 = MF(cur + 4);   /* lwc1 f20,4(v1) */
    /* 800c3a08 */ f25 = gfp_sub(f17, f17, 0x800C3A08u);   /* sub.s f25,f17,f17 */
    /* 800c3a0c */ f19 = MF(cur + 8);   /* lwc1 f19,8(v1) */
    /* 800c3a10 */ f26 = MADD_AT(f18, f9, f20, 0x800C3A10u);   /* madd.s f26,f18,f9,f20 */
    /* 800c3a14 */ f5 = MF(cur + 12);   /* lwc1 f5,12(v1) */
    /* 800c3a18 */ f23 = MADD_AT(f17, f8, f20, 0x800C3A18u);   /* madd.s f23,f17,f8,f20 */
    /* 800c3a1c */ s1 = s1 + pos_cache;   /* add s1,s1,t2 */
    /* 800c3a20 */ f24 = MADD_AT(f16, f7, f20, 0x800C3A20u);   /* madd.s f24,f16,f7,f20 */
    /* 800c3a24 */ s2 = s2 << 3;   /* sll s2,s2,3 */
    /* 800c3a28 */ s2 = s2 + shade_cache;   /* add s2,s2,t0 */
    /* 800c3a2c */ f26 = MADD_AT(f26, f12, f19, 0x800C3A2Cu);   /* madd.s f26,f26,f12,f19 */
    /* 800c3a30 */ s4 = s4 << 3;   /* sll s4,s4,3 */
    /* 800c3a34 */ f23 = MADD_AT(f23, f11, f19, 0x800C3A34u);   /* madd.s f23,f23,f11,f19 */
    /* 800c3a38 */ s4 = s4 + uv_cache;   /* add s4,s4,t1 */
    /* 800c3a3c */ f24 = MADD_AT(f24, f10, f19, 0x800C3A3Cu);   /* madd.s f24,f24,f10,f19 */
    /* 800c3a40 */ f19 = MF(s2);   /* lwc1 f19,0(s2) */
    /* 800c3a44 */ f30 = MF(ctx + 268);   /* lwc1 f30,268(a0) */
    /* 800c3a48 */ f26 = MADD_AT(f26, f15, f5, 0x800C3A48u);   /* madd.s f26,f26,f15,f5 */
    /* 800c3a4c */ f21 = MF(s4);   /* lwc1 f21,0(s4) */
    /* 800c3a50 */ f23 = MADD_AT(f23, f14, f5, 0x800C3A50u);   /* madd.s f23,f23,f14,f5 */
    /* 800c3a54 */ f22 = MF(s4 + 4);   /* lwc1 f22,4(s4) */
    /* 800c3a58 */ f24 = MADD_AT(f24, f13, f5, 0x800C3A58u);   /* madd.s f24,f24,f13,f5 */
    /* 800c3a5c */ f20 = MF(s2 + 4);   /* lwc1 f20,4(s2) */
    /* 800c3a60 */ f28 = MF(ctx + 276);   /* lwc1 f28,276(a0) */
    /* 800c3a64 */ f27 = MF(ctx + 280);   /* lwc1 f27,280(a0) */
    /* 800c3a68 */ f21 = MADD_AT(f30, f28, f21, 0x800C3A68u);   /* madd.s f21,f30,f28,f21 */
    /* 800c3a6c */ f29 = MF(ctx + 272);   /* lwc1 f29,272(a0) */
    /* 800c3a70 */ cc0 = gfp_cmp(f26 == f25, 1, f26, f25, 0u, 0x800C3A70u);   /* c.ueq.s f26,f25 */
    /* 800c3a74 bc1t 0x800c3a8c ; nop */
    if (cc0) goto L_800c3a8c;
    /* 800c3a7c */ f5 = gfp_recip(f26, 0x800C3A7Cu);   /* cop1 4600d155 (recip.s) */
L_800c3a80:;
    /* 800c3a80 */ f22 = MADD_AT(f29, f27, f22, 0x800C3A80u);   /* madd.s f22,f29,f27,f22 */
    /* 800c3a84 j 0x800c3ed8 ; addi v1,v1,16 */
    cur = cur + 16;
    return 0x800C3ED8;
L_800c3a8c:;
    /* 800c3a8c j 0x800c3a80 ; lwc1 f5,320(a0) */
    f5 = MF(ctx + 320);
    goto L_800c3a80;
}

/* w2_vertex_fmt7 (0x800C3A94 .. 0x800C3AE4)
 * Vertex item, format 7 (4 bytes): everything from the cache. */
static uint32_t w2_vertex_fmt7(W *w)
{
    /* 800c3a94 */ s1 = s1 + pos_cache;   /* add s1,s1,t2 */
    /* 800c3a98 */ s4 = s4 << 3;   /* sll s4,s4,3 */
    /* 800c3a9c */ s4 = s4 + uv_cache;   /* add s4,s4,t1 */
    /* 800c3aa0 */ s2 = s2 << 3;   /* sll s2,s2,3 */
    /* 800c3aa4 */ s2 = s2 + shade_cache;   /* add s2,s2,t0 */
    /* 800c3aa8 */ f30 = MF(ctx + 268);   /* lwc1 f30,268(a0) */
    /* 800c3aac */ f29 = MF(ctx + 272);   /* lwc1 f29,272(a0) */
    /* 800c3ab0 */ f28 = MF(ctx + 276);   /* lwc1 f28,276(a0) */
    /* 800c3ab4 */ f27 = MF(ctx + 280);   /* lwc1 f27,280(a0) */
    /* 800c3ab8 */ f21 = MF(s4);   /* lwc1 f21,0(s4) */
    /* 800c3abc */ f22 = MF(s4 + 4);   /* lwc1 f22,4(s4) */
    /* 800c3ac0 */ f23 = MF(s1);   /* lwc1 f23,0(s1) */
    /* 800c3ac4 */ f25 = MF(s1 + 4);   /* lwc1 f25,4(s1) */
    /* 800c3ac8 */ f5 = MF(s1 + 8);   /* lwc1 f5,8(s1) */
    /* 800c3acc */ f19 = MF(s2);   /* lwc1 f19,0(s2) */
    /* 800c3ad0 */ f21 = MADD_AT(f30, f28, f21, 0x800C3AD0u);   /* madd.s f21,f30,f28,f21 */
    /* 800c3ad4 */ f20 = MF(s2 + 4);   /* lwc1 f20,4(s2) */
    /* 800c3ad8 */ f22 = MADD_AT(f29, f27, f22, 0x800C3AD8u);   /* madd.s f22,f29,f27,f22 */
    /* 800c3adc j 0x800c3ef0 ; addi v1,v1,4 */
    cur = cur + 4;
    return 0x800C3EF0;
}

/* w2_vertex_fmt6 (0x800C3AE4 .. 0x800C3B4C)
 * Vertex item, format 6 (8 bytes): new uv, position and shade from the cache. */
static uint32_t w2_vertex_fmt6(W *w)
{
    /* 800c3ae4 */ s1 = s1 + pos_cache;   /* add s1,s1,t2 */
    /* 800c3ae8 */ s4 = s4 << 3;   /* sll s4,s4,3 */
    /* 800c3aec */ s4 = s4 + uv_cache;   /* add s4,s4,t1 */
    /* 800c3af0 */ s2 = s2 << 3;   /* sll s2,s2,3 */
    /* 800c3af4 */ s2 = s2 + shade_cache;   /* add s2,s2,t0 */
    /* 800c3af8 */ ra = (uint32_t)(int32_t)(int16_t)M16(cur + 4);   /* lh ra,4(v1) */
    /* 800c3afc */ s3 = (uint32_t)(int32_t)(int16_t)M16(cur + 6);   /* lh s3,6(v1) */
    /* 800c3b00 */ f21 = bits_float(ra);   /* mtc1 ra,f21 */
    /* 800c3b04 */ f22 = bits_float(s3);   /* mtc1 s3,f22 */
    /* 800c3b08 */ f23 = MF(s1);   /* lwc1 f23,0(s1) */
    /* 800c3b0c */ f25 = MF(s1 + 4);   /* lwc1 f25,4(s1) */
    /* 800c3b10 */ f5 = MF(s1 + 8);   /* lwc1 f5,8(s1) */
    /* 800c3b14 */ f21 = gfp_cvt_s_w((int32_t)float_bits(f21), 0x800C3B14u);   /* cvt.s.w f21,f21 */
    /* 800c3b18 */ f19 = MF(s2);   /* lwc1 f19,0(s2) */
    /* 800c3b1c */ f22 = gfp_cvt_s_w((int32_t)float_bits(f22), 0x800C3B1Cu);   /* cvt.s.w f22,f22 */
    /* 800c3b20 */ f20 = MF(s2 + 4);   /* lwc1 f20,4(s2) */
    /* 800c3b24 */ f28 = MF(ctx + 276);   /* lwc1 f28,276(a0) */
    /* 800c3b28 */ f27 = MF(ctx + 280);   /* lwc1 f27,280(a0) */
    /* 800c3b2c */ f30 = MF(ctx + 268);   /* lwc1 f30,268(a0) */
    /* 800c3b30 */ f29 = MF(ctx + 272);   /* lwc1 f29,272(a0) */
    /* 800c3b34 */ cur = cur + 8;   /* addi v1,v1,8 */
    /* 800c3b38 */ MF(s4) = f21;   /* swc1 f21,0(s4) */
    /* 800c3b3c */ f21 = MADD_AT(f30, f28, f21, 0x800C3B3Cu);   /* madd.s f21,f30,f28,f21 */
    /* 800c3b40 */ MF(s4 + 4) = f22;   /* swc1 f22,4(s4) */
    /* 800c3b44 j 0x800c3ef0 ; madd.s f22,f29,f27,f22 */
    f22 = MADD_AT(f29, f27, f22, 0x800C3B48u);
    return 0x800C3EF0;
}

/* w2_vertex_fmt5 (0x800C3B4C .. 0x800C3BB4)
 * Vertex item, format 5 (8 bytes): new shade, position and uv from the cache. */
static uint32_t w2_vertex_fmt5(W *w)
{
    /* 800c3b4c */ s1 = s1 + pos_cache;   /* add s1,s1,t2 */
    /* 800c3b50 */ s4 = s4 << 3;   /* sll s4,s4,3 */
    /* 800c3b54 */ s4 = s4 + uv_cache;   /* add s4,s4,t1 */
    /* 800c3b58 */ s2 = s2 << 3;   /* sll s2,s2,3 */
    /* 800c3b5c */ s2 = s2 + shade_cache;   /* add s2,s2,t0 */
    /* 800c3b60 */ s3 = (uint32_t)(int32_t)(int16_t)M16(cur + 4);   /* lh s3,4(v1) */
    /* 800c3b64 */ ra = (uint32_t)(int32_t)(int16_t)M16(cur + 6);   /* lh ra,6(v1) */
    /* 800c3b68 */ f19 = bits_float(s3);   /* mtc1 s3,f19 */
    /* 800c3b6c */ f20 = bits_float(ra);   /* mtc1 ra,f20 */
    /* 800c3b70 */ f23 = MF(s1);   /* lwc1 f23,0(s1) */
    /* 800c3b74 */ f25 = MF(s1 + 4);   /* lwc1 f25,4(s1) */
    /* 800c3b78 */ f5 = MF(s1 + 8);   /* lwc1 f5,8(s1) */
    /* 800c3b7c */ f28 = MF(ctx + 276);   /* lwc1 f28,276(a0) */
    /* 800c3b80 */ f27 = MF(ctx + 280);   /* lwc1 f27,280(a0) */
    /* 800c3b84 */ f30 = MF(ctx + 268);   /* lwc1 f30,268(a0) */
    /* 800c3b88 */ f29 = MF(ctx + 272);   /* lwc1 f29,272(a0) */
    /* 800c3b8c */ f19 = gfp_cvt_s_w((int32_t)float_bits(f19), 0x800C3B8Cu);   /* cvt.s.w f19,f19 */
    /* 800c3b90 */ f21 = MF(s4);   /* lwc1 f21,0(s4) */
    /* 800c3b94 */ f20 = gfp_cvt_s_w((int32_t)float_bits(f20), 0x800C3B94u);   /* cvt.s.w f20,f20 */
    /* 800c3b98 */ f22 = MF(s4 + 4);   /* lwc1 f22,4(s4) */
    /* 800c3b9c */ cur = cur + 8;   /* addi v1,v1,8 */
    /* 800c3ba0 */ f21 = MADD_AT(f30, f28, f21, 0x800C3BA0u);   /* madd.s f21,f30,f28,f21 */
    /* 800c3ba4 */ MF(s2) = f19;   /* swc1 f19,0(s2) */
    /* 800c3ba8 */ f22 = MADD_AT(f29, f27, f22, 0x800C3BA8u);   /* madd.s f22,f29,f27,f22 */
    /* 800c3bac j 0x800c3ef0 ; swc1 f20,4(s2) */
    MF(s2 + 4) = f20;
    return 0x800C3EF0;
}

/* w2_vertex_fmt4 (0x800C3BB4 .. 0x800C3C34)
 * Vertex item, format 4 (12 bytes): new shade and uv, position from the cache. */
static uint32_t w2_vertex_fmt4(W *w)
{
    /* 800c3bb4 */ s1 = s1 + pos_cache;   /* add s1,s1,t2 */
    /* 800c3bb8 */ s4 = s4 << 3;   /* sll s4,s4,3 */
    /* 800c3bbc */ s4 = s4 + uv_cache;   /* add s4,s4,t1 */
    /* 800c3bc0 */ s2 = s2 << 3;   /* sll s2,s2,3 */
    /* 800c3bc4 */ s2 = s2 + shade_cache;   /* add s2,s2,t0 */
    /* 800c3bc8 */ s3 = (uint32_t)(int32_t)(int16_t)M16(cur + 4);   /* lh s3,4(v1) */
    /* 800c3bcc */ ra = (uint32_t)(int32_t)(int16_t)M16(cur + 6);   /* lh ra,6(v1) */
    /* 800c3bd0 */ f19 = bits_float(s3);   /* mtc1 s3,f19 */
    /* 800c3bd4 */ f20 = bits_float(ra);   /* mtc1 ra,f20 */
    /* 800c3bd8 */ ra = (uint32_t)(int32_t)(int16_t)M16(cur + 8);   /* lh ra,8(v1) */
    /* 800c3bdc */ s3 = (uint32_t)(int32_t)(int16_t)M16(cur + 10);   /* lh s3,10(v1) */
    /* 800c3be0 */ f21 = bits_float(ra);   /* mtc1 ra,f21 */
    /* 800c3be4 */ f22 = bits_float(s3);   /* mtc1 s3,f22 */
    /* 800c3be8 */ f23 = MF(s1);   /* lwc1 f23,0(s1) */
    /* 800c3bec */ f19 = gfp_cvt_s_w((int32_t)float_bits(f19), 0x800C3BECu);   /* cvt.s.w f19,f19 */
    /* 800c3bf0 */ f25 = MF(s1 + 4);   /* lwc1 f25,4(s1) */
    /* 800c3bf4 */ f20 = gfp_cvt_s_w((int32_t)float_bits(f20), 0x800C3BF4u);   /* cvt.s.w f20,f20 */
    /* 800c3bf8 */ f30 = MF(ctx + 268);   /* lwc1 f30,268(a0) */
    /* 800c3bfc */ f21 = gfp_cvt_s_w((int32_t)float_bits(f21), 0x800C3BFCu);   /* cvt.s.w f21,f21 */
    /* 800c3c00 */ f5 = MF(s1 + 8);   /* lwc1 f5,8(s1) */
    /* 800c3c04 */ f22 = gfp_cvt_s_w((int32_t)float_bits(f22), 0x800C3C04u);   /* cvt.s.w f22,f22 */
    /* 800c3c08 */ f29 = MF(ctx + 272);   /* lwc1 f29,272(a0) */
    /* 800c3c0c */ f28 = MF(ctx + 276);   /* lwc1 f28,276(a0) */
    /* 800c3c10 */ f27 = MF(ctx + 280);   /* lwc1 f27,280(a0) */
    /* 800c3c14 */ cur = cur + 12;   /* addi v1,v1,12 */
    /* 800c3c18 */ MF(s4) = f21;   /* swc1 f21,0(s4) */
    /* 800c3c1c */ MF(s4 + 4) = f22;   /* swc1 f22,4(s4) */
    /* 800c3c20 */ f21 = MADD_AT(f30, f28, f21, 0x800C3C20u);   /* madd.s f21,f30,f28,f21 */
    /* 800c3c24 */ MF(s2) = f19;   /* swc1 f19,0(s2) */
    /* 800c3c28 */ f22 = MADD_AT(f29, f27, f22, 0x800C3C28u);   /* madd.s f22,f29,f27,f22 */
    /* 800c3c2c j 0x800c3ef0 ; swc1 f20,4(s2) */
    MF(s2 + 4) = f20;
    return 0x800C3EF0;
}

/* w2_class_dispatch (0x800C3C34 .. 0x800C3C4C)
 * A non-zero class: *(ctx + 0x224 + class / 8): 0x20 .. 0x80 strip start (0x800C3C4C), 0xA0 texture, 0xC0 skip, 0xE0 the end (0x800C3E74). */
static uint32_t w2_class_dispatch(W *w)
{
    /* 800c3c34 */ s2 = s5 >> 3;   /* srl s2,s5,3 */
    /* 800c3c38 */ s2 = s2 + ctx;   /* add s2,s2,a0 */
    /* 800c3c3c */ s2 = M32(s2 + 548);   /* lw s2,548(s2) */
    /* 800c3c40 */ ra = ra & 0x1c;   /* andi ra,ra,0x1c */
    /* 800c3c44 jr s2 ; add s3,ra,a0 */
    { uint32_t jt = s2;
      s3 = ra + ctx;
      return jt; }
}

/* w2_strip_start (0x800C3C4C .. 0x800C3CB4)
 * Strip start item (20 bytes): +4 the byte count (+16) of the strip, checked against the room (room routine when short);
 * writes the 20-byte packet (ctx+0x18C header, +16, +20, +12, +8) and goes to the vertex routine of the item's own format. */
static uint32_t w2_strip_start(W *w)
{
    int br;
    /* 800c3c4c */ t3 = M32(cur + 4);   /* lw t3,4(v1) */
    /* 800c3c50 */ ra = M32(gc + 892);   /* lw ra,892(at) */
    /* 800c3c54 */ t3 = t3 + 16;   /* addi t3,t3,16 */
    /* 800c3c58 */ ra = ra - t3;   /* sub ra,ra,t3 */
    /* 800c3c5c regimm16 ra,0x800c2970 ; sll s1,s1,5 */
    br = (int32_t)ra < 0;
    s1 = s1 << 5;
    ra = 0x800C3C64;
    if (br) room(w);
    /* 800c3c64 */ t4 = M32(cur + 8);   /* lw t4,8(v1) */
    /* 800c3c68 */ s3 = M32(s3 + 516);   /* lw s3,516(s3) */
    /* 800c3c6c */ s2 = M8(cur + 2);   /* lbu s2,2(v1) */
    /* 800c3c70 */ s4 = M8(cur + 1);   /* lbu s4,1(v1) */
    /* 800c3c74 */ ra = M32(gc + 892);   /* lw ra,892(at) */
    /* 800c3c78 */ s5 = M32(ctx + 396);   /* lw s5,396(a0) */
    /* 800c3c7c */ s7 = M32(cur + 16);   /* lw s7,16(v1) */
    /* 800c3c80 */ t8 = M32(cur + 20);   /* lw t8,20(v1) */
    /* 800c3c84 */ t9 = M32(cur + 12);   /* lw t9,12(v1) */
    /* 800c3c88 */ ra = ra - 20;   /* addi ra,ra,-20 */
    /* 800c3c8c */ M32(gc + 892) = ra;   /* sw ra,892(at) */
    /* 800c3c90 */ M32(fifo) = s5;   /* sw s5,0(v0) */
    /* 800c3c94 */ M32(fifo + 4) = s7;   /* sw s7,4(v0) */
    /* 800c3c98 */ M32(fifo + 8) = t8;   /* sw t8,8(v0) */
    /* 800c3c9c */ M32(fifo + 12) = t9;   /* sw t9,12(v0) */
    /* 800c3ca0 */ M32(fifo + 16) = t4;   /* sw t4,16(v0) */
    /* 800c3ca4 */ fifo = fifo + 20;   /* addi v0,v0,20 */
    /* 800c3ca8 */ M32(gc + 884) = fifo;   /* sw v0,884(at) */
    /* 800c3cac jr s3 ; addi v1,v1,20 */
    { uint32_t jt = s3;
      cur = cur + 20;
      return jt; }
}

/* w2_skip_item (0x800C3CB4 .. 0x800C3CBC)
 * Skip item (12 bytes). */
static uint32_t w2_skip_item(W *w)
{
    /* 800c3cb4 j 0x800c37cc ; addi v1,v1,12 */
    cur = cur + 12;
    return 0x800C37CC;
}

/* w2_texture_item (0x800C3CBC .. 0x800C3E74)
 * Texture item: as w1_texture_item (same packets; this copy keeps its temporaries in a1..a3 and f3..f6). */
static uint32_t w2_texture_item(W *w)
{
    int br;
    /* 800c3cbc */ t3 = M32(cur);   /* lw t3,0(v1) */
    /* 800c3cc0 */ s2 = M32(ctx + 156);   /* lw s2,156(a0) */
    /* 800c3cc4 */ ra = M32(gc + 892);   /* lw ra,892(at) */
    /* 800c3cc8 */ t3 = t3 >> 8;   /* srl t3,t3,8 */
    /* 800c3ccc */ s1 = t3 << 4;   /* sll s1,t3,4 */
    /* 800c3cd0 */ t3 = t3 << 6;   /* sll t3,t3,6 */
    /* 800c3cd4 */ s1 = s1 + t3;   /* add s1,s1,t3 */
    /* 800c3cd8 */ s1 = s1 + s2;   /* add s1,s1,s2 */
    /* 800c3cdc */ t3 = M32(ctx + 284);   /* lw t3,284(a0) */
    /* 800c3ce0 */ s4 = M32(ctx + 360);   /* lw s4,360(a0) */
    /* 800c3ce4 */ s2 = M32(s1 + 16);   /* lw s2,16(s1) */
    /* 800c3ce8 beq t3,zero,0x800c3d7c ; lw s3,20(s1) */
    br = t3 == 0;
    s3 = M32(s1 + 20);
    if (br) goto L_800c3d7c;
    /* 800c3cf0 */ s5 = (uint32_t)(int32_t)(int16_t)M16(s1 + 26);   /* lh s5,26(s1) */
    /* 800c3cf4 */ f5 = MF(ctx + 316);   /* lwc1 f5,316(a0) */
    /* 800c3cf8 */ s7 = (uint32_t)(int32_t)(int8_t)M8(s1 + 3);   /* lb s7,3(s1) */
    /* 800c3cfc */ M32(ctx + 272) = 0;   /* sw zero,272(a0) */
    /* 800c3d00 */ s7 = s7 & 0x20;   /* andi s7,s7,0x20 */
    /* 800c3d04 */ MF(ctx + 276) = f5;   /* swc1 f5,276(a0) */
    /* 800c3d08 */ MF(ctx + 280) = f5;   /* swc1 f5,280(a0) */
    /* 800c3d0c beq s7,zero,0x800c3d7c ; sw zero,268(a0) */
    br = s7 == 0;
    M32(ctx + 268) = 0;
    if (br) goto L_800c3d7c;
    /* 800c3d14 */ s5 = s5 << 4;   /* sll s5,s5,4 */
    /* 800c3d18 */ t3 = s5 + t3;   /* add t3,s5,t3 */
    /* 800c3d1c */ f3 = MF(t3 + 4);   /* lwc1 f3,4(t3) */
    /* 800c3d20 */ f4 = MF(t3 + 12);   /* lwc1 f4,12(t3) */
    /* 800c3d24 */ f5 = MF(t3);   /* lwc1 f5,0(t3) */
    /* 800c3d28 */ f6 = MF(t3 + 8);   /* lwc1 f6,8(t3) */
    /* 800c3d2c */ a2 = M32(s1 + 20);   /* lw a2,20(s1) */
    /* 800c3d30 */ a1 = 0x100;   /* ori a1,zero,0x100 */
    /* 800c3d34 */ a3 = a2 >> 21;   /* srl a3,a2,21 */
    /* 800c3d38 */ a3 = a3 & 0x3;   /* andi a3,a3,0x3 */
    /* 800c3d3c */ a1 = a1 >> (a3 & 31);   /* srlv a1,a1,a3 */
    /* 800c3d40 */ a2 = a2 << 11;   /* sll a2,a2,11 */
    /* 800c3d44 bltz a2,0x800c3d54 ; ori a2,zero,0x100 */
    br = (int32_t)a2 < 0;
    a2 = 0x100;
    if (br) goto L_800c3d54;
    /* 800c3d4c */ a2 = a1;   /* ori a2,a1,0x0 */
    /* 800c3d50 */ a1 = 0x100;   /* ori a1,zero,0x100 */
L_800c3d54:;
    /* 800c3d54 */ f19 = bits_float(a2);   /* mtc1 a2,f19 */
    /* 800c3d58 */ f20 = bits_float(a1);   /* mtc1 a1,f20 */
    /* 800c3d5c */ f19 = gfp_cvt_s_w((int32_t)float_bits(f19), 0x800C3D5Cu);   /* cvt.s.w f19,f19 */
    /* 800c3d60 */ f20 = gfp_cvt_s_w((int32_t)float_bits(f20), 0x800C3D60u);   /* cvt.s.w f20,f20 */
    /* 800c3d64 */ f3 = gfp_mul(f3, f19, 0x800C3D64u);   /* mul.s f3,f3,f19 */
    /* 800c3d68 */ f4 = gfp_mul(f4, f20, 0x800C3D68u);   /* mul.s f4,f4,f20 */
    /* 800c3d6c */ MF(ctx + 268) = f3;   /* swc1 f3,268(a0) */
    /* 800c3d70 */ MF(ctx + 272) = f4;   /* swc1 f4,272(a0) */
    /* 800c3d74 */ MF(ctx + 276) = f5;   /* swc1 f5,276(a0) */
    /* 800c3d78 */ MF(ctx + 280) = f6;   /* swc1 f6,280(a0) */
L_800c3d7c:;
    /* 800c3d7c */ t3 = 0x3f;   /* ori t3,zero,0x3f */
    /* 800c3d80 */ t3 = t3 << 12;   /* sll t3,t3,12 */
    /* 800c3d84 */ t3 = ~(t3 | t3);   /* nor t3,t3,t3 */
    /* 800c3d88 */ s3 = s3 & t3;   /* and s3,s3,t3 */
    /* 800c3d8c */ t3 = M32(ctx + 324);   /* lw t3,324(a0) */
    /* 800c3d90 */ s3 = s3 | t3;   /* or s3,s3,t3 */
    /* 800c3d94 */ t3 = 68;   /* addi t3,zero,68 */
    /* 800c3d98 */ ra = ra - t3;   /* sub ra,ra,t3 */
    /* 800c3d9c regimm16 ra,0x800c2970 ; or s2,s2,s4 */
    br = (int32_t)ra < 0;
    s2 = s2 | s4;
    ra = 0x800C3DA4;
    if (br) room(w);
    /* 800c3da4 */ cur = cur + 4;   /* addi v1,v1,4 */
    /* 800c3da8 */ s4 = M32(s1 + 12);   /* lw s4,12(s1) */
    /* 800c3dac */ ra = s2 & 0x700;   /* andi ra,s2,0x700 */
    /* 800c3db0 */ ra = ra ^ 0x100;   /* xori ra,ra,0x100 */
    /* 800c3db4 bne ra,zero,0x800c3e4c ; lw ra,892(at) */
    br = ra != 0;
    ra = M32(gc + 892);
    if (br) goto L_800c3e4c;
    /* 800c3dbc */ s5 = M32(ctx + 392);   /* lw s5,392(a0) */
    /* 800c3dc0 */ ra = ra - 68;   /* addi ra,ra,-68 */
    /* 800c3dc4 */ M32(fifo) = s5;   /* sw s5,0(v0) */
    /* 800c3dc8 */ M32(fifo + 4) = s2;   /* sw s2,4(v0) */
    /* 800c3dcc */ M32(fifo + 8) = s3;   /* sw s3,8(v0) */
    /* 800c3dd0 */ M32(fifo + 12) = s4;   /* sw s4,12(v0) */
    /* 800c3dd4 */ s2 = M32(ctx + 400);   /* lw s2,400(a0) */
    /* 800c3dd8 */ f5 = MF(s1 + 32);   /* lwc1 f5,32(s1) */
    /* 800c3ddc */ f19 = MF(s1 + 36);   /* lwc1 f19,36(s1) */
    /* 800c3de0 */ f20 = MF(s1 + 40);   /* lwc1 f20,40(s1) */
    /* 800c3de4 */ f21 = MF(s1 + 44);   /* lwc1 f21,44(s1) */
    /* 800c3de8 */ M32(fifo + 16) = s2;   /* sw s2,16(v0) */
    /* 800c3dec */ MF(fifo + 20) = f5;   /* swc1 f5,20(v0) */
    /* 800c3df0 */ MF(fifo + 24) = f19;   /* swc1 f19,24(v0) */
    /* 800c3df4 */ MF(fifo + 28) = f20;   /* swc1 f20,28(v0) */
    /* 800c3df8 */ MF(fifo + 32) = f21;   /* swc1 f21,32(v0) */
    /* 800c3dfc */ f5 = MF(s1 + 48);   /* lwc1 f5,48(s1) */
    /* 800c3e00 */ f19 = MF(s1 + 52);   /* lwc1 f19,52(s1) */
    /* 800c3e04 */ f20 = MF(s1 + 56);   /* lwc1 f20,56(s1) */
    /* 800c3e08 */ f21 = MF(s1 + 60);   /* lwc1 f21,60(s1) */
    /* 800c3e0c */ f22 = MF(s1 + 64);   /* lwc1 f22,64(s1) */
    /* 800c3e10 */ f23 = MF(s1 + 68);   /* lwc1 f23,68(s1) */
    /* 800c3e14 */ f24 = MF(s1 + 72);   /* lwc1 f24,72(s1) */
    /* 800c3e18 */ f25 = MF(s1 + 76);   /* lwc1 f25,76(s1) */
    /* 800c3e1c */ MF(fifo + 36) = f5;   /* swc1 f5,36(v0) */
    /* 800c3e20 */ MF(fifo + 40) = f19;   /* swc1 f19,40(v0) */
    /* 800c3e24 */ MF(fifo + 44) = f20;   /* swc1 f20,44(v0) */
    /* 800c3e28 */ MF(fifo + 48) = f21;   /* swc1 f21,48(v0) */
    /* 800c3e2c */ MF(fifo + 52) = f22;   /* swc1 f22,52(v0) */
    /* 800c3e30 */ MF(fifo + 56) = f23;   /* swc1 f23,56(v0) */
    /* 800c3e34 */ MF(fifo + 60) = f24;   /* swc1 f24,60(v0) */
    /* 800c3e38 */ MF(fifo + 64) = f25;   /* swc1 f25,64(v0) */
    /* 800c3e3c */ fifo = fifo + 68;   /* addi v0,v0,68 */
    /* 800c3e40 */ M32(gc + 892) = ra;   /* sw ra,892(at) */
    /* 800c3e44 j 0x800c37cc ; sw v0,884(at) */
    M32(gc + 884) = fifo;
    return 0x800C37CC;
L_800c3e4c:;
    /* 800c3e4c */ s5 = M32(ctx + 392);   /* lw s5,392(a0) */
    /* 800c3e50 */ ra = ra - 16;   /* addi ra,ra,-16 */
    /* 800c3e54 */ M32(fifo) = s5;   /* sw s5,0(v0) */
    /* 800c3e58 */ M32(fifo + 4) = s2;   /* sw s2,4(v0) */
    /* 800c3e5c */ M32(fifo + 8) = s3;   /* sw s3,8(v0) */
    /* 800c3e60 */ M32(fifo + 12) = s4;   /* sw s4,12(v0) */
    /* 800c3e64 */ fifo = fifo + 16;   /* addi v0,v0,16 */
    /* 800c3e68 */ M32(gc + 892) = ra;   /* sw ra,892(at) */
    /* 800c3e6c j 0x800c37cc ; sw v0,884(at) */
    M32(gc + 884) = fifo;
    return 0x800C37CC;
}

/* w2_emit_vertex (0x800C3ED8 .. 0x800C3F34)
 * Project the vertex (f23 = x'/w' * halfw + xcenter, f25 = y'/w' * halfh + ycenter, f5 = (1/w') * wscale, stored in the position slot),
 * scale the uv by w' and write the 28-byte vertex (x, y, w, uv, shade); the entry 0x800C3EF0 skips the projection (cached position). */
static uint32_t w2_emit_vertex(W *w, uint32_t pc)
{
    switch (pc) {
    case 0x800C3EF0: goto L_800c3ef0;
    default: break;
    }
    /* 800c3ed8 */ f25 = MADD_AT(f0, f23, f5, 0x800C3ED8u);   /* madd.s f25,f0,f23,f5 */
    /* 800c3edc */ f23 = MADD_AT(f1, f24, f5, 0x800C3EDCu);   /* madd.s f23,f1,f24,f5 */
    /* 800c3ee0 */ f5 = gfp_mul(f5, f2, 0x800C3EE0u);   /* mul.s f5,f5,f2 */
    /* 800c3ee4 */ MF(s1 + 8) = f5;   /* swc1 f5,8(s1) */
    /* 800c3ee8 */ MF(s1 + 4) = f25;   /* swc1 f25,4(s1) */
    /* 800c3eec */ MF(s1) = f23;   /* swc1 f23,0(s1) */
L_800c3ef0:;
    /* 800c3ef0 */ f19 = gfp_mul(f19, f5, 0x800C3EF0u);   /* mul.s f19,f19,f5 */
    /* 800c3ef4 */ f20 = gfp_mul(f20, f5, 0x800C3EF4u);   /* mul.s f20,f20,f5 */
    /* 800c3ef8 */ f21 = gfp_mul(f21, f5, 0x800C3EF8u);   /* mul.s f21,f21,f5 */
    /* 800c3efc */ f22 = gfp_mul(f22, f5, 0x800C3EFCu);   /* mul.s f22,f22,f5 */
    /* 800c3f00 */ MF(fifo) = f23;   /* swc1 f23,0(v0) */
    /* 800c3f04 */ MF(fifo + 4) = f25;   /* swc1 f25,4(v0) */
    /* 800c3f08 */ MF(fifo + 8) = f5;   /* swc1 f5,8(v0) */
    /* 800c3f0c */ MF(fifo + 12) = f21;   /* swc1 f21,12(v0) */
    /* 800c3f10 */ MF(fifo + 16) = f22;   /* swc1 f22,16(v0) */
    /* 800c3f14 */ MF(fifo + 20) = f19;   /* swc1 f19,20(v0) */
    /* 800c3f18 */ MF(fifo + 24) = f20;   /* swc1 f20,24(v0) */
    /* 800c3f1c */ ra = M32(gc + 892);   /* lw ra,892(at) */
    /* 800c3f20 */ fifo = fifo + 28;   /* addi v0,v0,28 */
    /* 800c3f24 */ ra = ra - 28;   /* addi ra,ra,-28 */
    /* 800c3f28 */ M32(gc + 884) = fifo;   /* sw v0,884(at) */
    /* 800c3f2c j 0x800c37cc ; sw ra,892(at) */
    M32(gc + 892) = ra;
    return 0x800C37CC;
}

/* clip2_new_vertex_a (0x800C21AC .. 0x800C2970)
 * Clipper (second variant, entry 0x800C2410 and its subroutines): interpolate a new vertex at parameter f23 between the vertices
 * s7 and t8 into the record at t0 (view x', y', w' and the shading terms, f7..f14 = delta * t + start), compute its outcode (+32) and fall
 * into clip2_plane_setup for the next edge.  A w' of 0 uses the largest W. */
static void clip2_new_vertex_a(W *w)
{
    int br;
    /* 800c21ac */ f25 = gfp_sub(f23, f23, 0x800C21ACu);   /* sub.s f25,f23,f23 */
    /* 800c21b0 */ f7 = gfp_mul(f7, f23, 0x800C21B0u);   /* mul.s f7,f7,f23 */
    /* 800c21b4 */ f8 = gfp_mul(f8, f23, 0x800C21B4u);   /* mul.s f8,f8,f23 */
    /* 800c21b8 */ f9 = gfp_mul(f9, f23, 0x800C21B8u);   /* mul.s f9,f9,f23 */
    /* 800c21bc */ f10 = gfp_mul(f10, f23, 0x800C21BCu);   /* mul.s f10,f10,f23 */
    /* 800c21c0 */ f11 = gfp_mul(f11, f23, 0x800C21C0u);   /* mul.s f11,f11,f23 */
    /* 800c21c4 */ f12 = gfp_mul(f12, f23, 0x800C21C4u);   /* mul.s f12,f12,f23 */
    /* 800c21c8 */ f13 = gfp_mul(f13, f23, 0x800C21C8u);   /* mul.s f13,f13,f23 */
    /* 800c21cc */ f14 = gfp_mul(f14, f23, 0x800C21CCu);   /* mul.s f14,f14,f23 */
    /* 800c21d0 */ f7 = gfp_add(f7, f15, 0x800C21D0u);   /* add.s f7,f7,f15 */
    /* 800c21d4 */ f8 = gfp_add(f8, f17, 0x800C21D4u);   /* add.s f8,f8,f17 */
    /* 800c21d8 */ f9 = gfp_add(f9, f19, 0x800C21D8u);   /* add.s f9,f9,f19 */
    /* 800c21dc */ f10 = gfp_add(f10, f22, 0x800C21DCu);   /* add.s f10,f10,f22 */
    /* 800c21e0 */ cc0 = gfp_cmp(f7 == f25, 1, f7, f25, 0u, 0x800C21E0u);   /* c.ueq.s f7,f25 */
    /* 800c21e4 bc1t 0x800c2968 ; add.s f11,f11,f20 */
    br = cc0;
    f11 = gfp_add(f11, f20, 0x800C21E8u);
    if (br) goto L_800c2968;
    /* 800c21ec */ f5 = gfp_recip(f7, 0x800C21ECu);   /* cop1 46003955 (recip.s) */
L_800c21f0:;
    /* 800c21f0 */ f12 = gfp_add(f12, f16, 0x800C21F0u);   /* add.s f12,f12,f16 */
    /* 800c21f4 */ f13 = gfp_add(f13, f18, 0x800C21F4u);   /* add.s f13,f13,f18 */
    /* 800c21f8 */ f14 = gfp_add(f14, f21, 0x800C21F8u);   /* add.s f14,f14,f21 */
    /* 800c21fc */ MF(t0 + 24) = f7;   /* swc1 f7,24(t0) */
    /* 800c2200 */ MF(t0 + 16) = f8;   /* swc1 f8,16(t0) */
    /* 800c2204 */ MF(t0 + 20) = f9;   /* swc1 f9,20(t0) */
    /* 800c2208 */ MF(t0 + 36) = f10;   /* swc1 f10,36(t0) */
    /* 800c220c */ MF(t0 + 40) = f11;   /* swc1 f11,40(t0) */
    /* 800c2210 */ MF(t0 + 44) = f12;   /* swc1 f12,44(t0) */
    /* 800c2214 */ MF(t0 + 48) = f13;   /* swc1 f13,48(t0) */
    /* 800c2218 */ MF(t0 + 52) = f14;   /* swc1 f14,52(t0) */
    /* 800c221c */ f24 = -f7;   /* neg.s f24,f7 */
    /* 800c2220 */ cc6 = gfp_cmp(f9 <= f7, 0, f9, f7, 6u, 0x800C2220u);   /* c.le.s fcc6, f9,f7 */
    /* 800c2224 */ cc4 = gfp_cmp(f8 <= f7, 0, f8, f7, 4u, 0x800C2224u);   /* c.le.s fcc4, f8,f7 */
    /* 800c2228 */ cc7 = gfp_cmp(f9 < f24, 0, f9, f24, 7u, 0x800C2228u);   /* c.lt.s fcc7, f9,f24 */
    /* 800c222c */ cc5 = gfp_cmp(f8 < f24, 0, f8, f24, 5u, 0x800C222Cu);   /* c.lt.s fcc5, f8,f24 */
    /* 800c2230 */ gp = fcr31_bits(w);   /* cfc1 gp,31 */
    /* 800c2234 */ gp = gp >> 27;   /* srl gp,gp,27 */
    /* 800c2238 */ gp = gp ^ 0xa;   /* xori gp,gp,0xa */
    /* 800c223c */ M32(t0 + 32) = gp;   /* sw gp,32(t0) */
    /* falls into the next routine */
    clip2_plane_setup(w);
    return;
L_800c2968:;
    /* 800c2968 j 0x800c21f0 ; lwc1 f5,320(a0) */
    f5 = MF(a0 + 320);
    goto L_800c21f0;
}

/* clip2_plane_setup (0x800C2240 .. 0x800C2368)
 * Clipper: per-plane set-up through the table at ctx+0x1AC (five routines, one per plane): f23 / f24 = numerator and
 * denominator of the intersection parameter of the edge s7 -> t8 with plane s2, then f23 = f23 / f24 and s6 = -1.  A zero denominator
 * keeps f23 = 1.0 (ctx+0x13C). */
static void clip2_plane_setup(W *w)
{
    int br;
    /* 800c2240 */ t9 = s2 << 2;   /* sll t9,s2,2 */
    /* 800c2244 */ t9 = t9 + a0;   /* add t9,t9,a0 */
    /* 800c2248 */ t9 = M32(t9 + 428);   /* lw t9,428(t9) */
    /* 800c224c jr t9 ; lwc1 f15,24(s7) */
    { uint32_t jt = t9;
      f15 = MF(s7 + 24);
      switch (jt) {
      case 0x800C2254: goto L_800c2254;
      case 0x800C2264: goto L_800c2264;
      case 0x800C2280: goto L_800c2280;
      case 0x800C229C: goto L_800c229c;
      case 0x800C22B8: goto L_800c22b8;
      default: return;
      }
    }
L_800c2254:;
    /* 800c2254 */ f24 = MF(t8 + 24);   /* lwc1 f24,24(t8) */
    /* 800c2258 */ f23 = gfp_sub(f6, f15, 0x800C2258u);   /* sub.s f23,f6,f15 */
    /* 800c225c j 0x800c22d0 ; sub.s f24,f24,f15 */
    f24 = gfp_sub(f24, f15, 0x800C2260u);
    goto L_800c22d0;
L_800c2264:;
    /* 800c2264 */ f23 = MF(s7 + 16);   /* lwc1 f23,16(s7) */
    /* 800c2268 */ f24 = MF(t8 + 16);   /* lwc1 f24,16(t8) */
    /* 800c226c */ f7 = MF(t8 + 24);   /* lwc1 f7,24(t8) */
    /* 800c2270 */ f23 = gfp_sub(f23, f15, 0x800C2270u);   /* sub.s f23,f23,f15 */
    /* 800c2274 */ f24 = gfp_sub(f24, f7, 0x800C2274u);   /* sub.s f24,f24,f7 */
    /* 800c2278 j 0x800c22d0 ; sub.s f24,f23,f24 */
    f24 = gfp_sub(f23, f24, 0x800C227Cu);
    goto L_800c22d0;
L_800c2280:;
    /* 800c2280 */ f23 = MF(s7 + 16);   /* lwc1 f23,16(s7) */
    /* 800c2284 */ f24 = MF(t8 + 16);   /* lwc1 f24,16(t8) */
    /* 800c2288 */ f7 = MF(t8 + 24);   /* lwc1 f7,24(t8) */
    /* 800c228c */ f23 = gfp_add(f23, f15, 0x800C228Cu);   /* add.s f23,f23,f15 */
    /* 800c2290 */ f24 = gfp_add(f24, f7, 0x800C2290u);   /* add.s f24,f24,f7 */
    /* 800c2294 j 0x800c22d0 ; sub.s f24,f23,f24 */
    f24 = gfp_sub(f23, f24, 0x800C2298u);
    goto L_800c22d0;
L_800c229c:;
    /* 800c229c */ f23 = MF(s7 + 20);   /* lwc1 f23,20(s7) */
    /* 800c22a0 */ f24 = MF(t8 + 20);   /* lwc1 f24,20(t8) */
    /* 800c22a4 */ f7 = MF(t8 + 24);   /* lwc1 f7,24(t8) */
    /* 800c22a8 */ f23 = gfp_sub(f23, f15, 0x800C22A8u);   /* sub.s f23,f23,f15 */
    /* 800c22ac */ f24 = gfp_sub(f24, f7, 0x800C22ACu);   /* sub.s f24,f24,f7 */
    /* 800c22b0 j 0x800c22d0 ; sub.s f24,f23,f24 */
    f24 = gfp_sub(f23, f24, 0x800C22B4u);
    goto L_800c22d0;
L_800c22b8:;
    /* 800c22b8 */ f23 = MF(s7 + 20);   /* lwc1 f23,20(s7) */
    /* 800c22bc */ f24 = MF(t8 + 20);   /* lwc1 f24,20(t8) */
    /* 800c22c0 */ f7 = MF(t8 + 24);   /* lwc1 f7,24(t8) */
    /* 800c22c4 */ f23 = gfp_add(f23, f15, 0x800C22C4u);   /* add.s f23,f23,f15 */
    /* 800c22c8 */ f24 = gfp_add(f24, f7, 0x800C22C8u);   /* add.s f24,f24,f7 */
    /* 800c22cc */ f24 = gfp_sub(f23, f24, 0x800C22CCu);   /* sub.s f24,f23,f24 */
L_800c22d0:;
    /* 800c22d0 */ f8 = MF(t8 + 16);   /* lwc1 f8,16(t8) */
    /* 800c22d4 */ f25 = gfp_sub(f23, f23, 0x800C22D4u);   /* sub.s f25,f23,f23 */
    /* 800c22d8 */ f17 = MF(s7 + 16);   /* lwc1 f17,16(s7) */
    /* 800c22dc */ f9 = MF(t8 + 20);   /* lwc1 f9,20(t8) */
    /* 800c22e0 */ f8 = gfp_sub(f8, f17, 0x800C22E0u);   /* sub.s f8,f8,f17 */
    /* 800c22e4 */ f19 = MF(s7 + 20);   /* lwc1 f19,20(s7) */
    /* 800c22e8 */ f7 = MF(t8 + 24);   /* lwc1 f7,24(t8) */
    /* 800c22ec */ f9 = gfp_sub(f9, f19, 0x800C22ECu);   /* sub.s f9,f9,f19 */
    /* 800c22f0 */ f15 = MF(s7 + 24);   /* lwc1 f15,24(s7) */
    /* 800c22f4 */ f10 = MF(t8 + 36);   /* lwc1 f10,36(t8) */
    /* 800c22f8 */ f7 = gfp_sub(f7, f15, 0x800C22F8u);   /* sub.s f7,f7,f15 */
    /* 800c22fc */ f22 = MF(s7 + 36);   /* lwc1 f22,36(s7) */
    /* 800c2300 */ f11 = MF(t8 + 40);   /* lwc1 f11,40(t8) */
    /* 800c2304 */ f10 = gfp_sub(f10, f22, 0x800C2304u);   /* sub.s f10,f10,f22 */
    /* 800c2308 */ f20 = MF(s7 + 40);   /* lwc1 f20,40(s7) */
    /* 800c230c */ f12 = MF(t8 + 44);   /* lwc1 f12,44(t8) */
    /* 800c2310 */ f11 = gfp_sub(f11, f20, 0x800C2310u);   /* sub.s f11,f11,f20 */
    /* 800c2314 */ f16 = MF(s7 + 44);   /* lwc1 f16,44(s7) */
    /* 800c2318 */ f13 = MF(t8 + 48);   /* lwc1 f13,48(t8) */
    /* 800c231c */ f12 = gfp_sub(f12, f16, 0x800C231Cu);   /* sub.s f12,f12,f16 */
    /* 800c2320 */ f18 = MF(s7 + 48);   /* lwc1 f18,48(s7) */
    /* 800c2324 */ cc0 = gfp_cmp(f24 == f25, 1, f24, f25, 0u, 0x800C2324u);   /* c.ueq.s f24,f25 */
    /* 800c2328 */ f14 = MF(t8 + 52);   /* lwc1 f14,52(t8) */
    /* 800c232c */ f13 = gfp_sub(f13, f18, 0x800C232Cu);   /* sub.s f13,f13,f18 */
    /* 800c2330 bc1t 0x800c2354 ; lwc1 f21,52(s7) */
    br = cc0;
    f21 = MF(s7 + 52);
    if (br) goto L_800c2354;
    /* 800c2338 */ f23 = gfp_div(f23, f24, 0x800C2338u);   /* div.s f23,f23,f24 */
    /* 800c233c beq s6,zero,0x800c234c ; sub.s f14,f14,f21 */
    br = s6 == 0;
    f14 = gfp_sub(f14, f21, 0x800C2340u);
    if (br) goto L_800c234c;
L_800c2344:;
    /* 800c2344 */ MF(t0 + 28) = f5;   /* swc1 f5,28(t0) */
    /* 800c2348 */ t0 = t0 + 64;   /* addi t0,t0,64 */
L_800c234c:;
    /* 800c234c jr ra ; addi s6,zero,-1 */
    s6 = -1;
    return;
L_800c2354:;
    /* 800c2354 */ f14 = gfp_sub(f14, f21, 0x800C2354u);   /* sub.s f14,f14,f21 */
    /* 800c2358 bne s6,zero,0x800c2344 ; lwc1 f23,316(a0) */
    br = s6 != 0;
    f23 = MF(a0 + 316);
    if (br) goto L_800c2344;
    /* 800c2360 jr ra ; addi s6,zero,-1 */
    s6 = -1;
    return;
}

/* clip2_new_vertex_b (0x800C2368 .. 0x800C2968)
 * Clipper: interpolate a new vertex as clip2_new_vertex_a does but without the plane set-up; s6 = 1 on return. */
static void clip2_new_vertex_b(W *w)
{
    int br;
    /* 800c2368 */ f25 = gfp_sub(f23, f23, 0x800C2368u);   /* sub.s f25,f23,f23 */
    /* 800c236c */ f7 = gfp_mul(f7, f23, 0x800C236Cu);   /* mul.s f7,f7,f23 */
    /* 800c2370 */ f8 = gfp_mul(f8, f23, 0x800C2370u);   /* mul.s f8,f8,f23 */
    /* 800c2374 */ f9 = gfp_mul(f9, f23, 0x800C2374u);   /* mul.s f9,f9,f23 */
    /* 800c2378 */ f10 = gfp_mul(f10, f23, 0x800C2378u);   /* mul.s f10,f10,f23 */
    /* 800c237c */ f11 = gfp_mul(f11, f23, 0x800C237Cu);   /* mul.s f11,f11,f23 */
    /* 800c2380 */ f12 = gfp_mul(f12, f23, 0x800C2380u);   /* mul.s f12,f12,f23 */
    /* 800c2384 */ f13 = gfp_mul(f13, f23, 0x800C2384u);   /* mul.s f13,f13,f23 */
    /* 800c2388 */ f14 = gfp_mul(f14, f23, 0x800C2388u);   /* mul.s f14,f14,f23 */
    /* 800c238c */ f7 = gfp_add(f7, f15, 0x800C238Cu);   /* add.s f7,f7,f15 */
    /* 800c2390 */ f8 = gfp_add(f8, f17, 0x800C2390u);   /* add.s f8,f8,f17 */
    /* 800c2394 */ f9 = gfp_add(f9, f19, 0x800C2394u);   /* add.s f9,f9,f19 */
    /* 800c2398 */ f10 = gfp_add(f10, f22, 0x800C2398u);   /* add.s f10,f10,f22 */
    /* 800c239c */ cc0 = gfp_cmp(f7 == f25, 1, f7, f25, 0u, 0x800C239Cu);   /* c.ueq.s f7,f25 */
    /* 800c23a0 bc1t 0x800c2960 ; add.s f11,f11,f20 */
    br = cc0;
    f11 = gfp_add(f11, f20, 0x800C23A4u);
    if (br) goto L_800c2960;
    /* 800c23a8 */ f5 = gfp_recip(f7, 0x800C23A8u);   /* cop1 46003955 (recip.s) */
L_800c23ac:;
    /* 800c23ac */ f12 = gfp_add(f12, f16, 0x800C23ACu);   /* add.s f12,f12,f16 */
    /* 800c23b0 */ f13 = gfp_add(f13, f18, 0x800C23B0u);   /* add.s f13,f13,f18 */
    /* 800c23b4 */ f14 = gfp_add(f14, f21, 0x800C23B4u);   /* add.s f14,f14,f21 */
    /* 800c23b8 */ MF(t0 + 24) = f7;   /* swc1 f7,24(t0) */
    /* 800c23bc */ MF(t0 + 16) = f8;   /* swc1 f8,16(t0) */
    /* 800c23c0 */ MF(t0 + 20) = f9;   /* swc1 f9,20(t0) */
    /* 800c23c4 */ MF(t0 + 36) = f10;   /* swc1 f10,36(t0) */
    /* 800c23c8 */ MF(t0 + 40) = f11;   /* swc1 f11,40(t0) */
    /* 800c23cc */ MF(t0 + 44) = f12;   /* swc1 f12,44(t0) */
    /* 800c23d0 */ MF(t0 + 48) = f13;   /* swc1 f13,48(t0) */
    /* 800c23d4 */ MF(t0 + 52) = f14;   /* swc1 f14,52(t0) */
    /* 800c23d8 */ f24 = -f7;   /* neg.s f24,f7 */
    /* 800c23dc */ cc6 = gfp_cmp(f9 <= f7, 0, f9, f7, 6u, 0x800C23DCu);   /* c.le.s fcc6, f9,f7 */
    /* 800c23e0 */ cc4 = gfp_cmp(f8 <= f7, 0, f8, f7, 4u, 0x800C23E0u);   /* c.le.s fcc4, f8,f7 */
    /* 800c23e4 */ cc7 = gfp_cmp(f9 < f24, 0, f9, f24, 7u, 0x800C23E4u);   /* c.lt.s fcc7, f9,f24 */
    /* 800c23e8 */ cc5 = gfp_cmp(f8 < f24, 0, f8, f24, 5u, 0x800C23E8u);   /* c.lt.s fcc5, f8,f24 */
    /* 800c23ec */ s6 = M32(t0 + 4);   /* lw s6,4(t0) */
    /* 800c23f0 */ gp = fcr31_bits(w);   /* cfc1 gp,31 */
    /* 800c23f4 */ M32(s6 + 8) = t0;   /* sw t0,8(s6) */
    /* 800c23f8 */ a2 = t0;   /* ori a2,t0,0x0 */
    /* 800c23fc */ gp = gp >> 27;   /* srl gp,gp,27 */
    /* 800c2400 */ gp = gp ^ 0xa;   /* xori gp,gp,0xa */
    /* 800c2404 */ M32(t0 + 32) = gp;   /* sw gp,32(t0) */
    /* 800c2408 jr ra ; addi s6,zero,1 */
    s6 = 1;
    return;
L_800c2960:;
    /* 800c2960 j 0x800c23ac ; lwc1 f5,320(a0) */
    f5 = MF(a0 + 320);
    goto L_800c23ac;
}

/* clip2_polygon (0x800C2410 .. 0x800C2960)
 * Clipper (second variant) for the triangle of the three newest ring records: completes the records (view coordinates, outcode,
 * uv / shade terms copied from the cache slots; word 0 = its own address marks a completed record), clips the polygon against the planes
 * set in the union of the outcodes (s5) by walking two lists of vertex records (the blocks ctx+0x158 / ctx+0x15C, swapped by xor),
 * producing new vertices in the ring area behind the four records, and writes the result as one packet: header 0xC2A00B or 0xC0A80B
 * (ctx+0xB0 == 0 selects the second) | 64 * vertices | bit 24 of t5, then 28 (or 24) bytes per vertex.  Returns with the caches, matrix and
 * ring registers reloaded from ctx. */
static void clip2_polygon(W *w)
{
    int br;
    /* 800c2410 */ w->stk[52] = ra;   /* sw ra,208(sp) */
    /* 800c2414 */ s0 = M32(a0 + 344);   /* lw s0,344(a0) */
    /* 800c2418 */ s6 = 0x0;   /* ori s6,zero,0x0 */
    /* 800c241c */ M32(s0 + 12) = 0;   /* sw zero,12(s0) */
    /* 800c2420 */ M32(s0 + 8) = a2;   /* sw a2,8(s0) */
    /* 800c2424 */ s7 = M32(a2);   /* lw s7,0(a2) */
    /* 800c2428 bne s7,zero,0x800c2490 ; lwc1 f24,12(s1) */
    br = s7 != 0;
    f24 = MF(s1 + 12);
    if (br) goto L_800c2490;
    /* 800c2430 */ f25 = MF(s1 + 16);   /* lwc1 f25,16(s1) */
    /* 800c2434 */ f26 = MF(s1 + 20);   /* lwc1 f26,20(s1) */
    /* 800c2438 */ f27 = MF(s1 + 8);   /* lwc1 f27,8(s1) */
    /* 800c243c */ gp = M32(s1 + 24);   /* lw gp,24(s1) */
    /* 800c2440 */ MF(a2 + 16) = f24;   /* swc1 f24,16(a2) */
    /* 800c2444 */ MF(a2 + 20) = f25;   /* swc1 f25,20(a2) */
    /* 800c2448 */ MF(a2 + 24) = f26;   /* swc1 f26,24(a2) */
    /* 800c244c */ MF(a2 + 28) = f27;   /* swc1 f27,28(a2) */
    /* 800c2450 */ M32(a2 + 32) = gp;   /* sw gp,32(a2) */
    /* 800c2454 */ f26 = MF(s4);   /* lwc1 f26,0(s4) */
    /* 800c2458 */ f27 = MF(s4 + 4);   /* lwc1 f27,4(s4) */
    /* 800c245c */ f24 = MF(a0 + 276);   /* lwc1 f24,276(a0) */
    /* 800c2460 */ f25 = MF(a0 + 280);   /* lwc1 f25,280(a0) */
    /* 800c2464 */ f29 = MF(a0 + 268);   /* lwc1 f29,268(a0) */
    /* 800c2468 */ f28 = MF(a0 + 272);   /* lwc1 f28,272(a0) */
    /* 800c246c */ f26 = MADD_AT(f29, f24, f26, 0x800C246Cu);   /* madd.s f26,f29,f24,f26 */
    /* 800c2470 */ f24 = MF(s2);   /* lwc1 f24,0(s2) */
    /* 800c2474 */ f27 = MADD_AT(f28, f25, f27, 0x800C2474u);   /* madd.s f27,f28,f25,f27 */
    /* 800c2478 */ f25 = MF(s2 + 4);   /* lwc1 f25,4(s2) */
    /* 800c247c */ MF(a2 + 44) = f24;   /* swc1 f24,44(a2) */
    /* 800c2480 */ MF(a2 + 48) = f25;   /* swc1 f25,48(a2) */
    /* 800c2484 */ MF(a2 + 36) = f26;   /* swc1 f26,36(a2) */
    /* 800c2488 */ MF(a2 + 40) = f27;   /* swc1 f27,40(a2) */
    /* 800c248c */ M32(a2) = a2;   /* sw a2,0(a2) */
L_800c2490:;
    /* 800c2490 */ a2 = a3 - 64;   /* addi a2,a3,-64 */
    /* 800c2494 */ a2 = a2 & 0xc0;   /* andi a2,a2,0xc0 */
    /* 800c2498 */ a2 = a2 + a1;   /* add a2,a2,a1 */
    /* 800c249c */ M32(s0 + 4) = a2;   /* sw a2,4(s0) */
    /* 800c24a0 */ s7 = M32(a2);   /* lw s7,0(a2) */
    /* 800c24a4 */ ra = M32(a2 + 4);   /* lw ra,4(a2) */
    /* 800c24a8 bne s7,zero,0x800c2518 ; lw s1,8(a2) */
    br = s7 != 0;
    s1 = M32(a2 + 8);
    if (br) goto L_800c2518;
    /* 800c24b0 */ f24 = MF(ra + 12);   /* lwc1 f24,12(ra) */
    /* 800c24b4 */ f25 = MF(ra + 16);   /* lwc1 f25,16(ra) */
    /* 800c24b8 */ f26 = MF(ra + 20);   /* lwc1 f26,20(ra) */
    /* 800c24bc */ f27 = MF(ra + 8);   /* lwc1 f27,8(ra) */
    /* 800c24c0 */ gp = M32(ra + 24);   /* lw gp,24(ra) */
    /* 800c24c4 */ MF(a2 + 16) = f24;   /* swc1 f24,16(a2) */
    /* 800c24c8 */ MF(a2 + 20) = f25;   /* swc1 f25,20(a2) */
    /* 800c24cc */ MF(a2 + 24) = f26;   /* swc1 f26,24(a2) */
    /* 800c24d0 */ MF(a2 + 28) = f27;   /* swc1 f27,28(a2) */
    /* 800c24d4 */ M32(a2 + 32) = gp;   /* sw gp,32(a2) */
    /* 800c24d8 */ ra = M32(a2 + 12);   /* lw ra,12(a2) */
    /* 800c24dc */ f24 = MF(a0 + 268);   /* lwc1 f24,268(a0) */
    /* 800c24e0 */ f25 = MF(a0 + 272);   /* lwc1 f25,272(a0) */
    /* 800c24e4 */ f29 = MF(a0 + 276);   /* lwc1 f29,276(a0) */
    /* 800c24e8 */ f28 = MF(a0 + 280);   /* lwc1 f28,280(a0) */
    /* 800c24ec */ f26 = MF(s1);   /* lwc1 f26,0(s1) */
    /* 800c24f0 */ f27 = MF(s1 + 4);   /* lwc1 f27,4(s1) */
    /* 800c24f4 */ f26 = MADD_AT(f24, f29, f26, 0x800C24F4u);   /* madd.s f26,f24,f29,f26 */
    /* 800c24f8 */ f24 = MF(ra);   /* lwc1 f24,0(ra) */
    /* 800c24fc */ f27 = MADD_AT(f25, f28, f27, 0x800C24FCu);   /* madd.s f27,f25,f28,f27 */
    /* 800c2500 */ f25 = MF(ra + 4);   /* lwc1 f25,4(ra) */
    /* 800c2504 */ MF(a2 + 44) = f24;   /* swc1 f24,44(a2) */
    /* 800c2508 */ MF(a2 + 48) = f25;   /* swc1 f25,48(a2) */
    /* 800c250c */ MF(a2 + 36) = f26;   /* swc1 f26,36(a2) */
    /* 800c2510 */ MF(a2 + 40) = f27;   /* swc1 f27,40(a2) */
    /* 800c2514 */ M32(a2) = a2;   /* sw a2,0(a2) */
L_800c2518:;
    /* 800c2518 */ a2 = a3 - 128;   /* addi a2,a3,-128 */
    /* 800c251c */ a2 = a2 & 0xc0;   /* andi a2,a2,0xc0 */
    /* 800c2520 */ a2 = a2 + a1;   /* add a2,a2,a1 */
    /* 800c2524 */ M32(s0) = a2;   /* sw a2,0(s0) */
    /* 800c2528 */ s7 = M32(a2);   /* lw s7,0(a2) */
    /* 800c252c */ ra = M32(a2 + 4);   /* lw ra,4(a2) */
    /* 800c2530 bne s7,zero,0x800c25a0 ; lw s1,8(a2) */
    br = s7 != 0;
    s1 = M32(a2 + 8);
    if (br) goto L_800c25a0;
    /* 800c2538 */ f24 = MF(ra + 12);   /* lwc1 f24,12(ra) */
    /* 800c253c */ f25 = MF(ra + 16);   /* lwc1 f25,16(ra) */
    /* 800c2540 */ f26 = MF(ra + 20);   /* lwc1 f26,20(ra) */
    /* 800c2544 */ f27 = MF(ra + 8);   /* lwc1 f27,8(ra) */
    /* 800c2548 */ gp = M32(ra + 24);   /* lw gp,24(ra) */
    /* 800c254c */ MF(a2 + 16) = f24;   /* swc1 f24,16(a2) */
    /* 800c2550 */ MF(a2 + 20) = f25;   /* swc1 f25,20(a2) */
    /* 800c2554 */ MF(a2 + 24) = f26;   /* swc1 f26,24(a2) */
    /* 800c2558 */ MF(a2 + 28) = f27;   /* swc1 f27,28(a2) */
    /* 800c255c */ M32(a2 + 32) = gp;   /* sw gp,32(a2) */
    /* 800c2560 */ ra = M32(a2 + 12);   /* lw ra,12(a2) */
    /* 800c2564 */ f26 = MF(s1);   /* lwc1 f26,0(s1) */
    /* 800c2568 */ f27 = MF(s1 + 4);   /* lwc1 f27,4(s1) */
    /* 800c256c */ f25 = MF(a0 + 276);   /* lwc1 f25,276(a0) */
    /* 800c2570 */ f24 = MF(a0 + 280);   /* lwc1 f24,280(a0) */
    /* 800c2574 */ f28 = MF(a0 + 268);   /* lwc1 f28,268(a0) */
    /* 800c2578 */ f26 = MADD_AT(f28, f25, f26, 0x800C2578u);   /* madd.s f26,f28,f25,f26 */
    /* 800c257c */ f25 = MF(a0 + 272);   /* lwc1 f25,272(a0) */
    /* 800c2580 */ f27 = MADD_AT(f25, f24, f27, 0x800C2580u);   /* madd.s f27,f25,f24,f27 */
    /* 800c2584 */ f24 = MF(ra);   /* lwc1 f24,0(ra) */
    /* 800c2588 */ f25 = MF(ra + 4);   /* lwc1 f25,4(ra) */
    /* 800c258c */ MF(a2 + 44) = f24;   /* swc1 f24,44(a2) */
    /* 800c2590 */ MF(a2 + 48) = f25;   /* swc1 f25,48(a2) */
    /* 800c2594 */ MF(a2 + 36) = f26;   /* swc1 f26,36(a2) */
    /* 800c2598 */ MF(a2 + 40) = f27;   /* swc1 f27,40(a2) */
    /* 800c259c */ M32(a2) = a2;   /* sw a2,0(a2) */
L_800c25a0:;
    /* 800c25a0 */ t1 = s0 + 64;   /* addi t1,s0,64 */
    /* 800c25a4 */ t0 = a1 + 256;   /* addi t0,a1,256 */
    /* 800c25a8 */ t2 = 192;   /* addi t2,zero,192 */
    /* 800c25ac */ s1 = 0x1;   /* ori s1,zero,0x1 */
    /* 800c25b0 j 0x800c25f0 ; addi s2,zero,0 */
    s2 = 0;
    goto L_800c25f0;
L_800c25b8:;
    /* 800c25b8 bgez s6,0x800c290c ; nop */
    if ((int32_t)s6 >= 0) goto L_800c290c;
    /* 800c25c0 jal 0x800c2368 ; nop */
    ra = 0x800C25C8;
    clip2_new_vertex_b(w);
    /* 800c25c8 */ gp = M32(a2 + 32);   /* lw gp,32(a2) */
    /* 800c25cc */ s7 = s7 & gp;   /* and s7,s7,gp */
    /* 800c25d0 bne s7,zero,0x800c290c ; addi t9,s0,-4 */
    br = s7 != 0;
    t9 = s0 - 4;
    if (br) goto L_800c290c;
    /* 800c25d8 j 0x800c2620 ; lw a2,0(s0) */
    a2 = M32(s0);
    goto L_800c2620;
L_800c25e0:;
    /* 800c25e0 */ s2 = s2 + 1;   /* addi s2,s2,1 */
    /* 800c25e4 */ gp = s2 - 5;   /* addi gp,s2,-5 */
    /* 800c25e8 beq gp,zero,0x800c2730 ; sll s1,s1,1 */
    br = gp == 0;
    s1 = s1 << 1;
    if (br) goto L_800c2730;
L_800c25f0:;
    /* 800c25f0 */ s7 = s5 & s1;   /* and s7,s5,s1 */
    /* 800c25f4 beq s7,zero,0x800c25e0 ; lw a2,0(s0) */
    br = s7 == 0;
    a2 = M32(s0);
    if (br) goto L_800c25e0;
    /* 800c25fc */ s4 = s0 + 4;   /* addi s4,s0,4 */
L_800c2600:;
    /* 800c2600 */ gp = M32(a2 + 32);   /* lw gp,32(a2) */
    /* 800c2604 */ a2 = M32(s4);   /* lw a2,0(s4) */
    /* 800c2608 */ s4 = s4 + 4;   /* addi s4,s4,4 */
    /* 800c260c bne a2,zero,0x800c2600 ; and s7,s7,gp */
    br = a2 != 0;
    s7 = s7 & gp;
    if (br) goto L_800c2600;
    /* 800c2614 */ a2 = M32(s0);   /* lw a2,0(s0) */
    /* 800c2618 bne s7,zero,0x800c25b8 ; addi t9,s0,-4 */
    br = s7 != 0;
    t9 = s0 - 4;
    if (br) goto L_800c25b8;
L_800c2620:;
    /* 800c2620 */ gp = M32(a2 + 32);   /* lw gp,32(a2) */
    /* 800c2624 */ a2 = M32(t9 + 8);   /* lw a2,8(t9) */
    /* 800c2628 */ gp = gp & s1;   /* and gp,gp,s1 */
    /* 800c262c bne gp,zero,0x800c2664 ; addi t9,t9,4 */
    br = gp != 0;
    t9 = t9 + 4;
    if (br) goto L_800c2664;
    /* 800c2634 bne a2,zero,0x800c2620 ; nop */
    if (a2 != 0) goto L_800c2620;
    /* 800c263c bgez s6,0x800c25e0 ; addi t9,t9,4 */
    br = (int32_t)s6 >= 0;
    t9 = t9 + 4;
    if (br) goto L_800c25e0;
    /* 800c2644 jal 0x800c2368 ; addi s4,s0,-4 */
    s4 = s0 - 4;
    ra = 0x800C264C;
    clip2_new_vertex_b(w);
    /* 800c264c */ gp = M32(a2 + 32);   /* lw gp,32(a2) */
    /* 800c2650 */ gp = gp & s1;   /* and gp,gp,s1 */
    /* 800c2654 bne gp,zero,0x800c2680 ; lw a2,0(s0) */
    br = gp != 0;
    a2 = M32(s0);
    if (br) goto L_800c2680;
    /* 800c265c j 0x800c25e0 ; nop */
    goto L_800c25e0;
L_800c2664:;
    /* 800c2664 regimm16 s6,0x800c2368 ; nop */
    br = (int32_t)s6 < 0;
    ra = 0x800C266C;
    if (br) clip2_new_vertex_b(w);
    /* 800c266c */ a2 = M32(t9 + 4);   /* lw a2,4(t9) */
    /* 800c2670 bne a2,zero,0x800c2680 ; addi s4,t9,0 */
    br = a2 != 0;
    s4 = t9;
    if (br) goto L_800c2680;
    /* 800c2678 */ a2 = M32(s0);   /* lw a2,0(s0) */
    /* 800c267c */ s4 = s0 - 4;   /* addi s4,s0,-4 */
L_800c2680:;
    /* 800c2680 */ gp = M32(a2 + 32);   /* lw gp,32(a2) */
    /* 800c2684 */ a2 = M32(s4 + 8);   /* lw a2,8(s4) */
    /* 800c2688 */ gp = gp & s1;   /* and gp,gp,s1 */
    /* 800c268c beq gp,zero,0x800c26a8 ; addi s4,s4,4 */
    br = gp == 0;
    s4 = s4 + 4;
    if (br) goto L_800c26a8;
    /* 800c2694 bne a2,zero,0x800c2680 ; addi t9,s4,0 */
    br = a2 != 0;
    t9 = s4;
    if (br) goto L_800c2680;
    /* 800c269c */ a2 = M32(s0);   /* lw a2,0(s0) */
    /* 800c26a0 j 0x800c2680 ; addi s4,s0,-4 */
    s4 = s0 - 4;
    goto L_800c2680;
L_800c26a8:;
    /* 800c26a8 */ t8 = M32(s4);   /* lw t8,0(s4) */
    /* 800c26ac */ s7 = M32(t9);   /* lw s7,0(t9) */
    /* 800c26b0 */ M32(t1 + 4) = t8;   /* sw t8,4(t1) */
    /* 800c26b4 jal 0x800c2240 ; addi t2,zero,192 */
    t2 = 192;
    ra = 0x800C26BC;
    clip2_plane_setup(w);
    /* 800c26bc */ M32(t1) = t0;   /* sw t0,0(t1) */
    /* 800c26c0 bne a2,zero,0x800c26d0 ; addi t9,s4,0 */
    br = a2 != 0;
    t9 = s4;
    if (br) goto L_800c26d0;
    /* 800c26c8 */ a2 = M32(s0);   /* lw a2,0(s0) */
    /* 800c26cc */ t9 = s0 - 4;   /* addi t9,s0,-4 */
L_800c26d0:;
    /* 800c26d0 */ gp = M32(a2 + 32);   /* lw gp,32(a2) */
    /* 800c26d4 */ a2 = M32(t9 + 8);   /* lw a2,8(t9) */
    /* 800c26d8 */ gp = gp & s1;   /* and gp,gp,s1 */
    /* 800c26dc bne gp,zero,0x800c2708 ; addi t9,t9,4 */
    br = gp != 0;
    t9 = t9 + 4;
    if (br) goto L_800c2708;
    /* 800c26e4 */ s7 = M32(t9);   /* lw s7,0(t9) */
    /* 800c26e8 */ t1 = t1 + 4;   /* addi t1,t1,4 */
    /* 800c26ec */ M32(t1 + 4) = s7;   /* sw s7,4(t1) */
    /* 800c26f0 */ t2 = t2 + 64;   /* addi t2,t2,64 */
    /* 800c26f4 bne a2,zero,0x800c26d0 ; addi s4,t9,0 */
    br = a2 != 0;
    s4 = t9;
    if (br) goto L_800c26d0;
    /* 800c26fc */ a2 = M32(s0);   /* lw a2,0(s0) */
    /* 800c2700 j 0x800c26d0 ; addi t9,s0,-4 */
    t9 = s0 - 4;
    goto L_800c26d0;
L_800c2708:;
    /* 800c2708 */ s7 = M32(t9);   /* lw s7,0(t9) */
    /* 800c270c */ t8 = M32(s4);   /* lw t8,0(s4) */
    /* 800c2710 jal 0x800c21ac ; sw zero,12(t1) */
    M32(t1 + 12) = 0;
    ra = 0x800C2718;
    clip2_new_vertex_a(w);
    /* 800c2718 */ M32(t0 + 4) = t1;   /* sw t1,4(t0) */
    /* 800c271c */ M32(t1 + 8) = 0;   /* sw zero,8(t1) */
    /* 800c2720 */ t1 = s0;   /* ori t1,s0,0x0 */
    /* 800c2724 */ s0 = M32(a0 + 348);   /* lw s0,348(a0) */
    /* 800c2728 j 0x800c25e0 ; xor s0,t1,s0 */
    s0 = t1 ^ s0;
    goto L_800c25e0;
L_800c2730:;
    /* 800c2730 bgez s6,0x800c27ac ; lw t1,4(t0) */
    br = (int32_t)s6 >= 0;
    t1 = M32(t0 + 4);
    if (br) goto L_800c27ac;
    /* 800c2738 */ f25 = gfp_sub(f23, f23, 0x800C2738u);   /* sub.s f25,f23,f23 */
    /* 800c273c */ f7 = gfp_mul(f7, f23, 0x800C273Cu);   /* mul.s f7,f7,f23 */
    /* 800c2740 */ f8 = gfp_mul(f8, f23, 0x800C2740u);   /* mul.s f8,f8,f23 */
    /* 800c2744 */ f9 = gfp_mul(f9, f23, 0x800C2744u);   /* mul.s f9,f9,f23 */
    /* 800c2748 */ f10 = gfp_mul(f10, f23, 0x800C2748u);   /* mul.s f10,f10,f23 */
    /* 800c274c */ f11 = gfp_mul(f11, f23, 0x800C274Cu);   /* mul.s f11,f11,f23 */
    /* 800c2750 */ f12 = gfp_mul(f12, f23, 0x800C2750u);   /* mul.s f12,f12,f23 */
    /* 800c2754 */ f13 = gfp_mul(f13, f23, 0x800C2754u);   /* mul.s f13,f13,f23 */
    /* 800c2758 */ f14 = gfp_mul(f14, f23, 0x800C2758u);   /* mul.s f14,f14,f23 */
    /* 800c275c */ f7 = gfp_add(f7, f15, 0x800C275Cu);   /* add.s f7,f7,f15 */
    /* 800c2760 */ f8 = gfp_add(f8, f17, 0x800C2760u);   /* add.s f8,f8,f17 */
    /* 800c2764 */ f9 = gfp_add(f9, f19, 0x800C2764u);   /* add.s f9,f9,f19 */
    /* 800c2768 */ f10 = gfp_add(f10, f22, 0x800C2768u);   /* add.s f10,f10,f22 */
    /* 800c276c */ cc0 = gfp_cmp(f7 == f25, 1, f7, f25, 0u, 0x800C276Cu);   /* c.ueq.s f7,f25 */
    /* 800c2770 bc1t 0x800c2958 ; add.s f11,f11,f20 */
    br = cc0;
    f11 = gfp_add(f11, f20, 0x800C2774u);
    if (br) goto L_800c2958;
    /* 800c2778 */ f5 = gfp_recip(f7, 0x800C2778u);   /* cop1 46003955 (recip.s) */
L_800c277c:;
    /* 800c277c */ f12 = gfp_add(f12, f16, 0x800C277Cu);   /* add.s f12,f12,f16 */
    /* 800c2780 */ f13 = gfp_add(f13, f18, 0x800C2780u);   /* add.s f13,f13,f18 */
    /* 800c2784 */ f14 = gfp_add(f14, f21, 0x800C2784u);   /* add.s f14,f14,f21 */
    /* 800c2788 */ MF(t0 + 16) = f8;   /* swc1 f8,16(t0) */
    /* 800c278c */ MF(t0 + 20) = f9;   /* swc1 f9,20(t0) */
    /* 800c2790 */ MF(t0 + 24) = f7;   /* swc1 f7,24(t0) */
    /* 800c2794 */ MF(t0 + 36) = f10;   /* swc1 f10,36(t0) */
    /* 800c2798 */ MF(t0 + 40) = f11;   /* swc1 f11,40(t0) */
    /* 800c279c */ MF(t0 + 44) = f12;   /* swc1 f12,44(t0) */
    /* 800c27a0 */ MF(t0 + 48) = f13;   /* swc1 f13,48(t0) */
    /* 800c27a4 */ MF(t0 + 52) = f14;   /* swc1 f14,52(t0) */
    /* 800c27a8 */ M32(t1 + 8) = t0;   /* sw t0,8(t1) */
L_800c27ac:;
    /* 800c27ac */ a2 = M32(a0 + 176);   /* lw a2,176(a0) */
    /* 800c27b0 */ ra = 0x100 << 16;   /* lui ra,0x100 */
    /* 800c27b4 beq a2,zero,0x800c286c ; and ra,t5,ra */
    br = a2 == 0;
    ra = t5 & ra;
    if (br) goto L_800c286c;
    /* 800c27bc */ t1 = 0xc2 << 16;   /* lui t1,0xc2 */
    /* 800c27c0 */ t1 = t1 | 0xa00b;   /* ori t1,t1,0xa00b */
    /* 800c27c4 */ t1 = t1 | t2;   /* or t1,t1,t2 */
    /* 800c27c8 */ t1 = t1 | ra;   /* or t1,t1,ra */
    /* 800c27cc */ ra = M32(at + 892);   /* lw ra,892(at) */
    /* 800c27d0 */ t3 = 340;   /* addi t3,zero,340 */
    /* 800c27d4 */ ra = ra - t3;   /* sub ra,ra,t3 */
    /* 800c27d8 regimm16 ra,0x800c2970 ; lw a2,0(s0) */
    br = (int32_t)ra < 0;
    a2 = M32(s0);
    ra = 0x800C27E0;
    if (br) room(w);
    /* 800c27e0 */ ra = M32(at + 892);   /* lw ra,892(at) */
    /* 800c27e4 */ M32(v0) = t1;   /* sw t1,0(v0) */
    /* 800c27e8 */ ra = ra - 4;   /* addi ra,ra,-4 */
    /* 800c27ec */ v0 = v0 + 4;   /* addi v0,v0,4 */
L_800c27f0:;
    /* 800c27f0 */ f7 = MF(a2 + 28);   /* lwc1 f7,28(a2) */
    /* 800c27f4 */ f10 = MF(a2 + 16);   /* lwc1 f10,16(a2) */
    /* 800c27f8 */ f11 = MF(a2 + 20);   /* lwc1 f11,20(a2) */
    /* 800c27fc */ f8 = MF(a2 + 36);   /* lwc1 f8,36(a2) */
    /* 800c2800 */ f9 = MF(a2 + 40);   /* lwc1 f9,40(a2) */
    /* 800c2804 */ f12 = MF(a2 + 44);   /* lwc1 f12,44(a2) */
    /* 800c2808 */ f13 = MF(a2 + 48);   /* lwc1 f13,48(a2) */
    /* 800c280c */ s0 = s0 + 4;   /* addi s0,s0,4 */
    /* 800c2810 */ ra = ra - 28;   /* addi ra,ra,-28 */
    /* 800c2814 */ f10 = gfp_mul(f10, f7, 0x800C2814u);   /* mul.s f10,f10,f7 */
    /* 800c2818 */ f11 = gfp_mul(f11, f7, 0x800C2818u);   /* mul.s f11,f11,f7 */
    /* 800c281c */ f7 = gfp_mul(f7, f2, 0x800C281Cu);   /* mul.s f7,f7,f2 */
    /* 800c2820 */ f10 = MADD_AT(f1, f4, f10, 0x800C2820u);   /* madd.s f10,f1,f4,f10 */
    /* 800c2824 */ f11 = MADD_AT(f0, f3, f11, 0x800C2824u);   /* madd.s f11,f0,f3,f11 */
    /* 800c2828 */ a2 = M32(s0);   /* lw a2,0(s0) */
    /* 800c282c */ f8 = gfp_mul(f8, f7, 0x800C282Cu);   /* mul.s f8,f8,f7 */
    /* 800c2830 */ f9 = gfp_mul(f9, f7, 0x800C2830u);   /* mul.s f9,f9,f7 */
    /* 800c2834 */ f12 = gfp_mul(f12, f7, 0x800C2834u);   /* mul.s f12,f12,f7 */
    /* 800c2838 */ f13 = gfp_mul(f13, f7, 0x800C2838u);   /* mul.s f13,f13,f7 */
    /* 800c283c */ MF(v0) = f10;   /* swc1 f10,0(v0) */
    /* 800c2840 */ MF(v0 + 4) = f11;   /* swc1 f11,4(v0) */
    /* 800c2844 */ MF(v0 + 8) = f7;   /* swc1 f7,8(v0) */
    /* 800c2848 */ MF(v0 + 12) = f8;   /* swc1 f8,12(v0) */
    /* 800c284c */ MF(v0 + 16) = f9;   /* swc1 f9,16(v0) */
    /* 800c2850 */ MF(v0 + 20) = f12;   /* swc1 f12,20(v0) */
    /* 800c2854 */ MF(v0 + 24) = f13;   /* swc1 f13,24(v0) */
    /* 800c2858 */ v0 = v0 + 28;   /* addi v0,v0,28 */
    /* 800c285c bne a2,zero,0x800c27f0 ; swc1 f5,28(t0) */
    br = a2 != 0;
    MF(t0 + 28) = f5;
    if (br) goto L_800c27f0;
    /* 800c2864 j 0x800c2908 ; sw v0,884(at) */
    M32(at + 884) = v0;
    goto L_800c2908;
L_800c286c:;
    /* 800c286c */ t1 = 0xc0 << 16;   /* lui t1,0xc0 */
    /* 800c2870 */ t1 = t1 | 0xa80b;   /* ori t1,t1,0xa80b */
    /* 800c2874 */ t1 = t1 | t2;   /* or t1,t1,t2 */
    /* 800c2878 */ t1 = t1 | ra;   /* or t1,t1,ra */
    /* 800c287c */ ra = M32(at + 892);   /* lw ra,892(at) */
    /* 800c2880 */ t3 = 292;   /* addi t3,zero,292 */
    /* 800c2884 */ ra = ra - t3;   /* sub ra,ra,t3 */
    /* 800c2888 regimm16 ra,0x800c2970 ; lw a2,0(s0) */
    br = (int32_t)ra < 0;
    a2 = M32(s0);
    ra = 0x800C2890;
    if (br) room(w);
    /* 800c2890 */ ra = M32(at + 892);   /* lw ra,892(at) */
    /* 800c2894 */ M32(v0) = t1;   /* sw t1,0(v0) */
    /* 800c2898 */ ra = ra - 4;   /* addi ra,ra,-4 */
    /* 800c289c */ v0 = v0 + 4;   /* addi v0,v0,4 */
L_800c28a0:;
    /* 800c28a0 */ f7 = MF(a2 + 28);   /* lwc1 f7,28(a2) */
    /* 800c28a4 */ f10 = MF(a2 + 16);   /* lwc1 f10,16(a2) */
    /* 800c28a8 */ f11 = MF(a2 + 20);   /* lwc1 f11,20(a2) */
    /* 800c28ac */ f8 = MF(a2 + 36);   /* lwc1 f8,36(a2) */
    /* 800c28b0 */ f9 = MF(a2 + 40);   /* lwc1 f9,40(a2) */
    /* 800c28b4 */ f12 = MF(a2 + 52);   /* lwc1 f12,52(a2) */
    /* 800c28b8 */ s0 = s0 + 4;   /* addi s0,s0,4 */
    /* 800c28bc */ ra = ra - 24;   /* addi ra,ra,-24 */
    /* 800c28c0 */ f10 = gfp_mul(f10, f7, 0x800C28C0u);   /* mul.s f10,f10,f7 */
    /* 800c28c4 */ f11 = gfp_mul(f11, f7, 0x800C28C4u);   /* mul.s f11,f11,f7 */
    /* 800c28c8 */ f7 = gfp_mul(f7, f2, 0x800C28C8u);   /* mul.s f7,f7,f2 */
    /* 800c28cc */ f10 = MADD_AT(f1, f4, f10, 0x800C28CCu);   /* madd.s f10,f1,f4,f10 */
    /* 800c28d0 */ f11 = MADD_AT(f0, f3, f11, 0x800C28D0u);   /* madd.s f11,f0,f3,f11 */
    /* 800c28d4 */ a2 = M32(s0);   /* lw a2,0(s0) */
    /* 800c28d8 */ f8 = gfp_mul(f8, f7, 0x800C28D8u);   /* mul.s f8,f8,f7 */
    /* 800c28dc */ f9 = gfp_mul(f9, f7, 0x800C28DCu);   /* mul.s f9,f9,f7 */
    /* 800c28e0 */ MF(v0) = f10;   /* swc1 f10,0(v0) */
    /* 800c28e4 */ MF(v0 + 4) = f11;   /* swc1 f11,4(v0) */
    /* 800c28e8 */ MF(v0 + 8) = f12;   /* swc1 f12,8(v0) */
    /* 800c28ec */ MF(v0 + 12) = f7;   /* swc1 f7,12(v0) */
    /* 800c28f0 */ MF(v0 + 16) = f8;   /* swc1 f8,16(v0) */
    /* 800c28f4 */ MF(v0 + 20) = f9;   /* swc1 f9,20(v0) */
    /* 800c28f8 */ v0 = v0 + 24;   /* addi v0,v0,24 */
    /* 800c28fc bne a2,zero,0x800c28a0 ; swc1 f5,28(t0) */
    br = a2 != 0;
    MF(t0 + 28) = f5;
    if (br) goto L_800c28a0;
    /* 800c2904 */ M32(at + 884) = v0;   /* sw v0,884(at) */
L_800c2908:;
    /* 800c2908 */ M32(at + 892) = ra;   /* sw ra,892(at) */
L_800c290c:;
    /* 800c290c */ ra = w->stk[52];   /* lw ra,208(sp) */
    /* 800c2910 */ a2 = a3 + a1;   /* add a2,a3,a1 */
    /* 800c2914 */ t2 = M32(a0 + 328);   /* lw t2,328(a0) */
    /* 800c2918 */ t0 = M32(a0 + 332);   /* lw t0,332(a0) */
    /* 800c291c */ t1 = M32(a0 + 336);   /* lw t1,336(a0) */
    /* 800c2920 */ a1 = M32(a0 + 340);   /* lw a1,340(a0) */
    /* 800c2924 */ f7 = MF(a0 + 76);   /* lwc1 f7,76(a0) */
    /* 800c2928 */ f8 = MF(a0 + 80);   /* lwc1 f8,80(a0) */
    /* 800c292c */ f9 = MF(a0 + 84);   /* lwc1 f9,84(a0) */
    /* 800c2930 */ f10 = MF(a0 + 88);   /* lwc1 f10,88(a0) */
    /* 800c2934 */ f11 = MF(a0 + 92);   /* lwc1 f11,92(a0) */
    /* 800c2938 */ f12 = MF(a0 + 96);   /* lwc1 f12,96(a0) */
    /* 800c293c */ f13 = MF(a0 + 100);   /* lwc1 f13,100(a0) */
    /* 800c2940 */ f14 = MF(a0 + 104);   /* lwc1 f14,104(a0) */
    /* 800c2944 */ f15 = MF(a0 + 108);   /* lwc1 f15,108(a0) */
    /* 800c2948 */ f16 = MF(a0 + 112);   /* lwc1 f16,112(a0) */
    /* 800c294c */ f17 = MF(a0 + 116);   /* lwc1 f17,116(a0) */
    /* 800c2950 jr ra ; lwc1 f18,120(a0) */
    f18 = MF(a0 + 120);
    return;
L_800c2958:;
    /* 800c2958 j 0x800c277c ; lwc1 f5,320(a0) */
    f5 = MF(a0 + 320);
    goto L_800c277c;
}

/* ---- the item loop ---- */
static void run(W *w, uint32_t pc)
{
    for (;;) {
        switch (pc) {
        case 0x800C2ACC: pc = w1_item_loop(w); break;
        case 0x800C2AF4: pc = w1_vertex_fmt0(w); break;
        case 0x800C2C04: pc = w1_vertex_fmt1(w); break;
        case 0x800C2CFC: pc = w1_vertex_fmt2(w); break;
        case 0x800C2DF4: pc = w1_vertex_fmt3(w); break;
        case 0x800C2ED4: pc = w1_vertex_fmt7(w); break;
        case 0x800C2F44: pc = w1_vertex_fmt6(w); break;
        case 0x800C2FCC: pc = w1_vertex_fmt5(w); break;
        case 0x800C3054: pc = w1_vertex_fmt4(w); break;
        case 0x800C30F4: pc = w1_vertex_reused(w); break;
        case 0x800C3130: pc = w1_class_dispatch(w); break;
        case 0x800C3148: case 0x800C3168: pc = w1_strip_start(w, pc); break;
        case 0x800C31C8: pc = w1_skip_item(w); break;
        case 0x800C31D0: pc = w1_texture_item(w); break;
        case 0x800C33EC: case 0x800C3448: pc = w1_vertex_stored(w, pc); break;
        case 0x800C3460: case 0x800C3478: pc = w1_vertex_clip(w, pc); break;
        case 0x800C34AC: case 0x800C34D0: pc = w1_vertex_strip(w, pc); break;
        case 0x800C3534: pc = w1_decide_reused(w); break;
        case 0x800C356C: pc = w1_decide_new(w); break;
        case 0x800C35B8: pc = w1_first_triangle(w); break;
        case 0x800C37CC: pc = w2_item_loop(w); break;
        case 0x800C37F4: pc = w2_vertex_fmt0(w); break;
        case 0x800C38B4: pc = w2_vertex_fmt1(w); break;
        case 0x800C395C: pc = w2_vertex_fmt2(w); break;
        case 0x800C3A04: pc = w2_vertex_fmt3(w); break;
        case 0x800C3A94: pc = w2_vertex_fmt7(w); break;
        case 0x800C3AE4: pc = w2_vertex_fmt6(w); break;
        case 0x800C3B4C: pc = w2_vertex_fmt5(w); break;
        case 0x800C3BB4: pc = w2_vertex_fmt4(w); break;
        case 0x800C3C34: pc = w2_class_dispatch(w); break;
        case 0x800C3C4C: pc = w2_strip_start(w); break;
        case 0x800C3CB4: pc = w2_skip_item(w); break;
        case 0x800C3CBC: pc = w2_texture_item(w); break;
        case 0x800C3ED8: case 0x800C3EF0: pc = w2_emit_vertex(w, pc); break;
        default: return; /* 0x800C3388 / 0x800C3E74: the end item (the epilogue); any other target ends the walk */
        }
    }
}

static void load_matrix(W *w)
{
    uint32_t c = ctx;
    f7 = MF(c + 76); f8 = MF(c + 80); f9 = MF(c + 84); f10 = MF(c + 88); f11 = MF(c + 92); f12 = MF(c + 96);
    f13 = MF(c + 100); f14 = MF(c + 104); f15 = MF(c + 108); f16 = MF(c + 112); f17 = MF(c + 116); f18 = MF(c + 120);
}

/* a1 .. a3 are the registers the caller passed: only a2 and a3 can matter to walker 1 (a1 is reloaded), see the header */
void MBMeshRunType7AsmRegs(MBMeshCtx *c, uint32_t pa1, uint32_t pa2, uint32_t pa3)
{
    /* The public 0x800C2A08 entry saves this bank before dispatching through the private walker convention. */
    gdl_guest_saved_mark(0x40FF0000u);
    W ww, *w = &ww;
    memset(&ww, 0, sizeof ww);
    a0 = gdl_guest(c); a1 = pa1; a2 = pa2; a3 = pa3;
    load_matrix(w);
    f3 = MF(ctx + 296); f0 = MF(ctx + 308); f4 = MF(ctx + 292); f1 = MF(ctx + 304); f2 = MF(ctx + 300); f6 = MF(ctx + 312);
    cur = M32(ctx + 12); pos_cache = M32(ctx + 328); shade_cache = M32(ctx + 332); uv_cache = M32(ctx + 336);
    gc = M32(ctx + 8); ring = M32(ctx + 340); fifo = M32(gc + 884);
    run(w, 0x800C2ACCu);
}

void MBMeshRunType7AsmClipRegs(MBMeshCtx *c, uint32_t pa1, uint32_t pa2, uint32_t pa3)
{
    /* The public 0x800C3718 entry restores these 32-bit guest values from its epilogue frame. */
    gdl_guest_saved_mark(0x40FF0000u);
    W ww, *w = &ww;
    memset(&ww, 0, sizeof ww);
    a0 = gdl_guest(c); a1 = pa1; a2 = pa2; a3 = pa3;
    load_matrix(w);
    f0 = MF(ctx + 308); f1 = MF(ctx + 304); f2 = MF(ctx + 300);
    cur = M32(ctx + 12); pos_cache = M32(ctx + 328); shade_cache = M32(ctx + 332); gc = M32(ctx + 8); uv_cache = M32(ctx + 336);
    fifo = M32(gc + 884);
    run(w, 0x800C37CCu);
}

void MBMeshRunType7Asm(MBMeshCtx *c) { MBMeshRunType7AsmRegs(c, 0, 0, 0); }
void MBMeshRunType7AsmClip(MBMeshCtx *c) { MBMeshRunType7AsmClipRegs(c, 0, 0, 0); }
