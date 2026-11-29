/* Glide utility routines shared by the API modules. */
#include "glide_api.h"

/* 0x80105868 _grTexFloatLODToFixedLOD: bias, scale by four, truncate and wrap to six bits. */
uint32_t _grTexFloatLODToFixedLOD(float value)
{
    int32_t fixed = (int32_t)((value + 0.125f) * 4.0f);
    return (uint32_t)fixed & 0x3Fu;
}

/* 0x80105890 _grTexCalcBaseAddress: subtract skipped LOD bytes from startAddress. */
uint32_t _grTexCalcBaseAddress(uint32_t start_address, uint32_t lod, int64_t aspect,
                               int64_t format, uint32_t even_odd)
{
    gaddr table;
    uint32_t offset;

    if (aspect >= 4)
        aspect = (int64_t)(int32_t)(6u - (uint32_t)aspect);
    if (even_odd == 3u) {
        table = 0x80214710u;
    } else {
        if ((even_odd == 1u && (lod & 1u) != 0) ||
            (even_odd == 2u && (lod & 1u) == 0))
            ++lod;
        table = 0x80214810u;
    }
    offset = GVAR(uint32_t, table + lod * 4u + (uint32_t)aspect * 64u);
    if (format >= 8)
        offset <<= 1;
    return start_address - offset;
}

/* 0x80104574 _grSwizzleColor: convert a packed color to the active framebuffer byte order. */
void _grSwizzleColor(uint32_t *color)
{
    GDL_SAVED_OWN(0x40000000u); /* raw SW/LW: fp (saved_width_own.py) */
    gaddr gc = GVAR(gaddr, G_GR_GC);
    uint32_t value = *color;

    switch (GC(gc, GC_COLOR_FORMAT)) {
    case 1:
        *color = (value & 0xFF00FF00u) | ((value & 0xFFu) << 16) | ((value >> 16) & 0xFFu);
        break;
    case 2:
        *color = (value << 24) | ((value >> 24) << 16) | (((value & 0x00FF0000u) >> 16) << 8) |
                 ((value & 0x0000FF00u) >> 8);
        break;
    case 3:
        *color = (value << 24) | (((value & 0x0000FF00u) >> 8) << 16) |
                 (((value & 0x00FF0000u) >> 16) << 8) | (value >> 24);
        break;
    default:
        break;
    }
}

/* Private additive candidate definition from src/glide/gu_misc.c. */
uint32_t FUN_801059c4(void) { return 0; }

/* Private additive candidate definition from src/glide/gu_misc.c. */
void FUN_80105c40(void) { }

/* 0x801052B0: subtract adjacent per-entry counters at 0x3A4/0x3A8. */
uint32_t FUN_801052b0(uint32_t index)
{
    gaddr gc = GVAR(gaddr, G_GR_GC);
    uint32_t offset = index * 0x1Cu;
    uint32_t upper = GVAR(uint32_t, gc + 0x3A8u + offset);
    uint32_t lower = GVAR(uint32_t, gc + 0x3A4u + offset);
    return upper - lower;
}

/* 0x80104F54: dispatch a table entry from its original guest stack frame. */
uint64_t FUN_80104f54(uint64_t unit, uint64_t index)
{
    (void)gdl_guest_frame(0x18u);
    gdl_guest_regs regs = { 0 };
    regs.a64_mask = 0x3u;
    regs.a64[0] = unit;
    regs.a64[1] = index;
    gdl_guest_call(0x80104F70u, &regs);
    gdl_guest_frame_release();
    return regs.v0_64;
}

/* 0x80104978: store the argument at guest global 0x80258264. */
void FUN_80104978(uint32_t value)
{
    GDL_SAVED_OWN(0x40000000u); /* raw SW/LW: fp (saved_width_own.py) */
    GVAR(uint32_t, 0x80258264u) = value;
}

/* 0x801054DC: return the guest word at 0x80258214. */
uint32_t FUN_801054dc(void)
{
    GDL_SAVED_OWN(0x40000000u); /* raw SW/LW: fp (saved_width_own.py) */
    return GVAR(uint32_t, 0x80258214u);
}

/* 0x80105604: read the current context word at offset 0x33C. */
uint32_t FUN_80105604(void)
{
    GDL_SAVED_OWN(0x40000000u); /* raw SW/LW: fp (saved_width_own.py) */
    gaddr gc = GVAR(gaddr, G_GR_GC);
    return GVAR(uint32_t, gc + 0x33Cu);
}

/* 0x80105644: read the current context word at offset 0x340. */
uint32_t FUN_80105644(void)
{
    GDL_SAVED_OWN(0x40000000u); /* raw SW/LW: fp (saved_width_own.py) */
    gaddr gc = GVAR(gaddr, G_GR_GC);
    return GVAR(uint32_t, gc + 0x340u);
}

/* 0x80105684: store a value in the indexed 0x31424-byte guest table. */
void FUN_80105684(uint32_t index, uint32_t value)
{
    GDL_SAVED_OWN(0x40000000u); /* raw SW/LW: fp (saved_width_own.py) */
    uint32_t offset = index * 0x31424u;
    GVAR(uint32_t, 0x8028970Cu + offset) = value;
}

/* 0x80104938: preserve the observed initialization call order. */
void grGlideInit(void)
{
    GDL_SAVED_OWN(0x40000000u); /* raw SW/LW: fp (saved_width_own.py) */
    (void)gdl_call_i4(0x8010665Cu, 0u, 0u, 0u, 0u);
    (void)gdl_call_i4(0x801114CCu, 0u, 0u, 0u, 0u);
    (void)gdl_call_i4(0x801049A8u, 0u, 0u, 0u, 0u);
}

/* 0x801053B4: copy the board configuration and normalize Voodoo 2 type 3. */
uint32_t grSstQueryHardware(uint32_t output)
{
    GDL_SAVED_OWN(0x40000000u); /* raw SW/LW: fp (saved_width_own.py) */
    const uint32_t hardware_config = 0x802582CCu;
    int32_t index;
    int32_t has_board = GVAR(int32_t, hardware_config) > 0;

    (void)gdl_call_i4(0x800CD7F4u, output, hardware_config, 0x28u, 0u);
    for (index = 0; index < GVAR(int32_t, hardware_config); ++index) {
        gaddr record = output + (uint32_t)index * 36u;
        if (GVAR(uint32_t, record + 4u) == 3u)
            GVAR(uint32_t, record + 4u) = 0u;
    }
    return (uint32_t)has_board;
}

/* 0x80105510: select the indexed board context after reporting invalid indices. */
void grSstSelect(uint32_t board)
{
    GDL_SAVED_OWN(0x40000000u); /* raw SW/LW: fp (saved_width_own.py) */
    const uint32_t board_count = 0x802582CCu;
    const uint32_t board_index = 0x80258214u;
    const uint32_t current_gc = 0x8025821Cu;
    const uint32_t framebuffer_base = 0x80258220u;
    const uint32_t context_table = 0x802582F4u;
    const uint32_t callback = 0x8021D3E4u;
    gaddr gc;

    if ((int32_t)board >= GVAR(int32_t, board_count))
        (void)gdl_call_i4(GVAR(gaddr, callback), 0x80150464u, 1u, 0u, 0u);

    GVAR(uint32_t, board_index) = board;
    gc = context_table + board * 0x31424u;
    GVAR(gaddr, current_gc) = gc;
    GVAR(uint32_t, framebuffer_base) = GVAR(uint32_t, gc + 8u) + 0x00620000u;
    (void)gdl_call_i4(0x801004FCu, 0u, 0u, 0u, 0u);
}

/* 0x80104F70 guTexCombineFunction: exact eleven-entry Glide combine-mode dispatch. */
void guTexCombineFunction(uint32_t unit, uint64_t function)
{
    /* s0-s4: grTexCombine saves and restores them (sign-extended); the error path keeps them as they came in. */
    glide_saved saved;
    glide_saved_begin(&saved, 0x001F0000u);
    if (function >= 11u) {
        /* The raw LUI/ADDIU pair sign-extends this guest message pointer. */
        (void)gdl_call_i4(GVAR(gaddr, 0x8021D3E4u), 0x80150408u, 1u, 0u, 0u);
        glide_saved_end(&saved);
        return;
    }
    glide_saved_sext(&saved, 0x001F0000u);

    switch (function) {
    case 0u:
        grTexCombine(unit, 0u, 0u, 0u, 0u, 0, 0);
        break;
    case 1u:
        grTexCombine(unit, 1u, 0u, 1u, 0u, 0, 0);
        break;
    case 2u:
        grTexCombine(unit, 3u, 8u, 3u, 8u, 0, 0);
        break;
    case 3u:
        grTexCombine(unit, 4u, 8u, 4u, 8u, 0, 0);
        break;
    case 4u:
        grTexCombine(unit, 3u, 1u, 3u, 1u, 0, 0);
        break;
    case 5u:
        grTexCombine(unit, 6u, 8u, 6u, 8u, 0, 0);
        break;
    case 6u:
        grTexCombine(unit, 7u, 12u, 7u, 12u, 0, 0);
        break;
    case 7u:
        grTexCombine(unit, 7u, 4u, 7u, 4u, 0, 0);
        break;
    case 8u:
        grTexCombine(unit, 7u, 13u, 7u, 13u, 0, 0);
        break;
    case 9u:
        grTexCombine(unit, 7u, 5u, 7u, 5u, 0, 0);
        break;
    case 10u:
        grTexCombine(unit, 0u, 0u, 0u, 0u, 1, 1);
        break;
    default:
        break;
    }
    glide_saved_end(&saved);
}

/* 0x80105084: write the per-unit texture-source value, copy its 0x70-byte
 * palette/parameter block when enabled, then visit the inclusive mip level
 * interval.  The raw helper at 0x8010516C is intentionally kept at its guest
 * call boundary. */
void FUN_80105084(uint32_t unit, uint32_t value, gaddr source)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    gaddr gc = GVAR(gaddr, G_GR_GC);
    uint32_t unit_offset = unit * 0xC4u;
    gaddr unit_gc = gc + unit_offset;
    gaddr frame = gdl_guest_frame(0x28u);
    uint32_t start;
    uint32_t limit;

    GVAR(uint32_t, frame + 0x10u) = value;
    /* This is the raw branch delay slot: the store happens for either mode. */
    GVAR(uint32_t, unit_gc + 0x410u) = value;
    if (GVAR(uint32_t, unit_gc + 0x414u) == 1u) {
        for (uint32_t offset = 0u; offset < 0x70u; offset += 0x10u) {
            uint32_t word0 = GVAR(uint32_t, source + offset);
            uint32_t word1 = GVAR(uint32_t, source + offset + 4u);
            uint32_t word2 = GVAR(uint32_t, source + offset + 8u);
            uint32_t word3 = GVAR(uint32_t, source + offset + 12u);
            GVAR(uint32_t, unit_gc + 0x450u + offset) = word0;
            GVAR(uint32_t, unit_gc + 0x454u + offset) = word1;
            GVAR(uint32_t, unit_gc + 0x458u + offset) = word2;
            GVAR(uint32_t, unit_gc + 0x45Cu + offset) = word3;
        }
    }

    /* The raw body reads the loop bounds only after its optional block copy. */
    start = GVAR(uint32_t, unit_gc + 0x43Cu);
    limit = GVAR(uint32_t, unit_gc + 0x438u);
    if ((int32_t)limit >= (int32_t)start) {
        do {
            (void)gdl_call_i4(0x8010516Cu, unit, start, frame + 0x10u, 0u);
            /* The original reloads this field after every helper call. */
            limit = GVAR(uint32_t, unit_gc + 0x438u);
            ++start; /* addiu wraps in the 32-bit MIPS register. */
        } while ((int32_t)limit >= (int32_t)start);
    }
    gdl_guest_frame_release();
}

/* 0x8010516C: calculate the source address, bridge the real mipmap download
 * wrapper with its four O32 stack words, then advance the caller's saved
 * value using the selected mip-size table entry. */
void FUN_8010516c(uint32_t unit, uint64_t level, gaddr saved_value_ptr)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    gaddr gc = GVAR(gaddr, G_GR_GC);
    uint32_t unit_offset = unit * 0xC4u;
    gaddr s0 = gc + unit_offset + 0x3FCu;
    gaddr frame = gdl_guest_frame(0x30u);
    uint32_t even_odd = GVAR(uint32_t, s0 + 0x48u);
    uint32_t source_lod;
    uint32_t source_aspect;
    uint32_t source_format;
    uint32_t base_address;
    uint32_t saved_for_download;
    gdl_guest_regs download = {0};

    /* 801051B0's fifth argument is first materialized at helper sp+0x10. */
    GVAR(uint32_t, frame + 0x10u) = even_odd;
    source_lod = GVAR(uint32_t, s0 + 0x40u);
    source_aspect = GVAR(uint32_t, s0 + 0x10u);
    source_format = GVAR(uint32_t, s0 + 0x18u);
    base_address = _grTexCalcBaseAddress(0u, source_lod, (int32_t)source_aspect,
                                         (int32_t)source_format, even_odd);

    /* Raw order reloads these arguments after _grTexCalcBaseAddress. */
    download.a[0] = GVAR(uint32_t, s0 + 0x44u);
    download.a[1] = GVAR(uint32_t, s0 + 0x4Cu) - base_address;
    download.a[2] = (uint32_t)level;
    download.a64[2] = level;
    download.a64_mask = 1u << 2;
    download.a[3] = GVAR(uint32_t, s0 + 0x40u);
    download.stack[0] = GVAR(uint32_t, s0 + 0x10u);
    download.stack[1] = GVAR(uint32_t, s0 + 0x18u);
    download.stack[2] = GVAR(uint32_t, s0 + 0x48u);
    saved_for_download = GVAR(uint32_t, saved_value_ptr);
    download.stack[3] = saved_for_download;
    download.stack_words = 4u;
    gdl_guest_call(0x80105BDCu, &download);

    /* The raw tail reloads the aspect, saved value, and format after download. */
    uint32_t tail_aspect = GVAR(uint32_t, s0 + 0x10u);
    uint32_t mip_table_index = GVAR(uint32_t, 0x80150484u + tail_aspect * 4u);
    uint32_t saved_after_download = GVAR(uint32_t, saved_value_ptr);
    int32_t format_after_download = (int32_t)GVAR(uint32_t, s0 + 0x18u);
    uint32_t mip_size = GVAR(uint32_t, 0x801504A0u + (mip_table_index << 6) +
                            ((uint32_t)level << 2));
    uint32_t advance = format_after_download < 8 ? mip_size : mip_size << 1;
    GVAR(uint32_t, saved_value_ptr) = saved_after_download + advance;
    gdl_guest_frame_release();
}

/* 0x80105BDC grTexDownloadMipMapLevel: repack its O32 frame for the partial upload leaf. */
void FUN_80105bdc(uint64_t a0, uint64_t a1, uint64_t level, uint64_t a3,
                  uint32_t stack0, uint32_t stack1,
                  uint32_t stack2, uint32_t stack3)
{
    uint32_t aspect_lod_index = stack0 * 9u + (uint32_t)level;
    uint32_t table_offset = aspect_lod_index << 3;
    uint32_t table_value = GVAR(uint32_t, 0x801505A0u + table_offset + 4u);
    uint32_t amount_minus_one = table_value - 1u;
    gaddr frame = gdl_guest_frame(0x30u);
    gdl_guest_regs leaf = {0};

    leaf.a[0] = (uint32_t)a0;
    leaf.a[1] = (uint32_t)a1;
    leaf.a[2] = (uint32_t)level;
    leaf.a[3] = (uint32_t)a3;
    leaf.a64[0] = a0;
    leaf.a64[1] = a1;
    leaf.a64[2] = level;
    leaf.a64[3] = a3;
    leaf.a64_mask = 0x0Fu;
    leaf.stack[0] = stack0;
    leaf.stack[1] = stack1;
    leaf.stack[2] = stack2;
    leaf.stack[3] = stack3;
    leaf.stack[4] = 0u;
    leaf.stack[5] = amount_minus_one;
    leaf.stack_words = 6u;
    gdl_guest_call(0x800FA72Cu, &leaf);
    (void)frame;
    gdl_guest_frame_release();
}

/* 0x801057A4 gu_misc texture-memory size helper; raw operands retain MIPS64 compare width. */
static int glide_mips_signed64_lt(uint64_t lhs, uint64_t rhs)
{
    const uint64_t sign_bit = UINT64_C(0x8000000000000000);
    return (lhs ^ sign_bit) < (rhs ^ sign_bit);
}

static uint64_t glide_mips_sign_extend_word(uint32_t value)
{
    return (uint64_t)((int64_t)(value ^ UINT32_C(0x80000000)) - INT64_C(0x80000000));
}

uint64_t FUN_801057a4(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3,
                      uint32_t stack0)
{
    uint32_t row = (uint32_t)a2;
    if (!glide_mips_signed64_lt(a2, 4u))
        row = 6u - (uint32_t)a2;
    uint32_t row_offset = row << 6;
    uint32_t total = 0u;

    if (stack0 == 3u) {
        uint32_t next_lod = (uint32_t)a0 + 1u;
        uint32_t next_size = GVAR(uint32_t, 0x80214710u + row_offset + (next_lod << 2));
        uint32_t current_size = GVAR(uint32_t, 0x80214710u + row_offset + ((uint32_t)a1 << 2));
        total = next_size - current_size;
    } else {
        uint32_t parity_flip = (((stack0 ^ 1u) < 1u) ? 1u : 0u);
        if (!glide_mips_signed64_lt(a0, a1)) {
            uint64_t index = a1;
            uint32_t table_index_offset = ((uint32_t)index << 2) + row_offset;
            do {
                if ((((uint32_t)index ^ parity_flip) & 1u) != 0u)
                    total += GVAR(uint32_t, 0x801507C4u + table_index_offset);
                index = glide_mips_sign_extend_word((uint32_t)index + 1u);
                table_index_offset += 4u;
            } while (!glide_mips_signed64_lt(a0, index));
        }
    }

    if (!glide_mips_signed64_lt(a3, 8u))
        total <<= 1;
    uint32_t rounded = (total + 7u) & UINT32_C(0xFFFFFFF8);
    return glide_mips_sign_extend_word(rounded);
}

uint64_t FUN_801059f0(uint64_t a0, uint64_t info)
{
    gaddr frame = gdl_guest_frame(0x20u);
    /* Raw SW a0,0x10(sp) precedes every load through a1; keep that alias order. */
    GVAR(uint32_t, frame + 0x10u) = (uint32_t)a0;

    gaddr info_addr = (gaddr)info;
    uint32_t lod0 = GVAR(uint32_t, info_addr + 0x00u);
    uint32_t lod1 = GVAR(uint32_t, info_addr + 0x04u);
    uint32_t aspect = GVAR(uint32_t, info_addr + 0x08u);
    uint32_t format = GVAR(uint32_t, info_addr + 0x0Cu);
    uint64_t result = FUN_801057a4(glide_mips_sign_extend_word(lod0),
                                   glide_mips_sign_extend_word(lod1),
                                   glide_mips_sign_extend_word(aspect),
                                   glide_mips_sign_extend_word(format),
                                   (uint32_t)a0);
    gdl_guest_frame_release();
    return result;
}

/* 0x80105A24 grTexDownloadMipMap: preserve the raw callback, frame, and per-LOD packet order. */
void FUN_80105a24(uint64_t tmu, uint64_t start, uint64_t even_odd, uint64_t info)
{
    GDL_SAVED_OWN(0x40FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 fp (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(0x48u);
    gaddr info_addr = (gaddr)info;
    uint64_t required = FUN_801059f0(even_odd, info);
    uint64_t endword = glide_mips_sign_extend_word((uint32_t)start + (uint32_t)required);

    if (start <= UINT64_C(0x001FFFFF) && endword > UINT64_C(0x00200000)) {
        gaddr callback = GVAR(gaddr, 0x8021D3E4u);
        gdl_guest_regs callback_regs = {0};
        callback_regs.a[0] = 0x801508C4u;
        callback_regs.a[1] = 1u;
        callback_regs.a64[0] = UINT64_C(0xFFFFFFFF801508C4);
        callback_regs.a64[1] = UINT64_C(1);
        callback_regs.a64_mask = 3u;
        gdl_guest_call(callback, &callback_regs);
    }

    uint64_t lod_index = glide_mips_sign_extend_word(
        GVAR(uint32_t, info_addr + 0x04u));
    uint64_t lod_top = glide_mips_sign_extend_word(
        GVAR(uint32_t, info_addr + 0x00u));
    uint64_t data_word = glide_mips_sign_extend_word(
        GVAR(uint32_t, info_addr + 0x10u));

    if (!glide_mips_signed64_lt(lod_top, lod_index)) {
        uint32_t lod_offset = (uint32_t)lod_index << 2;

        for (;;) {
            /* Raw stack stores are kept in order around the later LW at info+4. */
            uint32_t aspect_for_call = GVAR(uint32_t, info_addr + 0x08u);
            GVAR(uint32_t, frame + 0x10u) = aspect_for_call;
            uint32_t format_for_call = GVAR(uint32_t, info_addr + 0x0Cu);
            GVAR(uint32_t, frame + 0x18u) = (uint32_t)even_odd;
            GVAR(uint32_t, frame + 0x1Cu) = (uint32_t)data_word;
            GVAR(uint32_t, frame + 0x14u) = format_for_call;
            uint64_t large_lod_arg = glide_mips_sign_extend_word(
                GVAR(uint32_t, info_addr + 0x04u));

            gdl_guest_regs download = {0};
            download.a[0] = (uint32_t)tmu;
            download.a[1] = (uint32_t)start;
            download.a[2] = (uint32_t)lod_index;
            download.a[3] = (uint32_t)large_lod_arg;
            download.a64[0] = tmu;
            download.a64[1] = start;
            download.a64[2] = lod_index;
            download.a64[3] = large_lod_arg;
            download.a64_mask = 0x0Fu;
            download.stack[0] = GVAR(uint32_t, frame + 0x10u);
            download.stack[1] = GVAR(uint32_t, frame + 0x14u);
            download.stack[2] = GVAR(uint32_t, frame + 0x18u);
            download.stack[3] = GVAR(uint32_t, frame + 0x1Cu);
            download.stack_words = 4u;
            gdl_guest_call(0x80105BDCu, &download);

            /* Raw reloads these fields after the nested upload can mutate memory. */
            uint64_t format_after_call = glide_mips_sign_extend_word(
                GVAR(uint32_t, info_addr + 0x0Cu));
            uint32_t aspect_after_call = GVAR(uint32_t, info_addr + 0x08u);
            uint32_t table_row = GVAR(uint32_t,
                0x80150484u + (aspect_after_call << 2));
            uint32_t table_offset = (table_row << 6) + lod_offset;
            uint32_t size = GVAR(uint32_t, 0x801504A0u + table_offset);
            if (!glide_mips_signed64_lt(format_after_call, UINT64_C(8)))
                size <<= 1;
            data_word = glide_mips_sign_extend_word((uint32_t)data_word + size);

            lod_top = glide_mips_sign_extend_word(
                GVAR(uint32_t, info_addr + 0x00u));
            lod_index = glide_mips_sign_extend_word((uint32_t)lod_index + 1u);
            lod_offset += 4u;
            if (glide_mips_signed64_lt(lod_top, lod_index))
                break;
        }
    }

    gdl_guest_frame_release();
}

/* 0x80105B98 dispatches the two raw level-upload call ABIs by full-width selector. */
uint64_t FUN_80105b98(uint64_t tmu, uint64_t selector, uint64_t start, uint64_t lod)
{
    gaddr frame = gdl_guest_frame(0x20u);
    uint64_t lod_reg = lod;
    uint64_t stack_lod = glide_mips_sign_extend_word(
        GVAR(uint32_t, frame + 0x30u));
    uint64_t result;

    if (selector == UINT64_C(2)) {
        gdl_guest_regs partial = {0};
        partial.a[0] = (uint32_t)tmu;
        partial.a[1] = (uint32_t)start;
        partial.a[2] = (uint32_t)lod_reg;
        partial.a[3] = (uint32_t)stack_lod;
        partial.a64[0] = tmu;
        partial.a64[1] = start;
        partial.a64[2] = lod_reg;
        partial.a64[3] = stack_lod;
        partial.a64_mask = 0x0Fu;
        gdl_guest_call(0x800FA394u, &partial);
        result = partial.v0_64;
    } else {
        /* Raw SW a3,0x10(sp) copies the loaded caller word into outgoing stack. */
        GVAR(uint32_t, frame + 0x10u) = (uint32_t)stack_lod;
        gdl_guest_regs full = {0};
        full.a[0] = (uint32_t)tmu;
        full.a[1] = (uint32_t)selector;
        full.a[2] = (uint32_t)start;
        full.a[3] = (uint32_t)lod_reg;
        full.a64[0] = tmu;
        full.a64[1] = selector;
        full.a64[2] = start;
        full.a64[3] = lod_reg;
        full.a64_mask = 0x0Fu;
        full.stack[0] = GVAR(uint32_t, frame + 0x10u);
        full.stack_words = 1u;
        gdl_guest_call(0x800FA1E4u, &full);
        result = full.v0_64;
    }
    gdl_guest_frame_release();
    return result;
}
