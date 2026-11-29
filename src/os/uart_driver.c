#include "uart_registers.h"
#include "engine/gdl_engine.h"

static uint64_t sx(uint32_t word) { return (uint64_t)(int64_t)(int32_t)word; }

static uint64_t invoke(gaddr function, uint64_t arg0, uint64_t arg1, uint64_t arg2)
{
    gdl_guest_regs call = {0};
    call.a64_mask = 7;
    call.a64[0] = arg0;
    call.a64[1] = arg1;
    call.a64[2] = arg2;
    gdl_guest_call(function, &call);
    return call.v0_64;
}

/* 0x800CF638. Fill at most sixteen hardware FIFO slots, inserting CR before
   LF when requested. Inserted CR consumes a slot but leaves the input byte. */
uint64_t UartTransmit(gaddr device, gaddr request)
{
    GDL_SAVED_OWN(0x003F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 (saved_width_own.py) */
    gdl_guest_frame(0x30);
    uint64_t result = invoke(0x800cf4ccu, sx(device), 9, 0);
    if (result & 0x20) {
        if ((GVAR(uint32_t, device + 0x9c) & 0x80000800u) == 0x80000000u) {
            result = invoke(0x800cf4ccu, sx(device), 10, 0);
            if (!(result & 0x10)) {
                invoke(0x800cf3e0u, sx(device), 3, sx((uint32_t)-3));
                GVAR(uint32_t, device + 0x88) &= ~2u;
                GVAR(uint32_t, device + 0x44) |= 8;
                gdl_guest_frame_release();
                return sx((uint32_t)-3);
            }
        }
        int32_t slots = GVAR(int32_t, request + 0x60);
        if (slots > 16) slots = 16;
        gaddr cursor = GVAR(gaddr, request + 0x54);
        int translate = (GVAR(uint32_t, device + 0x98) & 5) == 5;
        while (slots > 0) {
            int8_t byte = GVAR(int8_t, cursor);
            if (translate && !GVAR(uint32_t, device + 0x60) && byte == 10) {
                invoke(0x800cf57cu, sx(device), 1, 13);
                GVAR(uint32_t, device + 0x60) = 1;
            } else {
                if (translate) GVAR(uint32_t, device + 0x60) = byte == 13;
                ++cursor;
                invoke(0x800cf57cu, sx(device), 1, sx((uint32_t)(int32_t)byte));
            }
            --slots;
        }
        gaddr before = GVAR(gaddr, request + 0x54);
        uint32_t done = GVAR(uint32_t, request + 0x18);
        GVAR(gaddr, request + 0x54) = cursor;
        uint32_t consumed = cursor - before;
        uint32_t remaining = GVAR(uint32_t, request + 0x60);
        GVAR(uint32_t, request + 0x18) = done + consumed;
        GVAR(uint32_t, request + 0x60) = remaining - consumed;
        uint32_t mode = GVAR(uint32_t, device + 0x44);
        if (mode & 1) {
            if (GVAR(int32_t, request + 0x60) > 0) {
                invoke(0x800cf3e0u, sx(device), 3, 2);
                uint32_t flags = GVAR(uint32_t, device + 0x88) | 2;
                GVAR(uint32_t, device + 0x88) = flags;
                gdl_guest_frame_release();
                return sx(flags);
            }
            GVAR(uint32_t, device + 0x44) = mode | 4;
            if (!GVAR(uint32_t, request + 0x10)) {
                GVAR(gaddr, request + 0x48) = 0x800d0218u;
                GVAR(gaddr, request + 0x4c) = request;
                GVAR(uint32_t, request + 0x50) = 2000;
                invoke(0x800c918cu, sx(request + 0x40), 0, 0);
            }
            invoke(0x800cf3e0u, sx(device), 3, sx((uint32_t)-3));
            uint32_t flags = GVAR(uint32_t, device + 0x88) & ~2u;
            GVAR(uint32_t, device + 0x88) = flags;
            gdl_guest_frame_release();
            return sx(flags);
        }
    }
    GVAR(uint32_t, device + 0x88) |= 2;
    result = invoke(0x800cf3e0u, sx(device), 3, 2);
    gdl_guest_frame_release();
    return result;
}

/* 0x800CFED0. Apply the twelve flag descriptors and selected baud divisor. */
uint64_t UartApplySettings(gaddr device)
{
    GDL_SAVED_OWN(0x00FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 (saved_width_own.py) */
    gdl_guest_frame(0x38);
    uint32_t baud = GVAR(uint32_t, device + 0x9c) & 31;
    uint64_t saved = invoke(0x800111c8u, 0x7f00, 0, 0);
    uint32_t control = 0;
    for (unsigned i = 0; i < 12; ++i) {
        gaddr row = 0x8013e808u + i * 16;
        uint32_t selector = GVAR(uint32_t, row + 12);
        uint32_t flags = GVAR(uint32_t, device + 0x9c);
        uint32_t mask = GVAR(uint32_t, row);
        uint32_t expected = GVAR(uint32_t, row + 8);
        uint32_t bits = GVAR(uint32_t, row + 4);
        if (selector == 6) {
            if ((flags & mask) == expected) control &= ~bits;
            else control |= bits;
        } else {
            if ((flags & mask) == expected) bits = ~bits;
            invoke(0x800cf3e0u, sx(device), sx(selector), sx(bits));
        }
    }
    invoke(0x800cf57cu, sx(device), 6, sx(control));
    if (baud < 20) {
        uint16_t divisor = GVAR(uint16_t, 0x8013e8fcu + baud * 2);
        if (divisor) {
            invoke(0x800cf57cu, sx(device), 2, divisor & 255);
            invoke(0x800cf57cu, sx(device), 4, divisor >> 8);
        }
    }
    uint64_t result = invoke(0x800111c8u, saved, 0, 0);
    gdl_guest_frame_release();
    return result;
}

static uint64_t complete_output(gaddr device, int status_before_cancel)
{
    gaddr request = GVAR(gaddr, device + 0x20);
    if (!request) return 0;
    if (status_before_cancel) GVAR(uint32_t, request + 0x14) = 0x3100;
    if (GVAR(uint32_t, request + 0x44))
        invoke(0x800c9270u, sx(request + 0x40), 0, 0);
    if (!status_before_cancel) GVAR(uint32_t, request + 0x14) = 0x3100;
    gaddr queue = GVAR(gaddr, device + 0x1c);
    GVAR(gaddr, device + 0x20) = 0;
    invoke(0x800e9aecu, sx(queue), sx(request), 0);
    return invoke(0x800e7e14u, sx(request), 0, 0);
}

/* 0x800CFC34. Decode IIR causes until the pending bit clears, then pulse the
   board interrupt acknowledgement while preserving the UART control byte. */
uint64_t UartDispatch(gaddr device)
{
    GDL_SAVED_OWN(0x001F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 (saved_width_own.py) */
    gdl_guest_frame(0x28);
    for (;;) {
        uint64_t status = invoke(0x800cf4ccu, sx(device), 5, 0);
        if (status & 1) break;
        switch (status & 14) {
        case 0:
            invoke(0x800cfb98u, sx(device), 0, 0);
            continue;
        case 2:
            invoke(0x800cf884u, sx(device), 0, 0);
            continue;
        case 6:
            invoke(0x800cf3e0u, sx(device), 3, sx((uint32_t)-5));
            continue;
        case 4:
        case 12: {
            if ((status & 14) == 12) {
                uint32_t mode = GVAR(uint32_t, device + 0x44);
                if (mode & 1) {
                    if (mode & 2) {
                        GVAR(uint32_t, device + 0x44) = mode & ~2u;
                        invoke(0x800cf638u, sx(device), sx(GVAR(gaddr, device + 0x20)), 0);
                    } else if (mode & 4) {
                        GVAR(uint32_t, device + 0x44) = mode & ~4u;
                        invoke(0x800cf3e0u, sx(device), 8, 2);
                        complete_output(device, 1);
                    }
                }
            }
            invoke(0x800cfad8u, sx(device), 0, 0);
            if ((GVAR(uint32_t, device + 0x44) & 5) == 5) {
                status = invoke(0x800cf4ccu, sx(device), 9, 0);
                if (status & 0x40) {
                    GVAR(uint32_t, device + 0x44) &= ~4u;
                    invoke(0x800cf3e0u, sx(device), 8, 2);
                    complete_output(device, 0);
                }
            }
            continue;
        }
        default:
            invoke(0x800cf3e0u, sx(device), 3, sx((uint32_t)-16));
            continue;
        }
    }
    uint64_t saved = invoke(0x800cf4ccu, sx(device), 3, 0);
    invoke(0x800cf57cu, sx(device), 3, 0);
    gdl_hw_write32(0xbfa000a0u, 16);
    uint64_t result = invoke(0x800cf57cu, sx(device), 3, saved);
    gdl_guest_frame_release();
    return result;
}
