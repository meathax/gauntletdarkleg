/* Completion callback installed by DcsReadDone at 0x800D52D0. */
#include "audio/dcs_read_complete.h"
#include "engine/gdl_engine.h"

#define W32(a) GVAR(uint32_t, (a))
#define H16(a) GVAR(uint16_t, (a))

enum {
    DCRD_FORMAT_FLAG = 0x8020E26Cu,
    DCRD_WORDCOUNT = 0x8020E29Cu,
    DCRD_DATA_BIAS = 0x8020E2A0u,
    DCRD_RECORD_BASE = 0x8020E2A4u,
    DCRD_DATA_LIMIT = 0x8020E2A8u,
    DCRD_CHECKSUM = 0x8020E28Cu,
    DCRD_FILE_OFFSET = 0x8020E49Cu,
    DCRD_STATE = 0x8020E264u,
    DCRD_TABLE = 0x8020FF50u
};

static uint64_t dcrd_call0(gaddr fn)
{
    gdl_guest_regs regs = { 0 };
    gdl_guest_call(fn, &regs);
    return regs.v0_64;
}

static uint64_t dcrd_call1(gaddr fn, uint64_t a0)
{
    gdl_guest_regs regs = { 0 };
    regs.a[0] = (uint32_t)a0;
    regs.a64[0] = a0;
    regs.a64_mask = 1u;
    gdl_guest_call(fn, &regs);
    return regs.v0_64;
}

static uint64_t dcrd_call3(gaddr fn, uint64_t a0, uint32_t a1, uint32_t a2)
{
    gdl_guest_regs regs = { 0 };
    regs.a[0] = (uint32_t)a0;
    regs.a64[0] = a0;
    regs.a[1] = a1;
    regs.a64[1] = (uint64_t)(int64_t)(int32_t)a1;
    regs.a[2] = a2;
    regs.a64[2] = (uint64_t)(int64_t)(int32_t)a2;
    regs.a64_mask = 7u;
    gdl_guest_call(fn, &regs);
    return regs.v0_64;
}

static uint32_t dcrd_asr1(uint32_t value)
{
    return (value >> 1) | (value & 0x80000000u);
}

static uint64_t dcrd_error(uint64_t old_transaction, uint32_t result, uint32_t code)
{
    return dcrd_call3(DCS_READ_COMPLETE_ASYNC_ERROR, old_transaction, result, code);
}

static uint64_t dcrd_body(uint64_t transaction64)
{
    const gaddr transaction = (gaddr)transaction64;
    (void)dcrd_call1(DCS_READ_COMPLETE_TIMER_STOP, (uint64_t)(int64_t)(int32_t)(transaction + 0x14u));

    const uint16_t status = H16(transaction + 0x30u);
    const uint64_t old_transaction64 =
        (uint64_t)(int64_t)(int32_t)W32(transaction + 0x5Cu);
    (void)dcrd_call1(DCS_READ_COMPLETE_FREE, transaction64);
    if (status != 1u)
        return dcrd_error(old_transaction64, H16(transaction + 0x30u), DCS_READ_COMPLETE_STATUS_ERROR);

    const gaddr old_transaction = (gaddr)old_transaction64;
    const gaddr request = (gaddr)W32(old_transaction + 0x20u);
    const gaddr source = (gaddr)W32(request + 0x10u);
    const uint32_t format_before_alloc = W32(DCRD_FORMAT_FLAG);
    const uint32_t count = format_before_alloc != 0u ? 1u : H16(source + 0x80u);
    H16(request + 2u) = (uint16_t)count;
    if (count > 0x3000u)
        return dcrd_error(old_transaction64, 2u, DCS_READ_COMPLETE_OVERSIZE_ERROR);

    const uint64_t allocation64 = dcrd_call0(DCS_READ_COMPLETE_ALLOC);
    if (allocation64 == 0u)
        return dcrd_error(old_transaction64, 2u, DCS_READ_COMPLETE_ALLOC_ERROR);
    const gaddr entry = (gaddr)allocation64;
    const uint32_t format_after_alloc = W32(DCRD_FORMAT_FLAG);

    uint32_t t0;
    uint32_t t1;
    uint32_t t2;
    uint32_t t3;

    if (format_after_alloc == 0u) {
        const uint32_t file_offset = (uint32_t)H16(source + 0x82u) |
                                     ((uint32_t)H16(source + 0x84u) << 16);
        W32(request + 4u) = file_offset;

        uint32_t read_pointer = source + 0x86u;
        uint32_t write_pointer = source;
        uint32_t index = 0u;
        if ((int16_t)H16(request + 2u) > 0) {
            do {
                uint32_t packed = (uint32_t)H16(read_pointer) |
                                  ((uint32_t)H16(read_pointer + 2u) << 16);
                if (packed != UINT32_MAX)
                    packed += W32(DCRD_DATA_BIAS);
                W32(write_pointer) = (packed << 16) | (packed >> 16);
                read_pointer += 4u;
                write_pointer += 4u;
                index += 1u;
            } while ((int32_t)index < (int16_t)H16(request + 2u));
        }

        const int32_t count_signed = (int16_t)H16(request + 2u);
        const uint32_t span = (uint32_t)count_signed << 1;
        t3 = W32(DCRD_WORDCOUNT);
        const uint32_t end = t3 + span;
        t2 = end - 1u;
        t1 = end - t3;
        H16(request) = (uint16_t)(t3 >> 1);
        const uint32_t byte_offset = ((uint32_t)(int16_t)H16(request + 2u) << 2) +
                                     0x86u;
        W32(request + 0x0Cu) = W32(old_transaction + 0x18u) - byte_offset;
        t0 = source;
    } else {
        t0 = DCRD_TABLE;
        t3 = W32(DCRD_RECORD_BASE);
        t2 = t3 + 3u;
        t1 = (t2 - t3) + 1u;
        const uint32_t old_file_offset = W32(old_transaction + 0x18u);
        const uint32_t file_offset = W32(DCRD_FILE_OFFSET);
        W32(request + 4u) = file_offset;
        W32(request + 0x0Cu) = old_file_offset;

        const uint32_t difference = W32(DCRD_DATA_LIMIT) - W32(request + 4u);
        const uint32_t half_difference = difference >> 1;
        H16(DCRD_TABLE) = (uint16_t)(half_difference & 0x3FFu);
        H16(DCRD_TABLE + 2u) = (uint16_t)(difference >> 11);
        const uint32_t adjusted = (half_difference - 1u) +
                                  dcrd_asr1(file_offset + (file_offset >> 31));
        H16(DCRD_TABLE + 4u) = (uint16_t)(adjusted & 0x3FFu);
        H16(DCRD_TABLE + 6u) = (uint16_t)(adjusted >> 10);
    }

    H16(DCRD_CHECKSUM) = 0u;
    int32_t checksum_index = 0;
    int32_t checksum_limit = (int32_t)t1;
    for (int32_t step = 0; step < checksum_limit; step += 2) {
        H16(DCRD_CHECKSUM) = (uint16_t)(H16(DCRD_CHECKSUM) +
                                        H16(t0 + (uint32_t)checksum_index * 4u + 2u));
        H16(DCRD_CHECKSUM) = (uint16_t)(H16(DCRD_CHECKSUM) +
                                        H16(t0 + (uint32_t)checksum_index * 4u));
        checksum_index += 1;
    }

    W32(entry + 0x28u) = 1u;
    H16(entry + 0x2Eu) = 3u;
    W32(entry + 0x1Cu) = DCS_READ_COMPLETE_TIMEOUT;
    W32(entry + 0x24u) = 0x0002EE00u;
    W32(entry + 0x20u) = entry;
    W32(entry + 0x0Cu) = DCS_READ_COMPLETE_TRANSFER_CALLBACK;
    W32(entry + 0x10u) = entry;
    W32(entry + 0x38u) = 5u;
    H16(entry + 0x42u) = (uint16_t)(t3 >> 16);
    W32(entry + 0x5Cu) = old_transaction;
    H16(entry + 0x44u) = (uint16_t)t3;
    H16(entry + 0x46u) = (uint16_t)(t2 >> 16);
    H16(entry + 0x48u) = (uint16_t)t2;
    W32(entry + 0x4Cu) = t1;
    W32(entry + 0x54u) = t0;
    W32(entry + 0x58u) = W32(old_transaction + 0x24u);
    H16(entry + 0x40u) = H16(DCRD_STATE);
    return dcrd_call1(DCS_READ_COMPLETE_POST, allocation64);
}

/* 0x800D5388: exact 0x28-byte guest frame, with s0-s4 restored as signed words. */
uint64_t DcsReadCompleteCallback(uint64_t transaction)
{
    GDL_SAVED_OWN(0x001F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 (saved_width_own.py) */
    (void)gdl_guest_frame(0x28u);
    const uint64_t result = dcrd_body(transaction);
    gdl_guest_frame_release();
    return result;
}
