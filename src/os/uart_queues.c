#include "uart_registers.h"

static uint64_t sx(uint32_t word) { return (uint64_t)(int64_t)(int32_t)word; }

static uint64_t invoke(gaddr function, uint64_t arg0, uint64_t arg1)
{
    gdl_guest_regs call = {0};
    call.a64_mask = 3;
    call.a64[0] = arg0;
    call.a64[1] = arg1;
    gdl_guest_call(function, &call);
    return call.v0_64;
}

/* 0x800CF98C. Copy received ring entries into the pending QIO buffer. */
uint64_t UartDrainInput(gaddr device, uint64_t entry_v0)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    gdl_guest_frame(0x20);
    gaddr request = GVAR(gaddr, device + 0x24);
    if (!request) {
        gdl_guest_frame_release();
        return entry_v0;
    }
    int64_t delimiter = -1;
    if (GVAR(uint32_t, device + 0xa0) & 2)
        delimiter = GVAR(int8_t, device + 0xa9);
    uint64_t saved = invoke(0x800111c8u, 0x7f00, 0);
    uint8_t tail = GVAR(uint8_t, device + 0x85);
    uint8_t head = GVAR(uint8_t, device + 0x84);
    while (tail != head && GVAR(int32_t, request + 0x60) > 0) {
        tail = (tail + 1u) & 15u;
        uint8_t error = GVAR(uint8_t, device + 0x74 + tail);
        uint8_t byte = GVAR(uint8_t, device + 0x64 + tail);
        if (error && GVAR(uint32_t, request + 0x18)) {
            GVAR(uint32_t, request + 0x60) = 0;
            break;
        }
        gaddr output = GVAR(gaddr, request + 0x54);
        GVAR(uint8_t, output) = byte;
        GVAR(gaddr, request + 0x54) = output + 1;
        ++GVAR(uint32_t, request + 0x18);
        if (error) {
            GVAR(uint32_t, request + 0x14) = ((uint32_t)error << 16) | 0x4401;
            GVAR(uint32_t, request + 0x60) = 0;
            break;
        }
        if ((int64_t)byte == delimiter) {
            GVAR(uint32_t, request + 0x60) = 0;
            break;
        }
        --GVAR(uint32_t, request + 0x60);
    }
    GVAR(uint8_t, device + 0x85) = tail;
    invoke(0x800111c8u, saved, 0);
    uint32_t remaining = GVAR(uint32_t, request + 0x60);
    if (remaining) {
        gdl_guest_frame_release();
        return sx(remaining);
    }
    GVAR(gaddr, device + 0x24) = 0;
    if (GVAR(uint32_t, request + 0x44))
        invoke(0x800c9270u, sx(request + 0x40), 0);
    if (!GVAR(uint32_t, request + 0x14))
        GVAR(uint32_t, request + 0x14) = 0x3100;
    invoke(0x800e9aecu, sx(GVAR(gaddr, device + 0x18)), sx(request));
    uint64_t result = invoke(0x800e7e14u, sx(request), 0);
    gdl_guest_frame_release();
    return result;
}

/* 0x800CFAD8. Drain the hardware receiver into the 16-byte ring. */
uint64_t UartReceive(gaddr device, uint64_t entry_v0)
{
    GDL_SAVED_OWN(0x000F0000u); /* raw SW/LW: s0 s1 s2 s3 (saved_width_own.py) */
    gdl_guest_frame(0x28);
    UartDrainInput(device, entry_v0);
    uint8_t tail = GVAR(uint8_t, device + 0x85);
    uint8_t head = GVAR(uint8_t, device + 0x84);
    for (;;) {
        uint32_t status = UartReadRegister(device, 9);
        if (!(status & 1)) break;
        uint32_t byte = UartReadRegister(device, 0);
        uint8_t next = (head + 1u) & 15u;
        if (next == tail) {
            GVAR(uint32_t, device + 0x88) |= 1;
            ++GVAR(uint32_t, device + 0x8c);
        } else {
            head = next;
            GVAR(uint8_t, device + 0x64 + head) = (uint8_t)byte;
            GVAR(uint8_t, device + 0x74 + head) = status & 0x1e;
        }
    }
    GVAR(uint8_t, device + 0x84) = head;
    uint64_t result = UartDrainInput(device, 0);
    gdl_guest_frame_release();
    return result;
}

/* 0x800CF884. Continue output or complete/schedule its pending request. */
uint64_t UartServiceOutput(gaddr device)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    gdl_guest_frame(0x20);
    gaddr request = GVAR(gaddr, device + 0x20);
    if (!request) {
        UartUpdateRegister(device, 3, -3);
        uint32_t flags = GVAR(uint32_t, device + 0x88) & ~2u;
        GVAR(uint32_t, device + 0x88) = flags;
        gdl_guest_frame_release();
        return sx(flags);
    }
    if (GVAR(int32_t, request + 0x60) > 0) {
        uint64_t result = invoke(0x800cf638u, sx(device), sx(request));
        gdl_guest_frame_release();
        return result;
    }
    UartUpdateRegister(device, 3, -3);
    GVAR(uint32_t, device + 0x88) &= ~2u;
    uint32_t mode = GVAR(uint32_t, device + 0x44);
    if (mode & 1) {
        GVAR(uint32_t, device + 0x44) = mode | 4;
        uint32_t timer = GVAR(uint32_t, request + 0x10);
        if (timer) {
            gdl_guest_frame_release();
            return sx(timer);
        }
        GVAR(gaddr, request + 0x48) = 0x800d0218u;
        GVAR(gaddr, request + 0x4c) = request;
        GVAR(uint32_t, request + 0x50) = 2000;
        uint64_t result = invoke(0x800c918cu, sx(request + 0x40), 0);
        gdl_guest_frame_release();
        return result;
    }
    GVAR(uint32_t, request + 0x14) = 0x3100;
    GVAR(gaddr, device + 0x20) = 0;
    if (GVAR(uint32_t, request + 0x44))
        invoke(0x800c9270u, sx(request + 0x40), 0);
    invoke(0x800e9aecu, sx(GVAR(gaddr, device + 0x1c)), sx(request));
    uint64_t result = invoke(0x800e7e14u, sx(request), 0);
    gdl_guest_frame_release();
    return result;
}
