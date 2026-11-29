/* DCS queue-node setup and positioned read at raw entry 0x800D66D4. */
#include "audio/dcs_queue_install.h"
#include "engine/gdl_engine.h"

#define DQI_W32(a) GVAR(uint32_t, (a))
#define DQI_H16(a) GVAR(uint16_t, (a))

enum {
    DQI_FLAGS = 0x8020FCF0u,
    DQI_INDEX = 0x8020FD00u,
    DQI_CURSOR = 0x8020FD04u,
    DQI_TABLE = 0x8020FD08u,
    DQI_LIMITS = 0x8020FD28u,
    DQI_ACTIVE = 1u,
    DQI_CLEAR_CURSOR = 4u,
    DQI_QIO_READ_AT_POSITION = 0x800E8948u
};

static uint64_t dqi_call_qio(gaddr ioq, uint32_t position,
                             uint32_t buffer, uint32_t length)
{
    gdl_guest_regs regs = { 0 };
    const uint32_t args[4] = { ioq, position, buffer, length };
    for (uint32_t i = 0; i < 4u; ++i) {
        regs.a[i] = args[i];
        regs.a64[i] = (uint64_t)(int64_t)(int32_t)args[i];
    }
    regs.a64_mask = 0x0Fu;
    gdl_guest_call(DQI_QIO_READ_AT_POSITION, &regs);
    return regs.v0_64;
}

uint64_t DcsQueueInstall(uint64_t queue_node64)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    (void)gdl_guest_frame(0x18u);
    const gaddr queue_node = (gaddr)queue_node64;
    uint64_t result = 0u;

    const uint16_t flags = DQI_H16(DQI_FLAGS);
    if ((flags & DQI_ACTIVE) != 0u) {
        const uint32_t limit_index = DQI_W32(DQI_INDEX);
        const uint32_t position = DQI_W32(DQI_CURSOR);
        const uint32_t limit = DQI_W32(DQI_LIMITS + (limit_index << 2));

        if (position >= limit &&
            (DQI_H16(DQI_FLAGS) & DQI_CLEAR_CURSOR) != 0u)
            DQI_W32(DQI_CURSOR) = 0u;

        DQI_W32(queue_node + 4u) = 1u;

        /* The store above may alias the global index.  The original reloads it
         * after publishing this queue-node state. */
        const uint32_t table_index = DQI_W32(DQI_INDEX);
        const uint32_t table_value = DQI_W32(DQI_TABLE + (table_index << 2));
        DQI_W32(queue_node + 0x20u) = table_value;

        const uint32_t ioq = queue_node + 0x14u;
        const uint32_t read_position = DQI_W32(DQI_CURSOR);
        const uint32_t buffer = DQI_W32(queue_node + 0x10u);
        const uint64_t io_result = dqi_call_qio(ioq, read_position,
                                                 buffer, 0x4000u);
        (void)io_result;

        /* The raw routine reloads the cursor after the child call and uses a
         * 32-bit ADDIU result, which is sign-extended in v0. */
        const uint32_t cursor_after_qio = DQI_W32(DQI_CURSOR);
        const uint32_t next_cursor = cursor_after_qio + 0x4000u;
        DQI_W32(DQI_CURSOR) = next_cursor;
        result = (uint64_t)(int64_t)(int32_t)next_cursor;
    }

    gdl_guest_frame_release();
    return result;
}
