/* Module game_sound, part 3: finding banks and sounds by name, and the small DCS status helpers. */
#include "audio/game_sound.h"
#include "libc/gdl_libc.h"

#define I32(a) GVAR(int32_t, (a))
#define S16(a) GVAR(int16_t, (a))

#define STR_GS_NO_BANK 0x801293F8u       /* "AUDIO: Attempt to replace bank in part %s NOT in mode %s" */
#define STR_GS_NO_BANK_SOUND 0x80129434u /* "AUDIO: Attempt to replace bank %s NOT in part, mode %s" */
#define STR_GS_NO_SOUND 0x8012946Cu      /* "UNABLE TO FIND SOUND: %s" */

/* 0x8004479C
 * Index of the bank of the current sound set whose name (16 bytes at +0 of each 0x124-byte record, from +0x14 of
 * the set) is `name`; -1 (a fatal error in the released build, logged otherwise... see G_GS_RELEASE) when none. */
int32_t AudioFindBank(gaddr name)
{
    GDL_SAVED_OWN(0x000F0000u); /* raw SW/LW: s0 s1 s2 s3 (saved_width_own.py) */
    int32_t i = 0;

    if (I32((gaddr)I32(G_GS_BANKSET) + 0x10u) > 0) {
        do {
            if (gdl_strncmp(GPTR(char, (gaddr)I32(G_GS_BANKSET) + 0x14u + (uint32_t)i * 0x124u), GPTR(char, name), 0x10) == 0)
                break;
            i++;
        } while (i < I32((gaddr)I32(G_GS_BANKSET) + 0x10u));
    }
    if (i == I32((gaddr)I32(G_GS_BANKSET) + 0x10u)) {
        if (I32(G_GS_RELEASE) != 0)
            gdl_call_i4(FN_GS_FATAL_ERROR, STR_GS_NO_BANK, name, (uint32_t)I32(G_GS_BANKSET), 0);
        i = -1;
    }
    return i;
}

/* 0x80044858
 * Index (in the bank record `rec`: +0x18 sounds, +0x1C their bank numbers) of the sound index bank named `name`;
 * -1 when none. */
int32_t AudioFindBankSound(gaddr rec, gaddr name)
{
    GDL_SAVED_OWN(0x001F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 (saved_width_own.py) */
    int32_t n = I32(rec + 0x18u);
    int32_t i = 0;

    if (n > 0) {
        do {
            gaddr bank = (gaddr)I32((gaddr)I32(G_GS_SOUNDS) + 0x10u) + (uint32_t)I32(rec + 0x1Cu + (uint32_t)i * 4u) * 0x2Cu;

            if (gdl_strncmp(GPTR(char, bank + 0x10u), GPTR(char, name), 0x10) == 0)
                break;
            i++;
        } while (i < I32(rec + 0x18u));
        n = I32(rec + 0x18u);
    }
    if (i == n) {
        if (I32(G_GS_RELEASE) != 0)
            gdl_call_i4(FN_GS_FATAL_ERROR, STR_GS_NO_BANK_SOUND, name, (uint32_t)I32(G_GS_BANKSET), 0);
        i = -1;
    }
    return i;
}

/* 0x80044934
 * The id of the sound named `name` (compared over `n` characters, 15 when n is not positive) in any bank of the
 * sound index; -1 when none (reported when `report`), and for an empty name. */
int32_t AudioFindSound(gaddr name, int32_t n, int32_t report)
{
    GDL_SAVED_OWN(0x40FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 fp (saved_width_own.py) */
    int32_t b;

    if (GVAR(char, name) == 0)
        return -1;
    if (!(0 < n))
        n = 0xF;
    if (I32((gaddr)I32(G_GS_SOUNDS) + 4u) > 0) {
        b = 0;
        do {
            gaddr bank = (gaddr)I32((gaddr)I32(G_GS_SOUNDS) + 0x10u) + (uint32_t)b * 0x2Cu;

            if (S16(bank + 0x24u) > 0) {
                int32_t s = 0;

                do {
                    gaddr snd = (gaddr)I32((gaddr)I32(G_GS_SOUNDS) + 0x14u) + (uint32_t)((int32_t)S16(bank + 0x26u) + s) * 0x1Cu;

                    s++;
                    if (gdl_strncmp(GPTR(char, snd), GPTR(char, name), (uint32_t)n) == 0)
                        return I32(snd + 0x10u);
                } while (s < S16(bank + 0x24u));
            }
            b++;
        } while (b < I32((gaddr)I32(G_GS_SOUNDS) + 4u));
    }
    if (report != 0)
        gdl_call_i4(FN_GS_DEBUG_PRINTF, STR_GS_NO_SOUND, name, 0, 0);
    return -1;
}

/* 0x80045878
 * The word at +0x130 of the bank record `name` names (its first sound index; -1 until the bank is loaded). */
int32_t AudioBankFirst(gaddr name)
{
    int32_t idx = AudioFindBank(name);

    return I32((gaddr)I32(G_GS_BANKSET) + (uint32_t)idx * 0x124u + 0x130u);
}

/* 0x800450C4
 * Mark every bank of the current set as not loaded (+0x130 and +0x134 = -1) and tell the DCS driver. */
void AudioBanksClear(void)
{
    gaddr set = (gaddr)I32(G_GS_BANKSET);
    gaddr rec = set;
    int32_t i = 0;

    if (I32(set + 0x10u) > 0) {
        do {
            I32(rec + 0x130u) = -1;
            I32(rec + 0x134u) = -1;
            i++;
            rec += 0x124u;
        } while (i < I32(set + 0x10u));
    }
    gdl_call_i4(FN_DCS_BANKS_CLEAR, 0, 0, 0, 0);
}

/* 0x80045118
 * The first free stream slot (use word negative) of the four, or -1. */
int32_t AudioStreamSlotFree(void)
{
    int32_t i;

    for (i = 0; i < 4; i++)
        if (I32(GS_STREAMS + (uint32_t)i * 0x34u) < 0)
            return i;
    return -1;
}

/* 0x80044AB0
 * Ask the DCS driver for its status word (not while a bank loads). */
void AudioDcsPing(void)
{
    if (I32(G_GS_LOADING) == 0)
        gdl_call_i4(FN_DCS_PING, 0, 0, 0, 0);
}

/* 0x80044AD8
 * The same for the second DCS request. */
void AudioDcsPing2(void)
{
    if (I32(G_GS_LOADING) == 0)
        gdl_call_i4(FN_DCS_PING2, 0, 0, 0, 0);
}

/* 0x80044C08
 * Poll the DCS status once per frame (negative: board not ready; -2 sets error bit 1). */
void AudioStatusPoll(void)
{
    int32_t r = (int32_t)gdl_call_i4(FN_DCS_STATUS, 0, 0, 0, 0);

    I32(G_GS_DCS_STATUS) = r;
    if (r == -2)
        I32(G_GS_ERRORS) = I32(G_GS_ERRORS) | 1;
}
