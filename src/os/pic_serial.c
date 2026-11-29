#include "os/pic_serial.h"

#include "engine/gdl_engine.h"
#include "fsys/ide.h"
#include "gdl_guest.h"
#ifdef GDL_NATIVE_SAVE_KERNEL
#include "native_save_kernel.h"
#endif

#define PIC_SERIAL_NILE_OFFSET 0xE0u

static uint64_t pic_serial_sx32(uint32_t value)
{
    return (uint64_t)(int64_t)(int32_t)value;
}

static uint64_t pic_serial_sx8(uint8_t value)
{
    return pic_serial_sx32((uint32_t)(int32_t)(int8_t)value);
}

static uint64_t pic_serial_call(gaddr target, uint64_t args[4],
                                uint64_t entry_r2, gaddr return_pc,
                                gaddr call_sp)
{
    gdl_guest_regs call = {0};
    call.a64_mask = 0x0Fu;
    call.capture_a64 = 1u;
    for (uint32_t i = 0u; i < 4u; ++i) call.a64[i] = args[i];
    gdl_guest_call_at(target, &call, entry_r2, return_pc, call_sp);
    for (uint32_t i = 0u; i < 4u; ++i) args[i] = call.a64[i];
    return call.v0_64;
}

static uint32_t pic_serial_mulhi(uint32_t left, uint32_t right)
{
    return (uint32_t)(((uint64_t)left * right) >> 32);
}

static uint32_t pic_serial_lb_digit(gaddr address)
{
    return (uint32_t)((int32_t)(int8_t)GVAR(uint8_t, address) - 0x30);
}

static uint64_t pic_serial_format_call(uint64_t args[4], uint64_t entry_r2,
                                       gaddr return_pc, gaddr call_sp,
                                       uint64_t s0, uint64_t s1)
{
    gdl_guest_regs call = {0};
    call.a64_mask = 0x0Fu;
    call.capture_a64 = 1u;
    for (uint32_t i = 0u; i < 4u; ++i) call.a64[i] = args[i];
    call.use_s0_64 = 1u;
    call.s0_64 = s0;
    call.use_s1_64 = 1u;
    call.s1_64 = s1;
    gdl_guest_call_at(0x80114DB8u, &call, entry_r2, return_pc, call_sp);
    for (uint32_t i = 0u; i < 4u; ++i) args[i] = call.a64[i];
    return call.v0_64;
}

/* 0x800F7274. Toggle the PIC control bits through the original Nile helpers. */
uint64_t pic_serial_800f7274(void)
{
    const gaddr frame = gdl_guest_frame(0x20u);
    const gaddr command = frame + 0x10u;
    const uint32_t saved_ra = (uint32_t)gdl_guest_gpr_read64(31u);
    GVAR(uint32_t, frame + 0x18u) = saved_ra;

    uint64_t args[4] = {
        pic_serial_sx32(command),
        pic_serial_sx32(PIC_SERIAL_NILE_OFFSET),
        gdl_guest_gpr_read64(6u),
        gdl_guest_gpr_read64(7u),
    };
    uint64_t r2 = gdl_guest_gpr_read64(2u);
    r2 = pic_serial_call(0x80010744u, args, r2, 0x800F7288u, frame);

    GVAR(uint8_t, command + 7u) |= 0x40u;
    GVAR(uint8_t, command + 7u) |= 0x80u;
    args[0] = 0u;
    args[1] = pic_serial_sx32(PIC_SERIAL_NILE_OFFSET);
    args[2] = pic_serial_sx32(command);
    r2 = GVAR(uint8_t, command + 7u);
    r2 = pic_serial_call(0x80010704u, args, r2, 0x800F72B4u, frame);

    GVAR(uint8_t, command) &= 0xF1u;
    GVAR(uint8_t, command + 7u) &= 0xDFu;
    args[0] = 0u;
    args[1] = pic_serial_sx32(PIC_SERIAL_NILE_OFFSET);
    args[2] = pic_serial_sx32(command);
    r2 = GVAR(uint8_t, command + 7u);
    r2 = pic_serial_call(0x80010704u, args, r2, 0x800F72E0u, frame);

    args[0] = pic_serial_sx32(100000u);
    r2 = pic_serial_call(0x80010F40u, args, r2, 0x800F72ECu, frame);

    GVAR(uint8_t, command + 7u) &= 0x7Fu;
    GVAR(uint8_t, command + 7u) &= 0xBFu;
    args[0] = 0u;
    args[1] = pic_serial_sx32(PIC_SERIAL_NILE_OFFSET);
    args[2] = pic_serial_sx32(command);
    r2 = GVAR(uint8_t, command + 7u);
    r2 = pic_serial_call(0x80010704u, args, r2, 0x800F7318u, frame);

    args[0] = pic_serial_sx32(command);
    args[1] = pic_serial_sx32(PIC_SERIAL_NILE_OFFSET);
    const uint64_t result = pic_serial_call(0x80010744u, args, r2,
                                             0x800F7324u, frame);

    for (uint32_t i = 0u; i < 4u; ++i) gdl_guest_gpr_out_set(4u + i, args[i]);
    gdl_guest_gpr_out_set(1u, pic_serial_sx32(0xBFA00000u));
    gdl_guest_gpr_out_set(5u, pic_serial_sx32(0xBFA000E0u));
    gdl_guest_gpr_out_set(31u, pic_serial_sx32(GVAR(uint32_t, frame + 0x18u)));
    gdl_guest_frame_release();
    return result;
}

/* 0x800F7124 returns the serial-string pointer table, initializing it on a cache miss. */
uint64_t pic_serial_800f7124(void)
{
    const gaddr table = 0x80214658u;
    const gaddr strings[3] = { 0x80214628u, 0x80214638u, 0x80214648u };
    const uint32_t cached = GVAR(uint32_t, table);
    const uint32_t saved_ra = (uint32_t)gdl_guest_gpr_read64(31u);
    const uint64_t callback_r2 = pic_serial_sx32(cached);
    uint64_t args[4] = {
        gdl_guest_gpr_read64(4u), gdl_guest_gpr_read64(5u),
        gdl_guest_gpr_read64(6u), gdl_guest_gpr_read64(7u),
    };
    const gaddr frame = gdl_guest_frame(0x28u);
    GVAR(uint32_t, frame + 0x20u) = saved_ra;

    if (!cached) {
        args[0] = pic_serial_sx32(frame + 0x10u);
#ifdef GDL_NATIVE_SAVE_KERNEL
        if (gdl_native_services_enabled()) {
            if (!gdl_native_pic_serial_copy(GPTR(uint8_t, frame + 0x10u), 16u)) {
                gdl_guest_frame_release();
                return 0u;
            }
            (void)pic_serial_call(0x800F6E28u, args, 0u,
                                  0x800F7234u, frame);
        } else
#endif
        {
            /* ORACLE-ONLY: protocol read and formatting are retained for lockstep. */
            uint64_t status = pic_serial_call(0x800F6BA0u, args, callback_r2,
                                              0x800F7140u, frame);
            if (status == 0u) {
                args[0] = pic_serial_sx32(frame + 0x10u);
                (void)pic_serial_call(0x800F6E28u, args, status,
                                      0x800F7234u, frame);
            } else {
                static const gaddr source[3] = { 0x8014F528u, 0x8014F538u, 0x8014F548u };
                static const uint32_t length[3] = { 15u, 13u, 10u };
                for (uint32_t table_index = 0u; table_index < 3u; ++table_index) {
                    for (uint32_t i = 0u; i < length[table_index]; ++i)
                        GVAR(uint8_t, strings[table_index] + i) =
                            GVAR(uint8_t, source[table_index] + i);
                }
                args[1] = pic_serial_sx8(GVAR(uint8_t, source[2] + 8u));
                args[2] = pic_serial_sx8(GVAR(uint8_t, source[2] + 9u));
                args[3] = pic_serial_sx32(strings[2]);
            }
        }
        GVAR(gaddr, table) = strings[0];
        GVAR(gaddr, table + 4u) = strings[1];
        GVAR(gaddr, table + 8u) = strings[2];
    }

    for (uint32_t i = 0u; i < 4u; ++i) gdl_guest_gpr_out_set(4u + i, args[i]);
    gdl_guest_gpr_out_set(31u, pic_serial_sx32(GVAR(uint32_t, frame + 0x20u)));
    gdl_guest_frame_release();
    return pic_serial_sx32(table);
}

/* 0x800F6E28 formats the serial controller's packed numeric fields. */
uint64_t pic_serial_800f6e28(gaddr serial_bytes)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    const uint64_t entry_s0 = gdl_guest_gpr_read64(16u);
    const uint64_t entry_s1 = gdl_guest_gpr_read64(17u);
    const uint32_t saved_ra = (uint32_t)gdl_guest_gpr_read64(31u);
    const uint64_t live_s0 = gdl_guest_gpr_read64(4u);
    const gaddr frame = gdl_guest_frame(0x80u);
    const gaddr digits = frame + 0x68u;
    GVAR(uint32_t, frame + 0x70u) = (uint32_t)entry_s0;
    GVAR(uint32_t, frame + 0x74u) = (uint32_t)entry_s1;
    GVAR(uint32_t, frame + 0x78u) = saved_ra;
    const uint64_t live_s1 = pic_serial_sx32(digits);
    uint64_t args[4] = {0u, 0u, 0u, 0u};
    uint64_t result;

    uint32_t value = ((uint32_t)GVAR(uint8_t, serial_bytes + 2u) << 16) +
                     ((uint32_t)GVAR(uint8_t, serial_bytes + 1u) << 8) +
                     GVAR(uint8_t, serial_bytes);
    value -= 0x3D74u;
    uint32_t quotient = pic_serial_mulhi(value, 0x070CC729u) >> 4;
    args[0] = live_s1;
    args[1] = 6u;
    args[2] = pic_serial_sx32(0x8014F4E8u);
    args[3] = pic_serial_sx32(quotient - GVAR(uint8_t, serial_bytes + 0x0Cu));
    result = pic_serial_format_call(args,
        pic_serial_sx32(GVAR(uint8_t, serial_bytes + 0x0Cu)),
        0x800F6E90u, frame, live_s0, live_s1);

    const uint32_t digit0 = pic_serial_lb_digit(digits);
    const uint32_t digit1 = pic_serial_lb_digit(digits + 1u);
    const uint32_t digit2 = pic_serial_lb_digit(digits + 2u);
    const uint32_t digit3 = pic_serial_lb_digit(digits + 3u);
    GVAR(uint32_t, frame + 0x54u) = digit0;
    GVAR(uint32_t, frame + 0x34u) = digit1;
    GVAR(uint32_t, frame + 0x3Cu) = digit2;
    GVAR(uint32_t, frame + 0x4Cu) = digit3;

    value = ((uint32_t)GVAR(uint8_t, serial_bytes + 6u) << 24) +
            ((uint32_t)GVAR(uint8_t, serial_bytes + 5u) << 16) +
            ((uint32_t)GVAR(uint8_t, serial_bytes + 4u) << 8) +
            GVAR(uint8_t, serial_bytes + 3u);
    value += 0xFF8E1DA7u;
    const uint32_t mul_hi = pic_serial_mulhi(value, 0xF84D1BF3u);
    quotient = mul_hi >> 12;
    const uint32_t byte12 = GVAR(uint8_t, serial_bytes + 0x0Cu);
    const uint32_t byte13 = GVAR(uint8_t, serial_bytes + 0x0Du);
    const uint32_t third_value = quotient - byte13 - byte13 - byte12;
    args[0] = live_s1;
    args[1] = 6u;
    args[2] = pic_serial_sx32(0x8014F4F0u);
    args[3] = pic_serial_sx32(third_value);
    result = pic_serial_format_call(args, pic_serial_sx32(quotient),
        0x800F6F30u, frame, live_s0, live_s1);

    const uint32_t digit0_second = pic_serial_lb_digit(digits);
    const uint32_t digit1_second = pic_serial_lb_digit(digits + 1u);
    const uint32_t digit2_second = pic_serial_lb_digit(digits + 2u);
    const uint32_t digit3_second = pic_serial_lb_digit(digits + 3u);
    const uint32_t digit4_second = pic_serial_lb_digit(digits + 4u);
    GVAR(uint32_t, frame + 0x30u) = digit0_second;
    GVAR(uint32_t, frame + 0x28u) = digit2_second;
    GVAR(uint32_t, frame + 0x50u) = digit1_second;
    GVAR(uint32_t, frame + 0x40u) = digit4_second;
    GVAR(uint32_t, frame + 0x48u) = digit3_second;

    value = ((uint32_t)GVAR(uint8_t, serial_bytes + 9u) << 16) +
            ((uint32_t)GVAR(uint8_t, serial_bytes + 8u) << 8) +
            GVAR(uint8_t, serial_bytes + 7u) + 0xFFFE0C10u;
    const uint32_t mul_hi3 = pic_serial_mulhi(value, 0x26AB009Du);
    quotient = mul_hi3 + ((value - mul_hi3) >> 1);
    quotient >>= 12;
    const uint32_t fifth_value = quotient - byte13 * 5u;
    args[0] = live_s1;
    args[1] = 6u;
    args[2] = pic_serial_sx32(0x8014F4F8u);
    args[3] = pic_serial_sx32(fifth_value);
    result = pic_serial_format_call(args, pic_serial_sx32(byte13),
        0x800F6FD8u, frame, live_s0, live_s1);

    const uint32_t value_a = pic_serial_lb_digit(digits);
    const uint32_t value_b = pic_serial_lb_digit(digits + 1u);
    const uint32_t value_c = pic_serial_lb_digit(digits + 2u);
    GVAR(uint32_t, frame + 0x2Cu) = value_a;
    GVAR(uint32_t, frame + 0x44u) = value_b;
    GVAR(uint32_t, frame + 0x38u) = value_c;
    GVAR(uint32_t, frame + 0x10u) = value_a;
    GVAR(uint32_t, frame + 0x14u) = GVAR(uint32_t, frame + 0x30u);

    args[0] = pic_serial_sx32(0x80214638u);
    args[1] = 16u;
    args[2] = pic_serial_sx32(0x8014F500u);
    args[3] = pic_serial_sx32(GVAR(uint32_t, frame + 0x28u));
    result = pic_serial_format_call(args,
        pic_serial_sx32(GVAR(uint32_t, frame + 0x30u)),
        0x800F7024u, frame, live_s0, live_s1);

    GVAR(uint32_t, frame + 0x10u) = GVAR(uint32_t, frame + 0x38u);
    GVAR(uint32_t, frame + 0x14u) = GVAR(uint32_t, frame + 0x3Cu);
    GVAR(uint32_t, frame + 0x18u) = GVAR(uint32_t, frame + 0x40u);
    GVAR(uint32_t, frame + 0x1Cu) = GVAR(uint32_t, frame + 0x44u);
    GVAR(uint32_t, frame + 0x20u) = GVAR(uint32_t, frame + 0x48u);
    args[0] = pic_serial_sx32(0x80214628u);
    args[1] = 16u;
    args[2] = pic_serial_sx32(0x8014F508u);
    args[3] = pic_serial_sx32(GVAR(uint32_t, frame + 0x34u));
    result = pic_serial_format_call(args,
        pic_serial_sx32(GVAR(uint32_t, frame + 0x48u)),
        0x800F7068u, frame, live_s0, live_s1);

    const uint32_t packed = ((uint32_t)GVAR(uint8_t, serial_bytes + 0x0Au) << 8) +
                            GVAR(uint8_t, serial_bytes + 0x0Bu);
    const uint32_t day_hi = pic_serial_mulhi(packed, 0xB02C0B03u);
    const uint32_t day_q = day_hi >> 8;
    const uint32_t remainder = packed - (day_q * 372u);
    const uint32_t year_hi = pic_serial_mulhi(packed, 0x08421085u);
    quotient = year_hi + ((packed - year_hi) >> 1);
    quotient >>= 4;
    const uint32_t hidden_r2 = quotient * 31u;
    GVAR(uint32_t, frame + 0x14u) = day_q + 0x7BCu;
    GVAR(uint32_t, frame + 0x10u) = packed - hidden_r2;
    const uint32_t week_hi = pic_serial_mulhi(remainder, 0x08421085u);
    uint32_t week_q = week_hi + ((remainder - week_hi) >> 1);
    week_q >>= 4;
    args[0] = pic_serial_sx32(0x80214648u);
    args[1] = 16u;
    args[2] = pic_serial_sx32(0x8014F518u);
    args[3] = pic_serial_sx32(week_q + 1u);
    result = pic_serial_format_call(args, pic_serial_sx32(hidden_r2),
        0x800F7110u, frame, live_s0, live_s1);

    for (uint32_t i = 0u; i < 4u; ++i) gdl_guest_gpr_out_set(4u + i, args[i]);
    gdl_guest_gpr_out_set(16u, pic_serial_sx32(GVAR(uint32_t, frame + 0x70u)));
    gdl_guest_gpr_out_set(17u, pic_serial_sx32(GVAR(uint32_t, frame + 0x74u)));
    gdl_guest_gpr_out_set(31u, pic_serial_sx32(GVAR(uint32_t, frame + 0x78u)));
    gdl_guest_frame_release();
    return result;
}
