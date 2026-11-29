/* 0x800D50F8: restart eligible asynchronous reads, then publish the error. */
#include "audio/dcs_async_error.h"
#include "audio/dcs_post.h"

#define W(a) GVAR(uint32_t, (a))
#define H(a) GVAR(uint16_t, (a))

static int dcs_async_error_is_retryable(uint16_t error)
{
    if (error > 0xEB06u) return error == 0xF1F0u;
    if (error < 0xEB03u && error != 0xE10Eu && error != 0xEB01u)
        return 0;
    return 1;
}

void DcsAsyncError(gaddr transaction, uint32_t result, uint16_t error)
{
    GDL_SAVED_OWN(0x000F0000u); /* raw SW/LW: s0 s1 s2 s3 (saved_width_own.py) */
    if (dcs_async_error_is_retryable(error)) {
        uint16_t reset = gdl_hw_read16(DCS_ASYNC_ERROR_PORT_RESET);
        gdl_hw_write16(DCS_ASYNC_ERROR_PORT_RESET, (uint16_t)(reset | 0x000Au));

        reset = gdl_hw_read16(DCS_ASYNC_ERROR_PORT_RESET);
        gdl_hw_write16(DCS_ASYNC_ERROR_PORT_RESET, (uint16_t)(reset & 0xFFFBu));

        (void)gdl_call_i4(DCS_ASYNC_ERROR_BUSY_DELAY, 100u, 0u, 0u, 0u);

        reset = gdl_hw_read16(DCS_ASYNC_ERROR_PORT_RESET);
        gdl_hw_write16(DCS_ASYNC_ERROR_PORT_RESET, (uint16_t)(reset | 4u));

        uint32_t retry = W(DCS_ASYNC_ERROR_RETRY_COUNT) + 1u;
        W(DCS_ASYNC_ERROR_RETRY_COUNT) = retry;
        if ((retry & 0x80000000u) != 0u || retry < 5u) {
            gaddr queue = W(transaction + 0x20u);
            H(queue) = 0u;
            H(queue + 2u) = 0u;
            W(queue + 4u) = 0u;
            W(queue + 8u) = 0u;
            W(queue + 0x0Cu) = 0u;
            W(transaction + 0x10u) = 0u;
            W(transaction + 0x1Cu) = DCS_ASYNC_ERROR_READ_DONE;
            uint32_t position = W(queue + 0x10u);
            (void)gdl_call_i4(DCS_ASYNC_ERROR_QIO_RESTART,
                              transaction, 0u, position, 0xC000u);
            return;
        }
    }

    gaddr reply = W(transaction + 0x24u);
    H(reply + 0x18u) = error;
    W(reply + 0x14u) = result;
    W(transaction + 0x10u) = 0u;
    W(transaction + 0x1Cu) = DCS_ASYNC_ERROR_PUBLISH;

    gdl_guest_regs close = { { 0u, 0u, 0u, 0u } };
    close.a[0] = transaction;
    gdl_guest_call(DCS_ASYNC_ERROR_QIO_CLOSE, &close);
    if (close.v0_64 != 0u && W(reply + 0x1Cu) != 0u)
        (void)gdl_call_i4(DCS_ASYNC_ERROR_AST, 0u, reply, 0u, 0u);
}
