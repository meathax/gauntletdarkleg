/* Module game_debug (0x80079F44 .. 0x80080B70), part 1: the small helpers of the debug displays (locator / transmitter
 * debug, player bit strings, the slot table, digit magnitudes of the score displays, the lights reset). */
#include <string.h>
#include "gdl_fp.h"
#include "gdl_guest_fp_ops.h"
#include "debug_a.h"

#define PLAYER(i) (G_GD_PLAYERS + (uint32_t)(i) * G_GD_PLAYER_SIZE)
#define TRANSMITTER(i) (G_GD_TRANSMITTERS + (uint32_t)(i) * 28u)

/* 0x8007A184
 * Hold a debug value: when the game time plus `seconds` plus 1/30 s is later than the stored hold time, store that
 * time and `value`. */
void game_debug_8007a184(float seconds, float value)
{
    float t = DBG_F32(G_GD_GAME_TIME) + seconds;
    float until = t + gdl_bits_float(0x3D088889u);

    if (DBG_F32(G_GD_OQ_NEXT + 4) < until) {
        DBG_F32(G_GD_OQ_NEXT + 4) = until;
        DBG_F32(G_GD_OQ_NEXT + 8) = value;
    }
}

/* 0x8007A6A8
 * Select the debug display for a slot: 0 when the slot is below 8 and the game-state flag 0x4000 is clear,
 * otherwise 0x800, or 0x1800 when the slot is the current combo block. */
void game_debug_8007a6a8(int32_t slot)
{
    uint32_t sel;

    if (!(DBG_U32(G_GD_GAME_STATE) & 0x4000u) && slot < 8) {
        sel = 0;
    } else {
        sel = 0x800;
        if ((DBG_U32(G_GD_COMBO_BLOCK + 4) ^ (uint32_t)slot) == 0)
            sel = 0x1800;
    }
    gdl_call_i4(FN_DBG_SERVICES_3F58, sel, 0, 0, 0);
}

/* 0x8007A6FC
 * Bit string ('0'/'1', 13 characters, no terminator written) of the OR of the +0x7B8 words of the players whose
 * state word (+200) is 1.  Returns the string. */
const char *game_debug_8007a6fc(void)
{
    int32_t mask = 0;
    int i;

    for (i = 0; i < 4; i++) {
        if (DBG_I32(PLAYER(i) + 200) == 1)
            mask |= DBG_I32(PLAYER(i) + 0x7B8);
    }
    for (i = 0; i < 13; i++)
        GVAR(char, G_GD_PLAYER_MASK_A + (uint32_t)i) = ((mask >> i) & 1) ? '1' : '0';
    return GPTR(const char, G_GD_PLAYER_MASK_A);
}

/* 0x8007A774
 * The same for the +0x7BC words, 11 characters at G_GD_PLAYER_MASK_B. */
const char *game_debug_8007a774(void)
{
    int32_t mask = 0;
    int i;

    for (i = 0; i < 4; i++) {
        if (DBG_I32(PLAYER(i) + 200) == 1)
            mask |= DBG_I32(PLAYER(i) + 0x7BC);
    }
    for (i = 0; i < 11; i++)
        GVAR(char, G_GD_PLAYER_MASK_B + (uint32_t)i) = ((mask >> i) & 1) ? '1' : '0';
    return GPTR(const char, G_GD_PLAYER_MASK_B);
}

/* 0x8007AF54
 * Slot of an id in the table of ten 10-byte records (the id is the s16 at +8): the index (1..9) of the record that
 * holds it; otherwise the first free record (key 0, index 1..9) takes it; 7 when the table is full.  Record 0 is
 * never used. */
int32_t game_debug_8007af54(int32_t id)
{
    int32_t i;
    gaddr rec = G_GD_SLOT_TABLE + 10u;

    for (i = 1;; i++, rec += 10u) {
        if (GVAR(int16_t, rec + 8) == (int16_t)id)
            return i;
        if (!(i + 1 < 10))
            break;
    }
    rec = G_GD_SLOT_TABLE + 10u;
    for (i = 1;; i++, rec += 10u) {
        if (GVAR(int16_t, rec + 8) == 0) {
            GVAR(int16_t, rec + 8) = (int16_t)id;
            return i;
        }
        if (!(i + 1 < 10))
            break;
    }
    return 7;
}

/* 0x8007DAEC
 * Sum of four u16 values, as an s16. */
int32_t game_debug_8007daec(const uint16_t *words)
{
    int32_t sum = 0;
    int i;

    for (i = 0; i < 4; i++)
        sum += words[i];
    return (int16_t)sum;
}

/* 0x8007DB1C
 * Bubble-sort the ten records of the slot table (five s16 each) by the key at +8, ascending: adjacent records are
 * swapped when the later key is smaller, until a pass makes no swap. */
void game_debug_8007db1c(void)
{
    int swapped;

    do {
        int i;

        swapped = 0;
        for (i = 0; i < 9; i++) {
            gaddr cur = G_GD_SLOT_TABLE + (uint32_t)i * 10u, next = cur + 10u;

            if (GVAR(int16_t, next + 8) < GVAR(int16_t, cur + 8)) {
                int k;

                swapped = 1;
                for (k = 0; k < 5; k++) {
                    int16_t a = GVAR(int16_t, cur + 2u * (uint32_t)k);
                    uint16_t b = GVAR(uint16_t, next + 2u * (uint32_t)k);

                    GVAR(uint16_t, cur + 2u * (uint32_t)k) = b;
                    GVAR(int16_t, next + 2u * (uint32_t)k) = a;
                }
            }
        }
    } while (swapped);
}

/* 0x8007DBB0
 * When the four s16 values are not all zero (their u16 sum is non-zero), print one debug line "  -%s %3d %3d %3d %3d"
 * at (column, *line) and advance *line. */
void game_debug_8007dbb0(int32_t column, int32_t *line, int32_t arg, const int16_t *values)
{
    GDL_SAVED_OWN(0x000F0000u); /* raw SW/LW: s0 s1 s2 s3 (saved_width_own.py) */
    gdl_guest_regs r = { { 0 } };

    if ((int16_t)game_debug_8007daec((const uint16_t *)values) == 0)
        return;
    r.a[0] = (uint32_t)column;
    r.a[1] = (uint32_t)*line;
    *line = *line + 1;
    r.a[2] = 0x8012EF34u;
    r.a[3] = (uint32_t)arg;
    r.stack[0] = (uint32_t)(int32_t)values[0];
    r.stack[1] = (uint32_t)(int32_t)values[1];
    r.stack[2] = (uint32_t)(int32_t)values[2];
    r.stack[3] = (uint32_t)(int32_t)values[3];
    r.stack_words = 4;
    gdl_guest_call(FN_DBG_TEXT_LINE, &r);
}

/* 0x8007EEF4
 * Next transmitter, searching upward from `index` (0 when out of range) and wrapping, whose flag (+2) is set and
 * whose id (+0) is the locator debug id; its index, or 0 when none matches. */
int32_t game_debug_8007eef4(int32_t index)
{
    int32_t n = DBG_I32(G_GD_TRANSMITTER_COUNT);
    int32_t left, dbg;

    if (!(index < n))
        index = 0;
    if (n <= 0)
        return 0;
    dbg = DBG_I32(G_GD_LOCATOR_DEBUG);
    for (left = n; left > 0; left--) {
        if (GVAR(int16_t, TRANSMITTER(index) + 2) != 0 && GVAR(int16_t, TRANSMITTER(index)) == dbg)
            return index;
        index++;
        if (!(index < n))
            index = 0;
    }
    return 0;
}

/* 0x8007EF64: the next matching transmitter after `index`. */
int32_t game_debug_8007ef64(int32_t index)
{
    return game_debug_8007eef4(index + 1);
}

/* 0x8007EF80
 * The previous matching transmitter before `index`, searching downward and wrapping to the last; 0 when none. */
int32_t game_debug_8007ef80(int32_t index)
{
    int32_t n = DBG_I32(G_GD_TRANSMITTER_COUNT);
    int32_t left, dbg;

    index--;
    if (index < 0)
        index = n - 1;
    if (n <= 0)
        return 0;
    dbg = DBG_I32(G_GD_LOCATOR_DEBUG);
    for (left = n; left > 0; left--) {
        if (GVAR(int16_t, TRANSMITTER(index) + 2) != 0 && GVAR(int16_t, TRANSMITTER(index)) == dbg)
            return index;
        index--;
        if (index < 0)
            index = n - 1;
    }
    return 0;
}

/* 0x8007EFF8
 * Number of transmitters with the flag set and the locator debug id. */
int32_t game_debug_8007eff8(void)
{
    int32_t n = DBG_I32(G_GD_TRANSMITTER_COUNT), i, count = 0, dbg;

    if (n <= 0)
        return 0;
    dbg = DBG_I32(G_GD_LOCATOR_DEBUG);
    for (i = 0; i < n; i++) {
        if (GVAR(int16_t, TRANSMITTER(i) + 2) != 0 && GVAR(int16_t, TRANSMITTER(i)) == dbg)
            count++;
    }
    return count;
}

/* 0x8007F2B8
 * Blank the debug text column: select the display 0x800, print a line of spaces at column 28 on lines 1 to 40, then
 * deselect (-1). */
void game_debug_8007f2b8(void)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    int32_t line;

    gdl_call_i4(FN_DBG_SERVICES_3F58, 0x800, 0, 0, 0);
    for (line = 1; line < 41; line++)
        gdl_call_i4(FN_DBG_TEXT_LINE, 28, (uint32_t)line, 0x8012F584u, 0);
    gdl_call_i4(FN_DBG_SERVICES_3F58, 0xFFFFFFFFu, 0, 0, 0);
}

/* Power of ten used to split a score-like value for display: the divisor that leaves the top digit of the value when
 * the value has at most 7 digits (1000000 above 9,999,999 down to 1 for values up to 99).  The four versions below
 * differ in the field they read and in where the ladder stops. */

/* 0x8007F314: player word +0x7A4; ladder 10^6 .. 10^0. */
int32_t game_debug_8007f314(int32_t player)
{
    int32_t x = DBG_I32(PLAYER(player) + 0x7A4);

    if (9999999 < x) return 1000000;
    if (999999 < x) return 100000;
    if (99999 < x) return 10000;
    if (!(x < 10000)) return 1000;
    if (!(x < 1000)) return 100;
    return 99 < x ? 10 : 1;
}

/* 0x8007F3C0: player word +0x7B0; ladder 1000 .. 1. */
int32_t game_debug_8007f3c0(int32_t player)
{
    int32_t x = DBG_I32(PLAYER(player) + 0x7B0);

    if (!(x < 10000)) return 1000;
    if (!(x < 1000)) return 100;
    return 99 < x ? 10 : 1;
}

/* 0x8007F424: player word +0x764; ladder 10^6 .. 10. */
int32_t game_debug_8007f424(int32_t player)
{
    int32_t x = DBG_I32(PLAYER(player) + 0x764);

    if (9999999 < x) return 1000000;
    if (999999 < x) return 100000;
    if (99999 < x) return 10000;
    if (!(x < 10000)) return 1000;
    return 999 < x ? 100 : 10;
}

/* the FP exception causes that FCR31 enables (a reported enabled cause traps) */
static uint32_t gd_fp_enabled(void)
{
    const uint32_t e = gdl_guest_fcr31_read32();
    return (((e >> 11) & 1u) ? GDL_FP_INVALID : 0u) | (((e >> 10) & 1u) ? GDL_FP_DIVZERO : 0u) |
           (((e >> 9) & 1u) ? GDL_FP_OVERFLOW : 0u) | (((e >> 8) & 1u) ? GDL_FP_UNDERFLOW : 0u) |
           (((e >> 7) & 1u) ? GDL_FP_INEXACT : 0u);
}

/* 0x8007F4C0: player float +0x758 truncated to an integer (TRUNC.W.S 0x8007F4F4 under the precise FP contract: NaN or
 * beyond int32 is Invalid and gives 0x7FFFFFFF when not trapped; before an enabled cause traps, V0 = the player record,
 * V1 = player * 5, A1 = G_GD_PLAYERS and A2 = 9999999 are published as the original holds them); ladder 10^6 .. 10^0. */
int32_t game_debug_8007f4c0(int32_t player)
{
    const float health = DBG_F32(PLAYER(player) + 0x758);
    const double t = trunc((double)health);
    const int invalid = health != health || t >= 2147483648.0 || t < -2147483648.0;
    const uint32_t causes = invalid ? GDL_FP_INVALID : (t != (double)health ? GDL_FP_INEXACT : 0u);
    int32_t x;

    if (causes & gd_fp_enabled()) {
        gdl_guest_gpr_out_set(2u, (uint64_t)(int64_t)(int32_t)PLAYER(player));
        gdl_guest_gpr_out_set(3u, (uint64_t)(int64_t)(int32_t)((uint32_t)player * 5u));
        gdl_guest_gpr_out_set(5u, (uint64_t)(int64_t)(int32_t)G_GD_PLAYERS);
        gdl_guest_gpr_out_set(6u, 0x0098967Fu);
    }
    gdl_guest_fp_instruction(causes, 0x8007F4F4u);
    x = invalid ? 0x7FFFFFFF : (int32_t)t;

    if (9999999 < x) return 1000000;
    if (999999 < x) return 100000;
    if (99999 < x) return 10000;
    if (!(x < 10000)) return 1000;
    if (!(x < 1000)) return 100;
    return 99 < x ? 10 : 1;
}

/* 0x8007F574
 * Show (clear != 0: hide) the milestone markers: clear or set bit 2 of the flags of every milestone's node. */
void game_debug_8007f574(int32_t clear)
{
    GDL_SAVED_OWN(0x000F0000u); /* raw SW/LW: s0 s1 s2 s3 (saved_width_own.py) */
    int32_t i = 0;
    gaddr m = G_GD_MILESTONES;

    if (DBG_I32(G_GD_MILESTONE_COUNT) <= 0)
        return;
    do {
        if (clear != 0)
            gdl_call_i4(FN_DBG_NODE_CLEAR_FLAGS, DBG_U32(m), 2, 0, 0);
        else
            gdl_call_i4(FN_DBG_NODE_SET_FLAGS, DBG_U32(m), 2, 0, 0);
        m += 0x50u;
        i++;
    } while (i < DBG_I32(G_GD_MILESTONE_COUNT));
}

/* 0x80080AC8
 * Attract screen cadence: -1 every `table[option]` attract loops (the loop count plus one divisible by the entry of
 * the logo option table), 0 otherwise or when the entry is 0. */
int32_t game_debug_80080ac8(void)
{
    uint32_t opt = (uint32_t)GVAR(uint16_t, G_GD_MAIN_OPTIONS + 2) & 3u;
    int32_t period = DBG_I32(G_GD_ATR_LOGO + 4 + opt * 4u);
    int32_t loops;

    if (period == 0)
        return 0;
    loops = DBG_I32(G_GD_ATR_LOOPS) + 1;
    return (loops % period) != 0 ? 0 : -1;
}

/* 0x80080B34
 * Clear the camera track and free the attract logo blit. */
void game_debug_80080b34(void)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    gdl_call_i4(FN_DBG_CAMERA_TRACK_CLEAR, 0, 0, 0, 0);
    if (DBG_U32(G_GD_ATR_LOGO) != 0) {
        gdl_call_i4(FN_DBG_FREE_BLIT, DBG_U32(G_GD_ATR_LOGO), 0, 0, 0);
        DBG_U32(G_GD_ATR_LOGO) = 0;
    }
}

/* ---- precise FP of the locator list (0x8007F04C): each FP instruction is reported at its raw PC with its causes;
 * before an enabled cause traps, the registers of the original at that instruction are published (the trap bank):
 * S0 = transmitter index, S1 = record + 12, S2 = text line, S3 = record, S4 = matches, S5 = first match shown,
 * S6 = flag; the low words of f20 (first angle; the caller's value until the first record is shown), f22 (0), f24
 * (359.95) and f26 (1/pi); the single-precision writes keep the high words of those lanes (odd registers are not
 * lanes with FR=0). ---- */
typedef struct {
    int32_t i, line, matches, first, flag;
    uint32_t f20;
} GdLocBank;
static void gd_loc_publish(const GdLocBank *k)
{
    const uint32_t rec = TRANSMITTER(k->i);

    gdl_guest_gpr_out_set(16u, (uint64_t)(int64_t)k->i);
    gdl_guest_gpr_out_set(17u, (uint64_t)(int64_t)(int32_t)(rec + 12u));
    gdl_guest_gpr_out_set(18u, (uint64_t)(int64_t)k->line);
    gdl_guest_gpr_out_set(19u, (uint64_t)(int64_t)(int32_t)rec);
    gdl_guest_gpr_out_set(20u, (uint64_t)(int64_t)k->matches);
    gdl_guest_gpr_out_set(21u, (uint64_t)(int64_t)k->first);
    gdl_guest_gpr_out_set(22u, (uint64_t)(int64_t)k->flag);
    gdl_guest_fpr_out_set(20u, (gdl_guest_fpr_read64(20u) & UINT64_C(0xFFFFFFFF00000000)) | k->f20);
    gdl_guest_fpr_out_set(22u, gdl_guest_fpr_read64(22u) & UINT64_C(0xFFFFFFFF00000000));
    gdl_guest_fpr_out_set(24u, (gdl_guest_fpr_read64(24u) & UINT64_C(0xFFFFFFFF00000000)) | 0x43B3F99Au);
    gdl_guest_fpr_out_set(26u, (gdl_guest_fpr_read64(26u) & UINT64_C(0xFFFFFFFF00000000)) | 0x3EA2F983u);
}
static void gd_loc_report(const GdLocBank *k, uint32_t causes, uint32_t pc)
{
    if (causes & gd_fp_enabled())
        gd_loc_publish(k);
    gdl_guest_fp_instruction(causes, pc);
}
/* ADD.S / SUB.S / MUL.S: the host causes, and Invalid for a NaN operand */
static float gd_loc_op(float (*op)(float, float), float a, float b, const GdLocBank *k, uint32_t pc)
{
    uint32_t causes = (gfp_isnan(a) || gfp_isnan(b)) ? GDL_FP_INVALID : 0u;
    const float r = gfp_host(op, a, b, &causes);

    gd_loc_report(k, causes, pc);
    return r;
}
/* C.LT.S into fcc0 (a NaN operand is Invalid; the trap leaves fcc0 unwritten) */
static int gd_loc_lt(float a, float b, const GdLocBank *k, uint32_t pc)
{
    const int nan = gfp_isnan(a) || gfp_isnan(b);
    const int lt = !nan && a < b;

    gd_loc_report(k, nan ? GDL_FP_INVALID : 0u, pc);
    gdl_guest_fcc_write(0u, (uint32_t)lt);
    return lt;
}
/* TRUNC.W.S: NaN or outside int32 is Invalid (0x7FFFFFFF when not trapped), a dropped fraction Inexact */
static int32_t gd_loc_trunc(float a, const GdLocBank *k, uint32_t pc)
{
    const double t = trunc((double)a);

    if (a != a || t >= 2147483648.0 || t < -2147483648.0) {
        gd_loc_report(k, GDL_FP_INVALID, pc);
        return 0x7FFFFFFF;
    }
    gd_loc_report(k, t != (double)a ? GDL_FP_INEXACT : 0u, pc);
    return (int32_t)t;
}

/* 0x8007F04C
 * The transmitter locator list: for the transmitters with the flag set and the locator debug id (skipping 38 per page of
 * G_OQ_NEXT+0x3C, the page number) print one debug line "%02X:Y=%3d P=%2d (%6.1f,%5.1f,%6.1f)" at column 28 from line 3
 * to line 38 with the index, the two angles of the transmitter in degrees (0..359.95, rounded) and its three
 * coordinates; the display selection 0x9000 marks the two current transmitters, 0x800 (0x8800 without `flag`) the others.
 * The rest of the column is then blanked down to line 40.  The FP instructions follow the precise FP contract (see
 * GdLocBank above). */
void game_debug_8007f04c(int32_t flag)
{
    GDL_SAVED_OWN(0x007F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 (saved_width_own.py) */
    uint32_t page = DBG_U32(0x80201380u);
    int32_t first = (int32_t)(page * 38u + 1u);
    int32_t matches = 0, line = 3, i = 0, n = DBG_I32(G_GD_TRANSMITTER_COUNT);
    GdLocBank k = { 0, 3, 0, first, flag, (uint32_t)gdl_guest_fpr_read64(20u) };

    if (n > 0) {
        do {
            gaddr rec = TRANSMITTER(i);
            int go_on = 1;

            if (GVAR(int16_t, rec + 2) != 0) {
                if (GVAR(int16_t, rec) == DBG_I32(G_GD_LOCATOR_DEBUG)) {
                    matches++;
                    k.i = i; k.matches = matches; k.line = line;
                    if (matches < first) {
                        i++;
                        go_on = 0;
                    } else {
                        float wrapped, deg_a, deg_b;
                        uint32_t select;
                        gdl_guest_regs r = { { 0 } };

                        /* the SUB.S is in the delay slot of the call */
                        wrapped = gdl_call_f1(0x800C7744u, gd_loc_op(gfp_h_sub, gdl_bits_float(0x40C90FDBu), DBG_F32(rec + 20),
                                                                     &k, 0x8007F14Cu));
                        deg_a = gd_loc_op(gfp_h_mul, wrapped, gdl_bits_float(0x43340000u), &k, 0x8007F150u);
                        deg_a = gd_loc_op(gfp_h_mul, deg_a, gdl_bits_float(0x3EA2F983u), &k, 0x8007F154u);
                        k.f20 = gdl_fbits(deg_a);
                        if (gd_loc_lt(deg_a, 0.0f, &k, 0x8007F158u)) {
                            deg_a = gd_loc_op(gfp_h_add, deg_a, gdl_bits_float(0x43B40000u), &k, 0x8007F160u);
                            k.f20 = gdl_fbits(deg_a);
                        }
                        deg_b = gd_loc_op(gfp_h_mul, DBG_F32(rec + 16), gdl_bits_float(0x43340000u), &k, 0x8007F168u);
                        deg_b = gd_loc_op(gfp_h_mul, deg_b, gdl_bits_float(0x3EA2F983u), &k, 0x8007F16Cu);
                        if (!gd_loc_lt(deg_a, gdl_bits_float(0x43B3F99Au), &k, 0x8007F170u)) {
                            deg_a = 0.0f;
                            k.f20 = 0u;
                        }
                        if (gd_loc_lt(deg_b, 0.0f, &k, 0x8007F178u)) {
                            deg_b = gd_loc_op(gfp_h_add, deg_b, gdl_bits_float(0x43B40000u), &k, 0x8007F180u);
                        }
                        if (!gd_loc_lt(deg_b, gdl_bits_float(0x43B3F99Au), &k, 0x8007F18Cu))
                            deg_b = 0.0f;
                        if (i == DBG_I32(0x8021CEDCu) || i == DBG_I32(0x8021CEACu))
                            select = 0x9000;
                        else
                            select = flag != 0 ? 0x800u : 0x8800u;
                        gdl_call_i4(FN_DBG_SERVICES_3F58, select, 0, 0, 0);
                        r.a[0] = 28;
                        r.a[1] = (uint32_t)line;
                        r.a[2] = 0x8012F55Cu;
                        r.a[3] = (uint32_t)i;
                        /* rounded to the nearest degree (f0, f1); S2 counts the line before the conversions */
                        deg_a = gd_loc_op(gfp_h_add, deg_a, gdl_bits_float(0x3F000000u), &k, 0x8007F1C0u);
                        deg_b = gd_loc_op(gfp_h_add, deg_b, gdl_bits_float(0x3F000000u), &k, 0x8007F1C8u);
                        k.line = line + 1;
                        r.stack[0] = (uint32_t)gd_loc_trunc(deg_a, &k, 0x8007F1D4u);
                        r.stack[1] = (uint32_t)gd_loc_trunc(deg_b, &k, 0x8007F1DCu);
                        r.stack[2] = DBG_U32(rec + 4);
                        r.stack[3] = DBG_U32(rec + 8);
                        r.stack[4] = DBG_U32(rec + 12);
                        r.stack_words = 5;
                        line++;
                        gdl_guest_call(FN_DBG_TEXT_LINE, &r);
                    }
                }
            }
            if (go_on) {
                int more = line < 39;

                i++;
                if (!more)
                    break;
            }
        } while (i < DBG_I32(G_GD_TRANSMITTER_COUNT));
    }
    gdl_call_i4(FN_DBG_SERVICES_3F58, 0x800, 0, 0, 0);
    for (i = line; i < 41; i++)
        gdl_call_i4(FN_DBG_TEXT_LINE, 28, (uint32_t)i, 0x8012F584u, 0);
    gdl_call_i4(FN_DBG_SERVICES_3F58, 0xFFFFFFFFu, 0, 0, 0);
}

/* 0x8007AFC0
 * Clear the tables of the debug displays (passport list, locator list and the slot table): the halfwords of seven
 * ranges at 0x802013AC .. 0x80201700 are set to 0 (the original does it with one loop per table; the footprint, 414 halfwords,
 * is the union of the ranges below). */
void game_debug_8007afc0(void)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    static const struct { uint32_t address, bytes; } ranges[] = {
        { 0x802013ACu, 2u }, { 0x802013B0u, 18u }, { 0x802013C8u, 196u }, { 0x80201490u, 82u },
        { 0x802014E8u, 14u }, { 0x802014F8u, 324u }, { 0x80201640u, 192u },
    };
    unsigned i;

    for (i = 0; i < sizeof ranges / sizeof ranges[0]; i++)
        memset(GPTR(void, ranges[i].address), 0, ranges[i].bytes);
}
