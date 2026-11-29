/* Module "character_select", between-level shop (wave 1c): the per-frame update of one player's shop menu
 * (0x80088848).  See character_select.h. */
#include "gdl_fp.h"
#include "character_select.h"
#include "game/player.h"

#define I32(a) GVAR(int32_t, a)
#define U32(a) GVAR(uint32_t, a)
#define PLAYER_AT(i) ((gaddr)(G_PLAYERS + (uint32_t)(i) * PLAYER_STRIDE))
#define REC(r) GPTR(Player, r)
#define PRICE(k) I32(CS_SHOP_PRICES + (uint32_t)(k) * 4u)
#define OUT(player, k) I32(CS_SHOP_OUT + (uint32_t)(player) * CS_SHOP_BLITS_STRIDE + (uint32_t)(k) * 4u)
#define BLIT(player, e) U32(CS_SHOP_BLITS + (uint32_t)(player) * CS_SHOP_BLITS_STRIDE + (uint32_t)(e) * 4u)

/* PlayerPowerAdd(rec, kind, time, flags, scale) as guest code: the time travels in a2 and the scale is the
 * stack word (the buy cases of the shop pass exact bit patterns) */
static void power_add(gaddr rec, int32_t kind, uint32_t time_bits, uint32_t flags, uint32_t scale_bits)
{
    gdl_guest_regs r = { { 0 } };

    r.a[0] = rec;
    r.a[1] = (uint32_t)kind;
    r.a[2] = time_bits;
    r.a[3] = flags;
    r.stack[0] = scale_bits;
    r.stack_words = 1;
    gdl_guest_call(FN_CS_POWER_ADD, &r);
}

/* 0x80088848  One frame of the shop menu of `player`.  The menu keeps the selected item (record +0x948), the first
 * item shown (CS_SHOP_TOP) and the selected row (CS_SHOP_ROW = item - top), and a scroll animation state
 * (CS_SHOP_SCROLL) while it moves; the input is read only while it is still.
 * Input (CS_SHOP_BUTTONS): bit 8 moves the selection down, bit 2 up (wrapping through the 0 item "done" and
 * ShopCountAffordable), skipping items the player cannot pay for or that are unavailable (CS_SHOP_OUT), with the
 * click sound (once); bits 0xE00 buy the selected item: 1 and 3 raise a limited count (CS_SHOP_STAT_A / _B, item 3
 * records the buyer), 5..8 add to the four statistics, 2, 4 and 9..16 add a timed power-up, 17 sets the record's
 * word +0x7B8 once; item 0 (and any above 0x11) leaves the shop (result 1).  A purchase takes its price from the
 * gold (record +0x7B0), counts and sounds (item 0 excepted), then the unavailable items are refreshed, the item
 * flashes, the selection steps back to an affordable one and the plain blits of the items from the next one on that
 * can no longer be bought are dimmed (alpha 0xA0); an unaffordable press plays the no-credit sound.  Finally
 * the list scrolls (ShopScroll, to CS_SHOP_TOP: at once after a wrap) and the flash timers run (ShopFlash).
 * Returns 1 when the player chose to leave. */
int32_t ShopPlayerUpdate(int32_t player)
{
    GDL_SAVED_OWN(0x40FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 fp (saved_width_own.py) */
    gaddr rec = PLAYER_AT(player);
    gaddr p4 = (uint32_t)player * 4u;
    gaddr row = CS_SHOP_ROW + p4, top = CS_SHOP_TOP + p4, scroll = CS_SHOP_SCROLL + p4;
    gaddr afford = CS_SHOP_AFFORD + p4, buttons = CS_SHOP_BUTTONS + p4;
    int32_t result = 0, moved = 0, bought = 0, clicked = 0, price = 0;

    gdl_guest_frame(0x48);
    I32(row) = I32(rec + 0x948) - I32(top);
    if (I32(scroll) == 0) {
        for (;;) {
            if ((U32(buttons) & 8) != 0) {
                if (!clicked) {
                    gdl_call_i4(FN_CS_SHOP_CLICK, (uint32_t)player, 0, 0, 0);
                    clicked = 1;
                }
                I32(rec + 0x948) = I32(rec + 0x948) + 1;
                if (!(I32(rec + 0x948) < I32(afford))) {
                    moved = 1;
                    I32(rec + 0x948) = 0;
                    I32(row) = 0;
                    I32(top) = 0;
                }
            }
            if ((U32(buttons) & 2) != 0) {
                if (!clicked) {
                    gdl_call_i4(FN_CS_SHOP_CLICK, (uint32_t)player, 1, 0, 0);
                    clicked = 1;
                }
                I32(rec + 0x948) = I32(rec + 0x948) - 1;
                if (I32(rec + 0x948) < 0) {
                    int32_t last, first;

                    gdl_call_i4(FN_CS_SHOP_COUNT, (uint32_t)player, 0, 0, 0);
                    last = I32(afford) - 1;
                    first = I32(afford) - 7;
                    I32(rec + 0x948) = last;
                    I32(row) = last;
                    I32(top) = first;
                    if (first < 0) {
                        I32(row) = I32(row) - first;
                        I32(top) = 0;
                    }
                    moved = 1;
                }
            }
            price = PRICE(I32(rec + 0x948));
            if (I32(rec + 0x7B0) < price || OUT(player, I32(rec + 0x948)) != 0)
                continue;
            break;
        }
        if ((U32(buttons) & 0xE00) != 0) {
            if (I32(rec + 0x7B0) < PRICE(I32(rec + 0x948))) {
                gdl_call_i4(FN_CS_NO_CREDIT_SOUND, 0, 0, 0, 0);
            } else {
                int32_t item = I32(rec + 0x948);

                switch ((uint32_t)item < 0x12u ? item : 0) {
                default:
                case 0:
                    result = 1;
                    bought = 1;
                    break;
                case 1:
                    if (I32(rec + 0x774) < I32(CS_SHOP_STAT_A)) {
                        I32(rec + 0x774) = I32(rec + 0x774) + 1;
                        bought = 1;
                    }
                    break;
                case 2:
                    bought = 1;
                    power_add(rec, 5, 0, 0x200000, 0x42B40000u);
                    break;
                case 3: {
                    int32_t n = I32(rec + 0x778);

                    if (n < I32(CS_SHOP_STAT_B)) {
                        bought = 1;
                        I32(rec + 0x77C + (uint32_t)n * 4u) = player + 1;
                        I32(rec + 0x778) = n + 1;
                    }
                    break;
                }
                case 4:
                    bought = 1;
                    power_add(rec, 9, 0, 0x100, 0x41F00000u);
                    break;
                case 5:
                    gdl_call_i4(FN_CS_STAT_ADD_D4, rec, 5, 0, 0);
                    bought = 1;
                    break;
                case 6:
                    gdl_call_i4(FN_CS_STAT_ADD_E0, rec, 5, 0, 0);
                    bought = 1;
                    break;
                case 7:
                    gdl_call_i4(FN_CS_STAT_ADD_D8, rec, 5, 0, 0);
                    bought = 1;
                    break;
                case 8:
                    gdl_call_i4(FN_CS_STAT_ADD_DC, rec, 5, 0, 0);
                    bought = 1;
                    break;
                case 9:
                    bought = 1;
                    power_add(rec, 6, 0, 0x20000, 0x41F00000u);
                    break;
                case 10:
                    bought = 1;
                    power_add(rec, 9, 0, 0x80, 0x42340000u);
                    break;
                case 11:
                    bought = 1;
                    power_add(rec, 5, 0, 0x20000000, 0x41F00000u);
                    break;
                case 12:
                    bought = 1;
                    power_add(rec, 5, 0, 0x80000, 0x42340000u);
                    break;
                case 13:
                    bought = 1;
                    power_add(rec, 5, 0x40400000u, 0x10000000, 0xBF800000u);
                    break;
                case 14:
                    bought = 1;
                    power_add(rec, 6, 0, 0x400000, 0x41700000u);
                    break;
                case 15:
                    bought = 1;
                    power_add(rec, 6, 0, 0x200000, 0x41700000u);
                    break;
                case 16:
                    bought = 1;
                    power_add(rec, 6, 0, 0x110000, 0x41A00000u);
                    break;
                case 17:
                    if (I32(rec + 0x7B8) == 0) {
                        I32(rec + 0x7B8) = -1;
                        bought = 1;
                    }
                    break;
                }
                if (bought) {
                    int32_t cursor = I32(rec + 0x948);

                    I32(rec + 0x7B0) = I32(rec + 0x7B0) - price;
                    if (cursor != 0) {
                        I32(CS_SHOP_BOUGHT + p4) = I32(CS_SHOP_BOUGHT + p4) + 1;
                        gdl_call_i4(FN_CS_SOUND_B64C, (uint32_t)player, 0, 0, 0);
                        gdl_call_i4(FN_CS_SHOP_8001B554, rec, 0, 0, 0);
                    }
                } else {
                    gdl_call_i4(FN_CS_NO_CREDIT_SOUND, 0, 0, 0, 0);
                }
            }
        }
    }
    if (bought) {
        int32_t k;

        gdl_call_i4(FN_CS_SHOP_ITEMS_UNAVAIL, (uint32_t)player, 0, 0, 0);
        I32(CS_SHOP_FLASH + (uint32_t)player * CS_SHOP_BLITS_STRIDE + (uint32_t)I32(rec + 0x948) * 4u) = 8;
        while (I32(rec + 0x7B0) < PRICE(I32(rec + 0x948)) || OUT(player, I32(rec + 0x948)) != 0)
            I32(rec + 0x948) = I32(rec + 0x948) - 1;
        if (I32(rec + 0x948) < I32(top)) {
            I32(top) = I32(rec + 0x948);
            gdl_call_i4(FN_CS_SHOP_COUNT, (uint32_t)player, 0, 0, 0);
            moved = 1;
        }
        k = I32(rec + 0x948) + 1;
        for (; BLIT(player, 2 * k + 8) != 0; k++) {
            if (OUT(player, k) != 0 || I32(rec + 0x7B0) < PRICE(k))
                GPTR(uint8_t, BLIT(player, 2 * k + 9))[5] = 0xA0;
        }
    }
    if (!moved) {
        int32_t cursor = I32(rec + 0x948);
        int32_t t = I32(top);
        int32_t d = cursor - t;

        if (d >= 7) {
            I32(top) = t - 6 + d;
        } else if (d < 0) {
            I32(top) = t + d;
        } else {
            int32_t r = I32(row);

            if (r < d) {
                if (r >= 3 && 0 < I32(afford) - (t + 7))
                    I32(top) = t + 1;
            } else if (!(d >= r) && !(r >= 4) && t > 0) {
                I32(top) = t - 1;
            }
        }
    }
    I32(scroll) = (int32_t)gdl_call_i4(FN_CS_SHOP_SCROLL, (uint32_t)player, (uint32_t)I32(top), (uint32_t)moved, 0);
    gdl_call_i4(FN_CS_SHOP_FLASH_TICK, (uint32_t)player, 0, 0, 0);
    gdl_guest_frame_release();
    return result;
}

/* 0x8008926C  Start of the between-level shop (game state 0x4011).  In level 0x28 the passport item records
 * of the players are cleared first.  With the character select running (CsSelectActive) the shop is only flagged as
 * blocked (CS_SHOP_BLOCKED = 1).  Otherwise the sound stops, the shop music and the debug text area are reset,
 * the world animation file "shop" ("shop_lr" in low resolution) loads and the font "shop_att9" is added.
 * Per player 0..3: the shop border blits S1_<name>2 / S2_<name> (depth 1000), SHP_BORDER_BOT (25) and BLACK (5);
 * then the four mid-screen blits.  Per player: the shop cursor words (record +0x940, +0x944, +0x948) are cleared, a
 * player in state 7 becomes state 1 and its models load; a player who is not joining and not in state 0 gets the
 * panel code 5 (0 in state 0xB), loads its player data and the rune-stone panel; the 0x2E blit / unavailable / flash
 * words of its shop panel are cleared; a playing player's panel is built from CS_SHOP_TABLE (the blit of each entry
 * at the tally column, +0xA = 0x180 - y, depth = x, hidden for the first three) and the number of affordable items
 * (from the second half of the table, halved) is counted; the unavailable items are set (ShopItemsUnavailable) for a
 * shown panel.  Then the HUD, the shop timer and the closing message (0x78 fields) are reset. */
void ShopStart(void)
{
    GDL_SAVED_OWN(0x40FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 fp (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(0x68);
    gaddr text = frame + 0x10;
    gaddr blit;

    if (I32(CS_LEVEL_STATE) == 0x28) {
        for (int32_t i = 0; i < 4; i++)
            gdl_call_i4(FN_CS_PASSPORT_CLEAR, PLAYER_AT(i), 0, 0, 0);
    }
    U32(CS_GAME_STATE) = 0x4011;
    I32(CS_PAUSED) = 0;
    I32(CS_END_COUNTDOWN) = 0;
    I32(CS_SHOP_CC84) = 0;
    I32(CS_SHOP_BLOCKED) = 0;
    if (CsSelectActive() != 0) {
        I32(CS_SHOP_BLOCKED) = 1;
        gdl_guest_frame_release();
        return;
    }
    I32(CS_CHARACTER_SELECT) = 0;
    gdl_call_i4(FN_CS_STREAM_CANCEL, 0, 0, 0, 0);
    gdl_call_i4(FN_CS_SOUND_STOP_ALL, 0, 0, 0, 0);
    gdl_call_i4(FN_CS_AUDIO_RESET, 0, 0, 0, 0);
    gdl_call_i4(FN_CS_AUDIO_PING, 0, 0, 0, 0);
    gdl_call_i4(FN_CS_SHOP_MUSIC, 0, 0, 0, 0);
    gdl_call_i4(FN_CS_DEBUG_TEXT_RESET, 2, (uint32_t)-1, 0, 0);
    gdl_call_i4(FN_CS_SHOW_STATIC, (uint32_t)-1, 1, (uint32_t)-1, 0);
    U32(CS_SHOP_WORLD) = gdl_call_i4(FN_CS_ANIM_FILE_LOAD, I32(CS_LOWRES) == 0 ? STR_CS_SHOP : STR_CS_SHOP_LR, 0, 1, (uint32_t)-1);
    gdl_call_i4(FN_CS_FONT_EXTRA, STR_CS_SHOP_ATT, 8, 0, 0);
    gdl_call_i4(FN_CS_CAMERA_INIT_ALL, 1, 0, 0, 0);
    for (int32_t i = 0; i < 4; i++) {
        gaddr set = CS_SHOP_EXTRA_BLITS + (uint32_t)i * 12u;
        gaddr name = GVAR(gaddr, CS_SHOP_NAMES + (uint32_t)i * 4u);
        uint32_t x = (uint32_t)I32(CS_TALLY_X_LEFT + (uint32_t)i * 4u);

        gdl_call_i4(FN_CS_SPRINTF, text, STR_CS_SHOP_S1, name, 0);
        blit = gdl_call_i4(FN_CS_ADD_BLIT_BY_NAME, text, x, 0x17F, 0);
        U32(set) = blit;
        U32(blit + 0x10) = 0x447A0000u;
        gdl_call_i4(FN_CS_SPRINTF, text, STR_CS_SHOP_S2, name, 0);
        blit = gdl_call_i4(FN_CS_ADD_BLIT_BY_NAME, text, x, 0x7F, 0);
        U32(set + 4) = blit;
        U32(blit + 0x10) = 0x447A0000u;
        blit = gdl_call_i4(FN_CS_ADD_BLIT_BY_NAME, STR_CS_SHOP_BORDER, x, 0x7F, 0);
        U32(set + 8) = blit;
        U32(blit + 0x10) = 0x41C80000u;
        blit = gdl_call_i4(FN_CS_ADD_BLIT_BY_NAME, STR_CS_BLACK, 0, 0, 0);
        U32(CS_SHOP_PANEL_BLITS + (uint32_t)i * 4u) = blit;
        U32(blit + 0x10) = 0x40A00000u;
        GPTR(uint8_t, U32(CS_SHOP_PANEL_BLITS + (uint32_t)i * 4u))[4] = 1;
    }
    U32(CS_SHOP_BLITS_E0) = gdl_call_i4(FN_CS_ADD_BLIT_BY_NAME, STR_CS_S1_MID_GHO, 0xE0, 0x17F, 0);
    U32(CS_SHOP_BLITS_E0 + 4) = gdl_call_i4(FN_CS_ADD_BLIT_BY_NAME, STR_CS_S2_MID_GHO, 0xE0, 0x7F, 0);
    U32(CS_SHOP_BLITS_E0 + 8) = gdl_call_i4(FN_CS_ADD_BLIT_BY_NAME, STR_CS_BK_MID2, 0xE0, 0x4F, 0);
    U32(CS_SHOP_BLITS_E0 + 12) = gdl_call_i4(FN_CS_ADD_BLIT_BY_NAME, STR_CS_S4_MID2, 0xE0, 0x3F, 0);
    I32(CS_TALLY_GOLD_MAX) = 2000;
    I32(CS_TALLY_EXP_MAX) = 2000;
    I32(CS_TALLY_KILLS_MAX) = 200;
    for (int32_t i = 0; i < 4; i++) {
        gaddr rec = PLAYER_AT(i);
        uint32_t ofs = (uint32_t)i * CS_SHOP_BLITS_STRIDE;
        int32_t code = 0;
        int32_t joining;

        I32(rec + 0x940) = 0;
        I32(rec + 0x948) = 0;
        I32(rec + 0x944) = 0;
        if (REC(rec)->state == 7) {
            REC(rec)->state = 1;
            gdl_call_i4(FN_CS_PLAYER_MODELS_LOAD, (uint32_t)i, rec, (uint32_t)-1, U32(rec + 0xD0));
        }
        joining = (int32_t)gdl_call_i4(FN_CS_PLAYER_JOINING, (uint32_t)i, 0, 0, 0);
        if (joining == 0 && REC(rec)->state != 0) {
            code = 5;
            if (REC(rec)->state == 0xB)
                code = 0;
        }
        if (code != 0)
            gdl_call_i4(FN_CS_PLAYER_DATA_LOAD, (uint32_t)i, (uint32_t)REC(rec)->character, 0, 0);
        gdl_call_i4(FN_CS_RUNE_PANEL, (uint32_t)i, (uint32_t)code, 0, 0);
        I32(rec + 0x960) = 0;
        for (uint32_t k = 0; k < 0x2E; k++) {
            U32(CS_SHOP_BLITS + ofs + k * 4u) = 0;
            U32(CS_SHOP_OUT + ofs + k * 4u) = 0;
            U32(CS_SHOP_FLASH + ofs + k * 4u) = 0;
        }
        if (REC(rec)->state == 1) {
            gaddr entry = CS_SHOP_TABLE;
            gaddr afford = CS_SHOP_AFFORD + (uint32_t)i * 4u;
            int32_t k = 0;

            I32(afford) = 0;
            if (I32(entry + 8) != -1) {
                do {
                    gaddr slot = CS_SHOP_BLITS + ofs + (uint32_t)k * 4u;
                    gaddr new_blit;

                    if (7 < k && !(REC(rec)->gold < PRICE((k - 8) >> 1)))
                        I32(afford) = I32(afford) + 1;
                    new_blit = gdl_call_i4(FN_CS_ADD_BLIT_BY_NAME, U32(entry), (uint32_t)I32(CS_TALLY_X_LEFT + (uint32_t)i * 4u),
                                           (uint32_t)I32(entry + 4), 0);
                    U32(slot) = new_blit;
                    GVAR(int16_t, new_blit + 10) = (int16_t)(0x180 - GVAR(uint16_t, entry + 4));
                    GVAR(float, U32(slot) + 0x10) = (float)I32(entry + 8);
                    GPTR(uint8_t, U32(slot))[4] = 1;
                    if (k == 0 || k == 2 || k == 1)
                        GPTR(uint8_t, U32(slot))[4] = 0;
                    entry += 12;
                    k++;
                } while (I32(entry + 8) != -1);
            }
            I32(afford) = I32(afford) >> 1;
        }
        if (code != 0)
            gdl_call_i4(FN_CS_SHOP_ITEMS_UNAVAIL, (uint32_t)i, 0, 0, 0);
        I32(CS_SHOP_GOLD_SHOWN + (uint32_t)i * 4u) = 0x3F;
    }
    gdl_call_i4(FN_CS_HUD_UPDATE_ALL, (uint32_t)-1, 0, 0, 0);
    ShopTimerReset();
    I32(CS_SHOP_SHUT) = 0x78;
    I32(CS_FIELDS_THIS_FRAME) = 1;
    I32(CS_VBL_AT_LAST_FRAME) = -1;
    I32(CS_SHOP_ANNOUNCED) = 0;
    gdl_guest_frame_release();
}
