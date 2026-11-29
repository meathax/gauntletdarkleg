/* Module game_debug (0x80079F44 .. 0x80080B70), part 5: the amulet / item table display (page 26 of the debug options,
 * 0x8007DC48): the counters of the slot table, the groups of four halfword values with their labels in two columns and
 * the totals. */
#include "gdl_fp.h"
#include "debug_a.h"

#define OPT(off) DBG_I32(G_HUD_OPTS + (off))
#define H16(a) ((uint32_t)(int32_t)GVAR(int16_t, (a)))

/* DebugTextLine(col, line, fmt, a3, stack...) */
static void text(int32_t col, int32_t line, uint32_t fmt, uint32_t a3, unsigned nstack, const uint32_t *st)
{
    gdl_guest_regs r = { { 0 } };
    unsigned i;

    r.a[0] = (uint32_t)col;
    r.a[1] = (uint32_t)line;
    r.a[2] = fmt;
    r.a[3] = a3;
    for (i = 0; i < nstack; i++) r.stack[i] = st[i];
    r.stack_words = nstack;
    gdl_guest_call(FN_DBG_TEXT_LINE, &r);
}

static void text0(int32_t col, int32_t line, uint32_t fmt)
{
    text(col, line, fmt, 0, 0, 0);
}

/* a group of four halfwords at p whose sum (game_debug_8007daec) has a non-zero low half */
static int group_nonzero(uint32_t p)
{
    return (uint16_t)game_debug_8007daec(GPTR(const uint16_t, p)) != 0;
}

/* rows of a table of 8-byte groups (labels in a table of string pointers): a row for every non-zero group; the first
 * printed row uses the string `first` as its a3 prefix, the later ones `other`. */
static void table_rows(int32_t col, int32_t *line, uint32_t p, uint32_t labels, int32_t count, uint32_t fmt, uint32_t first, uint32_t other)
{
    int32_t i;
    int first_row = 1;

    for (i = 0; i < count; i++, p += 8, labels += 4) {
        uint32_t st[5];
        int32_t at;

        if (!group_nonzero(p)) continue;
        at = *line;
        *line = at + 1;
        st[0] = DBG_U32(labels);
        st[1] = H16(p);
        st[2] = H16(p + 2);
        st[3] = H16(p + 4);
        st[4] = H16(p + 6);
        text(col, at, fmt, first_row ? first : other, 5, st);
        first_row = 0;
    }
}

/* a single group row.  With a label the group is four stack words and the label is a3; without, the first halfword is a3
 * and the other three are stack words. */
static void group_row(int32_t col, int32_t *line, uint32_t p, uint32_t fmt, uint32_t label, int has_label)
{
    uint32_t st[4];
    int32_t at;

    if (!group_nonzero(p)) return;
    at = *line;
    *line = at + 1;
    if (has_label) {
        st[0] = H16(p); st[1] = H16(p + 2); st[2] = H16(p + 4); st[3] = H16(p + 6);
        text(col, at, fmt, label, 4, st);
    } else {
        st[0] = H16(p + 2); st[1] = H16(p + 4); st[2] = H16(p + 6);
        text(col, at, fmt, H16(p), 3, st);
    }
}

/* 0x8007DC48 */
void game_debug_8007dc48(void)
{
    GDL_SAVED_OWN(0x00FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 (saved_width_own.py) */
    int32_t line = 2, s7, count;
    int32_t col = 1;
    int32_t i, s1;
    uint32_t p;
    static const uint32_t pairs[][2] = {
        { 0x8012F1B4u, 0x80201540u }, { 0x8012F1C4u, 0x80201560u }, { 0x8012F1D4u, 0x80201558u }, { 0x8012F1E4u, 0x80201588u },
        { 0x8012F1F4u, 0x80201590u }, { 0x8012F204u, 0x802016A0u }, { 0x8012F214u, 0x802016A8u }, { 0x8012F224u, 0x80201568u },
        { 0x8012F234u, 0x802015D0u }, { 0x8012F244u, 0x802015C0u }, { 0x8012F254u, 0x802015C8u }, { 0x8012F264u, 0x802016C8u },
        { 0x8012F274u, 0x802016D0u }, { 0x8012F284u, 0x80201550u }, { 0x8012E834u, 0x80201548u }, { 0x8012F294u, 0x802015B8u },
        { 0x8012F2A4u, 0x80201648u }, { 0x8012E80Cu, 0x80201650u }, { 0x8012E7FCu, 0x80201658u }, { 0x8012F2B4u, 0x80201660u },
        { 0x8012F2C4u, 0x80201668u }, { 0x8012F2D4u, 0x802016B0u }, { 0x8012F2E4u, 0x802016B8u }, { 0x8012F2F4u, 0x802016C0u },
        { 0x8012F304u, 0x802016F0u }, { 0x8012F314u, 0x80201700u }, { 0x8012F324u, 0x802016F8u }, { 0x8012F334u, 0x80201680u },
    };
    static const uint32_t pairs2[][2] = {
        { 0x8012F3A4u, 0x802014E8u }, { 0x8012F3B4u, 0x80201678u }, { 0x8012F3C4u, 0x80201570u }, { 0x8012F3D4u, 0x80201500u },
        { 0x8012F3E4u, 0x80201578u }, { 0x8012F3F4u, 0x802014F8u }, { 0x8012F404u, 0x80201580u }, { 0x8012F414u, 0x80201640u },
        { 0x8012F424u, 0x80201670u },
    };

    gdl_call_i4(FN_DBG_SERVICES_3F58, 0x9C00u, 0, 0, 0);
    if (OPT(0x58) != 0) gdl_call_i4(0x8007C7F8u, 0, 0, 0, 0);

    /* count the transmitters by kind */
    {
        int32_t only_used = OPT(0x58);
        uint32_t rec = G_GD_TRANSMITTERS;

        GVAR(uint16_t, 0x802013C0u) = 0;
        GVAR(uint16_t, 0x802014E0u) = 0;
        GVAR(uint16_t, 0x802014F2u) = GVAR(uint16_t, 0x8021CDC4u);
        GVAR(uint16_t, 0x802014F4u) = GVAR(uint16_t, 0x8021CD8Cu);
        count = DBG_I32(G_GD_TRANSMITTER_COUNT);
        for (i = 0; i < count; i++, rec += 28) {
            if (only_used != 0 && GVAR(int16_t, rec + 2) == 0) continue;
            if (GVAR(int16_t, rec) == 0) GVAR(uint16_t, 0x802013C0u)++;
            else GVAR(uint16_t, 0x802014E0u)++;
        }
    }
    game_debug_8007db1c();

    /* the 31 halfword counters: 20 on the first row, 11 on the next */
    text0(col, line, 0x8012EF4Cu);
    line = line + 1;
    for (i = 0; i < 20; i++, col += 3) {
        int32_t v = GVAR(int16_t, 0x802015D8u + 2u * (uint32_t)i);
        text(col, line, v < 100 ? 0x8012EF8Cu : 0x8012EF88u, (uint32_t)v, 0, 0);
    }
    col = 1;
    line = line + col;
    for (; i < 31; i++, col += 3) {
        int32_t v = GVAR(int16_t, 0x802015D8u + 2u * (uint32_t)i);
        text(col, line, v < 100 ? 0x8012EF8Cu : 0x8012EF88u, (uint32_t)v, 0, 0);
    }
    col = 1;
    s7 = line + 2;
    text0(col, s7, 0x8012EF90u);
    line = line + 3;
    text0(col, line, 0x8012EFB0u);
    line = line + col;

    group_row(col, &line, 0x802013D0u, 0x8012EFD0u, 0, 0);
    group_row(1, &line, 0x802013C8u, 0x8012EFF0u, 0, 0);
    table_rows(col, &line, 0x802013B0u, 0x80155594u, 2, 0x8012F010u, 0x8012F028u, 0x8012F030u);
    group_row(col, &line, 0x80201698u, 0x8012F038u, 0, 0);
    {
        int first_row = 1;
        for (p = 0x80201428u; p < 0x80201428u + 100u; p += 10u) {
            uint32_t st[5];
            int32_t at;
            if (!group_nonzero(p)) continue;
            at = line;
            line = at + 1;
            st[0] = H16(p + 8); st[1] = H16(p); st[2] = H16(p + 2); st[3] = H16(p + 4); st[4] = H16(p + 6);
            text(col, at, 0x8012F058u, first_row ? 0x8012F070u : 0x8012F07Cu, 5, st);
            first_row = 0;
        }
    }
    table_rows(col, &line, 0x802013D8u, 0x8015559Cu, 5, 0x8012F088u, 0x8012F0A0u, 0x8012E740u);
    table_rows(col, &line, 0x80201490u, 0x801555B0u, 4, 0x8012F0A8u, 0x8012F0C0u, 0x8012F0C8u);
    table_rows(col, &line, 0x80201400u, 0x801555C0u, 5, 0x8012F088u, 0x8012F0D0u, 0x8012F0DCu);
    table_rows(col, &line, 0x80201508u, 0x801555D4u, 7, 0x8012F088u, 0x8012F0E8u, 0x8012F030u);
    group_row(col, &line, 0x802016D8u, 0x8012F0F0u, 0x8012F104u, 1);
    group_row(col, &line, 0x802016E0u, 0x8012F0F0u, 0x8012F114u, 1);
    group_row(col, &line, 0x802016E8u, 0x8012F0F0u, 0x8012F124u, 1);

    /* the second column */
    col = 32;
    text0(col, s7, 0x8012F134u);
    line = s7 + 1;
    text0(col, line, 0x8012F154u);
    line = line + 1;
    s1 = 0;
    for (i = 0; i < 4; i++) s1 += (int16_t)game_debug_8007daec(GPTR(const uint16_t, 0x80201598u + 8u * (uint32_t)i));
    if (s1 != 0) {
        text0(col, line, 0x8012F174u);
        line = line + 1;
    }
    for (i = 0; i < 4; i++)
        game_debug_8007dbb0(col, &line, (int32_t)DBG_U32(0x801555F0u + 4u * (uint32_t)i), GPTR(const int16_t, 0x80201598u + 8u * (uint32_t)i));
    text0(col, line, 0x8012F194u);
    line = line + 1;
    for (i = 0; i < 28; i++) game_debug_8007dbb0(col, &line, (int32_t)pairs[i][0], GPTR(const int16_t, pairs[i][1]));
    s1 = 0;
    for (i = 0; i < 6; i++) s1 += (int16_t)game_debug_8007daec(GPTR(const uint16_t, 0x802014B0u + 8u * (uint32_t)i));
    s1 += (int16_t)game_debug_8007daec(GPTR(const uint16_t, 0x80201688u));
    s1 += (int16_t)game_debug_8007daec(GPTR(const uint16_t, 0x80201690u));
    if (s1 != 0) {
        text0(col, line, 0x8012F344u);
        line = line + 1;
    }
    for (i = 0; i < 6; i++)
        game_debug_8007dbb0(col, &line, (int32_t)DBG_U32(0x80155600u + 4u * (uint32_t)i), GPTR(const int16_t, 0x802014B0u + 8u * (uint32_t)i));
    game_debug_8007dbb0(col, &line, (int32_t)0x8012F364u, GPTR(const int16_t, 0x80201688u));
    game_debug_8007dbb0(col, &line, (int32_t)0x8012F374u, GPTR(const int16_t, 0x80201690u));
    text0(col, line, 0x8012F384u);
    line = line + 1;
    for (i = 0; i < 9; i++) game_debug_8007dbb0(col, &line, (int32_t)pairs2[i][0], GPTR(const int16_t, pairs2[i][1]));
    line = line + 1;
    if (!(line < 43)) {
        line = 42;
        col = 1;
    }
    {
        static const uint32_t last[6][2] = { { 0x8012F434u, 0x802013ACu }, { 0x8012F444u, 0x802013C0u }, { 0x8012F454u, 0x802014E0u },
                                              { 0x8012F464u, 0x802014F2u }, { 0x8012F474u, 0x802014F4u }, { 0x8012F484u, 0x802014F0u } };
        for (i = 0; i < 6; i++) {
            int32_t at = line;
            line = at + 1;
            text(col, at, last[i][0], H16(last[i][1]), 0, 0);
        }
    }
    gdl_call_i4(FN_DBG_SERVICES_3F58, 0xFFFFFFFFu, 0, 0, 0);
}
