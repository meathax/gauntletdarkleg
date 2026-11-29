#include <stdint.h>

#include "engine/gdl_engine.h"
#include "gdl_guest.h"
#include "os/timekeeper_conversion.h"

#define TIMEKEEPER_DBDCC_DBACC 0x800DBACCu
#define TIMEKEEPER_DBDCC_SNPRINTF 0x80114DB8u
#define TIMEKEEPER_DBDCC_TEXT 0x800DF8A8u
#define TIMEKEEPER_DBDCC_MONTH_TABLE 0x8014B2A4u
#define TIMEKEEPER_DBDCC_WEEKDAY_TABLE 0x8014B270u
#define TIMEKEEPER_DBDCC_FORMAT 0x8014B2D8u

static uint64_t timekeeper_dbdcc_sign_extend_word(uint32_t value)
{
    return (uint64_t)(int64_t)(int32_t)value;
}

static void timekeeper_dbdcc_set_arg(gdl_guest_regs *regs, unsigned index,
                                     uint64_t value)
{
    regs->a[index] = (uint32_t)value;
    regs->a64[index] = value;
}

/* 0x800DBDCC, raw extent [0x800DBDCC,0x800DBE8C). The entry copies all three
 * arguments to s0-s2 with DADDU, then DBACC's SW/LW saves sign-extend their
 * low words before the later draw call. This preserves that nested raw effect,
 * builds the tm at frame+0x78, formats seven varargs, and calls the text
 * boundary with the post-DBACC x/y/color values. */
void RtcFormatDate(uint64_t x, uint64_t y, uint64_t color)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    const gaddr frame = gdl_guest_frame(0xB0u);
    const gaddr tuple = frame + 0x78u;

    (void)timekeeper_800dbacc(timekeeper_dbdcc_sign_extend_word(tuple));

    const uint32_t month = GVAR(uint32_t, frame + 0x88u);
    const uint32_t weekday = GVAR(uint32_t, frame + 0x90u);
    const uint32_t month_offset = month << 2;
    const uint32_t weekday_offset = weekday << 2;
    const gaddr month_table = GVAR(gaddr, TIMEKEEPER_DBDCC_MONTH_TABLE);
    const gaddr weekday_table = GVAR(gaddr, TIMEKEEPER_DBDCC_WEEKDAY_TABLE);
    const gaddr month_name = month_table + month_offset;
    const gaddr weekday_name = weekday_table + weekday_offset;

    gdl_guest_regs formatter = {0};
    formatter.a64_mask = 0x0Fu;
    timekeeper_dbdcc_set_arg(&formatter, 0u,
                             timekeeper_dbdcc_sign_extend_word(frame + 0x28u));
    timekeeper_dbdcc_set_arg(&formatter, 1u, 0x50u);
    timekeeper_dbdcc_set_arg(&formatter, 2u,
                             timekeeper_dbdcc_sign_extend_word(TIMEKEEPER_DBDCC_FORMAT));
    timekeeper_dbdcc_set_arg(&formatter, 3u,
                             timekeeper_dbdcc_sign_extend_word(weekday_name));
    formatter.stack[0] = month_name;
    formatter.stack[1] = GVAR(uint32_t, frame + 0x84u);
    formatter.stack[2] =
        GVAR(uint32_t, frame + 0x8Cu) + 0x76Cu;
    formatter.stack[3] = GVAR(uint32_t, frame + 0x80u);
    formatter.stack[4] = GVAR(uint32_t, frame + 0x7Cu);
    formatter.stack[5] = GVAR(uint32_t, frame + 0x78u);
    formatter.stack_words = 6u;
    gdl_guest_call(TIMEKEEPER_DBDCC_SNPRINTF, &formatter);

    gdl_guest_regs draw = {0};
    draw.a64_mask = 0x0Fu;
    timekeeper_dbdcc_set_arg(&draw, 0u,
                             timekeeper_dbdcc_sign_extend_word((uint32_t)x));
    timekeeper_dbdcc_set_arg(&draw, 1u,
                             timekeeper_dbdcc_sign_extend_word((uint32_t)y));
    timekeeper_dbdcc_set_arg(&draw, 2u,
                             timekeeper_dbdcc_sign_extend_word(frame + 0x28u));
    timekeeper_dbdcc_set_arg(&draw, 3u,
                             timekeeper_dbdcc_sign_extend_word((uint32_t)color));
    gdl_guest_call(TIMEKEEPER_DBDCC_TEXT, &draw);
    gdl_guest_frame_release();
}
