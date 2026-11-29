/* Callback installed by FUN_800d57a0 at 0x800D5A48. */
#include "audio/dcs_read_transfer_post_callback.h"
#include "engine/gdl_engine.h"

#define W32(a) GVAR(uint32_t, (a))
#define H16(a) GVAR(uint16_t, (a))

enum {
    DPC_TIMER_STOP = 0x800C9270u,
    DPC_INTR_SWAP = 0x800111C8u,
    DPC_FREE = 0x800D6CD0u,
    DPC_ASYNC_ERROR = 0x800D50F8u,
    DPC_QIO_READ = 0x800E8A1Cu,
    DPC_QIO_CLOSE = 0x800E92D4u,
    DPC_REPLY_NOTIFY = 0x800D5250u,
    DPC_NEXT_CALLBACK = 0x800D5D00u,
    DPC_TIMER_LAST = 0x8020E24Cu,
    DPC_TIMER_STATE = 0x8020E250u,
    DPC_MODE = 0x8020E26Cu,
    DPC_COUNTER_270 = 0x8020E270u,
    DPC_CHECKSUM = 0x8020E28Cu,
    DPC_COUNTER_260 = 0x8020E260u,
    DPC_PTR_29C = 0x8020E29Cu,
    DPC_WORD_2A0 = 0x8020E2A0u,
    DPC_WORD_2A4 = 0x8020E2A4u,
    DPC_WORD_2A8 = 0x8020E2A8u,
    DPC_COUNTER_TABLE = 0x8020E300u,
    DPC_STATUS_ERROR = 0xEB04u,
    DPC_REPLY_ERROR = 0xEB06u
};

static uint64_t dpc_sx32(uint32_t value)
{
    return (uint64_t)(int64_t)(int32_t)value;
}

static void dpc_arg(gdl_guest_regs *regs, unsigned index, uint64_t value)
{
    regs->a[index] = (uint32_t)value;
    regs->a64[index] = value;
    regs->a64_mask |= 1u << index;
}

static uint64_t dpc_call1(uint32_t function, uint64_t a0)
{
    gdl_guest_regs regs = { 0 };
    dpc_arg(&regs, 0u, a0);
    gdl_guest_call(function, &regs);
    return regs.v0_64;
}

static uint64_t dpc_call3(uint32_t function, uint64_t a0,
                          uint64_t a1, uint64_t a2)
{
    gdl_guest_regs regs = { 0 };
    dpc_arg(&regs, 0u, a0);
    dpc_arg(&regs, 1u, a1);
    dpc_arg(&regs, 2u, a2);
    gdl_guest_call(function, &regs);
    return regs.v0_64;
}

static uint64_t dpc_body(uint64_t transaction64)
{
    const gaddr transaction = (gaddr)transaction64;

    /* MIPS64 ADDIU wraps the low word and sign extends its result. */
    (void)dpc_call1(DPC_TIMER_STOP,
                    dpc_sx32((uint32_t)transaction64 + 0x14u));

    const uint64_t reply64 = dpc_sx32(W32(transaction + 0x58u));
    const uint64_t qio64 = dpc_sx32(W32(transaction + 0x5Cu));
    const gaddr reply = (gaddr)reply64;
    const gaddr qio = (gaddr)qio64;
    const uint16_t status = H16(transaction + 0x30u);
    const uint64_t stream64 = dpc_sx32(W32(qio + 0x20u));
    const gaddr stream = (gaddr)stream64;

    if (status == 3u) {
        W32(DPC_TIMER_LAST) = W32(DPC_TIMER_STATE);
        (void)dpc_call3(DPC_ASYNC_ERROR, qio64, 2u, DPC_STATUS_ERROR);
    } else if (W32(transaction + 0x28u) == 0u) {
        const uint64_t length64 = dpc_sx32(W32(stream + 0x10u));
        W32(qio + 0x10u) = 0u;
        W32(qio + 0x1Cu) = DPC_NEXT_CALLBACK;
        (void)dpc_call3(DPC_QIO_READ, qio64, length64, 0xC000u);
    } else {
        const uint16_t reply_word = H16(transaction + 0x2Cu);
        const uint16_t checksum = H16(DPC_CHECKSUM);

        if (reply_word == checksum) {
            const uint64_t prior_mask = dpc_call1(DPC_INTR_SWAP, 0x7F00u);
            if (W32(DPC_MODE) == 0u) {
                const uint32_t count = W32(DPC_COUNTER_260) + 1u;
                const uint32_t offset = count * 12u;
                W32(DPC_COUNTER_260) = count;
                W32(DPC_COUNTER_TABLE + offset) = W32(DPC_PTR_29C);
                W32(DPC_COUNTER_TABLE + offset + 4u) = W32(DPC_WORD_2A0);
                H16(DPC_COUNTER_TABLE + offset + 8u) = H16(stream);
                H16(DPC_COUNTER_TABLE + offset + 0xAu) = H16(stream + 2u);

                const int32_t signed_index = (int16_t)H16(stream + 2u);
                W32(DPC_PTR_29C) += (uint32_t)((uint32_t)signed_index << 1);
                W32(DPC_WORD_2A0) += W32(stream + 4u);
            } else {
                const int32_t signed_index = (int16_t)H16(stream + 2u);
                W32(DPC_WORD_2A4) += (uint32_t)((uint32_t)signed_index << 2);
                W32(DPC_WORD_2A8) -= W32(stream + 4u);
                W32(DPC_COUNTER_270) += 1u;
            }
            W32(DPC_TIMER_STATE) = 5u;
            W32(DPC_TIMER_LAST) = W32(DPC_TIMER_STATE);
            (void)dpc_call1(DPC_INTR_SWAP, prior_mask);
        } else {
            W32(DPC_TIMER_LAST) = W32(DPC_TIMER_STATE);
        }

        const uint16_t current_reply = H16(transaction + 0x2Cu);
        const uint16_t current_checksum = H16(DPC_CHECKSUM);
        uint16_t result_word = DPC_REPLY_ERROR;
        if (W32(DPC_MODE) == 0u) {
            if (current_reply == current_checksum)
                result_word = (uint16_t)(W32(DPC_COUNTER_260) + 1u);
        } else if (current_reply == current_checksum) {
            uint32_t result = W32(DPC_WORD_2A4) - 0x2000u;
            result >>= 2;
            result += 0xFFFu;
            result_word = (uint16_t)result;
        }

        const uint32_t reply_status = current_reply == current_checksum ? 1u : 2u;
        H16(reply + 0x18u) = result_word;
        W32(reply + 0x14u) = reply_status;
        W32(qio + 0x10u) = 0u;
        W32(qio + 0x1Cu) = DPC_REPLY_NOTIFY;
        (void)dpc_call3(DPC_QIO_CLOSE, qio64, current_checksum, 2u);
    }

    /* Preserve the incidental raw v0 from DcsFree for the evidenced ABI. */
    return dpc_call1(DPC_FREE, transaction64);
}

uint64_t DcsReadTransferPostCallback(uint64_t transaction)
{
    GDL_SAVED_OWN(0x000F0000u); /* raw SW/LW: s0 s1 s2 s3 (saved_width_own.py) */
    (void)gdl_guest_frame(0x28u);
    const uint64_t result = dpc_body(transaction);
    gdl_guest_frame_release();
    return result;
}
