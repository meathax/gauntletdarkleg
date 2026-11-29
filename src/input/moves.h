/* Module "moves" (0x80019078 .. 0x80019B5C, link order): the per-frame
 * input pass.  InputRead samples the switch ports (edge detection of the two
 * system ports, held switches per player, the auto-repeat of the twelve
 * direction/button bits, the eight global switch combinations of
 * G_GAME_FLAGS), InputDecodeMoves turns each player's joystick nibbles into
 * a stick angle and magnitude and runs the special-move combo recogniser
 * (InputComboStep) over the thirteen combo scripts.
 *
 * [C] = used by the verified code of this module, [I] = inferred from its
 * use elsewhere or from the data. */
#ifndef GDL_INPUT_MOVES_H
#define GDL_INPUT_MOVES_H
#include <stdint.h>
#include "gdl_guest.h"
#include "gdl_structs.h"

/* ---- special-move combo scripts (initialised data) ----
 * 13 scripts of 0xC8 bytes at G_COMBO_SCRIPTS.  A script is a list of up to
 * 16 stages; a stage matches the switch word of the frame (see
 * InputComboStep) and the script result is returned when the stage with
 * pattern 0xFFF (or with hold limit -1) is reached. */
typedef struct ComboStage {
    uint32_t pattern;  /* +0 [C] switch bits; bit 15: match when any bit is held; bit 14: match when none is
                        *        held (bit 14 stays part of the compared pattern); 0xFFF = script complete */
    int32_t timeout;   /* +4 [C] frames a non-matching stage may wait before the script restarts */
    int32_t max_hold;  /* +8 [C] frames a matching stage may be held (0 = 6; -1 = script complete) */
} ComboStage;
GDL_SIZE(ComboStage, 0xC);

typedef struct ComboScript {
    int32_t result;          /* +00 [C] value InputComboStep returns when the script completes */
    int32_t buttons_only;    /* +04 [C] non-zero: compare only the switch bits 0xAA */
    ComboStage stage[16];    /* +08 [C] */
} ComboScript;
GDL_OFFSET(ComboScript, stage, 0x8); GDL_SIZE(ComboScript, 0xC8);

#define COMBO_SCRIPT_COUNT 13
#define COMBO_STAGE_LIMIT 16

/* per player and script: the stage reached and the frames spent in it */
typedef struct ComboProgress {
    int32_t stage;  /* +0 [C] */
    int32_t count;  /* +4 [C] */
} ComboProgress;
GDL_SIZE(ComboProgress, 8);

/* ---- per-player move record: 4 x 0x1C at G_PLAYER_MOVES ---- */
typedef struct PlayerMoves {
    uint32_t held;        /* +00 [C] copy of G_PLAYER_SWITCHES[player] */
    uint32_t held_raw;    /* +04 [C] copy of G_PLAYER_SWITCHES_RAW[player] */
    int32_t combo_wait;   /* +08 [C] frames during which no combo is decoded after one was recognised (10) */
    int32_t combo;        /* +0C [C] result of this frame's InputComboStep (0 = none) */
    int32_t last_combo;   /* +10 [C] last recognised combo */
    float stick_angle;    /* +14 [C] from G_STICK_ANGLE */
    float stick_mag;      /* +18 [C] from G_STICK_MAG */
} PlayerMoves;
GDL_OFFSET(PlayerMoves, stick_angle, 0x14); GDL_SIZE(PlayerMoves, 0x1C);

/* ---- global switch combinations: 8 records of 16 bytes ---- */
typedef struct SwitchCombo {
    int32_t player;    /* +0 [C] index into G_PLAYER_SWITCHES / G_PLAYER_SWITCHES_RAW */
    uint32_t require;  /* +4 [C] 0, or G_GAME_FLAGS bits of which one must have been set */
    uint32_t exclude;  /* +8 [C] G_GAME_FLAGS bits that must not have been set (checked only with require) */
    uint32_t mask;     /* +C [C] switches that must all be held */
} SwitchCombo;
GDL_SIZE(SwitchCombo, 0x10);

/* ---- globals ---- */
#define G_COMBO_SCRIPTS 0x80126604u      /* ComboScript[13] (initialised data) */
#define G_COMBO_PROGRESS 0x8015B158u     /* ComboProgress[4][13] (stride 0x68 per player) */
#define G_COMBO_BLOCK 0x8021D02Cu        /* int32: non-zero = no combos are recognised (camera code) [I] */
#define STR_COMBO_STAGE_ERROR 0x8012702Cu /* "Error! Special Move %d stage = %d > %d" */
#define G_SWITCH_COMBOS 0x80126584u      /* SwitchCombo[8] (initialised data) */
#define G_STICK_MAG_STEPS 0x80127054u    /* float[5]: stick magnitude by truncated distance (0, 0, 0.5, 1, 1) */
#define G_STICK_AXIS 0x80127068u         /* int32[16]: joystick nibble -> axis position 0..6 (3 = centre) */
#define G_STICK_ANGLE 0x8015B2F8u        /* float[7][7]: [y][x] stick angle (InputBuildStickTables) */
#define G_STICK_MAG 0x8015B3C0u          /* float[7][7]: [y][x] stick magnitude */
#define G_PLAYER_MOVES 0x8021D720u       /* PlayerMoves[4] */
#define G_PLAYER_SWITCHES 0x8021D6F0u    /* u32[6]: held switches per port (players 0..3, ports 4, 5) */
#define G_PLAYER_SWITCHES_RAW 0x8021D790u /* u32[6]: second read of the port (all bits latched, or all but 0x100) */
#define G_PLAYER_REPEAT 0x8021D6E0u      /* u32[4]: G_PLAYER_SWITCHES_RAW plus the auto-repeat bits of the frame */
#define G_REPEAT_TIMER 0x8015AFD8u       /* int32[4][12]: fields the bit has been held since its last repeat */
#define G_REPEAT_STEP 0x8015B098u        /* int32[4][12]: index into G_REPEAT_DELAYS */
#define G_REPEAT_DELAYS 0x801525D4u      /* int32[]: fields to the next repeat (30, 20, 10, 6, 3, 3, ...; <= 0 ends) */
#define G_PORT_MAP 0x80152640u           /* int32[][4]: switch port of each player, row G_PORT_MAP_ROW (-1 = none) */
#define G_PORT_MAP_ROW 0x8021CCC0u       /* int32 */
#define G_SYS_SWITCHES 0x8021CCD8u       /* u32[2]: ports 4 and 5 this frame */
#define G_SYS_SWITCHES_PREV 0x8021CD08u  /* u32[2]: the previous frame */
#define G_SYS_SWITCHES_PRESSED 0x8021CD00u /* u32[2]: bits that went 0 -> 1 */
#define G_ANY_REPEAT 0x8021CCD0u         /* u32: OR of G_PLAYER_REPEAT[0..3] */
#define G_ANY_SWITCHES 0x8021CCF8u       /* u32: OR of G_PLAYER_SWITCHES[0..3] */
#define G_ANY_SWITCHES_RAW 0x8021CCF4u   /* u32: OR of G_PLAYER_SWITCHES_RAW[0..3] */
#define G_FIELDS_THIS_FRAME 0x8021CC98u /* int32: video fields of this logic frame (2 or 3) */
#define G_GAME_FLAGS 0x8021CCF0u         /* u32: the switch combinations held this frame (bit n = G_SWITCH_COMBOS[n]) */
#define G_GAME_FLAGS_RAW 0x8021CCE4u     /* u32: the same combinations of G_PLAYER_SWITCHES_RAW */
#define G_INPUT_READ_DONE 0x8021CCECu    /* int32: set to 1 by InputRead */
#define G_INPUT_FLAG_CCE0 0x8021CCE0u    /* int32: G_INPUT_FLAG_ENABLE and combination 1 held */
#define G_INPUT_FLAG_CCE8 0x8021CCE8u    /* int32: G_INPUT_FLAG_CCE0 clear and combination 0 or 1 held */
#define G_INPUT_FLAG_D1FC 0x8021D1FCu    /* u32: G_GAME_FLAGS & 2 */
#define G_INPUT_FLAG_ENABLE 0x801526C0u  /* int32 (initialised data) */
#define G_INPUT_COMBO_SEEN 0x801526C4u   /* int32: one of combinations 0..2 was held; cleared through FN_GAME_SERVICES_3F34 */
#define G_INPUT_MASK_BIT3 0x8021CBB8u    /* int32: non-zero = combination 3 is masked out [I] */
#define G_LATCH_100 0x8021D710u          /* u32[4]: 0x100 when the latched switch 0x100 of the player's port was set */

/* ---- original routines called from this module ---- */
#define FN_SWITCH_READ 0x800E7D64u       /* u32 kernel_sync_800e7d64(port, clear_mask): held | latched bits of a
                                          * port 0..6 (RAM at 0x80258120), clears the latched bits in clear_mask */
#define FN_COMBO_RESET 0x80019034u       /* void stats_screens_80019034(player): zero G_COMBO_PROGRESS[player] */
#define FN_FATAL_ERROR_MV 0x800C486Cu    /* void FatalError(const char *fmt, ...) */
#define FN_GAME_SERVICES_3F34 0x800C3F34u /* void game_services_800c3f34(void) */
#define FN_ATAN2F_MV 0x80115448u         /* float atan2f(float y, float x) (libm/gdl_libm.h) */
#define FN_SQRTF_MV 0x801170E4u          /* library sqrtf: called only when the sqrt instruction returned a NaN */

int32_t InputComboStep(int32_t player, uint32_t switches);  /* 0x80019078 */
void InputLatchSwitch100(void);                              /* 0x800192C0 (moves_800192c0) */
void InputRead(void);                                        /* 0x8001936C */
void InputBuildStickTables(void);                            /* 0x80019770 (moves_80019770) */
void InputDecodeMoves(void);                                 /* 0x80019928 */
void InputMovesReset(void);                                  /* 0x80019AA0 (moves_80019aa0) */
#endif
