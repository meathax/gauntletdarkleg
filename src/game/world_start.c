/* Module world (0x8004CE88 .. 0x800527F4), level start part (wave 1c): the start of a level's world load
 * (WorldLoadStart), its state machine (LoadGauntWorld), the level's start-up (WorldLevelInit), the per-frame world
 * update (WorldFrameUpdate) and the load of the map screen (MapScreenLoad).  See world.h. */
#include "gdl_fp.h"
#include "game/world.h"
#include "engine/mb_tree.h"
#include "engine/mb_assets.h"
#include "libc/gdl_libc.h"

#define I32(a) GVAR(int32_t, a)
#define U32(a) GVAR(uint32_t, a)
#define F32(a) GVAR(float, a)
#define U8(a) GVAR(uint8_t, a)

/* C routines of other modules (their headers redefine macros of this one; declared here) */
int32_t PlayerStateCode(int32_t index);                     /* 0x80021F94 (player.h) */
float RandFloat(float range);                               /* 0x800C7DEC (gdl_math.h) */

/* bridged call (all arguments in registers; a frame must be active) */
static uint32_t bridge(gaddr fn, uint32_t a0, uint32_t a1, uint32_t a2, uint32_t a3)
{
    return gdl_call_i4(fn, a0, a1, a2, a3);
}

/* the world-data files of the table entries 0x1E .. 0x28 (boss realms), by entry id */
static const uint32_t boss_wad[11] = { STR_WS_DRAGON, STR_WS_CHIMERA, STR_WS_DJINN, STR_WS_DRIDER, STR_WS_PBOSS,
                                       STR_WS_YETI, STR_WS_WRAITH, STR_WS_LICH, STR_WS_SKORNE1, STR_WS_SKORNE2,
                                       STR_WS_GARM };

/* 0x80050C38: start loading the world of level `code`.  A negative code loads nothing (the file sizes are cleared,
 * G_LOAD_STEP becomes -1, returns -1).  Otherwise: the level's world data (WorldDataLoad), the realm and level
 * index copies, the level path, the sizes of the world files (WorldFilesSize: the return value), the table of enemy
 * types (WorldTypesBuild), the generators' animation file when the level needs it, then for each of the six table
 * entries the heap bytes it takes: the boss entries (0x1E..0x28) load their critter file, the others reserve the
 * enemy's files (the heap bytes used go to G_WORLD_REPORT_ENEMIES); then the critter types, the item trees, the
 * weapons and powerups files (only the weapons file unless the game is an attract), the models save. */
int32_t WorldLoadStart(int32_t code)
{
    GDL_SAVED_OWN(0x40FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 fp (saved_width_own.py) */
    int32_t result, i;
    gdl_guest_frame(0x38);
    U32(G_LOAD_CP0) = bridge(FN_WS_READ_COUNT, 0, 0, 0, 0);
    if (code < 0) {
        bridge(FN_WS_FILES_SIZE, 0, 0, 0, 0);
        I32(G_LOAD_STEP) = -1;
        gdl_guest_frame_release();
        return -1;
    }
    bridge(FN_WS_DATA_LOAD, (uint32_t)code, 0, 0, 0);
    U32(G_REALM_ID_COPY) = U32(G_REALM_ID);
    U32(G_LEVEL_INDEX_COPY) = U32(G_LEVEL_INDEX);
    bridge(FN_WS_LEVEL_PATH, G_LEVEL_PATH, 0, 0, 0);
    I32(G_LOAD_STEP) = 0;
    U32(G_WORLD_REPORT_OTHER) = U32(G_HEAP_USED);
    result = (int32_t)bridge(FN_WS_FILES_SIZE, G_LEVEL_PATH, 0, 0, 0);
    bridge(FN_WS_TYPES_BUILD, 0, 0, 0, 0);
    if (I32(G_WORLD_LIMITED) < 2 && ((U32(G_OPT_D790) & 0x100) != 0 || I32(G_LEVEL_DEFAULT_ID) < 0) &&
        I32(G_GEN_ANIM) < 0)
        I32(G_GEN_ANIM) = (int32_t)bridge(FN_ATREE_FILE_LOAD, STR_WS_GENERATORS, 0, 0, 0xFFFFFFFFu);
    for (i = 0; i < 6; i++) {
        gaddr ids = G_WORLD_NAME_IDS + 4 * (uint32_t)i;
        gaddr used = G_WORLD_REPORT_ENEMIES + 4 * (uint32_t)i;
        int32_t id = I32(ids);
        int32_t done = 1;
        I32(used) = 0;
        if ((uint32_t)(id - 0x1E) < 0xBu) {
            bridge(FN_WS_CRITTER_FILE_LOAD, STR_WS_CRITTERS, boss_wad[id - 0x1E], 0, 0);
        } else {
            done = 0;
            if (id >= 0) {
                I32(used) = (int32_t)bridge(FN_HEAP_FREE, 0, 0, 0, 0);
                bridge(FN_WS_ENEMY_RESERVE, (uint32_t)id, U32(G_WORLD_NAME_TYPES + 4 * (uint32_t)i), 0, 0);
                I32(used) = I32(used) - (int32_t)bridge(FN_HEAP_FREE, 0, 0, 0, 0);
            }
        }
        if (done)
            I32(ids) = -1;
    }
    bridge(FN_WS_CRITTER_TYPES_INIT, 0, 0, 0, 0);
    I32(G_LOAD_ENEMY) = 0;
    bridge(FN_WS_ITEM_TREES_RESET, 0, 0, 0, 0);
    I32(G_WORLD_REPORT_WEAPONS) = (int32_t)bridge(FN_HEAP_FREE, 0, 0, 0, 0);
    if ((I32(G_GAME_STATE) & 0x8000) == 0) {
        I32(G_WEAPONS_FILE) = (int32_t)bridge(FN_WS_ANIM_RESERVE, STR_WS_WEAPONS, G_WEAPONS_BUF, 0, 0);
    } else {
        I32(G_WEAPONS_FILE) = -1;
        I32(G_WEAPONS_BUF) = 0;
    }
    I32(G_POWERUPS_FILE) = (int32_t)bridge(FN_WS_ANIM_RESERVE, U32(G_REALM_POWERUPS), G_POWERUPS_BUF, 0, 0);
    I32(G_WORLD_REPORT_WEAPONS) = I32(G_WORLD_REPORT_WEAPONS) - (int32_t)bridge(FN_HEAP_FREE, 0, 0, 0, 0);
    bridge(FN_WS_MODELS_SAVE, 0, 0, 0, 0);
    gdl_guest_frame_release();
    return result;
}

/* 0x800518E4: load the map screen between levels.  `count` is the number of fields the screen lasts, `flag` non-zero
 * for the screen of a finished realm (no per-level map).  Stops the sound, shows the static screen, sets the HUD
 * panel of each player (the rune panel for the players in the game, 1 in the map of the level, 2 when the game
 * was in state 0x4011), starts the world load of the current level code and builds the screen: the map textures
 * "maps/level<name>" with the animation file and four "map_<name>_<n>" blits, or the TRANSITION_SCREEN blit when
 * there is no map; the glow blit "map_<name>glow" at the level's glow position (record +0x58) and the cleared dash
 * blits.  Returns the world load's result. */
int32_t MapScreenLoad(int32_t count, int32_t flag)
{
    GDL_SAVED_OWN(0x40FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 fp (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(0x48);
    int32_t old_state, level_code, result, i;
    gaddr rec, info, pos;
    U32(frame + 0x48) = (uint32_t)count;
    U32(frame + 0x4C) = (uint32_t)flag;
    bridge(FN_WS_AUDIO_PING, 0, 0, 0, 0);
    bridge(FN_WS_MAP_MUSIC, 0, 0, 0, 0);
    old_state = I32(G_GAME_STATE);
    I32(G_GAME_STATE) = 0x400E;
    level_code = I32(G_LEVEL_CODE);
    bridge(FN_WS_SHOW_STATIC, 0xFFFFFFFEu, 1, 0xFFFFFFFFu, 0);
    rec = G_PLAYERS;
    for (i = 0; i < 4; i++) {
        int32_t code;
        int32_t state = I32(rec + 0xC8);
        if (state == 1 || state == 7 || state == 5) {
            bridge(FN_WS_PLAYER_MODELS_LOAD, (uint32_t)i, rec, 0xFFFFFFFFu, U32(rec + 0xD0));
            code = old_state == 0x4011 ? 2 : 1;
        } else {
            code = PlayerStateCode(i);
        }
        bridge(FN_BK_RUNESTONE, (uint32_t)i, (uint32_t)code, 0, 0);
        rec += PLAYER_SIZE;
    }
    result = (int32_t)bridge(FN_WORLD_LOAD_START, (uint32_t)level_code, 0, 0, 0);
    if (flag == 0 && U32(U32(G_LEVEL_INFO) + 0x58) != 0) {
        bridge(FN_SPRINTF, G_MAP_NAME_BUF, STR_MAP_LEVEL, U32(G_LEVEL_INFO) + 8, 0);
        I32(G_MAP_MODEL) = (int32_t)bridge(FN_ATREE_FILE_LOAD, G_MAP_NAME_BUF, 0, 0, 0xFFFFFFFFu);
        for (i = 0; i < 4; i++) {
            gaddr entry = STR_MAP_POSITIONS + 8 * (uint32_t)i;
            gaddr blit;
            bridge(FN_SPRINTF, G_MAP_NAME_BUF, STR_MAP_TILE, U32(G_LEVEL_INFO) + 8, (uint32_t)i);
            blit = MBAddBlitByName(G_MAP_NAME_BUF, (int16_t)U32(entry), I32(entry + 4));
            U32(G_RUNE_BLITS + 4 * (uint32_t)i) = blit;
            F32(blit + 0x10) = gdl_bits_float(0x477E0B00u);
        }
    } else {
        gaddr tex = (gaddr)MBOX_FindTextureQuiet(STR_MAP_TRANSITION, 0);
        gaddr blit = MBAddBlit(0, tex, 0, 0x180, 0x200, 0x140);
        U32(G_RUNE_BLITS) = blit;
        F32(blit + 0x10) = gdl_bits_float(0x477E0B00u);
        U32(G_RUNE_BLITS + 0xC) = 0;
        U32(G_RUNE_BLITS + 8) = 0;
        U32(G_RUNE_BLITS + 4) = 0;
    }
    U32(G_MAP_GLOW) = 0;
    U32(G_MAP_COUNT) = (uint32_t)U32(frame + 0x48);
    U32(G_MAP_TIME) = 0;
    I32(G_MAP_DELAY) = 2;
    I32(G_MAP_LOADED) = 0;
    I32(G_MAP_GLOW_STEP) = -0x19;
    info = U32(G_LEVEL_INFO);
    pos = flag != 0 ? 0 : U32(info + 0x58);
    if (flag == 0 && pos != 0 && 0.0f <= F32(pos)) {
        gaddr blit;
        bridge(FN_SPRINTF, G_MAP_NAME_BUF, STR_MAP_GLOW_NAME, info + 8, 0);
        gdl_strcat(GPTR(char, G_MAP_NAME_BUF), GPTR(const char, STR_MAP_GLOW));
        blit = MBAddBlitByName(G_MAP_NAME_BUF, (int16_t)(int32_t)F32(pos), 0x17F - (int32_t)F32(pos + 4));
        U32(G_MAP_GLOW) = blit;
        if (blit != 0)
            U8(blit + 4) = 1;
        U8(U32(G_MAP_GLOW) + 5) = 0xFF;
        F32(U32(G_MAP_GLOW) + 0x10) = gdl_bits_float(0x447A0000u);
    }
    for (i = 7; i >= 0; i--)
        U32(G_MAP_BLITS + 4 * (uint32_t)i) = 0;
    if (flag == 0)
        bridge(FN_WS_GAME_SOUND_8880, 0, 0, 0, 0);
    gdl_guest_frame_release();
    return result;
}

/* bridged call with two stack argument words (a frame must be active) */
static uint32_t bridge6(gaddr fn, uint32_t a0, uint32_t a1, uint32_t a2, uint32_t a3, uint32_t s0, uint32_t s1)
{
    gdl_guest_regs r = { { a0, a1, a2, a3 } };
    r.stack[0] = s0;
    r.stack[1] = s1;
    r.stack_words = 2;
    gdl_guest_call(fn, &r);
    return r.v0;
}

/* a debug text line at (0x30, 0x22); `arg` is the one conversion of the text, if it has one */
static void load_text(gaddr str, uint32_t arg)
{
    bridge(FN_DEBUG_LINE, 0x30, 0x22, str, arg);
}

/* start streaming the animation file "anim.rom" of directory `dir` into `dest` (at most 0x2000 bytes at a time) */
static void anim_stream(gaddr dir, gaddr dest)
{
    int32_t size = (int32_t)bridge(FN_FILE_SIZE, dir, STR_LGW_ANIM_ROM, 0, 0);
    uint32_t chunk = size < 0x2001 ? (uint32_t)size : 0x2000u;
    U32(G_LOAD_STREAM) = bridge6(FN_FILE_STREAM_START, dir, STR_LGW_ANIM_ROM, 0, chunk, dest, FN_WORLD_LOAD_STREAM_CB);
}

/* the text of the load of a background model: state of its record 0, 1 model, 2, 3 textures, 4, 5 light map */
static void model_text_start(void)
{
    int32_t index = I32(G_MB_BG_MODEL);
    if (index >= 0) {
        uint32_t k = U32(G_MB_BG_LOAD + (uint32_t)index * 0x18u + 0xC);
        if (k < 6u)
            load_text(k < 2 ? STR_LGW_MODEL : k < 4 ? STR_LGW_TEXTURES : STR_LGW_LIGHTMAP, 0);
    }
}

/* the same for the weapons / powerups models: signed state, 0, 1 model, 2, 3 textures, anything else no text */
static void item_model_text(gaddr model_text, gaddr textures_text)
{
    int32_t index = I32(G_MB_BG_MODEL);
    if (index >= 0) {
        int32_t k = I32(G_MB_BG_LOAD + (uint32_t)index * 0x18u + 0xC);
        if (k >= 0) {
            if (k < 2)
                load_text(model_text, 0);
            else if (k < 4)
                load_text(textures_text, 0);
        }
    }
}

/* 0x80051000: one step of the load of a level's world; the level start calls it until it returns 1.  G_LOAD_STEP is
 * the state: 0 start the model load, 1 wait for it, 2 the world files, 3 / 4 the animation file, 10 .. 0xE the
 * creature entries of the level (model, animation file, tree), 0x14 / 0x15 the critter files, 0x1E .. 0x22 the
 * weapons model and animation file, 0x28 .. 0x2C the realm's powerups model and animation file, 0x2C / 100 the
 * finish.  A step that makes progress resets the time check (G_LOAD_CP0), one that only changes the state does
 * not.  A step longer than 7.5 s (15 * the clock rate / 2 ticks) is reported through FatalError.  Returns 0
 * until the load is done, then -1 is stored and 1 returned (a negative state also returns 1). */
int32_t LoadGauntWorld(void)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(0x128);
    gaddr buf = frame + 0x18;
    int32_t state = I32(G_LOAD_STEP);
    int32_t result = 0;
    int refresh = 0;
    uint32_t now;

    if (state < 0) {
        gdl_guest_frame_release();
        return 1;
    }
    now = bridge(FN_WS_READ_COUNT, 0, 0, 0, 0);
    if ((uint32_t)I32(G_CPU_HZ) * 15u < (now - U32(G_LOAD_CP0)) * 2u)
        bridge(FN_FATAL_ERROR, STR_LGW_TIMEOUT, (uint32_t)I32(G_LOAD_STEP), 0, 0);
    switch (I32(G_LOAD_STEP)) {
    case 0:
        bridge(FN_WS_MODEL_LOAD_START, G_LEVEL_PATH, 0, 0, 0);
        I32(G_LOAD_STEP) = 1;
        break;
    case 1:
        model_text_start();
        if (bridge(FN_WS_MODEL_LOAD_DONE, 0, 0, 0, 0) != 0) {
            I32(G_LOAD_STEP) = 2;
            refresh = 1;
        }
        break;
    case 2:
        load_text(STR_LGW_WORLD, 0);
        if (bridge(FN_WS_FILES_STREAM_STEP, 0, 0, 0, 0) != 0) {
            I32(G_LOAD_STEP) = 3;
            refresh = 1;
        }
        break;
    case 3:
        if (bridge(FN_WS_ANIM_STREAM_START, G_LEVEL_PATH, 0, 0, 0) != 0)
            I32(G_LOAD_STEP) = 4;
        else
            I32(G_LOAD_STEP) = 5;
        break;
    case 4:
        load_text(STR_LGW_ANIM, 0);
        if (bridge(FN_WS_ANIM_STREAM_DONE, 0, 0, 0, 0) != 0) {
            I32(G_LOAD_STEP) = 5;
            refresh = 1;
        }
        break;
    case 5:
        I32(G_LOAD_STEP) = 10;
        /* fall through */
    case 10: {
        uint32_t id = U32(G_WORLD_NAME_IDS + 4 * U32(G_LOAD_ENEMY));
        if ((int32_t)id < 0) {
            I32(G_LOAD_STEP) = 0xE;
            break;
        }
        bridge(FN_WS_ENEMY_DIR, buf, id, U32(G_WORLD_NAME_TYPES + 4 * U32(G_LOAD_ENEMY)), 0);
        bridge(FN_WS_BG_MODEL_START, buf, U32(G_ENEMY_MODEL_SETS + 4 * id), 0, 0);
        I32(G_LOAD_STEP) = 0xB;
        break;
    }
    case 0xB:
        load_text(STR_LGW_ENEMY_MODEL, U32(G_LOAD_ENEMY));
        if (bridge(FN_WS_BG_MODEL_DONE, 0, 0, 0, 0) != 0) {
            I32(G_LOAD_STEP) = 0xC;
            refresh = 1;
        }
        break;
    case 0xC: {
        uint32_t id = U32(G_WORLD_NAME_IDS + 4 * U32(G_LOAD_ENEMY));
        gaddr file = G_ENEMY_ANIM_FILES + 4 * id;
        if (U32(file) == 0) {
            I32(G_LOAD_STEP) = 0xE;
            break;
        }
        bridge(FN_WS_ENEMY_DIR, buf, id, U32(G_WORLD_NAME_TYPES + 4 * U32(G_LOAD_ENEMY)), 0);
        anim_stream(buf, U32(file));
        I32(G_LOAD_STEP) = 0xD;
        break;
    }
    case 0xD: {
        gaddr stream;
        uint32_t id;
        load_text(STR_LGW_ENEMY_ANIM, U32(G_LOAD_ENEMY));
        stream = U32(G_LOAD_STREAM);
        if (I32(stream + FS_STATE) == 0)
            break;
        I32(stream + FS_STATE) = -1;
        id = U32(G_WORLD_NAME_IDS + 4 * U32(G_LOAD_ENEMY));
        bridge(FN_WS_ATREE_ALLOC, U32(G_ENEMY_ANIM_FILES + 4 * id), U32(G_ENEMY_MODEL_SETS + 4 * id), 0xFFFFFFFFu, 0);
        I32(G_LOAD_STEP) = 0xE;
        refresh = 1;
        break;
    }
    case 0xE: {
        uint32_t id = U32(G_WORLD_NAME_IDS + 4 * U32(G_LOAD_ENEMY));
        if ((int32_t)id >= 0)
            bridge(FN_WS_ENEMY_KIND_FLIP, id, 0, 0, 0);
        I32(G_LOAD_ENEMY) = I32(G_LOAD_ENEMY) + 1;
        if (I32(G_LOAD_ENEMY) < 6)
            I32(G_LOAD_STEP) = 0xA;
        else
            I32(G_LOAD_STEP) = 0x14;
        break;
    }
    case 0x14:
        load_text(STR_LGW_CRITTERS, 0);
        if (bridge(FN_WS_CRITTER_LOAD_START, 0, 0, 0, 0) != 0)
            I32(G_LOAD_STEP) = 0x15;
        else
            I32(G_LOAD_STEP) = 0x1E;
        break;
    case 0x15:
        if (bridge(FN_WS_CRITTER_LOAD_POLL, 0x2000, 0, 0, 0) != 0) {
            I32(G_LOAD_STEP) = 0x14;
            refresh = 1;
        }
        break;
    case 0x1E:
        if (I32(G_WEAPONS_FILE) < 0) {
            I32(G_LOAD_STEP) = 0x22;
            break;
        }
        bridge(FN_WS_BG_MODEL_START, STR_WS_WEAPONS, U32(G_WEAPONS_FILE), 0, 0);
        I32(G_LOAD_STEP) = 0x1F;
        break;
    case 0x1F:
        item_model_text(STR_LGW_WEAPONS_MODEL, STR_LGW_WEAPONS_TEXTURES);
        if (bridge(FN_WS_BG_MODEL_DONE, 0, 0, 0, 0) != 0) {
            I32(G_LOAD_STEP) = 0x20;
            refresh = 1;
        }
        break;
    case 0x20:
        if (U32(G_WEAPONS_BUF) == 0) {
            I32(G_LOAD_STEP) = 0x22;
            break;
        }
        anim_stream(STR_WS_WEAPONS, U32(G_WEAPONS_BUF));
        I32(G_LOAD_STEP) = 0x21;
        break;
    case 0x21: {
        gaddr stream;
        load_text(STR_LGW_WEAPONS_ANIM, 0);
        stream = U32(G_LOAD_STREAM);
        if (I32(stream + FS_STATE) == 0)
            break;
        I32(stream + FS_STATE) = -1;
        bridge(FN_WS_ATREE_ALLOC, U32(G_WEAPONS_BUF), U32(G_WEAPONS_FILE), 0xFFFFFFFFu, 0);
        I32(G_LOAD_STEP) = 0x22;
        refresh = 1;
        break;
    }
    case 0x22:
        I32(G_LOAD_STEP) = 0x28;
        /* fall through */
    case 0x28:
        if (I32(G_POWERUPS_FILE) < 0) {
            I32(G_LOAD_STEP) = 0x2C;
            break;
        }
        bridge(FN_WS_BG_MODEL_START, U32(G_REALM_POWERUPS), U32(G_POWERUPS_FILE), 0, 0);
        I32(G_LOAD_STEP) = 0x29;
        break;
    case 0x29:
        item_model_text(STR_LGW_POWERUPS_MODEL, STR_LGW_POWERUPS_TEXTURES);
        if (bridge(FN_WS_BG_MODEL_DONE, 0, 0, 0, 0) != 0) {
            I32(G_LOAD_STEP) = 0x2A;
            refresh = 1;
        }
        break;
    case 0x2A:
        if (U32(G_POWERUPS_BUF) == 0) {
            I32(G_LOAD_STEP) = 0x2C;
            break;
        }
        anim_stream(U32(G_REALM_POWERUPS), U32(G_POWERUPS_BUF));
        I32(G_LOAD_STEP) = 0x2B;
        break;
    case 0x2B: {
        gaddr stream;
        load_text(STR_LGW_POWERUPS_ANIM, 0);
        stream = U32(G_LOAD_STREAM);
        if (I32(stream + FS_STATE) == 0)
            break;
        I32(stream + FS_STATE) = -1;
        bridge(FN_WS_ATREE_ALLOC, U32(G_POWERUPS_BUF), U32(G_POWERUPS_FILE), 0xFFFFFFFFu, 0);
        I32(G_LOAD_STEP) = 0x2C;
        refresh = 1;
        break;
    }
    case 0x2C:
        I32(G_LOAD_STEP) = 100;
        /* fall through */
    case 100:
        bridge(FN_WS_TMEM_SAVE, 0, 0, 0, 0);
        I32(G_LOAD_STEP) = -1;
        result = 1;
        break;
    default:
        break;
    }
    if (refresh)
        U32(G_LOAD_CP0) = bridge(FN_WS_READ_COUNT, 0, 0, 0, 0);
    gdl_guest_frame_release();
    return result;
}

/* 0x8004FD44: set up the loaded world for play (level start): the level's timers and counters are reset, the
 * players' bonus holds taken over (the first player in the game holds it when the option 0x8021D494 is 3), the world
 * started (WorldStart), the enemy types built, the creature, boss and item files bound, the textures scrolls of the
 * animation files registered, the collision grid and the transmitters set up, and the level's decoration:
 * A5 / F2 levels animate their "<name>%d" world objects (G_WORLD_DECOR_NODES), the fog starts faded or off.  The heap
 * bytes of the items, weapons and the level files are added to the memory report. */
void WorldLevelInit(void)
{
    GDL_SAVED_OWN(0x007F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 (saved_width_own.py) */
    int32_t boss = 0;
    int32_t i, k, free1, free2;
    gaddr rec, info;
    gdl_guest_frame(0x30);
    I32(G_LV_E84) = 0;
    I32(G_WORLD_FOG_SET) = 0;
    I32(G_LV_TIMER_A) = 18000;
    I32(G_LV_TIMER_B) = 18000;
    I32(G_LV_A60) = 0;
    I32(G_LV_A60 + 4) = 0;
    I32(G_LV_A60 + 8) = 0;
    I32(G_LV_D18) = 0;
    I32(G_LV_D164) = -1;
    I32(G_LV_E54) = -1;
    I32(G_LV_E80) = -1;
    I32(G_LV_E8C) = 0;
    I32(G_LV_E84B) = 0;
    I32(G_LV_E70) = 0;
    I32(G_LV_E50) = 0;
    U32(G_LV_E80F) = U32(G_GAME_TIME);
    F32(G_LV_E60) = gdl_bits_float(0xC2C80000u);
    info = U32(G_LEVEL_INFO);
    U32(G_LEVEL_DEFAULT_ID) = U32(info + 0x34);
    if (U32(G_LEVEL_DEFAULT_ID) < 0x27u) {
        I32(G_LV_E70) = 0;
        for (i = 0, rec = G_PLAYERS; i < 4; i++, rec += PLAYER_SIZE) {
            int32_t state = I32(rec + 0xC8);
            if (state == 1 || state == 7 || state == 5) {
                if (I32(G_LV_E70) == 0) {
                    if (I32(G_OPT_D494) == 3)
                        I32(rec + 0x7C4) = 1;
                    if (I32(rec + 0x7C4) != 0) {
                        I32(G_LV_E70) = 1;
                        I32(G_LV_E50) = 0;
                    }
                } else {
                    I32(rec + 0x7C4) = 0;
                }
            }
        }
    }
    bridge(FN_WLI_DEBUG_8AFC0, 0, 0, 0, 0);
    bridge(FN_WLI_WORLD_START, 0, 0, 0, 0);
    F32(G_LV_E60) = F32(G_LEVEL_HEADER_FLOAT) - gdl_bits_float(0x40900000u);
    bridge(FN_WS_TYPES_BUILD, 0, 0, 0, 0);
    if (I32(G_WORLD_LIMITED) < 2 && ((U32(G_OPT_D790) & 0x100) != 0 || I32(G_LEVEL_DEFAULT_ID) < 0) &&
        I32(G_GEN_ANIM) < 0)
        I32(G_GEN_ANIM) = (int32_t)bridge(FN_ATREE_FILE_LOAD, STR_WS_GENERATORS, 0, 0, 0xFFFFFFFFu);
    for (i = 0; i < 6; i++) {
        int32_t id = I32(G_WORLD_NAME_IDS + 4 * (uint32_t)i);
        if (id < 0x29 && id >= 0x1E) {
            boss = 1;
            if (U32(G_CRITTER_TYPES_LOADED) == 0) {
                bridge(FN_WLI_CRITTER_NOP, (uint32_t)id, 0, 0, 0);
                bridge(FN_WS_CRITTER_TYPES_INIT, 0, 1, 0, 0);
            }
        } else if (id >= 0) {
            if (U32(G_ENEMY_FILE_KINDS + 4 * (uint32_t)id) == 0)
                bridge(FN_WLI_ENEMY_FILE_LOAD, (uint32_t)id, U32(G_WORLD_NAME_TYPES + 4 * (uint32_t)i), 0, 0);
        }
    }
    free1 = (int32_t)bridge(FN_HEAP_FREE, 0, 0, 0, 0);
    if ((I32(G_GAME_STATE) & 0x8000) == 0)
        bridge(FN_WLI_ITEM_LOAD_WEAPONS, 0, 0, 0, 0);
    bridge(FN_WLI_ITEM_LOAD_POWERUPS, U32(G_REALM_POWERUPS), 0, 0, 0);
    free2 = (int32_t)bridge(FN_HEAP_FREE, 0, 0, 0, 0);
    I32(G_WORLD_REPORT_WEAPONS) = I32(G_WORLD_REPORT_WEAPONS) + (free1 - free2);
    free1 = (int32_t)bridge(FN_HEAP_FREE, 0, 0, 0, 0);
    bridge(FN_WLI_ITEM_LOAD_FILES, 0, 0, 0, 0);
    free2 = (int32_t)bridge(FN_HEAP_FREE, 0, 0, 0, 0);
    I32(G_WORLD_REPORT_ITEMS) = free1 - free2;
    if (U32(G_WORLD_ANIM_FILE) != 0)
        bridge(FN_WLI_TEXMOD_ADD_SCROLL, U32(G_WORLD_ANIM_FILE), U32(G_WORLD_MODEL_SET), 0, 0);
    bridge(FN_WLI_ENEMY_ADD_SCROLLS, 0, 0, 0, 0);
    bridge(FN_WLI_ITEM_WEAPON_TEXMODS, 0, 0, 0, 0);
    bridge(FN_WLI_ITEM_FILES_TEXMODS, 0, 0, 0, 0);
    for (k = 0; k < 4; k++)
        bridge(FN_WLI_PLAYER_TEXMODS, (uint32_t)k, 0, 0, 0);
    bridge(FN_WLI_EFFECTS_INIT, 0, 0, 0, 0);
    bridge(FN_WLI_ITEM_BIND_TREES, 0, 0, 0, 0);
    if (boss)
        bridge(FN_WLI_CRITTER_TYPES_BIND, 0, 0, 0, 0);
    bridge(FN_WLI_ITEM_CHECK, 0, 0, 0, 0);
    bridge(FN_WLI_TRANSMITTER_ADD, 0, 0, 0, 0);
    {
        gdl_guest_regs r = { { 0 } };
        r.f12 = I32(G_LEVEL_DEFAULT_ID) >= 0 ? 0x41200000u : 0x40400000u;
        r.f14 = 0x41700000u;
        gdl_guest_call(FN_WLI_COLL_GRID_SETUP, &r);
    }
    I32(G_LV_E9C) = 0;
    U32(G_RUNE_CAM_CTX) = 0;
    I32(G_LV_E4C) = 0;
    if (bridge(FN_WLI_NAME_MATCH, STR_WLI_A5, 0, 0, 0) != 0) {
        I32(G_DECOR_COUNT) = 4;
        for (k = 0; k < 15; k++)
            GVAR(uint8_t, G_DECOR_NAME + (uint32_t)k) = GVAR(uint8_t, STR_WLI_A5_NAME + (uint32_t)k);
    } else if (bridge(FN_WLI_NAME_MATCH, STR_WLI_F2, 0, 0, 0) != 0) {
        I32(G_DECOR_COUNT) = 4;
        for (k = 0; k < 13; k++)
            GVAR(uint8_t, G_DECOR_NAME + (uint32_t)k) = GVAR(uint8_t, STR_WLI_F2_NAME + (uint32_t)k);
    } else {
        I32(G_DECOR_COUNT) = 0;
    }
    k = 0;
    if (I32(G_DECOR_COUNT) > 0)
    do {
        gaddr obj;
        float r;
        bridge(FN_SPRINTF, G_WORLD_DATA_PATH, STR_WLI_NAME_FMT, G_DECOR_NAME, (uint32_t)(k + 1));
        obj = bridge(FN_WLI_OBJ_FIND, G_WORLD_DATA_PATH, 0, 0, 0);
        U32(G_DECOR_NODES + 4 * (uint32_t)k) = obj;
        if (obj == 0 || U32(obj + 0x28) == 0)
            bridge(FN_DEBUG_PRINTF, STR_WLI_NO_OBJ, G_WORLD_DATA_PATH, 0, 0);
        else
            bridge(FN_WLI_NODE_SET_FLAGS, U32(obj + 0x28), 1, 0, 0);
        r = RandFloat(gdl_bits_float(0x41200000u));
        F32(G_DECOR_TIMES + 4 * (uint32_t)k) = F32(G_GAME_TIME) + gdl_bits_float(0x40A00000u) + r;
        k++;
    } while (k < I32(G_DECOR_COUNT));
    if (I32(G_GAME_STATE) == 0x400F || I32(G_GAME_STATE) == 0x400B) {
        gdl_guest_regs r = { { 0 } };
        r.a[1] = U32(G_LEVEL_FOG_COLOUR);
        r.f12 = 0;
        gdl_guest_call(FN_WLI_FOG_FADE, &r);
    } else {
        bridge(FN_WLI_FOG_OFF, 0, 0, 0, 0);
        F32(G_LV_D020) = 1.0f;
    }
    if ((I32(G_GAME_STATE) & 0x8000) == 0)
        I32(G_WORLD_REPORT) = 1;
    gdl_guest_frame_release();
}

/* the transparency of the boss slot's eyeball node follows the intro fade: alpha 0 .. 255 over the last 3 seconds */
static float f_bits(uint32_t u) { return gdl_bits_float(u); }

/* 0x80050344: the world's per-frame update.  Not while paused.  Shows / hides the collision worlds on the debug
 * switch, animates the world (WorldAnimsUpdate, the collision grid), runs the runestone update and the boss loot
 * update in a level (state 0x400F) and keeps the fog: faded in over the first 2 seconds when the camera is frozen,
 * else set once.  Realm C5's boss levels show the two "C5XCNODE#" objects.  The decoration objects flash (A5 / F2
 * levels: each shown for 0.2 s every 5 .. 15 s).  In a level with the intro fade on (G_LV_INTRO) the transition
 * blit fades out over 2 seconds.  Then the boss intro (G_LV_E70, 2 .. 5): waits 3 s (1 s in the realm's last two
 * levels) to start, a short delay, the camera effect, and the PBOSSEYEBALL object / sound hand-over after 29 s;
 * finally the fade of the boss slot G_LV_E80. */
void WorldFrameUpdate(void)
{
    GDL_SAVED_OWN(0x001F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 (saved_width_own.py) */
    int32_t state, s0;
    gdl_guest_frame(0x30);
    I32(G_LV_E84B) = (U32(G_CAMERA_FREEZE) == 0 || U32(U32(G_LEVEL_INFO) + 0x38) != 0) ? 1 : 0;
    if (I32(G_COLLISION_WORLDS) != 0 && (U32(G_GAME_FLAGS) & 8) == 0 && (U32(G_DEBUG_D794) & 0x800) != 0)
        bridge(FN_WF_SHOW_TOGGLE, 0, 0, 0, 0);
    if ((I32(G_PAUSED) | I32(G_HELP_PAUSE)) != 0) {
        gdl_guest_frame_release();
        return;
    }
    bridge(FN_WF_ANIMS_UPDATE, 0, 0, 0, 0);
    bridge(FN_WF_COLL_GRID_REBUILD, 0, 0, 0, 0);
    if (I32(G_LEVEL_DEFAULT_ID) >= 0 && I32(G_GAME_STATE) == 0x400F) {
        if (I32(G_LV_E9C) != 0)
            bridge(FN_WF_RUNESTONES_UPDATE, 0, 0, 0, 0);
        bridge(FN_WF_BOSS_LOOT_UPDATE, 0, 0, 0, 0);
    }
    if (I32(G_GAME_STATE) == 0x400F || I32(G_GAME_STATE) == 0x400B) {
        int fade = 0;
        if (U32(G_CAMERA_FREEZE) != 0) {
            float diff = F32(G_GAME_TIME) - F32(G_LV_E80F);
            if (diff < f_bits(0x40000000u)) {
                gdl_guest_regs r = { { 0 } };
                r.f12 = gdl_fbits(diff * f_bits(0x3F000000u));
                r.a[1] = U32(G_LEVEL_FOG_COLOUR);
                gdl_guest_call(FN_WLI_FOG_FADE, &r);
                fade = 1;
            }
        }
        if (!fade && I32(G_WORLD_FOG_SET) == 0)
            bridge(FN_WF_SET_FOG, 0, 0, 0, 0);
    }
    if (bridge(FN_WLI_NAME_MATCH, STR_WF_C5, 0, 0, 0) != 0 && I32(G_GAME_STATE) == 0x400F && U32(G_BOSS_FIGHT) != 0 &&
        U32(U32(G_BOSS_FIGHT) + 4) != 0) {
        gaddr obj = bridge(FN_WLI_OBJ_FIND, STR_WF_NODE0, 0, 0, 0);
        if (obj == 0 || U32(obj + 0x28) == 0)
            bridge(FN_DEBUG_PRINTF, STR_WF_NO_NODE0, 0, 0, 0);
        else
            U32(U32(obj + 0x28) + 4) = U32(U32(obj + 0x28) + 4) | 1;
        obj = bridge(FN_WLI_OBJ_FIND, STR_WF_NODE1, 0, 0, 0);
        if (obj == 0 || U32(obj + 0x28) == 0)
            bridge(FN_DEBUG_PRINTF, STR_WF_NO_NODE1, 0, 0, 0);
        else
            U32(U32(obj + 0x28) + 4) = U32(U32(obj + 0x28) + 4) | 1;
    }
    if (I32(G_DECOR_COUNT) > 0) {
        int32_t k = 0;
        do {
            gaddr obj = U32(G_DECOR_NODES + 4 * (uint32_t)k);
            gaddr node;
            if (obj != 0 && (node = U32(obj + 0x28)) != 0) {
                if ((U32(node + 4) & 1) != 0) {
                    if (F32(G_DECOR_TIMES + 4 * (uint32_t)k) <= F32(G_GAME_TIME)) {
                        gdl_guest_regs r = { { 0 } };
                        r.f12 = 0x3DCCCCCDu;
                        r.f14 = 0x3F000000u;
                        gdl_guest_call(FN_WF_DEBUG_A184, &r);
                        bridge(FN_WF_NODE_CLEAR_FLAGS, U32(obj + 0x28), 1, 0, 0);
                        F32(G_DECOR_TIMES + 4 * (uint32_t)k) = F32(G_GAME_TIME) + f_bits(0x3E4CCCCDu);
                    }
                } else if (F32(G_DECOR_TIMES + 4 * (uint32_t)k) <= F32(G_GAME_TIME)) {
                    float r;
                    bridge(FN_WLI_NODE_SET_FLAGS, node, 1, 0, 0);
                    r = RandFloat(f_bits(0x41200000u));
                    F32(G_DECOR_TIMES + 4 * (uint32_t)k) = F32(G_GAME_TIME) + f_bits(0x40A00000u) + r;
                }
            }
            k++;
        } while (k < I32(G_DECOR_COUNT));
    }
    if (I32(G_GAME_STATE) == 0x400F && I32(G_LV_INTRO) != 0) {
        if (F32(G_LV_E84) == 0.0f) {
            F32(G_LV_E84) = F32(G_GAME_TIME);
            if (U32(G_TRANSITION_BLIT_RS) == 0) {
                if (I32(G_LEVEL_DEFAULT_ID) != 0x28) {
                    uint32_t tex = bridge(FN_WF_FIND_TEXTURE_QUIET, STR_WF_TRANSITION, 0, 0, 0);
                    U32(G_TRANSITION_BLIT_RS) = bridge6(FN_WF_MB_ADD_BLIT, 0, tex, 0, 0x180, 0x200, 0x140);
                }
            }
            if (U32(G_TRANSITION_BLIT_RS) != 0) {
                gaddr blit = U32(G_TRANSITION_BLIT_RS);
                F32(blit + 0x10) = f_bits(0x40000000u);
                GVAR(uint8_t, blit + 5) = 0xFF;
            }
            bridge(FN_WLI_FOG_OFF, 0, 0, 0, 0);
        } else {
            float t = F32(G_GAME_TIME) - F32(G_LV_E84);
            float v;
            if (t < f_bits(0x40000000u)) {
                if (U32(G_TRANSITION_BLIT_RS) != 0)
                    GVAR(uint8_t, U32(G_TRANSITION_BLIT_RS) + 5) =
                        (uint8_t)(int32_t)(-(t * f_bits(0x3F000000u) - f_bits(0x3F800000u)) * f_bits(0x437F0000u));
                v = f_bits(0x3F800000u) - t;
            } else {
                if (U32(G_TRANSITION_BLIT_RS) != 0)
                    GVAR(uint8_t, U32(G_TRANSITION_BLIT_RS) + 5) = 0;
                v = f_bits(0xBF800000u);
                I32(G_LV_INTRO) = 2;
            }
            F32(G_LV_D020) = v;
        }
    }
    bridge(FN_WF_MEMORY_REPORT, 0, 0, 0, 0);
    state = I32(G_LV_E70);
    s0 = 0;
    if (state == 3) {
        gdl_guest_regs r = { { 0 } };
        r.f12 = 0x3DCCCCCDu;
        r.f14 = 0xBF4CCCCDu;
        gdl_guest_call(FN_WF_DEBUG_A184, &r);
        gdl_guest_frame_release();
        return;
    }
    if (state == 2) {
        if (F32(G_LV_E50) == 0.0f) {
            if (I32(G_LEVEL_DEFAULT_ID) < 0x27 && !(I32(G_LEVEL_DEFAULT_ID) < 0x25))
                F32(G_LV_E50) = F32(G_GAME_TIME) + f_bits(0x3F800000u);
            else
                F32(G_LV_E50) = F32(G_GAME_TIME) + f_bits(0x40400000u);
        } else if (F32(G_LV_E50) <= F32(G_GAME_TIME)) {
            I32(G_LV_E70) = 3;
            F32(G_LV_E50) = 0.0f;
        }
        {
            gdl_guest_regs r = { { 0 } };
            r.f12 = 0x3DCCCCCDu;
            r.f14 = 0xBF4CCCCDu;
            gdl_guest_call(FN_WF_DEBUG_A184, &r);
        }
        gdl_guest_frame_release();
        return;
    }
    if (state == 4) {
        I32(G_LV_E70) = 5;
        F32(G_LV_E50) = F32(G_GAME_TIME);
        gdl_guest_frame_release();
        return;
    }
    if (state != 5) {
        gdl_guest_frame_release();
        return;
    }
    {
        float t = F32(G_GAME_TIME) - F32(G_LV_E50);
        uint32_t kind = U32(G_LEVEL_DEFAULT_ID) - 0x20u;
        if (kind < 7u) {
            switch (kind) {
            case 0:
                s0 = !(0.0f < f_bits(0x41E80000u) - t);
                break;
            case 2:
                if (f_bits(0x41E80000u) - t <= 0.0f) {
                    uint32_t obj = bridge(FN_WF_FIND_OBJECT_QUIET, STR_WF_EYEBALL, 0, 0, 0);
                    gaddr boss = U32(G_BOSS_FIGHT);
                    if (U32(boss + 0xB0) != 0 && U32(U32(boss + 0xB0) + 0x1C) != 0)
                        bridge(FN_WF_SET_OBJECT, U32(U32(boss + 0xB0) + 0x1C), obj, 0, 0);
                    I32(G_LV_E70) = 6;
                    GVAR(uint16_t, U32(G_BOSS_FIGHT) + 0x282) = 0;
                }
                break;
            case 3:
            case 4:
            case 6:
                if (f_bits(0x41E80000u) - t <= 0.0f) {
                    s0 = 1;
                    F32(U32(G_BOSS_FIGHT) + 0x284) = 0.0f;
                }
                break;
            default:
                break;
            }
        }
        if (s0 != 0) {
            if (I32(G_LV_E54) >= 0) {
                bridge(FN_WF_EFFECT_FREE, U32(G_LV_E54), 0, 0, 0);
                I32(G_LV_E54) = -1;
                bridge(FN_WF_SOUND_REALM, 3, U32(G_BOSS_FIGHT) + 0x40, 0, 0);
                bridge(FN_WF_SOUND_REALM, 4, U32(G_BOSS_FIGHT) + 0x40, 0, 0);
            }
            I32(G_LV_E70) = 6;
        }
        if (I32(G_LV_E80) >= 0) {
            gaddr rec = G_BOSS_SLOTS + (uint32_t)I32(G_LV_E80) * 0xD8u;
            float left = F32(rec + 0x54) - F32(G_ANIM_TIME);
            int32_t alpha;
            if (!(left < f_bits(0x40400000u)))
                goto done;
            if ((U32(rec + 0x50) & 0x4020) != 0 || U32(rec) == 0)
                goto done;
            alpha = (int32_t)(left * f_bits(0x437F0000u));
            while (alpha >= 0x100)
                alpha -= 0xFF;
            bridge(FN_WF_NODE_SET_TRANSPARENCY, U32(U32(U32(G_BOSS_SLOTS + (uint32_t)I32(G_LV_E80) * 0xD8u) + 0x1C) + 0x1C), (uint32_t)alpha, 2, 0);
        }
    }
done:
    gdl_guest_frame_release();
}
