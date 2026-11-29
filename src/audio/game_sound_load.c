/* Module game_sound, part 4: the sound board's bank and stream layer: the init and reset of the board, loading the
 * sound set from aud_data.rom and its banks, the stream start / stop, and the debug overlay.
 *
 * A bank load is asynchronous: AudioLoadBank fills one of four stream slots (GS_STREAMS, 0x34 bytes each: +0 bank
 * index, +4 sound index in the bank, +8 retry count, +0xC the driver record (+0x14 result, +0x18 board offset,
 * +0x20 -> the slot), +0x28 the done callback AudioLoadDone, +0x2C the slot itself) and hands the record to the
 * board driver; AudioLoadDone is called by the driver when the board has the bank.  The count of loads in flight is
 * G_GS_LOADING; AudioWaitLoad polls it (and gives up after 50,000,000 ticks). */
#include "audio/game_sound.h"
#include "audio/game_sound_cues.h"
#include "engine/gdl_engine.h"
#include "libc/gdl_libc.h"

#define I32(a) GVAR(int32_t, (a))
#define U32(a) GVAR(uint32_t, (a))
#define F32(a) GVAR(float, (a))
#define U16(a) GVAR(uint16_t, (a))
#define S16(a) GVAR(int16_t, (a))

#define HW_KEEP_ALIVE 0xA4207000u /* write-only keep-alive byte */

#define STR_GS_RESET_ERR 0x8012948Cu    /* "Audio Reset: Err:%d Timeout:%d LoadErr:%d" */
#define STR_GS_RESET_FAIL 0x801294B8u   /* "Audio Reset Error" */
#define STR_GS_LOAD_TIMEOUT 0x801294CCu /* "Audio Load Timeout" */
#define STR_GS_UNLOAD_ORDER 0x801294E0u /* "Attempt to unload part %s before %s" */
#define STR_GS_LOAD_FAILED 0x80129504u  /* "DCS Audio Bank load failed:%s (%d): %d" */
#define STR_GS_LOAD_FAILED2 0x8012952Cu /* "DCS Audio Bank load failed: %s. Attempts: %d res:%d" */
#define STR_GS_STOP_FAILED 0x80129560u  /* "aud_stream_stop failed: %d" */
#define STR_GS_STOP_TIMEOUT 0x8012957Cu /* "AudioStreamStop: Timeout" */
#define STR_GS_STREAM_ERR 0x80129598u   /* "Audio Stream Err: %s" */
#define STR_GS_MAX_LOADS 0x801295B0u    /* "> MAX (%d) DCS LOADS" */
#define STR_GS_BANK_PATH 0x801295C8u    /* "/d0/audio/%s.bnk" */
#define STR_GS_LOAD_ERR 0x801295DCu     /* "aud_load_bank failed: %d" */
#define STR_GS_AUDIO_DIR 0x801295F8u    /* "audio" */
#define STR_GS_AUDIO_ROM 0x80129600u    /* "aud_data.rom" */
#define STR_GS_NO_MODE 0x80129610u      /* "AUDIO: UNABLE TO FIND MODE %s" */
#define STR_GS_TRY_AGAIN 0x80129630u    /* "RESETTING AUDIO AND TRYING AGAIN" */
#define STR_GS_MODE_ALL 0x80129488u     /* "ALL" */
#define STR_GS_DBG_HEAD1 0x80129320u    /* "AREA:%d STRM:%d.%d LOOP:%d VOL:%d" */
#define STR_GS_DBG_VBL 0x80129344u      /* "%5d" */
#define STR_GS_DBG_HEAD2 0x80129348u    /* "C NAME ..." */
#define STR_GS_DBG_HEAD3 0x80129378u    /* "- ----- ..." */
#define STR_GS_DBG_ROW 0x801293A8u      /* "%d %-18s  %02X %3d %3d %6d %6d" */
#define STR_GS_DBG_ROW_FREE 0x801293C8u /* "%d     ..." */

#define SLOT(i) (GS_STREAMS + (uint32_t)(i) * 0x34u)

/* 0x80044B00
 * Bring the sound layer up: reset the board, load the sound set "ALL" and clear the layer's state; set mono or
 * stereo from the game's mono flag and the pan scale from the listener view. */
void AudioInit(void)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    int32_t mono;
    gaddr view;
    float range;

    I32(G_GS_LOCK) = 1;
    gdl_call_i4(FN_DCS_HW_INIT, 0, 0, 0, 0);
    I32(G_GS_LOADING) = 0;
    AudioCuesReset();
    AudioQueuesReset();
    AudioLoadSet(STR_GS_MODE_ALL);
    I32(G_GS_ERRORS) = 0;
    I32(G_GS_SEND_FAILS) = 0;
    I32(G_GS_CUE_FULL) = 0;
    I32(G_GS_DCS_STATUS) = 0;
    I32(G_GS_W8018E500) = 0;
    I32(G_GS_STREAM_BUSY) = 0;
    I32(G_GS_STREAM_FLAG) = 0;
    I32(G_GS_W8018E51C) = 1;
    mono = (I32(0x8021CBC8u) & 0x8000) != 0;
    I32(G_GS_MONO) = mono;
    gdl_call_i4(FN_DCS_MONO, (uint32_t)!mono, 0, 0, 0);
    I32(G_GS_LOCK) = 0;
    view = (gaddr)I32(G_MB_CUR_VIEW);
    range = (F32(view + 0x40u) - F32(view + 0x3Cu)) / 255.0f;
    F32(G_GS_PAN_SCALE) = 1.0f / range;
}

/* 0x80044C44
 * Reset the board after errors (or always when `quiet` is not zero): report the error counts, clear them, reset
 * the board through the driver, wait until it answers 1 and reload every bank of the current set. */
void AudioReset(int32_t quiet)
{
    GDL_SAVED_OWN(0x001F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 (saved_width_own.py) */
    int32_t n = 0;
    int32_t i;

    if (quiet == 0 && I32(G_GS_ERRORS) == 0 && I32(G_GS_CUE_FULL) == 0 && I32(G_GS_SEND_FAILS) == 0)
        return;
    if (I32(G_GS_RELEASE) == 0 && (I32(G_GS_ERRORS) != 0 || I32(G_GS_CUE_FULL) != 0 || I32(G_GS_SEND_FAILS) != 0)) {
        gdl_call_i4(FN_GS_DEBUG_PRINTF, STR_GS_RESET_ERR, (uint32_t)I32(G_GS_ERRORS), (uint32_t)I32(G_GS_CUE_FULL),
                    (uint32_t)I32(G_GS_SEND_FAILS));
        I32(G_GS_DEBUG_FLAG) = 2;
    }
    if (quiet == 0)
        I32(G_AUDIO_RESET_COUNT) = I32(G_AUDIO_RESET_COUNT) + 1;
    I32(G_GS_ERRORS) = 0;
    I32(G_GS_WAIT_PLAY) = 0;
    I32(G_GS_SEND_FAILS) = 0;
    I32(G_GS_PLAY_TIMEOUTS) = 0;
    I32(G_GS_CUE_FULL) = 0;
    I32(G_GS_LOCK) = 1;
    gdl_call_i4(FN_DCS_RESET, 0, 0, 0, 0);
    do {
        if ((int32_t)gdl_call_i4(FN_DCS_STATUS, 0, 0, 0, 0) == 1) {
            I32(G_GS_LOADING) = 0;
            AudioCuesReset();
            AudioQueuesReset();
            I32(G_GS_W8018E500) = 0;
            I32(G_GS_LOCK) = 0;
            I32(G_GS_STREAM_BUSY) = 0;
            I32(G_GS_STREAM_FLAG) = 0;
            I32(G_GS_W8018E51C) = 1;
            I32(G_GS_STREAM_REPEAT) = -1;
            for (i = 0; i < I32((gaddr)I32(G_GS_BANKSET) + 0x10u); i++) {
                if (AudioLoadBank(i, I32((gaddr)I32(G_GS_BANKSET) + (uint32_t)i * 0x124u + 0x130u), 0, 0) == 0)
                    I32(G_GS_SEND_FAILS) = I32(G_GS_SEND_FAILS) + 1;
            }
            return;
        }
        n++;
    } while (I32(G_GS_RELEASE) != 0 || (float)n <= 400000000.0f);
    I32(G_GS_CUE_FULL) = I32(G_GS_CUE_FULL) + 1;
    gdl_call_i4(FN_GS_DEBUG_PRINTF, STR_GS_RESET_FAIL, 0, 0, 0);
}

/* 0x80044E8C
 * Poll for the end of the bank loads: count `ticks` into a 50,000,000 budget while a load is in flight (past it the
 * loads are given up: reported in the released build, fatal otherwise); returns the loads still in flight. */
int32_t AudioWaitLoad(int32_t ticks)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    gdl_hw_write8(HW_KEEP_ALIVE, 0);
    gdl_call_i4(FN_GS_STATUS_LED, 0x83, 1, 0, 0);
    if (I32(G_GS_LOADING) == 0) {
        I32(G_GS_LOAD_WAIT) = 0;
    } else {
        I32(G_GS_LOAD_WAIT) = I32(G_GS_LOAD_WAIT) + ticks;
        if (I32(G_GS_LOAD_WAIT) > 50000000) {
            if (I32(G_GS_RELEASE) != 0) {
                gdl_call_i4(FN_GS_DEBUG_PRINTF, STR_GS_LOAD_TIMEOUT, 0, 0, 0);
                I32(G_GS_SEND_FAILS) = I32(G_GS_SEND_FAILS) + 1;
                I32(G_GS_LOADING) = 0;
                return 0;
            }
            gdl_call_i4(FN_GS_FATAL_ERROR, STR_GS_LOAD_TIMEOUT, 0, 0, 0);
        }
    }
    return I32(G_GS_LOADING);
}

/* 0x80044F4C
 * Unload the bank of the current set that is named `mode` (a sound set part name, e.g. "LEVELS"): its sounds stop,
 * the board forgets it, and the record is marked as not loaded.  A bank that is loaded after it must have been
 * unloaded first (reported). */
void AudioUnloadBank(gaddr mode)
{
    GDL_SAVED_OWN(0x007F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 (saved_width_own.py) */
    int32_t i = AudioFindBank(mode);
    int32_t j = i + 1;
    gaddr rec;

    if (j < I32((gaddr)I32(G_GS_BANKSET) + 0x10u)) {
        uint32_t o = (uint32_t)j * 0x124u;
        uint32_t p = o + 0x14u;

        do {
            if (I32((gaddr)I32(G_GS_BANKSET) + o + 0x130u) >= 0 && I32(G_GS_RELEASE) != 0)
                gdl_call_i4(FN_GS_FATAL_ERROR, STR_GS_UNLOAD_ORDER, (gaddr)I32(G_GS_BANKSET) + (uint32_t)i * 0x124u + 0x14u,
                            (gaddr)I32(G_GS_BANKSET) + p, 0);
            p += 0x124u;
            j++;
            o += 0x124u;
        } while (j < I32((gaddr)I32(G_GS_BANKSET) + 0x10u));
    }
    rec = (gaddr)I32(G_GS_BANKSET) + (uint32_t)i * 0x124u + 0x14u;
    AudioVoiceStopSound(I32(rec + (uint32_t)I32(rec + 0x11Cu) * 4u + 0x1Cu));
    if (I32(rec + 0x11Cu) >= 0) {
        U16((gaddr)I32((gaddr)I32(G_GS_SOUNDS) + 0x10u) + (uint32_t)I32(rec + (uint32_t)I32(rec + 0x11Cu) * 4u + 0x1Cu) * 0x2Cu + 0x2Au) = 0;
        gdl_call_i4(FN_DCS_BANK_UNLOAD, 0, 0, 0, 0);
        I32(rec + 0x11Cu) = -1;
        I32(rec + 0x120u) = -1;
    }
}

/* 0x8004514C
 * The board's "bank loaded" callback, called with the driver record of the slot: on success the bank is marked as
 * the loaded sound of its part (and the board's offset read back); on failure the load is reported and, in a build
 * that retries, started again (at most five attempts). */
void AudioLoadDone(gaddr rec)
{
    GDL_SAVED_OWN(0x000F0000u); /* raw SW/LW: s0 s1 s2 s3 (saved_width_own.py) */
    gaddr slot = (gaddr)I32(rec + 0x20u);
    gaddr bnk = (gaddr)I32(G_GS_BANKSET) + (uint32_t)I32(slot) * 0x124u + 0x14u;
    gaddr snd = (gaddr)I32((gaddr)I32(G_GS_SOUNDS) + 0x10u) + (uint32_t)I32(bnk + (uint32_t)I32(slot + 4u) * 4u + 0x1Cu) * 0x2Cu;

    if (I32(rec + 0x14u) == 1) {
        gaddr out = gdl_guest_alloca(32);
        uint16_t h = U16(rec + 0x18u);

        I32(bnk + 0x11Cu) = I32(slot + 4u);
        U16(snd + 0x28u) = h;
        gdl_call_i4(FN_DCS_BANK_INFO, (uint32_t)(int32_t)(int16_t)h, out, out + 2u, 0);
        I32(G_GS_LOAD_WAIT) = 0;
        U16(snd + 0x2Au) = U16(out);
        I32(G_GS_LOADING) = I32(G_GS_LOADING) - 1;
        I32(bnk + 0x120u) = (int32_t)(uint32_t)U16(snd + 0x2Au);
    } else {
        int32_t tries;

        gdl_call_i4(FN_GS_DEBUG_PRINTF, STR_GS_LOAD_FAILED, snd + 0x10u, (uint32_t)I32(slot + 8u), (uint32_t)I32(rec + 0x14u));
        U16(snd + 0x28u) = 0xFFFEu;
        I32(G_GS_LOAD_WAIT) = 0;
        I32(G_GS_SEND_FAILS) = I32(G_GS_SEND_FAILS) + 1;
        I32(G_GS_LOADING) = I32(G_GS_LOADING) - 1;
        if (I32(G_GS_RELEASE) == 0) {
            tries = I32(slot + 8u);
            if (tries < 5)
                AudioLoadBank(I32(slot), I32(slot + 4u), 2, tries + 1);
            else
                gdl_call_i4(FN_GS_FATAL_ERROR, STR_GS_LOAD_FAILED2, snd + 0x10u, (uint32_t)tries, (uint32_t)I32(rec + 0x14u));
        }
    }
    I32(slot) = -1;
}

/* 0x800452E4
 * Stop the stream: ask the board for its stream status (negative: the stream is gone; -2 is not reported) and wait
 * for the stream flag to clear, with a timeout of 15 * G_GS_TIMEOUT_UNIT counts (fatal). */
void AudioStreamStop(void)
{
    GDL_SAVED_OWN(0x001F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 (saved_width_own.py) */
    uint32_t t0 = gdl_call_i4(FN_GS_READ_COUNT, 0, 0, 0, 0);
    int32_t st = (int32_t)gdl_call_i4(FN_DCS_STREAM_STATUS, 0, 0, 0, 0);

    if (st < 0) {
        I32(G_GS_STREAM_BUSY) = 0;
        if (st != -2 && I32(G_GS_RELEASE) == 0)
            gdl_call_i4(FN_GS_FATAL_ERROR, STR_GS_STOP_FAILED, (uint32_t)st, 0, 0);
    }
    if (I32(G_GS_STREAM_BUSY) != 0) {
        uint32_t limit = U32(G_GS_TIMEOUT_UNIT) * 15u;

        do {
            uint32_t now = gdl_call_i4(FN_GS_READ_COUNT, 0, 0, 0, 0);

            if (limit < (uint32_t)((now - t0) * 2u))
                gdl_call_i4(FN_GS_FATAL_ERROR, STR_GS_STOP_TIMEOUT, 0, 0, 0);
            gdl_hw_write8(HW_KEEP_ALIVE, 0);
        } while (I32(G_GS_STREAM_BUSY) != 0);
    }
}

/* 0x80045400
 * Start the stream whose path is in G_GS_PATH_BUF at `volume`: mode 0 / 1 / 2.. selects the done callback (0: stop and
 * count the part; else stop and flag) and, from 2 up, the board's loop flag. */
void AudioStreamStart(int32_t volume, int32_t mode, int32_t flag)
{
    GDL_SAVED_OWN(0x000F0000u); /* raw SW/LW: s0 s1 s2 s3 (saved_width_own.py) */
    int32_t r;

    AudioStreamStop();
    gdl_call_i4(FN_DCS_STREAM_NAME, G_GS_PATH_BUF, 0, 0, 0);
    gdl_call_i4(FN_DCS_STREAM_PREP, 0, 0, 0, 0);
    if (mode == 0)
        U32(G_GS_STREAM_CB) = FN_GS_STREAM_DONE_A;
    else
        U32(G_GS_STREAM_CB) = FN_GS_STREAM_DONE_B;
    if (mode < 2)
        mode = 0;
    r = (int32_t)gdl_call_i4(FN_DCS_STREAM_START, (uint32_t)volume & 0xFFFFu, (uint32_t)(mode != 0), (uint32_t)flag, G_GS_STREAM_DRV);
    if (r < -1)
        gdl_call_i4(FN_GS_DEBUG_PRINTF, STR_GS_STREAM_ERR, G_GS_PATH_BUF, 0, 0);
    else
        I32(G_GS_STREAM_BUSY) = 1;
    I32(G_GS_STREAM_FLAG) = 0;
    I32(G_GS_STREAM_STATE) = 0;
}

/* 0x800454D8
 * Load sound `sound` (an index in the part's list) of bank `bank` of the current set from the disk: the board
 * driver is handed a slot and calls AudioLoadDone when it has the data.  mode < 2 waits for the load (AudioWaitLoad);
 * retry > 0 is a retry from AudioLoadDone.  Returns 1, or 0 when a waited load failed. */
uint32_t AudioLoadBank(int32_t bank, int32_t sound, int32_t mode, int32_t retry)
{
    GDL_SAVED_OWN(0x40FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 fp (saved_width_own.py) */
    int32_t slot, old, res = 1, fails = 0, expect, idx;
    gaddr rec, sd, sl;
    int32_t r;

    if (retry < 1)
        AudioStreamStop();
    else
        gdl_call_i4(FN_DCS_STREAM_STATUS, 0, 0, 0, 0);
    slot = AudioStreamSlotFree();
    if (slot < 0)
        gdl_call_i4(FN_GS_FATAL_ERROR, STR_GS_MAX_LOADS, 4, 0, 0);
    old = I32(G_GS_LOCK);
    if (sound < 0)
        sound = 0;
    idx = sound;
    I32(G_GS_LOCK) = 1;
    rec = (gaddr)I32(G_GS_BANKSET) + (uint32_t)bank * 0x124u + 0x14u;
    sd = (gaddr)I32((gaddr)I32(G_GS_SOUNDS) + 0x10u) + (uint32_t)I32(rec + (uint32_t)idx * 4u + 0x1Cu) * 0x2Cu;
    U16(sd + 0x28u) = 0xFFFFu;
    U16(sd + 0x2Au) = 0;
    gdl_call_i4(FN_GS_SPRINTF, G_GS_NAME_BUF, STR_GS_BANK_PATH, sd, 0);
    sl = SLOT(slot);
    expect = I32(G_GS_LOADING) + 1;
    I32(sl + 8u) = retry;
    I32(sl) = bank;
    I32(G_GS_LOADING) = expect;
    I32(sl + 4u) = idx;
    U32(sl + 0x28u) = FN_GS_LOAD_DONE;
    U32(sl + 0x2Cu) = sl;
    while ((r = (int32_t)gdl_call_i4(FN_DCS_BANK_LOAD, G_GS_NAME_BUF, sl + 0xCu, (uint32_t)mode, 0)) < 0) {
        if (I32(G_GS_RELEASE) == 0)
            gdl_call_i4(FN_GS_DEBUG_PRINTF, STR_GS_LOAD_ERR, (uint32_t)r, 0, 0);
        fails++;
        if (fails > 10000)
            gdl_call_i4(FN_GS_FATAL_ERROR, STR_GS_LOAD_ERR, (uint32_t)r, 0, 0);
    }
    SoundLogPush(I32(rec + (uint32_t)idx * 4u + 0x1Cu), -255);
    if (mode < 2) {
        while (AudioWaitLoad(1) == expect)
            gdl_hw_write8(HW_KEEP_ALIVE, 0);
        if (S16(sd + 0x28u) < 0)
            res = 0;
    }
    I32(G_GS_LOCK) = old;
    return (uint32_t)res;
}

/* 0x8004573C
 * Load sound `name` of the bank part `mode` and wait as `wait` says (see AudioLoadBank). */
uint32_t AudioLoadBankNamed(gaddr mode, gaddr name, int32_t wait)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    int32_t bank = AudioFindBank(mode);
    int32_t snd = AudioFindBankSound((gaddr)I32(G_GS_BANKSET) + (uint32_t)bank * 0x124u + 0x14u, name);

    return AudioLoadBank(bank, snd, wait, 0);
}

/* 0x800457B0
 * Make sound `name` the loaded one of part `mode`: nothing to do (2) when it already is; else wait for the loads in
 * flight, unload the part and load it. */
uint32_t AudioBankSwitch(gaddr mode, gaddr name, int32_t wait)
{
    GDL_SAVED_OWN(0x001F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 (saved_width_own.py) */
    int32_t bank = AudioFindBank(mode);
    gaddr rec = (gaddr)I32(G_GS_BANKSET) + (uint32_t)bank * 0x124u + 0x14u;
    int32_t snd = AudioFindBankSound(rec, name);
    uint32_t res = 2;

    if (I32(rec + 0x11Cu) != snd) {
        while (AudioWaitLoad(1) != 0)
            ;
        res = 2;
        if (I32(rec + 0x11Cu) != snd) {
            AudioUnloadBank(mode);
            res = AudioLoadBank(bank, snd, wait, 0);
        }
    }
    return res;
}

/* 0x800458B8
 * Load aud_data.rom (the sound index and the sound sets), pick the set named `mode` and load the first sound of
 * each of its parts; on a failure the board is reset and the load tried once more.  Then the per-realm cue tables
 * are rebuilt.  Returns the result of the last bank load. */
uint32_t AudioLoadSet(gaddr mode)
{
    GDL_SAVED_OWN(0x00FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 (saved_width_own.py) */
    uint32_t res = 0;
    int32_t attempt = 0;

    I32(G_GS_BANKSET) = 0;
    gdl_call_i4(FN_GS_STATUS_LED, 0xA3, 1, 0, 0);
    do {
        int32_t i, n;
        gaddr base = G_GS_INDEX_BUF;

        gdl_call_i4(FN_GS_FILE_LOAD_INTO, STR_GS_AUDIO_DIR, STR_GS_AUDIO_ROM, 0x32000, G_GS_INDEX_BUF);
        I32(G_GS_SOUNDS) = (int32_t)base;
        U32(base + 0xCu) = base + U32(base + 0xCu);
        U32(base + 0x10u) = base + U32(base + 0x10u);
        U32(base + 0x14u) = base + U32(base + 0x14u);
        n = I32(base + 4u);
        for (i = 0; i < n; i++)
            U16((gaddr)U32(base + 0x10u) + (uint32_t)i * 0x2Cu + 0x2Au) = 0;
        n = I32(base);
        for (i = 0; i < n; i++) {
            if (gdl_strncmp(GPTR(char, (gaddr)U32(base + 0xCu) + (uint32_t)i * GS_BANK_BIG), GPTR(char, mode), 0x10) == 0) {
                I32(G_GS_BANKSET) = (int32_t)((gaddr)U32(base + 0xCu) + (uint32_t)i * GS_BANK_BIG);
                break;
            }
        }
        if (I32(G_GS_BANKSET) == 0)
            gdl_call_i4(FN_GS_FATAL_ERROR, STR_GS_NO_MODE, mode, 0, 0);
        res = 0;
        for (i = 0; i < I32((gaddr)I32(G_GS_BANKSET) + 0x10u); i++) {
            res = AudioLoadBank(i, 0, 0, 0);
            if (res == 0)
                break;
        }
        if (res != 0)
            break;
        gdl_call_i4(FN_GS_DEBUG_PRINTF, STR_GS_TRY_AGAIN, 0, 0, 0);
        gdl_call_i4(FN_DCS_HW_INIT, 0, 0, 0, 0);
        attempt++;
    } while (attempt < 2);
    GameSoundTablesBuild();
    GameSoundTablesReset();
    gdl_call_i4(FN_GS_STATUS_LED, 0xA1, 1, 0, 0);
    return res;
}

/* DebugTextLine (0x800C41B8, guest code): column, row, format, a3 and `n` stack words */
static void gs_text(uint32_t col, uint32_t row, gaddr fmt, uint32_t a3, const uint32_t *st, uint32_t n)
{
    gdl_guest_regs r = { { col, row, fmt, a3 } };
    uint32_t k;

    for (k = 0; k < n; k++)
        r.stack[k] = st[k];
    r.stack_words = n;
    gdl_guest_call(0x800C41B8u, &r);
}

/* 0x8004444C
 * The sound debug overlay (drawn when operator setting 0x4A is 0x20 or more, in game state 3 with the debug display
 * bit set): the stream state, the vertical-blank count and one line per voice slot (12 slots of the table at
 * 0x8018E540, 0x20 bytes each; the first six follow the board voices, the others are the queued entries). */
void AudioDebugDraw(void)
{
    GDL_SAVED_OWN(0x40FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 fp (saved_width_own.py) */
    int32_t i, line = 0x12;
    uint32_t head[4];

    if ((uint8_t)gdl_call_i4(0x800CAF68u, 0x4A, 0, 0, 0) < 0x20u)
        return;
    if (I32(0x8021D494u) != 3 || (I32(0x8021CCF0u) & 2) == 0)
        return;
    gdl_call_i4(0x800C3F58u, 0x1800, 0, 0, 0);
    head[0] = (uint32_t)I32(G_GS_STREAM_CUR);
    head[1] = (uint32_t)I32(G_GS_STREAM_PART);
    head[2] = (uint32_t)I32(G_GS_STREAM_REPEAT);
    head[3] = (uint32_t)I32(G_GS_STREAM_VOL_NOW);
    gs_text(2, 0xF, STR_GS_DBG_HEAD1, (uint32_t)I32(G_GS_STREAM_WANT), head, 4);
    gs_text(0x23, 0xF, STR_GS_DBG_VBL, (uint32_t)I32(G_GS_VBL) % 100000u, 0, 0);
    gs_text(2, 0x10, STR_GS_DBG_HEAD2, 0, 0, 0);
    gs_text(2, 0x11, STR_GS_DBG_HEAD3, 0, 0, 0);
    for (i = 0; i < 12; i++) {
        gaddr e = 0x8018E540u + (uint32_t)i * 0x20u;
        gaddr voice = GS_VOICES + (uint32_t)i * 0x10u;
        uint32_t row[6];

        if (i >= 6)
            gdl_call_i4(0x800C3F58u, 0x1000, 0, 0, 0);
        if (I32(0x8021CBB4u) == 0) {
            uint32_t v = U32(e + 0x1Cu);

            if (v == 0xFFFFFFFFu || !(v < U32(G_GS_VBL))) {
                if (i >= 6) {
                    if (v == 0xFFFFFFFFu)
                        I32(e) = -1;
                } else if (U32(voice) == U32(e + 8u)) {
                    if (U32(voice + 4u) != U32(e + 0x18u))
                        I32(e) = -1;
                } else {
                    I32(e) = -1;
                }
            } else {
                I32(e) = -1;
            }
        }
        if (I32(e) >= 0) {
            row[0] = (gaddr)I32((gaddr)I32(G_GS_SOUNDS) + 0x14u) + (uint32_t)I32(e) * 0x1Cu;
        } else if (I32(e + 4u) >= 0) {
            gdl_call_i4(0x800C3F58u, 0xC00, 0, 0, 0);
            row[0] = (gaddr)I32((gaddr)I32(G_GS_SOUNDS) + 0x14u) + (uint32_t)I32(e + 4u) * 0x1Cu;
        } else {
            gs_text(2, (uint32_t)line, STR_GS_DBG_ROW_FREE, (uint32_t)i, 0, 0);
            line++;
            continue;
        }
        row[1] = U32(e + 0x18u);
        row[2] = U32(e + 0x10u);
        row[3] = U32(e + 0x14u);
        row[4] = U32(e + 0xCu);
        row[5] = U32(e + 0x1Cu);
        gs_text(2, (uint32_t)line, STR_GS_DBG_ROW, (uint32_t)i, row, 6);
        line++;
    }
}
