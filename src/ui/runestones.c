/* Module "runestones" (0x800527F4 .. 0x80053B8C): the runestone screen after a
 * level and the contest postcard screen.  See runestones.h. */
#include "gdl_fp.h"
#include "runestones.h"
#include "engine/mb_assets.h"
#include "engine/mb_tree.h"
#include "game/anim.h"
#include "game/pickups_hud.h"
#include "ui/text.h"

#define I32(a) GVAR(int32_t, a)
#define U32(a) GVAR(uint32_t, a)
#define F32(a) GVAR(float, a)
#define PLAYER(i) (G_PLAYERS + (uint32_t)(i) * PLAYER_RECORD_SIZE)

static float from_bits(uint32_t u) { return gdl_bits_float(u); }

static void sprintf2(gaddr out, gaddr fmt, uint32_t a2, uint32_t a3) { gdl_call_i4(FN_SPRINTF_RS, out, fmt, a2, a3); }

/* hide (node flag 1) the atree node that shows object `name` of the level model */
static void hide_object(gaddr atree, gaddr name)
{
    int32_t lvl = I32(G_ITEMS_TEXMOD_LEVEL);
    uint32_t obj = (uint32_t)MBOX_FindObject(name, lvl, lvl, 1);
    gaddr node = AtreeNodeFindByObject(GVAR(gaddr, atree), obj);

    MBNodeSetFlags(GVAR(gaddr, node), 1, 0);
}

/* 0x800527F4  In the runestone display `atree`, hide each of the twelve
 * stones "RUNESTONES<realm><1..3>" (realms C, M, D, F) that no playing player
 * (state 1) has collected, and the centre stone if any is missing.  Returns 1
 * when all twelve are there. */
int32_t RunestonesHideMissing(gaddr atree)
{
    GDL_SAVED_OWN(0x40FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 fp (saved_width_own.py) */
    uint32_t owned = 0;
    int32_t all = 1, i, realm, n;

    for (i = 0; i < 4; i++)
        if (I32(PLAYER(i) + PR_STATE) == 1)
            owned |= U32(PLAYER(i) + PR_RUNESTONES);
    for (realm = 0; realm < 4; realm++) {
        for (n = 0; n < 3; n++) {
            if ((owned & (1u << (realm * 3 + n))) != 0)
                continue;
            sprintf2(G_NAME_BUFFER, STR_RUNESTONE_FMT, (uint32_t)(int32_t)GVAR(int8_t, STR_RUNESTONE_REALMS + (uint32_t)realm),
                     (uint32_t)(n + 1));
            all = 0;
            hide_object(atree, G_NAME_BUFFER);
        }
    }
    if (all == 0)
        hide_object(atree, STR_RUNESTONE_CENTRE);
    return all;
}

/* 0x80053618  Enter the contest postcard screen (game state 0x4010): stop the
 * sound, show the "contest" scene, put up the four victory pictures in their
 * two versions (both opaque), read the sweepstakes code when the sweepstakes
 * are enabled (7 pages) and start the "postcard" sound stream.  The first
 * page is shown 30 s, can be skipped after 30 s and the skip switch is read
 * after 2 s.  Returns 1. */
int32_t PostcardStart(void)
{
    GDL_SAVED_OWN(0x00FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 (saved_width_own.py) */
    int32_t i;

    I32(G_GAME_STATE) = 0x4010;
    I32(G_PAUSED) = 0;
    I32(G_POSTCARD_PAGE) = 0;
    F32(G_POSTCARD_PAGE_TIME) = 30.0f;
    gdl_call_i4(FN_SOUND_STOP_ALL_RS, 0, 0, 0, 0);
    gdl_call_i4(FN_SHOW_STATIC_SCREEN, 0xFFFFFFFFu, 1, 0xFFFFFFFFu, 0);
    HudSetVisible(1);
    gdl_call_i4(FN_ATREE_FILE_LOAD, STR_CONTEST, 0, 1, 0xFFFFFFFFu);
    gdl_call_i4(FN_CAMERA_INIT_ALL, 1, 0, 0, 0);
    if (((U32(G_MAIN_OPTIONS) >> 21) & 1) != 0 && I32(G_TEXT_LANGUAGE) != 1) {
        I32(G_POSTCARD_PAGES) = 7;
        gdl_call_i4(FN_POSTCARD_CODE, G_POSTCARD_CODE, 0, 0, 0);
    } else {
        for (i = 0; i < 5; i++)
            gdl_call_i4(FN_MISSILES_STUB, (uint32_t)i, 0, 0, 0);
        I32(G_POSTCARD_PAGES) = 0;
    }
    for (i = 0; i < 4; i++) {
        gaddr pos = G_POSTCARD_POS + (uint32_t)i * 8u;
        gaddr b;

        sprintf2(G_NAME_BUFFER, STR_VICTORY_FMT, (uint32_t)i, 0);
        b = MBAddBlitByName(G_NAME_BUFFER, (int16_t)I32(pos), I32(pos + 4));
        U32(G_POSTCARD_BLITS + (uint32_t)i * 4u) = b;
        GVAR(uint8_t, b + 5) = 0xFF;
        sprintf2(G_NAME_BUFFER, STR_VICTORY2_FMT, (uint32_t)i, 0);
        b = MBAddBlitByName(G_NAME_BUFFER, (int16_t)I32(pos), I32(pos + 4));
        U32(G_POSTCARD_BLITS2 + (uint32_t)i * 4u) = b;
        GVAR(uint8_t, b + 5) = 0xFF;
    }
    gdl_call_i4(FN_SOUND_STREAM_NAMED, STR_POSTCARD, 1, 0, 0);
    I32(G_POSTCARD_SKIP) = 0;
    GVAR(uint32_t, G_POSTCARD_MIN_TIME) = GVAR(uint32_t, G_POSTCARD_PAGE_TIME);
    F32(G_POSTCARD_INPUT_DELAY) = 2.0f;
    return 1;
}

/* 0x8005380C  One frame of the postcard screen.  The three timers run down by
 * G_DT; the "postcard" stream is restarted whenever no stream plays.  Once
 * the input delay is over, switch 0x800 of a playing player (state 1 or 7)
 * requests a skip.  On page 0 the victory picture fades: from 30 s to 29 s
 * the first version fades in, from 27 s to 26 s it cross-fades into the
 * second, below 26 s only the second is shown.  When the page time runs out,
 * or a skip is requested after the minimum time, the next page starts (30 s,
 * skippable after 1 s; 5 s after page 0) with the textures
 * "sweepstakes_pg<letter><n>"; after the last page the screen ends: HUD
 * hidden and 1 returned (0 while the game is paused, and 0 while the screen
 * runs).  Page 1 prints the sweepstakes code. */
int32_t PostcardUpdate(void)
{
    GDL_SAVED_OWN(0x007F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 (saved_width_own.py) */
    float dt = F32(G_DT);
    float page_time = F32(G_POSTCARD_PAGE_TIME), min_time = F32(G_POSTCARD_MIN_TIME), delay = F32(G_POSTCARD_INPUT_DELAY);
    int32_t finished = 0, i;
    int32_t alpha1, alpha2;

    page_time = page_time - dt;
    min_time = min_time - dt;
    delay = delay - dt;
    F32(G_POSTCARD_PAGE_TIME) = page_time;
    F32(G_POSTCARD_MIN_TIME) = min_time;
    F32(G_POSTCARD_INPUT_DELAY) = delay;
    if (I32(G_SOUND_STREAM_BUSY) == 0)
        gdl_call_i4(FN_SOUND_STREAM_NAMED, STR_POSTCARD, 1, 0, 0);
    if (F32(G_POSTCARD_INPUT_DELAY) <= 0.0f) {
        for (i = 0; i < 4; i++) {
            int32_t st = I32(PLAYER(i) + PR_STATE);

            if ((st == 1 || st == 7) && (U32(G_PLAYER_SWITCHES_RAW + (uint32_t)i * 4u) & 0x800) != 0)
                I32(G_POSTCARD_SKIP) = 1;
        }
    }
    alpha1 = 0;
    alpha2 = 0xFF;
    if (I32(G_POSTCARD_PAGE) == 0) {
        float t = F32(G_POSTCARD_PAGE_TIME);
        const float t29 = from_bits(0x41E80000u), t27 = from_bits(0x41D80000u), t26 = from_bits(0x41D00000u);
        const float f255 = from_bits(0x437F0000u);

        if (t29 < t) {
            alpha1 = (int32_t)((t - t29) * f255);
        } else if (!(t27 < t)) {
            if (t26 < t) {
                float a = t27 - t, b = t - t26;

                alpha1 = (int32_t)(a * f255);
                alpha2 = (int32_t)(b * f255);
            } else {
                alpha1 = 0xFF;
                alpha2 = 0;
                for (i = 0; i < 5; i++)
                    gdl_call_i4(FN_MISSILES_STUB, (uint32_t)i, 0, 0, 0);
            }
        }
    }
    for (i = 0; i < 4; i++) {
        GVAR(uint8_t, U32(G_POSTCARD_BLITS + (uint32_t)i * 4u) + 5) = (uint8_t)alpha1;
        GVAR(uint8_t, U32(G_POSTCARD_BLITS2 + (uint32_t)i * 4u) + 5) = (uint8_t)alpha2;
    }
    if (F32(G_POSTCARD_PAGE_TIME) <= 0.0f || (F32(G_POSTCARD_MIN_TIME) <= 0.0f && I32(G_POSTCARD_SKIP) != 0)) {
        float t = 1.0f;
        int32_t page;

        I32(G_POSTCARD_SKIP) = 0;
        if (I32(G_POSTCARD_PAGE) == 0)
            t = 5.0f;
        F32(G_POSTCARD_MIN_TIME) = t;
        F32(G_POSTCARD_INPUT_DELAY) = t;
        F32(G_POSTCARD_PAGE_TIME) = 30.0f;
        page = I32(G_POSTCARD_PAGE) + 1;
        I32(G_POSTCARD_PAGE) = page;
        if (page < I32(G_POSTCARD_PAGES)) {
            for (i = 0; i < 4; i++) {
                int8_t letter = GVAR(int8_t, STR_PAGE_LETTERS + (uint32_t)I32(G_POSTCARD_PAGE) - 1u);

                sprintf2(G_NAME_BUFFER, STR_SWEEPSTAKES_FMT, (uint32_t)(int32_t)letter, (uint32_t)i);
                MBBlitSetTextureByName(U32(G_POSTCARD_BLITS + (uint32_t)i * 4u), G_NAME_BUFFER);
            }
        } else {
            finished = 1;
        }
    }
    if (I32(G_POSTCARD_PAGE) == 1) {
        gaddr frame = gdl_guest_frame(0x38);
        float scale = 1.0f;

        /* the argument area of TextPrintfScaled: scale, then the format (the code itself, no printf arguments) */
        GVAR(uint32_t, frame + 0x10) = gdl_fbits(scale);
        GVAR(gaddr, frame + 0x14) = G_POSTCARD_CODE;
        TextPrintfScaled(-0x138, 300, 7, 0xFFFFFFu, scale, G_POSTCARD_CODE);
        gdl_guest_frame_release();
    }
    if (I32(G_PAUSED) == 0 && finished) {
        HudSetVisible(0);
        return 1;
    }
    return 0;
}

/* ---- RunestonesUpdate (0x80052984) ---- */

void RunePlayersCentre(gaddr out); /* 0x80052570 (game/world.h) */

static uint32_t rs_call(gaddr fn, uint32_t a0, uint32_t a1, uint32_t a2, uint32_t a3)
{
    return gdl_call_i4(fn, a0, a1, a2, a3);
}
/* the stone display's per-frame work: update its animation, the camera follows the players */
static void rs_tail(void)
{
    rs_call(FN_RS_ATREE_UPDATE, RS_ATREE_A, 0, 0, 0);
    rs_call(FN_RS_CAMERA_FOLLOW, 0, 0, 0, 0);
    if (I32(RS_LEVEL) == 0x26)
        rs_call(FN_RS_ATREE_UPDATE, RS_ATREE_B, 0, 0, 0);
}
/* the text of the screen: reveal message `msg` line RS_LINE with the budget of the fields counted so far.  Returns 1
 * when the line was revealed completely and the pause after it is over (the next line starts), else 0. */
static void rs_text(int32_t msg, float retry)
{
    int32_t r;
    if (msg < 0) {
        I32(RS_LINE) = -1;
        F32(RS_TIMER) = F32(G_GAME_TIME);
        return;
    }
    r = (int32_t)rs_call(FN_RS_TEXT_REVEAL, (uint32_t)msg, U32(RS_LINE), (uint32_t)(I32(RS_CLOCK) >> 1), 0x10);
    if (r > 0) {
        if (I32(RS_HOLD) < 0x3C) {
            I32(RS_HOLD) = I32(RS_HOLD) + I32(G_FIELDS_THIS_FRAME);
        } else {
            I32(RS_HOLD) = 0;
            I32(RS_CLOCK) = 0;
            I32(RS_LINE) = I32(RS_LINE) + 1;
            rs_call(FN_RS_CAMERA_FOLLOW, 0, 1, 0, 0);
        }
    } else if (r < 0) {
        F32(RS_TIMER) = F32(G_GAME_TIME) + retry;
        I32(RS_LINE) = -1;
    }
}

/* the common start of the text states: advance the field counter */
static int32_t rs_clock(void)
{
    I32(RS_CLOCK) = I32(RS_CLOCK) + I32(G_FIELDS_THIS_FRAME);
    return I32(RS_LINE);
}

/* the state advances when the wait is over: reset the text counters */
static void rs_next_line(void)
{
    I32(RS_HOLD) = 0;
    I32(RS_LINE) = 0;
    I32(RS_CLOCK) = 0;
    I32(RS_STATE) = I32(RS_STATE) + 1;
}

/* 0x80052984  The runestone screen after a level (state RS_STATE 1 .. 11, 0 off): shows the wizard and, for level 0x26,
 * the second display of the runestones the players have, tells what the realm's runestones and the players' items
 * allow (c: 0 none, 1 some, 2 all, 3 all with two or more of the realm's second count), types the text of the screen
 * line by line (messages 0x80 .. 0x95 by level and result, 0x3C fields hold after a line, the camera follows the next
 * player) and moves through the states: 1, 2 wait, 3 build the wizard display (and for level 0x26 the stone display,
 * RunestonesHideMissing), 4 fade it in (alpha 255 down by 4 per call, then the screen's sound), 5, 6, 7 the text, 8
 * the countdown (0x78 fields, 0xF0 with the stone display), 9 .. 11 the display keeps animating and the players'
 * flash states start (FlashStateInit) once the countdown is below 0x15. */
void RunestonesUpdate(void)
{
    GDL_SAVED_OWN(0x001F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(0x40);
    gaddr vec = frame + 0x18;
    uint32_t held = 0, items = 0;
    uint32_t mask;
    int32_t count, c, i;

    for (i = 0; i < 4; i++) {
        gaddr rec = PLAYER(i);
        if (I32(rec + PR_STATE) == 1) {
            held |= U32(rec + PR_RUNESTONES);
            items |= rs_call(FN_RS_PASSPORT_ITEMS, rec, 0, 0, 0);
        }
    }
    mask = rs_call(FN_RS_LEVEL_INFO_A, U32(RS_REALM_ID), 0, 0, 0);
    count = (int32_t)rs_call(FN_RS_LEVEL_INFO_B, U32(RS_REALM_ID), 0, 0, 0);
    if ((held & mask) == mask)
        c = count < 2 ? 2 : 3;
    else
        c = (held & mask) != 0;
    switch (I32(RS_STATE)) {
    case 1:
        if (I32(RS_LEVEL) == 0x26 || I32(RS_LEVEL) == 0x28)
            F32(RS_TIMER) = F32(G_GAME_TIME) + gdl_bits_float(0x41200000u);
        else
            F32(RS_TIMER) = F32(G_GAME_TIME) + gdl_bits_float(0x40A00000u);
        I32(RS_STATE) = I32(RS_STATE) + 1;
        /* fall through */
    case 2:
        if (F32(RS_TIMER) <= F32(G_GAME_TIME))
            I32(RS_STATE) = I32(RS_STATE) + 1;
        break;
    case 3: {
        gaddr set = rs_call(FN_RS_ATREE_MATCH, U32(RS_WIZARD_SET), STR_RS_WIZARD, 1, 0);
        gaddr node, n;
        float y;
        U32(RS_ATREE_A) = rs_call(FN_RS_ATREE_BUILD, set, RS_ATREE_A, 0, 0x881880);
        GVAR(int16_t, RS_ATREE_A + 0x38) = 1;
        node = rs_call(FN_RS_NEW_NODE, U32(RS_ROOT_NODE), G_IDENTITY_3X4, 1, 0);
        U32(RS_NODE_A) = node;
        rs_call(FN_RS_NODE_REPARENT, U32(U32(RS_ATREE_A)), node, 0, 0);
        I32(RS_NODE_A + 0x34) = 0;
        if ((uint32_t)(I32(RS_LEVEL) - 0x26) < 2u) {
            U32(vec) = 0;
            F32(vec + 4) = gdl_bits_float(0xC1400000u);
            F32(vec + 8) = gdl_bits_float(0x40C00000u);
        } else {
            RunePlayersCentre(vec);
            F32(vec + 4) = F32(vec + 4) + gdl_bits_float(0x40400000u);
        }
        n = U32(RS_NODE_A);
        U32(n + 0x60) = U32(vec);
        U32(n + 0x64) = U32(vec + 4);
        U32(n + 0x68) = U32(vec + 8);
        rs_call(FN_RS_MAT_COPY, U32(RS_NODE_A) + 0x3C, RS_NODE_A + 4, 0, 0);
        n = U32(RS_NODE_A);
        y = F32(n + 0x64);
        U32(RS_NODE_A + 0x38) = U32(n + 0x60);
        U32(RS_NODE_A + 0x3C) = U32(n + 0x64);
        U32(RS_NODE_A + 0x44) = U32(n + 0x60);
        U32(RS_NODE_A + 0x40) = U32(n + 0x68);
        U32(RS_NODE_A + 0x4C) = U32(n + 0x68);
        F32(RS_NODE_A + 0x3C) = y + gdl_bits_float(0x41200000u);
        F32(RS_NODE_A + 0x48) = y + gdl_bits_float(0x41200000u);
        if (I32(RS_LEVEL) < 0x26)
            rs_call(FN_RS_CAMERA_ADD, RS_NODE_A, 0, 0, 0);
        I32(RS_CAM_YAW) = 0;
        I32(RS_CAM_PLAYER) = I32(RS_REALM_ID) % 4;
        rs_call(FN_RS_CAMERA_FOLLOW, 1, 1, 0, 0);
        if (I32(RS_LEVEL) == 0x26) {
            gaddr set2 = rs_call(FN_RS_ATREE_MATCH, U32(RS_WIZARD_SET), STR_RS_STONES, 1, 0);
            gaddr n2;
            U32(RS_ATREE_B) = rs_call(FN_RS_ATREE_BUILD, set2, RS_ATREE_B, 0, 0x1800);
            GVAR(int16_t, RS_ATREE_B + 0x38) = 1;
            U32(RS_NODE_B) = rs_call(FN_RS_NEW_NODE, U32(RS_ROOT_NODE), G_IDENTITY_3X4, 1, 0);
            rs_call(FN_RS_NODE_REPARENT, U32(U32(RS_ATREE_B)), U32(RS_NODE_B), 0, 0);
            U32(vec) = 0;
            I32(RS_NODE_B + 0x34) = 0;
            F32(vec + 4) = gdl_bits_float(0xC1200000u);
            F32(vec + 8) = gdl_bits_float(0x41880000u);
            n2 = U32(RS_NODE_B);
            U32(n2 + 0x60) = U32(vec);
            U32(n2 + 0x64) = U32(vec + 4);
            U32(n2 + 0x68) = U32(vec + 8);
            rs_call(FN_RS_MAT_COPY, U32(RS_NODE_B) + 0x3C, RS_NODE_B + 4, 0, 0);
            n2 = U32(RS_NODE_B);
            U32(RS_NODE_B + 0x38) = U32(n2 + 0x60);
            U32(RS_NODE_B + 0x3C) = U32(n2 + 0x64);
            U32(RS_NODE_B + 0x40) = U32(n2 + 0x68);
            U32(RS_NODE_B + 0x44) = U32(n2 + 0x60);
            U32(RS_NODE_B + 0x48) = U32(n2 + 0x64);
            U32(RS_NODE_B + 0x4C) = U32(n2 + 0x68);
            U32(RS_STONES_ALL) = rs_call(FN_RS_HIDE_MISSING, RS_ATREE_B, 0, 0, 0);
        } else {
            U32(RS_STONES_ALL) = 0;
        }
        I32(RS_ALPHA) = 0xFF;
        I32(RS_STATE) = I32(RS_STATE) + 1;
    }
        /* fall through */
    case 4:
        if (I32(RS_ALPHA) > 0)
            I32(RS_ALPHA) = I32(RS_ALPHA) - 4;
        if (I32(RS_ALPHA) < 0)
            I32(RS_ALPHA) = 0;
        rs_call(FN_RS_NODE_SET_TRANSPARENCY, U32(U32(RS_ATREE_A)), (uint32_t)I32(RS_ALPHA), 1, 0);
        rs_call(FN_RS_ATREE_UPDATE, RS_ATREE_A, 0, 0, 0);
        rs_call(FN_RS_CAMERA_FOLLOW, 0, 0, 0, 0);
        if (I32(RS_LEVEL) == 0x26) {
            rs_call(FN_RS_NODE_SET_TRANSPARENCY, U32(U32(RS_ATREE_B)), (uint32_t)I32(RS_ALPHA), 1, 0);
            rs_call(FN_RS_ATREE_UPDATE, RS_ATREE_B, 0, 0, 0);
        }
        if (I32(RS_ALPHA) != 0)
            break;
        I32(RS_LINE) = 0;
        I32(RS_CLOCK) = 0;
        I32(RS_HOLD) = 0;
        I32(RS_STATE) = I32(RS_STATE) + 1;
        rs_call(FN_RS_SOUND, (uint32_t)I32(RS_LEVEL), I32(RS_LEVEL) < 0x26 ? 0u : U32(RS_STONES_ALL), 0, 0);
        /* fall through */
    case 5: {
        int32_t line = rs_clock();
        if (line < 0) {
            if (F32(RS_TIMER) <= F32(G_GAME_TIME)) {
                rs_next_line();
                if (I32(RS_LEVEL) < 0x26)
                    rs_call(FN_RS_SOUND, (uint32_t)I32(RS_LEVEL), (uint32_t)(c + 1), 0, 0);
            }
        } else {
            static const int32_t msgs[11] = { 0x89, 0x88, 0x8A, 0x8B, 0x8D, 0x8C, 0x8F, 0x8E, 0x80, 0x83, 0x87 };
            uint32_t k = (uint32_t)(I32(RS_LEVEL) - 0x1E);
            rs_text(k < 0xBu ? msgs[k] : -1, gdl_bits_float(0x3F000000u));
        }
        rs_tail();
        break;
    }
    case 6: {
        int32_t line = rs_clock();
        if (line < 0) {
            if (F32(RS_TIMER) <= F32(G_GAME_TIME)) {
                rs_next_line();
                if (I32(RS_LEVEL) < 0x26) {
                    uint32_t a1 = 5;
                    if ((items & 0x1FF) == 0x1FF && held == 0xFFF)
                        a1 = 7;
                    else if ((items & 0xFF) == 0xFF)
                        a1 = 6;
                    rs_call(FN_RS_SOUND, (uint32_t)I32(RS_LEVEL), a1, 0, 0);
                }
            }
        } else {
            int32_t msg;
            if (I32(RS_LEVEL) < 0x1E)
                msg = -1;
            else if (I32(RS_LEVEL) < 0x26)
                msg = c == 0 ? 0x90 : c == 1 ? 0x91 : c == 2 ? 0x92 : 0x93;
            else if (I32(RS_LEVEL) == 0x26)
                msg = U32(RS_STONES_ALL) != 0 ? 0x81 : 0x82;
            else
                msg = -1;
            rs_text(msg, gdl_bits_float(0x3F800000u));
        }
        rs_tail();
        break;
    }
    case 7: {
        int32_t line = rs_clock();
        if (line < 0) {
            if (F32(RS_TIMER) <= F32(G_GAME_TIME))
                rs_next_line();
        } else {
            int32_t msg;
            if (I32(RS_LEVEL) < 0x26) {
                if (I32(RS_LEVEL) < 0x1E)
                    msg = -1;
                else if ((items & 0x1FF) == 0x1FF && held == 0xFFF)
                    msg = 0x81;
                else
                    msg = (items & 0xFF) == 0xFF ? 0x95 : 0x94;
            } else {
                msg = -1;
            }
            rs_text(msg, gdl_bits_float(0x3F800000u));
        }
        rs_tail();
        break;
    }
    case 8:
        I32(RS_COUNTDOWN) = U32(RS_STONES_ALL) != 0 ? 0xF0 : 0x78;
        I32(RS_STATE) = I32(RS_STATE) + 1;
        /* fall through */
    case 9:
        rs_call(FN_RS_ATREE_UPDATE, RS_ATREE_A, 0, 0, 0);
        rs_call(FN_RS_CAMERA_FOLLOW, 0, 0, 0, 0);
        if (I32(RS_LEVEL) == 0x26)
            rs_call(FN_RS_ATREE_UPDATE, RS_ATREE_B, U32(RS_STONES_ALL) != 0, 2, 0);
        I32(RS_STATE) = I32(RS_STATE) + 1;
        break;
    case 10:
        rs_call(FN_RS_ATREE_UPDATE, RS_ATREE_A, 0, 0, 0);
        rs_call(FN_RS_CAMERA_FOLLOW, 0, 0, 0, 0);
        if (I32(RS_LEVEL) == 0x26)
            rs_call(FN_RS_ATREE_UPDATE, RS_ATREE_B, U32(RS_STONES_ALL) == 0 ? 0u : 2u, 0, 0);
        if (I32(RS_COUNTDOWN) < 0x15) {
            for (i = 0; i < 4; i++) {
                gaddr rec = PLAYER(i);
                if (I32(rec + PR_STATE) == 1) {
                    gdl_guest_regs r = { { rec + PR_FLASH, U32(RS_EFFECT_ID), 10, 0x3F000000u } };
                    r.stack[0] = 1;
                    r.stack_words = 1;
                    gdl_guest_call(FN_RS_FLASH_INIT, &r);
                }
            }
            I32(RS_STATE) = I32(RS_STATE) + 1;
        }
        break;
    case 11:
        rs_call(FN_RS_ATREE_UPDATE, RS_ATREE_A, 0, 0, 0);
        rs_call(FN_RS_CAMERA_FOLLOW, 0, 0, 0, 0);
        if (I32(RS_LEVEL) == 0x26)
            rs_call(FN_RS_ATREE_UPDATE, RS_ATREE_B, U32(RS_STONES_ALL) == 0 ? 0u : 2u, 0, 0);
        break;
    default:
        break;
    }
    gdl_guest_frame_release();
}
