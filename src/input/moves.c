/* Module "moves" (0x80019078 .. 0x80019B5C): per-frame switch reading, the
 * stick angle/magnitude tables and the special-move combo recogniser.  See
 * moves.h. */
#include "gdl_fp.h"
#include "moves.h"
#include "libm/gdl_libm.h"

#define SCRIPT(k) GPTR(ComboScript, G_COMBO_SCRIPTS + (uint32_t)(k) * 0xC8u)
#define PROGRESS(p, k) GPTR(ComboProgress, G_COMBO_PROGRESS + (uint32_t)(p) * 0x68u + (uint32_t)(k) * 8u)
#define MOVES(p) GPTR(PlayerMoves, G_PLAYER_MOVES + (uint32_t)(p) * 0x1Cu)
#define U32(a) GVAR(uint32_t, a)
#define I32(a) GVAR(int32_t, a)

static uint32_t switch_read(int32_t port, uint32_t clear_mask)
{
    return gdl_call_i4(FN_SWITCH_READ, (uint32_t)port, clear_mask, 0, 0);
}

/* switch port of player `player` (0..3) in the current port map row */
static int32_t player_port(int32_t player)
{
    return I32(G_PORT_MAP + (uint32_t)player * 4u + (uint32_t)I32(G_PORT_MAP_ROW) * 16u);
}

/* 0x80019078  Advance the thirteen special-move scripts of `player` by one
 * frame of switch word `switches`; returns the result of the first script
 * that completes (and then restarts all of the player's scripts), or 0.
 * Nothing is recognised while G_COMBO_BLOCK is set.
 *
 * A stage matches when the switch word equals its pattern (bit 15 removed),
 * or, with pattern bit 15, when any pattern bit is held, or, with bit 14,
 * when none is held.  A matching stage counts frames and restarts the script
 * once it is held longer than its limit; a stage that does not match waits
 * `timeout` frames, then the script advances to the next stage and tries
 * that one in the same frame.  A stage number of 16 or more reports an error
 * through FatalError (which does not return in the game) and is then used
 * anyway. */
int32_t InputComboStep(int32_t player, uint32_t switches)
{
    GDL_SAVED_OWN(0x40FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 fp (saved_width_own.py) */
    int32_t result = 0;
    uint32_t k;

    /* the original keeps `switches` in the home slot of its argument (caller's frame, sp+4) */
    if (I32(G_COMBO_BLOCK) != 0)
        return 0;
    for (k = 0; k < COMBO_SCRIPT_COUNT; k++) {
        ComboScript *script = SCRIPT(k);
        ComboProgress *pr = PROGRESS(player, k);
        uint32_t sw = switches;

        if (script->buttons_only != 0)
            sw &= 0xAA;
        for (;;) {
            int32_t stage = pr->stage;
            ComboStage *st = GPTR(ComboStage, G_COMBO_SCRIPTS + k * 0xC8u + 8u + (uint32_t)stage * 0xCu);
            uint32_t raw = st->pattern;
            uint32_t any = (raw >> 15) & 1, none = (raw >> 14) & 1;
            uint32_t pattern = raw & 0xFFFF7FFFu;

            if (stage >= COMBO_STAGE_LIMIT)
                gdl_call_i4(FN_FATAL_ERROR_MV, STR_COMBO_STAGE_ERROR, k, (uint32_t)stage, COMBO_STAGE_LIMIT);
            if (pattern == 0xFFF) {
                result = script->result;
                break;
            }
            if (sw == pattern || (any && (sw & pattern) != 0) || (none && (sw & pattern) == 0)) {
                int32_t limit = st->max_hold, count;

                if (limit == -1) {
                    result = script->result;
                    break;
                }
                count = pr->count + 1;
                pr->count = count;
                if ((limit != 0 ? limit : 6) < count) {
                    pr->stage = 0;
                    pr->count = 0;
                }
                break;
            }
            if (pr->count < st->timeout) {
                pr->stage = 0;
                pr->count = 0;
                break;
            }
            pr->count = 0;
            pr->stage = pr->stage + 1;
        }
        if (result != 0) {
            gdl_call_i4(FN_COMBO_RESET, (uint32_t)player, 0, 0, 0);
            return result;
        }
    }
    return 0;
}

/* 0x800192C0  Unless combination 3 (G_GAME_FLAGS bit 3) is held, set
 * G_LATCH_100[p] to 0x100 for each player whose switch port has the latched
 * bit 0x100 (and clear that latch), else to 0. */
void InputLatchSwitch100(void)
{
    GDL_SAVED_OWN(0x001F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 (saved_width_own.py) */
    int32_t i;

    if ((U32(G_GAME_FLAGS) & 8) != 0)
        return;
    for (i = 0; i < 4; i++) {
        int32_t port = player_port(i);

        U32(G_LATCH_100 + (uint32_t)i * 4u) = 0;
        if (port >= 0 && (switch_read(port, 0x100) & 0x100) != 0)
            U32(G_LATCH_100 + (uint32_t)i * 4u) = 0x100;
    }
}

/* 0x8001936C  Read the switches of the frame: edge detection of the two
 * system ports 4 and 5; the held switches of every player port (and of ports
 * 4 and 5 in slots 4 and 5) with a second, latching read; the auto-repeat of
 * the twelve low switch bits of players 0..3 (first repeat after 30 fields,
 * then 20, 10, 6, 3, 3, ...); the ORs over the players; and the eight switch
 * combinations of G_GAME_FLAGS, from which the derived input flags follow. */
void InputRead(void)
{
    GDL_SAVED_OWN(0x40FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 fp (saved_width_own.py) */
    int32_t i;
    uint32_t t, flags, flags_raw, old_flags;
    int32_t f_cce0, f_cce8;

    for (i = 0; i < 2; i++) {
        uint32_t now;

        U32(G_SYS_SWITCHES_PREV + (uint32_t)i * 4u) = U32(G_SYS_SWITCHES + (uint32_t)i * 4u);
        now = switch_read(i + 4, 0);
        U32(G_SYS_SWITCHES + (uint32_t)i * 4u) = now;
        U32(G_SYS_SWITCHES_PRESSED + (uint32_t)i * 4u) = (U32(G_SYS_SWITCHES_PREV + (uint32_t)i * 4u) ^ now) & now;
    }
    U32(G_ANY_REPEAT) = 0;
    U32(G_ANY_SWITCHES) = 0;
    U32(G_ANY_SWITCHES_RAW) = 0;
    for (i = 0; i < 6; i++) {
        gaddr held = G_PLAYER_SWITCHES + (uint32_t)i * 4u;
        gaddr raw = G_PLAYER_SWITCHES_RAW + (uint32_t)i * 4u;
        gaddr rep = G_PLAYER_REPEAT + (uint32_t)i * 4u;
        int32_t port = i < 4 ? player_port(i) : i;
        int32_t fields, b;

        if (port < 0)
            continue;
        t = switch_read(port, 0);
        U32(held) = t;
        if ((U32(G_GAME_FLAGS) & 8) != 0)
            U32(raw) = switch_read(port, 0xFFFFFFFFu);
        else
            U32(raw) = switch_read(port, 0xFFFFFEFFu);
        if (i >= 4)
            continue;
        fields = I32(G_FIELDS_THIS_FRAME);
        U32(rep) = U32(raw);
        for (b = 0; b < 12; b++) {
            uint32_t bit = 1u << b;
            gaddr timer = G_REPEAT_TIMER + (uint32_t)i * 0x30u + (uint32_t)b * 4u;
            gaddr step = G_REPEAT_STEP + (uint32_t)i * 0x30u + (uint32_t)b * 4u;

            if ((U32(held) & bit) != 0) {
                int32_t time = I32(timer) + fields, delay, s;

                I32(timer) = time;
                delay = I32(G_REPEAT_DELAYS + (uint32_t)I32(step) * 4u);
                if (time < delay)
                    continue;
                I32(timer) = time - delay;
                s = I32(step);
                I32(step) = s + 1;
                if (I32(G_REPEAT_DELAYS + (uint32_t)(s + 1) * 4u) <= 0)
                    I32(step) = s; /* the last delay repeats */
                U32(rep) = U32(rep) | bit;
            } else {
                I32(step) = 0;
                I32(timer) = 0;
            }
        }
        {
            uint32_t any_raw = U32(G_ANY_SWITCHES_RAW), r = U32(raw), p = U32(rep);

            U32(G_ANY_SWITCHES_RAW) = any_raw | r;
            U32(G_ANY_SWITCHES) = U32(G_ANY_SWITCHES) | U32(held);
            U32(G_ANY_REPEAT) = U32(G_ANY_REPEAT) | p;
        }
    }

    flags = 0;
    flags_raw = 0;
    old_flags = U32(G_GAME_FLAGS);
    for (t = 0; t < 8; t++) {
        const SwitchCombo *c = GPTR(SwitchCombo, G_SWITCH_COMBOS + t * 0x10u);
        uint32_t mask;
        int32_t pl;

        if (c->require != 0 && ((old_flags & c->require) == 0 || (old_flags & c->exclude) != 0))
            continue;
        pl = c->player;
        mask = c->mask;
        if ((U32(G_PLAYER_SWITCHES + (uint32_t)pl * 4u) & mask) == mask)
            flags |= 1u << t;
        if ((U32(G_PLAYER_SWITCHES_RAW + (uint32_t)pl * 4u) & mask) == mask)
            flags_raw |= 1u << t;
    }
    if (I32(G_INPUT_MASK_BIT3) != 0) {
        flags &= ~8u;
        flags_raw &= ~8u;
    }
    U32(G_GAME_FLAGS) = flags;
    U32(G_GAME_FLAGS_RAW) = flags_raw;
    I32(G_INPUT_READ_DONE) = 1;
    f_cce0 = 0;
    if (I32(G_INPUT_FLAG_ENABLE) != 0)
        f_cce0 = (flags & 2) != 0;
    I32(G_INPUT_FLAG_CCE0) = f_cce0;
    f_cce8 = 0;
    if (f_cce0 == 0)
        f_cce8 = (flags & 3) != 0;
    I32(G_INPUT_FLAG_CCE8) = f_cce8;
    U32(G_INPUT_FLAG_D1FC) = flags & 2;
    if ((flags & 7) != 0) {
        I32(G_INPUT_COMBO_SEEN) = 1;
    } else if (I32(G_INPUT_COMBO_SEEN) != 0) {
        gdl_call_i4(FN_GAME_SERVICES_3F34, 0, 0, 0, 0);
        I32(G_INPUT_COMBO_SEEN) = 0;
    }
}

/* 0x80019770  Fill the 7 x 7 stick tables: for x = 3 .. -3 (column) and
 * y = -3 .. 3 (row), G_STICK_ANGLE[y][x] = atan2f(x, y) (+-pi/2 for y == 0,
 * 0 for x == 0 and y > 0, pi for x == 0 and y < 0, 1.0 for the centre, see
 * below) and G_STICK_MAG[y][x] = G_STICK_MAG_STEPS[(int)sqrtf(x*x + y*y)].
 *
 * The original computes "y == 0" once per row as an integer 0/1 (movf), stores
 * it at sp+0x10, reloads the word as a float (lwc1) and tests 0 < that float
 * (c.lt.s on fcc1).  The integer 1 is the smallest denormal.  The port's
 * recompiled code compares with the host's default MXCSR (no
 * denormals-are-zero; runtime/runtime.cpp gdl_fp_compare_s), so 0 < 1e-45 is
 * true there and the y == 0 row takes the +-pi/2 branch.  The flag is written
 * here as the integer test it amounts to, so the C gives the port's result
 * whatever denormal mode it runs under (the harness and the decomp link run C
 * with DAZ, which reads the denormal as 0: until 2026-11-12 this function
 * assumed that and wrote pi to the centre, found by the M0 lockstep at frame
 * 2,092).
 *
 * The centre (x == 0 in that row) is stored by swxc1 $f22, s0(s2)
 * (0x4E50B008 at 0x80019810): $f22 is 0.0 (MIPS IV: fs in bits 15:11).
 * Until 2026-11-26 the port, like MAME 0.289's mips3 interpreter, decoded
 * bits 10:6 and stored $f0 (the column step 1.0) there. */
void InputBuildStickTables(void)
{
    GDL_SAVED_OWN(0x007F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 (80019770) */
    float y = gdl_bits_float(0xC0400000u); /* -3.0 */
    const float zero = 0.0f, one = 1.0f;
    int32_t row, col;

    for (row = 0; row < 7; row++) {
        float x = 3.0f;
        /* the original's int flag (y == 0), read back as a float and compared 0 < flag: true exactly when the
         * flag is 1 (a denormal, compared at its value as the port does) */
        int y_is_zero = (y == zero);

        for (col = 0; col < 7; col++) {
            gaddr a = G_STICK_ANGLE + (uint32_t)row * 0x1Cu + (uint32_t)col * 4u;
            float sum, dist;

            if (y_is_zero) {
                if (x == zero)
                    GVAR(float, a) = zero; /* swxc1 $f22 (0.0); see above */
                else if (zero < x)
                    GVAR(uint32_t, a) = 0x3FC90FDBu; /* pi/2 */
                else
                    GVAR(uint32_t, a) = 0xBFC90FDBu; /* -pi/2 */
            } else if (x == zero) {
                if (zero < y)
                    GVAR(float, a) = zero;
                else
                    GVAR(uint32_t, a) = 0x40490FDBu; /* pi */
            } else {
                GVAR(float, a) = gdl_atan2f(x, y);
            }
            sum = x * x;
            sum = y * y + sum;
            dist = __builtin_sqrtf(sum);
            if (!(dist == dist))
                dist = gdl_sqrtf(sum);
            GVAR(uint32_t, G_STICK_MAG + (uint32_t)row * 0x1Cu + (uint32_t)col * 4u) =
                GVAR(uint32_t, G_STICK_MAG_STEPS + (uint32_t)((int32_t)dist * 4));
            x = x - one;
        }
        y = y + one;
    }
}

/* 0x80019928  Per player: copy the held switches, look up the stick angle
 * and magnitude of the joystick nibbles (bits 0..3 give the row, bits 4..7
 * the column through G_STICK_AXIS), and run the combo recogniser unless a
 * combo was recognised in the last 10 frames.  While combination 0 (player 0)
 * or combination 2 (players 1..3) is held the player's switches and stick are
 * cleared instead. */
void InputDecodeMoves(void)
{
    GDL_SAVED_OWN(0x00FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 (saved_width_own.py) */
    int32_t i;

    for (i = 0; i < 4; i++) {
        PlayerMoves *mv = MOVES(i);
        gaddr held = G_PLAYER_SWITCHES + (uint32_t)i * 4u;
        uint32_t sw, row, col;
        int32_t wait;

        mv->held = U32(held);
        mv->held_raw = U32(G_PLAYER_SWITCHES_RAW + (uint32_t)i * 4u);
        sw = U32(held);
        row = U32(G_STICK_AXIS + (sw & 0xF) * 4u);
        col = U32(G_STICK_AXIS + ((sw & 0xF0) >> 2));
        if ((U32(G_GAME_FLAGS) & (i == 0 ? 1u : 4u)) != 0) {
            GVAR(uint32_t, gdl_guest(&mv->stick_angle)) = 0;
            GVAR(uint32_t, gdl_guest(&mv->stick_mag)) = 0;
            mv->held = 0;
            mv->held_raw = 0;
        } else {
            uint32_t idx = (row * 8u - row + col) * 4u;

            GVAR(uint32_t, gdl_guest(&mv->stick_angle)) = U32(G_STICK_ANGLE + idx);
            GVAR(uint32_t, gdl_guest(&mv->stick_mag)) = U32(G_STICK_MAG + idx);
        }
        wait = mv->combo_wait;
        if (wait > 0) {
            mv->combo = 0;
            mv->combo_wait = wait - 1;
        } else {
            mv->combo = InputComboStep(i, U32(held));
        }
        if (mv->combo != 0) {
            int32_t c = mv->combo;

            mv->combo_wait = 10;
            mv->last_combo = c;
        }
    }
}

/* 0x80019AA0  Reset the input state of all four players (combo progress,
 * move records, auto-repeat) and rebuild the stick tables. */
void InputMovesReset(void)
{
    GDL_SAVED_OWN(0x001F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 (saved_width_own.py) */
    int32_t i, b;

    for (i = 0; i < 4; i++) {
        PlayerMoves *mv = MOVES(i);

        gdl_call_i4(FN_COMBO_RESET, (uint32_t)i, 0, 0, 0);
        mv->held = 0;
        mv->held_raw = 0;
        mv->combo = 0;
        mv->last_combo = 0;
        mv->combo_wait = 0;
        for (b = 0; b < 12; b++) {
            I32(G_REPEAT_TIMER + (uint32_t)i * 0x30u + (uint32_t)b * 4u) = 0;
            I32(G_REPEAT_STEP + (uint32_t)i * 0x30u + (uint32_t)b * 4u) = 0;
        }
    }
    InputBuildStickTables();
}
