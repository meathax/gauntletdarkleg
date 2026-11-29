#include "uart_registers.h"

static uint64_t call(gaddr function, gaddr arg0, gaddr arg1, uint32_t arg2)
{
    gdl_guest_regs regs = {0};
    regs.a[0] = arg0;
    regs.a[1] = arg1;
    regs.a[2] = arg2;
    gdl_guest_call(function, &regs);
    return regs.v0_64;
}

/* 0x800CF290. Allocate the receive, transmit and auxiliary requests, then
   submit the first byte read. Cleanup follows the original error paths. */
uint64_t UartInitializeRequests(void)
{
    GDL_SAVED_OWN(0x000F0000u); /* raw SW/LW: s0 s1 s2 s3 (saved_width_own.py) */
    gdl_guest_frame(0x28);
    call(0x800d0facu, 0, 0, 0);
    gaddr receive = (gaddr)call(0x800e8288u, 0, 0, 0);
    gaddr transmit = (gaddr)call(0x800e8288u, 0, 0, 0);
    gaddr auxiliary = (gaddr)call(0x800e8288u, 0, 0, 0);
    uint64_t result = (uint64_t)(int64_t)(int32_t)auxiliary;
    if (!receive || !transmit || !auxiliary) {
        if (receive) result = call(0x800e83d0u, receive, 0, 0);
        if (transmit) result = call(0x800e83d0u, transmit, 0, 0);
        if (auxiliary) result = call(0x800e83d0u, auxiliary, 0, 0);
        gdl_guest_frame_release();
        return result;
    }
    result = call(0x800e8c78u, receive, 0x8013e7d0u, 2);
    uint32_t status = (uint8_t)result;
    if (!result) {
        volatile uint32_t *completion = &GVAR(uint32_t, receive + 0x14);
        uint32_t word;
        while (!(word = *completion)) gdl_guest_idle();
        status = (uint8_t)word;
    }
    if (status) {
        call(0x800e83d0u, receive, 0, 0);
        result = call(0x800e83d0u, transmit, 0, 0);
        gdl_guest_frame_release();
        return result;
    }
    GVAR(gaddr, receive + 0x1c) = 0x800cf0fcu;
    GVAR(gaddr, transmit + 0x1c) = 0x800cf0fcu;
    GVAR(uint32_t, transmit + 0xc) = GVAR(uint32_t, receive + 0xc);
    GVAR(uint32_t, auxiliary + 0xc) = GVAR(uint32_t, receive + 0xc);
    GVAR(gaddr, receive + 0x20) = 0x8020e100u;
    result = call(0x800e8a1cu, receive, 0x8020e100u, 1);
    if (result) {
        call(0x800e92d4u, receive, 0, 0);
        call(0x800e83d0u, receive, 0, 0);
        call(0x800e83d0u, transmit, 0, 0);
        result = call(0x800e83d0u, auxiliary, 0, 0);
    } else {
        GVAR(gaddr, 0x8020e068u) = receive;
        GVAR(gaddr, 0x8020e06cu) = transmit;
        GVAR(gaddr, 0x8020e070u) = auxiliary;
        GVAR(uint8_t, 0x8020e101u) = 7;
        result = UINT64_C(0xffffffff8020e068);
    }
    gdl_guest_frame_release();
    return result;
}
