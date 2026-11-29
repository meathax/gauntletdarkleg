/* Module "effects_tables" (0x80033D14 .. 0x8003A6B0, link order).
 *
 * Despite the name (link-order guess) the range holds the player's character data and what it drives:
 *   - the per-frame action routine of a player (0x80033D14, 17 KB, PlayerActionUpdate in player_action.c);
 *   - respawn placement next to another player or at the level start (0x8003812C .. 0x80038C40);
 *   - the player data files "pdata/<char>.wad" (PDAT header, SFXX effect/sound table, DAMG attack table):
 *     opening, loading, binding the SFXX names to effects, textures and sounds, and releasing them;
 *   - triggering an SFXX entry (effect, hit flash, particle system, sound, camera shake) and stepping a
 *     DAMG attack over an animation interval (missiles, attack effects with damage and motion);
 *   - two level resets of the item globals (0x8003A5B4, 0x8003A5FC).
 */
#ifndef GDL_EFFECTS_TABLES_H
#define GDL_EFFECTS_TABLES_H
#include <stddef.h>
#include <stdint.h>
#include "gdl_guest.h"
#include "gdl_structs.h"

/* ---- player data file (pdata/<char>.wad), a ResDir block ----
 * PDAT: the header; G_PLAYER_DATA[player] points at it.  Proposed for gdl_structs.h. */
typedef struct PlayerData {
    int16_t fx_count;     /* +00 [C] entries of the SFXX table (PlayerDataBind, PlayerDataUnbind) */
    uint8_t pad_02[2];
    gaddr fx;             /* +04 [C] SFXX table, PlayerFx[fx_count] (PlayerDataLoad) */
    gaddr damage;         /* +08 [C] DAMG table, PlayerDamageDef[] (PlayerDataLoad) */
    uint8_t pad_0c[0x16];
    int16_t bound;        /* +22 [C] 1 while the SFXX names are bound to effects/sounds (PlayerDataBind) */
} PlayerData;
GDL_OFFSET(PlayerData, fx, 0x04); GDL_OFFSET(PlayerData, damage, 0x08); GDL_OFFSET(PlayerData, bound, 0x22);

/* SFXX entry, 0x48 bytes: one effect, hit flash or particle system with an optional sound; entries
 * chain through next. */
typedef struct PlayerFx {
    uint32_t flags;       /* +00 [C] PFX_* */
    int32_t next;         /* +04 [C] entry triggered after this one, -1 none */
    int32_t effect;       /* +08 [C] bound: effect definition (EffectAddCustom), or texture (MBOX_FindTexture)
                           *          for flash and particle entries; -1 unbound */
    int32_t sound;        /* +0C [C] bound: sound (AudioFindSound) or, for particle entries, the node of the
                           *          tree part "<dir><sound_name>" that carries the system; -1 none */
    char name[0x10];      /* +10 [C] effect or texture name */
    char sound_name[0x10];/* +20 [C] sound or part name; empty: none */
    int16_t depth_bias;   /* +30 [C] EffectAddCustom depth bias; flash entries: repeat count */
    int16_t transparency; /* +32 [C] EffectAddCustom transparency; particle entries: scale in percent */
    float offset[3];      /* +34 [C] start offset in the player's frame (particle entries: emitter offset) */
    float duration;       /* +40 [C] effect duration; flash period (truncated); particle life */
    float rate;           /* +44 [C] flash rate; particle emission per 1/30 s */
} PlayerFx;
GDL_OFFSET(PlayerFx, sound, 0x0C); GDL_OFFSET(PlayerFx, sound_name, 0x20); GDL_OFFSET(PlayerFx, offset, 0x34);
GDL_OFFSET(PlayerFx, rate, 0x44); GDL_SIZE(PlayerFx, 0x48);

#define PFX_AT_ORIGIN    0x00000001u /* [C] ignore the caller's position: start at the offset, attached */
#define PFX_SHAKE        0x00000002u /* [C] camera shake (camera_8005ce4c) */
#define PFX_BUILD_4      0x00000004u /* [C] effect build flags 0x80880 instead of 0x800 */
#define PFX_RANDOM_SPIN  0x00000008u /* [C] attack effects get a random spin vector */
#define PFX_FLOOR        0x00000010u /* [C] effect flag 0x200000 / snap the attack effect to the floor */
#define PFX_LEVEL_EVENT  0x00000020u /* [C] ItemLevelEvent */
#define PFX_WORLD_XFORM  0x00000040u /* [C] EffectSetTransform with the player's rotation at the position */
#define PFX_NODE_XFORM   0x00000080u /* [C] EffectSetTransform at the player node (+0x60) */
#define PFX_FLASH        0x00000100u /* [C] hit flash (FlashStateInit), no effect */
#define PFX_NO_EFFECT    0x00000200u /* [C] sound and side effects only */
#define PFX_HIDE_MODEL   0x00000400u /* [C] hide the player model (not in game mode 2) */
#define PFX_PARENT_UP    0x00000800u /* [C] attach to the parent of the player node */
#define PFX_BUILD_1000   0x00001000u /* [C] build flag 0x800000 */
#define PFX_TARGET       0x00002000u /* [C] act on G_FX_TARGET instead of the player when it is set */
#define PFX_BUILD_4000   0x00004000u /* [C] build flags: 0x800 replaced by 0x2000 */
#define PFX_EFFECT_8000  0x00008000u /* [C] effect flag 0x10000 */
#define PFX_EFFECT_10000 0x00010000u /* [C] effect flag 0x400000 */
#define PFX_TRAIL        0x00020000u /* [C] collision_80074dfc: a trail in the player's colour */
#define PFX_ON_EFFECT    0x00040000u /* [C] attach to the effect passed by the caller */
#define PFX_PSYS_MASK    0x0F000000u /* [C] particle-system kind (0x1000000, 0x2000000); 0 = effect */

/* DAMG entry, 0x58 bytes: an attack of the player, active over an interval of animation frames. */
typedef struct PlayerDamageDef {
    uint16_t type;        /* +00 [C] 0, 5: nothing; 2: effect along the facing; 10: missiles; others: effect */
    uint16_t flags;       /* +02 [C] PDMG_* */
    uint32_t mode;        /* +04 [C] Effect.mode; 0x20000 also sets effect flag 0x20000 */
    float radius;         /* +08 [C] EffectSetMotion radius */
    float area;           /* +0C [C] Effect.param_a4 */
    uint8_t pad_10[4];
    float count;          /* +14 [C] Effect.size_rate; type 10: missiles per unit (fan) or the frame period */
    float delay;          /* +18 [C] > 0: Effect.word_5c = G_ANIM_TIME + delay */
    float spin_rate;      /* +1C [C] EffectSetSpin rate */
    float angle_y;        /* +20 [C] rotation about y (effect node, velocity, missile fan) */
    float gravity;        /* +24 [C] Effect.gravity */
    float angle_x;        /* +28 [C] tilt (MatRotateX of the node; VecTilt of the velocity with PDMG_TILT) */
    float offset[3];      /* +2C [C] start offset; type 10: scale of the missile direction (y: the y value) */
    float damage;         /* +38 [C] Effect.param_98; negative: the effect does no damage (sound only) */
    float speed_min;      /* +3C [C] > 0: the effect moves */
    float speed_max;      /* +40 [C] speed = min + (max - min) / 2 */
    float lifetime;       /* +44 [C] EffectSetMotion lifetime; type 10: factor of the missile lifetime */
    int16_t fx;           /* +48 [C] SFXX entry started */
    int16_t sound;        /* +4A [C] SFXX entry whose effect/sound become the impact sounds, -1 none */
    int16_t spin;         /* +4C [C] SFXX entry of the spin effect, -1 none */
    int16_t next;         /* +4E [C] DAMG entry stepped after this one, -1 none */
    int16_t first;        /* +50 [C] first animation frame */
    int16_t last;         /* +52 [C] last animation frame, negative: only the first */
    int16_t missile;      /* +54 [C] missiles_8008b014 event at frame 1, -1 none */
    uint8_t pad_56[2];
} PlayerDamageDef;
GDL_OFFSET(PlayerDamageDef, mode, 0x04); GDL_OFFSET(PlayerDamageDef, count, 0x14); GDL_OFFSET(PlayerDamageDef, offset, 0x2C);
GDL_OFFSET(PlayerDamageDef, lifetime, 0x44); GDL_OFFSET(PlayerDamageDef, next, 0x4E); GDL_OFFSET(PlayerDamageDef, missile, 0x54);
GDL_SIZE(PlayerDamageDef, 0x58);

#define PDMG_OWN_DIR     0x0004u /* [C] velocity = the player's facing (+0x28), not PlayerAimVector */
#define PDMG_TILT        0x0008u /* [C] type 2: tilt the velocity by angle_x */
#define PDMG_RUMBLE_S    0x0010u /* [C] game_debug_8007a184 -0.4 and brightness 2 at the start */
#define PDMG_RUMBLE_M    0x0020u /* [C] ... -0.6 */
#define PDMG_NO_BIT4     0x0040u /* [C] drop effect flag 0x4 */
#define PDMG_ONE_FRAME   0x0080u /* [C] active on the first frame only */
#define PDMG_RAMP        0x0100u /* [C] type 10: the fan angle ramps over the interval */
#define PDMG_RAMP_DOWN   0x0200u /* [C] ... from the full angle down */
#define PDMG_WEAPON_NODE 0x0400u /* [C] show the node at +0x638 while active */
#define PDMG_SPIN_8000   0x0800u /* [C] effect flag 0x8000 with the spin */
#define PDMG_NO_TRAIL    0x1000u /* [C] type 10: free the trail polygon of each missile */
#define PDMG_RUMBLE_L    0x2000u /* [C] ... -0.8 */

/* ---- player record fields not in Player (game/player.h); byte offsets ---- */
#define PL_MATRIX      0x010u /* float[12] [C] rotation (+0x10) and position (+0x34): the player's frame */
#define PL_ATREE_ROOT  0x05Cu /* gaddr [C] AtreeNode searched by AtreeNodeFindByObject */
#define PL_ANGLES      0x0A4u /* float[3] [C] copied from the other player on respawn; +0xA8 the heading */
#define PL_POS_ALT     0x0BCu /* float[3] [C] position used instead of +0x34 while +0x8FE has 0x20 */
#define PL_POWER_FLAGS 0x0F4u /* uint32 [C] 0x100000: missiles use a charge (PlayerPowerUse 5) */
#define PL_SPAWN_224   0x224u /* int32 [C] cleared by PlayerRespawnPlace */
#define PL_ACTION      0x228u /* int32 [C] current action (0x62 ...) */
#define PL_ACTION_NEXT 0x22Cu /* int32 [C] next action */
#define PL_DIR_NAME    0x618u /* char[] [C] prefix of the tree part names ("%s%s") */
#define PL_WEAPON_NODE 0x638u /* gaddr [C] node shown while a PDMG_WEAPON_NODE attack is active */
#define PL_MODEL_SLOT  0x74Cu /* int32 [C] model searched by MBOX_FindObject */
#define PL_RAGE_HOLD   0x894u /* float [C] subtracted from rage (+0x75C) when an attack starts */
#define PL_RADIUS      0x7E0u /* float [C] body radius */
#define PL_HEIGHT_7E4  0x7E4u /* float [C] second size argument of the creature probes */
#define PL_LIFT_7D8    0x7D8u /* float [C] added to the spawn height before the move trace */
#define PL_FLOOR_Y     0x840u /* float [C] floor height under the player */
#define PL_AIM_Y       0x848u /* float [C] vertical aim component */
#define PL_SURFACE_FLAGS 0x84Cu /* uint32 [C] flags (+0x10) of the surface under the player; 0x8: aim clamp; 0x38: steps allowed */
#define PL_SURFACE     0x850u /* gaddr [C] surface under the player (Player.target) */
#define PL_FLAGS_8FE   0x8FEu /* uint16 [C] 0x20: use PL_POS_ALT; 0x1000: action 0x62 seen */

#define PLR(p, T, off) (*(T *)((uint8_t *)(p) + (off)))

/* ---- globals ---- */
#define G_PDATA_PATH     0x8015B8A0u /* char[0x20] [C] "pdata" file name built by PlayerDataOpen/Load ("%s.wad"); also "%s%s" */
#define G_PDATA_CHAR     0x8015B8C0u /* int32[4] [C] character loaded in each player's buffer, -1 none */
#define G_PDATA_BUFFERS  0x80226C20u /* gaddr[4] [C] one buffer per player, G_PDATA_SIZE bytes */
#define G_PDATA_SIZE     0x80154040u /* int32 [C] largest pdata file */
#define G_FX_TARGET      0x8015B898u /* gaddr [C] record that PFX_TARGET entries act on (PlayerDamageStep argument) */
#define G_PLAYER_DATA_T  0x80226C30u /* gaddr[4] [C] = G_PLAYER_DATA (player.h): PlayerData of each player */
#define G_PLAYER_FILES_T 0x80220AB0u /* = G_PLAYER_FILES (player.h), stride 0x3C: +0x0C model, +0x24 effects model,
                                      * +0x38 effects animation file */
#define G_PLAYERS    0x8021E3F0u /* Player[4] */
#define G_RESPAWN_PROBE  0x80226BE0u /* CollProbeVertical result of PlayerRespawnPlace: +0x28 floor y, +0x34 surface */
#define G_RESPAWN_OFFSETS 0x801287C4u /* float[4][2] [C] (x, z) of each player around the other one */
#define G_RESPAWN_RING   0x801287E4u /* float[16][2] [C] (x, z) candidate offsets around a player / the start */
#define G_SCR_LIMIT_LEFT   0x8021CECCu /* int32 [C] screen limits of the spawn check (g_scrLimitLeft) */
#define G_SCR_LIMIT_RIGHT  0x8021CF38u /* int32 [C] */
#define G_SCR_LIMIT_TOP    0x8021CF28u /* int32 [C] */
#define G_SCR_LIMIT_BOTTOM 0x8021CF14u /* int32 [C] */
#define G_CAMERA_CEFC_T    0x8021CEFCu /* int32 (= G_CAMERA_CEFC): non-zero skips the screen check */
#define G_BOSS_CAM_ACTIVE 0x80157168u /* u32 [C]: boss camera initialised (0 = BossCamUpdate initialises it, then 1; cleared by BossFightStart and before a level); non-zero also turns the screen-edge limiter off and lets the boss camera decide whether cameras update (was G_BOSS_CAM_ACTIVE / G_BOSS_CAM_ACTIVE) */
#define G_CAMERA_FREEZE_T  0x8021CF40u /* int32 (= G_CAMERA_FREEZE) */
#define G_TRANSMITTER_A_T  0x8021CD9Cu /* gaddr (= G_TRANSMITTER_A): +0x14 its heading */
#define G_LOCATOR7_ANGLE_T 0x8021CD18u /* float (= G_LOCATOR7_ANGLE) */
#define G_LOCATOR7_POS_A_T 0x80220A60u /* float[3] (= G_LOCATOR7_POS_A) */
#define G_LOCATOR7_POS_B_T 0x80220BA0u /* float[3] (= G_LOCATOR7_POS_B) */
#define G_FLOOR_HIT_T      0x8022FEF4u /* gaddr (= G_FLOOR_HIT): surface of the last CollFloorHeight */
#define G_FLOOR_DEFAULT_Y_T 0x8021CE60u /* float (= G_FLOOR_DEFAULT_Y) */
#define G_GAME_STATE_T     0x8021CC00u /* int32 (= G_GAME_STATE); 0x400B: the respawn keeps the start heading */
#define G_GAME_MODE_T      0x8021D494u /* int32 (= G_GAME_MODE) */
#define G_GAME_FLAGS_T     0x8021CCF0u /* uint32 (= G_GAME_FLAGS): bit 1 starts collision arcs */
#define G_LEVEL_MODE_T     0x8021CE90u /* int32 (= G_LEVEL_MODE): negative: no respawn */
#define G_CREATURES      0x80220BB0u /* creature records, stride 0x368 */
#define G_ANIM_TIME_T      0x8021CF4Cu /* float (= G_ANIM_TIME) */
#define G_EFFECTS        0x8022D610u /* Effect[48] */
#define G_MAT_IDENTITY_T   0x80158D60u /* float[12] identity */
#define G_TRAIL_TEXTURE    0x8021D0FCu /* int32 [I] texture of the PFX_TRAIL polygon */
#define T_PLAYER_COLOURS   0x80156F50u /* uint32[4] [C] ARGB colour of each player (0xFFFF00, 0xFF, 0xFF0000, 0xFF00) */
#define G_MISSILE_IDS      0x80235350u /* int32[] [C] effects started by the last missiles_8008c1a4 */
#define G_MB_LAYER_WORLD_T 0x8021D194u /* gaddr (= G_MB_LAYER_WORLD) */

/* item globals reset by ItemTreesReset / ItemsLevelReset (names of game/items.h) */
#define G_ITEMS_TREE_COMMON_T 0x8021CD7Cu
#define G_ITEMS_TEXMOD_COMMON_T 0x8021CD94u
#define G_ITEMS_TREE_LEVEL_T  0x8021CD78u
#define G_ITEMS_TEXMOD_LEVEL_T 0x8021CD68u
#define G_WEAPONS_TREE_T      0x8021CD90u
#define G_WEAPONS_TEXMOD_T    0x8021CD50u
#define G_POWERUPS_TREE_T     0x8021CD48u
#define G_POWERUPS_TEXMOD_T   0x8021CDB0u
#define G_ITEM_ROOT_NODE_T    0x8021CD5Cu
#define G_ITEMS             0x8021CDA8u
#define G_ITEM_COUNT_T        0x8021CDA0u
#define G_ITEM_CAPACITY_T     0x8021CDA4u
#define G_ITEM_SEARCH_T       0x8021CD84u
#define G_WOBJ_COUNT_T        0x8021CD60u
#define G_ITEMS_CD70          0x8021CD70u /* int32 [I] cleared with the item tables */
#define G_ITEMS_C488          0x8015C488u /* int32 [I] cleared with the item tables */
#define G_EXIT_POS_T          0x80229450u /* float[3] */
#define G_EXIT_ITEM_T         0x8021CDACu
#define G_ITEM_SEED_T         0x8021CD64u
#define G_LEVEL_EVENT_COUNT_T 0x8021CD6Cu
#define G_LEVEL_EVENT_SEEN_T  0x8021CD88u

/* ---- strings ---- */
#define STR_PDATA_WAD   0x80128888u /* "%s.wad" */
#define STR_PDATA_DIR   0x80128890u /* "pdata" */
#define STR_NO_PDATA    0x80128898u /* "No player data file: %s" */
#define STR_PART_FMT    0x801288B0u /* "%s%s" */
#define STR_NO_PSYS     0x801288B8u /* "Unable to generate psys" */
#define STR_NO_START    0x80128864u /* "Can't find start near other player" */
#define STR_CHAR_DIRS_T 0x801270A8u /* char[16][4] "war", "val", ... */

/* ---- original routines still called as guest code ---- */
#define FN_SPRINTF_T     0x8011BA20u /* sprintf */
#define FN_FILE_EXISTS_T 0x800C52A4u /* FileExists(dir, name) */
#define FN_FILE_SIZE_T   0x800C5354u /* FileSize(dir, name) */
#define FN_DEBUG_PRINTF_T 0x800C4784u /* DebugPrintf(fmt, ...) */
#define FN_FATAL_ERROR_T 0x800C486Cu /* FatalError(fmt, ...) */
#define FN_MEM_ALLOC_T   0x800C54A0u /* game_services_800c54a0(size): block from the level heap */
#define FN_FILE_LOAD_T   0x800C4F8Cu /* game_services_800c4f8c(dir, name, size, buffer) */
#define FN_AUDIO_FIND_SOUND_T 0x80044934u /* AudioFindSound(name, 0, 1) */
#define FN_PSYS_CREATE   0x800BCBD0u /* mb_psys_800bcbd0(matrix, parent, 0, 1): particle system or 0 */
#define FN_PSYS_RATES    0x800BC36Cu /* mb_psys_800bc36c(psys, a, b) */
#define FN_PSYS_TEXTURE  0x800BC870u /* mb_psys_800bc870(psys, texture) */
#define FN_PSYS_SPEEDS   0x800BC52Cu /* mb_psys_800bc52c(psys, a, b, c, d) */
#define FN_PSYS_LIFE     0x800BC1ECu /* mb_psys_800bc1ec(psys, life, b) */
#define FN_PSYS_SCALE    0x800BC5ECu /* mb_psys_800bc5ec(psys, scale) */
#define FN_TRAIL_ADD     0x80074DFCu /* collision_80074dfc(id, texture, colour, 0x40, width, b) */
#define FN_FX_SOUND      0x8004BE34u /* game_sound_8004be34(sound, 0xE0, position) */
#define FN_RUMBLE        0x8007A184u /* game_debug_8007a184(time, strength) */
#define FN_MISSILE_EVENT 0x8008B014u /* missiles_8008b014(event, player, position) */
#define FN_MISSILES_FIRE 0x8008C1A4u /* missiles_8008c1a4(player, dir, a, b, flags, 0): effects started */
#define FN_POWER_USE_T   0x8001A8DCu /* PlayerPowerUse(player, kind, flag, amount) */
#define FN_COLLISION_ARC 0x80075E00u /* collision_Colarc_5e00(id) */
#define FN_WORLD_MATRIX  0x8004E608u /* world_8004e608(node, a, b) */
#define FN_CREATURE_PROBE 0x800322BCu /* enemy_800322bc(player, from, to, out, radius, height, 1) */
#define FN_CREATURE_FIND 0x80032004u /* enemy_80032004(player, from, to, out, radius, height): creature or -1 */
#define FN_HELD_PROBE    0x800416B8u /* item_effects_800416b8(from, to, 0, radius, 0) */
#define FN_HELD_CHECK    0x800426BCu /* item_effects_Flameh_26bc(player, item) */
#define FN_CREATURE_PUSH 0x80027220u /* enemy_80027220(creature, 10000, -2, 0, 0, 0, 1) */
#define FN_READ_CP0_T    0x80010FBCu /* ReadCp0Count() */

/* ---- functions ---- */
void PlayerAction62Once(gaddr player);                                                    /* 0x800380E0 */
int32_t PlayerSpawnFloorCheck(gaddr pos, float size);                                      /* 0x8003812C */
int32_t PlayerSpawnTryAt(gaddr other, gaddr self, gaddr pos, gaddr out, gaddr creature_out, int32_t check_floor); /* 0x800381B0 */
void PlayerRespawnPlace(int32_t player);                                                   /* 0x800384B8 */
void PlayerDataOpen(void);                                                                 /* 0x80038C44 */
void PlayerDataBind(int32_t player);                                                       /* 0x80038D50 */
void PlayerDataLoad(int32_t player, int32_t character, int32_t bind);                      /* 0x80038DD8 */
void PlayerDataUnbind(int32_t player);                                                     /* 0x80038F78 */
void PlayerFxResolve(gaddr player, PlayerFx *fx, gaddr file);                              /* 0x80038FBC */
void PlayerFxResolveAll(gaddr player, gaddr fx, int32_t count, gaddr file);                /* 0x80039144 */
void PlayerFxFreeAll(gaddr fx, int32_t count);                                             /* 0x800391E0 */
int32_t EffectSequence(int32_t id);                                                        /* 0x8003926C */
void PlayerFxFlash(gaddr player, const PlayerFx *fx);                                      /* 0x800392A0 */
void PlayerFxPsys(gaddr player, const PlayerFx *fx, int32_t effect);                       /* 0x800392DC */
int32_t PlayerFxStart(gaddr player, const PlayerFx *fx, gaddr pos, int32_t local, uint32_t flags, int32_t effect); /* 0x800394C0 */
int32_t PlayerFxTrigger(gaddr player, int32_t index, gaddr pos, int32_t local, int32_t effect); /* 0x80039758 */
void PlayerAimVector(gaddr player, float scale, float *out);                               /* 0x800399C4 */
int32_t PlayerDamageFx(gaddr player, gaddr damage, int32_t local, gaddr extra);            /* 0x80039A54 */
void PlayerDamageStep(gaddr player, int32_t index, float t0, float t1, gaddr target, gaddr extra); /* 0x80039FE0 */
void ItemTreesReset(void);                                                                 /* 0x8003A5B4 */
void ItemsLevelReset(void);                                                                /* 0x8003A5FC */

#endif
