/* Particle systems, part 8 (0x800C02CC): MBDrawPsys, the per-frame update and drawing of one particle system.
 *
 * The system keeps its live particles in a ring of 16-bit entries (MBPsys +0x08: the ring, +0x70 head = oldest entry,
 * +0x74 tail = newest entry; +0x2E capacity).  An entry holds three bit fields: bits 0..age_bits-1 the age increment
 * of the particle relative to the next younger one, then slot_bits of velocity-table index (middle field) and above
 * them the origin-table index (high field).  Each call
 *   1. works out the elapsed particle ticks (G_PSYS_TICK - +0x88, at most 15, else 1) and advances the life state
 *      (+0x37: 0 delay, 1 start, 2 attack, 3 sustain, 4 / 5 the same without end, 6 draining, 7 free, 8 done) which
 *      gives the emission intensity f21 (0 when draining, 100000 for a burst system);
 *   2. sets the Glide state of the system from the node flags and system flags (combine functions, blend, depth);
 *   3. retires the oldest particles whose summed age exceeds the life (split age + phase 2 length), dropping the
 *      reference counts of the table slots they used;
 *   4. emits new particles (the emit callbacks at +0x68 for the origin and +0x64 for the velocity) into the ring and
 *      gives each the age increment of its emission time within the tick;
 *   5. draws the particles from the newest to the oldest: the evaluation callback (+0x6C) gives the position, which is
 *      transformed by the view matrix, culled against the screen, and written as one 76-byte packet (header
 *      0x1000ACCB, three 6-word vertices) holding a screen-aligned quad drawn as one big triangle; the colour is
 *      packed from four animated channels (key records at +0xD8 and +0xE0, a phase 1 set for particles younger than
 *      the split age and a phase 2 set for the older ones), the size is the fifth record.
 * The fifth record and the minimum depth scale (+0x98, kept from the last frame) set the screen bounds used to
 * clamp huge quads.  Returns 0.  The original is one 4176-byte function with a 440-byte frame. */
#include "gdl_fp.h"
#include "mb_psys.h"
#include "mb_draw.h"
#include "math/gdl_math.h"

#define FN_GAME_RANDOM_D 0x800CD6E8u          /* GameRandom() */
#define FN_GR_ALPHA_COMBINE_D 0x800FE798u     /* grAlphaCombine(function, factor, local, other, invert) */
#define FN_GR_COLOR_COMBINE_D 0x800FF360u     /* grColorCombine(function, factor, local, other, invert) */
#define FN_GR_CONSTANT_COLOR_D 0x800FF668u    /* grConstantColorValue(color) */
#define FN_GR_MAKE_ROOM_D 0x80105CF0u         /* _grCommandTransportMakeRoom(bytes, file, line) */
#define S_DRAWPSYS_ROOM_FILE 0x80135C1Cu      /* source file name for the FIFO room request */
#define S_DRAWPSYS_AGE_OVERFLOW 0x80135C00u   /* format of the age overflow message */
#define G_VIEW_PTR 0x8021D1F4u                /* gaddr: the current view (MBView) */
#define G_PSYS_VP_W 0x8021D318u                /* s32: viewport width */
#define G_PSYS_VP_H 0x8021D30Cu                /* s32: viewport height */
#define G_FOG_SAVED 0x8015729Cu               /* u32: fog mode saved for the frame */
#define G_PSYS_DBG_FLAGS 0x80157F2Cu          /* u32: debug draw modes (MBPsysDebugFlags) */
#define G_PSYS_UNUSED_A 0x80157F20u           /* u16 pair cleared by every draw (set to 0xFFFF) */

#define U8_(a) GVAR(uint8_t, (a))
#define U16_(a) GVAR(uint16_t, (a))
#define U32_(a) GVAR(uint32_t, (a))
#define S32_(a) GVAR(int32_t, (a))
#define F32_(a) GVAR(float, (a))

static void dp_combine(gaddr fn, uint32_t a, uint32_t b, uint32_t c, uint32_t d)
{
    gdl_guest_regs r = { { a, b, c, d } };
    r.stack[0] = 0;
    r.stack_words = 1;
    gdl_guest_call(fn, &r);
}

static void dp_call1(gaddr fn, uint32_t a) { gdl_call_i4(fn, a, 0, 0, 0); }

/* One colour / size key record: value, base and slope of the linear animation, link to the next animated record. */
typedef struct DpKey {
    float value, base, slope;
    int next; /* index of the next animated record, -1 = end */
} DpKey;

int32_t MBDrawPsys(gaddr node, gaddr matrix)
{
    GDL_SAVED_OWN(0x40FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 fp (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(440);
    gaddr fmat = frame + 24;    /* sp+24: view * matrix, passed to the emit callbacks */
    gaddr fpos = frame + 72;    /* sp+72: position written by the evaluation callback */
    gaddr view = U32_(G_VIEW_PTR);
    gaddr P = U32_(node + 0x14);
    gaddr ctx = U32_(G_MB_ASM_CTX);
    DpKey key[5];
    int key_head = -1;
    uint32_t nf;
    float m[12];
    float f20, f21 = 1000.0f;

    float sx = F32_(view + 300) * F32_(view + 228);
    float sy = F32_(view + 304) * F32_(view + 232);
    m[0] = F32_(view + 148) * sx; m[1] = F32_(view + 152) * sy; m[2] = F32_(view + 156);
    m[3] = F32_(view + 160) * sx; m[4] = F32_(view + 164) * sy; m[5] = F32_(view + 168);
    m[6] = F32_(view + 172) * sx; m[7] = F32_(view + 176) * sy; m[8] = F32_(view + 180);
    m[9] = F32_(view + 184) * sx; m[10] = F32_(view + 188) * sy; m[11] = F32_(view + 192);
    float right100 = (float)(int32_t)((uint32_t)S32_(G_PSYS_VP_W) + 100u);   /* sp+268 */
    float bottom100 = (float)(int32_t)((uint32_t)S32_(G_PSYS_VP_H) + 100u);  /* sp+272 */

    U16_(G_PSYS_UNUSED_A) = 0xFFFF;
    U16_(G_PSYS_UNUSED_A + 2) = 0xFFFF;
    uint32_t tick = U32_(G_PSYS_TICK);
    uint32_t fp = tick - U32_(P + 0x88);
    if (!(fp < 16)) fp = 1;
    uint32_t age = U32_(P + 0x8C) + fp;
    f20 = (float)(double)age;
    U32_(P + 0x88) = tick;

    /* ---- life state ---- */
    {
        uint32_t state = U8_(P + 0x37);
        if (state <= 8) {
            switch (state) {
            case 0: {
                uint32_t delay = U16_(P + 0x38);
                if (delay != 0) {
                    fp = age - delay;
                    if (!(delay < age)) { U32_(P + 0x8C) = age; goto done; }
                    age = fp;
                }
                U8_(P + 0x37) = 1;
            } /* fall through */
            case 1: {
                MBPsysStart(P);
                if (U32_(P + 8) == 0) goto release;
                if (fp == 0) { fp = 1; age = age + fp; f20 = f20 + 1.0f; }
                U8_(P + 0x37) = 2;
                uint32_t flags = U16_(P + 0x2C);
                if (flags & 1) { fp = 1; age = fp; f21 = gdl_bits_float(0x47C35000u); U8_(P + 0x37) = 6; break; }
                if (flags & 2) {
                    if (U16_(P + 0x3A) == 0xFFFF) { U8_(P + 0x37) = 4; f21 = F32_(P + 200); break; }
                }
            } /* fall through */
            case 2:
                if (!(U16_(P + 0x3A) < age)) { f21 = F32_(P + 200) + F32_(P + 204) * f20; break; }
                /* attack is over */
                if (U16_(P + 0x2C) & 2) {
                    if (U16_(P + 0x3C) == 0xFFFF) { U8_(P + 0x37) = 5; f21 = F32_(P + 208); break; }
                }
                U8_(P + 0x37) = 3;
                /* fall through */
            case 3:
                if (!((U16_(P + 0x3A) + U16_(P + 0x3C)) < age)) { f21 = F32_(P + 208) + F32_(P + 212) * f20; break; }
                if (U16_(P + 0x2C) & 2) { age = 0; f21 = F32_(P + 200); U8_(P + 0x37) = 2; break; }
                U8_(P + 0x37) = 6;
                f21 = 0.0f;
                F32_(P + 124) = f21;
                if (U32_(P + 112) == 0) goto release;
                break;
            case 4: f21 = F32_(P + 200); break;
            case 5: f21 = F32_(P + 208); break;
            case 6:
                f21 = 0.0f;
                F32_(P + 124) = f21;
                if (U32_(P + 112) == 0) goto release;
                break;
            case 7:
            release:
                MBPsysFree(P);
                U8_(P + 0x37) = 8;
                goto done;
            default: /* 8 */
                goto done;
            }
        }
    }

    /* ---- common part ---- */
    gaddr ringbase = U32_(P + 8);
    gaddr ringend = ringbase + (uint32_t)U16_(P + 0x2E) * 2u;
    U32_(P + 0x8C) = age;
    if (0.0f < f21) {
        float jit = F32_(P + 196);
        if (0.0f < jit) {
            uint32_t rnd = gdl_call_i4(FN_GAME_RANDOM_D, 0, 0, 0, 0) & 0x7FFFu;
            float r = (float)(int32_t)rnd;
            float one = gdl_bits_float(0x3F800000u);
            r = r * gdl_bits_float(0x38800100u) - one;
            r = one + r * jit;
            f21 = f21 * r;
        }
    }
    if (U16_(P + 0x2C) & 0xC) MatConcat3x4(GPTR(float, view + 100), GPTR(float, matrix), GPTR(float, fmat));
    nf = U32_(node + 4);
    {
        gaddr tex = U32_(P + 0x84);
        if (tex != 0) MBWriteTextureState(GPTR(MBMeshCtx, U32_(G_MB_ASM_CTX)), GPTR(MBTexture, tex), 0x8C2410C8u, U32_(tex + 28) & 1u);
    }
    {
        uint32_t cf = U16_(P + 0x2C), a1 = 4, s0g = 5;
        if (cf & 0x30) {
            if (cf & 0x20) a1 = 8;
            if (cf & 0x10) s0g = 8;
        }
        dp_combine(FN_GR_ALPHA_COMBINE_D, 3, a1, 1, 0);
        dp_combine(FN_GR_COLOR_COMBINE_D, 3, s0g, 1, 0);
        dp_call1(FN_GR_CONSTANT_COLOR_D, 0xFFFFFFFFu);
    }
    if (nf & 0x40000000u) {
        dp_call1(FN_GR_DEPTH_MASK, 0);
        gdl_call_i4(FN_GR_ALPHA_BLEND_FUNCTION, 2, 0, 4, 0);
        dp_call1(FN_GR_FOG_MODE, 0);
    } else if (nf & 0x00800000u) {
        dp_call1(FN_GR_DEPTH_MASK, 0);
        gdl_call_i4(FN_GR_ALPHA_BLEND_FUNCTION, 4, 1, 4, 0);
        dp_call1(FN_GR_FOG_MODE, 0);
    }
    if (nf & 0x80) dp_call1(FN_GR_DEPTH_MASK, 0);
    if (nf & 0x40) dp_call1(FN_GR_DEPTH_BUFFER_FUNCTION, 7);
    if (U32_(G_PSYS_DBG_FLAGS) != 0) nf |= (uint32_t)MBPsysDebugFlags();

    /* ---- retire the oldest particles ---- */
    gaddr tail = U32_(P + 116), head = U32_(P + 112);
    uint32_t agebits = U8_(P + 52), slotbits = U8_(P + 53);
    uint32_t sh_slot = (slotbits + agebits) & 31u, sh_age = agebits & 31u;
    uint32_t agemask = (1u << sh_age) - 1u; agemask &= 0xFFFFu;
    uint32_t slotmask = ((1u << (slotbits & 31u)) - 1u) & 0xFFFFu;
    uint32_t life = (uint32_t)U8_(P + 96) + U8_(P + 97);
    int32_t t0 = (int32_t)(fp + (uint32_t)U16_(P + 120) - life);
    uint32_t entry;
    if (!(t0 < 0) && head != 0) {
        gaddr seg_end;
        entry = U16_(head);
        seg_end = tail;
        if (tail < head) seg_end = ringend - 2;
        for (;;) {
            uint32_t ref = U32_(P + 24);
            if (ref != 0) { uint32_t hi = entry >> sh_slot; U8_(ref + hi) = (uint8_t)(U8_(ref + hi) - 1); }
            ref = U32_(P + 20);
            if (ref != 0) { uint32_t mid = (entry >> sh_age) & slotmask; U8_(ref + mid) = (uint8_t)(U8_(ref + mid) - 1); }
            if (head != seg_end) head += 2;
            else {
                head += 2;
                if (seg_end == tail) { head = 0; tail = ringend - 2; break; }
                head = ringbase; seg_end = tail;
            }
            entry = U16_(head);
            t0 -= (int32_t)(entry & agemask);
            if (t0 >= 0) continue;
            break;
        }
        if (head == 0) { U16_(P + 34) = 0xFFFF; U16_(P + 30) = 0xFFFF; }
        else { U16_(P + 34) = (uint16_t)(entry >> sh_slot); U16_(P + 30) = (uint16_t)(((entry >> sh_age) & slotmask)); }
    }
    U16_(P + 120) = (uint16_t)(life + (uint32_t)t0);

    /* ---- emit new particles ---- */
    {
        float fpf = (float)(double)fp;
        float acc = F32_(P + 124);
        gaddr newstart, seg_end = ringend, cur;
        if (tail < head) seg_end = head;
        float want = acc + f21 * fpf;                 /* f20: particles to emit (the accumulator plus intensity * ticks) */
        newstart = (tail == ringend - 2) ? ringbase : tail + 2;
        cur = newstart;
        if (cur == head) {                            /* the ring is full */
            U32_(P + 124) = 0;
            U16_(P + 122) = (uint16_t)(U16_(P + 122) + fp);
        } else {
            float emitted_from = want;
            if (0.0f < want) {
                do {
                    int32_t s3 = (int32_t)gdl_call_i4(U32_(P + 104), P, fmat, 0, 0);
                    if (s3 < 0) break;
                    int32_t a3 = (int32_t)gdl_call_i4(U32_(P + 100), P, fmat, 0, 0);
                    if (a3 < 0) {
                        uint32_t ref = U32_(P + 24);
                        if (ref != 0) U8_(ref + (uint32_t)a3) = (uint8_t)(U8_(ref + (uint32_t)a3) - 1);
                        break;
                    }
                    U16_(cur) = (uint16_t)(((uint32_t)s3 << sh_slot) | ((uint32_t)a3 << sh_age));
                    cur += 2;
                    want -= 1.0f;
                    if (cur == seg_end) {
                        if (seg_end != ringend) break;
                        if (head == 0) head = newstart;
                        if (head == ringbase) break;
                        cur = ringbase; seg_end = head;
                    }
                } while (0.0f < want);
            }
            if (0.0f < want) F32_(P + 124) = 0.0f; else F32_(P + 124) = want;
            if (want == emitted_from) {               /* nothing emitted */
                U16_(P + 122) = (uint16_t)(U16_(P + 122) + fp);
            } else {
                if (head == 0) head = newstart;
                U32_(P + 116) = (cur != ringbase) ? cur - 2 : ringend - 2;
                /* give the new entries (newest first) the age offset of their emission time */
                uint32_t a0c = 0;
                float fw = f21;
                gaddr t0e = cur, s6x = newstart, p;
                if (!(newstart < t0e)) s6x = ringbase - 2;
                p = t0e - 2;
                int segment = 0;
                for (;;) {
                    uint32_t s0e;
                    if (segment == 0) {
                        fw = fw - 1.0f;
                        if (p == s6x) {
                            if (s6x == newstart) break;
                            s6x = newstart; p = ringend - 2; segment = 1;
                            if (p == s6x) break;
                        }
                    }
                    s0e = 0;
                    if (fw <= 0.0f) {
                        fw = fw + f21;
                        for (;;) {
                            s0e++; a0c++;
                            if (!(fw <= 0.0f)) break;
                            if (s0e == agemask) break;
                            fw = fw + f21;
                        }
                        U16_(p) = (uint16_t)(U16_(p) | s0e);
                    }
                    p -= 2;
                    if (segment == 1) {
                        fw = fw - 1.0f;
                        if (p == s6x) break;
                    }
                }
                if (head == newstart) {
                    U16_(P + 120) = (uint16_t)a0c;
                    U16_(P + 122) = 0;
                } else {
                    uint32_t v0 = U16_(P + 122);
                    gaddr s6y = ringend;
                    gaddr s1p = p;
                    U16_(P + 122) = 0;
                    entry = U16_(s1p);
                    if (s1p < t0e) s6y = t0e;
                    v0 += fp;
                    int32_t s0e = (int32_t)(v0 - a0c);
                    if (!((int32_t)agemask < s0e)) {
                        U16_(s1p) = (uint16_t)(entry | (uint32_t)s0e);
                    } else {
                        for (;;) {
                            U16_(s1p) = (uint16_t)(entry | agemask);
                            s1p += 2;
                            if (s1p == s6y) {
                                if (s6y == t0e) {
                                    entry = 0;
                                    s0e = (int32_t)U16_(s6y);
                                    U16_(P + 122) = (uint16_t)s0e;
                                    gdl_call_i4(FN_DEBUG_PRINTF, S_DRAWPSYS_AGE_OVERFLOW, (uint32_t)s0e, 0, 0);
                                    goto age_final;
                                }
                                entry = 0; s6y = t0e; s1p = ringbase;
                            }
                            entry = U16_(s1p);
                            s0e += (int32_t)((entry & agemask) - agemask);
                            if (!((int32_t)agemask < s0e)) break;
                        }
                    age_final:
                        entry &= ~agemask;
                        U16_(s1p) = (uint16_t)(entry | (uint32_t)s0e);
                    }
                }
            }
        }
    }

    /* ---- draw the particles, newest first ---- */
    {
        uint32_t colour = 0xFFFFFFFFu;
        uint32_t chan_mask = 0;
        gaddr t1 = U32_(P + 116);
        gaddr t0d = head - 2;
        gaddr s6d = t0d;
        float f27 = (float)(int32_t)U16_(P + 122);
        float split = (float)(int32_t)U8_(P + 96);
        int clamp = 0;
        float f26, f29, f28, f31, f30, f1;
        float bound_right;      /* sp+264 */
        float bottom = (float)(int32_t)(uint32_t)S32_(G_PSYS_VP_H); /* sp+276 */
        gaddr gc, fifo;
        int32_t room;
        float size_scale;
        (void)size_scale;

        U32_(P + 112) = head;
        if (t1 < head) s6d = ringbase - 2;
        entry = U16_(t1);
        if (f27 < split) {
            key_head = -1;
            for (int r = 4; r >= 0; r--) {
                uint32_t slope_bits = U32_(P + 220 + 16u * (uint32_t)r);
                if (slope_bits == 0) key[r].value = F32_(P + 216 + 16u * (uint32_t)r);
                else {
                    key[r].base = F32_(P + 216 + 16u * (uint32_t)r);
                    key[r].slope = F32_(P + 220 + 16u * (uint32_t)r);
                    key[r].next = key_head;
                    key_head = r;
                    if (r <= 3) chan_mask |= 255u << (8u * (uint32_t)r);
                }
            }
            colour = (uint32_t)(int32_t)F32_(P + 216) | ((uint32_t)(int32_t)F32_(P + 232) << 8)
                   | ((uint32_t)(int32_t)F32_(P + 248) << 16) | ((uint32_t)(int32_t)F32_(P + 264) << 24);
        }
        f29 = F32_(P + 152);
        f1 = F32_(P + 160) / f29;
        gc = U32_(ctx + 8);
        f26 = gdl_bits_float(0x41F00000u);
        fifo = U32_(gc + 884);
        room = S32_(gc + 892);
        bound_right = (float)(int32_t)(uint32_t)S32_(G_PSYS_VP_W) + f1;
        f28 = -f1;
        f31 = f28;
        f30 = bottom + f1;
        gaddr evalfn = U32_(P + 108);

        if (head != 0) {
            for (;;) {
                uint32_t e = entry & 0xFFFFu;
                uint32_t mid = (e >> sh_age) & slotmask;
                uint32_t hi = e >> sh_slot;
                if (split <= f27) {
                    /* phase 2: the older particles use the second set of key records */
                    chan_mask = 0;
                    split = 65536.0f;
                    key_head = -1;
                    for (int r = 4; r >= 0; r--) {
                        uint32_t slope_bits = U32_(P + 228 + 16u * (uint32_t)r);
                        if (slope_bits == 0) key[r].value = F32_(P + 224 + 16u * (uint32_t)r);
                        else {
                            key[r].base = F32_(P + 224 + 16u * (uint32_t)r);
                            key[r].slope = F32_(P + 228 + 16u * (uint32_t)r);
                            key[r].next = key_head;
                            key_head = r;
                            if (r <= 3) chan_mask |= 255u << (8u * (uint32_t)r);
                        }
                    }
                    colour = (uint32_t)(int32_t)F32_(P + 224) | ((uint32_t)(int32_t)F32_(P + 240) << 8)
                           | ((uint32_t)(int32_t)F32_(P + 256) << 16) | ((uint32_t)(int32_t)F32_(P + 272) << 24);
                }
                {
                    gdl_guest_regs rr = { { P, fpos, U32_(P + 12) + 12u * mid, U32_(P + 16) + 12u * hi } };
                    rr.stack[0] = gdl_fbits(f27);
                    rr.stack_words = 1;
                    gdl_guest_call(evalfn, &rr);
                }
                {
                    float x = F32_(fpos), y = F32_(fpos + 4), z = F32_(fpos + 8);
                    float X = y * m[3]; X = X + x * m[0]; X = X + z * m[6]; X = X + m[9];
                    float Y = y * m[4]; Y = Y + x * m[1]; Y = Y + z * m[7]; Y = Y + m[10];
                    float Z = y * m[5]; Z = Z + x * m[2]; Z = Z + z * m[8]; Z = Z + m[11];

                    if (Z < f26) {
                        if (Z < gdl_bits_float(0x41200000u)) goto skip;
                        f26 = gdl_bits_float(0x40A00000u) + Z * gdl_bits_float(0x3F000000u);
                        if (f26 < f29) {
                            float g = F32_(P + 160) / f26;
                            float fw = (float)(int32_t)(uint32_t)S32_(G_PSYS_VP_W) + g;
                            f29 = f26;
                            f28 = -g;
                            bound_right = fw;
                            f31 = f28;
                            if (!(g <= gdl_bits_float(0x42C80000u))) clamp = 1;
                            f30 = (float)(int32_t)(uint32_t)S32_(G_PSYS_VP_H) + g;
                        }
                    }
                    float oow = gdl_bits_float(0x3F800000u) / Z;
                    float cx = F32_(view + 288), cy = F32_(view + 292);
                    X = cx + X * oow;
                    Y = cy + Y * oow;
                    if (X < f28) goto skip;
                    if (bound_right < X) goto skip;
                    if (f30 < Y) goto skip;
                    if (Y < f31) goto skip;

                    /* animate the key records of this particle */
                    if (chan_mask != 0) {
                        colour &= ~chan_mask;
                        int k = key_head;
                        while (k >= 0 && k <= 3) {
                            float v = key[k].base + key[k].slope * f27;
                            colour |= (uint32_t)(int32_t)v << (8u * (uint32_t)k);
                            k = key[k].next;
                        }
                        for (; k >= 0; k = key[k].next) key[k].value = key[k].base + key[k].slope * f27;
                    } else {
                        for (int k = key_head; k >= 0; k = key[k].next) key[k].value = key[k].base + key[k].slope * f27;
                    }

                    float size = oow * key[4].value;
                    float f21q = X - size;       /* left */
                    float f20q = X + size;       /* right */
                    float f24q = Y + size;       /* top */
                    float f22q = Y - size;       /* bottom */
                    if (clamp) {
                        float lo = gdl_bits_float(0xC2C80000u);
                        if (f21q < lo) {
                            f21q = lo;
                            if (f20q < 0.0f) goto skip;
                            X = (f20q + f21q) * gdl_bits_float(0x3F000000u);
                        }
                        if (right100 < f20q) {
                            if (0.0f < f21q) { f20q = right100; goto skip; }
                            f20q = right100;
                            X = (f21q + f20q) * gdl_bits_float(0x3F000000u);
                        }
                        if (f22q < lo) {
                            if (f22q < 0.0f) goto skip;
                            f22q = lo;
                        }
                        if (bottom100 < f24q) {
                            if (bottom < f22q) goto skip;
                            f24q = bottom100;
                        }
                    }
                    room -= 76;
                    if (room < 0) {
                        U32_(gc + 884) = fifo;
                        U32_(gc + 892) = (uint32_t)(room + 76);
                        gdl_call_i4(FN_GR_MAKE_ROOM_D, 76, S_DRAWPSYS_ROOM_FILE, 483, 0);
                        room = (int32_t)U32_(gc + 892) - 76;
                        fifo = U32_(gc + 884);
                    }
                    U32_(fifo) = 0x1000ACCBu;
                    F32_(fifo + 4) = f20q; F32_(fifo + 8) = f24q; U32_(fifo + 12) = colour; F32_(fifo + 16) = oow;
                    F32_(fifo + 20) = gdl_bits_float(0x43C00000u); U32_(fifo + 24) = 0;
                    F32_(fifo + 28) = X; F32_(fifo + 32) = f22q; U32_(fifo + 36) = colour; F32_(fifo + 40) = oow;
                    F32_(fifo + 44) = gdl_bits_float(0x43000000u); F32_(fifo + 48) = gdl_bits_float(0x44000000u);
                    F32_(fifo + 52) = f21q; F32_(fifo + 56) = f24q; U32_(fifo + 60) = colour; F32_(fifo + 64) = oow;
                    F32_(fifo + 68) = gdl_bits_float(0xC3000000u); U32_(fifo + 72) = 0;
                    fifo += 76;
                }
            skip:
                t1 -= 2;
                if (t1 == s6d) {
                    if (t1 == t0d) break;
                    s6d = t0d;
                    t1 = ringend - 2;
                }
                f27 = f27 + (float)(int32_t)(entry & agemask & 0xFFFFu);
                entry = U16_(t1);
            }
        }
        U32_(gc + 884) = fifo;
        U32_(gc + 892) = (uint32_t)room;
        F32_(P + 152) = f26;
        if (nf & 0x408000C0u) {
            gdl_call_i4(FN_GR_ALPHA_BLEND_FUNCTION, 1, 5, 4, 0);
            dp_call1(FN_GR_FOG_MODE, U32_(G_FOG_SAVED));
            dp_call1(FN_GR_DEPTH_MASK, 1);
            dp_call1(FN_GR_DEPTH_BUFFER_FUNCTION, U32_(U32_(G_VIEW_PTR) + 208));
        }
    }

done:
    gdl_guest_frame_release();
    return 0;
}
