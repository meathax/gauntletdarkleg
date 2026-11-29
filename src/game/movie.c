/* Module "movie" (0x80053B8C .. 0x80054254): full-screen movies.  See
 * movie.h. */
#include "movie.h"
#include "engine/mb_assets.h"
#include "engine/mb_tree.h"
#include "game/pickups_hud.h"

#define MOVIE_DEF(i) GPTR(MovieDef, G_MOVIES + (uint32_t)(i) * 0x28u)
#define PLAY GPTR(MoviePlay, G_MOVIE_PLAY)
#define I32(a) GVAR(int32_t, a)
#define U32(a) GVAR(uint32_t, a)

/* the debug text line of the movie player: column 1, line 0x2C */
static void debug_line(gaddr fmt, uint32_t a3, uint32_t s0, uint32_t s1)
{
    gdl_guest_regs r = { { 1, 0x2C, fmt, a3 } };

    r.stack[0] = s0;
    r.stack[1] = s1;
    r.stack_words = 2; /* two stack words (fifth and sixth arguments); required under a caller's guest frame (AttractMovieUpdate) */
    gdl_guest_call(FN_DEBUG_LINE, &r);
}

static void set_alpha(gaddr blit, uint32_t alpha)
{
    if (blit != 0)
        GVAR(uint8_t, blit + 5) = (uint8_t)alpha;
}

/* 0x80053B8C  Load the frames model of movie `movie` (deferred texture load,
 * 128 KiB of texture memory), reset the playback state to its first frame
 * and put a full-screen blit (512 x 384) of the model's textures on the
 * screen, opaque.  Returns 1 when no blit could be made. */
int32_t MovieLoad(int32_t movie)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    MovieDef *def = MOVIE_DEF(movie);
    MoviePlay *pl = PLAY;
    int32_t model;
    gaddr blit;

    I32(G_MOVIE) = movie;
    model = MBOX_LoadModelDeferred(def->model, 0x20000, 1);
    pl->model = model;
    pl->frame = 0;
    pl->elapsed = 0;
    pl->loops = 0;
    pl->base = def->first;
    blit = MBAddBlit(0, (uint32_t)model << 16, 0, 0x180, 0x200, 0x180);
    pl->blit = blit;
    if (blit != 0)
        GVAR(uint8_t, blit + 5) = 0xFF;
    I32(G_MOVIE_PHASE) = MOVIE_PHASE_INIT;
    return pl->blit == 0;
}

/* 0x80053C4C  Frame (texture index) of the movie shown. */
int32_t MovieGetFrame(void)
{
    return PLAY->frame;
}

/* 0x80053C58  Show one logic frame of the movie playing, its textures read
 * into `texbuf`.  Three phases:
 * - fade in (until `fade_in` fields have passed, unless a pass has already
 *   completed): the blit's transparency goes from 255 down to the base, the
 *   first frame is loaded once; returns 0;
 * - fade out (no loop and the play time first + elapsed * rate / 60 has
 *   passed the last frame): from the base up to 255, returning 1 once 255
 *   is reached (immediately, without a fade, when fade_out is 0);
 * - play: the frame for the elapsed time is loaded; after the last frame a
 *   looping movie restarts at its loop frame (and its fade-in time), counting
 *   the passes, a movie without loop stays on the last frame with 1 pass.
 *   Returns the passes.
 * The base transparency is 0xC0 while combination 0 (G_GAME_FLAGS bit 0) is
 * held, else 0.  Divisions by zero and the overflow of -2^31 / -1 trap, as in
 * the original (no movie has a zero rate or fade time with a negative time). */
int32_t MoviePlayFrame(gaddr texbuf)
{
    GDL_SAVED_OWN(0x000F0000u); /* raw SW/LW: s0 s1 s2 s3 (saved_width_own.py) */
    MoviePlay *pl = PLAY;
    int32_t loops = pl->loops;
    MovieDef *def = MOVIE_DEF(I32(G_MOVIE));
    int32_t elapsed = pl->elapsed;
    uint32_t flags = U32(G_GAME_FLAGS);
    int32_t model = pl->model;
    int32_t base_alpha = (flags & 1) != 0 ? 0xC0 : 0;
    int32_t last = def->last;
    uint32_t loop = def->loop;
    int32_t rate = def->rate;
    int32_t alpha, t, len, frame;

    if (loops == 0 && elapsed < def->fade_in) {
        int32_t fade = def->fade_in;

        alpha = base_alpha + ((fade - elapsed) * 255) / fade;
        if (!(alpha < 0x100))
            alpha = 0xFF;
        set_alpha(pl->blit, (uint32_t)alpha);
        pl->elapsed = pl->elapsed + I32(G_FIELDS_THIS_FRAME);
        if (pl->frame != def->first) {
            pl->frame = def->first;
            MBBGLoadTexture(model, def->first, 1, texbuf);
        }
        debug_line(STR_MOVIE_FADE_IN, (uint32_t)elapsed, (uint32_t)def->fade_in, 0);
        I32(G_MOVIE_PHASE) = MOVIE_PHASE_FADE_IN;
        return 0;
    }

    t = pl->elapsed - def->fade_in;
    len = ((def->last - def->first) * 60) / rate;
    if ((loop & 0x10000) == 0 && len < t) {
        int32_t fade = def->fade_out, over, done;

        if (fade == 0) {
            I32(G_MOVIE_PHASE) = MOVIE_PHASE_FADE_OUT;
            return 1;
        }
        over = t - len;
        alpha = base_alpha + (over * 255) / fade;
        done = 0;
        if (!(alpha < 0x100)) {
            alpha = 0xFF;
            done = 1;
        }
        set_alpha(pl->blit, (uint32_t)alpha);
        pl->elapsed = pl->elapsed + I32(G_FIELDS_THIS_FRAME);
        debug_line(STR_MOVIE_FADE_OUT, (uint32_t)over, (uint32_t)def->fade_out, (uint32_t)alpha);
        I32(G_MOVIE_PHASE) = MOVIE_PHASE_FADE_OUT;
        return done;
    }

    t = t * rate;
    pl->elapsed = pl->elapsed + I32(G_FIELDS_THIS_FRAME);
    frame = pl->base + t / 60;
    set_alpha(pl->blit, 0);
    if ((loop & 0x10000) != 0) {
        if (last < frame) {
            frame = (int32_t)(loop & 0xFFFF);
            pl->base = frame;
            pl->elapsed = def->fade_in;
            loops++;
        }
    } else if (last < frame) {
        frame = last;
        loops = 1;
    }
    pl->frame = frame;
    MBBGLoadTexture(model, frame, 1, texbuf);
    debug_line(STR_MOVIE_FRAME, (uint32_t)frame, 0, 0);
    if (I32(G_GAME_STATE) == 0x400D && (uint32_t)frame < 5)
        HudSetVisible(1);
    set_alpha(pl->blit, (uint32_t)base_alpha);
    pl->loops = loops;
    I32(G_MOVIE_PHASE) = MOVIE_PHASE_PLAY;
    return loops;
}

/* 0x80053FE8  End the soundtrack of the movie: `how` 2 (the movie reached
 * its end value) fades it out after 10 s at volume 0.2 for movie 1 and
 * leaves it playing for the others, unless the movie's keep_sound is set;
 * any other value, or keep_sound, stops it now. */
void MovieSoundEnd(int32_t how)
{
    if (how == 2) {
        int32_t m = I32(G_MOVIE);

        if (MOVIE_DEF(m)->keep_sound == 0) {
            if (m == 1)
                gdl_call_f2(FN_SOUND_STREAM_FADE, 10.0f, gdl_bits_float(0x3E4CCCCDu) /* 0.2 */);
            return;
        }
    }
    gdl_call_i4(FN_SOUND_STREAM_STOP, 0, 0, 0, 0);
}

/* 0x80054060  Start movie `movie` and the load of world `world` that
 * follows it: frame rate of the movie, its end value, a 128 KiB texture
 * buffer from the heap, the movie model and blit (MovieLoad).  The
 * soundtrack starts on the next MovieUpdate, except in demo mode (game state
 * bit 0x8000) when game_debug_80080ac8 returns 0.  Returns what the world
 * load start returned. */
int32_t MovieStart(int32_t movie, int32_t world)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    MovieDef *def = MOVIE_DEF(movie);
    int32_t r;

    I32(G_MOVIE_WORLD_LOADED) = 0;
    I32(G_MOVIE_LOAD_DELAY) = 0;
    gdl_call_i4(FN_SET_FRAME_RATE, (uint32_t)def->rate, 0, 0, 0);
    I32(G_MOVIE_END_VALUE) = def->end_value;
    r = (int32_t)gdl_call_i4(FN_WORLD_START_LOAD, (uint32_t)world, 0, 0, 0);
    U32(G_MOVIE_TEXBUF) = gdl_call_i4(FN_HEAP_ALLOC_MV, 0x20000, 0, 0, 0);
    MovieLoad(movie);
    if ((I32(G_GAME_STATE) & 0x8000) != 0) {
        int32_t d = (int32_t)gdl_call_i4(FN_DEMO_STEP, 0, 0, 0, 0);

        I32(G_MOVIE_DEMO_STEP) = d;
        if (d == 0) {
            I32(G_MOVIE_SOUND_DELAY) = -1;
            return r;
        }
    }
    I32(G_MOVIE_SOUND_DELAY) = 1;
    return r;
}

/* 0x80054138  One frame of the movie: start the soundtrack when its delay
 * runs out (stopping all sound first), play the frame, poll the world load
 * (after G_MOVIE_LOAD_DELAY frames).  Returns 0 while the world is not
 * loaded or MoviePlayFrame returned 0, 2 (and ends the soundtrack) when it
 * returned the movie's end value, else 1. */
int32_t MovieUpdate(void)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    int32_t d = I32(G_MOVIE_SOUND_DELAY), r;

    if (d == 0) {
        if (MOVIE_DEF(I32(G_MOVIE))->sound >= 0) {
            gdl_call_i4(FN_SOUND_STOP_ALL, 0, 0, 0, 0);
            gdl_call_i4(FN_SOUND_STREAM, (uint32_t)MOVIE_DEF(I32(G_MOVIE))->sound, 0, 0, 0);
        }
        I32(G_MOVIE_SOUND_DELAY) = -1;
    } else if (d > 0) {
        I32(G_MOVIE_SOUND_DELAY) = d - 1;
    }
    r = MoviePlayFrame(U32(G_MOVIE_TEXBUF));
    if (I32(G_MOVIE_WORLD_LOADED) == 0) {
        int32_t w = I32(G_MOVIE_LOAD_DELAY);

        if (w != 0)
            I32(G_MOVIE_LOAD_DELAY) = w - 1;
        else if (gdl_call_i4(FN_LOAD_GAUNT_WORLD, 0, 0, 0, 0) != 0)
            I32(G_MOVIE_WORLD_LOADED) = 1;
        if (I32(G_MOVIE_WORLD_LOADED) == 0)
            return 0;
    }
    if (r == 0)
        return 0;
    if (r != I32(G_MOVIE_END_VALUE))
        return 1;
    MovieSoundEnd(2);
    return 2;
}
