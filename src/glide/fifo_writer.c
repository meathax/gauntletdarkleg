/* 0x80105C48: append one command-FIFO register/value packet. */
#include "glide_api.h"

static uint32_t fifo_writer_rd32(uint32_t pc, uint32_t address)
{
    return (uint32_t)gdl_guest_bus_read_at(pc, 0u, address, 4u);
}

static void fifo_writer_wr32(uint32_t pc, uint32_t address, uint32_t value)
{
    gdl_guest_bus_write_at(pc, 0u, address, 4u, value);
}

static uint64_t fifo_writer_sx32(uint32_t value)
{
    return (uint64_t)(int64_t)(int32_t)value;
}

static int fifo_writer_slt(uint32_t left, uint32_t right)
{
    return (left ^ UINT32_C(0x80000000)) < (right ^ UINT32_C(0x80000000));
}

void FUN_80105c48(uint64_t register_address, uint64_t value)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(0x20u);
    uint64_t entry_s0 = gdl_guest_gpr_read64(16u);
    uint64_t entry_s1 = gdl_guest_gpr_read64(17u);
    uint64_t entry_s2 = gdl_guest_gpr_read64(18u);
    uint64_t entry_ra = gdl_guest_gpr_read64(31u);
    uint64_t entry_a3 = gdl_guest_gpr_read64(7u);
    fifo_writer_wr32(0x80105C50u, frame + 0x10u, (uint32_t)entry_s0);
    uint32_t gc = fifo_writer_rd32(0x80105C54u, G_GR_GC);
    fifo_writer_wr32(0x80105C58u, frame + 0x14u, (uint32_t)entry_s1);
    fifo_writer_wr32(0x80105C60u, frame + 0x18u, (uint32_t)entry_s2);
    fifo_writer_wr32(0x80105C64u, frame + 0x1Cu, (uint32_t)entry_ra);
    uint32_t room = fifo_writer_rd32(0x80105C68u, gc + 0x37Cu);
    if (fifo_writer_slt(room, 8u)) {
        gdl_guest_regs make_room = {{8u, 0x80150930u, 0x1F0u, 0u}};
        make_room.a64[3] = entry_a3;
        make_room.a64_mask = 1u << 3;
        make_room.use_s0_64 = 1u;
        make_room.s0_64 = fifo_writer_sx32(gc);
        make_room.use_s1_64 = 1u;
        make_room.s1_64 = register_address;
        make_room.use_s2_64 = 1u;
        make_room.s2_64 = value;
        gdl_guest_call_at(FN_GR_MAKE_ROOM, &make_room,
                          1u, 0x80105C8Cu, frame);
    }

    uint32_t fbi = fifo_writer_rd32(0x80105C94u, gc + 4u);
    uint32_t fifo = fifo_writer_rd32(0x80105C98u, gc + 0x374u);
    uint32_t diff = (uint32_t)register_address - fbi;
    uint32_t index = diff >> 2;
    if (diff & UINT32_C(0x80000000)) index |= UINT32_C(0xC0000000);
    uint32_t header = (index << 3) | UINT32_C(0x10001);
    fifo_writer_wr32(0x80105CACu, fifo, header);
    fifo_writer_wr32(0x80105CB0u, fifo + 4u, (uint32_t)value);
    uint32_t new_fifo = fifo_writer_rd32(0x80105CB4u, gc + 0x374u) + 8u;
    room = fifo_writer_rd32(0x80105CB8u, gc + 0x37Cu) - 8u;
    fifo_writer_wr32(0x80105CC4u, gc + 0x374u, new_fifo);
    fifo_writer_wr32(0x80105CC8u, gc + 0x37Cu, room);

    uint32_t saved_ra = fifo_writer_rd32(0x80105CCCu, frame + 0x1Cu);
    uint32_t saved_s2 = fifo_writer_rd32(0x80105CD0u, frame + 0x18u);
    uint32_t saved_s1 = fifo_writer_rd32(0x80105CD4u, frame + 0x14u);
    uint32_t saved_s0 = fifo_writer_rd32(0x80105CD8u, frame + 0x10u);
    gdl_guest_gpr_out_set(2u, fifo_writer_sx32(new_fifo));
    gdl_guest_gpr_out_set(3u, fifo_writer_sx32(room));
    gdl_guest_gpr_out_set(4u, UINT64_C(0x10001));
    gdl_guest_gpr_out_set(16u, fifo_writer_sx32(saved_s0));
    gdl_guest_gpr_out_set(17u, fifo_writer_sx32(saved_s1));
    gdl_guest_gpr_out_set(18u, fifo_writer_sx32(saved_s2));
    gdl_guest_gpr_out_set(31u, fifo_writer_sx32(saved_ra));
    gdl_guest_frame_release();
}
