/* Module game_sound, part 2: the per-event cue functions that play through AudioPlayAt / AudioPlayVol /
 * AudioPlayNoPos / AudioPlayFixed and the delayed queues: the cue tables of the realms (indexed by the level mode,
 * G_GS_LEVEL_MODE), the characters (the player's character word, GS_PL_CHAR) and the monster types, with the
 * volume and priority each event plays at.  The tables themselves are game data (0x80129xxx / 0x8012Axxx, filled in
 * at start-up for the 0x8019xxxx ones by the sound-name lookup of AudioInit). */
#include "audio/game_sound.h"
#include "audio/game_sound_cues.h"
#include "engine/gdl_engine.h"
#include "game/item_effects.h"
#include "math/gdl_math.h"

#define I32(a) GVAR(int32_t, (a))
#define U32(a) GVAR(uint32_t, (a))
#define F32(a) GVAR(float, (a))
#define S16(a) GVAR(int16_t, (a))

#define PLR(p) GS_PLAYER(p)
#define TAB(base, i) I32((base) + (uint32_t)(i) * 4u)

/* the per-player volume of the player cues (the pan slot of AudioPlayVol): the player's setting, 0x7F in mono */
static int32_t player_vol(int32_t p)
{
    if (I32(G_GS_MONO) == 0)
        return I32(G_GS_PLAYER_VOL + (uint32_t)p * 4u);
    return 0x7F;
}

/* ---- loops started with a pan fix-up ---- */

/* the looped cues of the modes: start the sound when it is not playing, then always set the pan of the voices
 * that hold its use word */
static void loop_mode0(int32_t sound, gaddr pos, int32_t vol, int32_t prio)
{
    uint32_t mask;

    if (AudioVoicesPlaying(sound) == 0)
        AudioPlayFixed(sound, pos, vol, prio);
    mask = AudioVoicesByUse(prio);
    if (mask != 0)
        AudioVoicePan(mask, (uint32_t)AudioPan(pos));
}

/* 0x80047B1C */
void GameSound80047B1C(gaddr pos)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    loop_mode0(0xA0001, pos, 0x7F, 0x6F);
}

/* 0x80047B94 */
void GameSound80047B94(void) { AudioVoiceStopActive(0xA0001); }

/* 0x80047BB4 */
void GameSound80047BB4(gaddr pos) { AudioPlayAt(0xA0002, pos, 0xE0, 0xD); }
/* 0x80047BE0 */
void GameSound80047BE0(gaddr pos) { AudioPlayAt(0xA0003, pos, 0xE0, 0xC); }
/* 0x80047C0C */
void GameSound80047C0C(gaddr pos) { AudioPlayAt(0xA0000, pos, 0x7F, 0x16); }

/* 0x80047C34 */
void GameSound80047C34(gaddr pos)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    if (AudioVoicesPlaying(0xA0000) == 0)
        AudioPlayAt(0xA0000, pos, 0x7F, 0x16);
}

/* 0x80047A5C
 * Duck the ambience: the multiplier (clamped to 0.2 .. 1.0) and the end time (now + `delay`). */
void GameSoundDuck(float delay, float scale)
{
    if (!(0.2f <= scale))
        scale = 0.2f;
    if (!(scale <= 1.0f))
        scale = 1.0f;
    F32(G_GS_DUCK_SCALE) = scale;
    F32(G_GS_DUCK_END) = F32(G_GS_GAME_TIME) + delay;
}

/* 0x80047C74
 * Keep an emitter's sound going at `gain` (x224, doubled in game state 0x4013): stopped in the game over / title
 * states, while the emitter class is off (0x8021CEA4) or the volume is zero; else started once (mode bit 1: at
 * priority 3), its voices set to the volume and pan, and with mode bit 0 the ambience is ducked by 1 - gain.
 * Returns 0 stopped / no sound, 1 playing, 2 just started. */
int32_t GameSoundEmitter(int32_t sound, gaddr pos, uint32_t gain_bits, uint32_t mode)
{
    GDL_SAVED_OWN(0x003F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 (saved_width_own.py) */
    float gain = gdl_bits_float(gain_bits);
    int32_t vol, ret, prio;
    uint32_t mask;

    if (sound < 0)
        return 0;
    if (I32(G_GS_GAME_STATE) == 0x4013)
        gain = gain + gain;
    vol = (int32_t)(gain * 224.0f);
    prio = 0x70;
    if (I32(G_GS_GAME_STATE) == 0x4014 || I32(G_GS_GAME_STATE) == 0x400B || I32(G_GS_EMITTERS_OFF) != 0 || vol <= 0) {
        AudioVoiceStopActive(sound);
        return 0;
    }
    if (sound == 0x3A000C)
        vol = 0xFF;
    if (mode & 2)
        prio = 3;
    ret = 1;
    if (AudioVoicesPlaying(sound) == 0) {
        AudioPlayFixed(sound, pos, vol, prio);
        ret = 2;
    }
    mask = AudioVoicesByUse(prio);
    if (mask != 0) {
        int32_t pan = AudioPan(pos);

        AudioVoiceVolume(mask, (uint32_t)vol);
        AudioVoicePan(mask, (uint32_t)pan);
    }
    if (mode & 1)
        GameSoundDuck(0.5f, 1.0f - gain);
    return ret;
}

/* 0x80047DE0
 * Stop `sound` if it is playing. */
void GameSound80047DE0(int32_t sound)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    if (AudioVoicesPlaying(sound) != 0)
        AudioVoiceStopActive(sound);
}

/* 0x8004800C
 * The timer tick: 0x15 at zero, else 0x13 (even) / 0x14 (odd), at the fixed position 0x8022C388. */
void GameSound8004800C(uint32_t seconds)
{
    int32_t id = 0x15;

    if (seconds != 0) {
        id = 0x13;
        if (seconds & 1)
            id = 0x14;
    }
    AudioPlayAt(id, G_GS_CENTRE_POS, 0x7F, 4);
}

/* 0x80048050
 * Non-zero when player p's voice is muted (player word +0xFC bit 0x400). */
uint32_t GameSoundPlayerMuted(int32_t p) { return U32(PLR(p) + GS_PL_FLAGS_FC) & 0x400u; }

/* ---- the queued announcer cues (module players, pickups, level end) ---- */

/* 0x800481CC
 * Queue up to five announcer cues on queue 1, each at volume 0xE0, pan = the player's volume, priority 2: `c0`,
 * then the player's two character cues (or the two "muted" cues 0x1010E / 0x1010F when the player's voice is
 * muted), then `c3` and `c4`; negative ones are skipped.  The first queued cue is held back at most `limit`
 * seconds, the others not at all; the chain stops at the first cue the queue refuses. */
void GameSoundChain(float limit, int32_t c0, int32_t player, int32_t c3, int32_t c4)
{
    GDL_SAVED_OWN(0x00FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 (saved_width_own.py) */
    int32_t vol = player_vol(player);
    int32_t mode = I32(PLR(player) + 8u);
    int32_t c1 = -1, c2;
    int32_t cues[5];
    int32_t i;

    if (GameSoundPlayerMuted(player) != 0) {
        c2 = c0 != -1 ? 0x1010E : 0x1010F;
    } else {
        c1 = TAB(c0 == -1 ? GS_TAB_CHAIN_B : GS_TAB_CHAIN_A, player);
        c2 = TAB((c0 == -1 ? GS_TAB_CHAIN_D : GS_TAB_CHAIN_C) + (uint32_t)player * 0x40u, mode);
    }
    cues[0] = c0; cues[1] = c1; cues[2] = c2; cues[3] = c3; cues[4] = c4;
    for (i = 0; i < 5; i++) {
        if (cues[i] >= 0) {
            float r = AudioQueue1(cues[i], 0xE0, vol, 2, -1.0f, limit);

            limit = -1.0f;
            if (r == 0.0f)
                return;
        }
    }
}

/* 0x80048424 */
void GameSound80048424(int32_t player, int32_t id)
{
    float limit = 4.0f;

    if (id == 0x1012D)
        limit = 1.0f;
    GameSoundChain(limit, -1, player, 0x100B7, id);
}
/* 0x8004846C */
void GameSound8004846C(int32_t player) { GameSoundChain(10.0f, 0x10000, player, -1, -1); }
/* 0x800484A0 */
void GameSound800484A0(int32_t player) { GameSoundChain(10.0f, 0x10001, player, -1, -1); }
/* 0x800484D8 */
void GameSound800484D8(int32_t player) { GameSoundChain(4.0f, -1, player, 0x100A5, -1); }
/* 0x80048510 */
void GameSound80048510(int32_t which, int32_t player)
{
    float limit;
    int32_t c3;

    if (which == 1) { limit = 1.0f; c3 = 0x100A3; }
    else if (which == 2) { limit = 1.0f; c3 = 0x1009F; }
    else if (which == 3) { limit = 0.5f; c3 = 0x100A4; }
    else { limit = 2.0f; c3 = 0x100A2; }
    GameSoundChain(limit, -1, player, c3, -1);
}
/* 0x800485B0 */
void GameSound800485B0(int32_t player) { GameSoundChain(10.0f, -1, player, 0x100B6, -1); }
/* 0x800487C4 */
void GameSound800487C4(int32_t player) { GameSoundChain(10.0f, -1, player, 0x10110, -1); }
/* 0x800487FC */
void GameSound800487FC(int32_t player) { GameSoundChain(5.0f, -1, player, 0x100B2, -1); }
/* 0x8004B8F4 */
void GameSound8004B8F4(int32_t player, int32_t c3, int32_t c4) { GameSoundChain(5.0f, -1, player, c3, c4); }
/* 0x8004BAE8 */
void GameSound8004BAE8(int32_t player, int32_t level)
{
    if (level > 0)
        GameSoundChain(3.0f, -1, player, 0x100B7, 0x1012D);
    else if (level < 0)
        GameSoundChain(3.0f, -1, player, 0x1012E, -1);
}

/* 0x8004B924
 * The level-end cue `id` for player p, queued on queue 1 (volume 0xE0, pan = the player's volume, 0.5 s limit)
 * except for the ids that have a chained announcement: 0x100B6 and 0x10110 chain (5 s limit, `c4` last), and
 * 0x1012D and (single player) 0x100D3 or (two players or more) 0x100B8..0x100CF, 0x100D2..0x100D8 and
 * 0x100DB..0x100E3 go to GameSound80048424. */
void GameSound8004B924(int32_t player, int32_t id, int32_t c4)
{
    int32_t vol = player_vol(player);
    int32_t how = 0; /* 0 queue alone, 1 GameSound80048424, 2 chain 0x100B6, 3 chain 0x10110 */

    if (I32(G_GS_PLAYERS_N) < 2) {
        if (id == 0x100D3 || id == 0x1012D) how = 1;
        else if (id == 0x100B6) how = 2;
        else if (id == 0x10110) how = 3;
    } else {
        if (id == 0x100B6) how = 2;
        else if (id == 0x10110) how = 3;
        else if (id == 0x1012D || (id >= 0x100B8 && id <= 0x100CF) || (id >= 0x100D2 && id <= 0x100D8) ||
                 (id >= 0x100DB && id <= 0x100E3))
            how = 1;
    }
    if (how == 1)
        GameSound80048424(player, id);
    else if (how == 2)
        GameSoundChain(5.0f, -1, player, 0x100B6, c4);
    else if (how == 3)
        GameSoundChain(5.0f, -1, player, 0x10110, c4);
    else
        AudioQueue1(id, 0xE0, vol, 2, -1.0f, 0.5f);
}

/* ---- queue 1 announcements ---- */

/* the announcements with a player-dependent pan: sound, limit */
static void announce_player(int32_t sound, int32_t p, float limit)
{
    AudioQueue1(sound, 0xE0, player_vol(p), 2, -1.0f, limit);
}
/* 0x80048680 */
void GameSound80048680(int32_t p) { announce_player(0x10003, p, 3.0f); }
/* 0x800486EC */
void GameSound800486EC(int32_t p) { announce_player(0x10004, p, 3.0f); }
/* 0x80048758 */
void GameSound80048758(int32_t p) { announce_player(0x10104, p, 4.0f); }
/* 0x80048B3C */
void GameSound80048B3C(int32_t p) { announce_player(0xB0001, p, 1.0f); }
/* 0x80048BA8 */
void GameSound80048BA8(int32_t p) { announce_player(0xB0002, p, 1.0f); }
/* 0x80048C14 */
void GameSound80048C14(int32_t p) { announce_player(0xB0003, p, 1.0f); }
/* 0x80048C80 */
void GameSound80048C80(int32_t p) { announce_player(0xB0004, p, 1.0f); }

/* the fixed announcements */
static void announce(int32_t sound, float limit) { AudioQueue1(sound, 0xE0, 0x7F, 2, -1.0f, limit); }
/* 0x80048CEC */
void GameSound80048CEC(void) { announce(0x10002, 1.0f); }
/* 0x80048D30 */
void GameSound80048D30(void) { announce(0x1010B, 1.0f); }
/* 0x8004B338 */
void GameSound8004B338(void) { announce(0xB0005, 10.0f); }
/* 0x8004B37C */
void GameSound8004B37C(void) { announce(0xB0007, 10.0f); }
/* 0x8004B3C0 */
void GameSound8004B3C0(void) { announce(0x1010C, 10.0f); }
/* 0x8004B404 */
void GameSound8004B404(void) { announce(0x100E4, 10.0f); }
/* 0x8004B448 */
void GameSound8004B448(void) { announce(0x100B3, 10.0f); }

/* 0x800485E8
 * The thermometer is hot: announced with the pan of the position. */
void GameSound800485E8(gaddr pos) { AudioQueue1(0x1012C, 0xE0, AudioPan(pos), 2, -1.0f, 3.0f); }
/* 0x80048634 */
void GameSound80048634(gaddr pos) { AudioQueue1(0x1012B, 0xE0, AudioPan(pos), 2, -1.0f, 3.0f); }

/* 0x80048834 */
void GameSound80048834(int32_t level)
{
    int32_t id = TAB(0x80129B20u, level);

    if (id >= 0)
        AudioQueue1(id, 0xE0, 0x7F, 2, -1.0f, -1.0f);
}

/* 0x80048880
 * The level script's two announcements: the level cue entry named by +0x10 of the script record and its +0x14 sound. */
void GameSound80048880(void)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    gaddr script = (gaddr)I32((gaddr)I32(G_GS_LEVEL_SCRIPT) + 0x54u);
    gaddr e = LevelCueEntry((int32_t)S16(script + 0x10u));

    if (e != 0 && I32((gaddr)I32((gaddr)I32(G_GS_LEVEL_SCRIPT) + 0x54u) + 0x14u) >= 0) {
        AudioQueue1(I32(e + 0x10u), 0xE0, 0x7F, 2, -1.0f, -1.0f);
        AudioQueue1(I32((gaddr)I32((gaddr)I32(G_GS_LEVEL_SCRIPT) + 0x54u) + 0x14u), 0xE0, 0x7F, 2, -1.0f, -1.0f);
    }
}

/* 0x800489E0 */
void GameSound800489E0(int32_t n)
{
    int32_t id;

    if (n < 1) {
        id = 0x1012A;
    } else if (n == 1) {
        id = 0x10119;
    } else if (n < 0xD) {
        AudioQueue1(TAB(0x80129BBCu, n - 2), 0xE0, 0x7F, 2, -1.0f, -1.0f);
        id = 0x1011A;
    } else {
        id = 0x10128;
    }
    AudioQueue1(id, 0xE0, 0x7F, 2, -1.0f, -1.0f);
}

/* 0x800498... the level-start tables: reset every entry (the sound names are looked up again by AudioInit) */
/* 0x80049D8C */
void GameSoundTablesReset(void)
{
    int32_t i;

    for (i = 0x28; i >= 0; i--)
        I32(G_GS_MONSTER_TAB + (uint32_t)i * 4u) = -1;
    I32(G_GS_MONSTER_SND_A) = -1;
    I32(G_GS_MONSTER_SND_B) = -1;
    I32(G_GS_MONSTER_SND_C) = -1;
}

/* ---- plain cues by realm, character and position ---- */
/* 0x8004891C */
void GameSound8004891C(void)
{
    int32_t id = TAB(0x80129B54u, I32(G_GS_LEVEL_MODE));

    if (id >= 0)
        AudioPlayNoPos(id, 0xE0, 0x1E);
}

/* 0x8004895C
 * Start (mode 1) or stop (mode 0) the level's music-box loop (the table is indexed by the level mode copied at
 * the level start). */
void GameSound8004895C(int32_t mode)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    int32_t id = TAB(0x80129B88u, I32(G_GS_LEVEL_MODE2));

    if (id >= 0) {
        if (mode == 0) {
            if (AudioVoicesPlaying(id) != 0)
                AudioVoiceStopActive(id);
        } else if (AudioVoicesPlaying(id) == 0) {
            AudioPlayFixed(id, 0, 0xE0, 0x7B);
        }
    }
}

/* 0x80048AAC */
void GameSound80048AAC(uint32_t n)
{
    if (n < 0xB)
        AudioPlayNoPos(TAB(0x80129BE8u, n), 0xE0, (int32_t)n + 0x15);
}
/* 0x80048AEC */
void GameSound80048AEC(void) { AudioPlayNoPos(0x3A001B, 0xE0, 0x14); }
/* 0x80048B14 */
void GameSound80048B14(void) { AudioPlayNoPos(0x100B1, 0xE0, 0x14); }
/* 0x80048D74 */
void GameSound80048D74(void) { AudioPlayNoPos(0x100A1, 0xE0, 0x14); }
/* 0x8004B270 */
void GameSound8004B270(void) { AudioPlayNoPos(0x12, 0x7F, 0x30); }
/* 0x8004B234 */
void GameSound8004B234(int32_t credit)
{
    int32_t prio = credit == 0 ? 3 : 2;

    AudioPlayNoPos(credit != 0, 0xE0, prio);
}

/* player hurt / voice cues: the sound comes from a table indexed by the player's character */
static gaddr player_pos(int32_t p) { return PLR(p) + GS_PL_POS; }
static gaddr player_pos_b(int32_t p) { return PLR(p) + GS_PL_POS_B; }
static int32_t player_char(int32_t p) { return I32(PLR(p) + GS_PL_CHAR); }

/* 0x80048D9C */
void GameSound80048D9C(int32_t p)
{
    GDL_SAVED_OWN(0x000F0000u); /* raw SW/LW: s0 s1 s2 s3 (saved_width_own.py) */
    if (I32(PLR(p) + GS_PL_STATE) == 1) {
        int32_t pan = AudioPan(player_pos(p));
        int32_t r = RandInt(4);
        int32_t id = TAB(0x80129C14u + (uint32_t)player_char(p) * 0x10u, r);
        uint32_t muted = GameSoundPlayerMuted(p);

        AudioQueue0(muted == 0 ? id : 0x59, 0xE0, pan, 100, -1.0f, 1.0f);
    }
}

/* 0x80048E78 */
void GameSound80048E78(int32_t p)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    if (I32(PLR(p) + GS_PL_STATE) == 1 && (U32(PLR(p) + GS_PL_FLAGS_F8) & 0x10000u) == 0) {
        int32_t id = TAB(0x80129C94u, player_char(p));

        if (id >= 0) {
            uint32_t muted = GameSoundPlayerMuted(p);

            AudioPlayAt(muted == 0 ? id : 0x59, player_pos(p), 0xE0, 0x3E);
        }
    }
}

/* 0x80048F20 */
void GameSound80048F20(int32_t p, int32_t k)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    if (GameSoundPlayerMuted(p) == 0) {
        int32_t id = TAB(0x80129CB4u + (uint32_t)player_char(p) * 0x10u, k);

        if (id >= 0) {
            int32_t pan = AudioPan(player_pos(p));

            AudioQueue0(TAB(0x80129CB4u + (uint32_t)player_char(p) * 0x10u, k), 0xC0, pan, 0x42, -1.0f, 1.0f);
        }
    }
}

/* 0x80048FEC */
void GameSound80048FEC(int32_t p, int32_t k)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    if (RandInt(4) == 0) {
        GameSound80048F20(p, k);
    } else {
        int32_t id = TAB(0x80129D34u, player_char(p));

        if (id >= 0) {
            int32_t pan = AudioPan(player_pos(p));
            uint32_t muted = GameSoundPlayerMuted(p);

            AudioQueue0(muted == 0 ? id : 0x5A, 0xC0, pan, 0x42, -1.0f, 1.0f);
        }
    }
}

/* 0x800490CC */
void GameSound800490CC(int32_t p)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    int32_t id = TAB(0x80129D54u, player_char(p));

    if (id >= 0) {
        int32_t pan = AudioPan(player_pos(p));
        uint32_t muted = GameSoundPlayerMuted(p);

        AudioQueue0(muted == 0 ? id : 0x5B, 0xC0, pan, 0x42, -1.0f, 1.0f);
    }
}

/* the two "taunt" cues: character table, queue 0, priority 0x6E */
static void taunt(int32_t p, gaddr table)
{
    if (GameSoundPlayerMuted(p) == 0) {
        int32_t id = TAB(table, player_char(p));

        if (id >= 0) {
            int32_t pan = AudioPan(player_pos(p));

            AudioQueue0(TAB(table, player_char(p)), 0xC0, pan, 0x6E, -1.0f, 1.0f);
        }
    }
}
/* 0x80049180 */
void GameSound80049180(int32_t p) { GDL_SAVED_OWN(0x00030000u); taunt(p, 0x80129D74u); }
/* 0x80049234 */
void GameSound80049234(int32_t p) { GDL_SAVED_OWN(0x00030000u); taunt(p, 0x80129D94u); }

/* 0x800492E8 */
void GameSound800492E8(int32_t p)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    int32_t id = TAB(0x80129DB4u, player_char(p));

    if (GameSoundPlayerMuted(p) == 0 && id >= 0)
        AudioPlayAt(id, player_pos(p), 0xFF, 6);
}

/* 0x80049374
 * The player's hit voice: a fixed sound by the kind of the last hit (flags +0xF4 bits 0xF), the character's own
 * when the kind is none of 1..4, and 0x3B when the hit was one of the special ones (0x580000). */
void GameSound80049374(int32_t p)
{
    uint32_t f = U32(PLR(p) + GS_PL_FLAGS_F4);
    int32_t id = 0x3B, prio = 0x28;

    if ((f & 0x580000u) == 0) {
        uint32_t kind = f & 0xF;

        if (kind == 2) id = 0x3F;
        else if (kind == 1) id = 0x3D;
        else if (kind == 3) id = 0x3E;
        else if (kind == 4) id = 0x3C;
        else {
            id = TAB(0x80129DD4u, player_char(p));
            prio = 0x2A;
        }
    }
    AudioPlayAt(id, player_pos(p), 0x7F, prio);
}

/* 0x800494D0
 * A voice of the player by kind: 0 (character table, k-th variant), 1, 2 (character tables); a muted player plays
 * the fixed sound 0x58 at priority 0x10 whatever the kind. */
void GameSound800494D0(int32_t p, int32_t kind, int32_t k)
{
    GDL_SAVED_OWN(0x000F0000u); /* raw SW/LW: s0 s1 s2 s3 (saved_width_own.py) */
    int32_t chr = player_char(p);
    int32_t id = 0x58, prio = 0x10;

    if (GameSoundPlayerMuted(p) == 0) {
        if (kind == 1) { id = TAB(0x80129E74u, chr); prio = 0x11; }
        else if (kind < 2) {
            if (kind != 0)
                return;
            id = TAB(0x80129DF4u + (uint32_t)chr * 0x10u, k);
            prio = 0x13;
        } else {
            if (kind != 2)
                return;
            id = TAB(0x80129E94u, chr);
            prio = 0x10;
        }
    }
    AudioPlayAt(id, player_pos(p), 0xE0, prio);
}

/* 0x800495F0 */
void GameSound800495F0(int32_t p)
{
    uint32_t f = U32(PLR(p) + GS_PL_FLAGS_FC);
    int32_t id = 0x40;

    if ((f & 0x10) != 0 || (id = 0x41, (f & 0x20) != 0) || (id = 0x42, (f & 0x40) != 0))
        AudioPlayAt(id, player_pos_b(p), 0xE0, 0x28);
}

/* the player's own effect cues at the body position: sound, priority */
static void player_body(int32_t p, int32_t sound, int32_t vol, int32_t prio)
{
    AudioPlayAt(sound, player_pos_b(p), vol, prio);
}
/* 0x80049690 */
void GameSound80049690(int32_t p) { player_body(p, 0x53, 0xE0, 0x28); }
/* 0x800496E0 */
void GameSound800496E0(int32_t p) { player_body(p, 0x54, 0xE0, 0x28); }
/* 0x80049730 */
void GameSound80049730(int32_t p) { player_body(p, 0x55, 0xE0, 0x28); }
/* 0x80049780 */
void GameSound80049780(int32_t p) { player_body(p, 0x56, 0xE0, 0x28); }
/* 0x800497D0 */
void GameSound800497D0(int32_t p) { AudioPlayAt(0xD, PLR(p) + GS_PL_POS_C, 0x7F, 0x13); }
/* 0x80049A48 */
void GameSound80049A48(int32_t p) { player_body(p, 0x4B, 0xE0, 0x3C); }
/* 0x80049A98 */
void GameSound80049A98(int32_t p) { player_body(p, 0x4A, 0x7F, 0x3C); }
/* 0x8004B02C */
void GameSound8004B02C(int32_t p) { player_body(p, 0x5C, 0xE0, 0x28); }
/* 0x8004B07C */
void GameSound8004B07C(int32_t p) { player_body(p, 0x50, 0xE0, 0x28); }
/* 0x8004B0F4 */
void GameSound8004B0F4(int32_t p) { player_body(p, 0x52, 0xE0, 0x28); }
/* 0x8004B144 */
void GameSound8004B144(int32_t p) { player_body(p, 0x43, 0xE0, 0x28); }
/* 0x8004B194 */
void GameSound8004B194(int32_t p) { player_body(p, 0x44, 0xE0, 0x28); }
/* 0x8004B1E4 */
void GameSound8004B1E4(int32_t p) { player_body(p, 0x49, 0xE0, 0x28); }
/* 0x8004B0CC */
void GameSound8004B0CC(void) { AudioPlayVol(0x4E, 0x7F, 0xE0, 0x28); }

/* 0x80049820
 * The boss key sound of the level mode. */
void GameSound80049820(gaddr pos)
{
    int32_t id = TAB(0x80129EB4u, I32(G_GS_LEVEL_MODE));

    if (id >= 0)
        AudioPlayAt(id, pos, 0xE0, 6);
}

/* 0x80049864 */
void GameSound80049864(int32_t p, int32_t k)
{
    if (I32(PLR(p) + GS_PL_STATE) == 1)
        AudioPlayAt(TAB(0x80129EE8u + (uint32_t)p * 4u, k * 4), player_pos(p), 0x7F, 0x4A);
}

/* 0x800498DC */
void GameSound800498DC(int32_t p)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    if (I32(PLR(p) + GS_PL_STATE) == 1) {
        int32_t id;
        uint32_t muted;

        AudioPlayAt(9, player_pos(p), 0x7F, 8);
        id = TAB(0x80129F38u, player_char(p));
        muted = GameSoundPlayerMuted(p);
        AudioPlayAt(muted == 0 ? id : 0x5B, player_pos(p), 0xE0, 7);
    }
}

/* 0x80049990
 * The low-health heartbeat: the volume steps up as the health (float +0x758) falls: <= 10, < 25, < 100, else. */
void GameSound80049990(int32_t p)
{
    float health = F32(PLR(p) + GS_PL_HEALTH);
    int32_t pan = player_vol(p);
    int32_t vol;

    if (health <= 10.0f) vol = 0xCA;
    else if (health < 25.0f) vol = 0xB1;
    else if (health < 100.0f) vol = 0x98;
    else vol = 0x7F;
    AudioPlayVol(8, pan, vol, 9);
}

/* 0x80049AE8 */
void GameSound80049AE8(gaddr pos, int32_t k)
{
    int32_t id;

    if (k < 7) {
        id = TAB(0x80129F58u, I32(G_GS_LEVEL_MODE) * 7 + k);
        if (id == 0x250027 && I32(G_GS_LEVEL_STATE) == 0x1E)
            id = 0x2D0009;
        if (id >= 0)
            AudioPlayAt(id, pos, (id == 0x240002 || id == 0x27002E) ? 0xB4 : 0x7F, 0x32);
    }
}

/* 0x80049B90 */
void GameSound80049B90(int32_t a, gaddr pos, int32_t k) { AudioPlayAt(TAB(0x8012A0C4u, k * 5 + a), pos, 0x7F, 0xF); }
/* 0x80049BD0 */
void GameSound80049BD0(int32_t p, int32_t k, int32_t m)
{
    AudioPlayAt(TAB(0x8012A0ECu, k * 5 + m), player_pos(p), 0x7F, 0x7B);
}

/* 0x80049C3C
 * A once-a-second throttled cue (the previous time is kept in 0x8018E504). */
void GameSound80049C3C(int32_t unused, gaddr pos)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    (void)unused;
    if (F32(G_GS_THROTTLE) + 1.0f <= F32(G_GS_GAME_TIME)) {
        AudioPlayAt(0x3A, pos, 0x7F, 0x28);
        F32(G_GS_THROTTLE) = F32(G_GS_GAME_TIME);
    }
}

/* 0x80049C9C */
void GameSound80049C9C(gaddr pos) { AudioPlayAt(0x35, pos, 0x7F, 0x78); }

/* 0x80049CC4 / 0x80049D28
 * The two-table name cues of the passport screens. */
void GameSound80049CC4(int32_t p, int32_t k) { AudioPlayVol(TAB(0x80154234u, k), player_vol(p), 0x7F, 0x7D); }
void GameSound80049D28(int32_t p, int32_t k) { AudioPlayVol(TAB(0x8015423Cu, k), player_vol(p), 0x7F, 0x7D); }

/* ---- monster cues: the creature record (+0x00 type, +0x2C position, +0x1E8 / +0x1EA size classes) ---- */
/* 0x8004A458 */
void GameSound8004A458(gaddr cr)
{
    int32_t id = TAB(G_GS_MONSTER_TAB, I32(cr));

    if (id >= 0) {
        gaddr t = S16(cr + 0x1EAu) < 2 ? 0x80191D40u : 0x80191D58u;

        AudioPlayAt(TAB(t, id), cr + 0x2Cu, 0xB4, 0x4B);
    }
}

/* 0x8004A4CC */
void GameSound8004A4CC(gaddr cr)
{
    if (I32(cr) == 0x1A || I32(cr) == 0x1D)
        AudioPlayAt(I32(G_GS_MONSTER_SND_A), cr + 0x2Cu, 0x7F, 0x1C);
}

/* 0x8004A514 */
void GameSound8004A514(gaddr cr, int32_t k)
{
    int32_t id = TAB(G_GS_MONSTER_TAB, I32(cr));

    if (id >= 0) {
        gaddr t;
        int32_t prio;

        if (k == 1) {
            t = S16(cr + 0x1EAu) < 2 ? 0x80191C50u : 0x80191C68u;
            prio = 0x19;
        } else {
            t = S16(cr + 0x1EAu) < 2 ? 0x80191C80u : 0x80191C98u;
            prio = 0x55;
        }
        AudioPlayAt(TAB(t, id), cr + 0x2Cu, 0xE0, prio);
    }
}

/* 0x8004A5D0 */
void GameSound8004A5D0(gaddr cr, int32_t k)
{
    int32_t id = TAB(G_GS_MONSTER_TAB, I32(cr));

    if (id >= 0) {
        gaddr t;
        int32_t prio;

        if (k == 1) {
            if (S16(cr + 0x1EAu) < 2) t = 0x80191CB0u;
            else if (S16(cr + 0x1E8u) < 2) t = 0x80191CE0u;
            else t = 0x80191CF8u;
            prio = 0x23;
        } else {
            if (S16(cr + 0x1EAu) < 2) t = 0x80191CC8u;
            else if (S16(cr + 0x1E8u) < 2) t = 0x80191D10u;
            else t = 0x80191D28u;
            prio = 0x5F;
        }
        AudioPlayAt(TAB(t, id), cr + 0x2Cu, 0xE0, prio);
    }
}

/* ---- plain position cues ---- */
/* 0x8004A6BC */
void GameSound8004A6BC(int32_t unused, gaddr pos) { (void)unused; AudioPlayAt(0x35, pos, 0x7F, 0x78); }
/* 0x8004A6E0 */
void GameSound8004A6E0(gaddr pos) { AudioPlayAt(0x29, pos, 0x7F, 0x7E); }
/* 0x8004A708 */
void GameSound8004A708(gaddr pos) { AudioPlayAt(0x2B, pos, 0x7F, 0x7E); }
/* 0x8004A730 */
void GameSound8004A730(gaddr pos) { AudioPlayAt(I32(G_GS_MONSTER_SND_B), pos, 0xE0, 0xD); }
/* 0x8004A75C */
void GameSound8004A75C(gaddr pos) { AudioPlayAt(I32(G_GS_MONSTER_SND_C), pos, 0xE0, 0xC); }
/* 0x8004A788 */
void GameSound8004A788(gaddr pos) { AudioPlayAt(0x30, pos, 0xE0, 0x34); }
/* 0x8004A7B0 */
void GameSound8004A7B0(void) { AudioVoiceStopActive(0x30); }
/* 0x8004A82C */
void GameSound8004A82C(gaddr pos) { AudioPlayAt(0x33, pos, 0xB4, 0x14); }
/* 0x8004A9A4 */
void GameSound8004A9A4(gaddr pos) { AudioPlayAt(0x31, pos, 0xE0, 0x32); }
/* 0x8004AA98 */
void GameSound8004AA98(gaddr pos) { AudioPlayAt(0x240001, pos, 0xE0, 0x32); }
/* 0x8004B004 */
void GameSound8004B004(gaddr pos) { AudioPlayAt(0x20, pos, 0xB4, 0x78); }
/* 0x8004B48C */
void GameSound8004B48C(gaddr pos) { AudioPlayAt(0xB, pos, 0x7F, 9); }
/* 0x8004B4B4 */
void GameSound8004B4B4(gaddr pos) { AudioPlayAt(0x250004, pos, 0xE0, 0x12); }
/* 0x8004B624 */
void GameSound8004B624(gaddr pos) { AudioPlayAt(0x26, pos, 0x7F, 0x40); }
/* 0x8004BE34 */
void GameSound8004BE34(int32_t sound, int32_t vol, gaddr pos) { AudioPlayAt(sound, pos, vol, 0xF); }

/* 0x8004A7CC */
void GameSound8004A7CC(gaddr pos)
{
    int32_t id = 0x250027;

    if (I32(G_GS_LEVEL_MODE) == 3) id = 0x260034;
    if (I32(G_GS_LEVEL_MODE) == 4) id = 0x270000;
    if (I32(G_GS_LEVEL_MODE) == 6) id = 0x37001F;
    AudioPlayAt(id, pos, 0x7F, 0x32);
}

/* a cue from a realm table: table, volume, priority */
static void realm_cue(gaddr tab, gaddr pos, int32_t vol, int32_t prio)
{
    int32_t id = TAB(tab, I32(G_GS_LEVEL_MODE));

    if (id >= 0)
        AudioPlayAt(id, pos, vol, prio);
}
/* 0x8004A9CC */
void GameSound8004A9CC(gaddr pos) { realm_cue(0x8012A288u, pos, 0xE0, 0x55); }
/* 0x8004AA10 */
void GameSound8004AA10(gaddr pos) { realm_cue(0x8012A2BCu, pos, 0xE0, 0x55); }
/* 0x8004AA54 */
void GameSound8004AA54(gaddr pos) { realm_cue(0x8012A2F0u, pos, 0xE0, 0x55); }
/* 0x8004AB58 */
void GameSound8004AB58(gaddr pos) { realm_cue(0x8012A358u, pos, 0xE0, 0x12); }
/* 0x8004B54C */
void GameSound8004B54C(gaddr pos) { realm_cue(0x8012A4A4u, pos, 0xE0, 0x1E); }
/* 0x8004B590 */
void GameSound8004B590(gaddr pos) { realm_cue(0x8012A4D8u, pos, 0xE0, 0x44); }
/* 0x8004BC1C */
void GameSound8004BC1C(gaddr pos) { realm_cue(0x8012A6D4u, pos, 0x7F, 0x44); }
/* 0x8004BCB0 */
void GameSound8004BCB0(gaddr pos) { realm_cue(0x8012A708u, pos, 0x7F, 0x65); }
/* 0x8004BCF4 */
void GameSound8004BCF4(gaddr pos) { realm_cue(0x8012A73Cu, pos, 0x7F, 100); }

/* 0x8004AAC4 */
void GameSound8004AAC4(gaddr pos)
{
    int32_t id = TAB(0x8012A324u, I32(G_GS_LEVEL_MODE));

    if (I32(G_GS_LEVEL_MODE) == 6 && I32(G_GS_LEVEL_IDX) == 1)
        id = 0x380000;
    else if (I32(G_GS_LEVEL_MODE) == 9 && I32(G_GS_LEVEL_IDX) == 4)
        id = 0x31000D;
    if (id >= 0)
        AudioPlayAt(id, pos, 0xE0, 0x12);
}

/* 0x8004B4E0 */
void GameSound8004B4E0(gaddr pos, int32_t k)
{
    int32_t id = TAB(0x8012A43Cu, k * 0xD + I32(G_GS_LEVEL_MODE));

    if (I32(G_GS_LEVEL_STATE) < 0 && id >= 0)
        AudioPlayAt(id, pos, 0xE0, 0x1E);
}

/* 0x8004B5D4 */
void GameSound8004B5D4(gaddr pos, int32_t k)
{
    int32_t id = TAB(0x8012A50Cu + (uint32_t)I32(G_GS_LEVEL_MODE) * 0x10u, k);

    if (id >= 0)
        AudioPlayAt(id, pos, 0x7F, 0x40);
}

/* 0x8004BD38 */
void GameSound8004BD38(gaddr pos)
{
    int32_t id = TAB(0x8012A770u, I32(G_GS_LEVEL_MODE));

    if (I32(G_GS_LEVEL_STATE) < 0 && id >= 0)
        AudioPlayAt(id, pos, 0x7F, 0x51);
}

/* 0x8004BD8C */
void GameSound8004BD8C(gaddr pos) { AudioPlayAt(TAB(0x8012A7A4u, I32(G_GS_LEVEL_MODE)), pos, 0xB4, 0x5B); }

/* 0x8004BC60 */
void GameSound8004BC60(gaddr pos, int32_t k)
{
    if (k < 1)
        AudioPlayAt(0x27, pos, 0x7F, 0x18);
    else
        LevelCuePlay((int32_t)S16((gaddr)I32((gaddr)I32(G_GS_LEVEL_SCRIPT) + 0x54u) + 0x12u), pos);
}

/* 0x8004A854 */
void GameSound8004A854(int32_t which, gaddr pos)
{
    GDL_SAVED_OWN(0x000F0000u); /* raw SW/LW: s0 s1 s2 s3 (saved_width_own.py) */
    int32_t vol = 0xE0, prio = 0x7E;

    switch (which) {
    case 1: which = 0x2F000B; prio = 0xE; break;
    case 2: which = 0x32; prio = 0x36; break;
    case 3: which = 0x2F000D; prio = 0xE; break;
    case 4: which = 0x31; prio = 0x32; break;
    case 5:
        LevelCuePlay((int32_t)S16((gaddr)I32((gaddr)I32(G_GS_LEVEL_SCRIPT) + 0x54u) + 0x12u), pos);
        which = -1;
        break;
    case 6: which = 0x38; vol = 0x7F; prio = 0x28; break;
    case 7: which = 0x39; vol = 0x7F; prio = 0x28; break;
    case 8: which = I32(0x8012A0C8u); vol = 0x7F; prio = 0xF; break;
    case 9: which = I32(0x8012A0CCu); vol = 0x7F; prio = 0xF; break;
    case 10: which = I32(0x8012A0D0u); vol = 0x7F; prio = 0xF; break;
    case 11: which = I32(0x8012A0D4u); vol = 0x7F; prio = 0xF; break;
    case 12: which = 0x300011; vol = 0x7F; prio = 0xE; break;
    default: break;
    }
    if (which >= 0)
        AudioPlayAt(which, pos, vol, prio);
}

/* ---- looped cues with start / stop modes ---- */

/* a looped sound that `mode` 0 starts (with a pan fix-up), other modes stop; mode > 1 then plays `end` */
/* 0x8004AB9C */
void GameSound8004AB9C(int32_t mode, gaddr pos)
{
    GDL_SAVED_OWN(0x000F0000u); /* raw SW/LW: s0 s1 s2 s3 (saved_width_own.py) */
    int32_t loop = TAB(0x8012A38Cu, I32(G_GS_LEVEL_MODE));
    int32_t end = TAB(0x8012A3C0u, I32(G_GS_LEVEL_MODE));

    if (mode == 0) {
        loop_mode0(loop, pos, 0xE0, 0x72);
    } else {
        AudioVoiceStopActive(loop);
    }
    if (mode > 1)
        AudioPlayAt(end, pos, 0xE0, 0);
}

/* 0x8004AC7C
 * The lift sound of elevator `idx`: mode 0 starts the loop (returns 1 when started), other modes stop it and
 * mode > 1 plays the end sound.  Returns 0 when the table has no entry (reported). */
int32_t GameSoundLift(int32_t mode, gaddr pos, int32_t idx)
{
    GDL_SAVED_OWN(0x001F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 (saved_width_own.py) */
    int32_t ret = 0;

    if (idx >= 0) {
        int32_t loop = I32(G_GS_LIFT_TAB + (uint32_t)idx * 8u);
        int32_t end = I32(G_GS_LIFT_TAB + (uint32_t)idx * 8u + 4u);

        if (loop < 0 || end < 0) {
            gdl_call_i4(FN_GS_DEBUG_PRINTF, STR_GS_LIFT_MISSING, (uint32_t)idx, 0, 0);
            return 0;
        }
        if (mode == 0) {
            if (AudioVoicesPlaying(loop) == 0) {
                AudioPlayFixed(loop, pos, 0xE0, 0x73);
                ret = 1;
            }
            {
                uint32_t mask = AudioVoicesByUse(0x73);

                if (mask == 0)
                    return ret;
                AudioVoicePan(mask, (uint32_t)AudioPan(pos));
            }
            return ret;
        }
        if (AudioVoicesPlaying(loop) == 0)
            return ret;
        AudioVoiceStopActive(loop);
        if (mode < 2)
            return ret;
        AudioPlayAt(end, pos, 0xE0, 0x44);
    }
    return ret;
}

/* 0x8004AD9C */
void GameSound8004AD9C(int32_t mode, gaddr pos)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    if (mode == 0) {
        loop_mode0(0x26001C, pos, 0xE0, 0x75);
    } else {
        AudioVoiceStopActive(0x26001C);
    }
    if (mode > 1)
        AudioPlayAt(0x26001D, pos, 0xE0, 0x12);
}

/* 0x8004AE50 */
void GameSound8004AE50(gaddr pos)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    if (AudioVoicesPlaying(0x26001E) == 0)
        AudioPlayAt(0x26001E, pos, 0xE0, 0x13);
}

/* 0x8004AEA0 */
void GameSound8004AEA0(int32_t mode, gaddr pos)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    if (mode == 0) {
        loop_mode0(0x370020, pos, 0xE0, 0x79);
    } else {
        uint32_t playing = AudioVoicesPlaying(0x370020);

        if (playing != 0)
            AudioVoiceStopActive(0x370020);
        if (mode > 1 && playing != 0)
            AudioPlayAt(0x370021, pos, 0xE0, 0x12);
    }
}

/* 0x8004AF80 */
void GameSound8004AF80(int32_t mode, gaddr pos)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    if (mode == 0) {
        loop_mode0(10, pos, 0xE0, 0x76);
    } else {
        AudioVoiceStopActive(10);
    }
}

/* ---- player cues with the player's volume as the pan slot ---- */
/* 0x8004B29C */
void GameSound8004B29C(int32_t p) { AudioPlayVol(TAB(0x8012A40Cu, p), player_vol(p), 0xE0, 4); }
/* 0x8004B64C */
void GameSound8004B64C(int32_t p) { AudioPlayVol(0x22, player_vol(p), 0x7F, 0x42); }
/* 0x8004B8A4 */
void GameSound8004B8A4(int32_t p) { AudioPlayVol(0x21, player_vol(p), 0x7F, 0x42); }

/* 0x8004B69C */
void GameSound8004B69C(int32_t p, int32_t amount)
{
    int32_t pan = player_vol(p);
    int32_t id = 0x22;

    if (I32(G_GS_LEVEL_MODE) == 0xC) {
        gaddr t;

        if (amount == 100) t = 0x8012A5ECu;
        else if (amount < 0x65) {
            if (amount != 0x32) goto play;
            t = 0x8012A5DCu;
        } else {
            if (amount != 500) goto play;
            t = 0x8012A5FCu;
        }
        id = TAB(t, p);
    }
play:
    AudioPlayVol(id, pan, 0x7F, 0x42);
}

/* 0x8004B76C */
void GameSound8004B76C(int32_t p, int32_t a, uint32_t f)
{
    int32_t pan = player_vol(p);
    int32_t id = 0x23, vol = 0x7F;

    if (a == 6) {
        if ((f & 0x200000u) != 0)
            id = 0x25;
    } else if (a == 9) {
        if ((f & 1u) == 0) {
            if ((f & 0x100u) == 0) {
                if ((f & 0x200u) == 0) {
                    if ((f & 0x400u) != 0)
                        id = 0x57;
                } else {
                    id = 0x4D;
                    vol = 0xB4;
                }
            } else {
                id = 0x4F;
                vol = 0xB4;
            }
        } else {
            id = 0x51;
        }
    }
    AudioPlayVol(id, pan, vol, 0x42);
}

/* 0x8004B830 */
void GameSound8004B830(int32_t p)
{
    int32_t pan = player_vol(p);
    float len;

    AudioPlayVol(0x24, pan, 0x7F, 0x28);
    len = SoundLength(0x24);
    GameSoundDuck(len - 1.0f, gdl_bits_float(0x3E4CCCCDu));
}

/* 0x80044A74
 * The length in seconds of sound `id`. */
float SoundLength(int32_t id)
{
    int32_t idx = SoundIndex(id);

    return F32((gaddr)I32((gaddr)I32(G_GS_SOUNDS) + 0x14u) + (uint32_t)idx * 0x1Cu + 0x14u);
}

/* 0x8004BDCC
 * Queue the realm's cue k on queue 1 (a ten-second limit). */
void GameSound8004BDCC(int32_t realm, int32_t k)
{
    int32_t id = I32(0x8012A7D8u + (uint32_t)k * 4u + (uint32_t)(realm - 0x1E) * 0x20u);

    if (id >= 0)
        AudioQueuePush(1, id, 0xE0, 0x7F, 2, -1.0f, 10.0f);
}
