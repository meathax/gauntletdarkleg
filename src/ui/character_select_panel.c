/* Module "character_select": the shop panels (0x80087DEC .. 0x80088768 and
 * 0x80088F84 .. 0x8008926C): gold bar, cursor and price line, item list
 * scrolling and flashing, items not for sale, freeing the shop, and the shop
 * count-down.  See character_select.h. */
#include "gdl_fp.h"
#include "character_select.h"
#include "ui/text.h"
#include "game/player.h"
#include "engine/mb_tree.h"   /* MBFreeBlit, MBAddBlit */
#include "engine/mb_assets.h" /* MBOX_FindTextureQuiet */
#include "libc/gdl_libc.h"    /* gdl_strlen */

#define I32(a) GVAR(int32_t, a)
#define U32(a) GVAR(uint32_t, a)
#define S16(a) GVAR(int16_t, a)
#define U16(a) GVAR(uint16_t, a)
#define S8(a) GVAR(int8_t, a)
#define U8(a) GVAR(uint8_t, a)
#define AT4(base, i) GPTR(int32_t, (base) + (uint32_t)(i) * 4u)
#define PLAYER_AT(i) ((gaddr)(G_PLAYERS + (uint32_t)(i) * PLAYER_STRIDE))
#define REC(r) GPTR(Player, r)
#define RF(r, off) GVAR(int32_t, (r) + (off))
#define SHOP_ENTRY(i) GPTR(CsShopBlit, CS_SHOP_TABLE + (uint32_t)(i) * 12u)

#define REC_SHOP_SEL 0x948u  /* int32 [C]: shop item the player points at */
#define REC_SHOP_774 0x774u  /* int32 [C]: compared with CS_SHOP_STAT_A (item 1) [I] */
#define REC_SHOP_778 0x778u  /* int32 [C]: compared with CS_SHOP_STAT_B (item 3) [I] */
#define REC_SHOP_7B8 0x7B8u  /* int32 [C]: non-zero: item 17 not for sale [I] */
#define MSG_SHOP_PRICE 0xA7  /* message: price lines of the shop items, line = item */
#define MSG_SHOP_SHUT 0xC5   /* message: the shop closes */

/* 0x80087DEC  The gold bar of the shop panel moves towards the gold of the
 * player (2 pixels per field) and is shown as the height 0x180 - length. */
void ShopGoldBarSlide(int32_t player)
{
    int32_t step = I32(G_FIELDS_THIS_FRAME) * 2;
    gaddr row = CS_SHOP_BLITS + (uint32_t)player * CS_SHOP_BLITS_STRIDE;
    int32_t gold, top, target, shown;
    int32_t *bar, *cur;

    if (U32(row) == 0)
        return;
    gold = REC(PLAYER_AT(player))->gold;
    top = I32(CS_TALLY_GOLD_MAX);
    if (!(gold < top))
        gold = top;
    target = (int32_t)((uint32_t)gold << 8) / top; /* the original traps on top 0 (break 0x1C00) */
    bar = AT4(CS_TALLY_GOLD_BAR, player);
    cur = AT4(CS_SHOP_GOLD_SHOWN, player);
    *bar = gold; /* dead store, overwritten at once (kept) */
    target += 0x3F;
    *bar = target;
    shown = *cur;
    if (target == shown)
        return;
    if (shown < target) {
        *cur = shown + step;
        if (*bar < shown + step)
            *cur = *bar;
    } else {
        *cur = shown - step;
        if (shown - step < *bar)
            *cur = *bar;
    }
    U16(U32(row) + 0xA) = (uint16_t)(0x180 - *(uint16_t *)cur);
}

/* 0x80087F48  The cursor of the shop list (panel blit 7) moves to the item
 * the player points at (4 pixels per field; at once from more than 64 away).
 * In language 1 on the high-resolution display, while the list stands still
 * and somebody can buy, the price line of the item (message 0xA7) is drawn
 * under it with the label blit around it; otherwise the label is hidden.
 * While the list moves, the label stays shown in language 1. */
void ShopPriceLabel(int32_t player)
{
    GDL_SAVED_OWN(0x00FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(0x48);
    gaddr rec = PLAYER_AT(player);
    gaddr panel = CS_SHOP_PANEL_BLITS + (uint32_t)player * 4u;
    gaddr row = CS_SHOP_BLITS + (uint32_t)player * CS_SHOP_BLITS_STRIDE;
    int32_t step = I32(G_FIELDS_THIS_FRAME) * 4;
    int32_t target, y, d;
    gaddr cursor;

    if (U32(panel) != 0)
        U8(U32(panel) + 4) = 1;
    if (U32(row + 0x1C) == 0)
        goto done;
    target = S16(U32(row + 0x20 + (uint32_t)RF(rec, REC_SHOP_SEL) * 8u) + 0xA) - 5;
    if (*AT4(CS_SHOP_MOVING, player) != 0) {
        if (U32(panel) != 0 && I32(G_LOWRES) == 0 && I32(CS_TEXT_LANGUAGE) == 1)
            U8(U32(panel) + 4) = 0;
        goto done;
    }
    cursor = U32(row + 0x1C);
    d = S16(cursor + 0xA) - target;
    if (d < 0)
        d = -d;
    if (!(d < 0x41))
        S16(cursor + 0xA) = (int16_t)target;
    if (I32(CS_TEXT_LANGUAGE) == 1 && I32(G_LOWRES) == 0 && ShopAnyoneCanBuy(player) == 0) {
        int32_t line = RF(rec, REC_SHOP_SEL);
        int32_t h = TextMessageHeight(MSG_SHOP_PRICE, line, 0, 1.0f);
        int32_t w = TextMessageWidth(MSG_SHOP_PRICE, line, 1.0f);
        int32_t ly = target + (h + 0x16);
        gaddr x = CS_TALLY_X_LEVEL + (uint32_t)player * 4u;

        I32(frame + 0x14) = line;
        I32(frame + 0x10) = MSG_SHOP_PRICE;
        DrawStringText(-I32(x), ly + 2, -1, 0xFFFFFF, MSG_SHOP_PRICE, line);
        w += 4;
        h += 4;
        if (U32(panel) != 0) {
            U8(U32(panel) + 4) = 0;
            S16(U32(panel) + 0xA) = (int16_t)ly;
            S16(U32(panel) + 0xE) = (int16_t)h;
            S16(U32(panel) + 0xC) = (int16_t)w;
            U16(U32(panel) + 8) = (uint16_t)(U16(x) - w / 2);
        }
    }
    /* the cursor moves towards the item */
    cursor = U32(row + 0x1C);
    y = S16(cursor + 0xA);
    if (y != target) {
        if (target < y) {
            U16(cursor + 0xA) = (uint16_t)(U16(cursor + 0xA) - step);
            if (S16(cursor + 0xA) < target)
                S16(U32(row + 0x1C) + 0xA) = (int16_t)target;
        } else {
            U16(cursor + 0xA) = (uint16_t)(U16(cursor + 0xA) + step);
            if (target < S16(cursor + 0xA))
                S16(U32(row + 0x1C) + 0xA) = (int16_t)target;
        }
    }
done:
    gdl_guest_frame_release();
}

/* 0x80088204  Scroll the item list of a panel to position `scroll` (26 pixels
 * per item): at once, or 2 pixels per field (CS_SHOP_MOVING set while an item
 * has to move).  The plain blit of each pair follows the highlighted one;
 * items outside lines 0x44..0x112 are hidden, the others shown without the
 * highlight and faded towards the ends of the window (alpha +5, from 0xA0
 * when the item is not for sale, else from 0).  Returns 1 when an item moved. */
int32_t ShopScroll(int32_t player, int32_t scroll, int32_t immediate)
{
    GDL_SAVED_OWN(0x003F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 (saved_width_own.py) */
    int32_t *moving = AT4(CS_SHOP_MOVING, player);
    int32_t top = 0x180 - scroll * 26;
    uint32_t row = (uint32_t)player * CS_SHOP_BLITS_STRIDE;
    int32_t moved = 0;

    *moving = 0;
    for (int32_t i = CS_SHOP_FRAME; SHOP_ENTRY(i)->y != -1; i += 2) {
        gaddr slot = CS_SHOP_BLITS + row + (uint32_t)i * 4u, slot2 = slot + 4;
        gaddr blit = U32(slot);
        int32_t target, y, base, alpha;

        if (blit == 0)
            break;
        target = top - SHOP_ENTRY(i)->y;
        if (S16(blit + 0xA) != target) {
            if (immediate != 0) {
                S16(blit + 0xA) = (int16_t)target;
            } else {
                *moving = 1;
                blit = U32(slot);
                y = S16(blit + 0xA);
                if (target < y) {
                    U16(blit + 0xA) = (uint16_t)(U16(blit + 0xA) - U16(G_FIELDS_THIS_FRAME) * 2);
                    blit = U32(slot);
                    if (S16(blit + 0xA) < target)
                        S16(blit + 0xA) = (int16_t)target;
                    moved = 1;
                } else if (y < target) {
                    U16(blit + 0xA) = (uint16_t)(U16(blit + 0xA) + U16(G_FIELDS_THIS_FRAME) * 2);
                    blit = U32(slot);
                    if (target < S16(blit + 0xA))
                        S16(blit + 0xA) = (int16_t)target;
                    moved = 1;
                }
            }
            U16(U32(slot2) + 0xA) = U16(U32(slot) + 0xA);
        }
        blit = U32(slot);
        y = S16(blit + 0xA);
        if ((uint32_t)(y - 0x44) >= 0xCFu) {
            U8(blit + 4) = 1;
            U8(U32(slot2) + 4) = 1;
            continue;
        }
        U8(blit + 4) = 1;
        U8(U32(slot2) + 4) = 0;
        base = U32(CS_SHOP_OUT + row + (uint32_t)((i - CS_SHOP_FRAME) >> 1) * 4u) != 0 ? 0xA0 : 0;
        if (y < 0x5D)
            alpha = base + (0xFF - base) * (0x5D - y) / 26;
        else if (y < 0xFA)
            alpha = base;
        else
            alpha = 0xFF - (0xFF - base) * (0x113 - y) / 26;
        U8(U32(slot) + 5) = (uint8_t)alpha;
        U8(U32(slot2) + 5) = (uint8_t)alpha;
    }
    return moved;
}

/* 0x800884B4  Items that are flashing (CS_SHOP_FLASH fields left) show their
 * highlight and count down; the others show the plain blit.  Pairs with both
 * blits hidden are left alone; the first missing blit ends the panel. */
void ShopFlash(int32_t player)
{
    uint32_t row = (uint32_t)player * CS_SHOP_BLITS_STRIDE;

    for (int32_t i = CS_SHOP_FRAME; i < 0x2E; i += 2) {
        gaddr slot2 = CS_SHOP_BLITS + row + (uint32_t)(i + 1) * 4u;
        gaddr blit = U32(CS_SHOP_BLITS + row + (uint32_t)i * 4u);
        int32_t *left;

        if (blit == 0)
            return;
        if (S8(blit + 4) != 0 && S8(U32(slot2) + 4) != 0)
            continue;
        left = GPTR(int32_t, CS_SHOP_FLASH + row + (uint32_t)((i - CS_SHOP_FRAME) >> 1) * 4u);
        if (*left > 0) {
            U8(blit + 4) = 0;
            U8(U32(slot2) + 4) = 1;
            *left = *left - I32(G_FIELDS_THIS_FRAME);
            if (*left < 0)
                *left = 0;
        } else {
            U8(blit + 4) = 1;
            U8(U32(slot2) + 4) = 0;
        }
    }
}

/* 0x80088594 (its switch cases run to 0x80088768)  Mark the shop items 1..17
 * the player cannot buy: too dear, or (items 1 and 3) a count at its limit,
 * (items 5..8) a statistic at the maximum of the character data, (item 17)
 * record +0x7B8 set.  A marked item gets CS_SHOP_OUT set and its highlight
 * alpha 0xA0. */
void ShopItemsUnavailable(int32_t player)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    gaddr rec = PLAYER_AT(player);
    gaddr data = CS_PLAYER_DATA + (uint32_t)player * 4u;
    uint32_t row = (uint32_t)player * CS_SHOP_BLITS_STRIDE;

    for (int32_t k = 1; k < 18; k++) {
        int32_t out;
        gaddr blit;

        if (REC(rec)->gold < *AT4(CS_SHOP_PRICES, k)) {
            out = 1;
        } else {
            switch (k) {
            case 1: out = !(RF(rec, REC_SHOP_774) < I32(CS_SHOP_STAT_A)); break;
            case 3: out = !(RF(rec, REC_SHOP_778) < I32(CS_SHOP_STAT_B)); break;
            case 5: out = GVAR(float, U32(data) + 0x28) <= REC(rec)->stats[0]; break;
            case 6: out = GVAR(float, U32(data) + 0x30) <= REC(rec)->stats[3]; break;
            case 7: out = GVAR(float, U32(data) + 0x38) <= REC(rec)->stats[1]; break;
            case 8: out = GVAR(float, U32(data) + 0x40) <= REC(rec)->stats[2]; break;
            case 17: out = RF(rec, REC_SHOP_7B8) != 0; break;
            default: out = 0; break;
            }
        }
        if (!out)
            continue;
        U32(CS_SHOP_OUT + row + (uint32_t)k * 4u) = 1;
        blit = U32(CS_SHOP_BLITS + row + 0x2Cu + (uint32_t)(k - 1) * 8u);
        if (blit != 0)
            U8(blit + 5) = 0xA0;
    }
}

/* 0x80088F84  Free every blit of the shop (panels, extra blits, labels) and
 * show the transition screen blit (made when there is none) at scale 2. */
void ShopFree(void)
{
    GDL_SAVED_OWN(0x00FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 (saved_width_own.py) */
    gaddr b;

    gdl_guest_frame(0x40);
    for (uint32_t p = 0; p < 4; p++) {
        for (uint32_t i = 0; i < 0x2E; i++) {
            gaddr slot = CS_SHOP_BLITS + p * CS_SHOP_BLITS_STRIDE + i * 4u;
            if (U32(slot) != 0) {
                MBFreeBlit(U32(slot));
                U32(slot) = 0;
            }
        }
        for (uint32_t i = 0; i < 3; i++) {
            gaddr slot = CS_SHOP_EXTRA_BLITS + p * 12u + i * 4u;
            if (U32(slot) != 0) {
                MBFreeBlit(U32(slot));
                U32(slot) = 0;
            }
        }
    }
    for (uint32_t i = 0; i < 4; i++) {
        gaddr slot = CS_SHOP_BLITS_E0 + i * 4u;
        if (U32(slot) != 0) {
            MBFreeBlit(U32(slot));
            U32(slot) = 0;
        }
    }
    if (U32(CS_TRANSITION_BLIT) == 0) {
        uint32_t texture = (uint32_t)MBOX_FindTextureQuiet(STR_CS_TRANSITION, 0);
        U32(CS_TRANSITION_BLIT) = MBAddBlit(0, texture, 0, 0x180, 0x200, 0x140);
    }
    b = U32(CS_TRANSITION_BLIT);
    GVAR(float, b + 0x10) = 2.0f;
    U8(b + 5) = 0;
    gdl_guest_frame_release();
}

/* 0x800890F0  The shop count-down (minutes:seconds; it runs only while
 * `shown` and not paused or blocked); at 0:00 the shop is freed.  While shown
 * the minutes are drawn, and after a skip (CS_SHOP_SHUT > 0) the "shop
 * closes" message is typed one character per 4 fields, with its sound once. */
void ShopCountdown(int32_t shown)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(0x28);

    if ((I32(G_PAUSED) | I32(CS_PAUSE_B) | I32(CS_COMBO_BLOCK)) == 0 && shown != 0) {
        int32_t fields = I32(G_FIELDS_THIS_FRAME);
        int32_t minutes = I32(CS_SHOP_MINUTES), seconds = I32(CS_SHOP_SECONDS);

        I32(CS_SHOP_SHUT) = I32(CS_SHOP_SHUT) - fields;
        if (minutes + seconds == 0)
            goto free;
        I32(CS_SHOP_SECONDS) = seconds - fields;
        if (!(seconds - fields > 0)) {
            I32(CS_SHOP_SECONDS) = seconds - fields + 60;
            I32(CS_SHOP_MINUTES) = minutes - 1;
            if (minutes - 1 < 0) {
                I32(CS_SHOP_MINUTES) = 0;
                I32(CS_SHOP_SECONDS) = 0;
                I32(CS_SHOP_SHUT) = 0;
            }
        }
    }
    if (I32(CS_SHOP_MINUTES) + I32(CS_SHOP_SECONDS) == 0)
        goto free;
    if (shown != 0) {
        U32(frame + 0x10) = STR_CS_D;
        I32(frame + 0x14) = I32(CS_SHOP_MINUTES);
        TextPrintf(-0x100, 0xFC, 6, 0x00FF0000u, STR_CS_D);
        if (I32(CS_SHOP_SHUT) > 0) {
            int32_t n = ((0x78 - I32(CS_SHOP_SHUT)) >> 2) + 1, len;
            gaddr text;

            I32(frame + 0x10) = MSG_SHOP_SHUT;
            I32(frame + 0x14) = 0;
            text = DrawStringText(-0x100, 0x90, 6, 0xFFFFFF, MSG_SHOP_SHUT, 0);
            len = (int32_t)gdl_strlen(GPTR(char, U32(text + 0xC)));
            if (len < n)
                n = len;
            U8(U32(text + 0xC) + (uint32_t)n) = 0;
            if (U32(CS_SHOP_ANNOUNCED) == 0) {
                gdl_call_i4(FN_CS_SHOP_CLOSE_SOUND, 0, 0, 0, 0);
                U32(CS_SHOP_ANNOUNCED) = 1;
            }
        }
    }
    gdl_guest_frame_release();
    return;
free:
    ShopFree();
    gdl_guest_frame_release();
}
