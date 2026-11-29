/* Module "missiles" (0x8008A000 .. 0x8008DA64, link order).  Despite the
 * name the range holds four groups of routines:
 *   - the in-game help messages ("tips"): a text box over a scroll blit,
 *     one message at a time, each message shown once, once per player or
 *     once per level exit (HelpMessage*);
 *   - the player and enemy missiles: missile sets per player and per enemy
 *     kind, launching an effect slot as a missile, segment tests against
 *     players and creatures, and the gold / experience of a hit (Missile*);
 *   - damage adjustment by element and armour (DamageAdjust);
 *   - play-time accounting per player count for the audit counters
 *     (PlayTime*).
 * Evidence: docs/symbols/evidence/dc_missiles/README.md. */
#ifndef GDL_GAME_MISSILES_H
#define GDL_GAME_MISSILES_H
#include <stdint.h>
#include "gdl_guest.h"

/* ---- level-end tally (0x8008A09C) ---- */
#define TALLY_STAGE 0x944u             /* player record: int32 [C] stage of the tally (0..6; 100: done) */
#define TALLY_TIMER 0x940u             /* player record: int32 [C] fields counted in stage 6 */
#define G_TALLY_SKIP 0x8021D084u       /* int32 [C]: non-zero ends the tally at once */
#define G_TALLY_DONE_A 0x8021D088u     /* int32 [I]: with G_TALLY_DONE_B zero, every player in the tally finishes */
#define G_TALLY_DONE_B 0x8021D08Cu     /* int32 [I] */
#define G_TALLY_D094 0x8021D094u       /* int32 [I]: -100 after a skip, 0 after a normal end */
#define G_COMBO_BLOCK 0x8021D02Cu       /* int32 [I]: non-zero holds the tally (like the pause); moves.h: no combos are recognised */
#define G_TALLY_SCALE 0x802019A8u      /* float [C]: 0.45, or 0.46875 with the low-resolution display */
#define TALLY_TIMES 0x80201998u        /* int32[4] [C]: count-up time of the current stage per player */
#define TALLY_CLEAR_0 0x802347D0u      /* int32[4] [I]: counters cleared at stage 0 */
#define TALLY_CLEAR_1 0x80201918u
#define TALLY_CLEAR_2 0x80201908u
#define TALLY_CLEAR_3 0x80201928u
#define TALLY_CLEAR_4 0x80201978u
#define TALLY_CLEAR_5 0x80201968u
#define TALLY_CLEAR_6 0x80201958u
#define TALLY_CLEAR_7 0x80201988u      /* int32[4] [I]: set to 120 at stage 0 */
#define TALLY_BLITS 0x802344E0u        /* gaddr[0x2E] per player [C], stride 0xB8: panel blits, 0-terminated */
#define TALLY_BLITS_STRIDE 0xB8u
#define TALLY_PANELS 0x802341D0u       /* gaddr[4] [C]: blit shown when a player's tally ends */
#define FN_TALLY_GOLD 0x80089CC4u      /* character_select_Gold_9cc4(player record) */
#define FN_TALLY_KILLS 0x80089DC0u     /* character_select_Kills_9dc0(player record) */
#define FN_TALLY_GOLD_STEP 0x80089AC8u /* int character_select_80089ac8(record): non-zero when stage 1 is counted */
#define FN_TALLY_KILLS_STEP 0x80089B6Cu   /* int character_select_80089b6c(record): counts the kills line (dc_charsel) */
#define FN_TALLY_XP_STEP 0x80089C20u /* int character_select_80089c20(record): counts experience (dc_charsel) */
#define FN_TALLY_XP_LINE 0x80089EA8u     /* character_select_80089ea8(record): the experience line (was FN_TALLY_BONUS) */
#define FN_TALLY_PASSPORT 0x80089FF4u  /* int character_select_80089ff4(record) */
#define FN_TALLY_SAVED 0x80087D44u     /* int character_select_80087d44(player) */
#define FN_TALLY_SAVE_START 0x80089818u /* character_select_80089818(record) */
#define FN_TALLY_SAVE_STEP 0x80088848u /* int character_select_80088848(player) */
#define FN_TALLY_SAVE_A 0x80087DECu    /* character_select_80087dec(player) */
#define FN_TALLY_SAVE_B 0x80087F48u    /* character_select_80087f48(player) */
#define FN_TALLY_DRAW_A 0x800898D0u    /* character_select_800898d0(player) */
#define FN_TALLY_DRAW_B 0x80089978u
#define FN_TALLY_DRAW_C 0x80089A20u
#define FN_TALLY_FINISH 0x800890F0u    /* character_select_800890f0(idle) */
#define FN_TALLY_SOUND_TICK 0x8004895Cu /* game_sound_8004895c(stalled) */
#define FN_TALLY_SOUND_STOP 0x80047990u /* game_sound_80047990() */
int32_t LevelEndTallyUpdate(void);                            /* 0x8008A09C */

/* ---- help message table: 0x80156010, stride 0x1C ---- */
typedef struct HelpMessage {
    uint32_t flags;    /* +00 [C] bit 0: not shown while G_MAIN_OPTIONS has 0x4000 */
    int32_t  timing;   /* +04 [C] -1: G_HELP_PAUSE = 60 fields, 1: 30, otherwise 0 */
    int32_t  priority; /* +08 [C] a message replaces the shown one only with a higher priority */
    int32_t  repeat;   /* +0C [C] 0: always, 1: once per level exit, 2: once per player, else once */
    int32_t  text;     /* +10 [C] text message number (TextGetString); < 0: nothing is drawn */
    int32_t  line;     /* +14 [C] line of the message; < 0: all lines (DrawStringTextMulti) */
    int32_t  sound;    /* +18 [C] sound played with it; 0: none */
} HelpMessage;
#define HELP_MESSAGES 0x80156010u /* HelpMessage[] [C] */
#define HELP_MESSAGE_STRIDE 0x1Cu
static inline HelpMessage *HelpMessageAt(int32_t msg) { return GPTR(HelpMessage, HELP_MESSAGES + (uint32_t)msg * HELP_MESSAGE_STRIDE); }

/* help message state */
#define G_HELP_SHOWN 0x80234B10u       /* uint32[0x80] [C]: per message: shown (repeat 3+), player bits (repeat 2),
                                        * (exit << 4) | 0xF (repeat 1) */
#define G_HELP_BLITS 0x80234D10u       /* gaddr[4] [C]: scroll blits of the box (only slot 0 is used) */
#define G_HELP_CLEAR_A 0x80234FF0u     /* uint32[0x2D] [I]: cleared by HelpMessagesReset */
#define G_HELP_CLEAR_B 0x802350A4u     /* uint32[0x2D] [I]: cleared by HelpMessagesReset */
#define G_HELP_ACTIVE 0x8021D09Cu      /* int32 [C]: a message is shown */
#define G_HELP_FORCED 0x8021D0A0u      /* int32 [C]: set by HelpMessageForce: the shown message pauses 60 fields */
#define G_HELP_FONT 0x8021D0A4u        /* int32 [C]: font of the two-line player messages (set to 1) */
#define G_HELP_TIMER 0x8021D0A8u       /* int32 [C]: fields left: 60 per line + 30 */
#define G_HELP_X 0x8021D0ACu           /* int32 [C]: centre x of the box (text drawn at -x: centred) */
#define G_HELP_PLAYER 0x8021D0B0u      /* int32 [C]: player the message is for (0 for "all") */
#define G_HELP_BLIT_SLOT 0x8021D0B4u   /* int32 [C]: index into G_HELP_BLITS (always 0) */
#define G_HELP_MSG 0x8021D0B8u         /* int32 [C]: message shown */
#define G_HELP_COLOUR 0x8021D0BCu      /* uint32 [C]: text colour of the player */
#define G_HELP_COOLDOWN_INDEX 0x8021D0C0u /* int32 [C]: next entry of HELP_COOLDOWNS (stays on the last) */
#define G_HELP_PAUSE 0x8021D0C4u       /* int32 [C]: fields the game pauses for the message */
#define G_HELP_LIMIT 0x8021D0C8u       /* int32 [C]: messages at or above this number are not shown (0x80) */
#define G_HELP_COOLDOWN 0x8021D0CCu    /* int32 [C]: fields before another low message (< 0x1D, 0x2C, 0x2D, 0x37, 0x50) */
#define G_HELP_Y 0x8021D0D0u           /* int32 [C]: 0x180 - y of the box centre */
#define G_HELP_LEVEL 0x8021D0D4u       /* int32 [C]: level of the player (level-up message 0x65) */
#define G_HELP_ATTRACT 0x8021D048u     /* int32 [I]: non-zero in game state 0x8xxx: no text is drawn */
#define HELP_COOLDOWNS 0x80155D90u     /* int32[] [C]: successive cooldowns, ended by a negative entry */
#define HELP_BLIT_NAMES 0x80155DA8u    /* gaddr[5] [C]: scroll blit per player, [4] for "all" ("YEL_TEXTSCROLL" ...) */
#define HELP_COLOURS 0x80155DBCu       /* uint32[5] [C]: text colour per player, [4] for "all" */
#define HELP_LEVEL_SOUNDS 0x80155DD0u  /* int32[9 per character] [C]: level-up sound by level / 10 */
#define HELP_CAMERA_POS 0x8022C388u    /* float[3]: position of game camera 0 (G_GAME_CAMERA_0 + 0xF8) */
#define HELP_MSG_LEVEL_UP 0x65
#define HELP_MSG_LEVEL_TEXT 0x17       /* text message of the level-up box */

/* ---- missiles ---- */
#define MSL_DEFS 0x80130A78u           /* MissileDef[] per player character [C], stride 0x34 */
#define MSL_DEF_ELEC 0x80131BC8u       /* MissileDef [C]: power-up flag 0x8000 (BOSSG_ELEC) */
#define MSL_DEF_ACID 0x80131BFCu       /* MissileDef [C]: power-up flag 0x4000 (BOSSG_ACID) */
#define MSL_DEF_SUPER 0x80131B94u      /* MissileDef [C]: shot flag 0x100000 (SUPERARROW) */
#define MSL_ENEMY_DEFS 0x80130C58u     /* MissileDef[3] per creature kind [C], stride 0x9C: ARROW, BOMB, FBALL */
#define MSL_DEF_STRIDE 0x34u
/* MissileDef (0x34 bytes): +00 u32 effect mode bits, +04 f damage, +08 f speed, +0C f arc (inverse time),
 * +10 u32 trace radius (float bits), +14 f area radius (EffectSetParams pa4), +18 f[3] acceleration,
 * +24 f lifetime / gravity, +28 sound, +2C strong-impact sound, +30 element (impact effect) */
#define MSD_MODE 0x00u
#define MSD_DAMAGE 0x04u
#define MSD_SPEED 0x08u
#define MSD_ARC 0x0Cu
#define MSD_RADIUS 0x10u
#define MSD_AREA 0x14u
#define MSD_ACCEL 0x18u
#define MSD_LIFETIME 0x24u
#define MSD_SOUND 0x28u
#define MSD_SOUND_B 0x2Cu
#define MSD_ELEMENT 0x30u

#define MSL_SETS 0x80235370u           /* per player [C], stride 8: +0 throw tree ("%s_THROW%c"), +4 node flags */
#define MSL_HOLD_SETS 0x80235300u      /* gaddr[4][5] [C]: "WEAP_HOLD_<colour>" trees (G_POWER_TREE_SETS of player.h) */
#define MSL_THROW_OBJECTS 0x80235160u  /* int32[4][5] [C]: "WEAP_THROW_<colour>" objects, -1 none */
#define MSL_FAMILIAR_SPIT 0x802351B0u  /* gaddr[4] [C]: "FAMILIAR_SPIT" trees */
#define MSL_PHOENIX_FBALL 0x802351C0u  /* gaddr [C]: "PHOENIX_FBALL" (weapons tree) */
#define MSL_ENEMY_TREES 0x802351D0u    /* gaddr[kind][3] [C]: "<KIND>_ARROW/_BOMB/_FBALL" */
#define MSL_LAST_LAUNCH 0x80235350u    /* int32[5] [C]: effect ids of the last player volley */
#define MSL_FAMILIARS 0x80235390u      /* gaddr[4][2] [C]: "FAMILIAR1", "FAMILIAR2" (G_AURA_SETS of player.h) */
#define MSL_COLOUR_NAMES 0x80130C18u   /* char[5][8] [C]: "", "RED", "BLU", "YEL", "GRE" */
#define MSL_ENEMY_SUFFIX 0x80130C40u   /* char[3][8] [C]: "ARROW", "BOMB", "FBALL" */
#define MSL_CHAR_NAMES 0x80156E10u     /* [C] per character, stride 0x14: +0 name, +4 char by level / 10, +0x10 node flags */
#define MSL_STREAK_COLOURS 0x80156F50u /* uint32[4] [C]: streak colour per player */
#define MSL_STREAK_WIDTHS 0x80156F60u  /* uint32[] [C]: streak value by player record +4 */
#define MSL_SHIELD_OFFSET 0x80156F80u  /* float[3] [C]: start offset with power-up flag 0x400 */
#define MSL_FAN_COS 0x80131D8Cu        /* float[5] [C]: 1, .966, .966, .866, .866 */
#define MSL_FAN_SIN 0x80131DA0u        /* float[5] [C]: 0, .259, -.259, .5, -.5 */
#define G_STREAK_TEXTURE 0x8021D0FCu   /* int32 [C]: texture "WEP_STREAK" */
#define G_MSL_SUPERARROW 0x8021D0DCu   /* gaddr [C]: weapons "SUPERARROW" */
#define G_MSL_BOSSG_ELEC 0x8021D100u   /* gaddr [C] */
#define G_MSL_BOSSG_ACID 0x8021D0E4u   /* gaddr [C] */
#define G_MSL_PHOENIX 0x8021D0F0u      /* gaddr [C]: powerups "PHOENIX" */
#define G_MSL_WINGS 0x8021D0D8u        /* gaddr [C] */
#define G_MSL_POJO 0x8021D0E0u         /* gaddr [C] */
#define G_MSL_BREATHE_F 0x8021D0F4u    /* gaddr [C]: "HEAD_BREATHEF" */
#define G_MSL_BREATHE_E 0x8021D0E8u    /* gaddr [C] */
#define G_MSL_BREATHE_A 0x8021D0ECu    /* gaddr [C] */
#define G_MSL_FW_SHIELD 0x8021D0F8u    /* gaddr [C]: weapons "FW_SHLD_ACTIVE" */
#define G_ENEMY_SPEED 0x8021CC04u      /* float [I]: g_enemy_8021cc04; below 1: enemy missiles do half damage and shrink */
#define G_BOSS_FOLLOW 0x801570E4u    /* int32 [C]: set by BossFightStart; non-zero selects BossCamUpdateFollow, and MissileHitCreature counts a hit on a creature of the level only while it is 0 (was G_BOSS_FOLLOW / G_BOSS_FOLLOW) */
#define MSL_XP_OBJECT 0x80153AD4u      /* int32[] [C]: experience of a hit by record kind (0 -1/other, 1 -2, 2 -3) */
#define MSL_XP_OBJECT_KILL 0x80153B4Cu /* int32[] [C]: same when killed */
#define MSL_XP_MAGIC 0x80153BC4u       /* int32[] [C]: magic hit */
#define MSL_XP_MAGIC_KILL 0x80153C3Cu  /* int32[] [C]: magic kill */

/* ---- play time ---- */
#define G_PLAYTIME_MASK 0x8021D104u    /* uint8 [C]: players being timed (bit 4: the game itself) */
#define G_PLAYTIME_LAST 0x8021D108u    /* int32 [C]: G_TICKS at the last accounting */
#define G_PLAYTIME_AUDIT 0x8021D10Cu   /* uint32 [C]: ticks toward the next audit pass (3600) */
#define G_TICKS 0x8021D294u            /* int32 [I]: g_ide_8021d294, tick counter (60 Hz) */
#define G_PLAYTIME_BY_COUNT 0x802353B0u /* uint32[5] [C]: ticks played with n players, below one hour */
#define G_PLAYTIME_TOTAL 0x802353D0u   /* uint32[5] [C]: ticks per player (4: game) below one hour */
#define G_PLAYTIME_SESSION 0x80235400u /* uint32[5] [C]: ticks of the current session per player */

/* ---- original routines called through the bridge ---- */
#define FN_MSL_SOUND_LEVEL 0x8004B8F4u /* game_sound_8004b8f4(player, sound, -1): level-up sound */
#define FN_MSL_SOUND_HELP 0x8004B924u  /* game_sound_8004b924(player, sound, -1) */
#define FN_MSL_STREAK 0x80074DFCu      /* collision_80074dfc(effect, texture, colour, width, 0, float) */
#define FN_MSL_OBJECT_TRACE 0x8004197Cu /* gaddr item_effects_8004197c(from, to, float *hit, radius bits, int, int attacker) */
#define FN_MSL_OBJECT_DAMAGE 0x80043058u /* float item_effects_Barexp0_3058(object, float damage, u32 mode) */
#define FN_MSL_AUDIT_ADD 0x800CB19Cu   /* eeprom_800cb19c(counter, amount) */
#define FN_MSL_AUDIT_HISTOGRAM 0x800CBE50u /* eeprom_800cbe50(table, value) */
#define FN_MSL_VIDEO_NUMBER 0x800DF6FCu /* video_800df6fc(value, x, digits, y): operator screen number */
#define FN_MSL_VIDEO_TEXT 0x800DF4D4u  /* video_800df4d4(text, y): operator screen text */
#define FN_MSL_SPRINTF 0x8011BA20u     /* sprintf */
#define FN_MSL_DEBUG_PRINTF 0x800C4784u /* DebugPrintf(fmt, ...) */
#define FN_MSL_FATAL_ERROR 0x800C486Cu /* FatalError(fmt, ...) */
#define STR_MSL_COLON 0x80131E3Cu      /* ":" */

/* help messages */
int32_t HelpMessageDefaultLimit(void);                        /* 0x8008A6B4 (unanalysed, no callers) */
int32_t HelpMessageWidth(int32_t player, int32_t msg);        /* 0x8008A6BC */
void HelpMessagesReset(void);                                 /* 0x8008A864 */
void HelpMessageDraw(void);                                   /* 0x8008A908 */
int32_t HelpMessageForce(int32_t msg);                        /* 0x8008AFC8 */
int32_t HelpMessageShow(int32_t msg, int32_t player, gaddr pos); /* 0x8008B014 */
void HelpMessageUpdate(void);                                 /* 0x8008B6F8 */
uint32_t MissilesSwapWord19AC(uint32_t value);                /* 0x8008B894 (unanalysed, no callers) */
void MissilesSetWord19B0(uint32_t value);                     /* 0x8008B8A4 (unanalysed, no callers) */
void MissilesNop(void);                                       /* 0x8008B8B0 */
void MissilesNop4(int32_t arg);                               /* 0x8008B8B8 */
/* missiles */
void MissileSetsClear(void);                                  /* 0x8008B8C0 */
void MissileLoadPlayer(gaddr record);                         /* 0x8008B8E8 */
void EnemyMissilesLoad(int32_t kind);                         /* 0x8008BCD8 */
void MissileAimArc(float *v, float speed, float arc, float gravity, float rise); /* 0x8008BE00 */
int32_t MissileLaunch(int32_t owner, gaddr pos, gaddr dir, float damage, uint32_t flags, gaddr def,
                      gaddr tree, int32_t volley, uint32_t build); /* 0x8008BEBC */
int32_t MissileFirePlayer(gaddr player, gaddr dir, float speed, float power, uint32_t flags, int32_t mode); /* 0x8008C1A4 */
int32_t MissileLaunchEnemy(gaddr creature, gaddr target, gaddr from, int32_t type); /* 0x8008C8F0 */
int32_t MissileSegmentHit(gaddr centre, gaddr a, gaddr b, gaddr out, float radius, float height, int32_t side); /* 0x8008CD94 */
gaddr MissileTracePlayers(gaddr from, gaddr to, gaddr hit, float radius); /* 0x8008CF50 */
int32_t MissileTraceCreatures(gaddr from, gaddr to, gaddr hit, float radius, int32_t slot, int32_t timed); /* 0x8008D034 */
int32_t MissileOwnerFromFlags(uint32_t flags);                /* 0x8008D1D0 */
void DamageAdjust(float *amount, uint32_t *flags, uint32_t armour, float resist); /* 0x8008D234 */
void MissileHitObject(gaddr player, gaddr object, int32_t killed); /* 0x8008D3D4 */
void MissileHitCreature(gaddr player, gaddr creature, int32_t type, int32_t killed, int32_t magic); /* 0x8008D538 */
void DrawMinutesSeconds(uint32_t value, int32_t x, int32_t y); /* 0x8008D6B8 */
/* play time */
gaddr PlayTimeAccount(int32_t mask);                          /* 0x8008D74C */
gaddr PlayTimeStart(int32_t bit);                             /* 0x8008D8B4 */
gaddr PlayTimeStop(int32_t bit);                              /* 0x8008D8E0 */
void PlayTimeClose(int32_t bit, uint32_t credits);            /* 0x8008D910 */

#endif
