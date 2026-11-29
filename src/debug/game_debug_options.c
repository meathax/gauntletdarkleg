/* Module game_debug (0x80079F44 .. 0x80080B70), part 4: the debug options screen (0x8007A7EC): one text row per option
 * of the options record, the transmitter page, the cheat bit pages and the scroll offset. */
#include "gdl_fp.h"
#include "debug_a.h"

#define OPT(off) DBG_I32(G_HUD_OPTS + (off))
#define STR(a) ((uint32_t)(a))

/* DebugTextLine(2, row, format, arg) */
static void row(int32_t line, uint32_t fmt, uint32_t arg)
{
    gdl_call_i4(FN_DBG_TEXT_LINE, 2, (uint32_t)line, fmt, arg);
}

/* the string pointer at index `i` of a pointer table */
static uint32_t table_str(uint32_t table, int32_t i)
{
    return DBG_U32(table + ((uint32_t)i << 2));
}

/* 0x8007A7EC
 * Draw the options screen: while no row is being edited every row is printed after the display selection of its slot
 * (game_debug_8007a6a8); with a row being edited the amulet table (page 26) or the passport list (page 32) is drawn
 * instead. */
void game_debug_8007a7ec(void)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    int32_t v;
    uint32_t p;

    gdl_call_i4(FN_HUD_OPTIONS_LOAD, 0, 0, 0, 0);
    if (DBG_U32(G_HUD_ROWSEL) != 0) {
        int32_t page = DBG_I32(G_HUD_PAGE);
        if (page == 26) gdl_call_i4(0x8007DC48u, 0, 0, 0, 0);
        else if (page == 32) gdl_call_i4(0x8007EBB4u, 0, 0, 0, 0); /* PassportDebugList */
        return;
    }

    game_debug_8007a6a8(0);
    row(4, 0x8012E910u, DBG_U32(G_HUD_FLAG_D034) != 0 ? 0x8012E920u : 0x8012E928u);
    game_debug_8007a6a8(1);
    row(5, 0x8012E930u, DBG_U32(G_HUD_CURSOR));
    game_debug_8007a6a8(2);
    row(6, 0x8012E940u, 0);
    game_debug_8007a6a8(3);
    row(7, 0x8012E950u, DBG_U32(G_HUD_CURSOR));
    game_debug_8007a6a8(5);
    row(8, 0x8012E968u, DBG_U32(0x8021D4A4u) != 0 ? 0x8012E974u : 0x8012E97Cu);
    game_debug_8007a6a8(6);
    row(9, 0x8012E984u, DBG_U32(0x8021D478u) != 0 ? 0x8012E990u : 0x8012E99Cu);
    game_debug_8007a6a8(7);
    row(10, 0x8012E9A8u, table_str(0x801551ECu, OPT(0x2C)));
    game_debug_8007a6a8(9);
    row(12, 0x8012E9B8u, table_str(0x801551B0u, OPT(0x10)));
    game_debug_8007a6a8(10);
    row(13, 0x8012E9CCu, table_str(0x80155190u, OPT(0x0C)));
    game_debug_8007a6a8(11);
    row(14, 0x8012E9DCu, table_str(0x801551C0u, OPT(0x1C)));
    game_debug_8007a6a8(12);
    row(15, 0x8012E9ECu, OPT(0x20) != 0 ? 0x8012EA00u : 0x8012EA08u);
    game_debug_8007a6a8(13);
    row(16, 0x8012EA10u, DBG_U32(0x8021D474u) != 0 ? 0x8012EA00u : 0x8012EA08u);
    game_debug_8007a6a8(14);
    row(17, 0x8012EA20u, DBG_U32(0x8021D490u) != 0 ? 0x8012EA2Cu : 0x8012EA38u);
    game_debug_8007a6a8(15);
    row(18, 0x8012EA44u, table_str(0x801551A0u, OPT(0x44)));
    game_debug_8007a6a8(16);
    v = (OPT(0x3C) != 0 ? 2 : 0);
    if (OPT(0x4C) != 0) v += 1;
    row(19, 0x8012EA50u, table_str(0x80155230u, v));
    game_debug_8007a6a8(17);
    row(20, 0x8012EA60u, DBG_U32(0x8021D498u) != 0 ? 0x8012EA70u : 0x8012EA78u);
    game_debug_8007a6a8(18);
    row(21, 0x8012EA80u, DBG_U32(0x8021D488u) != 0 ? 0x8012EA88u : 0x8012E6B0u);
    game_debug_8007a6a8(19);
    v = DBG_I32(G_HUD_MSG_NUMBER);
    row(22, v < 0 ? 0x8012EA90u : 0x8012EAA4u, (uint32_t)v);
    game_debug_8007a6a8(20);
    row(23, 0x8012EAB8u, DBG_U32(G_HUD_ITEM_139C));
    game_debug_8007a6a8(21);
    row(24, 0x8012EACCu, table_str(0x8015520Cu, OPT(0x50)));
    game_debug_8007a6a8(22);
    row(25, 0x8012EAE0u, table_str(0x80155220u, OPT(0x5C)));
    game_debug_8007a6a8(23);
    row(26, 0x8012EAECu, table_str(0x801551DCu, OPT(0x04)));
    game_debug_8007a6a8(24);
    row(27, 0x8012EAFCu, OPT(0x08) != 0 ? 0x8012EB0Cu : 0x8012EB10u);
    game_debug_8007a6a8(25);
    row(28, 0x8012EB14u, 0);
    game_debug_8007a6a8(26);
    row(30, 0x8012EB24u, DBG_U32(0x8021D4A8u) != 0 ? 0x8012EB30u : 0x8012EB38u);
    game_debug_8007a6a8(27);
    p = DBG_U32(0x80154624u);
    {
        gdl_guest_regs r = { { 0 } };
        r.a[0] = 2;
        r.a[1] = 31;
        r.a[2] = 0x8012EB40u;
        r.a[3] = p != 0 ? p + 8u : 0x8012EB5Cu;
        r.stack[0] = DBG_U32(0x80154624u) != 0 ? DBG_U32(0x80154624u) + 20u : 0x8012E6E8u;
        r.stack_words = 1;
        gdl_guest_call(FN_DBG_TEXT_LINE, &r);
    }
    game_debug_8007a6a8(28);
    row(32, 0x8012EB64u, table_str(0x80155180u, DBG_I32(0x8021D484u)));
    game_debug_8007a6a8(29);
    row(33, 0x8012EB70u, 0);
    game_debug_8007a6a8(30);
    row(35, 0x8012EB78u, gdl_guest(game_debug_8007a6fc()));
    if (DBG_I32(G_HUD_PAGE) == 30) {
        int32_t col = DBG_I32(0x802013A0u);
        int32_t ch = GVAR(int8_t, 0x80155578u + (uint32_t)col);
        gdl_call_i4(FN_DBG_SERVICES_3F58, 0x1000u, 0, 0, 0);
        gdl_call_i4(FN_DBG_TEXT_LINE, (uint32_t)(DBG_I32(0x802013A0u) + 9), 35, 0x8012EB84u, (uint32_t)ch);
    }
    game_debug_8007a6a8(31);
    row(36, 0x8012EB88u, gdl_guest(game_debug_8007a774()));
    if (DBG_I32(G_HUD_PAGE) == 31) {
        int32_t ch = GVAR(int8_t, 0x80155588u + (uint32_t)DBG_I32(G_HUD_SHIFT_13A4));
        gdl_call_i4(FN_DBG_SERVICES_3F58, 0x1000u, 0, 0, 0);
        gdl_call_i4(FN_DBG_TEXT_LINE, (uint32_t)(DBG_I32(G_HUD_SHIFT_13A4) + 12), 36, 0x8012EB84u, (uint32_t)ch);
    }
    game_debug_8007a6a8(32);
    row(37, 0x8012EB98u, DBG_U32(G_HUD_SCROLL_13A8));
    gdl_call_i4(FN_DBG_SERVICES_3F58, 0xFFFFFFFFu, 0, 0, 0);
}
