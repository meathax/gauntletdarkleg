/* MB renderer, mesh drawing: the C polygon clipper.  The clipped mesh walkers keep the transformed vertices of a
 * strip in a ring of 64-byte records (the vertex ring, G_MESH_RING_PTR) and hand each triangle to the clipper
 * (MBMeshClipTriangle, whose address the walkers read from 0x80157E80).  The clipper cuts the triangle with the five
 * view planes, makes new vertices on the planes (MBMeshClipEdge) and logs what it does into a ring of (tag, value)
 * word pairs at 0x80254A40 (a debug trace that nothing reads). */
#include "gdl_fp.h"
#include "mb_draw.h"
#include "gdl_guest_fp_ops.h" /* every FP instruction is reported at its raw PC (precise FP traps) */

#define U32(a) GVAR(uint32_t, (a))
#define F32(a) GVAR(float, (a))

#define G_CLIP_TRACE_POS 0x80157E8Cu  /* s32: next entry of the trace ring */
#define CLIP_TRACE_BASE 0x80254A40u   /* trace ring: 997 entries of (tag, value), 8 bytes each */
#define CLIP_TRACE_ENTRIES 997
#define CLIP_TRACE_END 0x20u          /* tag of the end marker kept behind the newest entry */

/* Vertex record of the ring (0x40 bytes): +0x10/+0x14/+0x18 clip-space x, y, z; +0x20 outcode; +0x24..+0x34 the
 * five interpolated words (uv and shade). */
#define RING_PTR() U32(G_MESH_RING_PTR)

/* Append (tag, value) to the trace ring and keep an end marker behind it.  (The original writes the marker first
 * and the entry over it; only the marker behind the newest entry is ever visible.) */
static void trace_put(uint32_t tag, uint32_t value)
{
    int32_t i = (int32_t)U32(G_CLIP_TRACE_POS);
    gaddr e = CLIP_TRACE_BASE + ((uint32_t)i << 3);

    U32(e) = tag;
    U32(e + 4) = value;
    U32(G_CLIP_TRACE_POS) = (uint32_t)(i + 1);
    if (i + 1 >= CLIP_TRACE_ENTRIES)
        U32(G_CLIP_TRACE_POS) = 0;
}

static void trace_end(void)
{
    gaddr e = CLIP_TRACE_BASE + (U32(G_CLIP_TRACE_POS) << 3);

    U32(e) = CLIP_TRACE_END;
    U32(e + 4) = 0;
}

/* An entry of the trace: the pair, then the end marker behind it. */
static void trace(uint32_t tag, uint32_t value)
{
    trace_put(tag, value);
    trace_end();
}

/* 0x800BA1C0
 * Make the vertex where the edge from ring record `a` to ring record `b` crosses clip plane `plane` (0 near,
 * 1 right, 2 left, 3 top, 4 bottom; any other value gives t = 1) and store it in record `dst`: position, outcode
 * and the five interpolated words are t * b + (1 - t) * a.  The first argument is not used.  Everything it
 * computes goes to the trace ring. */
void MBMeshClipEdge(uint32_t unused, uint32_t dst, uint32_t a, uint32_t b, uint32_t plane)
{
    gaddr view;
    float num, den, t, omt, x, y, z;
    gaddr ra, rb, rd;
    uint32_t code;

    (void)unused;
    trace(0, dst);
    trace(1, b);
    trace(2, a);
    trace(3, plane);
    switch (plane) {
    case 0:
        view = U32(G_MB_CUR_VIEW);
        ra = RING_PTR() + (a << 6);
        num = gfp_sub(F32(view + 0x5C), F32(ra + 0x18), 0x800BA2F8u);
        rb = RING_PTR() + (b << 6);
        den = gfp_sub(F32(rb + 0x18), F32(ra + 0x18), 0x800BA308u);
        break;
    case 1: /* planes 1 and 3 share the tail of the code (b's term and the difference), 2 and 4 too */
        ra = RING_PTR() + (a << 6);
        num = gfp_sub(F32(ra + 0x10), F32(ra + 0x18), 0x800BA32Cu);
        rb = RING_PTR() + (b << 6);
        den = gfp_sub(num, gfp_sub(F32(rb + 0x10), F32(rb + 0x18), 0x800BA398u), 0x800BA3A0u);
        break;
    case 2:
        ra = RING_PTR() + (a << 6);
        num = gfp_add(F32(ra + 0x10), F32(ra + 0x18), 0x800BA35Cu);
        rb = RING_PTR() + (b << 6);
        den = gfp_sub(num, gfp_add(F32(rb + 0x10), F32(rb + 0x18), 0x800BA3D0u), 0x800BA3D8u);
        break;
    case 3:
        ra = RING_PTR() + (a << 6);
        num = gfp_sub(F32(ra + 0x14), F32(ra + 0x18), 0x800BA38Cu);
        rb = RING_PTR() + (b << 6);
        den = gfp_sub(num, gfp_sub(F32(rb + 0x14), F32(rb + 0x18), 0x800BA398u), 0x800BA3A0u);
        break;
    case 4:
        ra = RING_PTR() + (a << 6);
        num = gfp_add(F32(ra + 0x14), F32(ra + 0x18), 0x800BA3C4u);
        rb = RING_PTR() + (b << 6);
        den = gfp_sub(num, gfp_add(F32(rb + 0x14), F32(rb + 0x18), 0x800BA3D0u), 0x800BA3D8u);
        break;
    default:
        num = 1.0f;
        den = 1.0f;
        break;
    }
    t = 1.0f;
    if (!gfp_eq(den, 0.0f, 0x800BA3F4u))
        t = gfp_div(num, den, 0x800BA3FCu);
    rb = RING_PTR() + (b << 6);
    ra = RING_PTR() + (a << 6);
    rd = RING_PTR() + (dst << 6);
    omt = gfp_sub(1.0f, t, 0x800BA428u);
    {
        /* The original's order: the five words (omt * a, then t * b + that), with the products of x, y, z in between,
         * and trace entry 4 begun among them: the position is advanced before the fourth word, the tag is written
         * before the last MADD.S (z), the value after it. */
        float ax = F32(ra + 0x10), bx = F32(rb + 0x10), ay = F32(ra + 0x14), by = F32(rb + 0x14);
        float az = F32(ra + 0x18), bz = F32(rb + 0x18), px, py, pz, p;
        int32_t pos;
        gaddr e;

        p = gfp_mul(omt, F32(ra + 0x24), 0x800BA440u);
        F32(rd + 0x24) = gfp_madd(t, F32(rb + 0x24), p, 0x800BA450u);
        p = gfp_mul(omt, F32(ra + 0x28), 0x800BA45Cu);
        px = gfp_mul(omt, ax, 0x800BA46Cu);
        F32(rd + 0x28) = gfp_madd(t, F32(rb + 0x28), p, 0x800BA470u);
        p = gfp_mul(omt, F32(ra + 0x2C), 0x800BA480u);
        py = gfp_mul(omt, ay, 0x800BA490u);
        F32(rd + 0x2C) = gfp_madd(t, F32(rb + 0x2C), p, 0x800BA494u);
        p = gfp_mul(omt, F32(ra + 0x30), 0x800BA4A4u);
        pos = (int32_t)U32(G_CLIP_TRACE_POS);
        U32(G_CLIP_TRACE_POS) = (uint32_t)(pos + 1);
        pz = gfp_mul(omt, az, 0x800BA4B4u);
        F32(rd + 0x30) = gfp_madd(t, F32(rb + 0x30), p, 0x800BA4B8u);
        p = gfp_mul(omt, F32(ra + 0x34), 0x800BA4C8u);
        x = gfp_madd(t, bx, px, 0x800BA4CCu);
        y = gfp_madd(t, by, py, 0x800BA4D4u);
        F32(rd + 0x34) = gfp_madd(t, F32(rb + 0x34), p, 0x800BA4D8u);
        e = CLIP_TRACE_BASE + ((uint32_t)pos << 3);
        U32(e) = 4;
        z = gfp_madd(t, bz, pz, 0x800BA4F8u);
        U32(e + 4) = gdl_fbits(t);
        if (pos + 1 >= CLIP_TRACE_ENTRIES)
            U32(G_CLIP_TRACE_POS) = 0;
        trace_end();
        trace(5, gdl_fbits(omt));
        trace(6, gdl_fbits(bx));
        trace(7, gdl_fbits(x));
        trace(8, gdl_fbits(ax));
        trace(9, gdl_fbits(by));
        trace(10, gdl_fbits(y));
        trace(11, gdl_fbits(ay));
        trace(12, gdl_fbits(bz));
        trace(13, gdl_fbits(z));
        trace_put(14, U32(RING_PTR() + (a << 6) + 0x18));
    }
    {
        /* the outcode; the end marker of entry 14 is written between the second and third compares */
        float nz;

        code = 2;
        if (gfp_le(x, z, 0x800BA79Cu))
            code = 0;
        nz = gfp_neg(z);
        if (gfp_lt(x, nz, 0x800BA7ACu))
            code |= MB_MESH_OUT_LEFT;
        trace_end();
        if (gfp_lt(z, y, 0x800BA7C8u))
            code |= MB_MESH_OUT_TOP;
        if (gfp_lt(y, nz, 0x800BA7D4u))
            code |= MB_MESH_OUT_BOTTOM;
        if (gfp_lt(z, F32(U32(G_MB_CUR_VIEW) + 0x5C), 0x800BA7ECu))
            code |= MB_MESH_OUT_NEAR;
    }
    rd = RING_PTR() + (dst << 6);
    F32(rd + 0x10) = x;
    F32(rd + 0x14) = y;
    F32(rd + 0x18) = z;
    U32(rd + 0x20) = code;
}

/* ---- the clipper ---- */
#define G_MESH_BLOCK_4C 0x8021D24Cu /* gaddr: the clipper index lists: two lists of 16 ring indices, ends marked by 0xFFFFFFFF */
#define G_CLIP_CUR 0x8021D244u      /* s32: where the list being clipped starts (0 or 16) */
#define G_CLIP_OUT 0x8021D250u      /* s32: where the output list starts (16 or 0) */
#define LIST_END 0xFFFFFFFFu
#define LIST(i) U32(U32(G_MESH_BLOCK_4C) + ((uint32_t)(i) << 2))
#define RING_REC(r) (RING_PTR() + ((uint32_t)(r) << 6))
#define REC_OUTCODE(r) U32(RING_REC(r) + 0x20)
#define STR_CLIP_FIFO_FILE 0x80135880u

/* Fill the ring record of a vertex from the position cache entry of its slot (record +4) and the texture
 * coordinates (s, t) with the animation terms of the mesh: x, y, z, outcode, 1/w, then the words that
 * MBMeshClipTriangle sends (+0x24, +0x28 the animated coordinates; +0x2C, +0x30 the same again, the shade pair or the
 * raw coordinates, by mesh mode).  The record is marked as filled. */
static void clip_fill(const MBMeshCtx *c, gaddr rec, uint32_t w_bits, float s, float t, uint32_t pc)
{
    gaddr pos = U32(G_MESH_POS_CACHE) + (U32(rec + 4) << 5);
    float u, v;
    int32_t mode;

    U32(rec + 0x10) = U32(pos + 0x0C);
    U32(rec + 0x14) = U32(pos + 0x10);
    U32(rec + 0x18) = U32(pos + 0x14);
    U32(rec + 0x20) = U32(pos + 0x18);
    U32(rec + 0x1C) = w_bits;
    u = gfp_madd(s, c->uv_scale_s, c->uv_ofs_s, pc);        /* pc: the first MADD.S of the inlined copy */
    v = gfp_madd(t, c->uv_scale_t, c->uv_ofs_t, pc + 8u);
    mode = (int32_t)c->mode;
    if (mode == 3) {
        F32(rec + 0x24) = u;
        F32(rec + 0x28) = v;
        F32(rec + 0x2C) = u;
        F32(rec + 0x30) = v;
    } else if (mode < 4) {
        if (mode >= 0) {
            gaddr shade = U32(G_MESH_SHADE_CACHE) + (U32(rec + 0x0C) << 3);

            F32(rec + 0x24) = u;
            F32(rec + 0x28) = v;
            U32(rec + 0x2C) = U32(shade);
            U32(rec + 0x30) = U32(shade + 4);
        }
    } else if (mode == 4) {
        F32(rec + 0x24) = u;
        F32(rec + 0x28) = v;
        F32(rec + 0x2C) = s;
        F32(rec + 0x30) = t;
    }
    U32(rec) = 1;
}

/* The four trace entries of a vertex: its list entry and its clip-space x, y, z. */
static void trace_vertex(uint32_t tag, uint32_t index, gaddr rec)
{
    trace(tag, index);
    trace(tag + 1, U32(rec + 0x10));
    trace(tag + 2, U32(rec + 0x14));
    trace(tag + 3, U32(rec + 0x18));
}

/* The texture coordinate pair of a ring record (its uv slot, record +8). */
static gaddr uv_pair(gaddr rec) { return U32(G_MESH_UV_CACHE) + (U32(rec + 8) << 3); }

/* Fill an old ring record (the first two vertices of the triangle) unless an earlier triangle did it. */
static void clip_fill_old(const MBMeshCtx *c, gaddr rec, uint32_t pc)
{
    if (U32(rec) == 0) {
        gaddr uv = uv_pair(rec);

        clip_fill(c, rec, U32(U32(G_MESH_POS_CACHE) + (U32(rec + 4) << 5) + 8), F32(uv), F32(uv + 4), pc);
    }
}

/* 0x800BA818
 * The C polygon clipper, called by the clipped walkers for a triangle that is not wholly inside (the clipper
 * pointer at 0x80157E80 holds this address when the C walkers are installed by 0x800B00AC).  The triangle is the
 * last three vertices of the ring.  Their records are filled from the caches if that was not done yet (the new
 * vertex always), then the polygon is cut with each of the five planes in c->outside in turn: the run of vertices
 * outside the plane is replaced by the two points where the edges of the polygon cross it (MBMeshClipEdge) and the
 * polygon is rebuilt in the other index list.  A polygon with every vertex outside a plane is dropped.  What is
 * left is sent to the FIFO as a packet of 6 (mode 0) or 7 words per vertex. */
void MBMeshClipTriangle(MBMeshCtx *c)
{
    GDL_SAVED_OWN(0x40FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 fp (saved_width_own.py) */
    gaddr gc = c->gc;
    uint32_t ring_index = c->ring_index, hdr, bytes, bit, plane, next, count, k, r, p;
    int32_t cur, out, a, n, in, o;
    gaddr rec, view, fifo;

    U32(G_CLIP_TRACE_POS) = 0;
    LIST(0) = (ring_index - 2) & 3;
    LIST(1) = (ring_index - 1) & 3;
    LIST(3) = LIST_END;
    LIST(2) = ring_index;
    rec = RING_REC(LIST(0));
    clip_fill_old(c, rec, 0x800BA924u);
    trace_vertex(0x0F, LIST(0), rec);
    rec = RING_REC(LIST(1));
    clip_fill_old(c, rec, 0x800BAB58u);
    trace_vertex(0x13, LIST(1), rec);
    rec = RING_REC(LIST(2)); /* the new vertex: w and texture coordinates come from the context */
    clip_fill(c, rec, gdl_fbits(c->w), c->u_raw, c->v_raw, 0x800BAD6Cu);
    trace_vertex(0x17, LIST(2), rec);
    next = 4;
    count = 3;
    U32(G_CLIP_CUR) = 0;
    U32(G_CLIP_OUT) = 0x10;
    trace_end();
    for (bit = 1, plane = 0; bit < 31; bit <<= 1, plane++) {
        if (!(c->outside & bit))
            continue;
        cur = (int32_t)U32(G_CLIP_CUR);
        for (k = (uint32_t)cur;; k++) { /* a vertex inside the plane; none: the polygon is dropped */
            r = LIST(k);
            if (r == LIST_END)
                return;
            if (!(REC_OUTCODE(r) & bit))
                break;
        }
        for (a = cur;; a++) { /* the first vertex outside */
            r = LIST(a);
            if (r == LIST_END || (REC_OUTCODE(r) & bit))
                break;
        }
        if (LIST(a) == LIST_END)
            continue; /* none outside: this plane cuts nothing */
        for (n = a + 1;; n = a + 1) { /* the end of the outside run: the next vertex inside, round the list */
            if (LIST(n) == LIST_END)
                n = cur;
            r = LIST(n);
            if (!(REC_OUTCODE(r) & bit))
                break;
            a = n;
        }
        in = n;
        o = (int32_t)U32(G_CLIP_OUT);
        LIST(o) = next;
        o++;
        trace(0x1B, LIST(a));
        trace(0x1C, LIST(in));
        count = 3;
        MBMeshClipEdge(gdl_guest(c), next, LIST(a), LIST(in), plane);
        next++;
        for (;;) { /* copy the vertices inside, up to the next vertex outside */
            LIST(o) = LIST(in);
            o++;
            trace(0x1F, LIST(in));
            n = in + 1;
            if (LIST(n) == LIST_END)
                n = cur;
            r = LIST(n);
            if (REC_OUTCODE(r) & bit)
                break;
            in = n;
            count++;
        }
        LIST(o) = next;
        o++;
        trace(0x1D, LIST(n));
        trace(0x1E, LIST(in));
        MBMeshClipEdge(gdl_guest(c), next, LIST(n), LIST(in), plane);
        LIST(o) = LIST_END;
        next++;
        out = (int32_t)U32(G_CLIP_OUT);
        U32(G_CLIP_CUR) = (uint32_t)out;
        U32(G_CLIP_OUT) = (uint32_t)out ^ 0x10u;
    }
    MBMeshHookNop0();
    hdr = (count << 6) | 0xC0A00Bu;
    if (c->hdr_fc & 0x01000000u)
        hdr |= 0x01000000u;
    bytes = c->mode == 0 ? count * 24 + 4 : count * 28 + 4;
    hdr |= c->mode == 0 ? 0x800u : 0x20000u;
    if ((int32_t)U32(gc + 0x37C) < (int32_t)bytes)
        gdl_call_i4(FN_GR_MAKE_ROOM, bytes, STR_CLIP_FIFO_FILE, 0, 0);
    fifo = U32(gc + 0x374);
    U32(fifo) = hdr;
    fifo += 4;
    bytes = 4;
    for (k = U32(G_CLIP_CUR); (int32_t)k < (int32_t)(U32(G_CLIP_CUR) + count); k++) {
        float inv = gdl_bits_float(0x477FFF00u), x, y, w, sx, sy;

        r = LIST(k);
        rec = RING_REC(r);
        if (c->mode == 0) { /* 0x800BB4F4: x is stored between the two screen MADD.S, w formed after the y store */
            if (!gfp_eq(F32(rec + 0x18), 0.0f, 0x800BB520u))
                inv = gfp_div(1.0f, F32(rec + 0x18), 0x800BB528u);
            view = U32(G_MB_CUR_VIEW);
            x = gfp_mul(F32(rec + 0x10), inv, 0x800BB538u);
            y = gfp_mul(F32(rec + 0x14), inv, 0x800BB548u);
            F32(fifo) = gfp_madd(x, F32(view + 0x12C), F32(view + 0x120), 0x800BB54Cu);
            sy = gfp_madd(y, F32(view + 0x130), F32(view + 0x124), 0x800BB560u);
            F32(fifo + 4) = sy;
            w = gfp_mul(inv, F32(view + 0x134), 0x800BB56Cu);
            rec = RING_REC(r);
            U32(fifo + 8) = U32(rec + 0x34);
            F32(fifo + 12) = w;
            F32(fifo + 16) = gfp_mul(F32(rec + 0x24), w, 0x800BB584u);
            F32(fifo + 20) = gfp_mul(F32(rec + 0x28), w, 0x800BB590u);
            fifo += 24;
            bytes += 24;
        } else { /* 0x800BB39C */
            if (!gfp_eq(F32(rec + 0x18), 0.0f, 0x800BB3C8u))
                inv = gfp_div(1.0f, F32(rec + 0x18), 0x800BB3D0u);
            view = U32(G_MB_CUR_VIEW);
            x = gfp_mul(F32(rec + 0x10), inv, 0x800BB3E0u);
            y = gfp_mul(F32(rec + 0x14), inv, 0x800BB3ECu);
            w = gfp_mul(inv, F32(view + 0x134), 0x800BB3FCu);
            sx = gfp_madd(x, F32(view + 0x12C), F32(view + 0x120), 0x800BB404u);
            sy = gfp_madd(y, F32(view + 0x130), F32(view + 0x124), 0x800BB408u);
            F32(fifo) = sx;
            F32(fifo + 4) = sy;
            F32(fifo + 8) = w;
            rec = RING_REC(r);
            F32(fifo + 12) = gfp_mul(F32(rec + 0x24), w, 0x800BB424u);
            F32(fifo + 16) = gfp_mul(F32(rec + 0x28), w, 0x800BB430u);
            F32(fifo + 20) = gfp_mul(F32(rec + 0x2C), w, 0x800BB43Cu);
            F32(fifo + 24) = gfp_mul(F32(rec + 0x30), w, 0x800BB448u);
            fifo += 28;
            bytes += 28;
        }
    }
    p = U32(gc + 0x37C);
    U32(gc + 0x374) = fifo;
    U32(gc + 0x37C) = p - bytes;
    MBMeshHookNop1();
}
