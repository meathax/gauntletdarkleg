/* Texture memory allocation and upload of the MB renderer. */
#include "mb_core.h"

#define FN_GR_TEX_MIN_ADDRESS 0x801059C4u /* u32 grTexMinAddress(tmu): 0 in this build */
#define FN_GR_TEX_DOWNLOAD_MIP_MAP 0x80105A24u /* grTexDownloadMipMap(tmu, startAddress, evenOdd, GrTexInfo *) */
#define S_BOTH_FORCE_TMU 0x801332F4u      /* "Both FORCETMU 0 and 1 set." */
#define S_FORCE_TMU1_LOW 0x80133310u      /* "texture with FORCETMU1 has tmem=0x%x < MEG4." */
#define S_TEXTURE_LABEL 0x80133340u       /* "       Texture: " (printed before the texture name) */
#define S_FORCE_TMU0_HIGH 0x80133354u     /* "texture with FORCETMU0 has tmem=0x%x > MEG4." */
#define S_FORCE_TMU0_ON_TMU1 0x80133384u  /* "Tex w/ FORCETMU0 loaded to TMU1." */
#define S_FORCE_TMU1_ON_TMU0 0x801333A8u  /* "Tex w/ FORCETMU1 loaded to TMU0." */
#define S_TEXTURES_EXCEED 0x801333CCu     /* "TEXTURES EXCEED 4M by %d bytes" */

/* MBTexture.flags bits of the upload */
#define TEX_FORCE_TMU1 0x02u
#define TEX_FORCE_TMU0 0x04u

/* the cursors of G_MB_TMEM that an allocation drags along (bits of the "chain" word of the allocator) */
#define CH_C0 0x01u
#define CH_C1 0x02u
#define CH_C2 0x04u
#define CH_C3 0x08u
#define CH_C6 0x40u

/* The base address of a texture record as MBUploadTextures computes it: the mip offset table entry (a 32-bit shift
 * of the entry, logical, for the 8-bit formats: MBTexComputeBaseAddr shifts it arithmetically) ... */
static void upload_base_addr(MBTexture *tex, int32_t addr)
{
    uint32_t index = ((tex->tlod & 0x600000u) >> 19) + ((uint32_t)tex->size_code << 4);
    uint32_t base = GVAR(uint32_t, G_MB_TEX_MIP_OFFSET + index);

    if (tex->format_code < 8)
        base >>= 1;
    tex->tex_base_addr = base;
    tex->tex_base_addr = (uint32_t)(addr >> 3) - base;
}

/* The cursors that a chain word selects get the value cur. */
static void cursors_set(uint32_t chain, uint32_t cur, uint32_t upto)
{
    uint32_t *c = GPTR(uint32_t, G_MB_TMEM);

    if (chain & CH_C0)
        c[0] = cur;
    if (chain & CH_C1)
        c[1] = cur;
    if (upto >= 3 && (chain & CH_C2))
        c[2] = cur;
    if (upto >= 4) {
        if (chain & CH_C3)
            c[3] = cur;
        if (chain & CH_C6)
            c[6] = cur;
    }
}

/* 0x800A34C8
 * Give the textures of a file chunk their place in texture memory and download them to the Voodoo.  Texture
 * memory is eight megabytes in quarters (TMU0 first, TMU1 above 4 MiB), with allocation cursors in G_MB_TMEM:
 * words 0..3 for TMU0 / any, words 5..7 the start of the next quarter, word 8 the bytes lost at quarter
 * boundaries.  tmem is either an address (the textures go to consecutive addresses from there) or one of the
 * placement codes: -1 first fit (the cursors decide), -2 the upper cursors, -3 .. -6 variants that skip
 * textures; a texture with flag 0x02 (FORCETMU1) or 0x04 (FORCETMU0) is bound to a half whatever the code.
 * buffer / file_offset convert the data offsets of the records to the addresses of the loaded chunk.  A texture
 * that does not fit gets tmem_addr 0x40000000 and the overflow is reported at the end; invalid records get
 * 0x10000000 or 0x20000000.  Returns the first address used (tmem when no texture was placed). */
int32_t MBUploadTextures(gaddr textures, gaddr buffer, int32_t file_offset, int32_t count, int32_t tmem)
{
    GDL_SAVED_OWN(0x40FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 fp (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(0x68);
    uint32_t *c = GPTR(uint32_t, G_MB_TMEM);
    gaddr info = frame + 16;       /* MBGrTexInfo of the texture being placed */
    int32_t mode = tmem;
    int32_t cur = tmem;            /* the address being allocated */
    int32_t first = -1;
    uint32_t overflow = 0;
    int32_t i;

    for (i = 0; i < count; i++, textures += 0x50) {
        MBTexture *tex = GPTR(MBTexture, textures);
        uint32_t chain, end, bytes, tflags;
        int32_t aspect;
        uint32_t units;

        if (GVAR(uint16_t, textures + 0x18) != 0) {   /* skip flag, cleared by this visit */
            GVAR(uint16_t, textures + 0x18) = 0;
            continue;
        }
        tflags = tex->flags;
        if (tflags & (TEX_FORCE_TMU1 | TEX_FORCE_TMU0)) {
            if ((GVAR(uint32_t, textures) & 0x06000000u) == 0x06000000u) {
                MBDebugTextureName(S_BOTH_FORCE_TMU, textures);
                tex->tmem_addr = 0x10000000u;
                continue;
            }
            if (mode >= 0) {
                uint32_t msg = 0;

                if ((tflags & TEX_FORCE_TMU1) && !(0x3FFFFF < cur))
                    msg = S_FORCE_TMU1_LOW;
                else if ((tex->flags & TEX_FORCE_TMU0) && 0x3FFFFF < cur)
                    msg = S_FORCE_TMU0_HIGH;
                if (msg) {
                    gdl_call_i4(FN_DEBUG_PRINTF, msg, (uint32_t)cur, 0, 0);
                    MBDebugTextureName(S_TEXTURE_LABEL, textures);
                    tex->tmem_addr = 0x20000000u;
                    continue;
                }
            } else {
                if (tflags & TEX_FORCE_TMU1)
                    cur = -2;
                if (tflags & TEX_FORCE_TMU0)
                    cur = -1;
            }
            if (mode == -5 && cur == -1)
                continue;
            chain = 0;
            if (mode == -6) {
                if (cur == -2)
                    continue;
            }
        } else {
            if ((uint32_t)(mode + 6) < 2)
                continue;
            if (mode == -1 || cur == -4) {
                cur = -1;
                if ((uint32_t)(c[2] - 0x400000u) < c[0])
                    cur = -2;
            } else if (mode == -3) {
                cur = -1;
            }
            chain = 0;
        }

        /* the chain word: which cursors move with this allocation */
        if (cur == -1) {
            chain = CH_C0;
            cur = (int32_t)c[0];
            if (!((uint32_t)cur < c[1]))
                chain = CH_C0 | CH_C1;
            if (!((uint32_t)cur < c[2]))
                chain |= CH_C2;
            if (!((uint32_t)cur < c[3]))
                chain |= CH_C3;
        } else if (cur == -2) {
            chain = CH_C2 | CH_C6;
            cur = (int32_t)c[2];
            if (!((uint32_t)cur < c[3]))
                chain = CH_C2 | CH_C3 | CH_C6;
            if (0x3FFFFFu < c[0])
                chain = (chain | CH_C0 | CH_C1) & 0xF;
        }

        MBTexFillInfo(GPTR(MBGrTexInfo, info), tex);
        cur = (int32_t)(((uint32_t)cur + 7u) & ~7u);
        GVAR(uint32_t, info + 16) = GVAR(uint32_t, info + 16) + buffer - (uint32_t)file_offset;
        aspect = MBAspectLog2(GVAR(uint32_t, info + 8));
        units = MBMipRangeUnits(GVAR(int32_t, info), GVAR(int32_t, info + 4), aspect, GVAR(int32_t, info + 12));
        bytes = units << 3;
        end = (uint32_t)cur + bytes;

        if (!(0x1FFFFF < cur) && end > 0x200000u) {          /* crosses the first 2 MiB */
            if (chain & CH_C0)
                c[8] = c[8] + 0x200000u - (uint32_t)cur;
            cur = (int32_t)c[5];
            end = (uint32_t)cur + bytes;
            if (chain & CH_C0) {
                chain |= CH_C1;
                c[0] = (uint32_t)cur;
                c[1] = (uint32_t)cur;
            } else if (chain & CH_C1) {
                c[1] = (uint32_t)cur;
            }
        }
        if (!(0x3FFFFF < cur) && end > 0x400000u) {          /* crosses 4 MiB */
            if (chain & CH_C0)
                c[8] = c[8] + 0x400000u - (uint32_t)cur;
            cur = (int32_t)c[6];
            end = (uint32_t)cur + bytes;
            if (chain & CH_C0)
                chain |= CH_C2;
            cursors_set(chain, (uint32_t)cur, 3);
        }
        if (!(0x5FFFFF < cur) && end > 0x600000u) {          /* crosses 6 MiB */
            if (chain & CH_C2)
                c[8] = c[8] + 0x600000u - (uint32_t)cur;
            cur = (int32_t)c[7];
            end = (uint32_t)cur + bytes;
            if (chain & CH_C2)
                chain |= CH_C3;
            cursors_set(chain, (uint32_t)cur, 4);
        }

        if (end > 0x800000u) {                              /* does not fit */
            if (overflow != 0) {
                overflow += end - (uint32_t)cur;
            } else {
                end -= 0x800000u;
                overflow = end;
            }
            tex->tmem_addr = 0x40000000u;
            continue;
        }

        if (first == -1)
            first = cur;
        if (0x3FFFFF < cur) {                                /* TMU1 */
            tex->tmem_addr = (uint32_t)cur + gdl_call_i4(FN_GR_TEX_MIN_ADDRESS, 1, 0, 0, 0) + 0xFFC00000u;
            upload_base_addr(tex, cur);
            gdl_call_i4(FN_GR_TEX_DOWNLOAD_MIP_MAP, 1, tex->tmem_addr, 3, info);
            tex->tmem_addr |= 1;
            if (tex->flags & TEX_FORCE_TMU0) {
                MBDebugTextureName(S_FORCE_TMU0_ON_TMU1, textures);
                tex->tmem_addr |= 0x20000000u;
            }
            cur = (int32_t)end;
            if ((uint32_t)cur == 0x600000u) {
                cur = (int32_t)c[7];
                if (chain & CH_C2)
                    chain |= CH_C3;
            }
            cursors_set(chain, (uint32_t)cur, 4);
        } else {                                             /* TMU0 */
            tex->tmem_addr = (uint32_t)cur + gdl_call_i4(FN_GR_TEX_MIN_ADDRESS, 0, 0, 0, 0);
            upload_base_addr(tex, cur);
            gdl_call_i4(FN_GR_TEX_DOWNLOAD_MIP_MAP, 0, tex->tmem_addr, 3, info);
            if (tex->flags & TEX_FORCE_TMU1) {
                MBDebugTextureName(S_FORCE_TMU1_ON_TMU0, textures);
                tex->tmem_addr |= 0x20000000u;
            }
            cur = (int32_t)end;
            if ((uint32_t)cur == 0x200000u) {
                cur = (int32_t)c[5];
                if (chain & CH_C0)
                    chain |= CH_C1;
            }
            if ((uint32_t)cur == 0x400000u) {
                cur = (int32_t)c[6];
                if (chain & CH_C0)
                    chain |= CH_C2;
            }
            cursors_set(chain & (CH_C0 | CH_C1), (uint32_t)cur, 2);
        }
        {
            uint32_t tm = tex->texture_mode;

            tex->texture_mode = tm & 0xFEFu;
            if ((tm & 0x700u) == 0x100u)
                GVAR(uint32_t, G_MB_TMEM_42A8) = GVAR(uint32_t, G_MB_TMEM_42A8) + 1;
        }
        tex->flags |= MB_TEX_BASE_COMPUTED;
    }
    if (overflow != 0)
        gdl_call_i4(FN_DEBUG_PRINTF, S_TEXTURES_EXCEED, overflow, 0, 0);
    gdl_guest_frame_release();
    return first == -1 ? mode : first;
}
