#include "glide_hw.h"
#include "glide_api.h"
#include "../include/gdl_guest.h"

static void sst1init_request_fifo(uint32_t required, uint32_t line)
{
    gdl_guest_regs nested = {0};
    nested.a[0] = required;
    nested.a[1] = 0x8014FDF4u;
    nested.a[2] = line;
    gdl_guest_call(0x80105CF0u, &nested);
}

/* 0x800FA6E8: dispatch NCC tables through their original helper and palette
 * tables through the palette helper, preserving the caller's stack argument.
 */
void grTexDownloadTable(uint32_t tmu, uint32_t table, gaddr data)
{
    gdl_guest_regs nested = {0};
    glide_saved saved; /* s5-s7 and fp are saved only by the NCC helper (s0-s4 by both: word-restored) */
    nested.a[0] = tmu;
    glide_saved_begin(&saved, 0x40E00000u);

    if (table == 2u) {
        nested.a[1] = data;
        nested.a[2] = 0;
        nested.a[3] = 0xFFu;
        glide_saved_call(&saved, 0x800FA394u, &nested);
    } else {
        nested.a[1] = table;
        nested.a[2] = data;
        nested.a[3] = 0;
        nested.stack[0] = 11u;
        nested.stack_words = 1;
        glide_saved_call(&saved, 0x800FA1E4u, &nested);
    }
    glide_saved_end(&saved);
}

/* 0x800FA1E4: download one 12-word NCC table to the command FIFO. */
void sst1init_800fa1e4(uint32_t tmu, uint32_t table, gaddr data,
                       uint32_t start, uint32_t end)
{
    GDL_SAVED_OWN(0x001F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 (saved_width_own.py) */
    gaddr sst = GVAR(gaddr, 0x8025821Cu);
    gaddr state_slot = sst + 0x3B8u + (tmu * 7u + table) * 4u;
    uint32_t free_bytes;
    uint32_t line;

    if (data == 0)
        return;

    GVAR(uint32_t, 0x802582ACu) += 1u;
    GVAR(uint32_t, 0x802582B0u) += ((end - start) + 1u) * 4u;
    if (GVAR(uint32_t, state_slot) == data)
        return;

    free_bytes = GVAR(uint32_t, sst + 0x37Cu);
    line = table == 0u ? 0x99u : 0xA1u;
    if (free_bytes < 0x34u)
        sst1init_request_fifo(0x34u, line);

    gaddr fifo = GVAR(gaddr, sst + 0x374u);
    uint32_t command = (0x1000u << (tmu & 31u)) |
                       (table == 0u ? 0x07FF864Cu : 0x07FF86ACu);
    GPTR(uint32_t, fifo)[0] = command;
    for (uint32_t i = 0; i < 12u; ++i)
        GPTR(uint32_t, fifo)[i + 1u] = GPTR(const uint32_t, data + 0x40u)[i];

    GVAR(gaddr, sst + 0x374u) = fifo + 0x34u;
    GVAR(uint32_t, sst + 0x37Cu) -= 0x34u;
    GVAR(uint32_t, state_slot) = data;
}

static uint32_t sst1init_palette_word(uint32_t index, uint32_t color)
{
    return ((index & 0xFEu) << 23) | (color & 0x00FFFFFFu) | 0x80000000u;
}

static void sst1init_emit_palette_block(gaddr sst, gaddr data,
                                        uint32_t start, uint32_t count,
                                        uint32_t command, uint32_t line)
{
    uint32_t words = count + 1u;
    uint32_t bytes = words * 4u;
    if ((int32_t)GVAR(uint32_t, sst + 0x37Cu) < (int32_t)bytes)
        sst1init_request_fifo(bytes, line);

    gaddr fifo = GVAR(gaddr, sst + 0x374u);
    GPTR(uint32_t, fifo)[0] = command;
    for (uint32_t i = 0; i < count; ++i) {
        uint32_t index = start + i;
        uint32_t color = GPTR(const uint32_t, data)[index];
        GPTR(uint32_t, fifo)[i + 1u] = sst1init_palette_word(index, color);
    }
    GVAR(gaddr, sst + 0x374u) = fifo + bytes;
    GVAR(uint32_t, sst + 0x37Cu) -= bytes;
}

/* 0x800FA394: emit the leading partial, aligned eight-entry blocks, and tail. */
void sst1init_800fa394(uint32_t tmu, gaddr table_data,
                       uint32_t start, uint32_t end)
{
    GDL_SAVED_OWN(0x40FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 fp (saved_width_own.py) */
    gaddr sst = GVAR(gaddr, 0x8025821Cu);
    uint32_t mode = 2u << (tmu & 31u);
    uint32_t aligned_end = end & ~7u;
    uint32_t first_boundary = (start + 8u) & ~7u;
    uint32_t first_end = first_boundary - 1u;

    GVAR(uint32_t, 0x802582ACu) += 1u;
    GVAR(uint32_t, 0x802582B0u) += (end - start + 1u) * 4u;

    if (end < first_end)
        first_end = end;
    if ((start & 7u) != 0u || end < first_boundary) {
        uint32_t count = first_end - start + 1u;
        uint32_t mask = 0xFFu >> ((8u - count) & 31u);
        uint32_t command = (mask << 15) | (((start & 7u) << 3) + 0x668u) |
                           (mode << 11) | 4u;
        sst1init_emit_palette_block(sst, table_data, start, count, command, 0x102u);
        start += count;
    }

    while (start < aligned_end) {
        uint32_t command = (mode << 11) | 0x7F866Cu;
        sst1init_emit_palette_block(sst, table_data, start, 8u, command, 0x10Fu);
        start += 8u;
    }

    if (start <= end) {
        uint32_t count = end - aligned_end + 1u;
        uint32_t mask = 0xFFu >> ((8u - count) & 31u);
        uint32_t command = (mask << 15) | 0x668u | (mode << 11) | 4u;
        sst1init_emit_palette_block(sst, table_data, start, count, command, 0x11Du);
    }
}
