/* Module game_debug (0x80079F44 .. 0x80080B70), part 3: the controller of the debug display and the options overlay
 * (HudAndOverlayUpdate, runs every frame).  The display has 33 pages (G_HUD_PAGE); the pad word of player 0 moves
 * between them (0x2 / 0x8 = previous / next page, 0x20 / 0x80 = change the value on the page, 0x200 / 0x400 = apply). */
#include "gdl_fp.h"
#include "gdl_guest_fp_ops.h"
#include "debug_a.h"

#define PLAYER(i) (G_GD_PLAYERS + (uint32_t)(i) * G_GD_PLAYER_SIZE)
#define OPT(off) DBG_I32(G_HUD_OPTS + (off))
#define PAD0 DBG_U32(G_HUD_PAD)
#define PAGE DBG_I32(G_HUD_PAGE)
#define CURSOR DBG_I32(G_HUD_CURSOR)
#define TRANS(i) (G_HUD_TRANS_RECS + 28u * (uint32_t)(i))

static void hud_enter_pad_page(void);

/* Page 0x1D .. : the change of one row by the key 0x20 (decrement) on the page `mode`.  Every case ends with the
 * options save that follows in the caller. */
static void hud_key_decrement(int32_t mode)
{
    switch (mode) {
    case 0:
        DBG_U32(G_HUD_FLAG_D034) = DBG_U32(G_HUD_FLAG_D034) < 1u;
        break;
    case 1: case 3:
        CURSOR = game_debug_8007ef80(CURSOR);
        break;
    case 2: {
        int32_t v = DBG_I32(G_HUD_COUNT_1380) - 1;
        DBG_I32(G_HUD_COUNT_1380) = v;
        if (v < 0) {
            int32_t n = game_debug_8007eff8();
            int32_t q = n / 38, r = n % 38;
            DBG_U32(G_HUD_COUNT_1380) = (uint32_t)q + (uint32_t)r != 0u;
        }
        game_debug_8007f04c(0);
        break;
    }
    case 5: OPT(0x54) ^= 1; break;
    case 6: OPT(0x28) ^= 1; break;
    case 7: { int32_t v = OPT(0x2c) - 1; OPT(0x2c) = v; if (v < 0) OPT(0x2c) = 6; break; }
    case 9: { int32_t v = OPT(0x10) - 1; OPT(0x10) = v; if (v < 0) OPT(0x10) = 3; break; }
    case 10: { int32_t v = OPT(0x0c) - 1; OPT(0x0c) = v; if (v < 0) OPT(0x0c) = 3; break; }
    case 11: {
        int32_t v = OPT(0x1c) - 1, w;
        OPT(0x1c) = v;
        if (v < 0) OPT(0x1c) = 3;
        w = OPT(0x1c);
        OPT(0x14) = w & 1;
        OPT(0x18) = w & 2;
        break;
    }
    case 12: OPT(0x20) ^= 1; break;
    case 13: { int32_t a = OPT(0x24) ^ 1; OPT(0x24) = a; game_debug_8007f574(a); break; }
    case 14: OPT(0x40) ^= 1; break;
    case 15: {
        int32_t v = OPT(0x44);
        DBG_U32(G_HUD_OPT_LEVELS) = 1;
        OPT(0x44) = (v - 1) & 3;
        break;
    }
    case 16: {
        int32_t v = OPT(0x3c) ? 2 : 0;
        v += OPT(0x4c) != 0;
        v -= 1;
        if (!(-1 < v)) v = 3;
        OPT(0x3c) = (int32_t)(((uint32_t)v >> 1) & 1u);
        OPT(0x4c) = v & 1;
        break;
    }
    case 17: OPT(0x48) ^= 1; break;
    case 18: OPT(0x38) ^= 1; break;
    case 19: { int32_t v = DBG_I32(G_HUD_MSG_NUMBER) - 1; DBG_I32(G_HUD_MSG_NUMBER) = v; if (v < -1) DBG_I32(G_HUD_MSG_NUMBER) = 24; break; }
    case 20: {
        int32_t v = DBG_I32(G_HUD_ITEM_139C) - 1;
        DBG_I32(G_HUD_ITEM_139C) = v;
        if (v < 0) DBG_I32(G_HUD_ITEM_139C) = DBG_I32(G_HUD_MSG_LIMIT) - 1;
        break;
    }
    case 21: { int32_t v = OPT(0x50) - 1; OPT(0x50) = v; if (v < 0) OPT(0x50) = 4; break; }
    case 22: { int32_t v = OPT(0x5c) - 1; OPT(0x5c) = v; if (v < 0) OPT(0x5c) = 3; break; }
    case 23: { int32_t v = OPT(0x04) - 1; OPT(0x04) = v; if (v < 0) OPT(0x04) = 3; break; }
    case 24: OPT(0x08) ^= 1; break;
    case 26: OPT(0x58) ^= 1; break;
    case 27: {
        int32_t v = (int32_t)gdl_call_i4(FN_HUD_LEVEL_PREV, 0, 0, 0, 0);
        OPT(0) = v;
        gdl_call_i4(FN_HUD_WORLD_LOAD, (uint32_t)v, 0, 0, 0);
        break;
    }
    case 28: {
        int32_t v = OPT(0x34) - 1;
        OPT(0x34) = v;
        if (v < 0) OPT(0x34) = OPT(0x44) == 3 ? 3 : 2;
        break;
    }
    case 30: { int32_t v = DBG_I32(0x802013A0u) - 1; DBG_I32(0x802013A0u) = v; if (v < 0) DBG_I32(0x802013A0u) = 12; break; }
    case 31: { int32_t v = DBG_I32(G_HUD_SHIFT_13A4) - 1; DBG_I32(G_HUD_SHIFT_13A4) = v; if (v < 0) DBG_I32(G_HUD_SHIFT_13A4) = 10; break; }
    case 32: { int32_t v = DBG_I32(G_HUD_SCROLL_13A8) - 30; DBG_I32(G_HUD_SCROLL_13A8) = v; if (v < 0) DBG_I32(G_HUD_SCROLL_13A8) = 0; break; }
    default: /* 4, 8, 25, 29: nothing to change */
        break;
    }
}

/* The key 0x80 (increment) on the page `mode`. */
static void hud_key_increment(int32_t mode)
{
    switch (mode) {
    case 0:
        DBG_U32(G_HUD_FLAG_D034) = DBG_U32(G_HUD_FLAG_D034) < 1u;
        break;
    case 1: case 3:
        CURSOR = game_debug_8007ef64(CURSOR);
        break;
    case 2: {
        int32_t n, a;
        DBG_I32(G_HUD_COUNT_1380) = DBG_I32(G_HUD_COUNT_1380) + 1;
        n = game_debug_8007eff8();
        a = (int32_t)((uint32_t)DBG_I32(G_HUD_COUNT_1380) + 1u);
        if (!((int32_t)((uint32_t)a * 38u - (uint32_t)n) < 38)) DBG_I32(G_HUD_COUNT_1380) = 0;
        game_debug_8007f04c(0);
        break;
    }
    case 5: OPT(0x54) ^= 1; break;
    case 6: OPT(0x28) ^= 1; break;
    case 7: { int32_t v = OPT(0x2c) + 1; OPT(0x2c) = v; if (!(v < 7)) OPT(0x2c) = 0; break; }
    case 9: { int32_t v = OPT(0x10) + 1; OPT(0x10) = v; if (!(v < 4)) OPT(0x10) = 0; break; }
    case 10: { int32_t v = OPT(0x0c) + 1; OPT(0x0c) = v; if (!(v < 4)) OPT(0x0c) = 0; break; }
    case 11: {
        int32_t v = OPT(0x1c) + 1, w;
        OPT(0x1c) = v;
        if (!(v < 4)) OPT(0x1c) = 0;
        w = OPT(0x1c);
        OPT(0x14) = w & 1;
        OPT(0x18) = w & 2;
        break;
    }
    case 12: OPT(0x20) ^= 1; break;
    case 13: { int32_t a = OPT(0x24) ^ 1; OPT(0x24) = a; game_debug_8007f574(a); break; }
    case 14: OPT(0x40) ^= 1; break;
    case 15: {
        int32_t v = OPT(0x44);
        DBG_U32(G_HUD_OPT_LEVELS) = 1;
        OPT(0x44) = (v + 1) & 3;
        break;
    }
    case 16: {
        int32_t v = OPT(0x3c) ? 2 : 0;
        v += OPT(0x4c) != 0;
        v += 1;
        if (!(v < 4)) v = 0;
        OPT(0x3c) = (int32_t)(((uint32_t)v >> 1) & 1u);
        OPT(0x4c) = v & 1;
        break;
    }
    case 17: OPT(0x48) ^= 1; break;
    case 18: OPT(0x38) ^= 1; break;
    case 19: { int32_t v = DBG_I32(G_HUD_MSG_NUMBER) + 1; DBG_I32(G_HUD_MSG_NUMBER) = v; if (!(v < 25)) DBG_I32(G_HUD_MSG_NUMBER) = -1; break; }
    case 20: {
        int32_t v = DBG_I32(G_HUD_ITEM_139C) + 1;
        int32_t limit = DBG_I32(G_HUD_MSG_LIMIT);
        DBG_I32(G_HUD_ITEM_139C) = v;
        if (!(v < limit)) DBG_I32(G_HUD_ITEM_139C) = 0;
        break;
    }
    case 21: { int32_t v = OPT(0x50) + 1; OPT(0x50) = v; if (!(v < 5)) OPT(0x50) = 0; break; }
    case 22: { int32_t v = OPT(0x5c) + 1; OPT(0x5c) = v; if (!(v < 4)) OPT(0x5c) = 0; break; }
    case 23: { int32_t v = OPT(0x04) + 1; OPT(0x04) = v; if (!(v < 4)) OPT(0x04) = 0; break; }
    case 24: OPT(0x08) ^= 1; break;
    case 26: OPT(0x58) ^= 1; break;
    case 27: {
        int32_t v = (int32_t)gdl_call_i4(FN_HUD_LEVEL_NEXT, 0, 0, 0, 0);
        OPT(0) = v;
        gdl_call_i4(FN_HUD_WORLD_LOAD, (uint32_t)v, 0, 0, 0);
        break;
    }
    case 28: {
        int32_t a = OPT(0x34) + 1;
        int32_t lim = OPT(0x44) == 3 ? 4 : 3;
        OPT(0x34) = a;
        if (!(a < lim)) DBG_I32(0x8021D484u) = 0;
        break;
    }
    case 30: { int32_t v = DBG_I32(0x802013A0u) + 1; DBG_I32(0x802013A0u) = v; if (!(v < 13)) DBG_I32(0x802013A0u) = 0; break; }
    case 31: { int32_t v = DBG_I32(G_HUD_SHIFT_13A4) + 1; DBG_I32(G_HUD_SHIFT_13A4) = v; if (!(v < 11)) DBG_I32(G_HUD_SHIFT_13A4) = 0; break; }
    case 32: {
        int32_t v = DBG_I32(G_HUD_SCROLL_13A8) + 30, n;
        DBG_I32(G_HUD_SCROLL_13A8) = v;
        n = (int32_t)gdl_call_i4(FN_HUD_EEPROM_WORD, 76, 0, 0, 0);
        if (!(v < n)) DBG_I32(G_HUD_SCROLL_13A8) = 0;
        break;
    }
    default: /* 4, 8, 25, 29 */
        break;
    }
}

/* The pad word 0x2 (previous page). */
static void hud_page_previous(void)
{
    int32_t old = PAGE, m = old - 1;

    PAGE = m;
    if (m == 4 || m == 8) PAGE = old - 2;
    if (PAGE < 0) PAGE = 32;
    if (PAGE < 8 && !(DBG_U32(G_GD_GAME_STATE) & 0x4000u)) PAGE = 32;
    if (PAGE == 0) game_debug_8007f2b8();
    if (PAGE == 1 || PAGE == 3) {
        CURSOR = game_debug_8007eef4(CURSOR);
        if (PAGE == 3) game_debug_8007f04c(0);
    }
}

/* The pad word 0x8 (next page). */
static void hud_page_next(void)
{
    int32_t old = PAGE, m = old + 1, cur;

    PAGE = m;
    if (m == 4 || m == 8) PAGE = old + 2;
    if (!(PAGE < 33)) PAGE = 0;
    if (PAGE < 8 && !(DBG_U32(G_GD_GAME_STATE) & 0x4000u)) PAGE = 8;
    cur = PAGE;
    if (cur == 1) {
        game_debug_8007f04c(0);
        if (PAGE == cur || PAGE == 3) CURSOR = game_debug_8007eef4(CURSOR);
    } else if (PAGE == 3) {
        CURSOR = game_debug_8007eef4(CURSOR);
    }
    if (PAGE == 4) game_debug_8007f2b8();
}

/* The apply keys (0x400 / 0x200) on the page `mode`; the pages that have no action return at once. */
static void hud_apply(int32_t mode)
{
    int32_t i;

    switch (mode) {
    case 1:
        for (i = 0; i < 4; i++) {
            if (DBG_I32(PLAYER(i) + 200) == 1) {
                uint32_t rec = G_HUD_TRANS_RECS + (uint32_t)CURSOR * 28u;
                DBG_U32(PLAYER(i) + 0x34) = DBG_U32(rec + 4);
                DBG_U32(PLAYER(i) + 0x38) = DBG_U32(rec + 8);
                DBG_U32(PLAYER(i) + 0x3C) = DBG_U32(rec + 12);
                gdl_call_i4(FN_HUD_FLOOR_ATTACH, PLAYER(i), 0, 0, 0);
            }
        }
        gdl_call_i4(FN_HUD_TRANSPORT_SND, G_HUD_TRANS_RECS + 4u + (uint32_t)CURSOR * 28u, 0, 0, 0);
        DBG_U32(0x8021CEA8u) = 0;
        DBG_I32(0x8021CEC8u) = -1;
        break;
    case 2: {
        uint32_t d034 = DBG_U32(G_HUD_FLAG_D034);
        for (i = 0; i < 200; i++) {
            uint32_t rec = TRANS(i);
            if (GVAR(int16_t, rec + 2) != 0) continue;
            GVAR(int16_t, rec + 2) = 1;
            GVAR(uint16_t, rec) = (uint16_t)d034;
            if (d034 == 0) DBG_I32(G_HUD_TRANS_COUNT)++;
            DBG_U32(rec + 4) = DBG_U32(G_HUD_LIVE_POS + 0xF8u);
            DBG_U32(rec + 8) = DBG_U32(G_HUD_LIVE_POS + 0xFCu);
            DBG_U32(rec + 12) = DBG_U32(G_HUD_LIVE_POS + 0x100u);
            DBG_U32(rec + 16) = DBG_U32(G_HUD_LIVE_POS + 0x7Cu);
            DBG_U32(rec + 20) = DBG_U32(G_HUD_LIVE_POS + 0x80u);
            DBG_U32(rec + 24) = DBG_U32(G_HUD_LIVE_POS + 0x84u);
            if (!(i < DBG_I32(G_GD_TRANSMITTER_COUNT))) DBG_I32(G_GD_TRANSMITTER_COUNT) = i + 1;
            break;
        }
        game_debug_8007f04c(0);
        break;
    }
    case 3: {
        int32_t cursor;
        uint32_t d034;
        if (!((DBG_I32(G_HUD_TRANS_COUNT) > 0 && DBG_U32(G_HUD_FLAG_D034) == 0) || DBG_U32(G_HUD_FLAG_D034) == 1)) return;
        cursor = CURSOR;
        d034 = DBG_U32(G_HUD_FLAG_D034);
        GVAR(int16_t, TRANS(cursor) + 2) = 0;
        if (d034 == 0) DBG_I32(G_HUD_TRANS_COUNT)--;
        CURSOR = game_debug_8007eef4(cursor);
        game_debug_8007f04c(0);
        break;
    }
    case 5: {
        uint32_t list;
        if (DBG_U32(0x8021D4A4u) != 0) { DBG_U32(0x8021CC90u) = 0; return; }
        list = DBG_U32(G_HUD_ENTITY_LIST);
        for (i = 0; i < DBG_I32(G_HUD_ENTITY_COUNT); i++) {
            uint32_t e = list + 216u * (uint32_t)i;
            uint16_t flags = GVAR(uint16_t, e + 172);
            if ((int16_t)flags == -1) continue;
            if (DBG_U32(DBG_U32(e)) != 2u) continue;
            if (GVAR(int8_t, e + 176) != 0) continue;
            { int16_t slot = GVAR(int16_t, e + 196);
              GVAR(uint16_t, e + 172) = (uint16_t)(flags | 1u);
              GVAR(int8_t, e + 179) = 0;
              if (slot >= 0) gdl_call_i4(FN_HUD_ITEM_RELEASE, e, 0, 0, 0); }
        }
        break;
    }
    case 6: {
        uint32_t list;
        if (DBG_U32(0x8021D478u) != 0) {
            for (i = 0; i < 25; i++) {
                if (DBG_U32(0x80220BB0u + 872u * (uint32_t)i + 0x9C) != 0) gdl_call_i4(FN_HUD_ENEMY_DELETE, (uint32_t)i, 0, 0, 0);
            }
            return;
        }
        if (DBG_I32(G_HUD_ENTITY_COUNT) <= 0) return;
        list = DBG_U32(G_HUD_ENTITY_LIST);
        for (i = 0; i < DBG_I32(G_HUD_ENTITY_COUNT); i++) {
            uint32_t e = list + 216u * (uint32_t)i;
            if (((uint32_t)GVAR(uint16_t, e + 172) + 1u & 0xFFFFu) < 2u) continue;
            if (DBG_U32(DBG_U32(e)) != 3u) continue;
            gdl_call_i4(FN_HUD_ITEM_DAMAGE, e, 0x461C4000u, 0, 0);
        }
        break;
    }
    case 7: hud_enter_pad_page(); break;
    case 14: gdl_call_i4(FN_HUD_SHOW_TOGGLE, 0, 0, 0, 0); break;
    case 20: gdl_call_i4(FN_HUD_HELP_FORCE, DBG_U32(G_HUD_ITEM_139C), 0, 0, 0); break;
    case 25:
        gdl_call_i4(FN_HUD_OPTIONS_RESET, 0, 0, 0, 0);
        gdl_call_i4(FN_HUD_OPTIONS_SAVE, 0, 0, 0, 0);
        break;
    case 26:
        gdl_call_i4(FN_HUD_SERVICES_3F34, 0, 0, 0, 0);
        DBG_U32(G_HUD_ROWSEL) = 1;
        DBG_U32(G_HUD_EDIT) = 1;
        DBG_I32(0x80201388u) = -1;
        break;
    case 27:
        DBG_U32(G_HUD_ALT_STATE) = DBG_U32(G_HUD_OPTS) + 0x10000u;
        break;
    case 28: {
        int32_t v = DBG_I32(0x8021D484u);
        if (v == 1) {
            DBG_I32(G_HUD_ALT_STATE) = -1;
        } else if (v < 2) {
            DBG_I32(G_HUD_ALT_STATE) = 1;
        } else if (v == 2) {
            DBG_I32(G_HUD_ALT_STATE) = v;
            for (i = 0; i < 4; i++) {
                if (DBG_I32(PLAYER(i) + 200) != 0) {
                    DBG_U32(G_HUD_EDIT_PAIR + 12u * (uint32_t)i) = DBG_U32(PLAYER(i) + 0x34);
                    DBG_U32(G_HUD_EDIT_PAIR + 12u * (uint32_t)i + 4) = DBG_U32(PLAYER(i) + 0x38);
                    DBG_U32(G_HUD_EDIT_PAIR + 12u * (uint32_t)i + 8) = DBG_U32(PLAYER(i) + 0x3C);
                }
            }
        } else if (v == 3) {
            if (DBG_I32(0x8021D120u) >= 0) {
                DBG_I32(G_HUD_ALT_STATE) = 13;
            } else {
                for (i = 0; i < 4 && DBG_I32(PLAYER(i) + 200) == 0; i++) {}
                DBG_I32(G_HUD_ALT_STATE) = 3;
                gdl_call_i4(FN_HUD_DEMO_80092B0C, 0xFFFFFFFFu, (uint32_t)i, PLAYER(0) + (uint32_t)i * G_GD_PLAYER_SIZE + 0x34u, 0);
            }
        } else {
            DBG_I32(G_HUD_ALT_STATE) = 1;
        }
        break;
    }
    case 29:
        DBG_U32(G_HUD_FLAG_D024) = 1;
        break;
    case 30:
        for (i = 0; i < 4; i++) {
            int32_t state = DBG_I32(PLAYER(i) + 200);
            if (state != 1) continue;
            if (DBG_U32(G_HUD_PAD) & 0x400u) {
                DBG_I32(G_HUD_CHEAT_TIMER) = 300;
                DBG_U32(PLAYER(i) + 0x7B8) |= (uint32_t)state << (DBG_U32(0x802013A0u) & 31u);
            }
            if (DBG_U32(G_HUD_PAD) & 0x200u) {
                DBG_I32(G_HUD_CHEAT_TIMER) = 300;
                DBG_U32(PLAYER(i) + 0x7B8) &= ~((uint32_t)state << (DBG_U32(0x802013A0u) & 31u));
            }
        }
        break;
    case 31:
        for (i = 0; i < 4; i++) {
            int32_t state = DBG_I32(PLAYER(i) + 200);
            if (state != 1) continue;
            if (DBG_U32(G_HUD_PAD) & 0x400u) {
                gdl_call_i4(FN_HUD_ITEMS_ADD, PLAYER(i), (uint32_t)state << (DBG_U32(G_HUD_SHIFT_13A4) & 31u), 0, 0);
                DBG_I32(G_HUD_CHEAT_TIMER) = 300;
            }
            if (DBG_U32(G_HUD_PAD) & 0x200u) {
                gdl_call_i4(FN_HUD_ITEMS_REMOVE, PLAYER(i), (uint32_t)state << (DBG_U32(G_HUD_SHIFT_13A4) & 31u), 0, 0);
                DBG_I32(G_HUD_CHEAT_TIMER) = 300;
            }
        }
        break;
    case 32:
        gdl_call_i4(FN_HUD_SERVICES_3F34, 0, 0, 0, 0);
        DBG_U32(G_HUD_ROWSEL) = 1;
        DBG_U32(G_HUD_EDIT) = 1;
        break;
    default:
        return;
    }
}

/* Page 7 (the amulet / health row adjust): for every player in state 1 the pad word of that player (0x200 = decrement,
 * 0x400 = increment) changes the value that the option G_HUD_OPTS+0x2c selects (health, levels, score, ...). */
/* Precise FP of this page (the eleven FP instructions of HudAndOverlayUpdate, 0x8008058C .. 0x80080774): each one is
 * reported at its raw PC with its causes; before an enabled cause traps, the original's registers there are published:
 * S0 = player record, S1 = player, S2 = its pad word, S3 = G_HUD_OPTS, S4 / S5 = the two jump tables of the option
 * switch (0x8012F768 / 0x8012F748). */
static void hud_pad_publish(int32_t i)
{
    gdl_guest_gpr_out_set(16u, (uint64_t)(int64_t)(int32_t)PLAYER(i));
    gdl_guest_gpr_out_set(17u, (uint64_t)(int64_t)i);
    gdl_guest_gpr_out_set(18u, (uint64_t)(int64_t)(int32_t)(G_HUD_PAD + 4u * (uint32_t)i));
    gdl_guest_gpr_out_set(19u, (uint64_t)(int64_t)(int32_t)G_HUD_OPTS);
    gdl_guest_gpr_out_set(20u, UINT64_C(0xFFFFFFFF8012F768));
    gdl_guest_gpr_out_set(21u, UINT64_C(0xFFFFFFFF8012F748));
}
static void hud_pad_report(int32_t i, uint32_t causes, uint32_t pc)
{
    const uint32_t e = gdl_guest_fcr31_read32();
    const uint32_t enabled = (((e >> 11) & 1u) ? GDL_FP_INVALID : 0u) | (((e >> 10) & 1u) ? GDL_FP_DIVZERO : 0u) |
                             (((e >> 9) & 1u) ? GDL_FP_OVERFLOW : 0u) | (((e >> 8) & 1u) ? GDL_FP_UNDERFLOW : 0u) |
                             (((e >> 7) & 1u) ? GDL_FP_INEXACT : 0u);

    if (causes & enabled)
        hud_pad_publish(i);
    gdl_guest_fp_instruction(causes, pc);
}
/* ADD.S / SUB.S: the host causes, and Invalid for a NaN operand */
static float hud_pad_op(float (*op)(float, float), float a, float b, int32_t i, uint32_t pc)
{
    uint32_t causes = (gfp_isnan(a) || gfp_isnan(b)) ? GDL_FP_INVALID : 0u;
    const float r = gfp_host(op, a, b, &causes);

    hud_pad_report(i, causes, pc);
    return r;
}
/* C.LT.S (le = 0) / C.LE.S (le = 1) into fcc0: a NaN operand is Invalid (a trap leaves fcc0 unwritten) */
static int hud_pad_cmp(int le, float a, float b, int32_t i, uint32_t pc)
{
    const int nan = gfp_isnan(a) || gfp_isnan(b);
    const int v = !nan && (le ? a <= b : a < b);

    hud_pad_report(i, nan ? GDL_FP_INVALID : 0u, pc);
    gdl_guest_fcc_write(0u, (uint32_t)v);
    return v;
}
/* CVT.S.W: Inexact when the integer has no exact float */
static float hud_pad_cvt(int32_t v, int32_t i, uint32_t pc)
{
    uint32_t causes = 0u;
    const float r = gfp_h_cvt_s_w(v, &causes);

    hud_pad_report(i, causes, pc);
    return r;
}

static void hud_enter_pad_page(void)
{
    int32_t i;

    for (i = 0; i < 4; i++) {
        uint32_t pl = PLAYER(i);
        float one = gdl_bits_float(0x3F800000u), zero = 0.0f;

        if (DBG_I32(pl + 200) != 1) continue;
        if (DBG_U32(G_HUD_PAD + 4u * (uint32_t)i) & 0x200u) {
            uint32_t m = (uint32_t)OPT(0x2c);
            if (m < 7u) {
                switch (m) {
                case 0: { /* the store of the difference is in the delay slot after the compare */
                    hud_pad_publish(i); /* the trap bank is live across the TRUNC.W.S of the callee as well */
                    int32_t v = game_debug_8007f4c0(i);
                    float f = hud_pad_op(gfp_h_sub, DBG_F32(pl + 0x758), hud_pad_cvt(v, i, 0x8008058Cu), i, 0x80080590u);
                    int low = hud_pad_cmp(1, f, zero, i, 0x80080594u);
                    DBG_F32(pl + 0x758) = f;
                    if (low) DBG_F32(pl + 0x758) = one;
                    break;
                }
                case 1: {
                    int32_t d = game_debug_8007f424(i);
                    int32_t v = (int32_t)((uint32_t)DBG_I32(pl + 0x764) - (uint32_t)d);
                    DBG_I32(pl + 0x764) = v;
                    if (v < 0) DBG_I32(pl + 0x764) = 0;
                    break;
                }
                case 2:
                    gdl_call_i4(FN_HUD_LEVELS_ADD, (uint32_t)i, 0xFFFFFFFFu, 0, 0);
                    break;
                case 3: {
                    int32_t d = game_debug_8007f3c0(i);
                    int32_t v = (int32_t)((uint32_t)DBG_I32(pl + 0x7B0) - (uint32_t)d);
                    DBG_I32(pl + 0x7B0) = v;
                    if (v < 0) DBG_I32(pl + 0x7B0) = 0;
                    break;
                }
                case 4: {
                    int32_t v = DBG_I32(pl + 0x774) - 1;
                    DBG_I32(pl + 0x774) = v;
                    if (v < 0) DBG_I32(pl + 0x774) = 0;
                    break;
                }
                case 5: {
                    int32_t v = DBG_I32(pl + 0x778);
                    if (v > 0) DBG_I32(pl + 0x778) = v - 1;
                    break;
                }
                default: {
                    float f = DBG_F32(pl + 0x75C);
                    if (hud_pad_cmp(0, zero, f, i, 0x8008062Cu))
                        DBG_F32(pl + 0x75C) = hud_pad_op(gfp_h_sub, f, one, i, 0x80080638u);
                    break;
                }
                }
            }
        }
        if (DBG_U32(G_HUD_PAD + 4u * (uint32_t)i) & 0x400u) {
            uint32_t m = (uint32_t)OPT(0x2c);
            switch (m) {
            case 0: {
                hud_pad_publish(i); /* the trap bank is live across the TRUNC.W.S of the callee as well */
                int32_t v = game_debug_8007f4c0(i);
                float f1 = hud_pad_cvt(v, i, 0x80080680u);
                float f3 = hud_pad_op(gfp_h_add, DBG_F32(pl + 0x758), f1, i, 0x80080684u);
                float f2 = hud_pad_op(gfp_h_add, DBG_F32(pl + 0x8B4), f1, i, 0x8008068Cu);
                float f0 = hud_pad_op(gfp_h_sub, DBG_F32(pl + 0x8BC), f1, i, 0x80080694u);
                DBG_F32(pl + 0x758) = f3;
                DBG_F32(pl + 0x8B4) = f2;
                DBG_F32(pl + 0x8BC) = f0;
                break;
            }
            case 1: {
                int32_t v = game_debug_8007f424(i);
                DBG_I32(pl + 0x764) = (int32_t)((uint32_t)DBG_I32(pl + 0x764) + (uint32_t)v);
                break;
            }
            case 2:
                gdl_call_i4(FN_HUD_LEVELS_ADD, (uint32_t)i, 1, 0, 0);
                continue;
            case 3: {
                int32_t v = game_debug_8007f3c0(i);
                int32_t a = (int32_t)((uint32_t)DBG_I32(pl + 0x7B0) + (uint32_t)v);
                DBG_I32(pl + 0x7B0) = a;
                if (99999 < a) DBG_I32(pl + 0x7B0) = 99999;
                break;
            }
            case 4: {
                int32_t limit = DBG_I32(0x8021CE94u);
                int32_t a = DBG_I32(pl + 0x774) + 1;
                DBG_I32(pl + 0x774) = a;
                if (limit < a) DBG_I32(pl + 0x774) = limit;
                break;
            }
            case 5: {
                int32_t v = DBG_I32(pl + 0x778);
                if (v < DBG_I32(0x8021CE88u)) {
                    DBG_U32(pl + 0x77C + 4u * (uint32_t)v) = 0;
                    DBG_I32(pl + 0x778) = DBG_I32(pl + 0x778) + 1;
                }
                break;
            }
            case 6: {
                float f = DBG_F32(pl + 0x75C);
                if (hud_pad_cmp(0, f, gdl_bits_float(0x42C80000u), i, 0x80080768u))
                    DBG_F32(pl + 0x75C) = hud_pad_op(gfp_h_add, f, one, i, 0x80080774u);
                break;
            }
            default:
                break;
            }
        }
    }
}

/* 0x8007F608 HudAndOverlayUpdate
 * The debug options display: request / leave, the page and value keys, the apply keys.  Does nothing while G_HUD_SKIP
 * is set. */
void HudAndOverlayUpdate(void)
{
    GDL_SAVED_OWN(0x00FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 (saved_width_own.py) */
    uint32_t key;

    if (DBG_U32(G_HUD_SKIP) != 0) return;

    if (DBG_U32(G_HUD_FLAGS_A) & 1u) {
        if (!((uint32_t)PAGE < 33u)) PAGE = 0;
        if (PAGE < 8 && !(DBG_U32(G_GD_GAME_STATE) & 0x4000u)) PAGE = 8;
        DBG_U32(G_HUD_ACTIVE) = 1;
        DBG_U32(G_HUD_ROWSEL) = 0;
        CURSOR = game_debug_8007eef4(1);
        gdl_call_i4(FN_HUD_OPTIONS_LOAD, 0, 0, 0, 0);
        DBG_U32(G_HUD_FLAG_D024) = 0;
        DBG_U32(G_HUD_COUNT_1380) = 0;
        DBG_U32(0x802013A0u) = 0;
        DBG_U32(G_HUD_SHIFT_13A4) = 0;
        DBG_U32(G_HUD_FLAG_D034) = (DBG_U32(G_GD_GAME_STATE) >> 15) & 1u;
        if ((uint32_t)(PAGE - 1) < 3u) game_debug_8007f04c(0);
    } else if (!(DBG_U32(G_HUD_FLAGS_B) & 1u)) {
        int32_t active = DBG_I32(G_HUD_ACTIVE);
        DBG_U32(G_HUD_ROWSEL) = 0;
        if (active != 0) {
            gdl_call_i4(FN_HUD_SERVICES_3F34, 0, 0, 0, 0);
            DBG_U32(G_HUD_ACTIVE) = 0;
        }
    }

    if (DBG_I32(G_HUD_ACTIVE) != 0) gdl_call_i4(FN_HUD_OPTIONS_SCREEN, 0, 0, 0, 0);

    if (DBG_U32(G_HUD_ROWSEL) != 0) {
        int32_t page = PAGE;
        if (page == 26) {
            if (DBG_U32(G_HUD_EDIT) != 0 && (DBG_U32(G_HUD_PAD_HELD) & 0x600u) == 0) DBG_U32(G_HUD_EDIT) = 0;
        } else if (page == 32) {
            if (DBG_U32(G_HUD_EDIT) != 0 && (DBG_U32(G_HUD_PAD_HELD) & 0x600u) == 0) DBG_U32(G_HUD_EDIT) = 0;
            if (DBG_U32(G_HUD_PAD) & 0x20u) {
                int32_t v = DBG_I32(G_HUD_SCROLL_13A8) - 30;
                DBG_I32(G_HUD_SCROLL_13A8) = v;
                if (v < 0) DBG_I32(G_HUD_SCROLL_13A8) = 0;
            }
            if (DBG_U32(G_HUD_PAD) & 0x80u) {
                int32_t v = DBG_I32(G_HUD_SCROLL_13A8) + 30, n;
                DBG_I32(G_HUD_SCROLL_13A8) = v;
                n = (int32_t)gdl_call_i4(FN_HUD_EEPROM_WORD, 76, 0, 0, 0);
                if (!(v < n)) DBG_I32(G_HUD_SCROLL_13A8) = 0;
            }
        } else {
            return;
        }
        if (DBG_U32(G_HUD_PAD) & 0x800u) {
            gdl_call_i4(FN_HUD_SERVICES_3F34, 0, 0, 0, 0);
            DBG_U32(G_HUD_ROWSEL) = 0;
        }
        return;
    }

    if (DBG_I32(G_HUD_ACTIVE) == 0) {
        if (OPT(0x3c) != 0 && OPT(0x44) == 3) game_debug_8007f04c(1);
        return;
    }

    key = PAD0 & 0xAAu;
    if (key == 2u) {
        hud_page_previous();
    } else if (key == 8u) {
        hud_page_next();
    } else if (key == 0x20u) {
        if ((uint32_t)PAGE < 33u) hud_key_decrement(PAGE);
        gdl_call_i4(FN_HUD_OPTIONS_SAVE, 0, 0, 0, 0);
    } else if (key == 0x80u) {
        if ((uint32_t)PAGE < 33u) hud_key_increment(PAGE);
        gdl_call_i4(FN_HUD_OPTIONS_SAVE, 0, 0, 0, 0);
    }

    {
        uint32_t pad = PAD0;
        if (!(pad & 0x400u)) {
            int32_t page = PAGE;
            if (page != 7) {
                if ((uint32_t)(page - 30) >= 2u) return;
                if (!(pad & 0x200u)) return;
            }
        }
        if ((uint32_t)PAGE >= 33u) return;
        hud_apply(PAGE);
    }
}
