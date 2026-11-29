/* Original 0x80105CF0 command-FIFO room accounting. */
#include "glide_api.h"

static uint32_t fifo_rd32(uint32_t pc, uint32_t address)
{
    return (uint32_t)gdl_guest_bus_read_at(pc, 0u, address, 4u);
}

static void fifo_wr32(uint32_t pc, unsigned delay_slot, uint32_t address,
                      uint32_t value)
{
    gdl_guest_bus_write_at(pc, delay_slot, address, 4u, value);
}

static int fifo_slt(uint32_t left, uint32_t right)
{
    return (left ^ UINT32_C(0x80000000)) < (right ^ UINT32_C(0x80000000));
}

static uint64_t fifo_sx32(uint32_t value)
{
    return (uint64_t)(int64_t)(int32_t)value;
}

uint32_t FUN_80105cf0(uint32_t bytes, uint32_t file, uint32_t line)
{
    (void)file;
    (void)line;
    uint64_t a0 = gdl_guest_gpr_read64(4u);
    uint64_t a1 = gdl_guest_gpr_read64(5u);
    uint64_t a3 = gdl_guest_gpr_read64(7u);
    uint64_t t0 = gdl_guest_gpr_read64(8u);
    uint64_t t1 = gdl_guest_gpr_read64(9u);
    uint32_t t2 = 0u;
    uint64_t t3 = gdl_guest_gpr_read64(11u);
    uint32_t t4 = 0u;
    uint64_t t5 = gdl_guest_gpr_read64(13u);
    uint64_t t6 = gdl_guest_gpr_read64(14u);
    uint64_t t7 = gdl_guest_gpr_read64(15u);
    uint64_t t8 = gdl_guest_gpr_read64(24u);
    uint64_t t9 = gdl_guest_gpr_read64(4u);
    uint32_t gc = fifo_rd32(0x80105CF4u, G_GR_GC);
    uint32_t limit = fifo_rd32(0x80105CFCu, gc + 0x384u);
    uint32_t available = fifo_rd32(0x80105D00u, gc + 0x380u);
    uint32_t room = fifo_rd32(0x80105D04u, gc + 0x37Cu);
    uint32_t trim = (fifo_slt(available, limit) ? available : limit) - room;
    available -= trim;
    limit -= trim;
    a0 = fifo_sx32(available);
    a1 = fifo_sx32(trim);
    fifo_wr32(0x80105D1Cu, 0u, gc + 0x380u, available);
    fifo_wr32(0x80105D24u, 0u, gc + 0x384u, limit);

    t2 = fifo_rd32(0x80105D28u, gc + 0x380u);
    t4 = fifo_rd32(0x80105D2Cu, gc + 0x378u);
    int prepared = 0;
    for (;;) {
        if (fifo_slt(t2, (uint32_t)t9)) {
            if (!prepared) {
                t8 = fifo_sx32(fifo_rd32(0x80105D3Cu, gc + 4u));
                t6 = fifo_sx32(fifo_rd32(0x80105D40u, gc + 0x368u));
                t5 = fifo_sx32(fifo_rd32(0x80105D44u, gc + 0x360u));
                t7 = fifo_sx32(fifo_rd32(0x80105D48u, gc + 0x3F4u));
                prepared = 1;
            }
            do {
                uint32_t status = fifo_rd32(0x80105D4Cu, (uint32_t)t8 + 0x1E8u);
                uint32_t next = t5 + (status - (uint32_t)t6);
                uint32_t delta1 = next - t4;
                a1 = fifo_sx32(delta1);
                if (t7 != 0u) {
                    uint32_t tmu = fifo_rd32(0x80105D60u, gc + 0x10u);
                    uint32_t status2 = fifo_rd32(0x80105D64u, tmu + 0x1E8u);
                    uint32_t next2 = t5 + (status2 - (uint32_t)t6);
                    uint32_t delta2 = next2 - t4;
                    t3 = fifo_sx32(next2);
                    uint32_t adjusted2 = delta2;
                    if (delta2 & UINT32_C(0x80000000)) {
                        uint32_t ring = fifo_rd32(0x80105D80u, gc + 0x36Cu);
                        adjusted2 = delta2 + ring - UINT32_C(0x20);
                    }
                    a3 = fifo_sx32(adjusted2);
                    t1 = fifo_sx32(delta1);
                    uint32_t adjusted1 = delta1;
                    if (delta1 & UINT32_C(0x80000000)) {
                        uint32_t ring = fifo_rd32(0x80105D94u, gc + 0x36Cu);
                        adjusted1 = delta1 + ring - UINT32_C(0x20);
                        t1 = fifo_sx32(adjusted1);
                    }
                    a0 = fifo_sx32(delta2);
                    if (fifo_slt(adjusted2, adjusted1)) {
                        a1 = fifo_sx32(delta2);
                        next = next2;
                    }
                }
                t0 = fifo_sx32(next);
                t2 += (uint32_t)a1;
                if (next < t4) {
                    uint32_t ring = fifo_rd32(0x80105DC0u, gc + 0x36Cu);
                    t2 += ring - UINT32_C(0x20);
                }
                t4 = fifo_sx32(next);
            } while (fifo_slt(t2, (uint32_t)t9));
        }
        fifo_wr32(0x80105DDCu, 0u, gc + 0x378u, t4);
        fifo_wr32(0x80105DE8u, 1u, gc + 0x380u, t2);
        uint32_t current_limit = fifo_rd32(0x80105DD8u, gc + 0x384u);
        if (fifo_slt((uint32_t)t9, current_limit)) {
            room = fifo_slt(t2, current_limit) ? t2 : current_limit;
            t2 = room;
            fifo_wr32(0x80105E30u, 1u, gc + 0x37Cu, room);
            gdl_guest_gpr_out_set(2u, fifo_sx32(room));
            gdl_guest_gpr_out_set(3u, fifo_sx32(current_limit));
            gdl_guest_gpr_out_set(4u, a0);
            gdl_guest_gpr_out_set(5u, a1);
            gdl_guest_gpr_out_set(6u, fifo_sx32(gc));
            gdl_guest_gpr_out_set(7u, a3);
            gdl_guest_gpr_out_set(8u, t0);
            gdl_guest_gpr_out_set(9u, t1);
            gdl_guest_gpr_out_set(10u, fifo_sx32(t2));
            gdl_guest_gpr_out_set(11u, t3);
            gdl_guest_gpr_out_set(12u, fifo_sx32(t4));
            gdl_guest_gpr_out_set(13u, t5);
            gdl_guest_gpr_out_set(14u, t6);
            gdl_guest_gpr_out_set(15u, t7);
            gdl_guest_gpr_out_set(24u, t8);
            gdl_guest_gpr_out_set(25u, t9);
            return room;
        }
        uint32_t write_ptr = fifo_rd32(0x80105DECu, gc + 0x374u);
        uint32_t marker = fifo_rd32(0x80105DF0u, gc + 0x370u);
        fifo_wr32(0x80105DF4u, 0u, write_ptr, marker);
        t2 -= current_limit;
        fifo_wr32(0x80105E04u, 0u, gc + 0x380u, t2);
        uint32_t ring = fifo_rd32(0x80105E08u, gc + 0x36Cu);
        uint32_t start = fifo_rd32(0x80105E0Cu, gc + 0x360u);
        current_limit = ring - UINT32_C(0x20);
        fifo_wr32(0x80105E14u, 0u, gc + 0x384u, current_limit);
        fifo_wr32(0x80105E18u, 1u, gc + 0x374u, start);
        /* Continue at 0x80105D28, matching the original wrap retry. */
        t2 = fifo_rd32(0x80105D28u, gc + 0x380u);
        t4 = fifo_rd32(0x80105D2Cu, gc + 0x378u);
    }
}
