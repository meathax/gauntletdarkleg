#include "fsys/fsys.h"
#include <stdint.h>

#define LRO_FINISH_FATAL 0x800116D0u
#define LRO_FINISH_ERRMSG 0x800F1DDCu
#define LRO_FINISH_FD2FILE 0x800E7FFCu
#define LRO_FINISH_BAD4 0x800EBAD4u
#define LRO_FINISH_READ 0x800E8948u
#define LRO_FINISH_REUSE 0x800ED36Cu
#define LRO_FINISH_BCAC 0x800EBCACu
#define LRO_FINISH_FREEFILE 0x800E8480u
#define LRO_FINISH_UNQUEUE 0x800E9AECu
#define LRO_FINISH_COMPLETE 0x800E7E14u
#define LRO_FINISH_FREE_R 0x800CE160u
#define LRO_FINISH_VOLUME_BASE 0x80213A00u
#define LRO_FINISH_VOLUME_STRIDE 0x398u
#define LRO_FINISH_VOLUME_COUNT 1u
#define LRO_FINISH_VOLTAB 0x80213EB0u
#define LRO_FINISH_HEAP 0x8021D2ACu

#define LRO_W32(a) GVAR(uint32_t, (a))
#define LRO_U8(a) GVAR(uint8_t, (a))

static uint64_t lro_finish_sx32(uint32_t value)
{
    return (uint64_t)(int64_t)(int32_t)value;
}

static uint64_t lro_finish_call4(gaddr fn, uint64_t a0, uint64_t a1,
                                 uint64_t a2, uint64_t a3)
{
    gdl_guest_regs r = {0};
    r.a[0] = (uint32_t)a0;
    r.a[1] = (uint32_t)a1;
    r.a[2] = (uint32_t)a2;
    r.a[3] = (uint32_t)a3;
    r.a64[0] = a0;
    r.a64[1] = a1;
    r.a64[2] = a2;
    r.a64[3] = a3;
    r.a64_mask = 15u;
    gdl_guest_call(fn, &r);
    return r.v0_64;
}

static uint64_t lro_finish_call4_capture_a64(gaddr fn, uint64_t a0,
                                              uint64_t a1, uint64_t a2,
                                              uint64_t a3,
                                              uint64_t out_a[4])
{
    gdl_guest_regs r = {0};
    r.a[0] = (uint32_t)a0;
    r.a[1] = (uint32_t)a1;
    r.a[2] = (uint32_t)a2;
    r.a[3] = (uint32_t)a3;
    r.a64[0] = a0;
    r.a64[1] = a1;
    r.a64[2] = a2;
    r.a64[3] = a3;
    r.a64_mask = 15u;
    r.capture_a64 = 1u;
    gdl_guest_call(fn, &r);
    for (uint32_t i = 0; i < 4u; ++i)
        out_a[i] = r.a64[i];
    return r.v0_64;
}

static uint32_t lro_finish_asr(uint32_t value, uint32_t shift)
{
    uint32_t shifted = value >> shift;
    uint32_t fill = value & 0x80000000u
                        ? 0xFFFFFFFFu << (32u - shift)
                        : 0u;
    return shifted | fill;
}

static void lro_finish_fatal(uint32_t message, uint64_t a1, uint64_t a2,
                             uint64_t a3)
{
    (void)lro_finish_call4(LRO_FINISH_FATAL, lro_finish_sx32(message),
                           a1, a2, a3);
    __builtin_unreachable();
}

/*
 * 0x800EC848 reserves 0x138 bytes and returns with the r2 value left by
 * OsFreeR. Its indirect return consumer is unproved, so preserve full r2.
 */
uint64_t fsys_lro_finish(uint64_t volume_arg, uint64_t entry_a1,
                         uint64_t entry_a2, uint64_t entry_a3)
{
    GDL_SAVED_OWN(0x40FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 fp (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(0x138u);
    uint64_t return_r2 = 0;
    uint32_t matched = 0;
    uint64_t mips_a1 = entry_a1;
    uint64_t mips_a2 = entry_a2;
    uint64_t mips_a3 = entry_a3;

    if (volume_arg == 0)
        lro_finish_fatal(0x8014CFB8u, mips_a1, mips_a2, mips_a3);

    gaddr volume = 0;
    for (uint32_t i = 0; i < LRO_FINISH_VOLUME_COUNT; ++i) {
        uint32_t candidate = LRO_FINISH_VOLUME_BASE +
                             i * LRO_FINISH_VOLUME_STRIDE;
        if (volume_arg == lro_finish_sx32(candidate)) {
            volume = candidate;
            matched = 1;
            break;
        }
    }
    if (matched == 0)
        lro_finish_fatal(0x8014CFD0u, mips_a1, mips_a2, mips_a3);

    /* EC8C4 stores zero in the volume record on the valid table path. */
    LRO_W32(volume + 0x1Cu) = 0;
    gaddr request = LRO_W32(volume + 0xC4u);
    uint64_t request_r2 = lro_finish_sx32(request);
    if (request == 0)
        lro_finish_fatal(0x8014CFE8u, mips_a1, mips_a2, mips_a3);

    uint32_t request_status = LRO_W32(request + 0x14u);
    if ((request_status & 0xFFu) != 0) {
        uint32_t source = 0x8015D004u;
        LRO_W32(frame + 0x10u) = LRO_W32(source);
        *GPTR(int16_t, frame + 0x14u) = *GPTR(int16_t, source + 4u);
        *GPTR(int8_t, frame + 0x16u) = *GPTR(int8_t, source + 6u);
        mips_a1 = lro_finish_sx32(frame + 0x16u);
        mips_a2 = 0xF0u;
        mips_a3 = entry_a3;
        uint64_t errmsg_a[4];
        (void)lro_finish_call4_capture_a64(
            LRO_FINISH_ERRMSG, lro_finish_sx32(request_status),
            mips_a1, mips_a2, mips_a3, errmsg_a);
        mips_a1 = errmsg_a[1];
        mips_a2 = errmsg_a[2];
        mips_a3 = errmsg_a[3];
        lro_finish_fatal(frame + 0x10u, mips_a1, mips_a2, mips_a3);
    }

    uint64_t qio_file_r2 =
        lro_finish_call4(LRO_FINISH_FD2FILE,
                         lro_finish_sx32(LRO_W32(request + 0x0Cu)),
                         mips_a1, mips_a2, mips_a3);
    if (qio_file_r2 == 0)
        lro_finish_fatal(0x8014D00Cu, mips_a1, mips_a2, mips_a3);
    gaddr qio_file = (uint32_t)qio_file_r2;
    uint64_t fp_r2 = lro_finish_sx32(LRO_W32(request + 0x28u));
    gaddr fp = (gaddr)fp_r2;
    uint64_t device_r2 = lro_finish_sx32(LRO_W32(qio_file + 0x18u));
    gaddr device = (gaddr)device_r2;
    uint64_t active_volume_r2 = lro_finish_sx32(LRO_W32(device + 0x14u));
    gaddr active_volume = (gaddr)active_volume_r2;
    uint64_t head_r2 = lro_finish_sx32(LRO_W32(fp));
    gaddr head = (gaddr)head_r2;
    if (active_volume_r2 != lro_finish_sx32(LRO_W32(fp + 4u)))
        lro_finish_fatal(0x8014D028u, mips_a1, mips_a2, mips_a3);

    /*
     * EC97C..EC9C0 computes the volume-table row using the raw low-word
     * multiply, arithmetic shift, and 1608-byte scale.
     */
    uint32_t product =
        (active_volume - LRO_FINISH_VOLUME_BASE) * 0x61F2A4BBu;
    uint32_t quotient = lro_finish_asr(product, 3u);
    uint32_t scaled = quotient * 2u;
    scaled += quotient;
    scaled <<= 3;
    scaled += quotient;
    scaled <<= 3;
    scaled += quotient;
    scaled <<= 3;
    gaddr volume_state = LRO_FINISH_VOLTAB + scaled;

    uint64_t file_r2 =
        lro_finish_call4(LRO_FINISH_BAD4, request_r2,
                         mips_a1, mips_a2, mips_a3);
    if (file_r2 == 0)
        lro_finish_fatal(0x8014D040u, mips_a1, mips_a2, mips_a3);
    gaddr file = (uint32_t)file_r2;
    if ((LRO_U8(file + 0x23u) & 1u) != 0)
        lro_finish_fatal(0x8014D054u, mips_a1, mips_a2, mips_a3);

    uint32_t state = LRO_W32(volume_state + 0x634u);
    uint32_t pending_status = 0;
    gaddr state_file = 0;
    if ((uint32_t)(state - 10u) < 2u) {
        if ((LRO_W32(volume + 0x14u) & 0xFFu) != 0) {
            uint32_t retry = LRO_W32(volume + 0xB4u) + 1u;
            if ((int32_t)retry < 3) {
                uint32_t key = LRO_W32(volume_state + 0x644u) &
                               0x00FFFFFFu;
                LRO_W32(volume + 0xB4u) = retry;
                uint32_t index = key * 3u + retry;
                gaddr sectors = LRO_W32(active_volume + 0x37Cu);
                uint32_t sector = LRO_W32(sectors + index * 4u);
                if (sector == 0 &&
                    LRO_W32(active_volume + 0xF8u) == 0) {
                    pending_status = 0x1C09u;
                } else {
                    mips_a1 = lro_finish_sx32(
                        LRO_W32(active_volume + 0xF0u) + sector);
                    mips_a2 = lro_finish_sx32(
                        LRO_W32(volume_state + 0x210u));
                    mips_a3 = 0x200u;
                    uint64_t read_r2 = lro_finish_call4(
                        LRO_FINISH_READ, volume_arg,
                        mips_a1, mips_a2, mips_a3);
                    if (read_r2 == 0) {
                        gdl_guest_frame_release();
                        return read_r2;
                    }
                    pending_status = 0x1C09u;
                }
            } else {
                pending_status = 0x1C09u;
            }
        } else {
            state_file = file;
            uint32_t key = LRO_W32(volume_state + 0x644u);
            mips_a1 = lro_finish_sx32(key);
            mips_a2 = file_r2;
            mips_a3 = lro_finish_sx32(LRO_W32(volume_state + 0x210u));
            uint64_t reuse_r2 = lro_finish_call4(
                LRO_FINISH_REUSE, active_volume_r2,
                mips_a1, mips_a2, mips_a3);
            if (reuse_r2 != 0) {
                pending_status = 0x1C0Au;
            } else {
                key = LRO_W32(volume_state + 0x644u);
                uint32_t key_generation = key >> 24;
                uint32_t file_generation = LRO_U8(file + 0x22u);
                if (key_generation != file_generation) {
                    if (key_generation != 0) {
                        pending_status = 0x1C06u;
                    } else {
                        key |= file_generation << 24;
                        LRO_W32(volume_state + 0x644u) = key;
                    }
                }
            }
        }
    }

    if (pending_status == 0 && state == 0x0Bu) {
        LRO_W32(head + 8u) = LRO_W32(volume_state + 0x644u);
        LRO_W32(head + 0x0Cu) = LRO_W32(volume_state + 0x640u);
        LRO_W32(head + 0x10u) = LRO_W32(state_file + 4u);
        LRO_W32(head + 0x14u) = LRO_W32(state_file + 4u);

        uint32_t qio_flags = LRO_W32(qio_file);
        if ((qio_flags & 8u) == 0) {
            LRO_W32(qio_file + 8u) = 0;
            LRO_W32(qio_file + 4u) = 0;
            if ((qio_flags & 3u) == 2u)
                LRO_W32(state_file + 4u) = 0;
        } else {
            uint32_t offset = LRO_W32(state_file + 4u);
            if ((int32_t)offset < 0)
                offset += 0x1FFu;
            LRO_W32(qio_file + 4u) = lro_finish_asr(offset, 9u);
            LRO_W32(qio_file + 8u) = LRO_W32(head + 0x14u) & 0x1FFu;
        }

        LRO_W32(qio_file + 0x0Cu) = LRO_W32(state_file + 4u);
        LRO_W32(head + 0x18u) = 0;
        uint32_t count = 0;
        uint32_t offset = 8u;
        while (count < 3u) {
            gaddr extents = state_file + offset;
            if (LRO_W32(extents) == 0)
                break;
            uint32_t entries = (LRO_W32(extents + 4u) >> 12) & 0x0FFFu;
            if (entries == 0)
                break;
            ++count;
            offset += 8u;
        }

        qio_flags = LRO_W32(qio_file);
        if ((qio_flags & 0x40000000u) != 0) {
            uint32_t flags = qio_flags & 0x3FFFFFFFu;
            LRO_W32(qio_file) = flags;
            uint32_t minimum = LRO_W32(head + 0x1Cu) + 1u;
            if ((int32_t)count < (int32_t)minimum) {
                pending_status = 0x1804u;
            } else {
                LRO_W32(qio_file) = flags | (minimum << 30);
            }
        }
        if (pending_status == 0) {
            LRO_W32(head + 0x1Cu) = count;
            LRO_W32(head + 0x24u) = LRO_W32(state_file) != 0;
            LRO_W32(qio_file + 0x1Cu) = LRO_W32(head + 8u);
            pending_status = 0x0500u;
        }
    }

    if (pending_status != 0)
        LRO_W32(request + 0x14u) = pending_status;

    request_status = LRO_W32(request + 0x14u);
    if ((request_status & 0xFFu) != 0) {
        mips_a1 = lro_finish_sx32(LRO_W32(request + 0x0Cu));
        (void)lro_finish_call4(LRO_FINISH_BCAC, file_r2,
                               mips_a1, mips_a2, mips_a3);
        (void)lro_finish_call4(LRO_FINISH_FREEFILE, qio_file_r2,
                               mips_a1, mips_a2, mips_a3);
        LRO_W32(request + 0x0Cu) = 0xFFFFFFFFu;
        LRO_W32(head + 8u) = 0xFFFFFFFFu;
        LRO_W32(head + 0x0Cu) = 0xFFFFFFFFu;
    }

    LRO_W32(head + 0x38u) = LRO_W32(active_volume + 0xF0u);
    LRO_W32(head + 0x3Cu) = LRO_W32(active_volume + 0xF4u);
    LRO_W32(request + 0x28u) = 0;
    mips_a1 = request_r2;
    (void)lro_finish_call4(LRO_FINISH_UNQUEUE,
                           lro_finish_sx32(active_volume + 0xD4u),
                           mips_a1, mips_a2, mips_a3);
    (void)lro_finish_call4(LRO_FINISH_COMPLETE, request_r2,
                           mips_a1, mips_a2, mips_a3);
    mips_a1 = fp_r2;
    uint64_t free_result = lro_finish_call4(
        LRO_FINISH_FREE_R, lro_finish_sx32(LRO_W32(LRO_FINISH_HEAP)),
        mips_a1, mips_a2, mips_a3);
    return_r2 = free_result;

    gdl_guest_frame_release();
    return return_r2;
}
