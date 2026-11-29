#include <stdint.h>

#include "debug/memory_tests.h"
#include "debug/selftest_menu.h"
#include "gdl_guest.h"
#include "libc/stream_frontends.h"
#include "os/timekeeper_conversion.h"

#define TIMEKEEPER_DC1E8_INITIAL_OPTIONS UINT32_C(0x8014B2F8)
#define TIMEKEEPER_DC1E8_HANDLER_TABLE UINT32_C(0x8014B480)
#define TIMEKEEPER_DC1E8_OPTION_BYTES UINT32_C(0x140)
#define TIMEKEEPER_DC1E8_OPTION_STRIDE UINT32_C(0x28)

static uint64_t timekeeper_dc1e8_word_arg(uint32_t value)
{
    return (uint64_t)(int64_t)(int32_t)value;
}

static uint32_t timekeeper_dc1e8_bcd(gaddr word_address)
{
    return (uint32_t)timekeeper_800db95c(
        timekeeper_dc1e8_word_arg(GVAR(uint32_t, word_address)));
}

static uint64_t timekeeper_dc1e8_option_menu(gaddr options)
{
    gdl_guest_regs regs = {0};
    const uint64_t options64 = timekeeper_dc1e8_word_arg(options);
    const uint64_t callback64 = timekeeper_dc1e8_word_arg(UINT32_C(0x800DC05C));
    regs.a[0] = options;
    regs.a[1] = UINT32_C(0x800DC05C);
    regs.a[2] = options;
    regs.a64[0] = options64;
    regs.a64[1] = callback64;
    regs.a64[2] = options64;
    regs.a64_mask = 0x07u;
    gdl_guest_call(UINT32_C(0x800E47A8), &regs);
    return regs.v0_64;
}

static void timekeeper_dc1e8_update_options(gaddr frame)
{
    const gaddr options = frame + 0x38u;
    const uint32_t s7 = GVAR(uint32_t, UINT32_C(0x8014B2A4));
    const uint32_t s6 = GVAR(uint32_t, UINT32_C(0x8014B270));
    uint32_t index = 0u;
    uint32_t step = 4u;

    for (;;) {
        const gaddr option = options + index * TIMEKEEPER_DC1E8_OPTION_STRIDE;
        const gaddr fields = option + 4u;
        const uint32_t label = GVAR(uint32_t, option);
        uint32_t field_step;
        uint16_t adjusted;
        uint32_t field_sum;

        if (label == 0u)
            break;

        field_step = (uint32_t)(int32_t)GVAR(int16_t, fields + 6u);
        adjusted = (uint16_t)(GVAR(uint16_t, fields + 6u) + step);
        GVAR(uint16_t, fields + 6u) = adjusted;
        field_sum = step;
        if ((int32_t)field_step != 0)
            field_sum = 4u;
        field_sum += (uint32_t)(int32_t)GVAR(int16_t, fields + 4u);
        GVAR(uint16_t, fields + 4u) = (uint16_t)field_sum;

        if (index < 7u) {
            const uint32_t handler = GVAR(uint32_t,
                TIMEKEEPER_DC1E8_HANDLER_TABLE + index * 4u);
            uint32_t value;

            switch (handler) {
            case UINT32_C(0x800DC320):
                value = GVAR(uint32_t, frame + 0x24u) + UINT32_C(0x76C);
                GVAR(uint32_t, fields) = (uint32_t)timekeeper_800db95c(
                    timekeeper_dc1e8_word_arg(value));
                break;
            case UINT32_C(0x800DC32C):
                value = GVAR(uint32_t, frame + 0x20u);
                GVAR(uint32_t, fields) = value + 1u;
                GVAR(uint32_t, fields + 0x0Cu) = s7 + (value << 2);
                break;
            case UINT32_C(0x800DC34C):
                GVAR(uint32_t, fields) = timekeeper_dc1e8_bcd(frame + 0x1Cu);
                (void)timekeeper_800dc05c(options, index, options);
                break;
            case UINT32_C(0x800DC374):
                value = GVAR(uint32_t, frame + 0x28u) << 2;
                GVAR(uint32_t, fields + 0x0Cu) = s6 + value;
                break;
            case UINT32_C(0x800DC388):
                GVAR(uint32_t, fields) = timekeeper_dc1e8_bcd(frame + 0x18u);
                break;
            case UINT32_C(0x800DC394):
                GVAR(uint32_t, fields) = timekeeper_dc1e8_bcd(frame + 0x14u);
                break;
            case UINT32_C(0x800DC3A0):
                GVAR(uint32_t, fields) = timekeeper_dc1e8_bcd(frame + 0x10u);
                break;
            default:
                /* Only the unchanged ELF-backed dispatch table is claimed. */
                break;
            }
        }

        step += field_step;
        index += 1u;
    }
}

static void timekeeper_dc1e8_commit(gaddr frame)
{
    const gaddr tuple = frame + 0x10u;
    uint32_t value;
    uint32_t text;

    value = (uint32_t)timekeeper_800db8f8(
        timekeeper_dc1e8_word_arg(GVAR(uint32_t, frame + 0xB4u)));
    GVAR(uint32_t, frame + 0x24u) = value - UINT32_C(0x76C);

    GVAR(uint32_t, frame + 0x20u) = GVAR(uint32_t, frame + 0x64u) - 1u;
    (void)timekeeper_800db8f8(
        timekeeper_dc1e8_word_arg(GVAR(uint32_t, frame + 0x8Cu)));
    (void)timekeeper_800db8f8(
        timekeeper_dc1e8_word_arg(GVAR(uint32_t, frame + 0xDCu)));
    GVAR(uint32_t, frame + 0x14u) = (uint32_t)timekeeper_800db8f8(
        timekeeper_dc1e8_word_arg(GVAR(uint32_t, frame + 0x104u)));
    GVAR(uint32_t, frame + 0x10u) = (uint32_t)timekeeper_800db8f8(
        timekeeper_dc1e8_word_arg(GVAR(uint32_t, frame + 0x12Cu)));

    GVAR(uint32_t, frame + 0x178u) =
        (uint32_t)timekeeper_800db9ec(tuple);
    text = gdl_time_adapter(frame + 0x178u);
    GVAR(uint32_t, frame + 0x178u) = text;
    for (uint32_t offset = 0u; offset < 0x24u; offset += 4u)
        GVAR(uint32_t, tuple + offset) = GVAR(uint32_t, text + offset);
    (void)timekeeper_800dbc00(timekeeper_dc1e8_word_arg(tuple));
}

/* Raw entry [0x800DC1E8,0x800DC444), 604 bytes.  The original's final
 * branch reaches an unassigned 36-word tail at 0x800DC444..0x800DC4D4;
 * this source also follows that date conversion/RTC-write/return tail. */
uint64_t timekeeper_800dc1e8(void)
{
    GDL_SAVED_OWN(0x00FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 (saved_width_own.py) */
    const gaddr frame = gdl_guest_frame(0x1A8u);
    const uint32_t line_word = GVAR(uint32_t, UINT32_C(0x8021D31C)) - 2u;
    int32_t line = (int32_t)line_word;

    line = StPrompt(line, UINT32_C(0x8014B58C), UINT32_C(0x8014B4D0), 0x8800u);
    line = StPrompt(line, UINT32_C(0x8014B470), UINT32_C(0x8014B568), 0x8800u);
    (void)StPrompt(line, UINT32_C(0x8014B5A8), UINT32_C(0x8014B510), 0x8800u);

    for (uint32_t offset = 0u; offset < TIMEKEEPER_DC1E8_OPTION_BYTES; offset += 4u)
        GVAR(uint32_t, frame + 0x38u + offset) =
            GVAR(uint32_t, TIMEKEEPER_DC1E8_INITIAL_OPTIONS + offset);

    (void)timekeeper_800dbacc(frame + 0x10u);
    timekeeper_dc1e8_update_options(frame);

    for (;;) {
        const uint64_t button = timekeeper_dc1e8_option_menu(frame + 0x38u);
        if (button != UINT64_C(0x00600000))
            break;
        if ((GVAR(uint16_t, frame + 0x94u) & 0x1000u) == 0u) {
            timekeeper_dc1e8_commit(frame);
            break;
        }
    }

    gdl_guest_frame_release();
    return 0u;
}
