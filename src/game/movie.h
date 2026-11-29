/* Module "movie" (0x80053B8C .. 0x80054254; the link-order list puts
 * 0x80053B8C and 0x80053C4C at the end of module runestones, but they belong
 * here): full-screen movies played as a sequence of background textures of a
 * model ("attract" and story movies).  MovieStart loads the movie model and
 * the world that follows it, MovieUpdate runs one frame (start of the
 * soundtrack, fade in, frames at the movie's own rate, loop or fade out) and
 * reports the end.
 *
 * [C] = used by the verified code of this module, [I] = inferred from its use
 * elsewhere or from the data. */
#ifndef GDL_GAME_MOVIE_H
#define GDL_GAME_MOVIE_H
#include <stdint.h>
#include "gdl_guest.h"
#include "gdl_structs.h"

/* ---- movie table: 0x28-byte entries at G_MOVIES (initialised data) ---- */
typedef struct MovieDef {
    gaddr model;       /* +00 [C] model directory of the frames (MBOX_LoadModelDeferred) */
    int32_t first;     /* +04 [C] first frame (texture index) */
    int32_t last;      /* +08 [C] last frame */
    int32_t rate;      /* +0C [C] frames per second (SetFrameRate; frame = first + elapsed * rate / 60) */
    uint32_t loop;     /* +10 [C] bit 16: loop back to frame (loop & 0xFFFF) after the last frame */
    int32_t end_value; /* +14 [C] MovieUpdate returns 2 (and ends the soundtrack) when MoviePlayFrame returns this */
    int32_t fade_in;   /* +18 [C] fields of the fade-in */
    int32_t fade_out;  /* +1C [C] fields of the fade-out (0: none, the movie ends at once) */
    int32_t sound;     /* +20 [C] soundtrack stream (< 0: none) */
    int32_t keep_sound; /* +24 [C] non-zero: the soundtrack is not faded at the end */
} MovieDef;
GDL_OFFSET(MovieDef, fade_in, 0x18); GDL_OFFSET(MovieDef, keep_sound, 0x24); GDL_SIZE(MovieDef, 0x28);

/* ---- playback state at G_MOVIE_PLAY (0x80192500) ---- */
typedef struct MoviePlay {
    int32_t model;   /* +00 [C] model number of the movie */
    gaddr blit;      /* +04 [C] MBBlit showing the frame (0: none); byte +5 is its transparency */
    int32_t elapsed; /* +08 [C] fields since the start (or since the last loop) */
    int32_t frame;   /* +0C [C] frame (texture) shown */
    int32_t base;    /* +10 [C] first frame of the current pass (the loop frame after a loop) */
    int32_t loops;   /* +14 [C] passes completed (a movie without loop: 1 at the end) */
} MoviePlay;
GDL_OFFSET(MoviePlay, loops, 0x14); GDL_SIZE(MoviePlay, 0x18);

#define MOVIE_PHASE_INIT 0     /* [C] */
#define MOVIE_PHASE_FADE_IN 1  /* [C] */
#define MOVIE_PHASE_PLAY 2     /* [C] */
#define MOVIE_PHASE_FADE_OUT 3 /* [C] */

/* ---- globals ---- */
#define G_MOVIES 0x8015463Cu           /* MovieDef[] */
#define G_MOVIE 0x8021CEA0u            /* int32: index of the movie playing */
#define G_MOVIE_PLAY 0x80192500u       /* MoviePlay */
#define G_MOVIE_PHASE 0x801923C0u      /* int32: MOVIE_PHASE_* */
#define G_MOVIE_WORLD_LOADED 0x801923C4u /* int32: LoadGauntWorld has finished */
#define G_MOVIE_TEXBUF 0x801923C8u     /* gaddr: 128 KiB heap buffer for the frame textures */
#define G_MOVIE_LOAD_DELAY 0x801923CCu /* int32: frames before LoadGauntWorld is first polled */
#define G_MOVIE_END_VALUE 0x801923D0u  /* int32: MovieDef.end_value of the movie playing */
#define G_MOVIE_SOUND_DELAY 0x801923D4u /* int32: frames to the soundtrack start (0: start now, -1: started / none) */
#define G_MOVIE_DEMO_STEP 0x8021D038u  /* int32: result of game_debug_80080ac8 [I] */
#define G_GAME_STATE 0x8021CC00u       /* int32: 0x400D = the movie before the first level [I] */
#define G_GAME_FLAGS 0x8021CCF0u       /* u32: switch combinations (input/moves.h); bit 0 brightens the fade to 0xC0 */
#define G_FIELDS_THIS_FRAME 0x8021CC98u /* int32: video fields of this logic frame (2 or 3) */
#define STR_MOVIE_FADE_IN 0x8012B684u  /* "Movie Fadein: %d/%d  " */
#define STR_MOVIE_FADE_OUT 0x8012B69Cu /* "Movie Fadeout: %d/%d  0x%02x  " */
#define STR_MOVIE_FRAME 0x8012B6BCu    /* "Movie Frame: %d  " */

/* ---- original routines called from this module ---- */
#define FN_DEBUG_LINE 0x800C41B8u      /* void game_services_800c41b8(int column, int line, const char *fmt, ...):
                                        * debug text line, shown when the debug display is on */
#define FN_SET_FRAME_RATE 0x800136ECu  /* int SetFrameRate(int images_per_second) */
#define FN_WORLD_START_LOAD 0x80050C38u /* int world_Chimera_0c38(int world): start loading a world (< 0: none) */
#define FN_HEAP_ALLOC_MV 0x800C54A0u   /* gaddr game_services_800c54a0(bytes) */
#define FN_DEMO_STEP 0x80080AC8u       /* int game_debug_80080ac8(void) */
#define FN_SOUND_STOP_ALL 0x800465F0u  /* void game_sound_800465f0(void) (sound hardware) */
#define FN_SOUND_STREAM 0x800479ACu    /* void game_sound_D0AudioStreams_79ac(int stream): start a soundtrack */
#define FN_SOUND_STREAM_STOP 0x80047A24u /* void game_sound_80047a24(void): stop the soundtrack */
#define FN_SOUND_STREAM_FADE 0x80047A5Cu /* void game_sound_80047a5c(float delay, float volume): fade it later */
#define FN_LOAD_GAUNT_WORLD 0x80051000u /* int LoadGauntWorld(void): one step of the world load, non-zero = done */

int32_t MovieLoad(int32_t movie);       /* 0x80053B8C (MovieStart_helper_3b8c) */
int32_t MovieGetFrame(void);            /* 0x80053C4C (get_g_movieFrame_3c4c) */
int32_t MoviePlayFrame(gaddr texbuf);   /* 0x80053C58 */
void MovieSoundEnd(int32_t how);        /* 0x80053FE8 (movie_80053fe8) */
int32_t MovieStart(int32_t movie, int32_t world); /* 0x80054060 */
int32_t MovieUpdate(void);              /* 0x80054138 (movie_80054138) */
#endif
