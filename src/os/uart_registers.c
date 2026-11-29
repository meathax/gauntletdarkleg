#include "uart_registers.h"
#include "engine/gdl_engine.h"

static uint8_t read_byte(gaddr address)
{
    if ((address & 0x1fffffffu) < 0x800000u) return GVAR(uint8_t, address);
    return gdl_hw_read8(address);
}

static void write_byte(gaddr address, uint8_t value)
{
    if ((address & 0x1fffffffu) < 0x800000u) GVAR(uint8_t, address) = value;
    else gdl_hw_write8(address, value);
}

static uint64_t interrupt_mask(uint64_t mask)
{
    gdl_guest_regs call = {0};
    call.a64_mask = 1;
    call.a64[0] = mask;
    gdl_guest_call(0x800111c8u, &call);
    return call.v0_64;
}

static gaddr bank_address(gaddr device)
{
    gaddr table = GVAR(gaddr, device + 0x40);
    return GVAR(gaddr, device + 0x28) + GVAR(uint32_t, table + 0x1c);
}

static gaddr register_address(gaddr device, uint64_t selector)
{
    gaddr table = GVAR(gaddr, device + 0x40);
    return GVAR(gaddr, device + 0x28) + GVAR(uint32_t, table + (uint32_t)selector * 4u);
}

/* 0x800CF3E0. Negative masks clear bits, positive masks set bits. */
uint32_t UartUpdateRegister(gaddr device, uint64_t selector, int64_t bits)
{
    GDL_SAVED_OWN(0x003F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 (saved_width_own.py) */
    gdl_guest_frame(0x30);
    uint64_t saved = interrupt_mask(0x7f00);
    gaddr bank = 0;
    uint8_t previous_bank = 0;
    if (selector == 2 || selector == 4) {
        bank = bank_address(device);
        previous_bank = read_byte(bank);
        uint8_t value = read_byte(bank);
        write_byte(bank, value | 0x80);
    }
    gaddr address = register_address(device, selector);
    uint8_t old = read_byte(address);
    uint8_t value = bits < 0 ? old & (uint64_t)bits : old | (uint64_t)bits;
    write_byte(address, value);
    GVAR(uint8_t, device + (uint32_t)selector + 0x4c) = value;
    if (bank) write_byte(bank, previous_bank);
    interrupt_mask(saved);
    gdl_guest_frame_release();
    return old;
}

/* 0x800CF4CC. Register 2/4 access temporarily selects the alternate bank. */
uint32_t UartReadRegister(gaddr device, uint64_t selector)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    gdl_guest_frame(0x20);
    gaddr bank = 0;
    uint8_t previous_bank = 0;
    uint64_t saved = 0x7f00;
    if (selector == 2 || selector == 4) {
        saved = interrupt_mask(0x7f00);
        bank = bank_address(device);
        previous_bank = read_byte(bank);
        uint8_t value = read_byte(bank);
        write_byte(bank, value | 0x80);
    }
    uint8_t value = read_byte(register_address(device, selector));
    if (bank) {
        write_byte(bank, previous_bank);
        interrupt_mask(saved);
    }
    gdl_guest_frame_release();
    return value;
}

/* 0x800CF57C. Mirror the byte actually written in the per-port shadow. */
uint64_t UartWriteRegister(gaddr device, uint64_t selector, uint32_t value)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    gdl_guest_frame(0x20);
    gaddr bank = 0;
    uint8_t previous_bank = 0;
    uint64_t saved = 0x7f00;
    if (selector == 2 || selector == 4) {
        saved = interrupt_mask(0x7f00);
        bank = bank_address(device);
        previous_bank = read_byte(bank);
        uint8_t current = read_byte(bank);
        write_byte(bank, current | 0x80);
    }
    write_byte(register_address(device, selector), (uint8_t)value);
    gaddr shadow = device + (uint32_t)selector;
    GVAR(uint8_t, shadow + 0x4c) = (uint8_t)value;
    uint64_t result = (uint64_t)(int64_t)(int32_t)shadow;
    if (bank) {
        write_byte(bank, previous_bank);
        result = interrupt_mask(saved);
    }
    gdl_guest_frame_release();
    return result;
}

/* 0x800CFE68. Service the single configured port, then the optional hook. */
uint64_t UartService(uint64_t arg0, uint64_t arg1, uint64_t arg2, uint64_t arg3)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    gdl_guest_frame(0x20);
    gdl_guest_regs call = {0};
    call.a64_mask = 15;
    call.a64[0] = arg0;
    call.a64[1] = arg1;
    call.a64[2] = arg2;
    call.a64[3] = arg3;
    if (GVAR(uint32_t, 0x8020e138u)) {
        call.a64[0] = UINT64_C(0xffffffff8020e110);
        call.capture_a64 = 1;
        gdl_guest_call(0x800cfc34u, &call);
    }
    gaddr hook = GVAR(gaddr, 0x8020e168u);
    uint64_t result = 0;
    if (hook) {
        gdl_guest_call(hook, &call);
        result = call.v0_64;
    }
    gdl_guest_frame_release();
    return result;
}

/* 0x800CFB98. Raise the transmitter control bit when flow control permits it. */
uint64_t UartUpdateFlowControl(gaddr device)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    gdl_guest_frame(0x18);
    uint32_t status = UartReadRegister(device, 10);
    GVAR(uint32_t, device + 0x48) = status & 0xff;
    if ((GVAR(uint32_t, device + 0x9c) & 0x80000800u) == 0x80000000u) {
        uint32_t ready = status & 0x10;
        if (!GVAR(gaddr, device + 0x20) || !ready) {
            gdl_guest_frame_release();
            return ready;
        }
        uint32_t flags = GVAR(uint32_t, device + 0x88);
        if (flags & 2) {
            gdl_guest_frame_release();
            return 2;
        }
        UartUpdateRegister(device, 3, 2);
        flags = GVAR(uint32_t, device + 0x88) | 2;
        GVAR(uint32_t, device + 0x88) = flags;
        gdl_guest_frame_release();
        return (uint64_t)(int64_t)(int32_t)flags;
    }
    uint64_t result = UartUpdateRegister(device, 3, -9);
    gdl_guest_frame_release();
    return result;
}
