/* Module game_sound, part 5: the streamed music (the files of /d0/audio/streams played by the board's stream
 * driver), the level / map / shop music entry points, and the realm cue tables (names -> sound ids built by
 * sprintf + AudioFindSound).  The stream driver itself (AudioStreamStart / AudioStreamStop) is in game_sound_load.c. */
#include "audio/game_sound.h"
#include "audio/game_sound_cues.h"
#include "engine/gdl_engine.h"
#include "game/game_main.h"
#include "game/world.h"
#include "libc/gdl_libc.h"

#define I32(a) GVAR(int32_t, (a))
#define U32(a) GVAR(uint32_t, (a))
#define F32(a) GVAR(float, (a))
#define U16(a) GVAR(uint16_t, (a))
#define S16(a) GVAR(int16_t, (a))
#define U8(a) GVAR(uint8_t, (a))

#define FN_AUDIO_STREAM_NAMED 0x80047AA0u
#define FN_GS_STOP_ALL 0x800465F0u
#define STR_GS_PART_LEVELS 0x80129754u  /* "LEVELS" */
#define STR_GS_PART_SELECT 0x8012975Cu  /* "SELECT" */
#define STR_GS_PART_PROMOTE 0x80129764u /* "PROMOTE" */
#define STR_GS_PART_WIZTOWER 0x80129910u /* "WIZTOWER" */
#define STR_GS_STREAM_PROMOTE 0x8012976Cu /* "promote" */
#define STR_GS_STREAM_RETIRE 0x80129774u  /* "retire" */
#define STR_GS_FMT_S 0x8012969Cu    /* "%s" */
#define STR_GS_FMT_SC 0x801296A0u   /* "%s%c" */
#define STR_GS_FMT_S_D 0x801296A8u  /* "%s_%d" */
#define STR_GS_EXT_S 0x801296B0u    /* ".s" */
#define STR_GS_EXT_RAW 0x801296B4u  /* ".raw" */
#define STR_GS_STREAMS_DIR 0x801296BCu /* "audio/streams" */
#define STR_GS_NO_STREAM 0x801296CCu /* "Audio stream does not exist: %s" */
#define STR_GS_STREAM_PATH 0x801296ECu /* "/d0/audio/streams/%s" */
#define STR_GS_ELV_ROTATE 0x80129704u /* "S_%sROTATE" */
#define STR_GS_ELV_ROTATE_B 0x80129710u /* "S_ELV%s%cB" */
#define STR_GS_ELV_ROTATE_C 0x8012971Cu /* "S_ELV%s%c" */
#define STR_GS_ELV_STOP 0x80129728u /* "S_%sSTOP" */
#define STR_GS_ELV_STOP_B 0x80129734u /* "S_ELV%sSTP%cB" */
#define STR_GS_ELV_STOP_C 0x80129744u /* "S_ELV%sSTP%c" */
#define STR_GS_MAP 0x80129948u      /* "MAP_%c" */
#define STR_GS_S_MAP 0x80129950u    /* "S_MAP_%c" */
#define STR_GS_SHOP 0x8012995Cu     /* "SHOP_%c" */
#define STR_GS_S_SHOP 0x80129964u   /* "S_SHOP_%c" */
#define STR_GS_TITLE_PATH 0x80129AF4u /* "/d0/audio/streams/%s.raw" */
#define STR_GS_TAB_S1 0x80129B10u   /* "S_%s%s1" */
#define STR_GS_TAB_S2 0x80129B18u   /* "S_%s%s2" */
#define STR_GS_ENDGAME 0x8012A41Cu  /* "/d0/audio/streams/endgame.raw" */

#define G_GS_REALM_NAMES 0x80152DFCu /* gaddr[4]: realm names ("WAR", ...) */
#define G_GS_MONSTER_NAMES 0x801270E8u /* 16 four-byte monster names */
#define G_GS_ALARM_PTRS 0x8021D440u /* gaddr[4] */

/* sprintf into the name buffer (guest libc) */
static void sprintf_name(gaddr fmt, uint32_t a2, uint32_t a3)
{
    gdl_call_i4(FN_GS_SPRINTF, G_GS_NAME_BUF, fmt, a2, a3);
}

static int32_t realm_char(void) { return (int32_t)(int8_t)WorldRealmLetter(0); }

/* 0x80046D9C
 * Start the next part of the level music stream: the script record (+0x54 of the level record) names the file
 * (+0x18), its parts (+0x28 count, +0x2A "has .s", +0x2C part lengths per stream); the part index of the want
 * word is clamped, the name built (letter and _part suffixes), and, if the file exists, the stream is started
 * (mode 1 for the last part, 2 for a single-part stream). */
void AudioStreamNext(void)
{
    GDL_SAVED_OWN(0x001F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 (saved_width_own.py) */
    gaddr rec, name;
    int32_t want, sh, cur, mode = 0, flag;
    uint32_t tmp;

    if (I32(G_GS_STREAM_BUSY) != 0) {
        if (I32(G_GS_STREAM_WANT) == I32(G_GS_STREAM_CUR))
            return;
        if (I32(G_GS_STREAM_STATE) <= 0)
            return;
        if (I32(G_GS_STREAM_STATE) < 2 && I32(G_GS_STREAM_VOL_NOW) >= 4)
            return;
        if (S16((gaddr)I32((gaddr)I32(G_GS_LEVEL_SCRIPT) + 0x54u) + 0x28u) < 2) {
            I32(G_GS_STREAM_WANT) = 0;
            I32(G_GS_STREAM_STATE) = 0;
            return;
        }
    }
    rec = (gaddr)I32((gaddr)I32(G_GS_LEVEL_SCRIPT) + 0x54u);
    if (rec == 0)
        return;
    if (I32(G_GS_LOADING) != 0)
        return;
    want = I32(G_GS_STREAM_WANT);
    sh = S16(rec + 0x28u);
    if (want < 0)
        want = 0;
    if (!(want < sh))
        want = sh - 1;
    if (want == I32(G_GS_STREAM_CUR)) {
        if (I32(G_GS_STREAM_PART) == I32(G_GS_STREAM_PART_OLD))
            I32(G_GS_STREAM_REPEAT) = I32(G_GS_STREAM_REPEAT) + 1;
        else
            I32(G_GS_STREAM_REPEAT) = 0;
    } else {
        I32(G_GS_STREAM_PART) = 0;
        I32(G_GS_STREAM_REPEAT) = 0;
    }
    I32(G_GS_STREAM_CUR) = want;
    rec = (gaddr)I32((gaddr)I32(G_GS_LEVEL_SCRIPT) + 0x54u);
    I32(G_GS_STREAM_PART_OLD) = I32(G_GS_STREAM_PART);
    tmp = gdl_guest_alloca(16);
    name = tmp;
    sh = S16(rec + 0x28u);
    if (sh == 1)
        gdl_call_i4(FN_GS_SPRINTF, name, STR_GS_FMT_S, rec + 0x18u, 0);
    else
        gdl_call_i4(FN_GS_SPRINTF, name, STR_GS_FMT_SC, rec + 0x18u,
                    (uint32_t)(int32_t)GVAR(int8_t, 0x8012968Cu + (uint32_t)I32(G_GS_STREAM_CUR)));
    cur = I32(G_GS_STREAM_CUR);
    if (S16((gaddr)I32((gaddr)I32(G_GS_LEVEL_SCRIPT) + 0x54u) + 0x2Cu + (uint32_t)cur * 2u) >= 2)
        gdl_call_i4(FN_GS_SPRINTF, G_GS_NAME_BUF, STR_GS_FMT_S_D, name, (uint32_t)(I32(G_GS_STREAM_PART) + 1));
    else
        gdl_strcpy(GPTR(char, G_GS_NAME_BUF), GPTR(char, name));
    flag = S16((gaddr)I32((gaddr)I32(G_GS_LEVEL_SCRIPT) + 0x54u) + 0x2Au) != 0;
    if (flag == 1)
        gdl_strcat(GPTR(char, G_GS_NAME_BUF), GPTR(char, STR_GS_EXT_S));
    gdl_strcat(GPTR(char, G_GS_NAME_BUF), GPTR(char, STR_GS_EXT_RAW));
    if (gdl_call_i4(FN_GS_FILE_EXISTS, STR_GS_STREAMS_DIR, G_GS_NAME_BUF, 0, 0) == 0) {
        gdl_call_i4(FN_GS_DEBUG_PRINTF, STR_GS_NO_STREAM, G_GS_NAME_BUF, 0, 0);
        AudioStreamStop();
        I32(G_GS_STREAM_BUSY) = 1;
        return;
    }
    gdl_call_i4(FN_GS_SPRINTF, G_GS_PATH_BUF, STR_GS_STREAM_PATH, G_GS_NAME_BUF, 0);
    rec = (gaddr)I32((gaddr)I32(G_GS_LEVEL_SCRIPT) + 0x54u);
    if (((int32_t)I32(G_GS_STREAM_PART) + 1) == (int32_t)S16(rec + 0x2Cu + (uint32_t)I32(G_GS_STREAM_CUR) * 2u))
        mode = 1;
    if (mode != 0 && S16(rec + 0x28u) == 1)
        mode = 2;
    AudioStreamStart((int32_t)U16(G_GS_STREAM_VOL), mode, flag);
    I32(G_GS_STREAM_PART) = I32(G_GS_STREAM_PART_OLD);
}

/* 0x800470A0
 * Look up the lift sounds of the six lift names (8 bytes each at 0x80154100; '*' marks the rotating platform):
 * the start sound and the stop sound of each name; names with no start sound take the first one found. */
void AudioLiftSounds(void)
{
    GDL_SAVED_OWN(0x00FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 (saved_width_own.py) */
    int32_t first0 = -1, first1 = -1;
    gaddr e = 0x80191958u;
    gaddr nm = G_GS_ELV_NAMES;
    int32_t i;

    for (i = 0; i < 6; i++, e += 8u, nm += 8u) {
        int32_t r;

        if (GVAR(int8_t, nm) == '*') {
            sprintf_name(STR_GS_ELV_ROTATE, nm + 1u, 0);
        } else {
            int32_t ch = realm_char();

            sprintf_name(I32((gaddr)I32(G_GS_LEVEL_SCRIPT) + 0x34u) >= 0 ? STR_GS_ELV_ROTATE_B : STR_GS_ELV_ROTATE_C, nm, (uint32_t)ch);
        }
        r = AudioFindSound(G_GS_NAME_BUF, -1, 0);
        I32(e) = r;
        if (r >= 0) {
            if (GVAR(int8_t, nm) == '*') {
                sprintf_name(STR_GS_ELV_STOP, nm + 1u, 0);
            } else {
                int32_t ch = realm_char();

                sprintf_name(I32((gaddr)I32(G_GS_LEVEL_SCRIPT) + 0x34u) >= 0 ? STR_GS_ELV_STOP_B : STR_GS_ELV_STOP_C, nm, (uint32_t)ch);
            }
            r = AudioFindSound(G_GS_NAME_BUF, -1, 0);
            I32(e + 4u) = r;
            if (first0 < 0) {
                first0 = I32(e);
                first1 = I32(e + 4u);
            }
        }
    }
    for (i = 0, e = 0x80191958u; i < 6; i++, e += 8u) {
        if (I32(e) < 0) {
            I32(e) = first0;
            I32(e + 4u) = first1;
        }
    }
}

/* 0x800472A0
 * Start the music of a level: wait for the sound queues, stop everything, reset the stream state, switch the
 * LEVELS part to the level's script and start its first stream. */
void AudioLevelStart(void)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    uint32_t id = ((uint32_t)I32(G_GS_LEVEL_MODE) << 8) | (uint32_t)GVAR(uint8_t, G_GS_LEVEL_IDX);

    while (AudioWaitPlay(1) != 0)
        ;
    gdl_call_i4(0x800DD944u, 0x1E, 0, 0, 0);
    gdl_call_i4(FN_GS_STOP_ALL, 0, 0, 0, 0); /* AudioStopAll (modelled by the harness: reached as guest code) */
    I32(G_GS_STREAM_ID) = (int32_t)id;
    I32(G_GS_STREAM_VOL) = 100;
    I32(G_GS_STREAM_VOL_NOW) = 100;
    I32(G_GS_STREAM_CUR) = 0;
    I32(G_GS_DUCK_END) = 0;
    I32(G_GS_STREAM_WANT) = 0;
    I32(G_GS_STREAM_STATE) = 0;
    I32(G_GS_THROTTLE) = 0;
    AudioUnloadBank(STR_GS_PART_LEVELS);
    AudioBankSwitch(STR_GS_PART_LEVELS, (gaddr)I32((gaddr)I32(G_GS_LEVEL_SCRIPT) + 0x54u), 2);
    I32(G_GS_STREAM_PART) = 0;
    AudioStreamNext();
    AudioLiftSounds();
}

/* 0x80047378
 * Stop the stream if one is current and mark none current. */
void AudioStreamCancel(void)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    if (I32(G_GS_STREAM_CUR) >= 0) {
        AudioStreamStop();
        I32(G_GS_STREAM_CUR) = -1;
    }
}

/* 0x800473B0
 * Once per frame while a level stream is wanted: start the next part when the wanted one changed, and move the
 * stream volume towards its target (the base volume, scaled by the duck factor while a duck lasts, down by 3 while
 * the wanted stream changes) by at most 8 per call. */
void AudioStreamUpdate(void)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    int32_t target, diff;

    if (I32(G_GS_STREAM_ID) < 0)
        return;
    AudioStreamNext();
    if (I32(G_GS_STREAM_STATE) == 1 && I32(G_GS_STREAM_WANT) != I32(G_GS_STREAM_CUR) &&
        S16((gaddr)I32((gaddr)I32(G_GS_LEVEL_SCRIPT) + 0x54u) + 0x28u) >= 2) {
        target = I32(G_GS_STREAM_VOL_NOW);
        if (target >= 4)
            target -= 3;
    } else if (F32(G_GS_GAME_TIME) < F32(G_GS_DUCK_END)) {
        target = (int32_t)((float)I32(G_GS_STREAM_VOL) * F32(G_GS_DUCK_SCALE));
    } else {
        target = I32(G_GS_STREAM_VOL);
    }
    if (target != I32(G_GS_STREAM_VOL_NOW)) {
        diff = target - I32(G_GS_STREAM_VOL_NOW);
        if (diff >= 9)
            target = I32(G_GS_STREAM_VOL_NOW) + 8;
        if (diff < -8)
            target = I32(G_GS_STREAM_VOL_NOW) - 8;
        gdl_call_i4(FN_DCS_STREAM_VOLUME, (uint32_t)target & 0xFFFFu, 0, 0, 0);
        I32(G_GS_STREAM_VOL_NOW) = target;
    }
}

/* 0x800474C8
 * Switch the menu music: mode 0 none, 1 and 2 the two songs of the SELECT part (bank 0xB, sounds 0 and 6). */
void AudioMusicMode(int32_t mode)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    if (I32(G_GS_PLAYING_SONG) == mode)
        return;
    if (I32(G_GS_PLAYING_SONG) == 0) {
        AudioQueuesReset();
        AudioUnloadBank(STR_GS_PART_LEVELS);
        AudioBankSwitch(STR_GS_PART_LEVELS, STR_GS_PART_SELECT, 1);
        while (AudioWaitLoad(1) != 0)
            ;
    }
    if (mode == 1) {
        AudioVoiceStopActive(0xB0006);
        AudioPlayNoPos(0xB0000, 100, 1);
    } else if (mode == 2) {
        AudioVoiceStopActive(0xB0000);
        AudioPlayNoPos(0xB0006, 100, 1);
    } else {
        AudioVoiceStopActive(0xB0000);
        AudioVoiceStopActive(0xB0006);
    }
    I32(G_GS_PLAYING_SONG) = mode;
}

/* 0x800475B0
 * Level-end music: 0 loads the PROMOTE part, 1 and 2 stream "promote" / "retire", 3..9 play the sounds of bank 0xC
 * (0, 2, 1, 3, 4, 5, 6); anything else stops the stream. */
void AudioStreamPlayA(uint32_t n)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    static const uint32_t snd[7] = { 0xC0000u, 0xC0002u, 0xC0001u, 0xC0003u, 0xC0004u, 0xC0005u, 0xC0006u };

    if (n >= 100) {
        AudioStreamStop();
        return;
    }
    if (n == 0) {
        AudioQueuesReset();
        AudioUnloadBank(STR_GS_PART_LEVELS);
        AudioBankSwitch(STR_GS_PART_LEVELS, STR_GS_PART_PROMOTE, 1);
        while (AudioWaitLoad(1) != 0)
            ;
    } else if (n == 1) {
        gdl_call_i4(FN_AUDIO_STREAM_NAMED, STR_GS_STREAM_PROMOTE, 1, 0, 0); /* a modelled routine in the harness: reached as guest code */
    } else if (n == 2) {
        gdl_call_i4(FN_AUDIO_STREAM_NAMED, STR_GS_STREAM_RETIRE, 1, 0, 0);
    } else if (n <= 9) {
        AudioPlayNoPos((int32_t)snd[n - 3u], 0xE0, 2);
    } else {
        AudioStreamStop();
    }
}

/* 0x800476BC
 * The same for the wizard's tower: 0 loads the WIZTOWER part, 1 streams "promote", 3..5 play bank 0xD sounds 1..3,
 * 2 does nothing, 6 and up stop the stream. */
void AudioStreamPlayB(uint32_t n)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    if (n >= 10) {
        AudioStreamStop();
        return;
    }
    if (n == 0) {
        AudioQueuesReset();
        AudioUnloadBank(STR_GS_PART_LEVELS);
        AudioBankSwitch(STR_GS_PART_LEVELS, STR_GS_PART_WIZTOWER, 1);
        while (AudioWaitLoad(1) != 0)
            ;
    } else if (n == 1) {
        gdl_call_i4(FN_AUDIO_STREAM_NAMED, STR_GS_STREAM_PROMOTE, 1, 0, 0); /* a modelled routine in the harness: reached as guest code */
    } else if (n == 2) {
        return;
    } else if (n <= 5) {
        AudioPlayNoPos((int32_t)(0xD0000u + (n - 2u)), 0xE0, 2);
    } else {
        AudioStreamStop();
    }
}

/* 0x80047790
 * The map screen music: stop the menu songs, reset the queues, and (unless the realm is 'S') load the realm's MAP
 * part and play its "S_MAP_<realm>" sound. */
void AudioMapMusic(void)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    int32_t letter = realm_char();
    int32_t snd;

    AudioVoiceStopActive(0xB0000);
    AudioVoiceStopActive(0xB0006);
    AudioQueuesReset();
    I32(G_GS_STREAM_ID) = -1;
    if (letter != 'S') {
        sprintf_name(STR_GS_MAP, (uint32_t)letter, 0);
        AudioUnloadBank(STR_GS_PART_LEVELS);
        AudioBankSwitch(STR_GS_PART_LEVELS, G_GS_NAME_BUF, 1);
        while (AudioWaitLoad(1) != 0)
            ;
        sprintf_name(STR_GS_S_MAP, (uint32_t)realm_char(), 0);
        snd = AudioFindSound(G_GS_NAME_BUF, -1, 1);
        if (snd >= 0)
            AudioPlayNoPos(snd, 100, 1);
    }
}

/* 0x80047888 and 0x80047990: stop the sounds of use 1 */
void AudioStopLoop(void) { AudioVoiceStopByUse(1); }
void AudioStopLoop2(void) { AudioVoiceStopByUse(1); }

/* 0x800478A4
 * The shop music: like the map music with the SHOP_<realm> part and its "S_SHOP_<realm>" sound. */
void AudioShopMusic(void)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    int32_t snd;

    sprintf_name(STR_GS_SHOP, (uint32_t)realm_char(), 0);
    AudioVoiceStopActive(0xB0000);
    AudioVoiceStopActive(0xB0006);
    AudioQueuesReset();
    I32(G_GS_STREAM_ID) = -1;
    AudioUnloadBank(STR_GS_PART_LEVELS);
    AudioBankSwitch(STR_GS_PART_LEVELS, G_GS_NAME_BUF, 1);
    while (AudioWaitLoad(1) != 0)
        ;
    sprintf_name(STR_GS_S_SHOP, (uint32_t)realm_char(), 0);
    snd = AudioFindSound(G_GS_NAME_BUF, -1, 1);
    if (snd >= 0)
        AudioPlayNoPos(snd, 100, 1);
}

/* 0x800479AC
 * Start the stream of title `n` (stream name from the name table, parameter from the parameter table; negative:
 * none). */
void AudioTitleStream(int32_t n)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    int32_t param = I32(G_GS_STREAM_TAB + (uint32_t)n * 4u);

    if (param >= 0) {
        gdl_call_i4(FN_GS_SPRINTF, G_GS_PATH_BUF, STR_GS_TITLE_PATH, (uint32_t)I32(G_GS_STREAM_NAMES + (uint32_t)n * 4u), 0);
        AudioStreamStart((int32_t)U16(G_GS_STREAM_VOL), 0, param);
        I32(G_GS_STREAM_ON) = 1;
    }
}

/* 0x80047A24
 * Stop the title stream (or, when none runs, the sounds of use 1). */
void AudioStreamsOff(void)
{
    if (I32(G_GS_STREAM_ON) == 0)
        AudioVoiceStopByUse(1);
    else
        AudioStreamStop();
}

/* 0x80047AA0
 * Start the stream file `name` (/d0/audio/streams/<name>[.s].raw; .s when `flag`). */
void AudioStreamNamed(gaddr name, int32_t flag)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    gdl_call_i4(FN_GS_SPRINTF, G_GS_PATH_BUF, STR_GS_STREAM_PATH, name, 0);
    if (flag != 0)
        gdl_strcat(GPTR(char, G_GS_PATH_BUF), GPTR(char, STR_GS_EXT_S));
    gdl_strcat(GPTR(char, G_GS_PATH_BUF), GPTR(char, STR_GS_EXT_RAW));
    AudioStreamStart((int32_t)U16(G_GS_STREAM_VOL), 0, flag);
}

/* 0x8004B2FC
 * The end-game stream. */
void AudioEndgameStream(void)
{
    gdl_call_i4(FN_GS_SPRINTF, G_GS_PATH_BUF, STR_GS_ENDGAME, 0, 0);
    AudioStreamStart((int32_t)U16(G_GS_STREAM_VOL), 0, 0);
}

/* 0x80047E14
 * The hour-glass timer sound: while a player is in the game with the hour-glass active, the first of its ten
 * timer entries with flag 8 sets the sand level and the ticking sound (bank 0x4C) plays at the player; with no
 * hour-glass the ambient emitters are re-enabled and the ticking stops. */
void GameSoundHourglass(void)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    int32_t p, k;
    int32_t found = 0;
    gaddr pl = GS_PLAYERS;

    for (p = 0; p < 4; p++, pl += GS_PLAYER_STRIDE) {
        if (I32(pl + 0xC8u) != 1 || S16(pl + 0x8FAu) == 0)
            continue;
        for (k = 0; k < 4; k++) {
            gaddr t = U32(G_GS_ALARM_PTRS + (uint32_t)k * 4u);

            if (t != 0)
                U8(t + 4u) = 0;
        }
        for (k = 0; k < 10; k++) {
            if ((U32(pl + 0x114u + (uint32_t)k * 0x10u) & 8u) != 0) {
                HudTimerSetFraction(F32(G_GS_HUD_TOTAL), F32(pl + 0x108u + (uint32_t)k * 0x10u));
                break;
            }
        }
        found = 2;
        break;
    }
    if (found == 0) {
        if (I32(G_GS_LEVEL_MODE) != 0xC) {
            for (k = 0; k < 4; k++) {
                gaddr t = U32(G_GS_ALARM_PTRS + (uint32_t)k * 4u);

                if (t != 0)
                    U8(t + 4u) = 1;
            }
        }
        AudioVoiceStopActive(0x4C);
    } else {
        gaddr pos = pl + GS_PL_POS_B; /* the position of the player found (0x8021E434 + 0x964 * p) */
        uint32_t v;

        if (AudioVoicesPlaying(0x4C) == 0)
            AudioPlayFixed(0x4C, pos, 0x7F, 0x71);
        v = AudioVoicesByUse(0x71);
        if (v != 0)
            AudioVoicePan(v, (uint32_t)AudioPan(pos));
    }
}

/* 0x80048084
 * Look up the monster cue tables of the four realms: for each realm name and each of the sixteen monster names
 * "S_<realm><monster>1" and "...2" (tables 0x801919A8 and 0x80191AA8, 16 entries per realm); the two per-realm
 * words at 0x80191988 and 0x80191998 are cleared. */
void GameSoundTablesBuild(void)
{
    GDL_SAVED_OWN(0x40FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 fp (saved_width_own.py) */
    int32_t realm, k;

    for (realm = 0; realm < 4; realm++) {
        gaddr names = G_GS_MONSTER_NAMES;

        for (k = 0; k < 16; k++, names += 4u) {
            uint32_t o = (uint32_t)k * 4u + (uint32_t)realm * 0x40u;

            sprintf_name(STR_GS_TAB_S1, U32(G_GS_REALM_NAMES + (uint32_t)realm * 4u), names);
            I32(GS_TAB_CHAIN_C + o) = AudioFindSound(G_GS_NAME_BUF, -1, 1);
            sprintf_name(STR_GS_TAB_S2, U32(G_GS_REALM_NAMES + (uint32_t)realm * 4u), names);
            I32(GS_TAB_CHAIN_D + o) = AudioFindSound(G_GS_NAME_BUF, -1, 1);
        }
        I32(GS_TAB_CHAIN_A + (uint32_t)realm * 4u) = -1;
        I32(GS_TAB_CHAIN_B + (uint32_t)realm * 4u) = -1;
    }
}

/* 0x8004BB4C
 * The realm's ambience cue at a position: a few sets of per-level sounds, indexed by level mode - 1 (kind 0: one
 * fixed sound; 1, 2 and 4: a table each; 3: also stop the first table's sound). */
void GameSoundRealm(int32_t kind, gaddr pos)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    int32_t m = I32(G_GS_LEVEL_MODE) - 1;
    gaddr tab;

    switch ((uint32_t)kind) {
    case 0:
        AudioPlayAt(0x5D, pos, 0xE0, 0xA);
        return;
    case 1: tab = 0x8012A60Cu; break;
    case 2: tab = 0x8012A638u; break;
    case 3:
        AudioVoiceStopActive((uint32_t)I32(0x8012A638u + (uint32_t)m * 4u));
        tab = 0x8012A664u;
        break;
    case 4: tab = 0x8012A690u; break;
    default:
        return;
    }
    AudioPlayAt(I32(tab + (uint32_t)m * 4u), pos, 0xE0, 0xA);
}

/* 0x80049DD0
 * Fill the cue tables of monster slot `p` (its type is the word at 0x8022C0D0 + 4 * p) from the sound names built
 * from `name`: the near / far "S_<name><DIE>" sounds of both variants, the hit sounds and, for some types, a bite
 * or strike sound; the golem (type 0x1A) also gets its stomp, born and swing sounds. */
void GameSoundMonsterSet(int32_t p, gaddr name)
{
    GDL_SAVED_OWN(0x40FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 fp (saved_width_own.py) */
    uint32_t b1 = gdl_guest_alloca(32);
    uint32_t b2 = gdl_guest_alloca(32);
    int32_t type = I32(0x8022C0D0u + (uint32_t)p * 4u);
    gaddr die = 0x8012A114u; /* "DIE" */
    int32_t kind = 0, hits = 0;
    int32_t v;
    uint32_t i4;

    if (name == 0 || GVAR(char, name) == 0)
        p = -1;
    I32(G_GS_MONSTER_TAB + (uint32_t)type * 4u) = p;
    switch (type) {
    case 1: case 2: case 4: case 5: case 7: case 8: case 10: case 11: case 13: case 14:
    case 16: case 17: case 19: case 20: case 23:
        if (I32(0x8022C110u + (uint32_t)p * 4u) < 10) {
            gdl_call_i4(FN_GS_SPRINTF, b1, 0x8012A158u, name, 0);
            gdl_call_i4(FN_GS_SPRINTF, b2, 0x8012A154u, name, 0);
            hits = 1;
        } else {
            gdl_call_i4(FN_GS_SPRINTF, b1, 0x8012A154u, name, 0);
            gdl_call_i4(FN_GS_SPRINTF, b2, 0x8012A154u, name, 0);
            hits = 2;
        }
        if (type == 2 || type == 8)
            kind = 1;
        else if (type == 11)
            kind = 2;
        break;
    case 24:
        gdl_call_i4(FN_GS_SPRINTF, b1, 0x8012A158u, name, 0);
        gdl_call_i4(FN_GS_SPRINTF, b2, 0x8012A158u, name, 0);
        hits = 0;
        break;
    case 26:
        gdl_call_i4(FN_GS_SPRINTF, b1, 0x8012A118u, (uint32_t)realm_char(), 0);
        gdl_call_i4(FN_GS_SPRINTF, b2, 0x8012A118u, (uint32_t)realm_char(), 0);
        hits = 0;
        sprintf_name(0x8012A120u, (uint32_t)realm_char(), 0);
        I32(G_GS_MONSTER_SND_A) = AudioFindSound(G_GS_NAME_BUF, -1, 1);
        sprintf_name(0x8012A130u, (uint32_t)realm_char(), 0);
        I32(G_GS_MONSTER_SND_B) = AudioFindSound(G_GS_NAME_BUF, -1, 1);
        sprintf_name(0x8012A13Cu, (uint32_t)realm_char(), 0);
        I32(G_GS_MONSTER_SND_C) = AudioFindSound(G_GS_NAME_BUF, -1, 1);
        die = 0x8012A14Cu; /* "KILL" */
        break;
    default:
        gdl_strcpy(GPTR(char, b1), GPTR(char, name));
        gdl_strcpy(GPTR(char, b2), GPTR(char, name));
        hits = 0;
        kind = type != 0x1A;
        break;
    }
    i4 = (uint32_t)p * 4u;
    sprintf_name(0x8012A15Cu, b1, die);
    if (I32(G_GS_LEVEL_STATE) == 0x25)
        gdl_strcat(GPTR(char, G_GS_NAME_BUF), GPTR(char, 0x8012A168u));
    I32(0x80191C50u + i4) = AudioFindSound(G_GS_NAME_BUF, -1, 1);
    sprintf_name(0x8012A15Cu, b2, die);
    if (I32(G_GS_LEVEL_STATE) == 0x25)
        gdl_strcat(GPTR(char, G_GS_NAME_BUF), GPTR(char, 0x8012A168u));
    I32(0x80191C68u + i4) = AudioFindSound(G_GS_NAME_BUF, -1, 1);
    sprintf_name(0x8012A16Cu, b1, die);
    if (I32(G_GS_LEVEL_STATE) == 0x25)
        gdl_strcat(GPTR(char, G_GS_NAME_BUF), GPTR(char, 0x8012A168u));
    I32(0x80191C80u + i4) = AudioFindSound(G_GS_NAME_BUF, -1, 1);
    sprintf_name(0x8012A16Cu, b2, die);
    if (I32(G_GS_LEVEL_STATE) == 0x25)
        gdl_strcat(GPTR(char, G_GS_NAME_BUF), GPTR(char, 0x8012A168u));
    I32(0x80191C98u + i4) = AudioFindSound(G_GS_NAME_BUF, -1, 1);
    if (hits < 2) {
        sprintf_name(0x8012A178u, b1, 0);
        I32(0x80191CB0u + i4) = AudioFindSound(G_GS_NAME_BUF, -1, 1);
        sprintf_name(0x8012A188u, b1, 0);
        I32(0x80191CC8u + i4) = AudioFindSound(G_GS_NAME_BUF, -1, 1);
    }
    if (hits == 0) {
        sprintf_name(0x8012A178u, b2, 0);
        v = AudioFindSound(G_GS_NAME_BUF, -1, 1);
        I32(0x80191CE0u + i4) = v;
        I32(0x80191CF8u + i4) = v;
        sprintf_name(0x8012A188u, b2, 0);
        v = AudioFindSound(G_GS_NAME_BUF, -1, 1);
        I32(0x80191D10u + i4) = v;
    } else {
        sprintf_name(0x8012A194u, b2, 0);
        I32(0x80191CE0u + i4) = AudioFindSound(G_GS_NAME_BUF, -1, 1);
        sprintf_name(0x8012A1A4u, b2, 0);
        I32(0x80191CF8u + i4) = AudioFindSound(G_GS_NAME_BUF, -1, 1);
        sprintf_name(0x8012A1B4u, b2, 0);
        I32(0x80191D10u + i4) = AudioFindSound(G_GS_NAME_BUF, -1, 1);
        sprintf_name(0x8012A1C0u, b2, 0);
        v = AudioFindSound(G_GS_NAME_BUF, -1, 1);
    }
    I32(0x80191D28u + i4) = v;
    if (kind == 2) {
        sprintf_name(0x8012A1CCu, b1, 0);
        I32(0x80191D40u + (uint32_t)p * 4u) = AudioFindSound(G_GS_NAME_BUF, -1, 1);
        sprintf_name(0x8012A1CCu, b2, 0);
        I32(0x80191D58u + (uint32_t)p * 4u) = AudioFindSound(G_GS_NAME_BUF, -1, 1);
    } else if (kind == 1) {
        sprintf_name(0x8012A1D8u, b1, 0);
        I32(0x80191D40u + (uint32_t)p * 4u) = AudioFindSound(G_GS_NAME_BUF, -1, 1);
        sprintf_name(0x8012A1D8u, b2, 0);
        I32(0x80191D58u + (uint32_t)p * 4u) = AudioFindSound(G_GS_NAME_BUF, -1, 1);
    }
}
