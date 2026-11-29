/* MB renderer, mesh drawing: texture state of the mesh path.  A texture change writes the Voodoo texture
 * registers (textureMode, tLOD, texBaseAddr, and the NCC table of a palette texture) straight into the command
 * FIFO as register packets, then sets the texture animation offset and scale from the texture's animation
 * record.  The two-texture changes of the multi-texture meshes write both TMUs. */
#include "gdl_fp.h"
#include "mb_draw.h"
#include "gdl_guest_fp_ops.h" /* every FP instruction is reported at its raw PC (precise FP traps) */

#define U16(a) GVAR(uint16_t, (a))
#define U32(a) GVAR(uint32_t, (a))
#define GC_FIFO_PTR 0x374u
#define GC_FIFO_ROOM 0x37Cu

#define G_TEX_MODE_BITS 0x80157E88u /* u32: bits or-ed into every textureMode word written (the TMU select bits) */
#define FN_GR_TEX_COMBINE_FE798 0x800FE798u /* Glide calls of the C path's special texture: (3, 8, 1, 2, 0) */
#define FN_GR_TEX_COMBINE_FF360 0x800FF360u /* (3, 4, 1, 2, 0) */
#define FN_GR_TEX_COMBINE_FF668 0x800FF668u /* (-1) */

#define CTXA(c) gdl_guest(c)

/* The FIFO room check of these writers is a signed compare (the others use unsigned). */
static void fifo_room_signed(gaddr gc, int32_t bytes)
{
    if ((int32_t)U32(gc + GC_FIFO_ROOM) < bytes)
        gdl_call_i4(FN_GR_MAKE_ROOM, (uint32_t)bytes, STR_MESH_FIFO_FILE, 0, 0);
}

/* Texture animation of the context the C path keeps at G_MB_ASM_CTX: a texture flagged animated (flag 0x20) takes
 * its offset and scale from the animation record of its slot; the offset is divided by the size class of the
 * texture (tLOD bits 20..22: 2 and 3 halve, 4 and 5 quarter, 6 and 7 eighth the s or t offset).  Any other
 * texture resets them to 0, 0, 1, 1.  Without an animation table nothing is written.  Inlined twice: `pc` is the
 * first MUL.S of the copy (precise FP); the size-class divide of s is at +0x98, of t at +0xE8. */
static void uv_animation(const MBTexture *tex, uint32_t pc)
{
    MBMeshCtx *g = GPTR(MBMeshCtx, GVAR(gaddr, G_MB_ASM_CTX));
    const float *rec;
    uint32_t sel;

    if (g->uv_anim == 0)
        return;
    if (!(tex->flags & 0x20)) {
        g->uv_ofs_s = 0.0f;
        g->uv_ofs_t = 0.0f;
        g->uv_scale_s = 1.0f;
        g->uv_scale_t = 1.0f;
        return;
    }
    rec = GPTR(float, g->uv_anim + ((uint32_t)tex->uv_anim_slot << 4));
    g->uv_ofs_s = gfp_mul(rec[1], 256.0f, pc);
    g->uv_ofs_t = gfp_mul(rec[3], 256.0f, pc + 0x0Cu);
    g->uv_scale_s = rec[0];
    g->uv_scale_t = rec[2];
    sel = (tex->tlod >> 20) & 7;
    switch (sel) {
    case 2: g->uv_ofs_s = gfp_mul(g->uv_ofs_s, 0.5f, pc + 0x98u); break;
    case 3: g->uv_ofs_t = gfp_mul(g->uv_ofs_t, 0.5f, pc + 0xE8u); break;
    case 4: g->uv_ofs_s = gfp_mul(g->uv_ofs_s, 0.25f, pc + 0x98u); break;
    case 5: g->uv_ofs_t = gfp_mul(g->uv_ofs_t, 0.25f, pc + 0xE8u); break;
    case 6: g->uv_ofs_s = gfp_mul(g->uv_ofs_s, 0.125f, pc + 0x98u); break;
    case 7: g->uv_ofs_t = gfp_mul(g->uv_ofs_t, 0.125f, pc + 0xE8u); break;
    default: break;
    }
}

/* 0x800B9630
 * Write the register packet that binds one texture to a TMU: textureMode (with `mode_bits` or-ed in), tLOD and
 * texBaseAddr, the NCC table packet for a palette texture, and for TMU 1 (`tmu1`) a trailing two-word packet.
 * tmu1 moves the packet headers to the second TMU (+0x1000). */
void MBWriteTextureState(MBMeshCtx *c, const MBTexture *tex, uint32_t mode_bits, uint32_t tmu1)
{
    GDL_SAVED_OWN(0x003F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 (saved_width_own.py) */
    gaddr gc = c->gc;
    uint32_t tmu = tmu1 << 12;
    uint32_t tlod = (tex->tlod & 0xFFFC0FFFu) | c->tlod_bits;
    uint32_t mode = mode_bits | ((tex->texture_mode & 0xFE0u) | GVAR(uint32_t, G_TEX_MODE_BITS));
    gaddr p;
    uint32_t used = 0x10;

    fifo_room_signed(gc, 0x4C);
    p = U32(gc + GC_FIFO_PTR);
    U32(p) = c->hdr_188 + tmu;
    U32(p + 4) = mode;
    U32(p + 8) = tlod;
    U32(p + 0xC) = tex->tex_base_addr;
    if ((tex->texture_mode & 0x700) == 0x100) {
        U32(p + 0x10) = c->hdr_190 + tmu;
        for (int i = 0; i < 12; i++)
            U32(p + 0x14 + 4 * (uint32_t)i) = tex->ncc[i];
        used = 0x44;
    }
    p += used;
    U32(gc + GC_FIFO_PTR) = p;
    U32(gc + GC_FIFO_ROOM) = U32(gc + GC_FIFO_ROOM) - used;
    if (tmu != 0) {
        U32(p) = 0x9604;
        U32(p + 4) = 0x80000009u;
        U32(gc + GC_FIFO_PTR) = p + 8;
        U32(gc + GC_FIFO_ROOM) = U32(gc + GC_FIFO_ROOM) - 8;
    }
    uv_animation(tex, 0x800B97D0u);
}

/* 0x800B98FC
 * The same for both TMUs at once: texture `a` goes to the first, `b` to the second, with its own mode bits
 * (`mode_bits_a`, `mode_bits_b`); an NCC table follows each palette texture. */
void MBWriteTextureState2(MBMeshCtx *c, const MBTexture *a, uint32_t mode_bits_a, const MBTexture *b, uint32_t mode_bits_b)
{
    GDL_SAVED_OWN(0x00FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 (saved_width_own.py) */
    gaddr gc = c->gc;
    uint32_t extra = GVAR(uint32_t, G_TEX_MODE_BITS);
    uint32_t mode_b = mode_bits_b | ((b->texture_mode & 0xFE0u) | extra);
    uint32_t tlod_a = (a->tlod & 0xFFFC0FFFu) | c->tlod_bits;
    uint32_t tlod_b = (b->tlod & 0xFFFC0FFFu) | c->tlod_bits;
    uint32_t mode_a = mode_bits_a | ((a->texture_mode & 0xFE0u) | extra);
    gaddr p;
    uint32_t used = 0x20;

    fifo_room_signed(gc, 0x90);
    p = U32(gc + GC_FIFO_PTR);
    U32(p) = c->hdr_188;
    U32(p + 4) = mode_a;
    U32(p + 8) = tlod_a;
    U32(p + 0xC) = a->tex_base_addr;
    U32(p + 0x14) = mode_b;
    U32(p + 0x18) = tlod_b;
    U32(p + 0x10) = c->hdr_18c;
    U32(p + 0x1C) = b->tex_base_addr;
    if ((a->texture_mode & 0x700) == 0x100) {
        U32(p + 0x20) = c->hdr_190;
        for (int i = 0; i < 12; i++)
            U32(p + 0x24 + 4 * (uint32_t)i) = a->ncc[i];
        used = 0x54;
    }
    p += used;
    U32(gc + GC_FIFO_PTR) = p;
    U32(gc + GC_FIFO_ROOM) = U32(gc + GC_FIFO_ROOM) - used;
    if ((b->texture_mode & 0x700) == 0x100) {
        U32(p) = c->hdr_194;
        for (int i = 0; i < 12; i++)
            U32(p + 4 + 4 * (uint32_t)i) = b->ncc[i];
        U32(gc + GC_FIFO_PTR) = p + 0x34;
        U32(gc + GC_FIFO_ROOM) = U32(gc + GC_FIFO_ROOM) - 0x34;
    }
    uv_animation(a, 0x800B9B34u);
}

/* 0x800B9C68
 * Bind a texture for the C path: the mesh writer with the context's mode bits, and for a texture flagged 0x10
 * (special combine) three Glide calls that set its combine state. */
void MBBindTextureCPath(MBTexture *tex)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    MBMeshCtx *g = GPTR(MBMeshCtx, GVAR(gaddr, G_MB_ASM_CTX));
    gaddr frame = gdl_guest_frame(0x20);
    gdl_guest_regs r;

    MBWriteTextureState(g, tex, g->tmode_bits_a, tex->tmem_addr & 1);
    if (tex->flags & 0x10) {
        r = (gdl_guest_regs){ { 3, 8, 1, 2 } };
        r.stack[0] = 0;
        r.stack_words = 1;
        gdl_guest_call(FN_GR_TEX_COMBINE_FE798, &r);
        r = (gdl_guest_regs){ { 3, 4, 1, 2 } };
        r.stack[0] = 0;
        r.stack_words = 1;
        gdl_guest_call(FN_GR_TEX_COMBINE_FF360, &r);
        r = (gdl_guest_regs){ { 0xFFFFFFFFu } };
        r.stack_words = 0;
        gdl_guest_call(FN_GR_TEX_COMBINE_FF668, &r);
    }
    (void)frame;
    gdl_guest_frame_release();
}

/* The record of a model texture named by a texture override selector (model << 16 | index). */
static MBTexture *override_texture(const MBMeshCtx *c)
{
    uint32_t sel = c->tex_override_sel;
    gaddr models = GVAR(gaddr, G_MB_MODEL_TEXTURES + (sel >> 16) * 4);

    return GPTR(MBTexture, models + (sel & 0xFFFF) * 0x50);
}

/* 0x800B9CE8
 * Float stream texture change: the index is the command's top three bytes.  A node texture override (+0xA8 not
 * below -1) replaces the stream's texture when the index matches it.  The bind is skipped when the record is
 * the one bound last. */
void MBMeshTexChange(MBMeshCtx *c)
{
    uint32_t index;
    gaddr rec;

    if ((int32_t)c->tex_override < -1)
        return;
    index = GVAR(uint32_t, c->cmd - 4) >> 8;
    c->tex_index = index;
    if (index == (uint32_t)c->tex_override)
        rec = gdl_guest(override_texture(c));
    else
        rec = c->tex_table + index * 0x50;
    c->cur_tex = rec;
    if (rec != GVAR(gaddr, G_MB_CUR_TEXTURE)) {
        uint32_t bits = c->mode ? c->tmode_bits_b : c->tmode_bits_a;
        const MBTexture *t = GPTR(MBTexture, c->cur_tex);

        MBWriteTextureState(c, t, bits, t->tmem_addr & 1);
    }
}

/* 0x800B9DAC
 * Indexed stream texture change: the index is a u16 of aux stream A.  An override of -4 whose texture is on the other TMU
 * than the stream's binds both. */
void MBMeshTexChangeIndexed(MBMeshCtx *c)
{
    uint32_t index = U16(c->aux_a);
    int32_t ov = (int32_t)c->tex_override;
    const MBTexture *rec;

    c->aux_a = c->aux_a + 2;
    c->tex_index = index;
    if (ov < -1 || index == (uint32_t)ov) {
        MBTexture *own = override_texture(c);
        MBTexture *stream = GPTR(MBTexture, c->tex_table + index * 0x50);

        c->cur_tex = gdl_guest(own);
        if (ov == -4) {
            uint32_t own_tmu = own->tmem_addr & 1, stream_tmu = stream->tmem_addr & 1;

            if (own_tmu != stream_tmu) {
                uint32_t bits = U32(CTXA(c) + 0x160);

                if (stream_tmu)
                    MBWriteTextureState2(c, GPTR(MBTexture, c->cur_tex), U32(CTXA(c) + 0x180), stream, bits);
                else
                    MBWriteTextureState2(c, stream, U32(CTXA(c) + 0x184), own, bits);
                return;
            }
        }
    } else {
        c->cur_tex = c->tex_table + index * 0x50;
    }
    rec = GPTR(MBTexture, c->cur_tex);
    if (c->cur_tex != GVAR(gaddr, G_MB_CUR_TEXTURE))
        MBWriteTextureState(c, rec, c->tmode_bits_a, rec->tmem_addr & 1);
}

/* The two-texture combine of a texture change item: mode `m` (the item's third byte) selects the register words of
 * the second texture and, for some modes, an extra packet word.  Returns the extra word (0 = none). */
static uint32_t combine_words(uint32_t m, uint32_t param, uint32_t *a2, uint32_t *a_stack)
{
    switch (m) {
    case 0: case 1: case 3: case 4:
        *a2 = 0x8C272009u;
        *a_stack = 0x8C241009u;
        return param | 0x1DF00u;
    case 2: case 5:
        *a2 = 0xA426E009u;
        *a_stack = 0x8C241009u;
        return 0;
    case 6: case 7:
        *a2 = 0x80000009u;
        *a_stack = 0xA4241009u;
        return 0;
    case 9: case 10:
        *a2 = 0x85841009u;
        *a_stack = 0x8C241009u;
        return 0;
    default:
        *a2 = 0x8C241009u;
        *a_stack = 0x8C241009u;
        return 0;
    }
}

/* Append the extra register packet of a two-texture combine: header 0x11611 and the word. */
static void extra_packet(gaddr gc, uint32_t word)
{
    gaddr p = U32(gc + GC_FIFO_PTR);

    U32(p) = 0x11611u;
    U32(p + 4) = word;
    U32(gc + GC_FIFO_ROOM) = U32(gc + GC_FIFO_ROOM) - 8;
    U32(gc + GC_FIFO_PTR) = p + 8;
}

/* 0x800B9EE0
 * Float stream two-texture change: two u16 texture indexes follow the command (a, then b); the mode is the command's
 * third byte, the parameter its second.  Skipped (apart from the cursor) under an override below -1. */
void MBMeshTexChange2(MBMeshCtx *c)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    gaddr cmd = c->cmd;
    uint32_t mode = (uint32_t)c->shade_slot, param = (uint32_t)c->uv_slot;
    uint32_t idx_a = U16(cmd), idx_b = U16(cmd + 2);
    uint32_t a2, stack, extra;
    MBTexture *rec_b, *rec_a;

    c->cmd = cmd + 4;
    if ((int32_t)c->tex_override < -1)
        return;
    c->tex_index = idx_b;
    rec_b = GPTR(MBTexture, c->tex_table + idx_b * 0x50);
    rec_a = GPTR(MBTexture, c->tex_table + idx_a * 0x50);
    c->cur_tex = gdl_guest(rec_b);
    extra = combine_words(mode, param, &a2, &stack);
    if (mode == 9 || mode == 10) {
        if ((rec_a->texture_mode & 0xF00) == 0x300)
            rec_a->texture_mode = (rec_a->texture_mode & ~0xF00u) | 0x200;
    }
    MBWriteTextureState2(c, rec_b, a2, rec_a, stack);
    if (extra != 0)
        extra_packet(c->gc, extra);
    GVAR(uint32_t, G_MB_CUR_TEXTURE) = 0xFFFFFFFFu;
}

/* 0x800BA04C
 * Indexed stream two-texture change: the word at aux stream A holds the mode (bits 8..13) and parameter (low byte),
 * then the two texture indexes (second, then first). */
void MBMeshTexChange2Indexed(MBMeshCtx *c)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    gaddr a = c->aux_a;
    uint32_t item = U16(a), idx_b = U16(a + 2);
    uint32_t mode = (item & 0x3F00) >> 8, a2, stack, extra;
    MBTexture *rec_a;

    c->item = item;
    c->tex_index = idx_b;
    c->cur_tex = c->tex_table + idx_b * 0x50;
    extra = combine_words(mode, item & 0xFF, &a2, &stack);
    rec_a = GPTR(MBTexture, c->tex_table + U16(c->aux_a + 4) * 0x50);
    MBWriteTextureState2(c, GPTR(MBTexture, c->cur_tex), a2, rec_a, stack);
    if (extra != 0)
        extra_packet(c->gc, extra);
    c->aux_a = c->aux_a + 6;
    GVAR(uint32_t, G_MB_CUR_TEXTURE) = 0xFFFFFFFFu;
}
