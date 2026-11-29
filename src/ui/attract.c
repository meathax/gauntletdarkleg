/* Module "attract" (0x80080B70 .. 0x80082B50): the attract sequence and its
 * screens (credits, movies with the version text, pictures, sweepstakes
 * pages, high scores, demos).  See attract.h.
 *
 * Every function that calls others takes the original's stack frame
 * (gdl_guest_frame with the size of its addiu sp): the callees then run at the
 * original's stack pointer, so the addresses of their stack buffers (texture
 * and file names passed to guest routines and models) are the original's. */
#include "gdl_fp.h"
#include "attract.h"
#include "text.h"
#include "hiscore.h"
#include "engine/mb_tree.h"
#include "engine/mb_assets.h"
#include "game/movie.h"
#include "game/effects.h"
#include "libc/gdl_libc.h"
#include "engine/gdl_engine.h"

#define I32(a) GVAR(int32_t, a)
#define U32(a) GVAR(uint32_t, a)
#define BLIT(a) GPTR(MBBlit, a)
#define STEP(i) GPTR(AttractStep, G_ATR_SEQUENCE + (uint32_t)(i) * 8u)

static float from_bits(uint32_t u) { return gdl_bits_float(u); }
static uint32_t call0(gaddr fn) { return gdl_call_i4(fn, 0, 0, 0, 0); }
static uint32_t call1(gaddr fn, uint32_t a0) { return gdl_call_i4(fn, a0, 0, 0, 0); }

/* sprintf(buf, fmt, a, b) */
static void sprintf2(gaddr buf, gaddr fmt, uint32_t a, uint32_t b) { gdl_call_i4(FN_SPRINTF, buf, fmt, a, b); }

/* G_ATR_LOADED / G_ATR_WANT_LOADED follow the load that has just finished */
static void world_load_done(void)
{
    I32(G_ATR_LOADED) = I32(G_ATR_LOADING);
    I32(G_ATR_WANT_LOADED) = I32(G_ATR_WANT);
}

/* the world bookkeeping of a screen that loads its own world: nothing wanted, nothing loaded */
static void world_forget(void)
{
    I32(G_ATR_WANT) = -1;
    I32(G_ATR_WANT_LOADED) = -1;
    I32(G_ATR_LOADING) = -1;
    I32(G_ATR_LOADED) = -1;
}

/* The text routines read their printf arguments from the stack argument area of the caller's frame: the words
 * the original stores there are written to the same place (frame + 0x10 on). */
static gaddr text_printf(gaddr frame, int32_t x, int32_t y, uint32_t font, uint32_t colour, gaddr fmt, uint32_t arg)
{
    U32(frame + 0x10) = fmt;
    U32(frame + 0x14) = arg;
    return TextPrintf(x, y, font, colour, fmt);
}
static gaddr text_printf0(gaddr frame, int32_t x, int32_t y, uint32_t font, uint32_t colour, gaddr fmt)
{
    U32(frame + 0x10) = fmt;
    return TextPrintf(x, y, font, colour, fmt);
}
static gaddr text_printf_scaled(gaddr frame, int32_t x, int32_t y, uint32_t font, uint32_t colour, float scale, gaddr fmt)
{
    U32(frame + 0x10) = gdl_fbits(scale);
    U32(frame + 0x14) = fmt;
    return TextPrintfScaled(x, y, font, colour, scale, fmt);
}
static gaddr draw_string(gaddr frame, int32_t x, int32_t y, int32_t font, uint32_t colour, int32_t msg, int32_t line)
{
    I32(frame + 0x10) = msg;
    I32(frame + 0x14) = line;
    return DrawStringText(x, y, font, colour, msg, line);
}

/* 0x80080B70  Show the "LOGO_B" blit of the demos at x 0x170, lower (y -0xEC)
 * when `high` is 0, higher (y -0x130) otherwise. */
void AttractLogoShow(int32_t high)
{
    int32_t y = high == 0 ? -0xEC : -0x130;

    gdl_guest_frame(0x18);
    I32(G_ATR_LOGO) = (int32_t)MBAddBlitByName(STR_LOGO_B, 0x170, y);
    gdl_guest_frame_release();
}

/* 0x80080BA8  Enter the game state of an attract screen: the game clock and
 * the per-game counters are reset, the static screen `screen` is shown with
 * the loaded world, the world bookkeeping is cleared and the player slots are
 * emptied. */
void AttractEnter(int32_t state, int32_t screen)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    gdl_guest_frame(0x20);
    call0(FN_GAME_CLOCK_RESET);
    I32(G_ATR_STATE) = state;
    I32(G_GAME_STATE) = state;
    I32(G_PAUSED) = 0;
    I32(G_CHARACTER_SELECT) = 0;
    I32(G_ATTRACT_STAGE) = 0;
    I32(G_ITEM_ICON_TIMER) = 0;
    I32(G_CREDITS_TIMER) = 0;
    I32(G_ATR_CLEAR_D040) = 0;
    I32(G_CAM_WALK_END) = 0;
    I32(G_PLAYERS_IN_GAME) = 0;
    I32(G_COUNTDOWN) = 0;
    I32(G_COUNTDOWN_FIELDS) = 0;
    I32(G_ATR_LINE3_FIELD) = 0;
    I32(G_PACE_SPEED) = 0;
    I32(G_PACE_RATE) = 0;
    I32(G_PACE_SKILL) = 0;
    call0(FN_VIDEO_RESET);
    call1(FN_LIGHTS_RESET, 1);
    gdl_call_i4(FN_DEBUG_TEXT_RESET, 2, (uint32_t)-1, 0, 0);
    gdl_call_i4(FN_SHOW_STATIC_SCREEN, (uint32_t)screen, 0, U32(G_ATR_LOADED), 0);
    I32(G_ATR_LOADING) = -1;
    I32(G_ATR_WANT) = -1;
    I32(G_ATR_WANT_LOADED) = -1;
    I32(G_ATR_LOADED) = -1;
    call1(FN_PLAYERS_CLEAR, 1);
    gdl_guest_frame_release();
}

/* 0x80080CAC  Switches (raw, any player) of the set 0x6AA that are held,
 * except those in `ignore`: non-zero ends a screen. */
uint32_t AttractSwitchesPressed(uint32_t ignore)
{
    return U32(G_ANY_SWITCHES_RAW) & ~ignore & 0x6AAu;
}

/* 0x80080CC4  Start-up state of the attract sequence (GameInit): first step,
 * no world loaded, no demo level. */
void AttractInit(void)
{
    I32(G_ATR_LOOPS) = 0;
    I32(G_ATR_STEP) = 0;
    I32(G_ATR_STATE) = 0;
    I32(G_MOVIE_DEMO_STEP) = 0;
    I32(G_ATR_LOADING) = -1;
    I32(G_ATR_WANT) = -1;
    I32(G_ATR_WANT_LOADED) = -1;
    I32(G_ATR_LOADED) = -1;
    I32(G_DEMO_LEVEL) = -1;
    I32(G_ATR_CYCLE) = -1;
}

/* 0x80080D1C  Show the full-screen "TRANSITION_SCREEN" texture (512x384 at
 * y 0x180, depth 0) unless it is up already.  No callers. */
void TransitionScreenShow(void)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    gdl_guest_frame(0x20);
    if (U32(G_TRANSITION_BLIT) == 0) {
        int32_t texture = MBOX_FindTextureQuiet(STR_TRANSITION, 0);
        gaddr b = MBAddBlit(0, (uint32_t)texture, 0, 0x180, 0x200, 0x180);

        U32(G_TRANSITION_BLIT) = b;
        U32(b + 0x10) = 0; /* z */
    }
    gdl_guest_frame_release();
}

/* 0x80080D80  Pick the world of the next demo. */
void AttractNextWorld(void)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    gdl_guest_frame(0x18);
    I32(G_ATR_WORLD) = (int32_t)call1(FN_NEXT_WORLD, U32(G_ATR_WORLD));
    gdl_guest_frame_release();
}

/* 0x80080DB0  Start an attract screen: `state` (a game state 0x8000..0x8008)
 * jumps to the first step of the sequence with that state, -1 takes the next
 * step.  Players 1 and 2 holding 0xC00 or 0xA00 together jump to the credits;
 * switch 0x800 of any player jumps to the high scores (unless on the
 * sweepstakes or high-score screen).  The step index wraps after the table
 * end (every fourth wrap to step 0, otherwise to step 1) and the cycle
 * (movie and picture choice) advances.  The sweepstakes steps, and the movie
 * of row 3 after a step, are skipped unless the sweepstakes are enabled in a
 * language that has them.  The world of the following demo is chosen here. */
void AttractStart(int32_t state)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    uint32_t sw0, sw1;
    uint32_t step;
    int32_t next_state;

    gdl_guest_frame(0x20);
    call1(FN_AUDIO_RESET, U32(G_ATR_AUDIO_RESET));
    I32(G_ATR_AUDIO_RESET) = 0;
    call0(FN_SOUND_IDLE);
    call0(FN_DEBUG_TEXT_CLEAR);

    sw0 = U32(G_PLAYER_SWITCHES);
    sw1 = U32(G_PLAYER_SWITCHES + 4);
    if (((sw0 & 0xC00u) == 0xC00u && (sw1 & 0xC00u) == 0xC00u) ||
        ((sw0 & 0xA00u) == 0xA00u && (sw1 & 0xA00u) == 0xA00u)) {
        state = ATR_CREDITS;
    } else if (I32(G_GAME_STATE) != ATR_HISCORE && I32(G_GAME_STATE) != ATR_CONTEST &&
               (U32(G_ANY_SWITCHES) & 0x800u) != 0) {
        state = ATR_HISCORE;
    }
    if (state >= 0) {
        uint32_t i;

        for (i = 0; i < ATR_STEPS; i++) {
            if (STEP(i)->state == state) {
                U32(G_ATR_STEP) = i;
                break;
            }
        }
        I32(G_ATR_CYCLE) = -1;
    }
    call1(FN_SET_FRAME_RATE, 30);
    if (I32(G_ATR_WORLD_RESET) != 0 || I32(G_ATR_WORLD) < 0)
        I32(G_ATR_WORLD) = I32(G_DEFAULT_WORLD);

    /* the step to show now; G_ATR_STEP moves on to the one after it */
    step = U32(G_ATR_STEP);
    I32(G_ATR_STATE) = STEP(step)->state;
    U32(G_ATR_STEP) = step + 1;
    if ((U32(G_MAIN_OPTIONS) & 0x200000u) == 0 || I32(G_TEXT_LANGUAGE) == 1) {
        /* no sweepstakes: the movie of row 3 and the contest steps are left out */
        if (STEP(step + 1)->state == ATR_MOVIE_ROW && STEP(step + 1)->param == 3)
            U32(G_ATR_STEP) = step + 2;
        if (STEP(U32(G_ATR_STEP))->state == ATR_CONTEST)
            U32(G_ATR_STEP) = U32(G_ATR_STEP) + 1;
    }
    if (STEP(U32(G_ATR_STEP))->state < 0) {
        I32(G_ATR_LOOPS) = I32(G_ATR_LOOPS) + 1;
        U32(G_ATR_STEP) = (I32(G_ATR_LOOPS) & 3) != 0 ? 1u : 0u;
        I32(G_ATR_CYCLE) = I32(G_ATR_CYCLE) + 1;
        if (!(I32(G_ATR_CYCLE) < 4))
            I32(G_ATR_CYCLE) = 0;
    }
    if (I32(G_ATR_CYCLE) < 0)
        I32(G_ATR_CYCLE) = 0;

    /* the world of the step after this one */
    I32(G_DEMO_LEVEL) = -1;
    next_state = STEP(U32(G_ATR_STEP))->state;
    if (next_state == ATR_RECORDED) {
        I32(G_DEMO_LEVEL) = (int32_t)call0(FN_DEMO_LEVEL_A);
        if (I32(G_DEMO_LEVEL) < 0)
            AttractNextWorld();
    } else if (next_state == ATR_PLAYBACK) {
        I32(G_DEMO_LEVEL) = (int32_t)call0(FN_DEMO_LEVEL_B);
        if (I32(G_DEMO_LEVEL) < 0)
            AttractNextWorld();
    } else if (next_state == ATR_DEMO) {
        AttractNextWorld();
    }

    I32(G_ATR_WANT) = -1;
    switch (I32(G_ATR_STATE)) {
    default:
    case ATR_CREDITS:
        AttractCreditsStart();
        break;
    case ATR_MOVIE:
        I32(G_ATR_WANT) = I32(G_ATR_WORLD); /* (AttractMovieStart sets it to -1 at once) */
        AttractMovieStart(-1, 0);
        break;
    case ATR_MOVIE_ROW:
        AttractMovieStart(-1, STEP(step)->param);
        break;
    case ATR_PLAYBACK:
        if (I32(G_DEMO_LEVEL) < 0) {
            AttractDemoStart();
            break;
        }
        if (I32(G_DEMO_LEVEL) != I32(G_ATR_WANT_LOADED))
            I32(G_ATR_WANT_LOADED) = -1;
        AttractPlaybackStart();
        break;
    case ATR_PICTURE:
        I32(G_ATR_WANT) = STEP(step)->param == 2 ? -1 : I32(G_ATR_WORLD);
        AttractPictureStart(I32(G_ATR_WANT), STEP(step)->param);
        break;
    case ATR_CONTEST:
        AttractContestStart(STEP(step)->param);
        break;
    case ATR_RECORDED:
        if (I32(G_DEMO_LEVEL) < 0) {
            AttractDemoStart();
            break;
        }
        if (I32(G_DEMO_LEVEL) != I32(G_ATR_WANT_LOADED))
            I32(G_ATR_WANT_LOADED) = -1;
        AttractRecordedStart();
        break;
    case ATR_HISCORE:
        I32(G_ATR_WANT) = I32(G_ATR_WORLD);
        AttractHiscoreStart(I32(G_ATR_WORLD), STEP(step)->param);
        break;
    case ATR_DEMO:
        /* (AttractEnter sets G_ATR_WANT_LOADED to -1 anyway) */
        if (I32(G_ATR_WORLD) != I32(G_ATR_WANT_LOADED))
            I32(G_ATR_WANT_LOADED) = -1;
        AttractDemoStart();
        break;
    }
    call1(FN_PLAY_TIME_TICK, 0);
    call1(FN_RTC_ATTRACT, 0);
    gdl_guest_frame_release();
}

/* 0x80081284  Finish the world load (writing the watchdog byte between the
 * steps), forget the world bookkeeping, 30 images per second; in the released
 * build the next AudioReset gets 1. */
void AttractWorldWait(void)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    gdl_guest_frame(0x18);
    while (call0(FN_LOAD_GAUNT_WORLD) == 0)
        gdl_hw_write8(0xA4207000u, 0);
    I32(G_ATR_LOADING) = -1;
    I32(G_ATR_WANT) = -1;
    I32(G_ATR_WANT_LOADED) = -1;
    I32(G_ATR_LOADED) = -1;
    call1(FN_SET_FRAME_RATE, 30);
    if (I32(G_INPUT_MASK_BIT3) != 0)
        I32(G_ATR_AUDIO_RESET) = 1;
    gdl_guest_frame_release();
}

/* 0x80081304  Start the movie of row `row` (and the current cycle) of
 * G_ATR_MOVIES with the "font_story" animation; `world` is the world loaded
 * behind it (-1 none). */
void AttractMovieStart(int32_t world, int32_t row)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    int32_t state = I32(G_ATR_STATE);
    int32_t movie;

    gdl_guest_frame(0x20);
    I32(G_ATR_WANT) = -1;
    I32(G_ATR_WANT_LOADED) = -1;
    I32(G_ATR_LOADING) = -1;
    I32(G_ATR_LOADED) = -1;
    AttractEnter(state, -1);
    gdl_call_i4(FN_ATREE_FILE_LOAD, STR_FONT_STORY, 0, 1, (uint32_t)-1);
    movie = I32(G_ATR_MOVIES + (uint32_t)row * 16u + (uint32_t)I32(G_ATR_CYCLE) * 4u);
    I32(G_ATR_MOVIE) = movie;
    I32(G_ATR_LOADING) = MovieStart(movie, world);
    I32(G_LL_ATTRACT) = 0;
    gdl_guest_frame_release();
}

/* Typewriter line of the version screen: message `msg` line 0 at y, cut after
 * (fields - since) / 2 + 1 characters.  Returns the number of characters
 * shown and whether the whole line is out (*complete). */
static int32_t typed_line(gaddr frame, int32_t y, int32_t font, int32_t msg, int32_t since, int *complete)
{
    int32_t shown = ((I32(G_COUNTDOWN) - since) >> 1) + 1;
    gaddr text = draw_string(frame, -0x100, y, font, 0xFFFFFFu, msg, 0);
    gaddr str = U32(text + 0xC);
    int32_t len = (int32_t)gdl_strlen(GPTR(char, str));

    *complete = len < shown;
    if (*complete)
        shown = len;
    GVAR(char, str + (uint32_t)shown) = 0;
    return shown;
}

/* 0x800813C4  Per frame of the movie screens (game states 0x8001/0x8002):
 * play the movie and count fields; over movie 0, type the three version-screen
 * messages 0x7C..0x7E one after the other (two fields per character), with
 * the version, e-mail and web lines (and two alphabet lines in test mode);
 * over movie 0x10 show message 0x7F.  The screen ends when the movie ends
 * (MovieUpdate 2) or, once the movie has started, on a switch. */
void AttractMovieUpdate(void)
{
    GDL_SAVED_OWN(0x001F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(0x30);
    int32_t played = 0; /* s4: MovieUpdate result */
    int32_t font;
    int complete;

    if (I32(G_PAUSED) == 0) {
        played = MovieUpdate();
        if (played != 0) {
            I32(G_ATR_LOADED) = I32(G_ATR_LOADING);
            I32(G_ATR_WANT_LOADED) = I32(G_ATR_WANT);
        }
        I32(G_COUNTDOWN) = I32(G_COUNTDOWN) + I32(G_FIELDS_THIS_FRAME);
    }
    if (I32(G_MOVIE) == 0) {
        font = I32(G_LOWRES) != 0 ? 0x200 : 1;
        if (I32(G_GAME_MODE) == 3) {
            text_printf0(frame, -0x100, 0x10C, 1, 0xFFFFFFu, STR_ALPHABET_LOWER);
            text_printf0(frame, -0x100, 0x118, 1, 0xFFFFFFu, STR_ALPHABET_UPPER);
        }
        typed_line(frame, 0x124, font, 0x7C, 0, &complete);
        if (complete && I32(G_COUNTDOWN_FIELDS) == 0)
            I32(G_COUNTDOWN_FIELDS) = I32(G_COUNTDOWN);
        if (I32(G_COUNTDOWN_FIELDS) != 0) {
            typed_line(frame, 0x130, font, 0x7D, I32(G_COUNTDOWN_FIELDS), &complete);
            if (complete && I32(G_ATR_LINE3_FIELD) == 0)
                I32(G_ATR_LINE3_FIELD) = I32(G_COUNTDOWN);
        }
        if (I32(G_ATR_LINE3_FIELD) != 0)
            typed_line(frame, 0x13C, font, 0x7E, I32(G_ATR_LINE3_FIELD), &complete);
        text_printf(frame, -0x100, 0x14C, (uint32_t)font, 0xFF0000u,
                    I32(G_INPUT_MASK_BIT3) != 0 ? STR_VERSION : STR_DEV_VERSION, STR_GAME_VERSION);
        text_printf0(frame, -0x80, 0x160, (uint32_t)font, 0xFFFFFFu, STR_EMAIL);
        text_printf0(frame, -0x180, 0x160, (uint32_t)font, 0xFFFFFFu, STR_WEB);
    } else if (I32(G_MOVIE) == 0x10) {
        font = I32(G_LOWRES) != 0 ? 0x200 : 1;
        draw_string(frame, -0x100, 0x128, font, 0xFFFFFFu, 0x7F, 0);
        draw_string(frame, -0x100, 0x132, font, 0xFFFFFFu, 0x7F, 1);
    }

    if (I32(G_LL_ATTRACT) != 0) {
        MovieSoundEnd(played);
        call1(FN_MISSILES_STUB, 4);
        call1(FN_MISSILES_STUB, 5);
        call0(FN_LOGO_FREE);
        AttractStart(-1);
        gdl_guest_frame_release();
        return;
    }
    if (I32(G_PAUSED) == 0 && (U32(G_GAME_FLAGS) & 1u) == 0 && (played != 0 || I32(G_INPUT_MASK_BIT3) == 0)) {
        if (played == 2 || AttractSwitchesPressed(0) != 0)
            I32(G_LL_ATTRACT) = 1;
    }
    gdl_guest_frame_release();
}

/* the frame-rate and timing state of a demo start (1/30 s per logic frame) */
static void demo_timing(void)
{
    I32(G_VBL_AT_LAST_FRAME) = -1;
    I32(G_FIELDS_THIS_FRAME) = 2;
}

/* 0x800817C8  Start the attract demo (state 0x8008) in G_ATR_WORLD: locators
 * shown unless the markers are, the world set up for play, the camera, the
 * logo (high). */
void AttractDemoStart(void)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    gdl_guest_frame(0x18);
    I32(G_ATR_DEMO_MARKERS) = I32(G_MARKERS_SHOW) != 0;
    AttractEnter(ATR_DEMO, I32(G_ATR_WORLD));
    if (I32(G_ATR_DEMO_MARKERS) == 0)
        I32(G_LOCATOR_DEBUG) = 1;
    call0(FN_DEMO_WORLD_INIT);
    call1(FN_CAMERA_INIT_ALL, 0);
    AttractLogoShow(1);
    if ((U32(G_GAME_FLAGS) & 1u) != 0)
        U32(G_GAME_FLAGS_RAW) = U32(G_GAME_FLAGS_RAW) | 1u;
    demo_timing();
    I32(G_MOVIE_DEMO_STEP) = 0;
    I32(G_LL_ATTRACT) = 0;
    GVAR(float, G_DT) = from_bits(0x3D088889u); /* 1/30 */
    gdl_guest_frame_release();
}

/* 0x80081890  Per frame of the attract demo: count fields (unless flag bit
 * 2), end after 3601 fields, on G_ATR_CLEAR_D040 >= 31 without flag bit 0, or
 * on a switch after 61 fields; effects and the audio debug display run. */
static void demo_update(void)
{
    uint32_t flags;

    if (I32(G_PAUSED) != 0)
        return;
    flags = U32(G_GAME_FLAGS);
    if ((flags & 4u) == 0)
        I32(G_COUNTDOWN) = I32(G_COUNTDOWN) + I32(G_FIELDS_THIS_FRAME);
    if (I32(G_LL_ATTRACT) != 0) {
        call0(FN_SOUND_STOP_ALL);
        call0(FN_LOGO_FREE);
        AttractStart(-1);
        return;
    }
    if ((I32(G_ATR_CLEAR_D040) >= 0x1F && (flags & 1u) == 0) || I32(G_COUNTDOWN) >= 0xE11)
        I32(G_LL_ATTRACT) = 1;
    else if (AttractSwitchesPressed(0) != 0 && I32(G_COUNTDOWN) >= 0x3D && (U32(G_GAME_FLAGS) & 5u) == 0)
        I32(G_LL_ATTRACT) = 1;
    EffectsUpdate();
    call0(FN_AUDIO_DEBUG_DRAW);
}

void AttractDemoUpdate(void)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    gdl_guest_frame(0x20);
    demo_update();
    gdl_guest_frame_release();
}

/* the common start of the two recorded-demo screens */
static void recorded_start(int32_t state)
{
    AttractEnter(state, I32(G_DEMO_LEVEL));
    call0(FN_DEMO_WORLD_INIT);
    call1(FN_CAMERA_INIT_ALL, 0);
    call0(FN_MISSILES_RESET);
    AttractLogoShow(0);
    call0(FN_DEMO_PLAYBACK);
    demo_timing();
    I32(G_LL_ATTRACT) = 0;
    GVAR(float, G_DT) = from_bits(0x3D088889u); /* 1/30 */
}

/* 0x80081990  Start a recorded demo of level G_DEMO_LEVEL (state 0x8006);
 * the sequence table has no such step. */
void AttractRecordedStart(void)
{
    gdl_guest_frame(0x18);
    recorded_start(ATR_RECORDED);
    gdl_guest_frame_release();
}

/* 0x80081A10  Per frame of a recorded demo: count fields, end after 6001
 * fields or on a switch after 61.  In test mode switch 0x800 is to be ignored,
 * which changes nothing: 0x800 is not in the switch set 0x6AA (kept).
 * Returns 0 when the next screen was started, 1 otherwise. */
static int32_t recorded_update(void)
{
    uint32_t ignore = I32(G_GAME_MODE) == 3 ? 0x800u : 0;

    if (I32(G_PAUSED) != 0)
        return 1;
    if ((U32(G_GAME_FLAGS) & 4u) == 0)
        I32(G_COUNTDOWN) = I32(G_COUNTDOWN) + I32(G_FIELDS_THIS_FRAME);
    if (I32(G_LL_ATTRACT) != 0) {
        call0(FN_SOUND_STOP_ALL);
        call0(FN_LOGO_FREE);
        AttractStart(-1);
        return 0;
    }
    if (I32(G_COUNTDOWN) >= 0x1771)
        I32(G_LL_ATTRACT) = 1;
    else if (AttractSwitchesPressed(ignore) != 0 && I32(G_COUNTDOWN) >= 0x3D && (U32(G_GAME_FLAGS) & 5u) == 0)
        I32(G_LL_ATTRACT) = 1;
    call0(FN_AUDIO_DEBUG_DRAW);
    EffectsUpdate();
    return 1;
}

int32_t AttractRecordedUpdate(void)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    int32_t result;

    gdl_guest_frame(0x20);
    result = recorded_update();
    gdl_guest_frame_release();
    return result;
}

/* 0x80081B10  Start a recorded demo (state 0x8003); not in the sequence table. */
void AttractPlaybackStart(void)
{
    gdl_guest_frame(0x18);
    recorded_start(ATR_PLAYBACK);
    gdl_guest_frame_release();
}

/* 0x80081B90  AttractRecordedUpdate.  No callers. */
int32_t AttractRecordedUpdate2(void)
{
    int32_t result;

    gdl_guest_frame(0x18);
    result = AttractRecordedUpdate();
    gdl_guest_frame_release();
    return result;
}

/* 0x80081BAC  Start the high-score screen (state 0x8007) of `mode` for 10
 * seconds and the load of `world` behind it; returns the world being loaded. */
static int32_t hiscore_start(int32_t world, int32_t mode)
{
    int32_t music;

    world_forget();
    AttractEnter(ATR_HISCORE, -2);
    MBNewObjectNodeByName(STR_NULLOBJ, G_MB_IDENTITY_MATRIX, 0, 0);
    I32(G_ATR_LOADING) = (int32_t)call1(FN_WORLD_START_LOAD, (uint32_t)world);
    music = HiscoreScreenLoad(mode, 10.0f);
    I32(G_ATR_HS_DELAY) = 0;
    I32(G_ATR_HS_READY) = 0;
    I32(G_LL_ATTRACT) = 0;
    if (call0(FN_DEMO_STEP) != 0) {
        call1(FN_SOUND_LEVEL, 0);
        call1(FN_SOUND_LEVEL, (uint32_t)(music + 4));
    }
    return I32(G_ATR_LOADING);
}

int32_t AttractHiscoreStart(int32_t world, int32_t mode)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    int32_t result;

    gdl_guest_frame(0x20);
    result = hiscore_start(world, mode);
    gdl_guest_frame_release();
    return result;
}

/* 0x80081C80  Per frame of the high-score screen: the screen (switches 0x6AA
 * except 0xAA finish it), the world load; ends when the screen and the load
 * are both done. */
void AttractHiscoreUpdate(void)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    gdl_guest_frame(0x20);
    int32_t done = HiscoreScreenUpdate((int32_t)AttractSwitchesPressed(0xAA));

    if (I32(G_ATR_HS_READY) == 0) {
        if (I32(G_ATR_HS_DELAY) != 0) {
            I32(G_ATR_HS_DELAY) = I32(G_ATR_HS_DELAY) - 1;
        } else if (call0(FN_LOAD_GAUNT_WORLD) != 0) {
            I32(G_ATR_HS_READY) = 1;
            world_load_done();
        }
    }
    if (I32(G_PAUSED) == 0 && (U32(G_GAME_FLAGS) & 1u) == 0 && I32(G_ATR_HS_READY) != 0 && done != 0)
        I32(G_LL_ATTRACT) = 1;
    if (I32(G_LL_ATTRACT) != 0)
        AttractStart(-1);
    gdl_guest_frame_release();
}

/* 0x80081D6C  Start a picture screen (state 0x8004): set `set` (0 "warning",
 * 1 the group shots; the warning is not shown in language 1) at the current
 * cycle, its animation tree, font and four blits, its sound stream when the
 * screen music is on, and the load of `world` behind it.  Returns the world
 * being loaded. */
int32_t AttractPictureStart(int32_t world, int32_t set)
{
    GDL_SAVED_OWN(0x00FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(0x58);
    gaddr name = frame + 0x10; /* char[]: blit name */
    AttractPicture *pic;
    int32_t i;

#define PICTURE() GPTR(AttractPicture, G_ATR_PICTURES + (uint32_t)(set * 4 + I32(G_ATR_PIC_SET)) * 0x50u)
    world_forget();
    AttractEnter(ATR_PICTURE, -2);
    MBNewObjectNodeByName(STR_NULLOBJ, G_MB_IDENTITY_MATRIX, 0, 0);
    I32(G_ATR_LOADING) = (int32_t)call1(FN_WORLD_START_LOAD, (uint32_t)world);
    I32(G_ATR_PIC_SET) = I32(G_ATR_CYCLE);
    if (I32(G_TEXT_LANGUAGE) == 1 && set == 0)
        set = 1;
    I32(G_ATR_PIC_TREE) = (int32_t)gdl_call_i4(FN_ATREE_FILE_LOAD, gdl_guest(PICTURE()), 0, 0, (uint32_t)-1);
    if (PICTURE()->font >= 0)
        FontLoadExtra(STR_GAUNT_FONT, 8);
    for (i = 0; i < 4; i++) {
        sprintf2(name, STR_PIC_FMT, gdl_guest(PICTURE()->blit), (uint32_t)i);
        U32(G_ATR_PIC_BLITS + (uint32_t)i * 4u) =
            MBAddBlitByName(name, (int16_t)I32(G_HS_BG_POS + (uint32_t)i * 8u), I32(G_HS_BG_POS + (uint32_t)i * 8u + 4u));
    }
    I32(G_MOVIE_DEMO_STEP) = (int32_t)call0(FN_DEMO_STEP);
    if (I32(G_MOVIE_DEMO_STEP) != 0) {
        pic = PICTURE();
        if ((int8_t)pic->stream[0] != 0)
            gdl_call_i4(FN_SOUND_STREAM_NAMED, gdl_guest(pic->stream), (uint32_t)pic->stream_loop, 0, 0);
    }
    I32(G_LL_ATTRACT) = 0;
    I32(G_ATR_PIC_DELAY) = 0;
    I32(G_ATR_PIC_READY) = 0;
    I32(G_ATR_PIC_FIELDS) = 0;
    I32(G_ATR_PIC_TIME) = PICTURE()->fields;
#undef PICTURE
    gdl_guest_frame_release();
    return I32(G_ATR_LOADING);
}

/* 0x80081FF0  Per frame of a picture screen: the world load, field counts;
 * ends when the load is done and the time is out, or on a switch. */
static void picture_update(void)
{
    int32_t fields, left;

    if (I32(G_ATR_PIC_READY) == 0) {
        if (I32(G_ATR_PIC_DELAY) != 0) {
            I32(G_ATR_PIC_DELAY) = I32(G_ATR_PIC_DELAY) - 1;
        } else if (call0(FN_LOAD_GAUNT_WORLD) != 0) {
            I32(G_ATR_PIC_READY) = 1;
            world_load_done();
        }
    }
    fields = I32(G_FIELDS_THIS_FRAME);
    I32(G_ATR_PIC_FIELDS) = I32(G_ATR_PIC_FIELDS) + fields;
    if (I32(G_LL_ATTRACT) != 0) {
        call1(FN_MISSILES_STUB, 4);
        AttractStart(-1);
        return;
    }
    left = I32(G_ATR_PIC_TIME) - fields;
    I32(G_ATR_PIC_TIME) = left;
    /* (the original also tests a local that is always 1 here) */
    if (I32(G_PAUSED) != 0 || (U32(G_GAME_FLAGS) & 1u) != 0 || I32(G_ATR_PIC_READY) == 0)
        return;
    if (left <= 0 || AttractSwitchesPressed(0) != 0)
        I32(G_LL_ATTRACT) = 1;
}

void AttractPictureUpdate(void)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    gdl_guest_frame(0x68);
    picture_update();
    gdl_guest_frame_release();
}

/* 0x8008210C  Start the sweepstakes pages (state 0x8005): `set` < 0 toggles
 * between the two sets ("contest" / "contest2"), otherwise selects one; page
 * A (four blits) for 7 seconds, the page can change after 2 seconds, switch
 * 0x800 is read after 0.5 seconds.  Returns 0. */
int32_t AttractContestStart(int32_t set)
{
    GDL_SAVED_OWN(0x000F0000u); /* raw SW/LW: s0 s1 s2 s3 (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(0x48);
    gaddr name = frame + 0x10; /* char[]: blit name */
    int32_t i;

    if (set < 0)
        I32(G_ATR_CONTEST_SET) = I32(G_ATR_CONTEST_SET) ^ 1;
    else
        I32(G_ATR_CONTEST_SET) = set;
    AttractEnter(ATR_CONTEST, -1);
    MBNewObjectNodeByName(STR_NULLOBJ, G_MB_IDENTITY_MATRIX, 0, 0);
    I32(G_ATR_CONTEST_TREE) = (int32_t)gdl_call_i4(FN_ATREE_FILE_LOAD,
                                                    I32(G_ATR_CONTEST_SET) != 0 ? STR_CONTEST2 : STR_CONTEST_TREE,
                                                    0, 0, (uint32_t)-1);
    I32(G_ATR_CONTEST_PAGE) = 0;
    for (i = 0; i < 4; i++) {
        sprintf2(name, STR_SWEEP_FIRST, (uint32_t)i, 0);
        U32(G_ATR_CONTEST_BLITS + (uint32_t)i * 4u) =
            MBAddBlitByName(name, (int16_t)I32(G_HS_BG_POS + (uint32_t)i * 8u), I32(G_HS_BG_POS + (uint32_t)i * 8u + 4u));
    }
    I32(G_ATR_CONTEST_NEXT) = 0;
    I32(G_LL_ATTRACT) = 0;
    GVAR(float, G_ATR_CONTEST_TIME) = 7.0f;
    GVAR(float, G_ATR_CONTEST_MIN) = 2.0f;
    GVAR(float, G_ATR_CONTEST_INPUT) = 0.5f;
    if (call0(FN_DEMO_STEP) != 0) {
        call1(FN_SOUND_LEVEL, 0);
        call1(FN_SOUND_LEVEL, (uint32_t)(I32(G_ATR_CONTEST_SET) + 8));
    }
    gdl_guest_frame_release();
    return 0;
}

/* 0x80082280  Per frame of the sweepstakes pages: the three timers run down;
 * switch 0x800 (after the input delay) asks for the next page, which comes
 * when the minimum time is over: pages 1..5 ("sweepstakes_pg%d%02d", 30
 * seconds each).  The screen ends when the minimum time and the page time
 * are out, or on a switch after the minimum time. */
void AttractContestUpdate(void)
{
    GDL_SAVED_OWN(0x000F0000u); /* raw SW/LW: s0 s1 s2 s3 (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(0x48);
    gaddr name = frame + 0x10; /* char[]: texture name */
    float dt = GVAR(float, G_DT);
    float page = GVAR(float, G_ATR_CONTEST_TIME) - dt;
    float min = GVAR(float, G_ATR_CONTEST_MIN) - dt;
    float input = GVAR(float, G_ATR_CONTEST_INPUT) - dt;
    int32_t i;

    GVAR(float, G_ATR_CONTEST_TIME) = page;
    GVAR(float, G_ATR_CONTEST_MIN) = min;
    GVAR(float, G_ATR_CONTEST_INPUT) = input;
    if (I32(G_LL_ATTRACT) != 0) {
        AttractStart(-1);
        gdl_guest_frame_release();
        return;
    }
    if (input <= 0.0f && (U32(G_ANY_SWITCHES_RAW) & 0x800u) != 0)
        I32(G_ATR_CONTEST_NEXT) = 1;
    if (GVAR(float, G_ATR_CONTEST_MIN) <= 0.0f && I32(G_ATR_CONTEST_NEXT) != 0) {
        I32(G_ATR_CONTEST_PAGE) = I32(G_ATR_CONTEST_PAGE) + 1;
        if (I32(G_ATR_CONTEST_PAGE) < 6) {
            I32(G_ATR_CONTEST_NEXT) = 0;
            GVAR(float, G_ATR_CONTEST_TIME) = 30.0f;
            GVAR(float, G_ATR_CONTEST_MIN) = 2.0f;
            GVAR(float, G_ATR_CONTEST_INPUT) = 0.5f;
            for (i = 0; i < 4; i++) {
                sprintf2(name, STR_SWEEP_PAGE, U32(G_ATR_CONTEST_PAGE), (uint32_t)i);
                MBBlitSetTextureByName(U32(G_ATR_CONTEST_BLITS + (uint32_t)i * 4u), name);
            }
        }
    }
    if (I32(G_PAUSED) == 0 && (U32(G_GAME_FLAGS) & 1u) == 0 && GVAR(float, G_ATR_CONTEST_MIN) <= 0.0f) {
        if (GVAR(float, G_ATR_CONTEST_TIME) <= 0.0f || AttractSwitchesPressed(0) != 0)
            I32(G_LL_ATTRACT) = 1;
    }
    gdl_guest_frame_release();
}

/* 0x8008243C  Start the credits (state 0x8000): 30 images per second, scroll
 * position 0, the "credits" animation and font, no world (load -1), the
 * registered player count, the four CRED_ALL blits at depth 1000. */
void AttractCreditsStart(void)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    gdl_guest_frame(0x20);
    gaddr b;
    float z = 1000.0f;

    call1(FN_SET_FRAME_RATE, 30);
    I32(G_ATR_CREDITS_POS) = 0;
    I32(G_ATR_LOADING) = -1;
    I32(G_ATR_WANT) = -1;
    I32(G_ATR_WANT_LOADED) = -1;
    I32(G_ATR_LOADED) = -1;
    AttractEnter(ATR_CREDITS, -1);
    MBNewObjectNodeByName(STR_NULLOBJ, G_MB_IDENTITY_MATRIX, 0, 0);
    call1(FN_WORLD_START_LOAD, (uint32_t)-1);
    I32(G_ATR_CREDITS_TREE) = (int32_t)gdl_call_i4(FN_ATREE_FILE_LOAD, STR_CREDITS_TREE, 0, 1, (uint32_t)-1);
    FontLoadExtra(STR_CREDITS_FONT, 8);
    call0(FN_SOUND_STOP_ALL);
    I32(G_ATR_PLAYERS) = (int32_t)call0(FN_REGISTERED_PLAYERS);
    I32(G_LL_ATTRACT) = 0;
    demo_timing();
    b = MBAddBlitByName(STR_CRED_ALL00, 0, 0x17F);
    BLIT(b)->z = z;
    b = MBAddBlitByName(STR_CRED_ALL00 + 0xC, 0x100, 0x17F);
    BLIT(b)->z = z;
    b = MBAddBlitByName(STR_CRED_ALL00 + 0x18, 0, 0x7F);
    BLIT(b)->z = z;
    b = MBAddBlitByName(STR_CRED_ALL00 + 0x24, 0x100, 0x7F);
    BLIT(b)->z = z;
    gdl_guest_frame_release();
}

/* One part of the credits: `count` lines from `lines`, `step` pixels apart,
 * from position *pos down (y = ~pos), shown while 0 <= pos < 384 and faded
 * in/out over 16 pixels at both ends (alpha +0x28 of the text record).  The
 * last line at pos >= 0xC1 sets *ended (when `ended` is given).  *printed is
 * cleared when a line is printed. */
static void credits_part(gaddr frame, int32_t *pos, gaddr lines, uint32_t count, int32_t step, int scaled,
                         int *ended, int32_t *printed)
{
    uint32_t i;

    for (i = 0; i < count; i++) {
        int32_t p = *pos;

        if (p < 0)
            break;
        if (p < 0x180) {
            gaddr fmt = U32(lines + i * 4u);
            gaddr text = scaled ? text_printf_scaled(frame, 0x20, ~p, 0xD, 0xFFFFFFu, from_bits(0x3F553F7Du), fmt)
                                : text_printf0(frame, 0x20, ~p, 0xD, 0xFFFFFFu, fmt);

            if (0x180 - p < 0x10)
                GVAR(uint16_t, text + 0x28) = (uint16_t)(0xFF - ((0x180 - p) << 4));
            if (p < 0x10)
                GVAR(uint16_t, text + 0x28) = (uint16_t)((0x10 - p) << 4);
            if (ended && i == count - 1 && !(p < 0xC1))
                *ended = 1;
            *printed = 0;
        }
        *pos = p - step;
    }
}

/* 0x80082590  Draw the scrolling credits at G_ATR_CREDITS_POS (three parts,
 * 21 then 15 pixels per line, the last two at scale 0.833) and advance the
 * position: 3 per frame on the low-resolution display, otherwise 1 plus one
 * for each of the first two parts that has finished (its last line above
 * 0xC1, or nothing of the credits drawn so far).  Returns 1 when nothing was
 * drawn (the credits are over), else 0. */
int32_t AttractCreditsScroll(void)
{
    GDL_SAVED_OWN(0x40FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 fp (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(0x48);
    int32_t pos = I32(G_ATR_CREDITS_POS);
    int32_t nothing = 1; /* a0: cleared by every line drawn */
    int32_t speed = 0;
    int ended = 0;

    credits_part(frame, &pos, G_ATR_CREDITS_A, 28, 0x15, 0, &ended, &nothing);
    if (ended || nothing != 0)
        speed++;
    ended = 0;
    credits_part(frame, &pos, G_ATR_CREDITS_B, 54, 0xF, 1, &ended, &nothing);
    if (ended || nothing != 0)
        speed++;
    credits_part(frame, &pos, G_ATR_CREDITS_C, 14, 0xF, 1, 0, &nothing);
    if (I32(G_LOWRES) != 0)
        I32(G_ATR_CREDITS_POS) = I32(G_ATR_CREDITS_POS) + 3;
    else
        I32(G_ATR_CREDITS_POS) = I32(G_ATR_CREDITS_POS) + speed + 1;
    gdl_guest_frame_release();
    return nothing;
}

/* 0x80082854  Per frame of the credits: the registered players (or, with
 * switch 0x800 of player 4, the sound board resets), serial number and
 * version lines, the scrolling text and the field count.  Ends after 5400
 * fields, when the text is over, or on a switch; not while the sound board
 * reloads. */
void AttractCreditsUpdate(void)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(0x28);
    uint32_t font = I32(G_LOWRES) != 0 ? 0x200u : 1u;
    int32_t over = 0; /* s1 */
    gaddr serial;

    if (I32(G_LL_ATTRACT) != 0) {
        I32(G_ATR_CREDITS_ENDED) = 1;
        AttractStart(-1);
        gdl_guest_frame_release();
        return;
    }
    if ((U32(G_PLAYER_SWITCHES + 12) & 0x800u) != 0)
        text_printf(frame, 0x124, 0x16C, font, 0xFFFF00u, STR_AUDRESET, U32(G_AUDIO_RESET_COUNT));
    else
        text_printf(frame, 0x124, 0x16C, font, 0xFFFF00u, STR_REGISTERED, U32(G_ATR_PLAYERS));
    serial = call0(FN_SERIAL_NUMBER);
    text_printf(frame, 0x124, 0x160, font, 0xFFFF00u, STR_SERIAL, U32(serial));
    text_printf(frame, 0x124, 0x154, font, 0xFFFF80u,
                I32(G_INPUT_MASK_BIT3) != 0 ? STR_VERSION_INFO : STR_DEV_VERSION_INFO, STR_GAME_VERSION);
    if (I32(G_PAUSED) == 0) {
        over = AttractCreditsScroll();
        I32(G_COUNTDOWN) = I32(G_COUNTDOWN) + I32(G_FIELDS_THIS_FRAME);
    }
    if (call1(FN_AUDIO_WAIT_LOAD, 100000) != 0)
        over = -1;
    if (I32(G_PAUSED) == 0 && (U32(G_GAME_FLAGS) & 1u) == 0 && over >= 0) {
        if (I32(G_COUNTDOWN) >= 0x1518 || over != 0 || AttractSwitchesPressed(0) != 0)
            I32(G_LL_ATTRACT) = 1;
    }
    gdl_guest_frame_release();
}

/* 0x80082A44  Make the border blits: four columns (x from G_ATR_BORDER_X) of
 * four untextured blits at y 0x17F, 0x7F, 0x17F, 0x7F, each with +4 set to 1. */
void ScreenBorderBlits(void)
{
    GDL_SAVED_OWN(0x001F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 (saved_width_own.py) */
    gdl_guest_frame(0x30);
    int32_t i, k;

    for (i = 0; i < 4; i++) {
        gaddr row = G_BORDER_BLITS + (uint32_t)i * 16u;
        int16_t x = (int16_t)I32(G_ATR_BORDER_X + (uint32_t)i * 4u);

        U32(row + 0x0) = MBAddBlit(0, 0, x, 0x17F, -1, -1);
        U32(row + 0x4) = MBAddBlit(0, 0, x, 0x7F, -1, -1);
        U32(row + 0x8) = MBAddBlit(0, 0, x, 0x17F, -1, -1);
        U32(row + 0xC) = MBAddBlit(0, 0, x, 0x7F, -1, -1);
        for (k = 0; k < 4; k++)
            GVAR(uint8_t, U32(row + (uint32_t)k * 4u) + 4u) = 1;
    }
    gdl_guest_frame_release();
}
