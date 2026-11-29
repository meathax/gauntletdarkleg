/* Module world (0x8004CE88 .. 0x800527F4), runestone screen part: the typed text of the runestone movie screens
 * (RuneTextReveal), the per-frame update that picks the text from the movie frame (RuneMovieTextUpdate), the
 * start of the screen (RuneMovieStart) and the camera that follows the players (RuneCameraFollow).
 * See world.h. */
#include "gdl_fp.h"
#include "game/world.h"
#include "game/movie.h"
#include "ui/text.h"
#include "engine/mb_tree.h"
#include "engine/mb_assets.h"
#include "audio/game_sound_cues.h" /* GameSound8004891C */
#include "math/gdl_math.h"
#include "libm/gdl_libm.h"
#include "libc/gdl_libc.h"

#define I32(a) GVAR(int32_t, a)
#define U32(a) GVAR(uint32_t, a)
#define F32(a) GVAR(float, a)

void HudSetVisible(int32_t visible);        /* 0x8001A234 (pickups_hud.h) */
void MissilesNop4(int32_t arg);             /* 0x8008B8B8 (missiles.h) */

/* 0x80051F50: print the text `line` of message `msg` centred line by line at y, typing as many characters as
 * `budget` allows (each character costs a little, a tab 2, '.' and ',' one more).  The text is copied to
 * G_RUNE_TEXT first.  Returns 1 when the whole text fits into the budget, 0 when it does not, -1 when the
 * message has no such text.  Lines are drawn in font | 0x100, white, with the message's scale. */
int32_t RuneTextReveal(int32_t msg, int32_t line, int32_t budget, int32_t y)
{
    GDL_SAVED_OWN(0x40FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 fp (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(0x70);
    float cost = 1.75f;           /* budget per character */
    float left = (float)budget;
    int32_t n = 0;                /* characters of the line being built */
    int32_t result = 0;
    gaddr font = frame + 0x18;
    gaddr text, start, p;
    float scale, step;

    if (I32(G_TEXT_LANG) == 1) {
        cost = 5.5f;
        if (msg == 0x97)
            cost = 3.0f;
    }
    GVAR(uint8_t, G_RUNE_TEXT_BUF) = 0;
    text = TextGetString(msg, line, font);
    scale = gdl_bits_float(0x3F2AC083u) * TextMessageScale(msg);
    step = 32.0f * scale;
    if (text == 0) {
        gdl_guest_frame_release();
        return -1;
    }
    gdl_strcpy(GPTR(char, G_RUNE_TEXT), GPTR(char, text));
    start = G_RUNE_TEXT;
    p = G_RUNE_TEXT;
    TextSetShadowColour(0);
    if (I32(G_GAME_STATE) != 0x8002) {
        for (;;) {
            uint8_t ch;
            if (!(0.0f < left))
                break;
            ch = GVAR(uint8_t, p);
            p++;
            if (ch == 0 || ch == 10) {
                GVAR(uint8_t, G_RUNE_TEXT_BUF + (uint32_t)n) = 0;
                if (n > 0) {
                    int32_t w = TextStringWidth(G_RUNE_TEXT_BUF, U32(font), scale);
                    GVAR(float, frame + 0x10) = scale;
                    U32(frame + 0x14) = G_RUNE_TEXT_BUF;
                    TextPrintfScaled(0x100 - (w >> 1), y, U32(font) | 0x100, 0xFFFFFF, scale, G_RUNE_TEXT_BUF);
                }
                y = (int32_t)((float)y + step);
                n = 0;
                GVAR(uint8_t, G_RUNE_TEXT_BUF) = 0;
                start = p;
            } else if (ch == 9) {
                left = left - 2.0f;
            } else {
                if (ch == ',' || ch == '.')
                    left = left - 1.0f;
                GVAR(uint8_t, G_RUNE_TEXT_BUF + (uint32_t)n) = ch;
                n++;
                left = left - cost;
            }
            if (ch == 0) {
                result = 1;
                break;
            }
            if (I32(G_GAME_STATE) == 0x8002)
                break;
        }
    }
    GVAR(uint8_t, G_RUNE_TEXT_BUF + (uint32_t)n) = 0;
    if (n > 0) {
        gaddr nl = 0;
        const char *s = GPTR(const char, start);
        const char *hit = gdl_strchr(s, 10);
        if (hit != 0) {
            nl = gdl_guest(hit);
            GVAR(uint8_t, nl) = 0;
        }
        {
            int32_t w = TextStringWidth(start, U32(font), scale);
            GVAR(float, frame + 0x10) = scale;
            U32(frame + 0x14) = G_RUNE_TEXT_BUF;
            TextPrintfScaled(0x100 - (w >> 1), y, U32(font) | 0x100, 0xFFFFFF, scale, G_RUNE_TEXT_BUF);
        }
    }
    gdl_guest_frame_release();
    return result;
}

/* 0x80052448: per-frame update of the runestone movie screen.  Once the movie is over (or never ran) it returns
 * the mode of the screen; otherwise it asks the movie player, frees the runestone blits when the movie plays,
 * and for movie 0x22 types the text line whose start frame was passed last. */
int32_t RuneMovieTextUpdate(void)
{
    GDL_SAVED_OWN(0x000F0000u); /* raw SW/LW: s0 s1 s2 s3 (saved_width_own.py) */
    int32_t y = (I32(G_TEXT_LANG) == 1) ? 0x13C : 0x148;

    if (I32(G_RUNE_MOVIE_DONE) != 0)
        return I32(G_RUNE_MOVIE_MODE);
    I32(G_RUNE_MOVIE_DONE) = (MovieUpdate() == 2);
    if (I32(G_RUNE_SCREEN_ON) == 0 && I32(G_MOVIE_PHASE) == 2)
        RuneScreenFree();
    if (I32(G_MOVIE) == 0x22) {
        int32_t i = 0;
        int32_t t;
        while ((t = I32(G_RUNE_TEXT_TIMES + 4 * (uint32_t)i)) >= 0) {
            if (MovieGetFrame() < t)
                break;
            i++;
        }
        i--;
        if (i >= 0)
            RuneTextReveal(0x97, i, MovieGetFrame() - I32(G_RUNE_TEXT_TIMES + 4 * (uint32_t)i), y);
    }
    return 0;
}

/* 0x8005221C: start the runestone movie screen: mode 0x27 / 0x28 play movie 0x21 / 0x22; mode 0 plays the movie of
 * the level (record +0xE) when it has one and the map screen is not disabled; otherwise there is no movie. */
void RuneMovieStart(int32_t mode)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    gaddr blit;

    I32(G_GAME_STATE) = 0x400D;
    I32(G_RUNE_MOVIE_MODE) = 1;
    gdl_call_i4(FN_LIGHTS_RESET_RS, 1, 0, 0, 0);
    MBSetFog(0, 0, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f);
    blit = U32(G_TRANSITION_BLIT_RS);
    if (blit != 0)
        GVAR(uint8_t, blit + 4) = 1;
    if ((uint32_t)(mode - 0x27) < 2u) {
        I32(G_RUNE_MOVIE_MODE) = mode;
        MovieStart(mode == 0x28 ? 0x22 : 0x21, -1);
        I32(G_RUNE_MOVIE_DONE) = 0;
        HudSetVisible(0);
        for (int32_t i = 0; i < 5; i++)
            MissilesNop4(i);
        I32(G_RUNE_SCREEN_ON) = 1;
    } else if (I32(G_NO_MAP_SCREEN_FLAGS) == 0 && mode == 0 && GVAR(int16_t, U32(G_LEVEL_INFO) + 0xE) > 0) {
        MovieStart(GVAR(int16_t, U32(G_LEVEL_INFO) + 0xE), -1);
        I32(G_RUNE_MOVIE_DONE) = 0;
        HudSetVisible(0);
        for (int32_t i = 0; i < 5; i++)
            MissilesNop4(i);
        I32(G_RUNE_SCREEN_ON) = 0;
    } else {
        I32(G_RUNE_MOVIE_DONE) = 1;
        I32(G_RUNE_SCREEN_ON) = 0;
    }
}

/* 0x80052644: turn the runestone camera (G_RUNE_CAM_CTX) towards the next player that plays (state 1; the one
 * followed so far when `next` is 0 and it still plays).  `free` != 0 lets the yaw jump, otherwise one call turns
 * it by at most frame time * pi/2. */
void RuneCameraFollow(int32_t free, int32_t next)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    float angles[3];
    float target, step, cur;
    gaddr p;

    if (next != 0 || I32(G_RUNE_CAM_PLAYER) < 0 ||
        I32(G_PLAYERS + (uint32_t)I32(G_RUNE_CAM_PLAYER) * PLAYER_SIZE + 0xC8) != 1) {
        int32_t n = 0;
        do {
            I32(G_RUNE_CAM_PLAYER) = I32(G_RUNE_CAM_PLAYER) + 1;
            if (!(I32(G_RUNE_CAM_PLAYER) < 4))
                I32(G_RUNE_CAM_PLAYER) = 0;
            if (I32(G_PLAYERS + (uint32_t)I32(G_RUNE_CAM_PLAYER) * PLAYER_SIZE + 0xC8) == 1)
                break;
            n++;
        } while (n < 4);
        if (n == 4)
            return;
    }
    p = G_PLAYERS + (uint32_t)I32(G_RUNE_CAM_PLAYER) * PLAYER_SIZE;
    {
        float dx = F32(p + 0x34) - F32(G_RUNE_CAM_CTX + 0x28);
        float dy = F32(p + 0x38) - F32(G_RUNE_CAM_CTX + 0x2C);
        float dz = F32(p + 0x3C) - F32(G_RUNE_CAM_CTX + 0x30);
        (void)dy; /* the original stores the three differences in its frame (dead) */
        target = gdl_atan2f(dx, dz);
    }
    cur = F32(G_RUNE_CAM_YAW);
    step = target - cur;
    if (free == 0) {
        float lim = F32(G_RUNE_YAW_RANGE) * gdl_bits_float(0x3FC90FDBu);
        if (lim < step)
            step = lim;
        if (step < -lim)
            step = -lim;
    }
    F32(G_RUNE_CAM_YAW) = cur + step;
    angles[0] = 0.0f;
    angles[1] = F32(G_RUNE_CAM_YAW);
    angles[2] = 0.0f;
    MatFromAngles2(GPTR(float, G_RUNE_CAM_CTX + 4), angles);
    WorldAttachToNode(G_RUNE_CAM_CTX);
}

/* 0x80051C60: per-frame update of the runestone map screen.  Polls the world load (after G_MAP_DELAY frames),
 * counts the elapsed fields, and (unless `skip`) shows the level's dashes one by one every 30 fields: the level
 * record's table at +0x58 holds a position (x, y; x < 0 ends it) per dash, whose blit "dash_<level>_<n>" is
 * created once with a click sound; when all eight are shown the glow blit pulses.  Returns 1 once the loading
 * is done and the countdown G_MAP_COUNT has run out (and ends the screen with a sound), else 0. */
int32_t RuneMapScreenUpdate(int32_t skip)
{
    GDL_SAVED_OWN(0x40FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 fp (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(0x40);
    int32_t i = 0, y = 0;

    if (I32(G_MAP_LOADED) == 0) {
        if (I32(G_MAP_DELAY) == 0) {
            if (gdl_call_i4(FN_LOAD_GAUNT_WORLD, 0, 0, 0, 0) != 0)
                I32(G_MAP_LOADED) = 1;
        } else {
            I32(G_MAP_DELAY) = I32(G_MAP_DELAY) - 1;
        }
    }
    I32(G_MAP_TIME) = I32(G_MAP_TIME) + I32(G_FIELDS_THIS_FRAME);
    if (skip == 0 && U32(U32(G_LEVEL_INFO) + 0x58) != 0) {
        for (;;) {
            gaddr table = U32(U32(G_LEVEL_INFO) + 0x58);
            gaddr pos = table != 0 ? table + (uint32_t)i * 8u + 8u : 0;
            gaddr slot;
            if (pos == 0) {
                i = 8;
                break;
            }
            if (F32(pos) < 0.0f) {
                i = 8;
                break;
            }
            slot = G_MAP_BLITS + 4 * (uint32_t)i;
            if (U32(slot) == 0) {
                gaddr blit;
                uint32_t tex;
                if (!(y < I32(G_MAP_TIME)))
                    break;
                gdl_call_i4(FN_SPRINTF, G_MAP_NAME_BUF, STR_MAP_DASH, U32(G_LEVEL_INFO) + 8, (uint32_t)(i + 1));
                tex = (uint32_t)MBOX_FindTexture(G_MAP_NAME_BUF, 0, I32(G_MAP_MODEL), I32(G_MAP_MODEL), 1);
                blit = MBAddBlit(0, tex, (int16_t)(int32_t)F32(pos), 0x17F - (int32_t)F32(pos + 4), -1, -1);
                U32(slot) = blit;
                F32(blit + 0x10) = gdl_bits_float(0x4479C000u);
                GameSound8004891C();
            }
            i++;
            y += 0x1E;
            if (!(i < 8))
                break;
        }
        if (U32(G_MAP_GLOW) != 0 && i == 8) {
            int32_t step = I32(G_MAP_GLOW_STEP), a;
            gaddr glow = U32(G_MAP_GLOW);
            GVAR(uint8_t, glow + 4) = 0;
            a = (int32_t)GVAR(uint8_t, U32(G_MAP_GLOW) + 5) + step;
            if (a < 0) {
                a = 0;
                I32(G_MAP_GLOW_STEP) = -step;
            } else if (!(a < 0x100)) {
                a = 0xFF;
                I32(G_MAP_GLOW_STEP) = -step;
            }
            GVAR(uint8_t, U32(G_MAP_GLOW) + 5) = (uint8_t)a;
        }
    }
    I32(G_MAP_COUNT) = I32(G_MAP_COUNT) - I32(G_FIELDS_THIS_FRAME);
    gdl_guest_frame_release();
    if (I32(G_MAP_BUSY) != 0)
        return 0;
    if ((U32(G_GAME_FLAGS) & 1) != 0 || I32(G_MAP_LOADED) == 0 || I32(G_MAP_COUNT) > 0)
        return 0;
    MissilesNop4(4);
    gdl_call_i4(FN_MAP_END_SOUND, 0, 0, 0, 0);
    return 1;
}
