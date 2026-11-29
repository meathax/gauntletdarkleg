/* Module "pickups_hud" (0x80019B5C .. 0x8001A6C4): pick-up pop-ups of the
 * HUD, HUD visibility, the HUD player number and player statistics/slot
 * helpers.  See pickups_hud.h. */
#include "gdl_fp.h"
#include <xmmintrin.h>
#include "game/world.h" /* world module called as C (harness owner round 5) */
#include "pickups_hud.h"
#include "engine/mb_tree.h"
#include "os/gdl_os.h"
#include "ui/text.h"

#define POPUP(i) GPTR(PickupPopup, G_PICKUP_POPUPS + (uint32_t)(i) * 0x20u)
#define BLIT(a) GPTR(MBBlit, a)

static float from_bits(uint32_t u) { return gdl_bits_float(u); }

/* 0x80019B5C  Register the "TOTAL" value with the (empty, compiled-out)
 * debug registration routine. */
void HudRegisterTotal(void)
{
    gdl_call_i4(FN_DEBUG_REGISTER, G_TOTAL_VALUE, STR_TOTAL, G_TOTAL_AREA, 0x4C);
}

/* 0x80019B90  Attach a player to the floor (unless its flag 0x20 at +0x8FE
 * is set) and, when `offset` is non-zero, apply the floor offset too. */
void PlayerFloorAttach(gaddr player, int32_t offset)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    if ((GVAR(uint16_t, player + PLR_FLAGS_8FE) & 0x20) != 0)
        return;
    WorldAttachToNode(player + PLR_NODE);
    if (offset != 0)
        gdl_call_i4(FN_FLOOR_OFFSET, player + PLR_NODE, player + PLR_FLOOR_B, player + PLR_FLOOR_A, 0);
}

/* 0x80019BF0  Push the first of the player's particle systems +0x628,
 * +0x624, +0x62C that exists onto the particle-system stack (PlayerLoad). */
void PlayerPsysPushFirst(gaddr player)
{
    gaddr psys = GVAR(gaddr, player + PLR_PSYS_A);

    if (psys == 0) {
        psys = GVAR(gaddr, player + PLR_PSYS_B);
        if (psys == 0) {
            psys = GVAR(gaddr, player + PLR_PSYS_C);
            if (psys == 0)
                return;
        }
    }
    gdl_call_i4(FN_PSYS_STACK, psys, 0, 0, 0);
}

/* 0x80019C34  Remove the player's three particle systems from the stack
 * (PlayerUnload). */
void PlayerPsysRemoveAll(gaddr player)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    if (GVAR(gaddr, player + PLR_PSYS_A) != 0)
        gdl_call_i4(FN_PSYS_STACK, GVAR(gaddr, player + PLR_PSYS_A), 1, 0, 0);
    if (GVAR(gaddr, player + PLR_PSYS_B) != 0)
        gdl_call_i4(FN_PSYS_STACK, GVAR(gaddr, player + PLR_PSYS_B), 1, 0, 0);
    if (GVAR(gaddr, player + PLR_PSYS_C) != 0)
        gdl_call_i4(FN_PSYS_STACK, GVAR(gaddr, player + PLR_PSYS_C), 1, 0, 0);
}

/* 0x80019C90  Make every pop-up slot idle and free its blits (label, icon,
 * extra, in that order). */
void PickupPopupsReset(void)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    int32_t i;

    for (i = 0; i < PICKUP_POPUP_COUNT; i++) {
        PickupPopup *p = POPUP(i);

        p->state = PICKUP_POPUP_IDLE;
        if (p->label != 0) {
            MBFreeBlit(p->label);
            p->label = 0;
        }
        if (p->icon != 0) {
            MBFreeBlit(p->icon);
            p->icon = 0;
        }
        if (p->extra != 0) {
            MBFreeBlit(p->extra);
            p->extra = 0;
        }
    }
}

/* 0x80019D28  Start a pop-up for a pick-up of `type` (1..9) in the first
 * idle slot.  Nothing happens when every slot is busy or the type is out of
 * range. */
void PickupPopupAdd(int32_t player, uint32_t type, int32_t amount)
{
    int32_t i;
    PickupPopup *p = POPUP(0);

    for (i = 0; i < PICKUP_POPUP_COUNT; i++) {
        p = POPUP(i);
        if (p->state == PICKUP_POPUP_IDLE)
            break;
    }
    if (i < PICKUP_POPUP_COUNT && type < PICKUP_TYPE_LAST + 1 && type != 0) {
        p->state = PICKUP_POPUP_CREATE;
        p->player = player;
        p->type = (int32_t)type;
        p->amount = amount;
        p->timer = 0;
    }
}

/* Make a slot idle and free its blits: icon, extra, label. */
static void popup_free_blits(PickupPopup *p)
{
    gaddr icon = p->icon;

    p->state = PICKUP_POPUP_IDLE;
    if (icon != 0) {
        MBFreeBlit(icon);
        p->icon = 0;
    }
    if (p->extra != 0) {
        MBFreeBlit(p->extra);
        p->extra = 0;
    }
    if (p->label != 0) {
        MBFreeBlit(p->label);
        p->label = 0;
    }
}

/* 0x80019D88  Drop every pop-up of a player. */
void PickupPopupsClearPlayer(int32_t player)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    int32_t i;

    for (i = 0; i < PICKUP_POPUP_COUNT; i++) {
        PickupPopup *p = POPUP(i);

        if (p->player == player)
            popup_free_blits(p);
    }
}

/* 0x80019E24 (no callers in the executable)  -1 when a pop-up of the player
 * is not idle, else 0. */
int32_t PickupPopupBusy(int32_t player)
{
    int32_t i;

    for (i = 0; i < PICKUP_POPUP_COUNT; i++) {
        const PickupPopup *p = POPUP(i);

        if (p->player == player && p->state != PICKUP_POPUP_IDLE)
            return -1;
    }
    return 0;
}

/* Move the three blits of a pop-up vertically by `fields` lines (the y of
 * the icon and the extra blit with one read of the field count, the label
 * with a second). */
static void popup_move(PickupPopup *p, int32_t sign)
{
    uint16_t fields = GVAR(uint16_t, G_FIELDS_THIS_FRAME);
    MBBlit *b = BLIT(p->icon);

    b->y = (int16_t)(b->y + sign * fields);
    if (p->extra != 0) {
        b = BLIT(p->extra);
        b->y = (int16_t)(b->y + sign * fields);
    }
    b = BLIT(p->label);
    fields = GVAR(uint16_t, G_FIELDS_THIS_FRAME);
    b->y = (int16_t)(b->y + sign * fields);
}

/* 0x80019E64  Per-frame update of the pick-up pop-ups.  CREATE makes the
 * player-coloured icon "S3_W<colour>" and the label blit at the player's
 * column, the label at line 400; RISE moves them up by the fields of the
 * frame until the label is at line 320 or above, then places them at
 * 304/320/320 and waits 90 fields (HOLD); SINK moves them down until the
 * label is at line 384 or below and frees them.
 * Original bug kept: a slot in CREATE with a type outside 1..9 is made idle
 * and the remaining slots are not updated this frame. */
void PickupPopupsUpdate(void)
{
    GDL_SAVED_OWN(0x00FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(0x58);
    gaddr buf = frame + 0x10; /* the original's 0x40-byte local name buffer */
    int32_t i;

    for (i = 0; i < PICKUP_POPUP_COUNT; i++) {
        PickupPopup *p = POPUP(i);
        int32_t state = p->state;
        int32_t player = p->player;

        switch (state) {
        case PICKUP_POPUP_CREATE: {
            int32_t x = GVAR(uint16_t, G_POPUP_COLUMN_X + (uint32_t)player * 2u) - 8;
            gaddr colour = GVAR(gaddr, G_PLAYER_COLOUR_NAMES + (uint32_t)player * 4u);
            gaddr label_name;
            gaddr icon;

            switch (p->type) {
            case PICKUP_TYPE_GOLD: label_name = STR_GOLD; break;
            case PICKUP_TYPE_KEY: label_name = STR_KEY; break;
            case PICKUP_TYPE_FOOD: label_name = 0; break; /* chosen below from the amount */
            case PICKUP_TYPE_MAGIC: label_name = STR_MAGIC; break;
            case 5: case 6: case 7: case 8: case 9: label_name = STR_SPECIALS; break;
            default:
                p->state = PICKUP_POPUP_IDLE;
                gdl_guest_frame_release();
                return;
            }
            gdl_call_i4(FN_SPRINTF_PH, buf, STR_S3_W_FMT, colour, 0);
            icon = MBAddBlitByName(buf, (int16_t)x, 0);
            if (label_name == 0)
                label_name = p->amount < 0 ? STR_POISN_FOOD : STR_FOOD;
            p->icon = icon;
            p->label = MBAddBlitByName(label_name, (int16_t)x, 0);
            BLIT(p->label)->y = 400;
            p->state = p->state + 1;
            break;
        }
        case PICKUP_POPUP_RISE:
            popup_move(p, -1);
            if (BLIT(p->label)->y < 0x141) {
                BLIT(p->icon)->y = 0x130;
                if (p->extra != 0)
                    BLIT(p->extra)->y = 0x140;
                BLIT(p->label)->y = 0x140;
                p->timer = 90;
                p->state = p->state + 1;
            }
            break;
        case PICKUP_POPUP_HOLD:
        {
            int32_t timer = p->timer - GVAR(int32_t, G_FIELDS_THIS_FRAME);

            p->timer = timer;
            if (timer <= 0)
                p->state = p->state + 1;
            break;
        }
        case PICKUP_POPUP_SINK:
            popup_move(p, 1);
            if (BLIT(p->label)->y > 0x17F)
                popup_free_blits(p);
            break;
        case PICKUP_POPUP_FREE:
            popup_free_blits(p);
            break;
        default:
            break;
        }
    }
    gdl_guest_frame_release();
}

/* 0x8001A1D8  Print a number for a player on the HUD: right-aligned at the
 * player's column, line 290, font 6, red, scale 0.6. */
void HudDrawPlayerNumber(int32_t player, int32_t value)
{
    gaddr frame = gdl_guest_frame(0x28);
    int32_t x = -(int32_t)GVAR(uint16_t, G_HUD_NUMBER_X + (uint32_t)player * 2u);
    float scale = from_bits(0x3F19999Au); /* 0.6 */

    /* the argument area of TextPrintfScaled: scale, format, then the printf argument */
    GVAR(uint32_t, frame + 0x10) = gdl_fbits(scale);
    GVAR(gaddr, frame + 0x14) = STR_PCT_D;
    GVAR(int32_t, frame + 0x18) = value;
    TextPrintfScaled(x, 0x122, 6, 0xFF0000u, scale, STR_PCT_D);
    gdl_guest_frame_release();
}

/* 0x8001A234  Show (visible != 0: transparency 0xFF) or hide (0) every HUD
 * blit, and remember the setting. */
void HudSetVisible(int32_t visible)
{
    static const uint32_t rows_e[] = { 0, 1, 2, 3, 4, 5, 6, 7, 9, 10 };
    uint8_t alpha = visible != 0 ? 0xFF : 0x00;
    int32_t p, i;

#define SET_ALPHA(addr) do { gaddr b_ = GVAR(gaddr, addr); if (b_ != 0) BLIT(b_)->transparency = alpha; } while (0)
    for (p = 0; p < 4; p++) {
        for (i = 0; i < 7; i++)
            SET_ALPHA(G_HUD_BLITS_A + (uint32_t)(p * 7 + i) * 4u);
        for (i = 0; i < 12; i++)
            SET_ALPHA(G_HUD_BLITS_B + (uint32_t)(p * 12 + i) * 4u);
        for (i = 0; i < 8; i++)
            SET_ALPHA(G_HUD_BLITS_C + (uint32_t)(p * 8 + i) * 4u);
        for (i = 0; i < 4; i++)
            SET_ALPHA(G_HUD_BLITS_D + (uint32_t)(p * 4 + i) * 4u);
        for (i = 0; i < 10; i++)
            SET_ALPHA(G_HUD_BLITS_E + rows_e[i] * 0x10u + (uint32_t)p * 4u);
    }
    for (i = 0; i < 2; i++)
        SET_ALPHA(G_HUD_BLITS_F + (uint32_t)i * 4u);
#undef SET_ALPHA
    GVAR(int32_t, G_HUD_VISIBLE) = visible;
}

/* Add `delta` to a statistic of a player and keep it within the limits of
 * the player's character. */
static void stat_add(gaddr player, uint32_t field, uint32_t min_off, uint32_t max_off, int32_t delta)
{
    float add = (float)delta;
    float v = GVAR(float, player + field) + add;
    gaddr chr = GVAR(gaddr, G_PLAYER_DATA + (uint32_t)GVAR(int32_t, player + PLR_NUMBER) * 4u);
    float lo = GVAR(float, chr + min_off);
    float r;

    if (v < lo) {
        r = lo;
    } else {
        float hi = GVAR(float, chr + max_off);
        r = v <= hi ? v : hi;
    }
    GVAR(float, player + field) = r;
}

/* 0x8001A448  Statistic +0xD4 (limits +0x24/+0x28 of the character data). */
void PlayerStatAddD4(gaddr player, int32_t delta) { stat_add(player, PLR_STATS + 0x0, CHR_STAT_D4_MIN, CHR_STAT_D4_MAX, delta); }
/* 0x8001A494  Statistic +0xD8 (limits +0x34/+0x38). */
void PlayerStatAddD8(gaddr player, int32_t delta) { stat_add(player, PLR_STATS + 0x4, CHR_STAT_D8_MIN, CHR_STAT_D8_MAX, delta); }
/* 0x8001A4E0  Statistic +0xDC (limits +0x3C/+0x40). */
void PlayerStatAddDC(gaddr player, int32_t delta) { stat_add(player, PLR_STATS + 0x8, CHR_STAT_DC_MIN, CHR_STAT_DC_MAX, delta); }
/* 0x8001A52C  Statistic +0xE0 (limits +0x2C/+0x30). */
void PlayerStatAddE0(gaddr player, int32_t delta) { stat_add(player, PLR_STATS + 0xC, CHR_STAT_E0_MIN, CHR_STAT_E0_MAX, delta); }

/* The four StatScale routines share one body (11 instructions each, at 0x2C intervals):
 *     LUI v1,0x8015; ADDIU v0,v1,range; LWC1 f0,4(v0) (hi); LWC1 f2,range(v1) (lo); LUI/ORI at,0.001; MTC1 at,f1
 *     +0x1C SUB.S f0,f0,f2      span = hi - lo
 *     +0x20 MUL.S f12,f12,f1    stat * 0.001
 *     +0x28 MADD.S f0,f2,f12,f0 (stat * 0.001) * span + lo, product rounded first (not fused), in the JR delay slot
 * Each FP instruction is reported at its raw PC with the causes the host raised for exactly that operation (the
 * precise FP contract).  An instruction whose cause is enabled traps before it writes its result, so the registers
 * the original holds at that PC are published first (and also at the return, where callers may see them). */
typedef struct StatScaleBank {
    gaddr range;              /* V0 */
    uint32_t f0, f1, f2, f12; /* single-precision words of the FPRs the routine writes */
} StatScaleBank;

static void stat_scale_publish(const StatScaleBank *b)
{
    static const uint32_t regs[4] = { 0u, 1u, 2u, 12u };
    const uint32_t words[4] = { b->f0, b->f1, b->f2, b->f12 };

    gdl_guest_gpr_out_set(1u, 0x3A83126Fu);                               /* AT: LUI/ORI 0.001 */
    gdl_guest_gpr_out_set(2u, (uint64_t)(int64_t)(int32_t)b->range);      /* V0 */
    gdl_guest_gpr_out_set(3u, (uint64_t)(int64_t)(int32_t)0x80150000u);   /* V1 */
    const int fr1 = (gdl_guest_cp0_read32(12u) & 0x04000000u) != 0;  /* odd FPRs are separate lanes only with FR=1 */
    for (unsigned i = 0; i < 4u; ++i)   /* LWC1/MTC1 and single results replace the low word only */
        if (fr1 || !(regs[i] & 1u))
            gdl_guest_fpr_out_set(regs[i], (gdl_guest_fpr_read64(regs[i]) & UINT64_C(0xFFFFFFFF00000000)) | words[i]);
}

/* FCR31 enables (V 11, Z 10, O 9, U 8, I 7) as GDL_FP_* cause bits */
static uint32_t stat_scale_enabled_causes(void)
{
    const uint32_t e = gdl_guest_fcr31_read32();
    return (((e >> 11) & 1u) ? GDL_FP_INVALID : 0u) | (((e >> 10) & 1u) ? GDL_FP_DIVZERO : 0u) |
           (((e >> 9) & 1u) ? GDL_FP_OVERFLOW : 0u) | (((e >> 8) & 1u) ? GDL_FP_UNDERFLOW : 0u) |
           (((e >> 7) & 1u) ? GDL_FP_INEXACT : 0u);
}

/* host operations, out of line so that the exception flags belong to one operation */
__attribute__((noinline)) static float stat_scale_sub(float a, float b) { return a - b; }
__attribute__((noinline)) static float stat_scale_mul(float a, float b) { return a * b; }
__attribute__((noinline)) static float stat_scale_add(float a, float b) { return a + b; }

/* run op(a, b) collecting the host exception flags it raised into *causes */
static float stat_scale_op(float (*op)(float, float), float a, float b, uint32_t *causes)
{
    const unsigned before = _mm_getcsr();
    _mm_setcsr(before & ~0x3Fu);
    const float v = op(a, b);
    const unsigned flags = _mm_getcsr() & 0x3Fu;
    _mm_setcsr(before);
    *causes |= ((flags & 0x01u) ? GDL_FP_INVALID : 0u) | ((flags & 0x04u) ? GDL_FP_DIVZERO : 0u) |
               ((flags & 0x08u) ? GDL_FP_OVERFLOW : 0u) | ((flags & 0x10u) ? GDL_FP_UNDERFLOW : 0u) |
               ((flags & 0x20u) ? GDL_FP_INEXACT : 0u);
    return v;
}

/* report one FP instruction; a trapping one never returns, after the bank it sees is published */
static void stat_scale_report(const StatScaleBank *b, uint32_t causes, uint32_t pc)
{
    if ((causes & stat_scale_enabled_causes()) != 0u)
        stat_scale_publish(b);
    gdl_guest_fp_instruction(causes, pc);
}

/* Map a statistic (0..1000) linearly onto range k of G_STAT_SCALE_RANGES: lo + (stat * 0.001) * (hi - lo).
 * fn is the routine's own address (the raw PCs of its FP instructions follow from it). */
static float stat_scale(uint32_t k, float stat, gaddr fn)
{
    StatScaleBank b;
    uint32_t causes;

    b.range = G_STAT_SCALE_RANGES + k * 8u;
    b.f0 = GVAR(uint32_t, b.range + 4u);  /* hi */
    b.f2 = GVAR(uint32_t, b.range);       /* lo */
    b.f1 = 0x3A83126Fu;                   /* 0.001 */
    b.f12 = gdl_fbits(stat);

    causes = 0u;
    const float span = stat_scale_op(stat_scale_sub, from_bits(b.f0), from_bits(b.f2), &causes);
    stat_scale_report(&b, causes, fn + 0x1Cu);
    b.f0 = gdl_fbits(span);

    causes = 0u;
    const float scaled = stat_scale_op(stat_scale_mul, stat, from_bits(b.f1), &causes);
    stat_scale_report(&b, causes, fn + 0x20u);
    b.f12 = gdl_fbits(scaled);

    causes = 0u;
    const float product = stat_scale_op(stat_scale_mul, scaled, span, &causes);
    const float result = stat_scale_op(stat_scale_add, product, from_bits(b.f2), &causes);
    stat_scale_report(&b, causes, fn + 0x28u);
    b.f0 = gdl_fbits(result);

    stat_scale_publish(&b);
    return result;
}

/* 0x8001A578  Range 0: 5 .. 20. */
float StatScale0(float stat) { return stat_scale(0, stat, 0x8001A578u); }
/* 0x8001A5A4  Range 1: 0 .. 5. */
float StatScale1(float stat) { return stat_scale(1, stat, 0x8001A5A4u); }
/* 0x8001A5D0  Range 2: 8 .. 48. */
float StatScale2(float stat) { return stat_scale(2, stat, 0x8001A5D0u); }
/* 0x8001A5FC  Range 3: 7.5 .. 12.5. */
float StatScale3(float stat) { return stat_scale(3, stat, 0x8001A5FCu); }

/* 0x8001A628  Empty the player's ten inventory slots and clear +0x1A8 and
 * +0xFC. */
void PlayerSlotsClear(gaddr player)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    int32_t i;

    for (i = 0; i < PLAYER_SLOT_COUNT; i++)
        OsMemset(GPTR(void, player + PLR_SLOTS + (uint32_t)i * 0x10u), 0, 0x10);
    GVAR(int32_t, player + PLR_SLOT_1A8) = 0;
    GVAR(int32_t, player + PLR_SLOT_FC) = 0;
}

/* 0x8001A688  Empty every inventory slot of kind 9 that has flag 0x8. */
void PlayerSlotsDropKind9(gaddr player)
{
    int32_t i;

    for (i = 0; i < PLAYER_SLOT_COUNT; i++) {
        PlayerSlot *s = GPTR(PlayerSlot, player + PLR_SLOTS + (uint32_t)i * 0x10u);

        if (s->kind == 9 && (s->flags & 0x8) != 0)
            s->amount = 0.0f; /* stored as the integer 0 (sw zero): the same bits */
    }
}
