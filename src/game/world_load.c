/* Module world (0x8004CE88 .. 0x800527F4), level-load part: the sizes of the world files and the model of a
 * level (WorldFilesSize), their streaming state machine (WorldFilesStreamStep), the level's table of enemy types
 * (WorldTypesBuild) and the debug memory report (WorldMemoryReport).  See world.h. */
#include "gdl_fp.h"
#include "game/world.h"
#include "audio/game_sound_cues.h" /* GameSoundTablesReset */
#include "engine/mb_assets.h"
#include "libc/gdl_libc.h"

#define I32(a) GVAR(int32_t, a)
#define U32(a) GVAR(uint32_t, a)
#define S16(a) GVAR(int16_t, a)

/* bridged call with up to two stack argument words (a frame must be active) */
static uint32_t bridge(gaddr fn, uint32_t a0, uint32_t a1, uint32_t a2, uint32_t a3, uint32_t s0, uint32_t s1,
                       uint32_t words)
{
    gdl_guest_regs r = { { a0, a1, a2, a3 } };
    r.stack[0] = s0;
    r.stack[1] = s1;
    r.stack_words = words;
    gdl_guest_call(fn, &r);
    return r.v0;
}

/* 0x8004D5F0: size up the files of level directory `dir`: "worlds.rom" (a heap block for the world file is
 * taken, its contents come later from the stream), "colworlds.rom" when collision worlds are on and the file
 * exists (a block when it is longer than 100 bytes), the model of the level (MBOX_AllocModel) and "anim.rom".
 * Counts the bytes in G_WORLD_BYTES (world files), G_WORLD_MODEL_BYTES (model heap use) and G_WORLD_ANIM_BYTES.
 * Returns the model set, -1 when `dir` is 0 or has no world file (G_WORLD_LOAD_STATE becomes -1). */
int32_t WorldFilesSize(gaddr dir)
{
    GDL_SAVED_OWN(0x001F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 (saved_width_own.py) */
    int32_t free_before, size;
    gdl_guest_frame(0x28);
    I32(G_WORLD_BYTES) = 0;
    I32(G_WORLD_ANIM_BYTES) = 0;
    I32(G_WORLD_MODEL_BYTES) = 0;
    if (dir == 0 || bridge(FN_FILE_EXISTS, dir, STR_WLD_WORLDS_ROM, 0, 0, 0, 0, 0) == 0) {
        I32(G_WORLD_LOAD_STATE) = -1;
        gdl_guest_frame_release();
        return -1;
    }
    free_before = (int32_t)bridge(FN_HEAP_FREE, 0, 0, 0, 0, 0, 0, 0);
    I32(G_WORLD_MODEL_SET) = MBOX_AllocModel(dir);
    I32(G_WORLD_MODEL_BYTES) = I32(G_WORLD_MODEL_BYTES) + (free_before - (int32_t)bridge(FN_HEAP_FREE, 0, 0, 0, 0, 0, 0, 0));
    size = (int32_t)bridge(FN_FILE_SIZE, dir, STR_WLD_WORLDS_ROM, 0, 0, 0, 0, 0);
    U32(G_WORLD_FILE) = bridge(FN_HEAP_ALLOC, (uint32_t)size, 0, 0, 0, 0, 0, 0);
    I32(G_WORLD_LOAD_STATE) = 0;
    I32(G_WORLD_BYTES) = I32(G_WORLD_BYTES) + size;
    I32(G_WORLD_ANIM_TEX) = 0;
    if (I32(G_COLLISION_WORLDS) != 0 && bridge(FN_FILE_EXISTS, dir, STR_WLD_COLWORLDS_ROM, 0, 0, 0, 0, 0) != 0) {
        size = (int32_t)bridge(FN_FILE_SIZE, dir, STR_WLD_COLWORLDS_ROM, 0, 0, 0, 0, 0);
        if (size < 0x65)
            U32(G_WORLD_FILE_B) = 0;
        else
            U32(G_WORLD_FILE_B) = bridge(FN_HEAP_ALLOC, (uint32_t)size, 0, 0, 0, 0, 0, 0);
        I32(G_WORLD_BYTES) = I32(G_WORLD_BYTES) + size;
    } else {
        U32(G_WORLD_FILE_B) = 0;
    }
    gdl_strcpy(GPTR(char, G_WORLD_DIR_NAME), GPTR(char, dir));
    if (bridge(FN_FILE_EXISTS, dir, STR_WLD_ANIM_ROM, 0, 0, 0, 0, 0) != 0) {
        size = (int32_t)bridge(FN_FILE_SIZE, dir, STR_WLD_ANIM_ROM, 0, 0, 0, 0, 0);
        U32(G_WORLD_ANIM_FILE) = bridge(FN_HEAP_ALLOC, (uint32_t)size, 0, 0, 0, 0, 0, 0);
        I32(G_WORLD_ANIM_BYTES) = I32(G_WORLD_ANIM_BYTES) + size;
    } else {
        U32(G_WORLD_ANIM_FILE) = 0;
    }
    gdl_guest_frame_release();
    return I32(G_WORLD_MODEL_SET);
}

/* 0x8004D7EC: one step of the load of the world files (state in G_WORLD_LOAD_STATE: 0 start streaming
 * "worlds.rom", 1 wait for it, 2 start "colworlds.rom", 3 wait for it and look up the white texture, 4 done).
 * Returns 1 when done (or when there is nothing to load: state < 0). */
int32_t WorldFilesStreamStep(void)
{
    GDL_SAVED_OWN(0x001F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 (saved_width_own.py) */
    int32_t state = I32(G_WORLD_LOAD_STATE);
    gdl_guest_frame(0x30);
    if (state < 0) {
        gdl_guest_frame_release();
        return 1;
    }
    if (state == 0) {
        if (U32(G_WORLD_FILE) != 0) {
            int32_t size = (int32_t)bridge(FN_FILE_SIZE, G_WORLD_DIR_NAME, STR_WLD_WORLDS_ROM, 0, 0, 0, 0, 0);
            U32(G_WORLD_STREAM) = bridge(FN_FILE_STREAM_START, G_WORLD_DIR_NAME, STR_WLD_WORLDS_ROM, 0, (uint32_t)size,
                                         U32(G_WORLD_FILE), FN_WORLD_STREAM_CB, 2);
            I32(G_WORLD_LOAD_STATE) = 1;
        } else {
            I32(G_WORLD_LOAD_STATE) = 2;
        }
    } else if (state == 1) {
        gaddr stream = U32(G_WORLD_STREAM);
        if (I32(stream + 0x14) != 0) {
            I32(stream + 0x14) = -1;
            I32(G_WORLD_LOAD_STATE) = 2;
        }
    } else if (state == 2) {
        if (U32(G_WORLD_FILE_B) != 0) {
            int32_t size = (int32_t)bridge(FN_FILE_SIZE, G_WORLD_DIR_NAME, STR_WLD_COLWORLDS_ROM, 0, 0, 0, 0, 0);
            U32(G_WORLD_STREAM) = bridge(FN_FILE_STREAM_START, G_WORLD_DIR_NAME, STR_WLD_COLWORLDS_ROM, 0,
                                         (uint32_t)size, U32(G_WORLD_FILE_B), FN_WORLD_STREAM_CB, 2);
            I32(G_WORLD_LOAD_STATE) = 3;
        } else {
            I32(G_WORLD_LOAD_STATE) = 4;
        }
    } else if (state == 3) {
        gaddr stream = U32(G_WORLD_STREAM);
        if (I32(stream + 0x14) != 0) {
            int32_t model = I32(G_WORLD_MODEL_SET);
            I32(stream + 0x14) = -1;
            I32(G_WORLD_LOAD_STATE) = 4;
            I32(G_WORLD_ANIM_TEX) = MBOX_FindTexture(STR_WLD_WHITE, 0, model, model, 1);
        }
    }
    gdl_guest_frame_release();
    return I32(G_WORLD_LOAD_STATE) == 4;
}

/* 0x8004F794: build the level's table of six entries from the level record's indices (+0x3C, int16[6], < 0:
 * none) into the world data's records of 0x18 bytes (G_WORLD_DATA + 0x20): id, class, and for classes other than
 * 9 the sound set (loaded through the sound module).  An empty entry becomes id 27 once (when the level has no
 * default id at +0x34) else -1.  Entries without a class get WorldEnemySubtypeClass of their id (a debug line
 * when it is still not positive).  Then the class-to-id slots are built (six entries, -1: none) and, with
 * G_WORLD_LIMITED < 2, class 2 becomes 4 and ids below 0x19 are dropped. */
void WorldTypesBuild(void)
{
    GDL_SAVED_OWN(0x40FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 fp (saved_width_own.py) */
    gaddr records = U32(U32(G_WORLD_DATA) + 0x20);
    int32_t seen27 = 0;
    gdl_guest_frame(0x38);
    GameSoundTablesReset();
    for (int32_t i = 0; i < 6; i++) {
        gaddr info = U32(G_LEVEL_INFO);
        int16_t index = S16(info + 2 * (uint32_t)i + 0x3C);
        gaddr ids = G_WORLD_NAME_IDS + 4 * (uint32_t)i;
        gaddr types = G_WORLD_NAME_TYPES + 4 * (uint32_t)i;
        gaddr recs = G_WORLD_NAME_RECS + 4 * (uint32_t)i;
        if (index >= 0) {
            gaddr rec = records + (uint32_t)index * 0x18u;
            U32(ids) = U32(rec);
            U32(types) = U32(rec + 4);
            if (U32(rec + 4) != 9)
                bridge(FN_ENEMY_SOUNDS_LOAD, (uint32_t)i, rec + 8, 0, 0, 0, 0, 0);
            U32(recs) = rec;
        } else {
            if (I32(info + 0x34) >= 0)
                I32(ids) = -1;
            else if (seen27 != 0)
                I32(ids) = -1;
            else
                I32(ids) = 0x1B;
            U32(types) = 0;
            U32(recs) = 0;
        }
        if (I32(ids) == 0x1B)
            seen27 = 1;
        if (I32(ids) >= 0) {
            if (I32(types) == 0)
                I32(types) = WorldEnemySubtypeClass(U32(ids));
            if (!(I32(types) > 0))
                bridge(FN_DEBUG_PRINTF, STR_WLD_BAD_TYPE, U32(ids), U32(types), 0, 0, 0, 0);
        }
    }
    for (int32_t i = 0; i < 6; i++)
        I32(G_WORLD_NAME_SLOTS + 4 * (uint32_t)i) = -1;
    for (int32_t i = 0; i < 6; i++) {
        int32_t t = I32(G_WORLD_NAME_TYPES + 4 * (uint32_t)i);
        if (t < 6)
            U32(G_WORLD_NAME_SLOTS + 4 * (uint32_t)t) = U32(G_WORLD_NAME_IDS + 4 * (uint32_t)i);
    }
    if (I32(G_WORLD_LIMITED) < 2) {
        for (int32_t i = 0; i < 6; i++) {
            gaddr types = G_WORLD_NAME_TYPES + 4 * (uint32_t)i;
            gaddr ids = G_WORLD_NAME_IDS + 4 * (uint32_t)i;
            if (I32(types) == 2)
                I32(types) = 4;
            else if (U32(ids) < 0x19u)
                I32(ids) = -1;
        }
    }
    gdl_guest_frame_release();
}

/* debug text line (game_services_800c41b8): column, line, format, one argument and an optional second one in the
 * first stack word */
static void debug_line(uint32_t line, gaddr fmt, uint32_t value, uint32_t extra, uint32_t words)
{
    bridge(FN_DEBUG_LINE, 2, line, fmt, value, extra, 0, words);
}

/* 0x8004F9E8: the memory report of the debug display (when G_WORLD_REPORT is on): bytes of the world files, the
 * models, the animation file, the items, weapons and enemies of the level, their total, and the names of the
 * enemy types with their sizes.  Switches itself off when the first debug-flags word is zero. */
void WorldMemoryReport(void)
{
    GDL_SAVED_OWN(0x003F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 (saved_width_own.py) */
    int32_t total = 0;
    uint32_t line = 0x19;
    gdl_guest_frame(0x38);
    if (I32(G_WORLD_REPORT) == 0) {
        gdl_guest_frame_release();
        return;
    }
    if (I32(G_DEBUG_DISPLAY) == 0)
        I32(G_WORLD_REPORT) = 0;
    bridge(FN_DEBUG_TEXT_MODE, 0x1800, 0, 0, 0, 0, 0, 0);
    debug_line(0x12, STR_WLD_REP_OTHER, U32(G_WORLD_REPORT_OTHER), 0, 0);
    debug_line(0x13, STR_WLD_REP_WORLD, U32(G_WORLD_BYTES), 0, 0);
    debug_line(0x14, STR_WLD_REP_NODES, U32(G_WORLD_REPORT_NODES), 0, 0);
    debug_line(0x15, STR_WLD_REP_OBJECTS, U32(G_WORLD_MODEL_BYTES), 0, 0);
    debug_line(0x16, STR_WLD_REP_ANIM, U32(G_WORLD_ANIM_BYTES), 0, 0);
    debug_line(0x17, STR_WLD_REP_ITEMS, U32(G_WORLD_REPORT_ITEMS), 0, 0);
    debug_line(0x18, STR_WLD_REP_WEAPONS, U32(G_WORLD_REPORT_WEAPONS), 0, 0);
    for (int32_t i = 0; i < 6; i++)
        total += I32(G_WORLD_REPORT_ENEMIES + 4 * (uint32_t)i);
    debug_line(line, STR_WLD_REP_ENEMIES, (uint32_t)total, 0, 0);
    line++;
    for (int32_t i = 0; i < 6; i++) {
        int32_t id = I32(G_WORLD_NAME_IDS + 4 * (uint32_t)i);
        int32_t size = I32(G_WORLD_REPORT_ENEMIES + 4 * (uint32_t)i);
        if (id >= 0 && size >= 0) {
            debug_line(line, STR_WLD_REP_ENTRY, U32(G_ENEMY_NAMES + 4 * (uint32_t)id), (uint32_t)size, 1);
            line++;
        }
    }
    debug_line(line, STR_WLD_REP_BLANK, U32(G_WORLD_REPORT_WEAPONS), 0, 0);
    line++;
    debug_line(line, STR_WLD_REP_TOTAL, U32(G_HEAP_USED), 0, 0);
    bridge(FN_DEBUG_TEXT_MODE, 0xFFFFFFFFu, 0, 0, 0, 0, 0, 0);
    gdl_guest_frame_release();
}
