/* Texture records and texture-memory bookkeeping of the MB renderer. */
#include "mb_core.h"

/* 0x800A28D4
 * Bytes of the mip chain of a texture: the sum of width * height over the
 * levels size_code .. aspect_code (bytes +0 and +1 of the record are the
 * largest and smallest Glide LOD numbers), halving both sides per level.
 * Formats 8 and up are 16-bit, which is accounted for by doubling the width.
 * 0 when the level range is empty. */
int32_t MBTextureBytes(const MBTexture *tex)
{
    int32_t w = tex->width;
    int32_t h = tex->height;
    int32_t total = 0;
    int32_t levels, i;

    if (tex->format_code >= 8)
        w <<= 1;
    levels = tex->aspect_code - tex->size_code;
    if (levels < 0)
        return 0;
    i = 0;
    do {
        total += w * h;
        w >>= 1;
        h >>= 1;
        i++;
    } while (i <= levels);
    return total;
}

/* 0x800A2930
 * Glide aspect code (0 = 8:1 .. 3 = 1:1 .. 6 = 1:8) to the base-2 logarithm
 * of the long side over the short side; -1 for a code out of range. */
int32_t MBAspectLog2(uint32_t aspect_code)
{
    switch (aspect_code) {
    case 0: case 6: return 3;
    case 1: case 5: return 2;
    case 2: case 4: return 1;
    case 3: return 0;
    default: return -1;
    }
}

/* 0x800A297C
 * Inverse of MBAspectLog2: logarithm of the side ratio plus the orientation
 * (wide != 0: the width is the long side) to the Glide aspect code. */
int32_t MBAspectCode(int32_t log2_ratio, int32_t wide)
{
    switch (log2_ratio) {
    case 0: return 3;
    case 1: return wide ? 2 : 4;
    case 2: return wide ? 1 : 5;
    case 3: return wide ? 0 : 6;
    default: return -1;
    }
}

/* 0x800A29EC
 * Texture-memory units of one mip level: 2 to the power of
 * (8 - lod) + max(8 - lod - aspect_log2, 0) - 2, not below 2^0, where lod is
 * the Glide LOD number (0 = 256 texels) and aspect_log2 is MBAspectLog2 of
 * the texture.  Two small levels are rounded up to whole units. */
int32_t MBMipLevelUnits(int32_t lod, int32_t aspect_log2)
{
    int32_t short_bits = 8 - aspect_log2 - lod;
    int32_t bits;

    if (short_bits < 0)
        short_bits = 0;
    bits = (8 - lod) + short_bits - 2;
    if (bits < 0)
        bits = 0;
    if (lod == 6 && aspect_log2 >= 1)
        bits = 1;
    if (lod == 5 && aspect_log2 == 3)
        bits = 2;
    return (int32_t)(1u << (bits & 31));
}

/* 0x800A2A54
 * Units of the mip levels first_lod .. last_lod (Glide LOD numbers, so
 * first_lod is the larger level).  Formats below 8 are 8-bit and take half,
 * rounded up. */
uint32_t MBMipRangeUnits(int32_t last_lod, int32_t first_lod, int32_t aspect_log2, int32_t format)
{
    GDL_SAVED_OWN(0x001F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 (saved_width_own.py) */
    uint32_t total = 0;
    int32_t lod;

    for (lod = first_lod; lod <= last_lod; lod++)
        total += (uint32_t)MBMipLevelUnits(lod, aspect_log2);
    if (format < 8)
        total = (total + 1) >> 1;
    return total;
}

/* 0x800A2AE4
 * Units of the levels lod - 1 .. 0.  The range is passed with its ends the
 * other way round from what MBMipRangeUnits expects, so the result is 0 for
 * every lod above 1; the routine has no caller. */
uint32_t MBMipChainUnits(int32_t lod, int32_t aspect_log2, int32_t format)
{
    return MBMipRangeUnits(0, lod - 1, aspect_log2, format);
}

/* 0x800A2B10  Empty (a debug hook that was compiled out). */
void MBDrawBlitNop(void) {}

/* 0x800A2B1C
 * Fill a GrTexInfo from a texture record.  The aspect ratio comes from the
 * texel size; when the sides are not in a ratio of 1, 2, 4 or 8 the field is
 * left as it was. */
void MBTexFillInfo(MBGrTexInfo *info, const MBTexture *tex)
{
    uint32_t w = tex->width;
    uint32_t h = tex->height;

    if (w == h)
        info->aspect_ratio = 3;
    else if (w == h << 1)
        info->aspect_ratio = 2;
    else if (w == h << 2)
        info->aspect_ratio = 1;
    else if (w == h << 3)
        info->aspect_ratio = 0;
    else if (w << 1 == h)
        info->aspect_ratio = 4;
    else if (w << 2 == h)
        info->aspect_ratio = 5;
    else if (w << 3 == h)
        info->aspect_ratio = 6;
    info->small_lod = tex->aspect_code;
    info->large_lod = tex->size_code;
    info->format = tex->format_code;
    info->data = tex->data_offset;
}

/* 0x800A2C58
 * Compute the texBaseAddr register value of a texture from its address in
 * texture memory: the address in 8-byte units minus the offset of its largest
 * level inside a full mip chain (table by LOD number and by the aspect bits
 * 21..22 of the tLOD word; halved for 8-bit formats).  Marks the record as
 * done (flag 0x08). */
void MBTexComputeBaseAddr(MBTexture *tex)
{
    uint32_t index = ((tex->tlod >> 19) & 0xC) + ((uint32_t)tex->size_code << 4);
    int32_t offset = *(int32_t *)((uint8_t *)gdl_host(G_MB_TEX_MIP_OFFSET) + index);
    uint32_t base = tex->tmem_addr >> 3;
    uint8_t flags;

    if (tex->format_code < 8)
        base -= (uint32_t)(offset >> 1);
    else
        base -= (uint32_t)offset;
    flags = tex->flags;
    tex->tex_base_addr = base;
    tex->flags = flags | 0x08;
}

/* 0x800A3070
 * Reset the texture-memory cursors: word 0 to 0, words 1..3 and 5..7 to 2, 4
 * and 6 MiB, the counter and the word at G_MB_TMEM_42A8 to 0. */
void MBTmemReset(void)
{
    uint32_t *cur = GPTR(uint32_t, G_MB_TMEM);

    cur[0] = 0;
    cur[1] = 0x200000;
    cur[2] = 0x400000;
    cur[3] = 0x600000;
    cur[5] = 0x200000;
    cur[6] = 0x400000;
    cur[7] = 0x600000;
    cur[8] = 0;
    GVAR(uint32_t, G_MB_TMEM_42A8) = 0;
}

/* 0x800A30BC  Restore the cursors saved by MBTmemSave. */
void MBTmemRestore(void)
{
    uint32_t *cur = GPTR(uint32_t, G_MB_TMEM);
    const uint32_t *saved = GPTR(const uint32_t, G_MB_TMEM_SAVED);

    cur[0] = saved[0];
    cur[1] = saved[1];
    cur[2] = saved[2];
    cur[3] = saved[3];
    cur[5] = saved[4];
    cur[6] = saved[5];
    cur[7] = saved[6];
    cur[8] = saved[7];
}

/* 0x800A311C  Save the texture-memory cursors. */
void MBTmemSave(void)
{
    const uint32_t *cur = GPTR(const uint32_t, G_MB_TMEM);
    uint32_t *saved = GPTR(uint32_t, G_MB_TMEM_SAVED);

    saved[0] = cur[0];
    saved[7] = cur[8];
    saved[1] = cur[1];
    saved[2] = cur[2];
    saved[3] = cur[3];
    saved[4] = cur[5];
    saved[5] = cur[6];
    saved[6] = cur[7];
}

/* 0x800A3188
 * Bytes of texture memory in use: the first cursor plus the advance of the
 * third cursor past its start at 4 MiB. */
int32_t MBTmemUsed(void)
{
    const uint32_t *cur = GPTR(const uint32_t, G_MB_TMEM);

    return (int32_t)(cur[0] + 0xFFC00000u + cur[2]);
}

/* 0x800A56C8
 * Texture record of a texture id (model << 16 | index).  The model number is
 * taken signed. */
gaddr MBTextureRecord(int32_t texture_id)
{
    const gaddr *models = GPTR(const gaddr, G_MB_MODEL_TEXTURES);

    return models[texture_id >> 16] + ((uint32_t)texture_id & 0xFFFF) * 0x50;
}

/* Copy one 0x50-byte texture record, 16 bytes at a time (four words are read,
 * then written), which is what decides the result when the two overlap. */
static inline void copy_texture_record(uint32_t *dst, const uint32_t *src)
{
    int i;

    for (i = 0; i < 5; i++, dst += 4, src += 4) {
        uint32_t a = src[0], b = src[1], c = src[2], d = src[3];

        dst[0] = a; dst[1] = b; dst[2] = c; dst[3] = d;
    }
}

/* 0x800A56F8  Copy the record of a texture id out to a buffer. */
void MBTextureRecordGet(int32_t texture_id, MBTexture *out)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    copy_texture_record((uint32_t *)out, GPTR(const uint32_t, MBTextureRecord(texture_id)));
}

/* 0x800A574C
 * Overwrite the record of a texture id from a buffer, keeping its own flags
 * byte and UV-animation slot. */
void MBTextureRecordSet(int32_t texture_id, const MBTexture *in)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    MBTexture *tex = GPTR(MBTexture, MBTextureRecord(texture_id));
    uint8_t flags = tex->flags;
    uint16_t slot = tex->uv_anim_slot;

    copy_texture_record((uint32_t *)tex, (const uint32_t *)in);
    tex->flags = flags;
    tex->uv_anim_slot = slot;
}

/* 0x800A58F0  Copy the whole record of one texture id over another. */
void MBTextureRecordCopy(int32_t src_id, int32_t dst_id)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    const uint32_t *src = GPTR(const uint32_t, MBTextureRecord(src_id));

    copy_texture_record(GPTR(uint32_t, MBTextureRecord(dst_id)), src);
}

/* 0x800A33D4
 * Debug message for a texture id that could not be bound: finds the model
 * whose texture array starts just below the id (the nearest array start with
 * (id - start) / 0x50 positive, the quotient taken the way the original
 * does) and prints either "unknown texture/model" or the model number, the
 * index and the model's texture-count word. */
void MBDebugTextureName(gaddr name, int32_t texture_id)
{
    int32_t best_model = -1;
    int32_t best = -1;
    int32_t count = GVAR(int32_t, G_MB_MODEL_COUNT);
    int32_t i;

    for (i = 0; i < count; i++) {
        int32_t q = (int32_t)((uint32_t)(texture_id - GVAR(int32_t, G_MB_MODEL_TEXTURES + 4 * (uint32_t)i)) * 0xCCCCCCCDu) >> 4;

        if (q > 0 && (best == -1 || q < best)) {
            best = q;
            best_model = i;
        }
    }
    if (best_model < 0 || count <= best_model ||
        GVAR(int32_t, GVAR(gaddr, G_MB_MODEL_BASE + 4 * (uint32_t)best_model) + 0x64) < best) {
        gdl_call_i4(FN_DEBUG_PRINTF, MB_S_UNKNOWN_TEXTURE_MSG, name, (uint32_t)best_model, (uint32_t)best);
    } else {
        gdl_guest_regs r = { { MB_S_TEXTURE_NAME_MSG, name, (uint32_t)best_model, (uint32_t)best } };
        r.stack[0] = MB_S_TEXTURE_NAME_ARG;
        r.stack_words = 1;
        gdl_guest_call(FN_DEBUG_PRINTF, &r);
    }
}

/* 0x800A2D08
 * Bind a texture given as three raw words (start, format bits, LOD bits) to
 * texture unit 1: build the GrTexInfo from the words, compute the texture
 * memory address from the start word and the mip offset table, set the clamp
 * and combine state of both units, and forget the bound texture record.
 * (No caller in the shipped executable.) */
void MBSetTextureRawTmu1(const uint32_t *rec)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(0x40);
    uint32_t w0 = rec[0], w1 = rec[1], w2 = rec[2];
    uint32_t large = (w2 & 0x3F) >> 2;
    uint32_t tlod = (w2 >> 21) & 3;
    uint32_t addr;
    gdl_guest_regs r;

    GVAR(uint32_t, frame + 0x24) = large;
    GVAR(uint32_t, frame + 0x20) = (w2 & 0xFC0) >> 8;
    GVAR(uint32_t, frame + 0x30) = 0;
    GVAR(uint32_t, frame + 0x2C) = (w1 & 0xF00) >> 8;
    addr = (w0 + GVAR(uint32_t, G_MB_TEX_MIP_OFFSET + large * 16 + tlod * 4)) << 3 & 0x3FFFFF;
    GVAR(uint32_t, frame + 0x28) = (uint32_t)MBAspectCode((int32_t)tlod, (int32_t)(w2 & 0x100000));
    gdl_call_i4(FN_GR_TEX_SOURCE, 1, addr, 3, frame + 0x20);
    gdl_call_i4(FN_GR_TEX_CLAMP_MODE, 1, 1, 1, 0);
    r = (gdl_guest_regs){ { 1, 1, 8, 1 } };
    r.stack_words = 3;
    gdl_guest_call(FN_GR_TEX_COMBINE, &r);
    r = (gdl_guest_regs){ { 0, 3, 1, 1 } };
    r.stack_words = 3;
    gdl_guest_call(FN_GR_TEX_COMBINE, &r);
    GVAR(uint32_t, G_MB_CUR_TEXTURE) = 0xFFFFFFFFu;
    GVAR(uint32_t, G_MB_TEX_STATE_71DC) = 2;
    gdl_guest_frame_release();
}

/* 0x800A2E28
 * Bind a texture record to texture unit 1 with one of the combine modes of
 * the particle and blit code: the texture source, the NCC table for the
 * palette formats 1 and 9, the clamp bits of the record and the combine
 * state of both units chosen by bits 8..13 of mode (0, 0x100, 0x300, 0x400:
 * modulate with a constant colour whose alpha is mode & 0xFF; 0x200, 0x500 and
 * 0x600, 0x700: the two other combinations; other values leave the combine
 * state alone).  (No caller in the shipped executable.) */
void MBSetTextureTmu1(const MBTexture *tex, uint32_t mode)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(0x48);
    gdl_guest_regs r;
    uint32_t w10;

    MBTexFillInfo(GPTR(MBGrTexInfo, frame + 0x20), tex);
    gdl_call_i4(FN_GR_TEX_SOURCE, 1, tex->tmem_addr & 0x0FFFFFF8u, 3, frame + 0x20);
    if (tex->format_code == 1 || tex->format_code == 9) {
        gdl_call_i4(FN_GR_TEX_DOWNLOAD_TABLE, 1, 0, gdl_guest(tex) - 0x20, 0);
        gdl_call_i4(FN_GR_TEX_NCC_TABLE, 1, 0, 0, 0);
    }
    w10 = tex->texture_mode;
    gdl_call_i4(FN_GR_TEX_CLAMP_MODE, 1, (w10 >> 6) & 1, (w10 >> 7) & 1, 0);
    switch (mode & 0x3F00) {
    case 0x000: case 0x100: case 0x300: case 0x400: {
        float level;

        r = (gdl_guest_regs){ { 1, 1, 8, 1 } };
        r.stack_words = 3;
        gdl_guest_call(FN_GR_TEX_COMBINE, &r);
        r = (gdl_guest_regs){ { 0, 7, 4, 1 } };
        r.stack_words = 3;
        gdl_guest_call(FN_GR_TEX_COMBINE, &r);
        level = (float)(double)(mode & 0xFF) * gdl_bits_float(0x3B808081u); /* 1/255 */
        gdl_call_i4(FN_GU_TEX_MISC_5940, 0, 0x1F, 7, gdl_fbits(level));
        break;
    }
    case 0x200: case 0x500:
        r = (gdl_guest_regs){ { 1, 1, 8, 1 } };
        r.stack_words = 3;
        gdl_guest_call(FN_GR_TEX_COMBINE, &r);
        r = (gdl_guest_regs){ { 0, 7, 3, 0 } };
        r.stack[2] = 1;
        r.stack_words = 3;
        gdl_guest_call(FN_GR_TEX_COMBINE, &r);
        break;
    case 0x600: case 0x700:
        r = (gdl_guest_regs){ { 1, 1, 8, 1 } };
        r.stack_words = 3;
        gdl_guest_call(FN_GR_TEX_COMBINE, &r);
        r = (gdl_guest_regs){ { 0, 3, 8, 0 } };
        r.stack[2] = 1;
        r.stack_words = 3;
        gdl_guest_call(FN_GR_TEX_COMBINE, &r);
        break;
    default:
        break;
    }
    GVAR(uint32_t, G_MB_TEX_STATE_71DC) = 2;
    gdl_guest_frame_release();
}
