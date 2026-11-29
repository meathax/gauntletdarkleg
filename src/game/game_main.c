/* Module "main" (0x80012228 .. 0x80016D04): options, level timer and
 * thermometer HUD, vertical-blank handler, frame rate, player counting, the
 * volume buttons, the game state machine (GameStateUpdate), the level start,
 * the main loop and the start-up (GameInit). */
#include <stdint.h>
#include "gdl_guest.h"
#include "gdl_fp.h"
#include "gdl_guest_fp_ops.h" /* precise FP events at raw PCs */
#include "ui/character_select.h" /* character_select module called as C (harness owner round 5) */
#include "game/world.h" /* world module called as C (harness owner round 5) */
#include "game/camera.h" /* camera module called as C (harness owner round 5) */
#include "game_main.h"
#include "anim_fp_events.h" /* NaN-operand rule of the guest FPU for the hour-glass timer */
#include "engine/mb_tree.h"
#include "engine/mb_assets.h"
#include "math/gdl_math.h"
#include "libm/gdl_libm.h"
#include "game/pickups_hud.h"
#include "ui/text.h"
#include "engine/gdl_engine.h"
#include "engine/mb_core.h"
#include "game/gdl_game.h"
#include "game/anim.h"
#include "game/player.h"
#include "game/level_logic.h"
#include "game/effects.h"
#include "game/collision.h"
#include "game/frame_misc.h"
#include "input/moves.h"
#include "game/boss_camera.h" /* BossCamUpdate, BossCamReset */
#include "game/rt_movie.h" /* BossStateReset, RTMovieLoad */
#include "ui/runestones.h"

#define I32(a) GVAR(int32_t, a)
#define U32(a) GVAR(uint32_t, a)
#define F32(a) GVAR(float, a)
#define I16(a) GVAR(int16_t, a)
#define U16(a) GVAR(uint16_t, a)
#define U8(a) GVAR(uint8_t, a)
#define I8(a) GVAR(int8_t, a)
#define PLAYER(i) (G_PLAYERS + (uint32_t)(i) * PLAYER_STRIDE)

static float from_bits(uint32_t u) { return gdl_bits_float(u); }
static uint32_t call0(gaddr fn) { return gdl_call_i4(fn, 0, 0, 0, 0); }
static uint32_t call1(gaddr fn, uint32_t a0) { return gdl_call_i4(fn, a0, 0, 0, 0); }
static uint32_t call2(gaddr fn, uint32_t a0, uint32_t a1) { return gdl_call_i4(fn, a0, a1, 0, 0); }
/* sqrt.s, falling back to the library sqrtf when the instruction gives a NaN (a sum of squares never does) */
static float sqrt_sum(float sum)
{
    float d = __builtin_sqrtf(sum);
    if (d != d)
        d = gdl_sqrtf(sum);
    return d;
}

/* the player states that count as "in the game" for the item and level bits */
static int is_active_state(int32_t s) { return s == 1 || s == 4 || s == 5 || s == 7; }

/* ------------------------------------------------------------------ options */

/* 0x80012228  Default options (no NVRAM, or the operator reset them).  The
 * game mode is 1 when NVRAM is present, 0 without. */
void GameOptionsReset(void)
{
    int32_t no_nvram = (int32_t)call0(FN_NVRAM_ABSENT);

    I32(G_OPT_START_LEVEL) = 0;
    I32(G_PLAYER_FLAGS_D454) = 0;
    I32(G_OPT_D458) = 0;
    I32(G_SPAWN_LEVEL) = 3;
    I32(G_OPT_D460) = 0;
    I32(G_OPT_D464) = 0;
    I32(G_OPT_D468) = 0;
    I32(G_OPT_D46C) = 0;
    I32(G_SPAWN_D470) = 0;
    I32(G_MARKERS_SHOW) = 0;
    I32(G_OPT_D478) = 0;
    I32(G_OPT_D47C) = 0;
    I32(G_OPT_D484) = 0;
    I32(G_RANDOM_LEVELS) = 0;
    I32(G_OPT_D48C) = 0;
    I32(G_OPT_D490) = 0;
    I32(G_GAME_MODE) = no_nvram == 0;
    I32(G_OPT_D498) = 0;
    I32(G_SHOW_TRANSMITTERS) = 0;
    I32(G_PACE_FIXED) = 0;
    I32(G_OPT_D4A4) = 0;
    I32(G_OPT_D4A8) = 0;
    I32(G_FORCED_PLAYERS) = 0;
    I32(G_OPT_D028) = -1;
}

/* 0x800122BC  Options from NVRAM word 0x24 (bits) and 0x25 (start level);
 * defaults without NVRAM.  Out-of-range fields become 0 (for the 2- and
 * 3-bit fields 1 and 2 the test cannot fail). */
void GameOptionsLoad(void)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    uint32_t w = call1(FN_NVRAM_READ, NV_OPTIONS);
    int32_t no_nvram = (int32_t)call0(FN_NVRAM_ABSENT);
    int32_t mode;

    I32(G_INPUT_MASK_BIT3) = no_nvram;
    if (no_nvram != 0) {
        GameOptionsReset();
        return;
    }
    I32(G_OPT_START_LEVEL) = (int32_t)call1(FN_NVRAM_READ, NV_START_LEVEL);
    I32(G_SPAWN_LEVEL) = (int32_t)(w & 3);
    I32(G_OPT_D460) = (int32_t)(w & 0xC) >> 2;
    I32(G_OPT_D464) = (int32_t)((w >> 4) & 1);
    I32(G_OPT_D468) = (int32_t)((w >> 5) & 1);
    I32(G_OPT_D46C) = (int32_t)(w & 0x30) >> 4;
    I32(G_SPAWN_D470) = (int32_t)((w >> 6) & 1);
    I32(G_MARKERS_SHOW) = (int32_t)((w >> 7) & 1);
    I32(G_OPT_D478) = (int32_t)((w >> 8) & 1);
    I32(G_OPT_D47C) = (int32_t)(w & 0xE00) >> 9;
    if (!(I32(G_OPT_D47C) < 8))
        I32(G_OPT_D47C) = 0; /* a 3-bit field: never */
    I32(G_PLAYER_FLAGS_D454) = (int32_t)(w & 0x3000) >> 12;
    if (!(I32(G_PLAYER_FLAGS_D454) < 4))
        I32(G_PLAYER_FLAGS_D454) = 0; /* a 2-bit field: never */
    I32(G_OPT_D458) = (int32_t)((w >> 14) & 1);
    mode = (int32_t)((w >> 20) & 3);
    I32(G_GAME_MODE) = mode;
    I32(G_OPT_D484) = (int32_t)((w >> 15) & 3);
    if (mode == 3) {
        if (!(I32(G_OPT_D484) < 4))
            I32(G_OPT_D484) = 0;
    } else if (!(I32(G_OPT_D484) < 3)) {
        I32(G_OPT_D484) = 0;
    }
    I32(G_RANDOM_LEVELS) = (int32_t)((w >> 17) & 1);
    I32(G_OPT_D48C) = (int32_t)((w >> 18) & 1);
    I32(G_OPT_D490) = (int32_t)((w >> 19) & 1);
    I32(G_OPT_D498) = (int32_t)((w >> 22) & 1);
    I32(G_SHOW_TRANSMITTERS) = (int32_t)((w >> 23) & 1);
    I32(G_PACE_FIXED) = (int32_t)((w >> 24) & 7);
    if (!(I32(G_PACE_FIXED) < 5))
        I32(G_PACE_FIXED) = 0;
    I32(G_OPT_D4A4) = (int32_t)((w >> 27) & 1);
    I32(G_OPT_D4A8) = (int32_t)((w >> 28) & 1);
    I32(G_FORCED_PLAYERS) = (int32_t)(w >> 30);
    if (U32(G_GAME_STATE) & 0x8000)
        I32(G_OPT_D028) = -1;
}

/* 0x80012490  Options to NVRAM (not when switch bit 24 is set or there is no
 * NVRAM).  G_OPT_D46C is not saved. */
void GameOptionsSave(void)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    uint32_t w;

    if (U32(G_SYS_SWITCHES) & 0x01000000u)
        I32(G_INPUT_MASK_BIT3) = 0;
    else
        I32(G_INPUT_MASK_BIT3) = (int32_t)call0(FN_NVRAM_ABSENT);
    if (I32(G_INPUT_MASK_BIT3) != 0)
        return;
    w = I32(G_OPT_D458) != 0 ? 0x4000u : 0;
    w |= U32(G_SPAWN_LEVEL) & 3;
    w |= (U32(G_OPT_D460) << 2) & 0xC;
    if (I32(G_OPT_D464) != 0)
        w |= 0x10;
    if (I32(G_OPT_D468) != 0)
        w |= 0x20;
    if (I32(G_SPAWN_D470) != 0)
        w |= 0x40;
    if (I32(G_MARKERS_SHOW) != 0)
        w |= 0x80;
    if (I32(G_OPT_D478) != 0)
        w |= 0x100;
    w |= (U32(G_OPT_D47C) << 9) & 0xE00;
    w |= (U32(G_PLAYER_FLAGS_D454) << 12) & 0x3000;
    w |= (U32(G_OPT_D484) << 15) & 0x18000;
    if (I32(G_RANDOM_LEVELS) != 0)
        w |= 0x20000;
    if (I32(G_OPT_D48C) != 0)
        w |= 0x40000;
    if (I32(G_OPT_D490) != 0)
        w |= 0x80000;
    w |= (U32(G_GAME_MODE) << 20) & 0x300000;
    if (I32(G_OPT_D498) != 0)
        w |= 0x400000;
    if (I32(G_SHOW_TRANSMITTERS) != 0)
        w |= 0x800000;
    w |= (U32(G_PACE_FIXED) << 24) & 0x7000000;
    if (I32(G_OPT_D4A4) != 0)
        w |= 0x8000000;
    if (I32(G_OPT_D4A8) != 0)
        w |= 0x10000000;
    gdl_call_i4(FN_NVRAM_WRITE, NV_OPTIONS, w | (U32(G_FORCED_PLAYERS) << 30), 0, 0);
    gdl_call_i4(FN_NVRAM_WRITE, NV_START_LEVEL, U32(G_OPT_START_LEVEL), 0, 0);
}

/* ------------------------------------------------- per-frame level helpers */

/* 0x80012648  Route markers: after 20 s in a level (1200 fields) the
 * milestone nodes blink: hidden (flag 2) for one period, shown for the next
 * (with sound event 0x1D at the camera the first time they reappear after a
 * hidden period).  The period is 600 fields until the markers were shown
 * once, then 420.  With no player playing they are reset to hidden. */
void MilestoneHintUpdate(void)
{
    GDL_SAVED_OWN(0x000F0000u); /* raw SW/LW: s0 s1 s2 s3 (saved_width_own.py) */
    int32_t period, i;

    if (I32(G_MARKERS_SHOW) != 0)
        return;
    if (I32(G_LEVEL_FIELDS) < 0x4B0)
        return;
    period = I32(G_HINT_COUNT) == 0 ? 600 : 420;
    for (i = 0; i < 4; i++)
        if (I32(PLAYER(i) + GM_PLR_STATE) == 1)
            break;
    if (i == 4) {
        I32(G_HINT_TIMER) = period;
        I32(G_HINT_FORCE) = 1;
    }
    if (I32(G_PAUSED) != 0)
        return;
    if (I32(G_LEVEL_STATE) >= 0)
        return;
    if (I32(G_HINT_FORCE) != 0)
        I32(G_HINT_SHOWN) = 0;
    I32(G_HINT_TIMER) += I32(G_FIELDS_THIS_FRAME);
    if (I32(G_HINT_TIMER) < period)
        return;
    if (I32(G_HINT_SHOWN) != 0) {
        for (i = 0; i < I32(G_MILESTONE_COUNT); i++)
            MBNodeClearFlags(U32(G_MILESTONES + (uint32_t)i * MILESTONE_STRIDE), 2, 0);
        if (I32(G_MILESTONE_COUNT) > 0 && I32(G_HINT_SHOWN_PREV) == 0)
            gdl_call_i4(FN_EFFECT_EVENT, 0x1D, 0xFFFFFFFFu, G_CAMERA_EYES + (uint32_t)I32(G_CUR_CAMERA) * CAMERA_STRIDE, 0);
        I32(G_HINT_COUNT) += 1;
    } else {
        for (i = 0; i < I32(G_MILESTONE_COUNT); i++)
            MBNodeSetFlags(U32(G_MILESTONES + (uint32_t)i * MILESTONE_STRIDE), 2, 0);
    }
    {
        int32_t shown = I32(G_HINT_SHOWN);
        I32(G_HINT_SHOWN) = 1;
        I32(G_HINT_SHOWN_PREV) = shown;
        I32(G_HINT_TIMER) -= period;
    }
}

/* 0x80012854  Level-end countdown: while it runs the timers flag is -1;
 * when it reaches zero the game goes to character select 1. */
void LevelEndCountdown(void)
{
    int32_t left;

    if ((I32(G_PAUSED) | I32(G_HELP_PAUSE) | I32(G_CED0)) != 0)
        return;
    left = I32(G_END_COUNTDOWN);
    if (left <= 0)
        return;
    {
        int32_t fields = I32(G_FIELDS_THIS_FRAME);
        I32(G_TIMERS_RUN) = -1;
        left -= fields;
        I32(G_END_COUNTDOWN) = left;
    }
    if (left > 0)
        return;
    I32(G_END_DONE) = 1;
    I32(G_CHARACTER_SELECT) = 1;
}

/* 0x800128C0  When no playing player has a magic potion for G_MAGIC_PERIOD
 * fields, every player without one gets one (sound and effect 0x60 for the
 * first, a pick-up pop-up for players in state 1 or 6); the period becomes
 * 3600.  Not in levels 5 and 6. */
void MagicIdleBonus(void)
{
    GDL_SAVED_OWN(0x007F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 (saved_width_own.py) */
    int32_t i, given;

    if ((uint32_t)(I32(G_LEVEL_MODE) - 5) < 2)
        return;
    if (I32(G_LEVEL_STATE) >= 0)
        return;
    if ((I32(G_PAUSED) | I32(G_HELP_PAUSE)) != 0)
        return;
    for (i = 0; i < 4; i++)
        if (I32(PLAYER(i) + GM_PLR_STATE) == 1 && I32(PLAYER(i) + GM_PLR_MAGIC) > 0)
            break;
    if (i < 4) {
        I32(G_MAGIC_IDLE) = I32(G_MAGIC_PERIOD);
        return;
    }
    {
        int32_t left = I32(G_MAGIC_IDLE) - I32(G_FIELDS_THIS_FRAME);
        I32(G_MAGIC_IDLE) = left;
        if (left >= 0)
            return;
    }
    given = 0;
    I32(G_MAGIC_PERIOD) = 0xE10;
    I32(G_MAGIC_IDLE) = 0xE10;
    for (i = 0; i < 4; i++) {
        gaddr p = PLAYER(i);
        int32_t state;

        if (I32(p + GM_PLR_MAGIC) != 0)
            continue;
        I32(p + GM_PLR_MAGIC) = 1;
        if (!given) {
            given = 1;
            call1(FN_SOUND_MAGIC_GIVEN, (uint32_t)i);
            gdl_call_i4(FN_EFFECT_EVENT, 0x60, 0xFFFFFFFFu, G_CAMERA_EYES + (uint32_t)I32(G_CUR_CAMERA) * CAMERA_STRIDE, 0);
        }
        state = I32(p + GM_PLR_STATE);
        if (state == 1 || state == 6)
            PickupPopupAdd(i, 2, 0);
    }
}

/* 0x80012A5C  passport_8006453c for every player in the game (states 1, 4,
 * 5, 7); the results ORed. */
uint32_t PlayersPassportCheck(void)
{
    GDL_SAVED_OWN(0x007F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 (saved_width_own.py) */
    uint32_t bits = 0;

    for (gaddr p = G_PLAYERS; p < G_PLAYERS + 4 * PLAYER_STRIDE; p += PLAYER_STRIDE)
        if (is_active_state(I32(p + GM_PLR_STATE)))
            bits |= call1(FN_PASSPORT_CHECK, p);
    return bits;
}

/* 0x80012B08  The level bits (+0x7C0) of the players in the game, ORed. */
uint32_t PlayersLevelBits(void)
{
    uint32_t bits = 0;

    for (gaddr p = G_PLAYERS; p < G_PLAYERS + 4 * PLAYER_STRIDE; p += PLAYER_STRIDE)
        if (is_active_state(I32(p + GM_PLR_STATE)))
            bits |= U32(p + GM_PLR_LEVEL_BITS);
    return bits;
}

/* 0x80012B6C  The item bits (+0x7B8) of the players in the game, ORed. */
uint32_t PlayersItemBits(void)
{
    uint32_t bits = 0;

    for (gaddr p = G_PLAYERS; p < G_PLAYERS + 4 * PLAYER_STRIDE; p += PLAYER_STRIDE)
        if (is_active_state(I32(p + GM_PLR_STATE)))
            bits |= U32(p + GM_PLR_ITEM_BITS);
    return bits;
}

/* ------------------------------------------------------ thermometer HUD */

/* 0x80012BD0  The exit thermometer (THERMBASE frame, THERMCOL column).  In a
 * level (state bit 0x4000) with an exit item it is hidden unless one of the
 * players visited this level kind and all of them together hold the item the
 * exit asks for.  The scale is 1 / (0.7 x length of the level extent). */
void HudThermometerInit(void)
{
    GDL_SAVED_OWN(0x000F0000u); /* raw SW/LW: s0 s1 s2 s3 (saved_width_own.py) */
    uint8_t hidden = 1;
    gaddr b;

    I32(G_THERMO_WARM) = 0;
    I32(G_THERMO_HOT) = 0;
    if (U32(G_GAME_STATE) & 0x4000) {
        if (U32(G_EXIT_ITEM) == 0)
            goto add;
        {
            uint32_t levels = PlayersLevelBits();
            uint32_t items = PlayersItemBits();
            uint32_t mask = LevelBit(I32(G_LEVEL_MODE));
            int16_t type;

            if ((levels & mask) == 0)
                goto add;
            type = I16(U32(U32(G_EXIT_ITEM)) + 0x40);
            if ((items & (1u << (type & 31))) == 0)
                hidden = 0;
        }
    }
add:
    b = MBAddBlit(0, 0, 0x188, -1, -1, -1);
    U32(G_THERMO_BLIT) = b;
    F32(b + 0x10) = 2.0f;
    U8(U32(G_THERMO_BLIT) + 4) = hidden;
    b = MBAddBlit(0, 0, 0x188, -1, -1, -1);
    U32(G_THERMO_BAR) = b;
    F32(b + 0x10) = 1.0f;
    U8(U32(G_THERMO_BAR) + 4) = hidden;
    {
        int32_t tex = MBOX_FindTextureMode(STR_THERMBASE, 0, 1);
        U32(U32(G_THERMO_BLIT)) = (uint32_t)tex;
        tex = MBOX_FindTextureMode(STR_THERMCOL, 0, 1);
        U32(U32(G_THERMO_BAR)) = (uint32_t)tex;
    }
    F32(U32(G_THERMO_BAR) + 0x14) = from_bits(0x3F4A0000u); /* 0.7890625 */
    F32(U32(G_THERMO_BAR) + 0x18) = 1.0f;
    I16(U32(G_THERMO_BAR) + 0xE) = 0x1B;
    {
        /* every FP instruction reports at its raw PC (anim_fp_events.h / gdl_guest_fp_ops.h): y*y first, then the two
         * madd.s, the sqrt.s and its NaN test c.eq.s (the libm sqrtf fallback reports its own) */
        float x = F32(G_LEVEL_HEADER + 0x2C), y = F32(G_LEVEL_HEADER + 0x30), z = F32(G_LEVEL_HEADER + 0x34);
        const float yy = anim_fp_mul(y, y, 0x80012D40u);
        const float sum = anim_fp_madd(z, z, anim_fp_madd(x, x, yy, 0x80012D4Cu), 0x80012D50u);
        float len = gfp_sqrt(sum, 0x80012D54u);

        anim_fp_compare(len, len, 0x80012D58u);
        if (len != len)
            len = gdl_sqrtf(sum);
        F32(G_THERMO_SCALE) = anim_fp_div(1.0f, anim_fp_mul(len, from_bits(0x3F333333u), 0x80012D7Cu), 0x80012D80u); /* 0.7 */
    }
}

/* 0x80012DAC  The thermometer column follows the distance between `pos`
 * (the exit) and `camera`: warm and hot sounds once each; hidden when the
 * frame is hidden or there is no exit. */
void HudThermometerUpdate(const float *pos, const float *camera)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    gaddr frame = U32(G_THERMO_BLIT);
    float heat, cold, w;

    if (GVAR(int8_t, frame + 4) != 0 || U32(G_EXIT_ITEM) == 0) {
        U8(frame + 4) = 1;
        U8(U32(G_THERMO_BAR) + 4) = 1;
        return;
    }
    {
        float dx = pos[0] - camera[0];
        float dy = pos[1] - camera[1];
        float dz = pos[2] - camera[2];
        float d = sqrt_sum(dz * dz + (dx * dx + dy * dy));
        float t = (d - 8.0f) * F32(G_THERMO_SCALE);
        float c;

        if (t < 0.0f) {
            c = 0.0f;
        } else {
            c = 1.0f;
            if (t <= 1.0f)
                c = t;
        }
        cold = 1.0f - c;
        heat = -(cold * cold - 1.0f); /* nmsub: 1 - cold^2 with the sign of the original */
    }
    if (I32(G_THERMO_WARM) == 0 && heat < 0.25f) {
        I32(G_THERMO_WARM) = 1;
        call1(FN_SOUND_THERMO_WARM, gdl_guest(camera));
    } else if (I32(G_THERMO_HOT) == 0 && heat < from_bits(0x3CCCCCCDu)) { /* 0.025 */
        I32(G_THERMO_HOT) = 1;
        call1(FN_SOUND_THERMO_HOT, gdl_guest(camera));
    }
    w = (1.0f - heat) * 73.0f;
    F32(U32(G_THERMO_BAR) + 0x14) = (101.0f - w) * 0.0078125f;
    I16(U32(G_THERMO_BAR) + 0xE) = (int16_t)(RoundToInt(w) + 0x1B);
    I16(U32(G_THERMO_BAR) + 0xA) = (int16_t)(RoundToInt(w) - 0x66);
}

/* ------------------------------------------------------------ level timer */

/* 0x80012F84  The hour-glass of a timed level: frame (TIMER), sand top and
 * bottom (TIMER_SAND), falling sand (SAND_ANIM, always hidden at first).
 * Shown in game mode 3 or when the level is timed (level flag 4). */
void HudTimerInit(void)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    gaddr b;
    uint8_t hidden;

    b = MBAddBlit(0, 0, 1, -1, -1, -1);
    U32(G_TIMER_BLITS + 0) = b;
    F32(b + 0x10) = 3.0f;
    b = MBAddBlit(0, 0, 1, -0x18, -1, -1);
    U32(G_TIMER_BLITS + 4) = b;
    F32(b + 0x10) = 1.0f;
    b = MBAddBlit(0, 0, 1, -0x6A, -1, -1);
    U32(G_TIMER_BLITS + 8) = b;
    F32(b + 0x10) = 1.0f;
    b = MBAddBlit(0, 0, 0x3F, -0x3A, -1, -1);
    U32(G_TIMER_BLITS + 12) = b;
    F32(b + 0x10) = 2.0f;
    if (I32(G_GAME_MODE) == 3)
        hidden = 1;
    else
        hidden = (U32(U32(G_LEVEL_INFO)) & 4) == 0;
    for (int32_t i = 0; i < 4; i++)
        U8(U32(G_TIMER_BLITS + (uint32_t)i * 4) + 4) = hidden;
    U8(U32(G_TIMER_BLITS + 12) + 4) = 1;
    U32(U32(G_TIMER_BLITS + 0)) = (uint32_t)MBOX_FindTextureMode(STR_TIMER, 0, 1);
    U32(U32(G_TIMER_BLITS + 4)) = (uint32_t)MBOX_FindTextureMode(STR_TIMER_SAND, 0, 1);
    U32(U32(G_TIMER_BLITS + 8)) = (uint32_t)MBOX_FindTextureMode(STR_TIMER_SAND, 0, 1);
    U32(U32(G_TIMER_BLITS + 12)) = (uint32_t)MBOX_FindTextureMode(STR_SAND_ANIM, 0, 1);
    F32(U32(G_TIMER_BLITS + 4) + 0x14) = from_bits(0x3E380000u); /* 0.1796875 */
    F32(U32(G_TIMER_BLITS + 4) + 0x18) = 0.5f;
    I16(U32(G_TIMER_BLITS + 4) + 0xE) = 0x29;
    F32(U32(G_TIMER_BLITS + 8) + 0x14) = from_bits(0x3F520000u); /* 0.8203125 */
    F32(U32(G_TIMER_BLITS + 8) + 0x18) = 1.0f;
    I16(U32(G_TIMER_BLITS + 8) + 0xE) = 0x17;
}

/* 0x80013198  Sand of the hour-glass for `left` of `total` (any unit).  Every FP instruction reports at its raw PC
 * (anim_fp_events.h: Invalid also for a NaN operand; RoundToInt reports its own); the stores keep the original's places between them (the second
 * offset of the first blit is stored only after the three products of the second blit). */
void HudTimerSetFraction(float total, float left)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    float p = anim_fp_div(anim_fp_sub(total, left, 0x800131A0u), total, 0x800131A4u);
    float w39 = anim_fp_mul(p, 39.0f, 0x800131D0u);
    float w38, f;
    int32_t r;

    F32(U32(G_TIMER_BLITS + 4) + 0x14) = anim_fp_mul(anim_fp_madd(p, 41.0f, 23.0f, 0x800131E0u), 0.0078125f, 0x800131E4u);
    I16(U32(G_TIMER_BLITS + 4) + 0xE) = (int16_t)(0x29 - RoundToInt(w39));
    r = RoundToInt(w39);
    w38 = anim_fp_mul(p, 38.0f, 0x8001321Cu);
    f = anim_fp_mul(anim_fp_sub(105.0f, w38, 0x80013228u), 0.0078125f, 0x80013238u);
    I16(U32(G_TIMER_BLITS + 4) + 0xA) = (int16_t)(-0x18 - r);
    F32(U32(G_TIMER_BLITS + 8) + 0x14) = f;
    I16(U32(G_TIMER_BLITS + 8) + 0xE) = (int16_t)(RoundToInt(w38) + 0x17);
    I16(U32(G_TIMER_BLITS + 8) + 0xA) = (int16_t)(RoundToInt(w38) - 0x6A);
}

/* 0x8001328C  Counts the level timer down (not while paused, in a menu, with
 * debug flag 1 or the camera frozen), ticks the seconds (sounds) and draws the
 * sand.  At zero the hour-glass is freed and the game goes to character
 * select 13 (or 2 in game mode 2+ with start level world 12, saving the
 * positions of the players in the game). */
void HudTimerDraw(void)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    int32_t running = I32(G_CAMERA_FREEZE) == 0;

    if (I32(G_GAME_MODE) != 3 && running) {
        if ((U32(U32(G_LEVEL_INFO)) & 4) == 0)
            return;
        if (U32(G_TIMER_BLITS + 12) != 0)
            U8(U32(G_TIMER_BLITS + 12) + 4) = 0;
    }
    if ((U32(U32(G_LEVEL_INFO)) & 4) == 0)
        return;
    if ((I32(G_PAUSED) | I32(G_HELP_PAUSE)) != 0)
        return;
    if (U32(G_GAME_FLAGS) & 1)
        return;
    if (!running)
        return;
    {
        /* every FP instruction reports at its raw PC (anim_fp_events.h); the new time is stored after the compare */
        float old = F32(G_TIMER_LEFT);
        float left = anim_fp_sub(old, F32(G_DT), 0x8001333Cu);
        int32_t old_s = anim_fp_trunc_w_s(old, 0x80013344u);
        int expired;

        anim_fp_compare(left, 0.0f, 0x8001334Cu);
        expired = left <= 0.0f;

        F32(G_TIMER_LEFT) = left;
        if (expired) {
            for (int32_t i = 0; i < 4; i++) {
                gaddr slot = G_TIMER_BLITS + (uint32_t)i * 4;
                if (U32(slot) != 0) {
                    MBFreeBlit(U32(slot));
                    U32(slot) = 0;
                }
            }
            running = 0;
            F32(G_TIMER_LEFT) = 0.0f;
            if (I32(G_GAME_MODE) >= 2 && I32(G_OPT_START_LEVEL) >> 8 == 0xC) {
                I32(G_CHARACTER_SELECT) = 2;
                for (int32_t i = 0; i < 4; i++) {
                    gaddr p = PLAYER(i);
                    if (I32(p + GM_PLR_STATE) != 0) {
                        gaddr d = G_PLAYER_SAVED_POS + (uint32_t)i * 12;
                        F32(d + 0) = F32(p + GM_PLR_POS + 0);
                        F32(d + 4) = F32(p + GM_PLR_POS + 4);
                        F32(d + 8) = F32(p + GM_PLR_POS + 8);
                    }
                }
            } else {
                I32(G_CHARACTER_SELECT) = 0xD;
            }
            PickupPopupsReset();
        } else {
            int32_t s = anim_fp_trunc_w_s(left, 0x80013438u);
            if (old_s != s) {
                call1(FN_SOUND_TIMER_TICK, (uint32_t)s);
                if (s == 8)
                    call0(FN_SOUND_TIMER_8);
                else if (s < 6 && I32(G_CHARACTER_SELECT) == 0)
                    call1(FN_SOUND_TIMER_LOW, (uint32_t)s);
            }
        }
    }
    if (!running)
        return;
    {
        const float total60 = anim_fp_mul(F32(G_TIMER_TOTAL), 60.0f, 0x8001349Cu);

        HudTimerSetFraction(total60, anim_fp_mul(F32(G_TIMER_LEFT), 60.0f, 0x800134ACu));
    }
    if (I32(G_GAME_MODE) == 3) {
        /* the argument area of TextPrintf: the format, then the seconds elapsed */
        gaddr frame = gdl_guest_frame(0x28);
        float elapsed = anim_fp_sub(F32(G_TIMER_TOTAL), F32(G_TIMER_LEFT), 0x800134DCu);
        U32(frame + 0x10) = STR_TIMER_FMT;
        F32(frame + 0x14) = elapsed;
        TextPrintf(-0x100, 8, 6, 0x00FFFFFFu, STR_TIMER_FMT);
        gdl_guest_frame_release();
    }
}

/* ------------------------------------------------- vertical blank, timing */

/* 0x8001350C  Vertical-blank interrupt handler: counts the field, performs a
 * requested buffer swap, and counts the fields in a game of every player
 * present (and those in a game of two players or more). */
void VBlankIsr(void)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    int32_t present = 0;

    I32(G_VBL_COUNT) += 1;
    if (I32(G_SWAP_REQUEST) - I32(G_SWAP_DONE) > 0) {
        call1(FN_SWAP_FROM_ISR, 0);
        I32(G_SWAP_DONE) += 1;
    }
    for (int32_t i = 0; i < 4; i++)
        if (I32(PLAYER(i) + GM_PLR_STATE) != 0)
            present++;
    for (int32_t i = 0; i < 4; i++) {
        gaddr p = PLAYER(i);
        if (I32(p + GM_PLR_STATE) == 0)
            continue;
        I32(p + GM_PLR_TIME_IN_GAME) += 1;
        if (present >= 2)
            I32(p + GM_PLR_TIME_MULTI) += 1;
    }
}

/* 0x800136EC  Sets the frame rate (images per second): at least 60/rate
 * fields per frame, and the CPU ticks of one frame.  Returns the previous
 * rate (30 when none was set).  A rate of 0 traps (division by zero). */
int32_t SetFrameRate(int32_t rate)
{
    int32_t old = 30;
    int32_t min = I32(G_MIN_FIELDS);
    int32_t fields;

    if (min != 0)
        old = 60 / min;
    fields = 60 / rate;
    {
        int32_t ticks = I32(G_CPU_HZ) / (int32_t)((uint32_t)rate << 1);
        I32(G_MIN_FIELDS) = fields;
        I32(G_FRAME_TICKS) = ticks;
    }
    return old;
}

/* ---------------------------------------------------- player counting */

/* 0x800148E8  Once per frame: which players are in the game (present mask,
 * count), how many play (at most 4), whether items freeze (a playing player
 * with flag 8), the creature slow-down factor (0.667 per playing player with
 * flag 0x200 in a level), and the player counts used by the pace and the
 * difficulty (1..10; attract states use 2 or the playing players; otherwise
 * the playing players plus G_EXTRA_PLAYERS - 1; a fixed pace option
 * overrides both). */
void GameMiscPerFrame(void)
{
    GDL_SAVED_OWN(0x000F0000u); /* raw SW/LW: s0 s1 s2 s3 (saved_width_own.py) */
    int32_t in_game = 0, playing = 0;
    int32_t level_state = I32(G_LEVEL_STATE);

    I32(G_ITEMS_FROZEN) = 0;
    U32(G_PLAYERS_PRESENT) = 0;
    F32(G_SLOW_FACTOR_PREV) = F32(G_SLOW_FACTOR);
    F32(G_SLOW_FACTOR) = 1.0f;
    for (int32_t i = 0; i < 4; i++) {
        gaddr p = PLAYER(i);
        int32_t s = I32(p + GM_PLR_STATE);

        if (s == 1 || s == 6 || s == 7 || s == 2 || s == 3 || s == 5 || s == 11 || s == 10) {
            in_game++;
            U32(G_PLAYERS_PRESENT) |= 1u << i;
        }
        if (s == 1 || s == 10 || s == 6 || s == 7)
            playing++;
        if (s != 1)
            continue;
        if (U32(p + GM_PLR_FLAGS_FC) & 8)
            I32(G_ITEMS_FROZEN) = s;
        if (level_state >= 0)
            continue;
        if (U32(p + GM_PLR_FLAGS_FC) & 0x200)
            F32(G_SLOW_FACTOR) = F32(G_SLOW_FACTOR) * from_bits(0x3F2AC083u); /* 0.667 */
    }
    I32(G_PLAYERS_IN_GAME_N) = in_game;
    if (playing < 0)
        I32(G_PLAYERS_ACTIVE) = 0;
    else if (playing < 5)
        I32(G_PLAYERS_ACTIVE) = playing;
    else
        I32(G_PLAYERS_ACTIVE) = 4;
    if (I32(G_PACE_FIXED) != 0) {
        int32_t fixed = I32(G_PACE_FIXED);
        I32(G_PACE_PLAYERS) = fixed;
        I32(G_ACTIVE_PLAYERS) = fixed;
        return;
    }
    {
        uint32_t state;
        int32_t n;

        I32(G_PACE_PLAYERS) = I32(G_PLAYERS_ACTIVE);
        state = U32(G_GAME_STATE);
        if ((state & 0x8000) && state != 0x8006)
            I32(G_ACTIVE_PLAYERS) = 2;
        else if (GVAR(int16_t, G_DEMO_PLAYERS) != 0 || state == 0x8006 || state == 0x8003)
            I32(G_ACTIVE_PLAYERS) = I32(G_PLAYERS_ACTIVE);
        else
            I32(G_ACTIVE_PLAYERS) = I32(G_PLAYERS_ACTIVE) + (int32_t)(F32(G_EXTRA_PLAYERS) - 1.0f); /* trunc.w.s */
        n = I32(G_ACTIVE_PLAYERS);
        if (n <= 0)
            n = 1;
        else if (10 < n)
            n = 10;
        I32(G_ACTIVE_PLAYERS) = n;
    }
}

/* ---------------------------------------------------------- level helpers */

/* 0x800137A0  Loads the world data of the next level and returns the level:
 * the demo level (character select 13 and up), the start-level option when
 * there is no exit destination (character select becomes level + 0x10000),
 * or the highest destination of the players in the game (world 13 and up:
 * G_LEVEL_FALLBACK).  Below character select 2, a level without flag 1 in
 * its record loads world_8004f198(1) as well and returns that. */
int32_t LevelLoadNext(void)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    int32_t cs = I32(G_CHARACTER_SELECT);
    int32_t loaded = !(cs < 2);
    int32_t level = 0;

    if ((uint32_t)(cs - 0xD) <= 0xFFF2u) {
        level = I32(G_DEMO_LEVEL);
        loaded = 1;
    } else if (I32(G_EXIT_DEST_2) < 0) {
        level = I32(G_OPT_START_LEVEL);
        if (!(level >> 8 < 0xD))
            level = I32(G_LEVEL_FALLBACK);
        I32(G_CHARACTER_SELECT) = level + 0x10000;
        loaded = 1;
    } else {
        for (int32_t i = 0; i < 4; i++) {
            gaddr p = PLAYER(i);
            int32_t s = I32(p + GM_PLR_STATE);
            if (s == 0 || (uint32_t)(s - 2) < 3)
                continue;
            if (level < I32(p + GM_PLR_EXIT_DEST))
                level = I32(p + GM_PLR_EXIT_DEST);
        }
        if (!(level >> 8 < 0xD))
            level = I32(G_LEVEL_FALLBACK);
    }
    call1(FN_WORLD_DATA_LOAD, (uint32_t)level);
    if (loaded == 0 && (U32(U32(G_LEVEL_INFO) + 4) & 1) == 0) {
        level = (int32_t)call1(FN_WORLD_F198, 1);
        call1(FN_WORLD_DATA_LOAD, (uint32_t)level);
    }
    return level;
}

/* 0x80016454  Clears creature fields +4 and +0x9C of all 25 creatures; with
 * `players_too` also the state, timer +0x1B0 and node of the players. */
void CreaturesClear(int32_t players_too)
{
    for (int32_t i = 0; i < 25; i++) {
        gaddr c = G_CREATURES + (uint32_t)i * CREATURE_STRIDE;
        I32(c + 0x9C) = 0;
        I32(c + 0x4) = 0;
    }
    if (players_too == 0)
        return;
    for (int32_t i = 0; i < 4; i++) {
        gaddr p = PLAYER(i);
        I32(p + GM_PLR_STATE) = 0;
        I16(p + GM_PLR_TIMER_1B0) = 0;
        U32(p + GM_PLR_NODE) = 0;
    }
}

/* ------------------------------------------------------------------ volume */

/* 0x800164B4  Sets the volume; `show` non-zero shows the overlay for 120
 * fields.  In attract, `show` 2 and 0 play sounds; a changed volume calls
 * game_sound_80044ab0 before it is stored. */
void VolumeSet(int32_t volume, int32_t show)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    if (show != 0)
        I32(G_VOLUME_SHOW) = 0x78;
    if (U32(G_GAME_STATE) & 0x8000) {
        if (show == 2)
            call0(FN_SOUND_VOLUME);
        if (show == 0)
            call0(FN_SOUND_44AD8);
    }
    if (I32(G_VOLUME) != volume)
        call0(FN_SOUND_VOLUME);
    I32(G_VOLUME) = volume;
}

/* 0x80016540  The volume overlay: "VOLUME: %d" and a bar made of the digit
 * glyphs '0'..'8' of font 2 (one per 8 steps), the rest of the bar in grey.
 * Colour by level: green, yellow above 192, red from 239. */
void GameVolumeOverlay(void)
{
    GDL_SAVED_OWN(0x000F0000u); /* raw SW/LW: s0 s1 s2 s3 (saved_width_own.py) */
    int32_t show = I32(G_VOLUME_SHOW);
    int32_t v = I32(G_VOLUME);
    int32_t x2, y, n, k;
    uint32_t colour;
    gaddr frame;

    if (show <= 0)
        return;
    frame = gdl_guest_frame(0x80);
    I32(G_VOLUME_SHOW) = show - I32(G_FIELDS_THIS_FRAME);
    x2 = (v * 9) / 8 + 0x70;
    y = 0x14;
    colour = 0xFF0000u;
    if (v < 0xEF)
        colour = v < 0xC1 ? 0xFF00u : 0xFFFF00u;
    U32(frame + 0x10) = STR_VOLUME_FMT;
    I32(frame + 0x14) = v;
    TextPrintf(0xD8, y, 1, colour, STR_VOLUME_FMT);
    /* the bar, in two strings built in the frame at +0x18 and +0x40 */
    n = 0;
    for (;;) {
        U8(frame + 0x18 + (uint32_t)n) = (uint8_t)(v < 8 ? v + '0' : '8');
        v -= 8;
        n++;
        if (v <= 0)
            break;
        if (!(n < 0x20)) {
            n++;
            break;
        }
    }
    U8(frame + 0x18 + (uint32_t)n) = 0;
    U8(frame + 0x40) = (uint8_t)('0' - v);
    k = 1;
    for (; n < 0x20; n++, k++)
        U8(frame + 0x40 + (uint32_t)k) = '8';
    y += 9;
    U8(frame + 0x40 + (uint32_t)k) = 0;
    U32(frame + 0x10) = frame + 0x18;
    TextPrintf(0x70, y, 2, colour, frame + 0x18);
    U32(frame + 0x10) = frame + 0x40;
    TextPrintf(x2, y, 2, 0x808080u, frame + 0x40);
    if (I32(G_VOLUME_SHOW) <= 0 && (U32(G_GAME_STATE) & 0x8000))
        call0(FN_SOUND_44AD8);
    gdl_guest_frame_release();
}

/* 0x800166E8  The volume buttons (switch bits 0x08000000 down, 0x10000000
 * up): change the volume by one, store it with its scaled copy in NVRAM word
 * 0x4A and show the overlay; then draw the overlay.  The scale (high byte /
 * low byte of that word) is computed once.  Every FP instruction reports at its raw PC (gdl_guest_fp_ops.h). */
void VolumeButtons(void)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    int32_t changed = 0;
    uint32_t sw = call1(FN_SWITCHES_READ, 0);
    uint32_t nv = call1(FN_NVRAM_READ, NV_VOLUME);
    uint32_t volume = nv & 0xFF;
    uint32_t scaled = (nv & 0xFF00) >> 8;

    if (gfp_eq(F32(G_VOLUME_SCALE), 0.0f, 0x80016728u)) {
        if (volume != 0) {
            /* unsigned conversions through double (cvt.d.w, then + 2^32 when negative: never, both are below 256) */
            const double ds = gfp_cvt_d_w((int32_t)scaled, 0x80016744u);
            const double dv = gfp_cvt_d_w((int32_t)volume, 0x8001675Cu);
            const float fs = gfp_cvt_s_d(ds, 0x80016764u);

            F32(G_VOLUME_SCALE) = gfp_div(fs, gfp_cvt_s_d(dv, 0x80016778u), 0x80016780u);
        } else {
            F32(G_VOLUME_SCALE) = 0.75f;
        }
    }
    if ((sw & 0x08000000u) && volume != 0) {
        volume--;
        changed ^= 1;
    }
    if ((sw & 0x10000000u) && volume < 0xFF) {
        volume++;
        changed ^= 1;
    }
    if (changed != 0) {
        const float fv = gfp_cvt_s_d(gfp_cvt_d_w((int32_t)volume, 0x800167DCu), 0x800167E4u); /* unsigned, below 256 */
        const float f = gfp_madd(F32(G_VOLUME_SCALE), fv, 0.5f, 0x80016814u); /* a NaN scale trapped at the c.eq.s */
        uint32_t s;

        if (gfp_le(from_bits(0x4F000000u), f, 0x80016818u)) /* 2^31: unsigned conversion */
            s = (uint32_t)gfp_trunc_w(gfp_sub(f, from_bits(0x4F000000u), 0x80016820u), 0x80016838u) | 0x80000000u;
        else
            s = (uint32_t)gfp_trunc_w(f, 0x80016824u);
        gdl_call_i4(FN_NVRAM_WRITE, NV_VOLUME, ((s << 8) & 0xFF00) | (volume & 0xFF), 0, 0);
        VolumeSet((int32_t)volume, 1);
    }
    GameVolumeOverlay();
}

/* 0x80016888  Health bought with one credit: the entry of G_HEALTH_PER_CREDIT chosen by option bits 3-5. */
float HealthPerCreditGet(void)
{
    return F32(G_HEALTH_PER_CREDIT + ((U32(G_MAIN_OPTIONS) & 0x38) >> 1));
}

/* ============================================ the game state machine */

/* the routines of module stats_screens (bridged until that module is merged) */
static void stats_menu(void) { call0(FN_STATS_MENU); }
static void join_prompts(void) { call0(FN_JOIN_PROMPTS); }
static void players_buy_health(void) { call0(FN_PLAYERS_BUY_HEALTH); }

/* AudioWaitLoad(100000): non-zero while sound data is still loading */
static int32_t audio_loading(void) { return (int32_t)call1(FN_AUDIO_WAIT_LOAD, 100000); }

/* the four per-frame steps of the world: objects, item effects, the enemy overlay and helper_79e0 */
static void world_step(int with_79e0)
{
    call0(FN_GSU_0344);
    call0(FN_ITEM_EFFECTS);
    call0(FN_ENEMY_DEBUG_DRAW);
    if (with_79e0)
        call0(FN_GSU_79E0);
}

/* all four players get exit destination `dest`; the players playing (state 1 or 7) are counted */
static int32_t players_set_exit(int32_t dest)
{
    int32_t n = 0;

    for (int32_t i = 0; i < 4; i++) {
        gaddr p = PLAYER(i);
        int32_t s = I32(p + GM_PLR_STATE);

        I32(p + GM_PLR_EXIT_DEST) = dest;
        I32(G_NEXT_LEVEL) = dest;
        if (s == 1 || s == 7)
            n++;
    }
    return n;
}

/* the end of the per-frame level states: credits, join prompts, helper_7af4, health purchase */
static void frame_tail(int with_credits)
{
    if (with_credits) {
        stats_menu();
        join_prompts();
        PlayerBuyIn();
    }
    players_buy_health();
}

/* GameStateUpdate without its frame */
static void state_update(void)
{
    uint32_t state;
    int32_t demo, r;

    I32(G_FRAME_COUNT) += 1;
    call1(FN_IOASIC_SELECT, 0xFFFFFFFFu);
    {
        uint32_t n = U8(G_COINS_PENDING) + call0(FN_COIN_EVENTS);
        U8(G_COINS_PENDING) = (uint8_t)n;
        if ((n & 0xFF) != 0 && (I32(G_FRAME_COUNT) & 3) == 0) {
            U8(G_COINS_PENDING) = (uint8_t)(n - 1);
            call0(FN_SOUND_VOLUME);
            call1(FN_COIN_SOUND, (call0(FN_COIN_STATE) & 0xFF00) == 0);
            if (U32(G_GAME_STATE) == 0x4013 && I32(G_STATS_TIMER) < 0xB) {
                I32(G_STATS_TIMER) = 0xB;
                I32(G_STATS_CBD8) = 0;
            }
            stats_menu();
        }
    }
    if (I32(G_TO_ATTRACT) != 0) {
        I32(G_HUD_VISIBLE) = 0;
        I32(G_GAME_STATE) = I32(G_GAME_MODE) == 2 ? 0x8007 : 0x8008;
        GameOptionsLoad();
        call0(FN_SOUND_STOP_ALL);
        StatEndAll();
        CameraTrackClear();
        call1(FN_ATTRACT_START, U32(G_GAME_STATE));
        I32(G_TO_ATTRACT) = 0;
    }
    {
        int32_t cs = I32(G_CHARACTER_SELECT);
        state = U32(G_GAME_STATE);
        demo = (uint32_t)(cs - 0xD) <= 0xFFF2u;
    }
    I32(G_TIMERS_RUN) = 0;

    switch (state) {
    case 0x4012:
        HudUpdatePlayers(-1);
        if (I32(G_PAUSED) != 0 || call0(FN_GSU_6818) == 0)
            goto player_update;
        call1(FN_MISSILES_B8B8, 4);
        goto level_end;

    case 0x400D: /* the movie before a level */
        I32(G_TIMERS_RUN) = -1;
        r = (int32_t)call0(FN_GSU_2448);
        if (r == 0 || audio_loading() != 0)
            return;
        call1(FN_MISSILES_B8B8, 4);
        if (r == 0x27) {
            HudSetVisible(0);
            call0(FN_GSU_748C);
        } else if (r == 0x28) {
            HudSetVisible(0);
            PostcardStart();
        } else {
            LevelStart();
        }
        return;

    case 0x400B: /* first frame of a level */
        I32(G_GAME_STATE) = 0x400F;
        HudUpdatePlayers(-1);
        call0(FN_SOUND_473B0);
        {
            int32_t paused = I32(G_PAUSED);
            I32(G_VBL_AT_LAST_FRAME) = -1;
            if (paused == 0)
                I32(G_LEVEL_FIELDS) += I32(G_FIELDS_THIS_FRAME);
        }
        stats_menu();
        join_prompts();
        PlayerBuyIn();
        players_buy_health();
        I32(G_CC24) = -1;
        HudSetVisible(0);
        return;

    case 0x400C:
        HudUpdatePlayers(-1);
        if (I32(G_PAUSED) != 0 || call0(FN_GSU_53A4) == 0 || audio_loading() != 0 || call0(FN_SOUND_46634) != 0)
            goto player_update;
        call1(FN_MISSILES_B8B8, 4);
        I32(G_NEXT_LEVEL) = LevelLoadNext();
        I32(G_MAP_SCREEN) = (int32_t)call2(FN_MAP_SCREEN_LOAD, 0x78, 0);
        return;

    case 0x400A:
        if ((U32(G_PLAYER_FLAGS_D454) & 1) == 0)
            HudUpdatePlayers(-1);
        if (I32(G_PAUSED) == 0) {
            int32_t done;

            PlayerUpdate();
            done = CsJoinersUpdate((uint32_t)(I32(G_D050) + I32(G_D054)) == 0);
            CsCountdownUpdate(done);
            if (audio_loading() == 0 && call0(FN_SOUND_46634) == 0 && done != 0 && I32(G_D06C) < -0xF) {
                if ((U32(G_PLAYER_FLAGS_D454) & 2) == 0) {
                    call0(FN_GSU_49D0);
                } else {
                    I32(G_EXIT_DEST_2) = -1;
                    I32(G_NEXT_LEVEL) = LevelLoadNext();
                    I32(G_MAP_SCREEN) = (int32_t)call2(FN_MAP_SCREEN_LOAD, 0x78, 0);
                }
            }
        }
        if ((U32(G_PLAYER_FLAGS_D454) & 1) == 0)
            goto exit_test;
        players_buy_health();
        return;

    case 0x400E:
        HudUpdatePlayers(-1);
        if (call1(FN_GSU_1C60, (uint32_t)demo) == 0 || audio_loading() != 0)
            goto player_update;
        call1(FN_MISSILES_B8B8, 4);
        call1(FN_WORLD_DATA_LOAD, U32(G_NEXT_LEVEL));
        call1(FN_GSU_221C, (uint32_t)demo);
        return;

    case 0x400F: { /* playing */
        int32_t i;

        call0(FN_GSU_1C1C);
        I32(G_CC24) = -1;
        {
            int32_t paused = I32(G_PAUSED);
            I32(G_HINT_FORCE) = 0;
            if (paused == 0 && I32(G_HEALTH_LOW_SHOWN) == 0) {
                int32_t who = (int32_t)call0(FN_FIRST_PLAYER_CREDIT);
                if (who != 0) {
                    I32(G_HEALTH_LOW_FIELDS) += I32(G_FIELDS_THIS_FRAME);
                    if (!(I32(G_HEALTH_LOW_FIELDS) < 0x4B0)) {
                        I32(G_HEALTH_LOW_SHOWN) = 1;
                        call1(FN_HEALTH_WARN, (uint32_t)(who - 1));
                    }
                }
            }
        }
        LevelEndCountdown();
        MagicIdleBonus();
        HudTimerDraw();
        HudThermometerUpdate(GPTR(float, 0x80229450u), GPTR(float, G_CAMERA_EYES));
        if (I32(G_CAMERA_FREEZE) != 0) {
            I32(G_VBL_AT_LAST_FRAME) = -1;
            I32(G_FIELDS_THIS_FRAME) = 2;
        }
        call0(FN_SOUND_473B0);
        if (I32(G_PAUSED) == 0)
            I32(G_LEVEL_FIELDS) += I32(G_FIELDS_THIS_FRAME);
        if (((U32(G_GAME_FLAGS) & 4) && (U32(G_PLAYERS_IN_GAME) & 1) == 0) || U32(G_PLAYERS_IN_GAME) == 0) {
            call0(FN_CONTINUE_START); /* nobody (or, one-player mode, not player 1) paid */
            return;
        }
        world_step(1);
        for (i = 0; i < 4; i++)
            if (I32(PLAYER(i) + GM_PLR_STATE) == 1)
                break;
        if (!(i < 4)) {
            for (i = 0; i < 4; i++) {
                if (I32(PLAYER(i) + GM_PLR_STATE) == 6) {
                    I32(G_TIMERS_RUN) = -1;
                    break;
                }
            }
        }
        if (PlayerUpdate() == 0) {
            EffectsUpdate();
            MilestoneHintUpdate();
            CsJoinersUpdate(0);
            goto credits_tail;
        }
        /* the level ends */
        call0(FN_DEMO_RECORD_1A24);
        for (i = 0; i < 4; i++) {
            gaddr p = PLAYER(i);
            if (I32(p + GM_PLR_STATE) != 0 && I16(p + GM_PLR_STAT_SKIP) == 0) {
                StatSlotAdd1(I32(G_EXIT_DEST_2), (int32_t)F32(p + GM_PLR_STAT_TIME)); /* trunc.w.s */
                I16(p + GM_PLR_STAT_DONE) = 0;
            }
        }
        StatSlotAdd0(I32(G_EXIT_DEST_2), I32(G_LEVEL_FIELDS) / 60);
        call2(FN_SOUND_AF80, 2, 0);
        if (I32(G_LEVEL_STATE) == 0x28) {
            call0(FN_STATS_LOAD_BOARDS);
            return;
        }
        if (I32(G_CHARACTER_SELECT) < 2 && call0(FN_GSU_657C) != 0)
            return;
        goto level_end;
    }

    case 0x4010: /* the postcard */
        I32(G_TIMERS_RUN) = -1;
        if (PostcardUpdate() == 0)
            return;
        goto level_end;

    case 0x4011: {
        int32_t joined = demo;

        if (call0(FN_GSU_A09C) == 0 || !(I32(G_D094) < -0xF))
            goto player_update;
        if (I32(G_LEVEL_STATE) == 0x27) {
            call1(FN_GSU_221C, 0x27);
            return;
        }
        if (((I32(G_WORLD_CODE) << 8) | U8(G_WORLD_SUB)) == 0x802 && I32(G_CHARACTER_SELECT) < 3) {
            for (int32_t i = 0; i < 4; i++) {
                gaddr p = PLAYER(i);
                int32_t s = I32(p + GM_PLR_STATE);
                if (s == 1 || s == 7)
                    call2(FN_PASSPORT_4470, p, LevelBit(8));
            }
            call0(FN_GSU_748C);
            return;
        }
        if (!(I32(G_LEVEL_STATE) < 0) && (U32(G_PLAYER_FLAGS_D454) & 2) == 0 && I32(G_CHARACTER_SELECT) != 2) {
            uint32_t items;

            joined = 0;
            call1(FN_MISSILES_B8B8, 4);
            I32(G_LEVEL_D04C) = I32(G_LEVEL_MODE);
            PlayersPassportCheck();
            items = PlayersItemBits();
            if (I32(G_LEVEL_STATE) != 0x26 || (items & 0xFFF) != 0xFFF)
                goto next_49d0;
            /* all twelve items in the last level: the final level 0x600 */
            {
                int32_t n = players_set_exit(0x600);
                call1(FN_WORLD_DATA_LOAD, U32(G_NEXT_LEVEL));
                if (n != 0)
                    call1(FN_SOUND_48834, U32(G_LEVEL_MODE));
            }
            I32(G_MAP_SCREEN) = (int32_t)call2(FN_MAP_SCREEN_LOAD, 0x78, 0);
            return;
        }
        {
            int32_t level = LevelLoadNext();
            if (I32(G_WORLD_CE58) == I32(G_WORLD_CE48) && I32(G_CHARACTER_SELECT) == 0)
                goto next_49d0;
            I32(G_NEXT_LEVEL) = level;
            call1(FN_WORLD_DATA_LOAD, (uint32_t)level);
            I32(G_MAP_SCREEN) = (int32_t)call2(FN_MAP_SCREEN_LOAD, 0x78, (uint32_t)joined);
            return;
        }
    }

    case 0x4017:
        HudUpdatePlayers(-1);
        if (I32(G_PAUSED) == 0 && call0(FN_GSU_76AC) != 0) {
            uint32_t items = PlayersItemBits();
            int32_t n;

            call1(FN_MISSILES_B8B8, 4);
            if (((I32(G_WORLD_CODE) << 8) | U8(G_WORLD_SUB)) != 0x802 || (items & 0x1000) == 0)
                goto next_49d0;
            n = players_set_exit(0x803);
            call1(FN_WORLD_DATA_LOAD, U32(G_NEXT_LEVEL));
            if (n != 0)
                call1(FN_SOUND_48834, U32(G_LEVEL_MODE));
            I32(G_MAP_SCREEN) = (int32_t)call2(FN_MAP_SCREEN_LOAD, 0x78, 0);
            return;
        }
        PlayerUpdate();
        CsJoinersUpdate(0);
        EffectsUpdate();
        goto credits_tail;

    case 0x4013: { /* continue? */
        int32_t i;

        call0(FN_SOUND_473B0);
        if (I32(G_PAUSED) == 0)
            I32(G_LEVEL_FIELDS) += I32(G_FIELDS_THIS_FRAME);
        world_step(0);
        call0(FN_CONTINUE_UPDATE);
        stats_menu();
        join_prompts();
        PlayerBuyIn();
        if (U32(G_GAME_FLAGS) & 4) {
            if ((U32(G_PLAYERS_IN_GAME) & 1) == 0)
                return;
        } else if (U32(G_PLAYERS_IN_GAME) == 0) {
            return;
        }
        PlayerUpdate();
        for (i = 0; i < 4; i++)
            if (I32(PLAYER(i) + GM_PLR_STATE) == 1)
                break;
        if (CsJoinersUpdate(0) == 0 && !(i < 4))
            return;
        call0(FN_CONTINUE_END);
        I32(G_GAME_STATE) = 0x400F;
        return;
    }

    case 0x4014: /* game over */
        world_step(0);
        PlayerUpdate();
        if (GameStartCheck() != 0)
            return;
        call0(FN_GAME_OVER_UPDATE);
        if (U32(G_GAME_STATE) == state) {
            stats_menu();
            join_prompts();
        }
        return;

    case 0x4015:
        I32(G_TIMERS_RUN) = -1;
        return;

    case 0x4016: /* the final statistics */
        I32(G_TIMERS_RUN) = -1;
        if (call0(FN_STATS_DRAW_FINAL) != 0) {
            call1(FN_GSU_221C, 0x28);
            return;
        }
        PlayerUpdate();
        CsJoinersUpdate(0);
        stats_menu();
        join_prompts();
        return;

    case 0x8000: case 0x8001: case 0x8002: case 0x8003: case 0x8004:
    case 0x8005: case 0x8006: case 0x8007: case 0x8008: /* attract */
        switch (state) {
        case 0x8000:
            call0(FN_ATTRACT_INFO);
            break;
        case 0x8001:
        case 0x8002:
            call0(FN_ATTRACT_VERSION);
            break;
        case 0x8003:
        case 0x8006: /* demo play */
            I32(G_CUR_CAMERA) = 0;
            world_step(1);
            if (call0(FN_ATTRACT_DEMO) != 0) {
                if (PlayerUpdate() != 0) {
                    I32(G_STATS_TIMER) = 0x1C20;
                    call2(FN_SOUND_AF80, 2, 0);
                }
                if (I32(G_GAME_MODE) == 3 && (U32(G_ANY_SWITCHES) & 0x800))
                    I32(G_CUR_CAMERA) = 1;
                else
                    I32(G_CUR_CAMERA) = 0;
            }
            break;
        case 0x8004:
            call0(FN_ATTRACT_1FF0);
            break;
        case 0x8005:
            call0(FN_ATTRACT_2280);
            break;
        case 0x8007:
            call0(FN_ATTRACT_1C80);
            break;
        default: /* 0x8008 */
            world_step(1);
            call0(FN_ATTRACT_1890);
            break;
        }
        if (U32(G_GAME_STATE) != 0x8000 || audio_loading() == 0) {
            if (GameStartCheck() != 0)
                return;
        }
        stats_menu();
        if (U32(G_GAME_STATE) == 0x8006 || U32(G_GAME_STATE) == 0x8003)
            join_prompts();
        return;

    case 0x8009: /* operator menu */
        if (call0(FN_GSU_783C) == 2)
            I32(G_GAME_STATE) = I32(G_SAVED_GAME_STATE);
        return;

    default:
        return;
    }

level_end:
    call0(FN_GSU_926C);
    return;
next_49d0:
    call0(FN_GSU_49D0);
    return;
player_update:
    PlayerUpdate();
    CsJoinersUpdate(0);
credits_tail:
    frame_tail(1);
    return;
exit_test:
    frame_tail(1);
    return;
}

/* 0x80013A10  Once per frame: coin handling, the return to attract, then the
 * state of the game.  Level states 0x400A .. 0x4017 (0x400F: playing),
 * attract states 0x8000 .. 0x8008, 0x8009 the operator menu.  The frame of
 * the original is held so that the routines it calls run at its stack
 * pointer. */
void GameStateUpdate(void)
{
    GDL_SAVED_OWN(0x000F0000u); /* raw SW/LW: s0 s1 s2 s3 (saved_width_own.py) */
    gdl_guest_frame(0x28);
    state_update();
    gdl_guest_frame_release();
}

/* 0x800138D0  The start buttons: a player whose start is pressed takes a
 * credit (or hears the no-credit sound).  When a player has paid the game
 * starts: options reloaded, one frame drawn, the first valid level chosen.
 * Returns -1 then, 0 otherwise.  One player only with debug flag 4; none
 * while paused (flag 8). */
int32_t GameStartCheck(void)
{
    GDL_SAVED_OWN(0x001F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 (saved_width_own.py) */
    gdl_guest_frame(0x28);
    uint32_t flags = U32(G_GAME_FLAGS);
    int32_t n = (flags & 4) ? 1 : 4;

    if ((flags & 8) == 0 && n != 0) {
        for (int32_t i = 0; i < n; i++) {
            uint32_t bit;

            if (HealthBuyTake(i) == 0)
                continue;
            bit = 1u << i;
            call1(FN_IOASIC_SELECT, bit);
            if (call1(FN_IOASIC_USE_CREDIT, 0) != 0)
                U32(G_PLAYERS_IN_GAME) |= bit;
            else
                call0(FN_SOUND_NO_CREDIT);
        }
    }
    if (U32(G_PLAYERS_IN_GAME) == 0) {
        gdl_guest_frame_release();
        return 0;
    }
    if (U32(G_GAME_STATE) & 0x8000)
        call0(FN_ATTRACT_1284);
    GameOptionsLoad();
    stats_menu();
    FrameDrawAndWait();
    I32(G_OPT_START_LEVEL) = (int32_t)call2(FN_WORLD_FIRST_VALID, U32(G_OPT_START_LEVEL), 0);
    call1(FN_CHARSEL_33D4, 0);
    I32(G_START_AF40) = -1;
    I32(G_START_AF44) = 0;
    I32(G_START_CBCC) = -1;
    gdl_guest_frame_release();
    return -1;
}

/* 0x800168AC  Starts the level chosen by LevelLoadNext: frame rate 30, clocks
 * and sound reset, state 0x400B, level counters cleared, the light, the
 * loading screen (GameShowStaticScreen), the players placed (those that
 * paid start, the others get their joining state), the camera and the
 * milestone route (not in a demo), and the HUD (timer, thermometer).  In the
 * final level (character select 2) the players keep the positions saved by
 * the timer. */
void LevelStart(void)
{
    GDL_SAVED_OWN(0x00FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(0x50);
    int32_t cs = I32(G_CHARACTER_SELECT);
    int32_t demo = (uint32_t)(cs - 0xD) <= 0xFFF2u;
    int32_t final = cs == 2;

    SetFrameRate(0x1E);
    call0(FN_GAME_CLOCK_RESET);
    call1(FN_AUDIO_RESET, 0);
    call0(FN_SOUND_VOLUME);
    call1(FN_TIMEKEEPER_DCFCC, 0xFFFFFFFFu);
    call0(FN_GAME_SERVICES_496C);
    I32(G_GAME_STATE) = 0x400B;
    I32(G_PAUSED) = 0;
    I32(G_END_COUNTDOWN) = 0;
    I32(G_END_DONE) = 0;
    I32(G_CC88) = 0;
    I32(G_HINT_COUNT) = 0;
    I32(G_HINT_SHOWN_PREV) = 0;
    I32(G_LEVEL_FIELDS) = 0;
    F32(G_SLOW_FACTOR_PREV) = 1.0f;
    F32(G_SLOW_FACTOR) = 1.0f;
    I32(G_HEALTH_LOW_SHOWN) = 0;
    I32(G_HEALTH_LOW_FIELDS) = 0;
    LevelLoadNext();
    if (I32(G_NEXT_LEVEL) != I32(G_EXIT_DEST_2))
        I32(G_MAP_SCREEN) = -1;
    I32(G_CHARACTER_SELECT) = 0;
    {
        /* the level light, from above and behind (a vector in the frame of the original) */
        float *dir = GPTR(float, frame + 0x10);
        dir[0] = -1.0f;
        dir[1] = -6.0f;
        dir[2] = 2.0f;
        call1(FN_GAME_DEBUG_A598, 1);
        VecNormalizeApprox(dir);
        LevelAddLight(dir, 1.0f);
    }
    /* GameShowStaticScreen goes through the bridge: tests/stubs_common.c models it for the movie and
     * rune-stone screens, so a direct call would bypass that model on the candidate side only */
    gdl_call_i4(FN_SHOW_STATIC_SCREEN, U32(G_EXIT_DEST_2), 1, U32(G_MAP_SCREEN), 0);
    I32(G_MAP_SCREEN) = -1;
    I32(G_LEVEL_CE40) = I32(G_LEVEL_MODE);
    I32(G_WORLD_CE98) = I32(G_WORLD_CE58);
    CreaturesClear(0);
    I32(G_LOCATOR_DEBUG) = 0;
    call0(FN_SOUND_LEVELS);
    call0(FN_WORLD_FIND_OBJECTS);
    CollGridRebuild();
    call1(FN_CAMERA_INIT_ALL, 0);
    for (int32_t i = 0; i < 4; i++) {
        gaddr p = PLAYER(i);
        if (PlayerIsJoining(i) == 0 && I32(p + GM_PLR_STATE) != 0xB)
            I32(p + GM_PLR_STATE) = 0;
    }
    for (int32_t i = 0; i < 4; i++) {
        gaddr p = PLAYER(i);
        gaddr saved = G_PLAYER_SAVED_POS + (uint32_t)i * 12;
        uint32_t mask;

        I32(p + GM_PLR_EXIT_DEST) = I32(G_EXIT_DEST_2);
        mask = U32(G_PLAYERS_IN_GAME);
        I32(p + GM_PLR_STAT_TIME) = 0;
        U32(p + GM_PLR_NODE) = 0;
        I32(p + GM_PLR_05C) = 0;
        if ((mask & (1u << i)) != 0 && PlayerIsJoining(i) == 0 && I32(p + GM_PLR_STATE) != 0xB) {
            I32(p + GM_PLR_STATE) = 1;
            if (demo) {
                I32(p + GM_PLR_828) = 0;
            } else {
                PlayerStart(i, 0);
                CameraTrackAdd(p + GM_PLR_NODE);
            }
            gdl_call_i4(FN_PLAYER_DATA_LOAD, (uint32_t)i, U32(p + GM_PLR_CHARACTER), 1, 0);
            if (final) {
                MatCopy3x3(GPTR(float, G_IDENTITY_MATRIX), GPTR(float, p + 0x10));
                F32(p + GM_PLR_POS + 0) = F32(saved + 0);
                F32(p + GM_PLR_POS + 4) = F32(saved + 4);
                F32(p + GM_PLR_POS + 8) = F32(saved + 8);
                PlayerFloorAttach(p, 0);
            }
        } else if (demo) {
            I32(p + GM_PLR_960) = 0;
        } else {
            int32_t code;
            if (I32(p + GM_PLR_STATE) == 5) {
                PlayerModelsLoad(i, p, -1, U32(p + GM_PLR_0D0));
                code = 1;
            } else {
                code = PlayerStateCode(I32(p));
            }
            call2(FN_RUNE_STONE_1FE0, (uint32_t)i, (uint32_t)code);
            I32(p + GM_PLR_960) = 0;
        }
    }
    I32(G_START_CBCC) = -1;
    if (!demo) {
        if (I32(G_LEVEL_MODE) != 0xC) {
            /* the level-start copies of gold, two counters and experience */
            for (int32_t i = 0; i < 4; i++) {
                gaddr p = PLAYER(i);
                int32_t gold = I32(p + 0x7B0), a = I32(p + 0x1CC), b = I32(p + 0x1D0), xp = I32(p + 0x7A4);
                I32(p + 0x1E4) = gold;
                I32(p + 0x1E8) = a;
                I32(p + 0x1EC) = b;
                I32(p + 0x1F0) = xp;
            }
        }
        call1(FN_CAMERA_D0B8, 0);
        I32(G_ATTRACT_STAGE) = 0;
        MilestoneRouteBuild();
        I32(G_VBL_AT_LAST_FRAME) = -1;
        I32(G_FIELDS_THIS_FRAME) = 2;
    } else {
        call0(FN_DEMO_RECORD_2CE4);
        I32(G_DEMO_LEVEL) = -1;
    }
    HudSetVisible(0);
    call0(FN_ITEM_EFFECTS);
    call0(FN_ENEMY_DEBUG_DRAW);
    HudTimerInit();
    HudThermometerInit();
    call0(FN_SOUND_473B0);
    if (I32(G_LEVEL_MODE) != 0xC)
        I32(G_ITEM_ICON_TIMER) = 300;
    gdl_guest_frame_release();
}

/* ===================================== main loop, start-up, level reset */

static uint32_t read_count(void) { return call0(FN_READ_CP0_COUNT); }
static void keep_alive(void) { gdl_hw_write8(HW_KEEP_ALIVE, 0); }

/* The body of a loop that waits for the vertical-blank interrupt.  The
 * original spins until VBlankIsr has run; host code lets the interrupt be
 * delivered here (the port's interrupt model, or the verification harness,
 * provides gdl_guest_idle; this default does nothing). */
__attribute__((weak)) void gdl_guest_idle(void) {}

/* a debug line of game_services_800c3f74 (row, colour, format, a3) with `n` argument words written to the
 * argument area of the original frame (+0x10 ..) */
static void debug_line(gaddr frame, uint32_t row, uint32_t colour, gaddr fmt, uint32_t a3, const uint32_t *words, unsigned n)
{
    for (unsigned k = 0; k < n; k++)
        U32(frame + 0x10 + 4 * k) = words[k];
    gdl_call_i4(FN_DEBUG_TEXT_LINE, row, colour, fmt, a3);
}

/* 0x800135D8  At the game start: updates the cameras (unless the boss camera
 * or a movie owns them), draws one frame, requests the swap and waits for
 * the next vertical blank.  (A test of the address of
 * game_services_800c45e4, which is never zero, skips a debug-menu block.) */
void FrameDrawAndWait(void)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    /* The raw helper saves s0 and ra in a 0x18-byte guest frame while it draws and waits. */
    gdl_guest_frame(0x18);
    int32_t vbl = I32(G_VBL_COUNT);
    int32_t busy;

    if (I32(G_BOSS_CAM_ACTIVE) != 0)
        busy = BossCamUpdate();
    else
        busy = I32(G_MOVIE_CAMERA);
    if (busy == 0)
        call0(FN_CAMERA_UPDATE_ALL);
    call0(FN_MB_DRAW_FRAME); /* MBDrawFrame (bridged: its C version is not verified yet) */
    I32(G_SWAP_REQUEST) = I32(G_SWAP_DONE) + 1;
    do
        gdl_guest_idle();
    while (I32(G_VBL_COUNT) == vbl);
    gdl_guest_frame_release();
}

/* 0x800159BC  Resets everything that belongs to a level.  The scene tree is
 * sized for the level's objects (`level` >= 0) or for the loading screen
 * (-2) or the attract (other negatives); then the world, players, creatures,
 * effects, moves, movie, boss HUD and camera states are reset.  The time the
 * world load took is kept in G_LOAD_TICKS. */
void LevelResetAll(int32_t level, int32_t arg1, int32_t arg2)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    I32(G_LOAD_TICKS) = (int32_t)call0(FN_TIMER_READ);
    I32(G_LEVEL_MODE) = -1;
    if (level >= 0) {
        int32_t objects = (int32_t)call2(FN_WORLD_B80, (uint32_t)level, (uint32_t)arg2);
        if (I32(U32(G_LEVEL_INFO) + 0x34) < 0)
            MBInitTree(objects + 0x2EE, 1000);
        else
            MBInitTree(objects + 0x2EE, 2000);
    } else {
        if (level == -2)
            MBInitTree(0x14, 0x64);
        else
            MBInitTree(0x258, 0x1388);
        I32(G_OPT_START_LEVEL) = (int32_t)call2(FN_WORLD_FIRST_VALID, U32(G_OPT_START_LEVEL), 0);
    }
    {
        int32_t t = (int32_t)call0(FN_TIMER_READ);
        I32(G_HINT_FORCE) = 0;
        I32(G_HINT_SHOWN) = 0;
        I32(G_CCB4) = 0;
        I32(G_HINT_TIMER) = 0;
        I32(G_LOAD_TICKS) -= t;
    }
    call0(FN_WORLD_E9B8);
    call1(FN_WORLD_DD6C, 0);
    PlayersLevelStart();
    CreaturesReset();
    call0(FN_EFFECTS_TABLES_RESET);
    InputMovesReset();
    BossStateReset();
    call0(FN_BOSS_HUD_RESET);
    BossCamReset();
    call0(FN_MISSILES_B8B0);
}

static void show_static_clear_fog(void)
{
    gdl_guest_regs fog = {0};
    fog.stack_words = 3;
    gdl_guest_call(0x800ABF68u, &fog);
}

/* 0x80015AFC  The loading screen between levels.  `mode` < 0: everything is
 * reset and the "static" model set (static_lr at low resolution) is loaded
 * in the background (FatalError when it takes more than 15 frame times;
 * the loop goes on), then the level is reset and the text system set up;
 * otherwise the saved models are restored and only the level is reset.
 * Both end with the AAAWHITE texture handed to stub_game_services_800c4ae8. */
void GameShowStaticScreen(int32_t level, int32_t arg1, int32_t mode)
{
    GDL_SAVED_OWN(0x003F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 (saved_width_own.py) */
    (void)gdl_guest_frame(0x40u);
    call1(0x800C7DD0u, 0x12D687u);
    I32(G_WORLD_CE9C) = 0;
    call0(FN_MISSILES_B8C0);
    I32(G_MOVIE_CAMERA) = 0;
    if (mode < 0) {
        uint32_t start, limit;

        call2(FN_GAME_SERVICES_4998, 2, 0xFFFFFFFFu);
        call0(0x8006E784u);
        call0(0x800A6EECu);
        show_static_clear_fog();
        call1(FN_GAME_DEBUG_A598, 1);
        call0(0x8006EB5Cu);
        call0(FN_WORLD_DATA_OPEN);
        call0(0x8004DDD8u);
        call0(0x80025334u);
        call0(FN_EFFECTS_TABLES_A5B4);
        call0(FN_MISSILES_B8B0);
        call0(FN_DEMO_RECORD_2E80);
        call0(FN_CRITTER_BF60);
        call2(0x800A8578u, I32(G_LOWRES) != 0 ? STR_STATIC_LR : STR_STATIC, UINT32_MAX);
        start = read_count();
        limit = U32(G_CPU_HZ) * 15;
        while (call0(0x800A86E8u) == 0) {
            if (limit < (read_count() - start) * 2)
                call1(FN_FATAL_ERROR, STR_RESET_MODELS_TIMEOUT);
            keep_alive();
        }
        call0(0x800A6F74u);
        call0(0x8001C680u);
        gdl_call_i4(0x800159BCu, (uint32_t)level, (uint32_t)arg1, UINT32_MAX, 0);
        call0(0x8004C398u);
    } else {
        call0(0x800A6F38u);
        show_static_clear_fog();
        call0(0x8006EB5Cu);
        gdl_call_i4(0x800159BCu, (uint32_t)level, (uint32_t)arg1, (uint32_t)mode, 0);
    }
    I32(G_CC50) = 0;
    call1(FN_SET_WHITE_TEXTURE, call2(0x800A6EC0u, STR_AAAWHITE, 0));
    call0(0x80019B5Cu);
    gdl_guest_frame_release();
}

/* GameMainLoop: the statistics overlay (debug flag 2): frame rate, polygons, frame time, wait share; then
 * memory, texture memory and node counts */
static void stats_overlay(gaddr frame, uint32_t flags, int32_t draw_ticks, int32_t wait_ticks, int32_t frame_ticks)
{
    int32_t polys = I32(G_MB_STATS + 4) + I32(G_MB_STATS + 0x10) + I32(G_MB_STATS + 0xC);
    int32_t reset = (flags & 8) ? 1 : (U32(G_GAME_TIME_MS) % 30 == 0);
    float dc = MBFrameTicksAverage(reset, I32(G_SCREEN_H_D1F8) * I32(G_SCREEN_W_D1F0));
    float fps, wait, pps, shown;
    uint32_t w[5];

    if (draw_ticks != 0)
        fps = (float)I32(G_CPU_HZ) / (float)(draw_ticks << 1);
    else
        fps = 0.0f;
    wait = (float)wait_ticks * 100.0f / (float)frame_ticks;
    pps = (float)polys * fps * from_bits(0x3A83126Fu); /* 0.001 */
    shown = fps <= 99.0f ? fps : 99.0f;
    w[0] = gdl_fbits(pps);
    w[1] = gdl_fbits(dc);
    w[2] = gdl_fbits(wait);
    debug_line(frame, 0, 1, STR_FPS_STATS, gdl_fbits(shown), w, 3);
    {
        uint32_t tmem = (uint32_t)MBTmemUsed();
        w[0] = (uint32_t)(I32(G_MEM_TOTAL) >> 10);
        w[1] = tmem >> 10;
        w[2] = U32(G_ITEM_COUNT_CDA0);
        w[3] = U32(G_NODE_COUNT_7290);
        debug_line(frame, 0x1D, 1, STR_MEM_STATS, (uint32_t)(I32(G_MEM_USED) >> 10), w, 4);
    }
}

/* GameMainLoop: the frame-rate line of game modes 1 and up (with the boss camera's distance in a boss fight) */
static void fps_line(gaddr frame, int32_t wait_ticks, int32_t frame_ticks)
{
    float fps, wait;
    gaddr boss = U32(G_BOSS_FIGHT);
    uint32_t w[8];

    if (frame_ticks != 0)
        fps = (float)I32(G_CPU_HZ) / (float)(frame_ticks << 1);
    else
        fps = 0.0f;
    if (boss != 0) {
        wait = (float)wait_ticks * 100.0f / (float)frame_ticks;
        w[0] = gdl_fbits(wait);
        w[1] = U32(G_EXTRA_PLAYERS);
        w[2] = U32(G_PACE_DIFFICULTY);
        w[3] = U32(boss + 0xF4);
        w[4] = U32(G_PACE_HPS);
        w[5] = U32(G_ACTIVE_PLAYERS);
        w[6] = (uint32_t)(int32_t)I8(G_PACE_SKILL_CHAR);
        w[7] = U32(G_CE70);
        debug_line(frame, 0, 1, STR_FPS_BOSS, gdl_fbits(fps), w, 8);
    } else {
        wait = (float)wait_ticks * 100.0f / (float)frame_ticks;
        w[0] = gdl_fbits(wait);
        w[1] = U32(G_EXTRA_PLAYERS);
        w[2] = U32(G_PACE_DIFFICULTY);
        w[3] = U32(G_PACE_EPS);
        w[4] = U32(G_PACE_HPS);
        w[5] = U32(G_ACTIVE_PLAYERS);
        w[6] = (uint32_t)(int32_t)I8(G_PACE_SKILL_CHAR);
        debug_line(frame, 0, 1, STR_FPS_EPS, gdl_fbits(fps), w, 7);
    }
}

/* GameMainLoop: the debug menu switches of the frame (27 masked switch words, written to the argument
 * area of the original frame) */
static void debug_menu_switches(gaddr frame)
{
    uint32_t s0 = U32(G_PLAYER_SWITCHES), s1 = U32(G_PLAYER_SWITCHES + 4);
    uint32_t s2 = U32(G_PLAYER_SWITCHES + 8), s3 = U32(G_PLAYER_SWITCHES + 12);
    static const struct { uint8_t port; uint16_t mask; } args[27] = {
        { 2, 0x400 }, { 2, 0x800 }, { 3, 0x400 }, { 3, 0x800 }, { 3, 0x400 }, { 2, 0x800 },
        { 2, 0x400 }, { 2, 0x200 }, { 3, 0x200 }, { 3, 0x800 }, { 2, 0x400 }, { 2, 0x200 },
        { 3, 0x400 }, { 3, 0x200 }, { 3, 0x800 }, { 2, 0x800 }, { 0, 0x800 }, { 0, 0x400 },
        { 1, 0x200 }, { 1, 0x800 }, { 1, 0x400 }, { 1, 0x2 }, { 2, 0x8 }, { 3, 0x8 },
        { 3, 0x8 }, { 3, 0x2 }, { 0, 0 },
    };
    uint32_t port[4];

    port[0] = s0; port[1] = s1; port[2] = s2; port[3] = s3;
    for (unsigned k = 0; k < 26; k++)
        U32(frame + 0x10 + 4 * k) = port[args[k].port] & args[k].mask;
    U32(frame + 0x10 + 4 * 26) = I32(G_INPUT_MASK_BIT3) == 0 ? !(I32(G_GAME_MODE) < 2) : 0;
    gdl_call_i4(FN_DEBUG_MENU_E6C8, s1 & 2, s1 & 8, s1 & 0x20, s1 & 0x80);
}

/* GameMainLoop: MBScreenDump takes guest scratch (its name and message buffers) with gdl_guest_alloca; the original's frame of that
 * call is gone when it returns, so the scratch is released here: the guest stack pointer of every later call of the frame must be
 * the original's (the game-services models log it). */
static int32_t screen_dump_scoped(int32_t index, int32_t single)
{
    gaddr scratch = gdl_guest_stack_save();
    int32_t next = MBScreenDump(index, single);

    gdl_guest_stack_restore(scratch);
    return next;
}

/* 0x80014B70  The main loop: one frame per iteration, never returns.  Input
 * (and demo playback), pause and single step, frame time, the heap check,
 * the debug overlays, the operator menu (both test switches), the player
 * counts, the game state, the cameras, the HUD, drawing, the debug menu,
 * the level-up cheat, the volume buttons, then the buffer swap and the wait
 * for the vertical blank that keeps the frame rate (G_MIN_FIELDS fields).
 * The field count of every frame goes into a 128-entry history. */
void GameMainLoop(void)
{
    gaddr frame = gdl_guest_frame(0xB0);
    int32_t frame_ticks = 1, wait_ticks = 0, draw_ticks = 0;
    int32_t deadline = 0;

    I32(G_AF3C) = 0;
    I32(G_VBL_AT_LAST_FRAME) = -1;
    InputRead();
    for (int32_t i = 0x7F; i >= 0; i--)
        I32(G_FIELD_HISTORY + (uint32_t)i * 4) = 0;
    I32(G_FIELD_HISTORY_POS) = 0;
    F32(G_PLAY_SECONDS) = 0.0f;
    for (;;) {
        uint32_t frame_start;
        int32_t heap;
        /* Guest scratch that C callees take with gdl_guest_alloca (MBScreenDump's name and message buffers) is
         * released at the end of each frame: this caller never returns, and scratch left below the frame would move
         * the stack pointer of every later bridged call (the debug switch words of MBDebugPadPack are read from
         * the stack, at this frame's argument area). */
        gaddr scratch = gdl_guest_stack_save();

        call2(FN_DEBUG_COUNTER_3914, 1, 1);
        frame_start = read_count();
        heap = (int32_t)call0(FN_HEAP_BYTES_FREE);
        if (heap < 0x400)
            call2(FN_FATAL_ERROR, STR_OUT_OF_HEAP, (uint32_t)heap);
        if (U32(G_GAME_FLAGS) & 2)
            gdl_call_i4(FN_DEBUG_TEXT_LINE, 0x32, 2, STR_HEAP, (uint32_t)heap);
        if (I32(G_PAUSED) == 0) {
            deadline = I32(G_VBL_COUNT) + (I32(G_STEP_SLOW) == 0 ? 0x1E : 2);
            if (I32(G_PAUSED) != 0 || (U32(G_GAME_FLAGS) & 8))
                I32(G_VBL_AT_LAST_FRAME) = -1;
        } else {
            I32(G_VBL_AT_LAST_FRAME) = -1;
        }
        /* input; while paused in game mode 3 the input is read again (and the keep-alive written) */
        for (;;) {
            uint32_t flags;

            InputRead();
            if (U32(G_GAME_STATE) == 0x8006 || U32(G_GAME_STATE) == 0x8003)
                call1(FN_DEMO_PLAYBACK_STEP, 0);
            InputDecodeMoves();
            if (U32(G_GAME_STATE) == 0x8006 || U32(G_GAME_STATE) == 0x8003)
                call1(FN_DEMO_PLAYBACK_STEP, 1);
            flags = U32(G_GAME_FLAGS);
            I32(G_PAUSED) = (int32_t)((flags >> 3) & 1);
            if (U32(G_GAME_FLAGS_RAW) & 0x10)
                I32(G_PAUSED) = 0;
            if ((flags & 0x10) && !(I32(G_VBL_COUNT) < deadline))
                I32(G_PAUSED) = 0;
            if (U32(G_GAME_FLAGS) & 8) {
                if (U32(G_SWITCHES_D790 + 8) & 0x100)
                    I32(G_SCREEN_DUMP) = screen_dump_scoped(I32(G_SCREEN_DUMP), 0);
                if (U32(G_SWITCHES_D790 + 12) & 0x100)
                    I32(G_SCREEN_DUMP) = screen_dump_scoped(I32(G_SCREEN_DUMP), 1);
                if (!(I32(G_SCREEN_DUMP) < 100))
                    I32(G_SCREEN_DUMP) = 0;
            }
            {
                int32_t paused = I32(G_PAUSED);
                keep_alive();
                if (paused == 0 || I32(G_GAME_MODE) != 3)
                    break;
            }
        }
        /* frame time */
        {
            uint32_t flags = U32(G_GAME_FLAGS);
            int32_t paused = I32(G_PAUSED);

            I32(G_STEP_SLOW) = (int32_t)(((U32(G_GAME_FLAGS_RAW) >> 4) ^ 1) & 1);
            if ((flags & 8) == 0) {
                FrameTimeUpdate();
            } else if (paused != 0) {
                F32(G_DT) = 0.0f;
            } else {
                /* single step: a 30th of a second */
                float step = from_bits(0x3D088889u); /* 0.033333335 */
                float ms;

                F32(G_GAME_TIME) = F32(G_GAME_TIME) + step;
                F32(G_DT) = step;
                ms = F32(G_GAME_TIME) * 1000.0f;
                if (from_bits(0x4F000000u) <= ms)
                    U32(G_GAME_TIME_MS) = (uint32_t)(int32_t)(ms - from_bits(0x4F000000u)) | 0x80000000u;
                else
                    U32(G_GAME_TIME_MS) = (uint32_t)(int32_t)ms;
            }
        }
        F32(G_ANIM_TIME) = F32(G_ANIM_TIME) + F32(G_DT);
        {
            float dt = F32(G_DT);
            float tenth = from_bits(0x3DCCCCCDu); /* 0.1 */
            U32(G_GAME_TICK) += dt == 0.0f ? 0 : 1;
            if (tenth < dt)
                F32(G_PLAY_SECONDS) = F32(G_PLAY_SECONDS) + tenth;
            else
                F32(G_PLAY_SECONDS) = F32(G_PLAY_SECONDS) + dt;
        }
        if (60.0f <= F32(G_PLAY_SECONDS)) {
            call2(FN_NVRAM_INC, NV_PLAY_MINUTES, 1);
            F32(G_PLAY_SECONDS) = 0.0f;
        }
        if (U32(G_GAME_FLAGS) & 2)
            stats_overlay(frame, U32(G_GAME_FLAGS), draw_ticks, wait_ticks, frame_ticks);
        else if (I32(G_GAME_MODE) > 0)
            fps_line(frame, wait_ticks, frame_ticks);
        if (I32(G_INPUT_FLAG_CCE0) != 0)
            call0(FN_GAME_SERVICES_4AF0);
        if (I32(G_GAME_MODE) == 3 || I32(G_INPUT_FLAG_CCE8) != 0) {
            if (U32(G_PLAYER_SWITCHES + 12) & 0x400) {
                uint32_t r;
                call1(FN_GAME_SERVICES_4AF8, 1);
                r = gdl_call_i4(FN_GAME_SERVICES_4B00, 0xFFFFFFFFu, 0xFFFFFFFEu, 0, 0);
                call1(FN_GAME_SERVICES_4AF8, 1);
                gdl_call_i4(FN_GAME_SERVICES_4B00, 0xFFFFFFFEu, 1, r, 0);
            } else {
                call1(FN_GAME_SERVICES_4AF8, 3);
                gdl_call_i4(FN_GAME_SERVICES_4B00, 0xFFFFFFFFu, 0xFFFFFFFFu, 0, 0);
            }
        } else {
            gdl_call_i4(FN_GAME_SERVICES_4B00, 0xFFFFFFFDu, 0xFFFFFFFDu, 0, 0);
        }
        I32(G_D268) = I32(G_PAUSED) == 0;
        call0(FN_GAME_SERVICES_4B08);
        draw_ticks = (int32_t)read_count();
        /* both test switches held: the operator menu */
        if (U32(G_GAME_STATE) != 0x8009 && I32(G_INPUT_MASK_BIT3) == 0 && !(I32(G_GAME_MODE) < 2) &&
            (U32(G_PLAYER_SWITCHES) & 0x600) == 0x600 && (U32(G_PLAYER_SWITCHES + 4) & 0x600) == 0x600) {
            call0(FN_WHITE_SCREEN_777C);
            {
                int32_t state = I32(G_GAME_STATE);
                I32(G_GAME_STATE) = 0x8009;
                I32(G_SAVED_GAME_STATE) = state;
            }
        }
        GameMiscPerFrame();
        if (F32(G_SLOW_FACTOR_PREV) < F32(G_SLOW_FACTOR) && U32(G_GAME_STATE) == 0x400F)
            call0(FN_SOUND_B0CC);
        if (U32(G_GAME_STATE) == 0x8006 || U32(G_GAME_STATE) == 0x8003)
            call1(FN_DEMO_PLAYBACK_STEP, 2);
        call1(FN_WORLD_TIMED_EFFECTS, 0);
        GameStateUpdate();
        {
            uint32_t state = U32(G_GAME_STATE);
            if (((state & 0x8000) == 0 && I32(G_BOSS_FIGHT) != 0) || state == 0x4012 || state == 0x400C || state == 0x4017) {
                if (BossCamUpdate() == 0)
                    call0(FN_CAMERA_UPDATE_ALL);
            } else if (I32(G_MOVIE_CAMERA) == 0) {
                I32(G_CAMERA_CF20) = 0;
                call0(FN_CAMERA_UPDATE_ALL);
            }
        }
        if (I32(G_INPUT_MASK_BIT3) == 0)
            call0(FN_HUD_AND_OVERLAY);
        if (U32(G_MAIN_OPTIONS) & 0x180) {
            /* a player holding switch 0x100 for more than 3 s with 2 pressed ends the game (character select 1) */
            float dt = F32(G_DT);
            for (int32_t i = 0; i < 4; i++) {
                gaddr held = G_HOLD_TIMES + (uint32_t)i * 4;
                gaddr sw = G_PLAYER_SWITCHES + (uint32_t)i * 4;
                if ((U32(sw) & 0x100) == 0) {
                    F32(held) = 0.0f;
                } else {
                    float t = F32(held) + dt;
                    F32(held) = t;
                    if (3.0f < t && (U32(sw) & 2))
                        I32(G_CHARACTER_SELECT) = 1;
                }
            }
        }
        call0(FN_MB_DEBUG_STATS);
        if (I32(G_INPUT_FLAG_CCE8) != 0) {
            if (I32(G_DEBUG_MENU) == 1)
                I32(G_DEBUG_MENU) = 2;
        } else if (I32(G_DEBUG_MENU) == 2) {
            I32(G_DEBUG_MENU) = 0;
        }
        if (I32(G_DEBUG_MENU) != 0 && (!(I32(G_GAME_MODE) < 2) || I32(G_INPUT_FLAG_CCE8) != 0))
            call1(FN_DEBUG_MENU, 0);
        call0(FN_MB_DRAW_FRAME); /* MBDrawFrame (bridged: its C version is not verified yet) */
        debug_menu_switches(frame);
        call0(FN_DEBUG_3680);
        /* level-up cheat: a player called UNT whose 0x220 bytes read "9", "16" with record +4 == 2 */
        {
            int32_t cheat = I32(G_LEVEL_CHEAT);
            if (cheat != 0 && (U32(G_MAIN_OPTIONS) & 0xC00000)) {
                if ((uint32_t)(cheat - 2) < 4) {
                    gaddr p = PLAYER(cheat - 2);
                    if (!(I32(p + 0x7A0) < 99)) {
                        I32(G_LEVEL_CHEAT) = 0;
                    } else {
                        PlayerLevelsAdd(cheat - 2, 1);
                        I16(p + 0x214) = 1;
                    }
                } else {
                    I32(G_LEVEL_CHEAT) = 0;
                    for (int32_t i = 0; i < 4; i++) {
                        gaddr p = PLAYER(i);
                        if (U16(p + 0x208) == 0x554E && I32(p + GM_PLR_STATE) == 1 && I8(p + 0x20A) == 'T' &&
                            I8(p + 0x220) == '9' && I32(p + 4) == 2 && (U32(p + 0x220) & 0xFFFF00u) == 0x313600u) {
                            I32(G_LEVEL_CHEAT) = i + 2;
                            break;
                        }
                    }
                }
            }
        }
        if (I32(G_MB_DEBUG_LEVEL) > 0) {
            call0(FN_MB_DEBUG_E8C0);
            if (I32(G_MB_DEBUG_LEVEL) > 0) {
                call0(FN_MB_DEBUG_0684);
                if (I32(G_MB_DEBUG_LEVEL) > 0)
                    call0(FN_MB_DEBUG_FBEC);
            }
        }
        draw_ticks = (int32_t)read_count() - draw_ticks;
        if ((U32(G_GAME_FLAGS) & 8) == 0) {
            VolumeButtons();
            call1(FN_SOUND_4C08, (uint32_t)draw_ticks);
        }
        /* wait for the Voodoo (at most 5 seconds), swap at the next vertical blank, keep the frame rate */
        wait_ticks = (int32_t)read_count();
        {
            uint32_t limit = U32(G_CPU_HZ) * 5;
            while ((int32_t)call0(FN_GR_BUFFER_NUM_PENDING) > 0) {
                if (limit < (read_count() - (uint32_t)wait_ticks) * 2) {
                    call1(FN_FATAL_ERROR, STR_3DFX_TIMEOUT);
                    break;
                }
                keep_alive();
            }
        }
        I32(G_SWAP_REQUEST) = I32(G_SWAP_DONE) + 1;
        while (I32(G_SWAP_REQUEST) != I32(G_SWAP_DONE))
            gdl_guest_idle();
        keep_alive();
        if (I32(G_VBL_AT_LAST_FRAME) < 0) {
            I32(G_FIELDS_THIS_FRAME) = 2;
        } else {
            int32_t last = I32(G_VBL_AT_LAST_FRAME), min = I32(G_MIN_FIELDS), fields;
            do {
                gdl_guest_idle();
                fields = I32(G_VBL_COUNT) - last;
                I32(G_FIELDS_THIS_FRAME) = fields;
            } while (fields < min);
            if (!(I32(G_FIELDS_THIS_FRAME) < 0x15))
                I32(G_FIELDS_THIS_FRAME) = 2;
        }
        {
            int32_t pos = I32(G_FIELD_HISTORY_POS);
            gaddr slot = G_FIELD_HISTORY + (uint32_t)pos * 4;
            I32(G_VBL_AT_LAST_FRAME) = I32(G_VBL_COUNT);
            I32(slot) = I32(G_FIELDS_THIS_FRAME);
            if (!(I32(G_FIELDS_THIS_FRAME) < 10))
                I32(slot) = 9;
            I32(G_FIELD_HISTORY_POS) += 1;
            if (!(I32(G_FIELD_HISTORY_POS) < 0x80))
                I32(G_FIELD_HISTORY_POS) = 0;
        }
        wait_ticks = (int32_t)read_count() - wait_ticks;
        frame_ticks = (int32_t)(read_count() - frame_start);
        if (!(0 < frame_ticks))
            frame_ticks = 1;
        gdl_guest_stack_restore(scratch);
    }
}

/* 0x80015D20  Start-up after the operating system: NVRAM flag, frame rate,
 * input (wait while paused), options (reset with the test switch held),
 * operator options from NVRAM (language, blood, timer, port map), the
 * renderer, screen size (512x384 high resolution, else 512x256 with the
 * low-resolution models), the vertical-blank handler, the disk, passwords,
 * high scores, audio and the attract; with debug flag 1 the test model
 * viewer instead.  Status lines on the boot screen; never returns
 * (GameMainLoop). */
void GameInit(void)
{
    GDL_SAVED_OWN(0x001F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(0x70);
    gaddr text = frame + 0x10; /* char[64] for the password lines */
    uint32_t line = 0;

    I32(G_INPUT_MASK_BIT3) = (int32_t)call0(FN_NVRAM_ABSENT);
    call2(FN_STATUS_LED, 0xB1, 1);
    SetFrameRate(0x1E);
    InputMovesReset();
    InputRead();
    if (I32(G_INPUT_MASK_BIT3) == 0) {
        do {
            uint32_t flags;
            InputRead();
            flags = U32(G_GAME_FLAGS);
            I32(G_PAUSED) = (int32_t)((flags >> 3) & 1);
            if (U32(G_GAME_FLAGS_RAW) & 0x10)
                I32(G_PAUSED) = 0;
            if ((flags & 4) == 0)
                keep_alive();
        } while (I32(G_PAUSED) != 0);
    }
    call2(FN_STATUS_LED, 0x98, 1);
    if (I32(G_INPUT_MASK_BIT3) == 0 && (U32(G_PLAYER_SWITCHES) & 0x400)) {
        GameOptionsReset();
        GameOptionsSave();
    }
    I32(G_NV_WORD_26) = (int32_t)call1(FN_NVRAM_READ, NV_WORD_26);
    U32(G_MAIN_OPTIONS) = call1(FN_NVRAM_READ, NV_LANGUAGE_ETC);
    {
        int32_t row = (int32_t)((U32(G_MAIN_OPTIONS) >> 18) & 7);
        I32(G_PORT_MAP_ROW) = row;
        if (row < 7) {
            call2(FN_NVRAM_WRITE, 6, U32(G_PORT_MAP_WORDS + (uint32_t)row * 4));
            call0(FN_IOASIC_1A30);
        }
    }
    call0(FN_INIT_73F0);
    HealthBuyReset();
    AnimSystemInit();
    call1(FN_SET_WHITE_TEXTURE, 0);
    HudRegisterTotal();
    StatReset();
    call1(FN_TIMEKEEPER_D808, 3);
    call0(FN_VIDEO_E48C);
    call0(FN_INIT_4464);
    call0(FN_INIT_5790);
    call1(FN_SET_WHITE_TEXTURE, 0);
    HudRegisterTotal();
    call2(FN_GAME_SERVICES_4998, 2, 0xFFFFFFFFu);
    call0(FN_MB_CORE_63AC);
    I32(G_LOWRES) = 0;
    if (I32(G_SYS_SWITCHES) < 0) {
        MBSetScreenSize(0x200, 0x180);
    } else {
        MBSetScreenSize(0x200, 0x100);
        I32(G_LOWRES) = 1;
    }
    AtreeSystemReset();
    call1(FN_SET_VBLANK_HANDLER, FN_VBLANK_ISR);
    call2(FN_STATUS_LED, 0xD0, 1);
    gdl_call_i4(FN_BOOT_LINE, 2, line++, STR_3DFX_INITIALIZED, 0x1000);
    call1(FN_BOOT_LINE_SHOW, 0);
    gdl_call_i4(FN_BOOT_LINE, 2, line, STR_INIT_DISK, 0x1000);
    call1(FN_BOOT_LINE_SHOW, 0);
    call0(FN_DISK_INIT_1FE0);
    gdl_call_i4(FN_BOOT_LINE, 2, line++, STR_INIT_DISK_DONE, 0x1000);
    call1(FN_BOOT_LINE_SHOW, 0);
    I32(G_CC2C) = 0;
    I32(G_TEXT_LANGUAGE_CBFC) = (int32_t)((U32(G_MAIN_OPTIONS) & 0x3800) >> 11);
    I32(G_PORT_MAP_CCA0) = I32(G_PORT_MAP_TABLE + (uint32_t)I32(G_PORT_MAP_ROW) * 4);
    if (call0(FN_IOASIC_1C5C) == 0)
        I32(G_CC2C) = (int32_t)(((U32(G_MAIN_OPTIONS) & 0x180) >> 7) * 500);
    if (I32(G_CC2C) == 0)
        I32(G_CC2C) = 99999;
    I32(G_NO_BLOOD) = (int32_t)((U32(G_MAIN_OPTIONS) & 0x40) >> 6);
    I32(G_PASSPORT_CC64) = (int32_t)((U32(G_MAIN_OPTIONS) >> 22) & 3);
    call0(FN_HISCORE_INIT);
    if (U32(G_MAIN_OPTIONS) & 0x2000000) {
        /* the operator asked for a password reset */
        gdl_call_i4(FN_BOOT_LINE, 2, line, STR_INIT_PASSWORDS, 0x1000);
        call1(FN_BOOT_LINE_SHOW, 0);
        call0(FN_PASSWORDS_7198);
        call1(FN_PASSWORDS_3F44, 0);
        gdl_call_i4(FN_BOOT_LINE, 2, line++, STR_INIT_PASSWORDS_DONE, 0x1000);
        call1(FN_BOOT_LINE_SHOW, 0);
        U32(G_MAIN_OPTIONS) &= 0xFDFFFFFFu;
        call2(FN_NVRAM_WRITE, NV_LANGUAGE_ETC, U32(G_MAIN_OPTIONS));
    } else if (call1(FN_PASSPORT_386C, 2) == 0) {
        int32_t recovered;
        gdl_call_i4(FN_BOOT_LINE, 2, line, STR_RESTORING_PASSWORDS, 0x1000);
        call1(FN_BOOT_LINE_SHOW, 0);
        recovered = (int32_t)call0(FN_PASSWORDS_6FF0);
        if (recovered < 0) {
            line++;
            gdl_call_i4(FN_SPRINTF, text, STR_BAD_PASSWORDS, 0, 0);
            gdl_call_i4(FN_BOOT_LINE, 2, line++, text, 0x1000);
            call1(FN_BOOT_LINE_SHOW, 0);
            gdl_call_i4(FN_BOOT_LINE, 2, line, STR_INIT_PASSWORDS, 0x1000);
            call1(FN_BOOT_LINE_SHOW, 0);
            call0(FN_PASSWORDS_7198);
            call1(FN_PASSWORDS_3F44, 1);
            gdl_call_i4(FN_BOOT_LINE, 2, line++, STR_INIT_PASSWORDS_DONE, 0x1000);
        } else {
            gdl_call_i4(FN_SPRINTF, text, STR_RECOVERED_PASSWORDS, (uint32_t)recovered, 0);
            gdl_call_i4(FN_BOOT_LINE, 2, line++, text, 0x1000);
        }
        call1(FN_BOOT_LINE_SHOW, 0);
    }
    call2(FN_STATUS_LED, 0xBC, 1);
    call1(FN_GAME_DEBUG_A598, 1);
    I32(G_GAME_STATE) = 0x8002;
    GameOptionsLoad();
    I32(G_TO_ATTRACT) = 0;
    I32(G_EXTRA_PLAYERS) = 0;
    I32(G_PACE_RATE_CCA4) = 0;
    I32(G_PACE_HPS) = 0;
    I16(G_DEMO_PLAYERS) = 0;
    I32(G_DEMO_LEVEL) = -1;
    call0(FN_DEMO_RECORD_1698);
    I32(G_HUD_VISIBLE) = 0;
    I32(G_START_AF40) = 0;
    I32(G_START_AF44) = 0;
    I16(G_CCC4) = 0;
    for (int32_t i = 3; i >= 0; i--)
        I32(PLAYER(i) + 0x758) = 0; /* health */
    I32(G_CBBC) = 0;
    I32(G_CBE4) = 0;
    call0(FN_ATTRACT_INIT_0CC4);
    gdl_call_i4(FN_BOOT_LINE, 2, line, STR_INIT_AUDIO, 0x1000);
    call1(FN_BOOT_LINE_SHOW, 0);
    call0(FN_AUDIO_INIT_4B00);
    while (call1(FN_AUDIO_WAIT_LOAD, 1) != 0)
        ;
    gdl_call_i4(FN_BOOT_LINE, 2, line++, STR_INIT_AUDIO_DONE, 0x1000);
    call1(FN_BOOT_LINE_SHOW, 0);
    gdl_call_i4(FN_BOOT_LINE, 2, line, STR_LOADING_GAME, 0x1000);
    call1(FN_BOOT_LINE_SHOW, 0);
    call1(FN_TIMEKEEPER_D808, 0);
    call1(FN_ATTRACT_START, 0x8000);
    InputRead();
    if (U32(G_GAME_FLAGS) & 1) {
        /* debug flag 1: the model viewer with the test level */
        AtreeSystemReset();
        MBModelsReset();
        call0(FN_WORLD_DATA_OPEN);
        MBOX_LoadModelNew(I32(G_LOWRES) != 0 ? STR_STATIC_LR : STR_STATIC);
        if (call2(FN_FILE_EXISTS, STR_TEST, STR_WORLDS_ROM) != 0)
            gdl_call_i4(FN_WORLD_B14, STR_TEST, 1, 0xFFFFFFFFu, 0);
        else
            MBOX_LoadModelNew(STR_TEST);
        gdl_call_i4(FN_ATREE_FILE_LOAD, STR_MONSTERS_TRO, frame + 0x50, 1, 0xFFFFFFFFu);
        RTMovieLoad(0, STR_RTMOVIES_TEST);
        MBInitTree(0x1F4, 0x1388);
        TextInit();
        call0(FN_WHITE_SCREEN_777C);
        {
            int32_t state = I32(G_GAME_STATE);
            I32(G_GAME_STATE) = 0x8009;
            I32(G_SAVED_GAME_STATE) = state;
        }
    } else {
        call0(FN_WORLD_DATA_OPEN);
        I32(G_OPT_START_LEVEL) = (int32_t)call2(FN_WORLD_FIRST_VALID, U32(G_OPT_START_LEVEL), 1);
    }
    I32(G_CREDITS_PER_COIN_CBDC) = (int32_t)(U32(G_MAIN_OPTIONS) & 7) + 1;
    call1(FN_MISSILES_D74C, 0);
    call2(FN_STATUS_LED, 0xF9, 1);
    GameMainLoop();
    gdl_guest_frame_release();
}
