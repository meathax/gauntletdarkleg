/* Module game_debug (0x80079F44 .. 0x80080B70), part 3: the passport list of the debug display. */
#include <string.h>
#include "gdl_fp.h"
#include "debug_a.h"

#define G_PP_LIST_FIRST 0x802013A8u /* int: first passport shown */
#define FN_EEPROM_WORD  0x800CAF68u /* eeprom_800caf68(index): word of the EEPROM image (75: virtual clock, 76: number of passports) */
#define FN_PP_CAPACITY  0x80066514u /* PassportNvCapacity() */
#define FN_PP_FETCH     0x800662F0u /* PassportNvFetch(n) */
#define FN_PP_INITIALS  0x8006633Cu /* PassportNvInitials(): string */
#define FN_PP_CODE      0x800663A4u /* PassportNvCode(): string */
#define FN_PP_STAMP     0x8006640Cu /* PassportNvStamp(): virtual clock stamp */
#define FN_PP_LEVELS    0x8006642Cu /* PassportNvLevels() */
#define FN_PP_AGE       0x8006648Cu /* PassportNvAge() */

/* The virtual clock counts minutes of 60 ... : a stamp t splits into t % 60, then (t / 60) % 12, then days (t / 720)
 * % 30 + 1, months % 12 + 1 and years + 1 of 12 months of 30 days (the screen prints YY/MM/DD HH:MM). */
static void split_clock(int32_t t, int32_t *yy, int32_t *mo, int32_t *dd, int32_t *hh, int32_t *mi)
{
    int32_t q = t / 60;

    *mi = t - q * 60;
    t = q;
    q = t / 12;
    *hh = t - q * 12;
    t = q;
    q = t / 30;
    *dd = t - q * 30 + 1;
    t = q;
    q = t / 12;
    *mo = t - q * 12 + 1;
    *yy = q + 1;
}

/* 0x8007EBB4
 * The passport list screen: a header with the total number of passports, the capacity and the virtual clock, then
 * one row per passport from G_PP_LIST_FIRST (30 rows, lines 6 and up, stopping at the last passport): index, initials,
 * code, the stamp as YY/MM/DD HH:MM, level count and age. */
void PassportDebugList(void)
{
    GDL_SAVED_OWN(0x40FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 fp (saved_width_own.py) */
    int32_t yy, mo, dd, hh, mi, total, index, line = 6;
    gdl_guest_regs r = { { 0 } };

    gdl_call_i4(FN_DBG_SERVICES_3F58, 0x1C00, 0, 0, 0);
    split_clock((int32_t)gdl_call_i4(FN_EEPROM_WORD, 75, 0, 0, 0), &yy, &mo, &dd, &hh, &mi);
    total = (int32_t)gdl_call_i4(FN_EEPROM_WORD, 76, 0, 0, 0);
    r.a[0] = 2;
    r.a[1] = 2;
    r.a[2] = 0x8012F494u;
    r.a[3] = (uint32_t)total;
    r.stack[0] = gdl_call_i4(FN_PP_CAPACITY, 0, 0, 0, 0);
    r.stack[1] = (uint32_t)yy;
    r.stack[2] = (uint32_t)mo;
    r.stack[3] = (uint32_t)dd;
    r.stack[4] = (uint32_t)hh;
    r.stack[5] = (uint32_t)mi;
    r.stack_words = 6;
    gdl_guest_call(FN_DBG_TEXT_LINE, &r);
    gdl_call_i4(FN_DBG_TEXT_LINE, 2, 4, 0x8012F4D8u, 0);
    gdl_call_i4(FN_DBG_TEXT_LINE, 2, 5, 0x8012F500u, 0);
    index = DBG_I32(G_PP_LIST_FIRST);
    do {
        uint32_t stamp, initials, code, levels, age;

        if (!(index < (int32_t)gdl_call_i4(FN_EEPROM_WORD, 76, 0, 0, 0)))
            break;
        gdl_call_i4(FN_PP_FETCH, (uint32_t)index, 0, 0, 0);
        stamp = gdl_call_i4(FN_PP_STAMP, 0, 0, 0, 0);
        split_clock((int32_t)stamp, &yy, &mo, &dd, &hh, &mi);
        initials = gdl_call_i4(FN_PP_INITIALS, 0, 0, 0, 0);
        code = gdl_call_i4(FN_PP_CODE, 0, 0, 0, 0);
        levels = gdl_call_i4(FN_PP_LEVELS, 0, 0, 0, 0);
        age = gdl_call_i4(FN_PP_AGE, 0, 0, 0, 0);
        memset(&r, 0, sizeof r);
        r.a[0] = 2;
        r.a[1] = (uint32_t)line;
        r.a[2] = 0x8012F528u;
        r.a[3] = (uint32_t)index;
        r.stack[0] = initials;
        r.stack[1] = code;
        r.stack[2] = (uint32_t)yy;
        r.stack[3] = (uint32_t)mo;
        r.stack[4] = (uint32_t)dd;
        r.stack[5] = (uint32_t)hh;
        r.stack[6] = (uint32_t)mi;
        r.stack[7] = levels;
        r.stack[8] = age;
        r.stack_words = 9;
        line++;
        gdl_guest_call(FN_DBG_TEXT_LINE, &r);
        index++;
    } while (index < DBG_I32(G_PP_LIST_FIRST) + 30);
}
