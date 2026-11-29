/* gtexdl.c: grTexDownloadMipMapLevelPartial (0x800FA72C) and
 * ConvertAndDownloadRle (0x800FAE1C).  Every word sent to the Voodoo command
 * FIFO goes through the ordered guest bus with the original store PC. */
#include "glide_hw.h"
#include "../include/gdl_guest.h"

#define GTEXDL_ROOT          0x80258210u /* _GlideRoot */
#define GTEXDL_ROOT_GC       0x8025821Cu /* _GlideRoot.curGC */
#define GTEXDL_ERROR_HOOK    0x8021D3E4u /* GrErrorCallback */
#define GTEXDL_FILE          0x8014FDF4u /* source file name passed to the FIFO room helper */
#define GTEXDL_RANGE_MESSAGE 0x8014FE04u
#define GTEXDL_MIPMAP_WH     0x801505A0u /* _grMipMapHostWH[aspect][lod] = {width, height} */
#define GTEXDL_ASPECT_BITS   0x80150798u /* tLOD bits of each aspect ratio */
#define GTEXDL_EVENODD_BITS  0x801507B4u /* tLOD bits of each even/odd selection */
#define GTEXDL_MEM_REQUIRED  0x801057A4u /* _grTexTextureMemRequired */
#define GTEXDL_BASE_ADDRESS  0x80105890u /* _grTexCalcBaseAddress */
#define GTEXDL_MAKE_ROOM     0x80105CF0u /* _grCommandTransportMakeRoom */

void grTexDownloadMipMapLevelPartial(uint32_t tmu, uint32_t start_address,
                                     uint32_t this_lod, uint32_t large_lod,
                                     uint32_t aspect, uint32_t format,
                                     uint32_t even_odd, gaddr data,
                                     int32_t t, int32_t max_t);

static uint64_t gtexdl_sx32(uint32_t value)
{
    return (uint64_t)(int64_t)(int32_t)value;
}

/* A JAL/JALR made from the function's frame, with the original return PC and r2. */
static uint64_t gtexdl_call(gaddr fn, gaddr return_pc, gaddr frame, uint64_t r2,
                            uint32_t a0, uint32_t a1, uint32_t a2, uint32_t a3,
                            int pass_stack, uint32_t stack0)
{
    gdl_guest_regs regs = {{a0, a1, a2, a3}};
    if (pass_stack) {
        regs.stack[0] = stack0;
        regs.stack_words = 1u;
    }
    gdl_guest_call_at(fn, &regs, r2, return_pc, frame);
    return regs.v0_64;
}

/* The FIFO room helper; r2 at every call site holds the SLT result 1. */
static void gtexdl_make_room(gaddr frame, gaddr return_pc, uint32_t bytes, uint32_t line)
{
    (void)gtexdl_call(GTEXDL_MAKE_ROOM, return_pc, frame, 1u,
                      bytes, GTEXDL_FILE, line, 0u, 0, 0u);
}

static void gtexdl_fifo_put(gaddr pc, gaddr fifo, uint32_t value)
{
    gdl_guest_bus_write_at(pc, 0u, fifo, 4u, value);
}

/* Publish the advanced FIFO pointer and charge the bytes written against the room. */
static void gtexdl_fifo_commit(gaddr gc, gaddr fifo_end)
{
    gaddr fifo_start = GVAR(gaddr, gc + 0x374u);
    GVAR(gaddr, gc + 0x374u) = fifo_end;
    GVAR(uint32_t, gc + 0x37Cu) -= fifo_end - fifo_start;
}

/* One row of a wide level: packet header, row address, then the row's words
 * copied two at a time.  Returns the advanced source pointer. */
static gaddr gtexdl_row_words(gaddr gc, gaddr frame, gaddr row, gaddr src,
                              uint32_t words, uint32_t line, gaddr room_pc,
                              gaddr store_pc)
{
    uint32_t bytes = words * 4u + 8u;
    if ((int32_t)GVAR(uint32_t, gc + 0x37Cu) < (int32_t)bytes)
        gtexdl_make_room(frame, room_pc, bytes, line);

    gaddr fifo = GVAR(gaddr, gc + 0x374u);
    uint32_t tex_base = GVAR(uint32_t, gc + 8u);
    gtexdl_fifo_put(store_pc, fifo, (words << 3) | 0xC0000005u);
    gtexdl_fifo_put(store_pc + 0x10u, fifo + 4u, (row - tex_base) & 0x01FFFFFFu);
    fifo += 8u;
    if (words != 0u) {
        uint32_t copied = 0u;
        do {
            uint32_t first = GVAR(uint32_t, src);
            uint32_t second = GVAR(uint32_t, src + 4u);
            gtexdl_fifo_put(store_pc + 0x24u, fifo, first);
            gtexdl_fifo_put(store_pc + 0x2Cu, fifo + 4u, second);
            fifo += 8u;
            copied += 2u;
            src += 8u;
        } while (copied < words);
    }
    gtexdl_fifo_commit(gc, fifo);
    return src;
}

/* 0x800FA72C: download rows t..max_t of one mipmap level.  The level's
 * texture mode, LOD and base registers are sent first, then one packet per
 * row, and finally the TMU's current texture registers are sent again. */
void grTexDownloadMipMapLevelPartial(uint32_t tmu, uint32_t start_address,
                                     uint32_t this_lod, uint32_t large_lod,
                                     uint32_t aspect, uint32_t format,
                                     uint32_t even_odd, gaddr data,
                                     int32_t t, int32_t max_t)
{
    GDL_SAVED_OWN(0x40FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 fp (saved_width_own.py) */
    static const uint8_t saved_reg[10] = {16, 17, 18, 19, 20, 21, 22, 23, 30, 31};
    gaddr frame = gdl_guest_frame(0x50u);
    for (uint32_t i = 0u; i < 10u; ++i)
        GVAR(uint32_t, frame + 0x28u + i * 4u) = (uint32_t)gdl_guest_gpr_read64(saved_reg[i]);
    GVAR(uint32_t, frame + 0x50u) = tmu;      /* the caller's home slots of a0 and a2 */
    GVAR(uint32_t, frame + 0x58u) = this_lod;

    uint32_t tmu_mask = 2u << (tmu & 31u);
    GVAR(uint32_t, frame + 0x18u) = tmu_mask;
    gaddr gc = GVAR(gaddr, GTEXDL_ROOT_GC);

    uint32_t size = (uint32_t)gtexdl_call(GTEXDL_MEM_REQUIRED, 0x800FA7A8u, frame,
                                          gtexdl_sx32(0x80260000u), this_lod, this_lod,
                                          aspect, format, 1, even_odd);
    if (start_address <= 0x001FFFFFu && start_address + size > 0x00200000u) {
        gaddr hook = GVAR(gaddr, GTEXDL_ERROR_HOOK);
        (void)gtexdl_call(hook, 0x800FA7E0u, frame, gtexdl_sx32(hook),
                          GTEXDL_RANGE_MESSAGE, 1u, aspect, format, 0, 0u);
    }

    /* Only a level selected by the even/odd mask is downloaded. */
    if (!(even_odd & ((this_lod & 1u) ? 2u : 1u)))
        goto done;

    uint32_t width = GVAR(uint32_t, GTEXDL_MIPMAP_WH + (aspect * 9u + this_lod) * 8u);
    uint32_t words = (int32_t)format < 8 ? width >> 2 : width >> 1;
    if (words == 0u)
        words = 1u;

    uint32_t base = (uint32_t)gtexdl_call(GTEXDL_BASE_ADDRESS, 0x800FA868u, frame, 1u,
                                          start_address, large_lod, aspect, format,
                                          1, even_odd);
    uint32_t texture_mode = format << 8;
    uint32_t tlod = (large_lod << 2) | 0x800u |
                    GVAR(uint32_t, GTEXDL_EVENODD_BITS + even_odd * 4u) |
                    GVAR(uint32_t, GTEXDL_ASPECT_BITS + aspect * 4u);
    gaddr level = GVAR(uint32_t, gc + 8u) + (tmu << 21) + (this_lod << 17);
    GVAR(uint32_t, frame + 0x1Cu) = level;
    uint32_t tex_base_addr = base >> 3;
    if ((int32_t)GVAR(uint32_t, gc + tmu * 48u + 0x298u) < 0)
        texture_mode |= 0x80000000u;

    if ((int32_t)GVAR(uint32_t, gc + 0x37Cu) < 0x10)
        gtexdl_make_room(frame, 0x800FA91Cu, 0x10u, 0x1E7u);
    {
        gaddr cur = GVAR(gaddr, GTEXDL_ROOT_GC);
        gaddr fifo = GVAR(gaddr, cur + 0x374u);
        gtexdl_fifo_put(0x800FA940u, fifo, (tmu_mask << 11) | 0x00058604u);
        gtexdl_fifo_put(0x800FA948u, fifo + 4u, texture_mode);
        gtexdl_fifo_put(0x800FA950u, fifo + 8u, tlod);
        gtexdl_fifo_put(0x800FA958u, fifo + 12u, tex_base_addr);
        gtexdl_fifo_commit(cur, fifo + 16u);
    }
    GVAR(uint32_t, GTEXDL_ROOT + 0x98u) += words * (uint32_t)(max_t - t + 1) * 4u;

    gaddr src = data;
    if ((int32_t)format < 8) {
        if (width < 5u) {
            /* Narrow 8-bit rows: one FIFO data word per row, read at the row width. */
            gaddr row = level + ((uint32_t)t << 9);
            for (; t <= max_t; ++t, row += 0x200u) {
                if ((int32_t)GVAR(uint32_t, gc + 0x37Cu) < 0xC)
                    gtexdl_make_room(frame, 0x800FA9FCu, 0xCu, 0x204u);
                gaddr fifo = GVAR(gaddr, gc + 0x374u);
                uint32_t tex_base = GVAR(uint32_t, gc + 8u);
                gtexdl_fifo_put(0x800FAA08u, fifo, 0xC000000Du);
                gtexdl_fifo_put(0x800FAA18u, fifo + 4u, (row - tex_base) & 0x01FFFFFFu);
                /* Any width other than 1, 2 or 4 sends the stale word of the frame slot. */
                if (width == 1u)
                    GVAR(uint32_t, frame + 0x20u) = GVAR(uint8_t, src);
                else if (width == 2u)
                    GVAR(uint32_t, frame + 0x20u) = GVAR(uint16_t, src);
                else if (width == 4u)
                    GVAR(uint32_t, frame + 0x20u) = GVAR(uint32_t, src);
                gtexdl_fifo_put(0x800FAA74u, fifo + 8u, GVAR(uint32_t, frame + 0x20u));
                src += width;
                gtexdl_fifo_commit(gc, fifo + 12u);
            }
        } else {
            for (; t <= max_t; ++t)
                src = gtexdl_row_words(gc, frame, level + ((uint32_t)t << 9), src, words,
                                       0x224u, 0x800FAB04u, 0x800FAB18u);
        }
    } else {
        if (width < 3u) {
            /* Narrow 16-bit rows: one masked FIFO word; the source stays word aligned. */
            gaddr row = level + ((uint32_t)t << 9);
            uint32_t mask = 0xFFFFFFFFu >> ((32u - width * 16u) & 31u);
            for (; t <= max_t; ++t, row += 0x200u) {
                if ((int32_t)GVAR(uint32_t, gc + 0x37Cu) < 0xC)
                    gtexdl_make_room(frame, 0x800FABF8u, 0xCu, 0x243u);
                gaddr fifo = GVAR(gaddr, gc + 0x374u);
                uint32_t tex_base = GVAR(uint32_t, gc + 8u);
                gtexdl_fifo_put(0x800FAC00u, fifo, 0xC000000Du);
                gtexdl_fifo_put(0x800FAC10u, fifo + 4u, (row - tex_base) & 0x01FFFFFFu);
                gtexdl_fifo_put(0x800FAC20u, fifo + 8u, GVAR(uint32_t, src) & mask);
                src = (src + width * 2u + 3u) & ~3u;
                gtexdl_fifo_commit(gc, fifo + 12u);
            }
        } else {
            for (; t <= max_t; ++t)
                src = gtexdl_row_words(gc, frame, level + ((uint32_t)t << 9), src, words,
                                       0x256u, 0x800FACBCu, 0x800FACD0u);
        }
    }

    /* Send the TMU's current texture registers again after the rows. */
    if ((int32_t)GVAR(uint32_t, gc + 0x37Cu) < 0x10)
        gtexdl_make_room(frame, 0x800FAD60u, 0x10u, 0x26Fu);
    {
        gaddr cur = GVAR(gaddr, GTEXDL_ROOT_GC);
        gaddr regs = cur + tmu * 48u;
        gaddr fifo = GVAR(gaddr, cur + 0x374u);
        gtexdl_fifo_put(0x800FAD80u, fifo, (GVAR(uint32_t, frame + 0x18u) << 11) | 0x00058604u);
        gtexdl_fifo_put(0x800FADA0u, fifo + 4u, GVAR(uint32_t, regs + 0x298u));
        gtexdl_fifo_put(0x800FADACu, fifo + 8u, GVAR(uint32_t, regs + 0x29Cu));
        gtexdl_fifo_put(0x800FADB8u, fifo + 12u, GVAR(uint32_t, regs + 0x2A4u));
        gtexdl_fifo_commit(cur, fifo + 16u);
    }

done:
    GVAR(uint32_t, GTEXDL_ROOT + 0x94u) += 1u;
    gdl_guest_frame_release();
}

/* ---- 0x800FAE1C ConvertAndDownloadRle ----------------------------------- */

#define GTEXDL_RLE_LINE      0x80289720u /* rle_line[]: one decoded 16-bit row */
#define GTEXDL_RLE_LINE_END  0x8021D3E0u /* rle_line_end */
#define GTEXDL_RLE_DECODE    0x80105C40u /* rle_decode_line_asm: an empty routine in this build */

void ConvertAndDownloadRle(uint32_t tmu, uint32_t start_address, uint32_t this_lod,
                           uint32_t large_lod, uint32_t aspect, uint32_t format,
                           uint32_t even_odd, gaddr bm_data, uint32_t bm_h,
                           uint32_t u0, uint32_t v0, uint32_t width, uint32_t height,
                           uint32_t dest_width, uint32_t dest_height, gaddr tlut);

/* One row of the decoded line: header, row address and `words` 32-bit words. */
static void gtexdl_rle_row(gaddr gc, gaddr frame, gaddr row, gaddr src, uint32_t words,
                           uint32_t header, uint32_t line, gaddr room_pc,
                           gaddr header_pc, gaddr address_pc, gaddr data_pc)
{
    uint32_t bytes = words * 4u + 8u;
    if ((int32_t)GVAR(uint32_t, gc + 0x37Cu) < (int32_t)bytes)
        gtexdl_make_room(frame, room_pc, bytes, line);

    gaddr fifo = GVAR(gaddr, gc + 0x374u);
    uint32_t tex_base = GVAR(uint32_t, gc + 8u);
    gtexdl_fifo_put(header_pc, fifo, header);
    gtexdl_fifo_put(address_pc, fifo + 4u, (row - tex_base) & 0x01FFFFFFu);
    fifo += 8u;
    if (words != 0u) {
        uint32_t copied = 0u;
        do {
            gtexdl_fifo_put(data_pc, fifo, GVAR(uint32_t, src));
            fifo += 4u;
            src += 4u;
        } while (++copied < words);
    }
    gtexdl_fifo_commit(gc, fifo);
}

/* 0x800FAE1C: download an RLE-coded 16-bit image as one mipmap level.  Rows
 * v0.. of the source are expanded into rle_line (by a decoder that is empty in
 * this build, so the buffer's current contents are sent), each sent as one
 * FIFO packet; a destination taller than the image repeats the last line once. */
void ConvertAndDownloadRle(uint32_t tmu, uint32_t start_address, uint32_t this_lod,
                           uint32_t large_lod, uint32_t aspect, uint32_t format,
                           uint32_t even_odd, gaddr bm_data, uint32_t bm_h,
                           uint32_t u0, uint32_t v0, uint32_t width, uint32_t height,
                           uint32_t dest_width, uint32_t dest_height, gaddr tlut)
{
    GDL_SAVED_OWN(0x40FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 fp (saved_width_own.py) */
    static const uint8_t saved_reg[10] = {16, 17, 18, 19, 20, 21, 22, 23, 30, 31};
    gaddr frame = gdl_guest_frame(0x58u);
    for (uint32_t i = 0u; i < 10u; ++i)
        GVAR(uint32_t, frame + 0x30u + i * 4u) = (uint32_t)gdl_guest_gpr_read64(saved_reg[i]);
    GVAR(uint32_t, frame + 0x58u) = tmu;      /* the caller's home slot of a0 */

    uint32_t line_bytes = (width & ~1u) * 2u;
    uint32_t tmu_mask = 2u << (tmu & 31u);
    GVAR(uint32_t, frame + 0x18u) = tmu_mask;
    GVAR(uint32_t, frame + 0x1Cu) = height;
    gaddr gc = GVAR(gaddr, GTEXDL_ROOT_GC);

    uint32_t size = (uint32_t)gtexdl_call(GTEXDL_MEM_REQUIRED, 0x800FAEACu, frame,
                                          gtexdl_sx32(0x80260000u), this_lod, this_lod,
                                          aspect, format, 1, even_odd);
    if (start_address <= 0x001FFFFFu && start_address + size > 0x00200000u) {
        gaddr hook = GVAR(gaddr, GTEXDL_ERROR_HOOK);
        (void)gtexdl_call(hook, 0x800FAEE8u, frame, gtexdl_sx32(hook),
                          GTEXDL_RANGE_MESSAGE, 1u, aspect, format, 0, 0u);
    }

    /* Only a level selected by the even/odd mask is downloaded. */
    uint32_t selected = even_odd & ((this_lod & 1u) ? 2u : 1u);
    if (selected == 0u)
        goto done;

    uint32_t base = (uint32_t)gtexdl_call(GTEXDL_BASE_ADDRESS, 0x800FAF24u, frame, selected,
                                          start_address, large_lod, aspect, format,
                                          1, even_odd);
    uint32_t tlod = (large_lod << 2) | 0x800u |
                    GVAR(uint32_t, GTEXDL_EVENODD_BITS + even_odd * 4u) |
                    GVAR(uint32_t, GTEXDL_ASPECT_BITS + aspect * 4u);
    uint32_t texture_mode = format << 8;
    uint32_t tex_base_addr = base >> 3;
    gaddr level = GVAR(uint32_t, gc + 8u) + (tmu << 21) + (this_lod << 17);
    GVAR(uint32_t, frame + 0x20u) = level;
    if ((int32_t)GVAR(uint32_t, gc + tmu * 48u + 0x298u) < 0)
        texture_mode |= 0x80000000u;

    if ((int32_t)GVAR(uint32_t, gc + 0x37Cu) < 0x10)
        gtexdl_make_room(frame, 0x800FAFC0u, 0x10u, 0x2E2u);
    {
        gaddr cur = GVAR(gaddr, GTEXDL_ROOT_GC);
        gaddr fifo = GVAR(gaddr, cur + 0x374u);
        gtexdl_fifo_put(0x800FAFE4u, fifo, (GVAR(uint32_t, frame + 0x18u) << 11) | 0x00058604u);
        gtexdl_fifo_put(0x800FAFECu, fifo + 4u, texture_mode);
        gtexdl_fifo_put(0x800FAFF4u, fifo + 8u, tlod);
        gtexdl_fifo_put(0x800FAFFCu, fifo + 12u, tex_base_addr);
        gtexdl_fifo_commit(cur, fifo + 16u);
    }
    GVAR(uint32_t, GTEXDL_ROOT + 0x98u) += dest_width * dest_height * 2u;

    /* The run lengths of the source rows follow a bm_h-byte header; skip v0 rows. */
    uint32_t offset = bm_h + 4u;
    uint32_t src_row = 0u;
    for (; src_row < v0; ++src_row)
        offset += GVAR(uint8_t, bm_data + src_row + 4u);

    GVAR(uint32_t, GTEXDL_RLE_LINE_END) = GTEXDL_RLE_LINE + u0 * 2u + line_bytes;
    uint32_t words = dest_width >> 1;
    uint32_t header = (words << 3) | 0xC0000005u;
    uint32_t y = 0u;
    if (GVAR(uint32_t, frame + 0x1Cu) != 0u) {
        GVAR(uint32_t, frame + 0x24u) = u0 * 2u;
        GVAR(uint32_t, frame + 0x28u) = header;
        do {
            gaddr row = GVAR(uint32_t, frame + 0x20u) + (y << 9);
            gaddr src = GVAR(uint32_t, frame + 0x24u) + GTEXDL_RLE_LINE;
            /* a3 is not an argument: it still holds the format on the first row
             * (the base-address helper leaves it) and the word count afterwards. */
            gdl_guest_regs decode = {{tlut, bm_data + offset, GTEXDL_RLE_LINE,
                                      y == 0u ? format : words}};
            gdl_guest_call_at(GTEXDL_RLE_DECODE, &decode, gtexdl_sx32(y << 9), 0x800FB0F0u, frame);
            gtexdl_rle_row(gc, frame, row, src, words, GVAR(uint32_t, frame + 0x28u),
                           0x2FFu, 0x800FB110u, 0x800FB128u, 0x800FB138u, 0x800FB148u);
            ++y;
            offset += GVAR(uint8_t, bm_data + src_row + 4u);
            ++src_row;
        } while (y < GVAR(uint32_t, frame + 0x1Cu));
    }

    /* A destination taller than the image gets the last line once more. */
    if (height < dest_height) {
        gaddr row = GVAR(uint32_t, frame + 0x20u) + (y << 9);
        gtexdl_rle_row(gc, frame, row, GTEXDL_RLE_LINE + u0 * 2u, words, header,
                       0x30Fu, 0x800FB1F0u, 0x800FB214u, 0x800FB224u, 0x800FB234u);
    }

    /* Send the TMU's current texture registers again. */
    if ((int32_t)GVAR(uint32_t, gc + 0x37Cu) < 0x10)
        gtexdl_make_room(frame, 0x800FB284u, 0x10u, 0x31Au);
    {
        gaddr cur = GVAR(gaddr, GTEXDL_ROOT_GC);
        gaddr regs = cur + GVAR(uint32_t, frame + 0x58u) * 48u;
        gaddr fifo = GVAR(gaddr, cur + 0x374u);
        gtexdl_fifo_put(0x800FB2A4u, fifo, (GVAR(uint32_t, frame + 0x18u) << 11) | 0x00058604u);
        gtexdl_fifo_put(0x800FB2C4u, fifo + 4u, GVAR(uint32_t, regs + 0x298u));
        gtexdl_fifo_put(0x800FB2D0u, fifo + 8u, GVAR(uint32_t, regs + 0x29Cu));
        gtexdl_fifo_put(0x800FB2DCu, fifo + 12u, GVAR(uint32_t, regs + 0x2A4u));
        gtexdl_fifo_commit(cur, fifo + 16u);
    }

done:
    GVAR(uint32_t, GTEXDL_ROOT + 0x94u) += 1u;
    gdl_guest_frame_release();
}
