/* Module "game_sound" (0x8004444C .. 0x8004BE5C, link order): the game's sound layer.
 *
 * Sits between the game (hundreds of call sites that say "play this sound here") and the DCS audio board driver of
 * module ioasic (0x800D2xxx / 0x800D3xxx), which owns the board's command FIFO.  This module owns:
 *   - the sound banks and the sound index: G_GS_BANKSET (the sound sets on the disk, 0x2494 bytes each, banks of
 *     0x124 bytes at +0x14) and G_GS_SOUNDS (the loaded index: banks of 0x2C bytes, sounds of 0x1C bytes),
 *     AudioFindSound(name) -> sound id (bank << 16 | index);
 *   - the cue table (GS_CUES: 32 pending commands of 0x3C bytes) and the voice table (GS_VOICES: 6 voices of 16
 *     bytes that the DCS keeps looping sounds on), the delayed cue queue (GS_QUEUES: 4 queues of 16 entries);
 *   - AudioPlaySound (0x800461A8), which builds the 3-halfword DCS command and sends it, and the wrappers around it
 *     (0x80046458 .. 0x80046CC4: positional / volume / priority variants) that every cue of the game goes through;
 *   - the per-event cue functions (one per game event: a hit, a footstep, a gate, a thermometer tick ...) that choose
 *     the sound id, volume and priority from the player's character, the level mode and the surface.
 *
 * A sound id is (bank << 16) | index; a negative id means "no sound" (the tables hold -1 for the cues a
 * character or level does not have).  Volume 0x00..0xFF; priority is the DCS voice priority (higher wins).
 *
 * [C] = used by verified code of this module, [I] = stored or passed on only. */
#ifndef GDL_AUDIO_GAME_SOUND_H
#define GDL_AUDIO_GAME_SOUND_H
#include <stdint.h>
#include "gdl_guest.h"

/* ---- globals (types and meaning) ---- */
#define G_GS_GAME_STATE 0x8021CC00u /* int32 [C]: game state word; bit 0x8000 attract (sound muted unless G_GS_DEMO_STEP) */
#define G_GS_DEMO_STEP 0x8021D038u  /* int32 [C]: non-zero lets attract mode play sound */
#define G_GS_RELEASE 0x8021CBB8u    /* int32 [C]: non-zero in the released build: errors are logged, not fatal */
#define G_GS_BANKSET 0x8021CDD8u    /* gaddr [C]: the current sound set (+0x10 banks, banks of 0x124 bytes at +0x14) */
#define G_GS_SOUNDS 0x8021CDDCu     /* gaddr [C]: the loaded sound index (+4 bank count, +0x10 banks, +0x14 sounds) */
#define G_GS_LOADING 0x8021CDD0u    /* int32 [C]: bank loads in progress: all cues are dropped while non-zero */
#define G_GS_LOCK 0x8021CDD4u       /* int32 [C]: command in progress (the DCS command layer is not reentrant) */
#define G_GS_GAME_TIME 0x8021CF58u  /* float [C]: game time, seconds */
#define G_GS_VBL 0x8021CC94u        /* int32 [C]: vertical blank count */
#define G_GS_LEVEL_MODE 0x8021CE90u /* int32 [C]: current level mode (realm) */
#define G_GS_LEVEL_STATE 0x8021D16Cu /* int32 [C]: current level; negative while loading the common items */
#define G_GS_PLAYERS_N 0x8021CC14u  /* int32 [C]: players in game */
#define G_GS_LEVEL_IDX 0x8021CE58u  /* int32 [C]: level index */
#define G_GS_LISTENER 0x8021CF04u   /* gaddr [C]: the camera whose view pans positional sounds */
#define G_GS_DCS_STATUS 0x801540C4u /* int32 [C]: DCS status; negative: board not ready, nothing is played */
#define G_GS_ERRORS 0x801540B4u     /* u32 [C]: error bits of the layer (1 timeout, 2 send failed, 4 bank not loaded) */
#define G_GS_SEND_FAILS 0x801540BCu /* int32 [C]: count of failed bank loads / sends */
#define G_GS_CUE_FULL 0x801540C0u   /* int32 [C]: count of "cue table full" events */
#define G_GS_LOG_POS 0x801540FCu    /* int32 [C]: write position of the sound log ring */
#define G_GS_MONO 0x8015C4F8u       /* int32 [C]: non-zero: mono output, positional sounds play at the centre */
#define G_GS_PAN_SCALE 0x8015C4FCu  /* float [C]: pan scale, 255 / (listener range) */
#define G_GS_PLAYER_VOL 0x801540E8u /* u32[4] [C]: per-player volume of the player cues */
#define G_GS_PLAYING_SONG 0x801540A4u /* int32 [C]: cleared by AudioStopAll */
#define G_GS_WAIT_PLAY 0x801540ACu  /* int32 [C]: ticks AudioWaitPlay has waited */
#define G_GS_PLAY_TIMEOUTS 0x801540B0u /* int32 [C]: AudioWaitPlay timeouts (release build) */
#define G_GS_QUEUE_FLAG 0x801916D0u /* int32 [C]: cleared with the queues */
#define G_GS_QUEUE1_OFF 0x8021CE9Cu /* int32 [C]: queue 1 takes no cue while 3 or more */
#define G_GS_LEVEL_CUES 0x8015461Cu /* gaddr [C]: level record (+0x2C the 0x18-byte level cue entries) */
#define GS_STREAMS 0x8022B980u      /* 4 stream slots of 0x34 bytes [C]: +0 bank (negative: free) */
#define STR_GS_WAIT_PLAY 0x80129678u
#define G_GS_DUCK_SCALE 0x801540E4u /* float [C]: ambience duck multiplier (0.2 .. 1.0) */
#define G_GS_DUCK_END 0x801540E0u   /* float [C]: game time the duck ends */
#define G_GS_EMITTERS_OFF 0x8021CEA4u /* int32 [C]: non-zero: emitters play no sound */
#define G_GS_CENTRE_POS 0x8022C388u /* float[3] [C]: the fixed position of the timer tick */
#define G_GS_LEVEL_MODE2 0x8021CE40u /* int32 [C]: level mode copied at a level start */
#define G_GS_LEVEL_SCRIPT 0x80154624u /* gaddr [C]: record whose +0x54 is the level script (+0x10, +0x12, +0x14 cue words) */
#define G_GS_MONSTER_TAB 0x80191BA8u /* int32[41] [C]: monster type -> cue set */
#define G_GS_MONSTER_SND_A 0x80154244u /* int32 [C] */
#define G_GS_MONSTER_SND_B 0x80154248u /* int32 [C] */
#define G_GS_MONSTER_SND_C 0x8015424Cu /* int32 [C] */
#define G_GS_LIFT_TAB 0x80191958u   /* int32 pairs [C]: lift loop / end sounds */
#define STR_GS_LIFT_MISSING 0x8012A3F4u
#define G_GS_THROTTLE 0x8018E504u   /* float [C] */
#define GS_TAB_CHAIN_A 0x80191988u  /* int32[4] [C]: per-player chained cue */
#define GS_TAB_CHAIN_B 0x80191998u
#define GS_TAB_CHAIN_C 0x801919A8u  /* per player 0x40 bytes, by the player's mode word */
#define GS_TAB_CHAIN_D 0x80191AA8u
#define G_GS_LOG 0x8018E6C0u        /* 0x400 entries of 12 bytes [C]: sound log ring (sound, command, time) */
#define GS_LOG_ENTRIES 0x400
#define GS_CUES 0x8022B200u         /* 32 cues of 0x3C bytes [C]: pending cue (+4 is the use word, 0 = free) */
#define GS_CUE_COUNT 32
#define GS_CUE_STRIDE 0x3Cu
#define GS_VOICES 0x8022BA90u       /* 6 voices of 16 bytes [C]: +0 sound id, +4 playing, +8 end time (float) */
#define GS_VOICE_COUNT 6
#define GS_QUEUES 0x801916C0u       /* 4 delayed cue queues of 0x140 bytes [C]: +0 float release time (0 = not set),
                                     * +8 entry count (the counts of the four queues are the words at 0x801916C8 + 4*q),
                                     * 16 entries of 0x14 bytes from +0x18 */
#define G_GS_QUEUE_TIMES 0x801916C0u /* float[4] [C] */
#define G_GS_QUEUE_COUNTS 0x801916C8u /* int32[4] [C] */
#define G_GS_QUEUE_BASE 0x801916D8u  /* entries of queue 0 (stride 0x14, queues 0x140 apart) [C] */

/* ---- player record words (Player, game/player.h; stride 0x964 from 0x8021E3F0) [C] ---- */
#define GS_PLAYERS 0x8021E3F0u
#define GS_PLAYER_STRIDE 0x964u
#define GS_PL_CHAR 0x004u    /* int32: character (kind) */
#define GS_PL_POS 0x034u     /* float[3]: position (0x8021E424) */
#define GS_PL_POS_B 0x044u   /* float[3]: position of the body (0x8021E434) */
#define GS_PL_POS_C 0x050u   /* float[3] (0x8021E440) */
#define GS_PL_STATE 0x0C8u   /* int32: 1 = in the game */
#define GS_PL_FLAGS_F4 0x0F4u /* u32 (0x8021E4E4): bits 0xF kind of the last hit, 0x580000 */
#define GS_PL_FLAGS_FC 0x0FCu /* u32 (0x8021E4EC): 0x400 muted voice, 0x10/0x20/0x40 attack kinds */
#define GS_PL_FLAGS_F8 0x0F8u /* u32 (0x8021E4E8): 0x10000 no hurt voice */
#define GS_PL_HEALTH 0x758u  /* float (0x8021EB48) */

#define GS_PLAYER(p) (GS_PLAYERS + (uint32_t)(p) * GS_PLAYER_STRIDE)

/* ---- addresses of routines of other modules (called as C where they are decompiled) ---- */
#define FN_GS_DEBUG_PRINTF 0x800C4784u /* DebugPrintf(fmt, ...) (shared model in the harness) */
#define FN_GS_FATAL_ERROR 0x800C486Cu  /* FatalError(fmt, ...) */
#define FN_GS_STATUS_LED 0x800B382Cu   /* StatusLed(code, on) (shared model) */
#define FN_GS_CUE_STARTED 0x80045F04u  /* the DCS "started" callback stored in every cue */

/* ---- DCS board driver (module ioasic, not decompiled: hardware): the lowest level this module owns ---- */
#define FN_DCS_SEND 0x800D3224u        /* ioasic_800d3224(const uint16_t *words, int count): send words to the DCS FIFO */
#define FN_DCS_PLAY 0x800D3240u        /* AudioPlaySound_helper_3240(const uint16_t cmd[3], 3, void *slot): play command; > 0 queued */
#define FN_DCS_STOP_ALL 0x800D3268u    /* ioasic_800d3268(): stop all sounds */
#define FN_DCS_PING 0x800D3188u        /* ioasic_800d3188() */
#define FN_DCS_PING2 0x800D31D4u       /* ioasic_800d31d4() */
#define FN_DCS_STATUS 0x800D3060u      /* ioasic_800d3060(): board status (negative: not ready) */
#define FN_DCS_BANKS_CLEAR 0x800D3468u /* ioasic_800d3468(): forget the loaded banks */

/* ---- batch 2: bank loading, the sound-set loader and the streamed music (game_sound_load.c, game_sound_streams.c) ---- */
#define G_GS_LOAD_WAIT 0x801540A8u   /* int32 [C]: ticks AudioWaitLoad has waited (budget 50,000,000) */
#define G_AUDIO_RESET_COUNT 0x801540B8u      /* int32 [C]: count of AudioReset calls without an error to report */
#define G_GS_DEBUG_FLAG 0x8021D260u  /* int32 [I]: set to 2 by AudioReset after reporting errors */
#define G_GS_STREAM_BUSY 0x801540C8u /* int32 [C]: a stream or a bank is playing/loading on the board; cleared by the done callbacks */
#define G_GS_STREAM_FLAG 0x801540CCu /* int32 [C]: set by the "loop" stream callback */
#define G_GS_STREAM_CB 0x8018E524u   /* gaddr [C]: the stream done callback (0x800453C4 or 0x800453E8) */
#define G_GS_STREAM_DRV 0x8018E508u  /* the driver's stream record handed to FN_DCS_STREAM_START */
#define G_GS_W8018E500 0x8018E500u   /* int32 [C]: cleared by the init / reset paths */
#define G_GS_W8018E51C 0x8018E51Cu   /* int32 [C]: 1 after init / reset */
#define G_GS_STREAM_PART 0x8018E534u /* int32 [C]: index of the stream part being played */
#define G_GS_STREAM_PART_OLD 0x8018E530u /* int32 [C]: previous part index */
#define G_GS_STREAM_REPEAT 0x8018E538u /* int32 [C]: repeat count of the current stream part (-1 after a reset) */
#define G_GS_STREAM_WANT 0x8021CD98u /* int32 [C]: wanted stream part (set by the level script) */
#define G_GS_STREAM_STATE 0x8021CD54u /* int32 [C]: 0 none, 1 level music, 2 ... */
#define G_GS_STREAM_CUR 0x801540D4u  /* int32 [C]: current stream index; -1 none */
#define G_GS_STREAM_VOL 0x801540D8u  /* int32 [C]: stream volume (the board takes the low halfword) */
#define G_GS_STREAM_VOL_NOW 0x801540DCu /* int32 [C]: volume now (moves 8 per call towards the target) */
#define G_GS_STREAM_ID 0x801540D0u   /* int32 [C]: (level mode << 8 | level index); negative: no level music */
#define G_GS_STREAM_ON 0x80154230u   /* int32 [C]: a stream of the title/menu is playing */
#define G_GS_TIMEOUT_UNIT 0x8021D300u /* int32 [C]: ticks unit of the stream stop timeout */
#define G_GS_NAME_BUF 0x8015C4B8u    /* char[0x48] [C]: scratch name buffer */
#define G_GS_PATH_BUF 0x8022BA50u    /* char [C]: the path handed to the stream driver */
#define G_GS_STREAM_TAB 0x801541B0u  /* int32[] [C]: per-title stream parameter (negative: none) */
#define G_GS_STREAM_NAMES 0x80154130u /* gaddr[] [C]: per-title stream names */
#define G_GS_ELV_NAMES 0x80154100u   /* 6 x 8 bytes [C]: the lift names ('*' first: rotating platform) */
#define G_GS_INDEX_BUF 0x8015C500u   /* 0x32000 bytes [C]: aud_data.rom (sets at +0xC, banks at +0x10, sounds at +0x14) */
#define G_GS_HUD_TOTAL 0x8021CD1Cu  /* float [C]: the hour-glass total */
#define GS_BANK_BIG 0x2494u          /* bytes of one sound set record */
#define FN_GS_READ_COUNT 0x80010FBCu /* ReadCp0Count() */
#define FN_GS_FILE_LOAD_INTO 0x800C4F8Cu /* FileLoadInto(dir, name, limit, dest) */
#define FN_GS_FILE_EXISTS 0x800C52A4u /* FileExists(dir, name) */
#define FN_GS_SPRINTF 0x8011BA20u
#define FN_DCS_HW_INIT 0x800D2ECCu   /* ioasic_800d2ecc(mode) */
#define FN_DCS_MONO 0x800D308Cu      /* ioasic_800d308c(stereo) */
#define FN_DCS_RESET 0x800D2FDCu     /* ioasic_800d2fdc() */
#define FN_DCS_STREAM_STATUS 0x800D38A4u /* ioasic_800d38a4(): stream status word (negative: error, -2 lost) */
#define FN_DCS_STREAM_NAME 0x800D3634u /* ioasic_800d3634(path) */
#define FN_DCS_STREAM_PREP 0x800D3994u /* ioasic_800d3994() */
#define FN_DCS_STREAM_START 0x800D3704u /* ioasic_800d3704(volume, mode, flag, record): < -1 failed */
#define FN_DCS_STREAM_VOLUME 0x800D390Cu /* ioasic_800d390c(volume) */
#define FN_DCS_BANK_INFO 0x800D34FCu /* ioasic_800d34fc(offset, out16, out): the board's data for a loaded bank */
#define FN_DCS_BANK_UNLOAD 0x800D3364u /* ioasic_800d3364() */
#define FN_DCS_BANK_LOAD 0x800D3340u /* ioasic_800d3340(path, record, mode): start a bank load; negative: busy */
#define FN_GS_LOAD_DONE 0x8004514Cu  /* the bank load done callback (AudioLoadDone) */
#define FN_GS_STREAM_DONE_A 0x800453C4u /* stream done callback (stops, counts the part) */
#define FN_GS_STREAM_DONE_B 0x800453E8u /* stream done callback (stops, flags a loop) */

/* ---- functions of the module ---- */
void SoundLogPush(int32_t sound, int32_t index);                                       /* 0x8004474C */
int32_t AudioCueFree(void);                                                            /* 0x800460CC */
void AudioCueSet(int32_t slot, int32_t sound, int32_t vol, gaddr pos, int32_t a4, int32_t prio); /* 0x80046110 */
void AudioCueStarted(gaddr rec);                                                       /* 0x80045F04 */
void AudioCuesReset(void);                                                             /* 0x800463C0 */
void AudioNop5Loop(void);                                                              /* 0x80046440 */
int32_t AudioPan(gaddr pos);                                                           /* 0x80045AC4 */
int32_t AudioVoiceStop(uint32_t mask);                                                 /* 0x80045B40 */
void AudioVoiceStopSound(int32_t sound);                                               /* 0x80045BF8 */
uint32_t AudioVoiceStopActive(int32_t sound);                                          /* 0x80045C64 */
uint32_t AudioVoiceStopByUse(int32_t use);                                             /* 0x80045CFC */
uint32_t AudioVoicesPlaying(int32_t sound);                                            /* 0x80045D88 */
uint32_t AudioVoicesByUse(int32_t use);                                                /* 0x80045DD4 */
int32_t AudioVoiceVolume(uint32_t mask, uint32_t volume);                              /* 0x80045E14 */
int32_t AudioVoicePan(uint32_t mask, uint32_t pan);                                    /* 0x80045E8C */
void AudioQueuesReset(void);                                                           /* 0x80046928 */
float AudioQueuePush(int32_t q, int32_t sound, int32_t vol, int32_t a4, int32_t prio, float len, float limit); /* 0x80046970 */
float AudioQueue0(int32_t sound, int32_t vol, int32_t a4, int32_t prio, float len, float limit);  /* 0x80046BE0 */
float AudioQueue0Default(int32_t sound, uint32_t len_bits, uint32_t limit_bits, int32_t prio);    /* 0x80046C28 */
float AudioQueue1(int32_t sound, int32_t vol, int32_t a4, int32_t prio, float len, float limit);  /* 0x80046C60 */
float AudioQueue1Default(int32_t sound, uint32_t len_bits, uint32_t limit_bits);                  /* 0x80046CC4 */
uint32_t AudioQueuePump(void);                                                         /* 0x80046634 */
uint32_t AudioPlaySound(int32_t chan, int32_t sound, int32_t vol, gaddr pos, int32_t a4, int32_t prio); /* 0x800461A8 */
uint32_t AudioPlayAt(int32_t sound, gaddr pos, int32_t vol, int32_t prio);             /* 0x80046458 */
uint32_t AudioPlayVol(int32_t sound, int32_t pan, int32_t vol, int32_t prio);          /* 0x800464EC */
uint32_t AudioPlayNoPos(int32_t sound, int32_t vol, int32_t prio);                     /* 0x8004654C */
uint32_t AudioPlayFixed(int32_t sound, gaddr pos, int32_t vol, int32_t prio);          /* 0x8004658C */
void AudioStopAll(void);                                                               /* 0x800465F0 */
uint32_t AudioWaitPlay(int32_t ticks);                                                 /* 0x80046828 */
gaddr LevelCueEntry(int32_t n);                                                        /* 0x80046D00 */
uint32_t LevelCuePlay(int32_t n, gaddr pos);                                           /* 0x80046D38 */

int32_t AudioFindBank(gaddr name);                                                     /* 0x8004479C */
int32_t AudioFindBankSound(gaddr rec, gaddr name);                                     /* 0x80044858 */
int32_t AudioFindSound(gaddr name, int32_t n, int32_t report);                         /* 0x80044934 */
int32_t AudioBankFirst(gaddr name);                                                    /* 0x80045878 */
void AudioBanksClear(void);                                                            /* 0x800450C4 */
int32_t AudioStreamSlotFree(void);                                                     /* 0x80045118 */
void AudioDcsPing(void);                                                               /* 0x80044AB0 */
void AudioDcsPing2(void);                                                              /* 0x80044AD8 */
void AudioStatusPoll(void);                                                            /* 0x80044C08 */

/* batch 2 */
void AudioDebugDraw(void);                                                             /* 0x8004444C */
void AudioInit(void);                                                                  /* 0x80044B00 */
void AudioReset(int32_t quiet);                                                        /* 0x80044C44 */
int32_t AudioWaitLoad(int32_t ticks);                                                  /* 0x80044E8C */
void AudioUnloadBank(gaddr mode);                                                      /* 0x80044F4C */
void AudioLoadDone(gaddr rec);                                                         /* 0x8004514C (board callback) */
void AudioStreamStop(void);                                                            /* 0x800452E4 */
void AudioStreamStart(int32_t volume, int32_t mode, int32_t flag);                     /* 0x80045400 */
uint32_t AudioLoadBank(int32_t bank, int32_t sound, int32_t mode, int32_t retry);      /* 0x800454D8 */
uint32_t AudioLoadBankNamed(gaddr mode, gaddr name, int32_t wait);                     /* 0x8004573C */
uint32_t AudioBankSwitch(gaddr mode, gaddr name, int32_t wait);                        /* 0x800457B0 */
uint32_t AudioLoadSet(gaddr mode);                                                     /* 0x800458B8 */
void AudioStreamNext(void);                                                            /* 0x80046D9C */
void AudioLiftSounds(void);                                                            /* 0x800470A0 */
void AudioLevelStart(void);                                                            /* 0x800472A0 */
void AudioStreamCancel(void);                                                          /* 0x80047378 */
void AudioStreamUpdate(void);                                                          /* 0x800473B0 */
void AudioMusicMode(int32_t mode);                                                     /* 0x800474C8 */
void AudioStreamPlayA(uint32_t n);                                                     /* 0x800475B0 */
void AudioStreamPlayB(uint32_t n);                                                     /* 0x800476BC */
void AudioMapMusic(void);                                                              /* 0x80047790 */
void AudioStopLoop(void);                                                              /* 0x80047888 */
void AudioShopMusic(void);                                                             /* 0x800478A4 */
void AudioStopLoop2(void);                                                             /* 0x80047990 */
void AudioTitleStream(int32_t n);                                                      /* 0x800479AC */
void AudioStreamsOff(void);                                                            /* 0x80047A24 */
void AudioStreamNamed(gaddr name, int32_t flag);                                       /* 0x80047AA0 */
void AudioEndgameStream(void);                                                         /* 0x8004B2FC */

#endif
