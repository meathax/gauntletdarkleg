/* Module "effects_tables" (0x80033D14 .. 0x8003A6B0): player character data, its effect and attack tables,
 * respawn placement and two item resets.  See effects_tables.h. */
#include <stdint.h>
#include "gdl_fp.h"
#include "game/world.h" /* world module called as C (harness owner round 5) */
#include "game/camera.h" /* camera module called as C (harness owner round 5) */
#include "effects_tables.h"
#include "texmod.h" /* texmod module called as C (harness owner round 5) */
#include "effects.h"
#include "collision.h"
#include "anim.h"
#include "frame_misc.h"
#include "pickups_hud.h"
#include "items.h"
#include "engine/mb_tree.h"
#include "engine/mb_core.h"
#include "engine/mb_assets.h"
#include "math/gdl_math.h"
#include "libm/gdl_libm.h"

static inline Effect *FxSlot(int32_t id) { return GPTR(Effect, G_EFFECTS + (uint32_t)id * 0xD8u); }
static inline gaddr PlayerRec(int32_t i) { return G_PLAYERS + (uint32_t)i * 0x964u; }
static inline PlayerData *PlayerDataOf(int32_t index) { return GPTR(PlayerData, GVAR(gaddr, G_PLAYER_DATA_T + (uint32_t)index * 4u)); }
static inline gaddr PlayerFiles(int32_t index) { return G_PLAYER_FILES_T + (uint32_t)index * 0x3Cu; }
static inline gaddr FxEntry(int32_t player_index, int32_t entry) { return PlayerDataOf(player_index)->fx + (uint32_t)entry * 0x48u; }
static inline float fbits(uint32_t u) { return gdl_bits_float(u); }

/* guest call with up to four integer words and stack words */
static uint32_t guest(gaddr fn, uint32_t a0, uint32_t a1, uint32_t a2, uint32_t a3, uint32_t nstack, const uint32_t *stack)
{
    gdl_guest_regs r = { { a0, a1, a2, a3 } };
    for (uint32_t k = 0; k < nstack; k++) r.stack[k] = stack[k];
    r.stack_words = nstack;
    gdl_guest_call(fn, &r);
    return r.v0;
}

/* 0x800380E0: the first time the player's action is 0x62 the record remembers it (+0x8FE bit 0x1000); until then the
 * next action is 0x62, afterwards 0.  Then the action debug display. */
void PlayerAction62Once(gaddr player)
{
    if (PLR(gdl_host(player), int32_t, PL_ACTION) == 0x62)
        PLR(gdl_host(player), uint16_t, PL_FLAGS_8FE) |= 0x1000;
    if (PLR(gdl_host(player), uint16_t, PL_FLAGS_8FE) & 0x1000)
        PLR(gdl_host(player), int32_t, PL_ACTION_NEXT) = 0;
    else
        PLR(gdl_host(player), int32_t, PL_ACTION_NEXT) = 0x62;
    PlayerActionAnimate(player);
}

/* 0x8003812C: is there a floor within 3 units of pos[1] (probe radius size / 2)?  If so pos[1] takes its height. */
int32_t PlayerSpawnFloorCheck(gaddr pos, float size)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    float y = CollFloorHeight(pos, GVAR(float, G_FLOOR_DEFAULT_Y_T), size * 0.5f, 1);
    float *p = GPTR(float, pos);
    float d;
    if (GVAR(gaddr, G_FLOOR_HIT_T) == 0)
        return 0;
    d = y - p[1];
    if (3.0f < (0.0f <= d ? d : -d))
        return 0;
    p[1] = y;
    return 1;
}

/* 0x800381B0: can player record self respawn at pos next to player record other?  With check_floor the floor under pos
 * must be within 6 units of the other's floor (3 unless the other stands on a step surface) and on the other's surface
 * when that one is a platform (0x1000); otherwise pos[1] is the other's floor.  The point must be on screen (unless the
 * camera is fixed) and reachable from the other by a move trace, free of creatures and held items.  Returns 1 when the
 * spot is free; 0 when it is not, or when a creature stands there: then out = pos and *creature_out = that creature. */
int32_t PlayerSpawnTryAt(gaddr other, gaddr self, gaddr pos, gaddr out, gaddr creature_out, int32_t check_floor)
{
    GDL_SAVED_OWN(0x001F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 (saved_width_own.py) */
    uint8_t *o = gdl_host(other), *s = gdl_host(self);
    float *p = GPTR(float, pos);
    gaddr frame = gdl_guest_frame(0x70);
    float *from = GPTR(float, frame + 0x20);
    float *screen_x = GPTR(float, frame + 0x40), *screen_y = GPTR(float, frame + 0x44);
    float radius = PLR(s, float, PL_RADIUS), height = PLR(s, float, PL_HEIGHT_7E4);
    uint32_t steps = PLR(o, uint32_t, PL_SURFACE_FLAGS) & 0x38u;
    int32_t r = 0, c;
    gaddr held;

    from[0] = PLR(o, float, 0x50); from[1] = PLR(o, float, 0x54); from[2] = PLR(o, float, 0x58);
    if (check_floor) {
        float d, ad;
        gaddr surface, hit;
        *screen_y = CollFloorHeight(pos, GVAR(float, G_FLOOR_DEFAULT_Y_T), radius * 0.5f, 1);
        hit = GVAR(gaddr, G_FLOOR_HIT_T);
        if (hit == 0) goto done;
        surface = PLR(o, gaddr, PL_SURFACE);
        if (surface != 0 && (GVAR(uint32_t, surface + 0x10) & 0x1000u) && surface != hit) goto done;
        d = *screen_y - PLR(o, float, PL_FLOOR_Y);
        ad = 0.0f <= d ? d : -d;
        if (6.0f < ad) goto done;
        if (3.0f < ad && steps == 0) goto done;
        p[1] = *screen_y;
    } else {
        p[1] = PLR(o, float, PL_FLOOR_Y);
    }
    PLR(s, float, 0x34) = p[0];
    PLR(s, float, 0x38) = p[1];
    PLR(s, float, 0x3C) = p[2];
    guest(FN_WORLD_MATRIX, self + 0xC, self + 0x7D4, self + 0x7C8, 0, 0, 0);
    if (GVAR(int32_t, G_GAME_STATE_T) != 0x400B && GVAR(int32_t, G_CAMERA_CEFC_T) == 0 && GVAR(uint32_t, G_BOSS_CAM_ACTIVE) == 0) {
        CamWorldToScreen(0, screen_x, screen_y, GPTR(const float, self + 0x44));
        if (*screen_x < (float)(GVAR(int32_t, G_SCR_LIMIT_LEFT) + 30)) goto done;
        if ((float)(GVAR(int32_t, G_SCR_LIMIT_RIGHT) - 30) < *screen_x) goto done;
        if ((float)(GVAR(int32_t, G_SCR_LIMIT_TOP) - 20) < *screen_y) goto done;
        if (*screen_y < (float)(GVAR(int32_t, G_SCR_LIMIT_BOTTOM) + 40)) goto done;
    }
    p[1] = p[1] + PLR(s, float, PL_LIFT_7D8);
    if (CollTraceMove1(frame + 0x20, pos, 0, 0x3F800000u) != 0) goto done;
    {
        uint32_t st[3] = { gdl_fbits(radius), gdl_fbits(height), 1 };
        if ((int32_t)guest(FN_CREATURE_PROBE, self, pos, pos, frame + 0x30, 3, st) >= 0) goto done;
    }
    {
        uint32_t st[1] = { 0 };
        held = guest(FN_HELD_PROBE, frame + 0x20, pos, 0, gdl_fbits(radius), 1, st);
    }
    PLR(s, gaddr, 0x838) = held;
    if (held != 0 && guest(FN_HELD_CHECK, self, held, 0, 0, 0, 0) != 0) goto done;
    {
        uint32_t st[2] = { gdl_fbits(radius), gdl_fbits(height) };
        c = (int32_t)guest(FN_CREATURE_FIND, self, pos, pos, frame + 0x30, 2, st);
    }
    if (c < 0) { r = 1; goto done; }
    GPTR(float, out)[0] = p[0];
    GPTR(float, out)[1] = p[1];
    GPTR(float, out)[2] = p[2];
    GVAR(int32_t, creature_out) = c;
done:
    gdl_guest_frame_release();
    return r;
}

/* 0x800384B8: place player `player` for a respawn: next to a player in play (in the order of RandInt(4), on one of
 * 16 points around it), in a frozen-camera state at its fixed formation offset; failing that on the last candidate
 * (or onto the creature standing at the spot found), or at the level start (locator 7, 16 points around it). */
void PlayerRespawnPlace(int32_t player)
{
    GDL_SAVED_OWN(0x40FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 fp (saved_width_own.py) */
    gaddr self = PlayerRec(player), frame, other;
    uint8_t *s = gdl_host(self);
    int32_t found = -1, rnd, k, n;
    float half;
    float *try_pos, *out, *mat, *tmp;

    frame = gdl_guest_frame(0xE8);
    GVAR(int32_t, frame + 0xE8) = player; /* the original keeps a0 in its home slot */
    GVAR(int32_t, frame + 0x98) = -1;
    GVAR(int32_t, frame + 0x90) = -1;
    try_pos = GPTR(float, frame + 0x30);
    out = GPTR(float, frame + 0x40);
    mat = GPTR(float, frame + 0x60);
    tmp = GPTR(float, frame + 0x84);
    if (GVAR(int32_t, G_LEVEL_MODE_T) < 0) {
        gdl_guest_frame_release();
        return;
    }
    PLR(s, gaddr, PL_SURFACE) = 0;
    WorldAttachFromNode(self + 0xC, self + 0x7D4, self + 0x7C8);
    rnd = RandInt(4);
    GVAR(int32_t, frame + 0x94) = rnd;
    if (GVAR(int32_t, G_GAME_STATE_T) == 0x400B || GVAR(int32_t, G_CAMERA_FREEZE_T) != 0) {
        for (k = 0; k < 4; k++) {
            uint8_t *q;
            int32_t st;
            if (k == player) continue;
            q = gdl_host(PlayerRec(k));
            st = PLR(q, int32_t, 0xC8);
            if ((st == 1 || st == 6) && (PLR(q, uint16_t, PL_FLAGS_8FE) & 0x20) == 0) break;
        }
        if (k < 4) {
            uint8_t *o;
            const float *tab = GPTR(const float, G_RESPAWN_OFFSETS);
            float dx, dz, ang = 0.0f, c, sn, t;
            other = PlayerRec(k);
            o = gdl_host(other);
            PLR(o, float, PL_FLOOR_Y) = PLR(o, float, 0x38);
            MatCopy3x4(GPTR(const float, other + PL_MATRIX), GPTR(float, self + PL_MATRIX));
            PLR(s, float, 0xA4) = PLR(o, float, 0xA4);
            PLR(s, float, 0xA8) = PLR(o, float, 0xA8);
            PLR(s, float, 0xAC) = PLR(o, float, 0xAC);
            half = PLR(o, float, PL_RADIUS) + 0.5f;
            try_pos[0] = PLR(o, float, 0x50);
            try_pos[1] = PLR(o, float, 0x54);
            try_pos[2] = PLR(o, float, 0x58);
            dx = (tab[player * 2] - tab[k * 2]) * half;
            dz = (tab[player * 2 + 1] - tab[k * 2 + 1]) * half;
            if (GVAR(gaddr, G_TRANSMITTER_A_T) != 0) ang = GVAR(float, GVAR(gaddr, G_TRANSMITTER_A_T) + 0x14);
            c = gdl_cosf(ang);
            t = dx * c;
            sn = gdl_sinf(ang);
            try_pos[0] = try_pos[0] + (dz * sn + t);
            sn = gdl_sinf(ang);
            t = -dx * sn;
            c = gdl_cosf(ang);
            try_pos[2] = try_pos[2] + (dz * c + t);
            if (PlayerSpawnTryAt(other, self, frame + 0x30, frame + 0x40, frame + 0x90, 1)) found = k;
        }
    }
    if (found == -1) {
        for (n = 0; n < 4; n++) {
            uint8_t *o;
            int32_t st, j;
            const float *ring = GPTR(const float, G_RESPAWN_RING);
            float *from = GPTR(float, frame + 0x20);
            gaddr surf;
            k = (rnd + n) % 4;
            if (k == player) continue;
            other = PlayerRec(k);
            o = gdl_host(other);
            st = PLR(o, int32_t, 0xC8);
            if (!(st == 1 || st == 6 || st == 10)) continue;
            if (PLR(o, gaddr, 0xC) == 0) continue;
            GVAR(int32_t, frame + 0x98) = k;
            if (PLR(o, uint16_t, PL_FLAGS_8FE) & 0x20) {
                from[0] = PLR(o, float, PL_POS_ALT); from[1] = PLR(o, float, PL_POS_ALT + 4); from[2] = PLR(o, float, PL_POS_ALT + 8);
            } else {
                from[0] = PLR(o, float, 0x34); from[1] = PLR(o, float, 0x38); from[2] = PLR(o, float, 0x3C);
            }
            PLR(o, gaddr, PL_SURFACE) = (gaddr)CollProbeVertical(frame + 0x20, G_RESPAWN_PROBE, 0.5f, 4.0f, -10.0f, 1, 1);
            surf = GVAR(gaddr, G_RESPAWN_PROBE + 0x34);
            PLR(o, uint32_t, PL_SURFACE_FLAGS) = surf != 0 ? GVAR(uint32_t, surf + 0x10) : 0;
            PLR(o, float, PL_FLOOR_Y) = GVAR(float, G_RESPAWN_PROBE + 0x28);
            MatCopy3x3(GPTR(const float, other + PL_MATRIX), GPTR(float, self + PL_MATRIX));
            PLR(s, float, 0x34) = from[0];
            PLR(s, float, 0x38) = from[1];
            PLR(s, float, 0x3C) = from[2];
            PLR(s, float, 0xA4) = PLR(o, float, 0xA4);
            PLR(s, float, 0xA8) = PLR(o, float, 0xA8);
            PLR(s, float, 0xAC) = PLR(o, float, 0xAC);
            half = PLR(o, float, PL_RADIUS) + 0.5f;
            for (j = 0; j < 16; j++) {
                float bx = PLR(o, float, 0x50), bz = PLR(o, float, 0x58);
                try_pos[0] = bx;
                try_pos[1] = PLR(o, float, 0x54);
                try_pos[0] = ring[j * 2] * half + bx;
                try_pos[2] = bz;
                try_pos[2] = ring[j * 2 + 1] * half + bz;
                if (PlayerSpawnTryAt(other, self, frame + 0x30, frame + 0x40, frame + 0x90, 1)) {
                    found = k;
                    break;
                }
            }
            if (found >= 0) {
                MBNodeReparent(PLR(s, gaddr, 0xC), GVAR(gaddr, PLR(o, gaddr, 0xC) + 0x18));
                PLR(s, gaddr, PL_SURFACE) = PLR(o, gaddr, PL_SURFACE);
                break;
            }
        }
    }
    if (found < 0) {
        int32_t last = GVAR(int32_t, frame + 0x98);
        if (last >= 0) {
            uint8_t *o;
            int32_t creature = GVAR(int32_t, frame + 0x90);
            other = PlayerRec(last);
            o = gdl_host(other);
            MatCopy3x4(GPTR(const float, other + PL_MATRIX), GPTR(float, self + PL_MATRIX));
            PLR(s, float, 0xA4) = PLR(o, float, 0xA4);
            PLR(s, float, 0xA8) = PLR(o, float, 0xA8);
            PLR(s, float, 0xAC) = PLR(o, float, 0xAC);
            if (creature >= 0) {
                uint32_t st[3] = { 0, 0, 1 };
                PLR(s, float, 0x34) = out[0];
                PLR(s, float, 0x38) = out[1];
                PLR(s, float, 0x3C) = out[2];
                guest(FN_CREATURE_PUSH, G_CREATURES + (uint32_t)creature * 0x368u, 0x461C3C00u, (uint32_t)-2, 0, 3, st);
            } else {
                float y = CollFloorHeight(self + 0x34, PLR(s, float, 0x38), 0.5f, 1);
                PLR(s, float, PL_FLOOR_Y) = y;
                PLR(s, float, 0x38) = y;
                MBNodeReparent(PLR(s, gaddr, 0xC), GVAR(gaddr, PLR(o, gaddr, 0xC) + 0x18));
                PLR(s, gaddr, PL_SURFACE) = PLR(o, gaddr, PL_SURFACE);
                guest(FN_DEBUG_PRINTF_T, STR_NO_START, 0, 0, 0, 0, 0);
            }
            PLR(s, int32_t, PL_SPAWN_224) = 0;
        } else {
            /* the level start: locator 7, or 16 points around it, or the second locator 7 position */
            const float *ring = GPTR(const float, G_RESPAWN_RING);
            const float *start = GPTR(const float, G_LOCATOR7_POS_A_T);
            int32_t ok, j = 0;
            float y;
            MatCopy3x4(GPTR(const float, G_MAT_IDENTITY_T), mat);
            MatRotateY(GVAR(float, G_LOCATOR7_ANGLE_T), mat);
            half = PLR(s, float, PL_RADIUS) + 0.5f;
            try_pos[2] = start[2];
            try_pos[0] = start[0];
            try_pos[1] = start[1];
            ok = PlayerSpawnFloorCheck(frame + 0x30, half);
            while (!ok && j < 16) {
                float x0 = ring[j * 2], z0 = ring[j * 2 + 1];
                float sx = start[0], sy = start[1], sz = start[2];
                try_pos[0] = sx;
                try_pos[1] = sy;
                try_pos[2] = sz;
                try_pos[0] = x0 * half + sx;
                try_pos[2] = z0 * half + sz;
                j++;
                ok = PlayerSpawnFloorCheck(frame + 0x30, half);
            }
            if (!ok) {
                const float *b = GPTR(const float, G_LOCATOR7_POS_B_T);
                try_pos[0] = b[0];
                try_pos[1] = b[1];
                try_pos[2] = b[2];
            }
            tmp[2] = try_pos[2];
            tmp[0] = try_pos[0];
            tmp[1] = try_pos[1];
            y = CollFloorHeight(frame + 0x84, try_pos[1], 0.5f, 1);
            tmp[1] = y;
            PLR(s, float, PL_FLOOR_Y) = y;
            MatCopy3x4(mat, GPTR(float, self + PL_MATRIX));
            PLR(s, int32_t, 0xA4) = 0;
            PLR(s, int32_t, 0xAC) = 0;
            PLR(s, float, 0xA8) = GVAR(float, G_LOCATOR7_ANGLE_T);
            PLR(s, int32_t, PL_SPAWN_224) = 0;
        }
    } else if (GVAR(int32_t, G_GAME_STATE_T) == 0x400B) {
        MatCopy3x4(GPTR(const float, G_MAT_IDENTITY_T), mat);
        MatRotateY(GVAR(float, G_LOCATOR7_ANGLE_T), mat);
        MatCopy3x3(mat, GPTR(float, self + PL_MATRIX));
        PLR(s, int32_t, 0xA4) = 0;
        PLR(s, int32_t, 0xAC) = 0;
        PLR(s, float, 0xA8) = GVAR(float, G_LOCATOR7_ANGLE_T);
        PLR(s, int32_t, PL_SPAWN_224) = 0;
    } else {
        PLR(s, int32_t, PL_SPAWN_224) = 0;
    }
    PlayerFloorAttach(self, 0);
    gdl_guest_frame_release();
}

/* 0x80038C44: size the four player data buffers for the largest "pdata/<char>.wad" of the 16 characters (a missing
 * file is reported) and mark them empty. */
void PlayerDataOpen(void)
{
    GDL_SAVED_OWN(0x007F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 (saved_width_own.py) */
    int32_t largest = 0, i;
    for (i = 0; i < 16; i++) {
        guest(FN_SPRINTF_T, G_PDATA_PATH, STR_PDATA_WAD, STR_CHAR_DIRS_T + (uint32_t)i * 4u, 0, 0, 0);
        if (guest(FN_FILE_EXISTS_T, STR_PDATA_DIR, G_PDATA_PATH, 0, 0, 0, 0) != 0) {
            int32_t size = (int32_t)guest(FN_FILE_SIZE_T, STR_PDATA_DIR, G_PDATA_PATH, 0, 0, 0, 0);
            if (largest < size) largest = size;
        } else {
            guest(FN_DEBUG_PRINTF_T, STR_NO_PDATA, G_PDATA_PATH, 0, 0, 0, 0);
        }
    }
    for (i = 0; i < 4; i++) {
        GVAR(gaddr, G_PDATA_BUFFERS + (uint32_t)i * 4u) = guest(FN_MEM_ALLOC_T, (uint32_t)largest, 0, 0, 0, 0, 0);
        GVAR(int32_t, G_PDATA_CHAR + (uint32_t)i * 4u) = -1;
    }
    GVAR(int32_t, G_PDATA_SIZE) = largest;
}

/* 0x80038D50: bind the SFXX names of player `player` (effects, textures, sounds). */
void PlayerDataBind(int32_t player)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    PlayerData *pd = PlayerDataOf(player);
    PlayerFxResolveAll(PlayerRec(player), pd->fx, pd->fx_count, GVAR(gaddr, PlayerFiles(player) + 0x38));
    PlayerDataOf(player)->bound = 1;
}

/* 0x80038DD8: load "pdata/<char>.wad" of `character` into the buffer of `player` unless it is already there, find its
 * PDAT/SFXX/DAMG blocks; with bind, bind the SFXX names (once). */
void PlayerDataLoad(int32_t player, int32_t character, int32_t bind)
{
    GDL_SAVED_OWN(0x007F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 (saved_width_own.py) */
    gaddr slot = G_PDATA_CHAR + (uint32_t)player * 4u;
    if (player < 0 || character < 0)
        return;
    if (GVAR(int32_t, slot) != character) {
        gaddr dir, value, buf_slot = G_PDATA_BUFFERS + (uint32_t)player * 4u, data_slot = G_PLAYER_DATA_T + (uint32_t)player * 4u;
        guest(FN_SPRINTF_T, G_PDATA_PATH, STR_PDATA_WAD, STR_CHAR_DIRS_T + (uint32_t)character * 4u, 0, 0, 0);
        if (guest(FN_FILE_EXISTS_T, STR_PDATA_DIR, G_PDATA_PATH, 0, 0, 0, 0) == 0) {
            guest(FN_FATAL_ERROR_T, STR_NO_PDATA, G_PDATA_PATH, 0, 0, 0, 0);
            return;
        }
        guest(FN_FILE_LOAD_T, STR_PDATA_DIR, G_PDATA_PATH, GVAR(uint32_t, G_PDATA_SIZE), GVAR(gaddr, buf_slot), 0, 0);
        dir = gdl_guest_alloca(0x10);
        value = gdl_guest_alloca(0x10);
        ResDirBind(dir, GVAR(gaddr, buf_slot));
        GVAR(gaddr, data_slot) = ResDirGet(dir, 0x50444154u, value);              /* 'PDAT' */
        PlayerDataOf(player)->fx = ResDirGet(dir, 0x53465858u, value);            /* 'SFXX' */
        PlayerDataOf(player)->damage = ResDirGet(dir, 0x44414D47u, value);        /* 'DAMG' */
        PlayerDataOf(player)->bound = 0;
        GVAR(int32_t, slot) = character;
        if (bind == 0)
            return;
    } else {
        if (bind == 0)
            return;
        if (PlayerDataOf(player)->bound != 0)
            return;
    }
    PlayerDataBind(player);
}

/* 0x80038F78: release the effect definitions bound by PlayerDataBind. */
void PlayerDataUnbind(int32_t player)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    PlayerData *pd = PlayerDataOf(player);
    PlayerFxFreeAll(pd->fx, pd->fx_count);
    PlayerDataOf(player)->bound = 0;
}

/* 0x80038FBC: bind one SFXX entry.  Flash and particle entries name a texture (the player's model, then the effects
 * model); others add a custom effect from `file`.  The sound is a sound name or, for particle entries, a part of the
 * player's tree.  Entries already bound (not -1) are kept. */
void PlayerFxResolve(gaddr player, PlayerFx *fx, gaddr file)
{
    GDL_SAVED_OWN(0x000F0000u); /* raw SW/LW: s0 s1 s2 s3 (saved_width_own.py) */
    uint8_t *p = gdl_host(player);
    gaddr name = gdl_guest(fx->name);
    if (fx->effect == -1) {
        if (fx->flags & (PFX_PSYS_MASK | PFX_FLASH)) {
            int32_t model = GVAR(int32_t, PlayerFiles(PLR(p, int32_t, 0)) + 0xC);
            fx->effect = MBOX_FindTexture(name, 0, model, model, 0);
            model = GVAR(int32_t, PlayerFiles(PLR(p, int32_t, 0)) + 0x24);
            if (fx->effect == 0)
                fx->effect = MBOX_FindTexture(name, 0, model, model, 0);
        } else {
            fx->effect = EffectAddCustom(file, name, fx->depth_bias, fx->transparency);
        }
    }
    if (fx->sound == -1) {
        if (fx->flags & PFX_PSYS_MASK) {
            if (fx->sound_name[0] != 0) {
                int32_t obj, slot = PLR(p, int32_t, PL_MODEL_SLOT);
                gaddr node;
                guest(FN_SPRINTF_T, G_PDATA_PATH, STR_PART_FMT, player + PL_DIR_NAME, gdl_guest(fx->sound_name), 0, 0);
                obj = MBOX_FindObject(G_PDATA_PATH, slot, slot, 1);
                node = AtreeNodeFindByObject(PLR(p, gaddr, PL_ATREE_ROOT), (uint32_t)obj);
                fx->sound = node != 0 ? GVAR(int32_t, node) : -1;
            } else {
                fx->sound = -1;
            }
        } else if (fx->sound_name[0] != 0) {
            fx->sound = (int32_t)guest(FN_AUDIO_FIND_SOUND_T, gdl_guest(fx->sound_name), 0, 1, 0, 0, 0);
        } else {
            fx->sound = -1;
        }
    }
}

/* 0x80039144: mark `count` SFXX entries unbound, then bind them. */
void PlayerFxResolveAll(gaddr player, gaddr fx, int32_t count, gaddr file)
{
    GDL_SAVED_OWN(0x001F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 (saved_width_own.py) */
    int32_t i;
    for (i = 0; i < count; i++) {
        GPTR(PlayerFx, fx + (uint32_t)i * 0x48u)->effect = -1;
        GPTR(PlayerFx, fx + (uint32_t)i * 0x48u)->sound = -1;
    }
    for (i = 0; i < count; i++)
        PlayerFxResolve(player, GPTR(PlayerFx, fx + (uint32_t)i * 0x48u), file);
}

/* 0x800391E0: free the custom effect definitions of `count` SFXX entries (flash entries hold a texture). */
void PlayerFxFreeAll(gaddr fx, int32_t count)
{
    GDL_SAVED_OWN(0x001F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 (saved_width_own.py) */
    int32_t i;
    for (i = 0; i < count; i++) {
        PlayerFx *f = GPTR(PlayerFx, fx + (uint32_t)i * 0x48u);
        if ((f->flags & PFX_FLASH) == 0 && f->effect >= 0) {
            EffectDefClear(f->effect);
            f->effect = -1;
        }
    }
}

/* 0x8003926C (code fragment without callers): the halfword at +0x18 of effect slot `id` (in its Atree animation
 * state), -1 for a negative id. */
int32_t EffectSequence(int32_t id)
{
    if (id < 0)
        return -1;
    return GVAR(int16_t, G_EFFECTS + (uint32_t)id * 0xD8u + 0x18u);
}

/* 0x800392A0: start the player's hit flash with the entry's texture, period, rate and repeat count. */
void PlayerFxFlash(gaddr player, const PlayerFx *fx)
{
    FlashStateInit(GPTR(FlashState, player + 0x734), fx->effect, (int32_t)fx->duration, fx->rate, fx->depth_bias);
}

/* 0x800392DC: start a particle system for a particle entry, on the effect `effect`, the target record, the bound tree
 * part or the player node.  Kind 0x2000000 has other emission rates and no system is created only then; for the other
 * kinds the rates are set even when creation failed (original behaviour: a null system). */
void PlayerFxPsys(gaddr player, const PlayerFx *fx, int32_t effect)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    uint32_t kind = fx->flags & PFX_PSYS_MASK;
    int32_t texture = fx->effect;
    gaddr parent = (gaddr)fx->sound, ps;
    float duration = fx->duration;
    float rate = fx->rate * 30.0f;
    float scale = (float)fx->transparency * fbits(0x3C23D70Au); /* 0.01 */
    if ((fx->flags & PFX_ON_EFFECT) && effect >= 0) {
        parent = FxSlot(effect)->node;
    } else if ((fx->flags & PFX_TARGET) && GVAR(gaddr, G_FX_TARGET) != 0) {
        parent = GVAR(gaddr, GVAR(gaddr, G_FX_TARGET) + 0xC);
    } else if (parent == (gaddr)-1) {
        parent = GVAR(gaddr, player + 0xC);
    }
    if (kind == 0x1000000u || kind != 0x2000000u) {
        ps = guest(FN_PSYS_CREATE, G_MAT_IDENTITY_T, parent, 0, 1, 0, 0);
        guest(FN_PSYS_RATES, ps, 0x3F000000u, 0x3F000000u, 0, 0, 0);
    } else {
        ps = guest(FN_PSYS_CREATE, G_MAT_IDENTITY_T, parent, 0, 1, 0, 0);
        if (ps != 0)
            guest(FN_PSYS_RATES, ps, 0x3E4CCCCDu, 0, 0, 0, 0);
    }
    if (ps == 0) {
        guest(FN_DEBUG_PRINTF_T, STR_NO_PSYS, 0, 0, 0, 0, 0);
        return;
    }
    GVAR(float, ps + 0x60) = fx->offset[0];
    GVAR(float, ps + 0x64) = fx->offset[1];
    GVAR(float, ps + 0x68) = fx->offset[2];
    guest(FN_PSYS_TEXTURE, ps, (uint32_t)texture, 0, 0, 0, 0);
    {
        uint32_t st[1] = { gdl_fbits(rate) };
        guest(FN_PSYS_SPEEDS, ps, gdl_fbits(rate), gdl_fbits(rate), gdl_fbits(rate), 1, st);
    }
    guest(FN_PSYS_LIFE, ps, gdl_fbits(duration), 0x3D0B4396u, 0, 0, 0);
    guest(FN_PSYS_SCALE, ps, gdl_fbits(scale), 0, 0, 0, 0);
}

/* 0x800394C0: start the effect of an SFXX entry at pos and attach it (player node, its parent or first child, the
 * target record, the effect `effect`, or a fixed transform); returns the effect id or a negative value. */
int32_t PlayerFxStart(gaddr player, const PlayerFx *fx, gaddr pos, int32_t local, uint32_t flags, int32_t effect)
{
    GDL_SAVED_OWN(0x003F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 (saved_width_own.py) */
    uint32_t build, eflags;
    int32_t id;
    gaddr node;
    if (fx->effect < 0)
        return -1;
    build = (flags & PFX_BUILD_4) ? 0x80880u : 0x800u;
    if (flags & PFX_BUILD_1000) build |= 0x800000u;
    if (flags & PFX_BUILD_4000) build = (build & ~0x800u) | 0x2000u;
    eflags = (flags & PFX_FLOOR) ? 0x200000u : 0;
    if (flags & PFX_EFFECT_8000) eflags |= 0x10000u;
    if (flags & PFX_EFFECT_10000) eflags |= 0x400000u;
    id = EffectStart((uint32_t)fx->effect, pos, fx->duration, eflags, build);
    if (id < 0)
        return id;
    if (flags & PFX_NODE_XFORM) {
        EffectSetTransform(id, player + PL_MATRIX, GVAR(gaddr, player + 0xC) + 0x60);
    } else if (flags & PFX_WORLD_XFORM) {
        if ((flags & PFX_TARGET) && GVAR(gaddr, G_FX_TARGET) != 0) player = GVAR(gaddr, G_FX_TARGET);
        if (local)
            MatTransformPoint(GPTR(const float, pos), GPTR(float, pos), GPTR(const float, player + PL_MATRIX));
        EffectSetTransform(id, player + PL_MATRIX, pos);
    } else if (local) {
        gaddr parent;
        if ((flags & PFX_TARGET) && GVAR(gaddr, G_FX_TARGET) != 0) player = GVAR(gaddr, G_FX_TARGET);
        if ((flags & PFX_ON_EFFECT) && effect >= 0)
            parent = FxSlot(effect)->node;
        else if (flags & PFX_PARENT_UP)
            parent = GVAR(gaddr, GVAR(gaddr, player + 0xC) + 0x18);
        else if (flags & PFX_AT_ORIGIN)
            parent = GVAR(gaddr, player + 0xC);
        else
            parent = GVAR(gaddr, GVAR(gaddr, player + 0xC) + 0x1C);
        EffectSetParent(id, parent);
    } else if ((flags & PFX_ON_EFFECT) && effect >= 0) {
        EffectSetParent(id, FxSlot(effect)->node);
    }
    if (flags & PFX_TRAIL) {
        uint32_t st[2] = { 0x40000000u, 0x3F800000u }; /* 2.0, 1.0 */
        guest(FN_TRAIL_ADD, (uint32_t)id, GVAR(uint32_t, G_TRAIL_TEXTURE),
              GVAR(uint32_t, T_PLAYER_COLOURS + (uint32_t)GVAR(int32_t, player) * 4u), 0x40, 2, st);
    }
    node = GVAR(gaddr, FxSlot(id)->atree.root);
    if (node != 0)
        MBNodeSetBrightness(node, 0x1FF, 1);
    return id;
}

/* 0x80039758: trigger SFXX entry `index` of the player and the entries chained to it: effect at pos + offset (or at
 * the offset alone; the offset is rotated into the player's frame unless local), hit flash or particle system, its
 * sound, a camera shake and a level event.  Returns the effect id of this entry, -1 when none.  The chained entries
 * get this entry's effect as their `effect`. */
int32_t PlayerFxTrigger(gaddr player, int32_t index, gaddr pos, int32_t local, int32_t effect)
{
    GDL_SAVED_OWN(0x007F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 (saved_width_own.py) */
    gaddr frame, fxa;
    PlayerFx *fx;
    uint32_t flags;
    int32_t ret = -1;
    float *at, *off;
    if (index < 0)
        return -1;
    frame = gdl_guest_frame(0x88);
    at = GPTR(float, frame + 0x48);
    off = GPTR(float, frame + 0x58);
    fxa = FxEntry(GVAR(int32_t, player), index);
    fx = GPTR(PlayerFx, fxa);
    flags = fx->flags;
    if (flags & PFX_HIDE_MODEL) {
        if (GVAR(int32_t, G_GAME_MODE_T) == 2) {
            gdl_guest_frame_release();
            return -1;
        }
        MBNodeSetFlags(GVAR(gaddr, player + 0xC), 1, 0);
        MBNodeSetFlags(GVAR(gaddr, GVAR(gaddr, player + 0xC) + 0x1C), 2, 2);
    }
    if (flags & PFX_FLASH) {
        PlayerFxFlash(player, fx);
    } else if (flags & PFX_PSYS_MASK) {
        PlayerFxPsys(player, fx, effect);
    } else if ((flags & PFX_NO_EFFECT) == 0) {
        if (local == 0) {
            MatRotateVec2(fx->offset, off, GPTR(const float, player + PL_MATRIX));
        } else {
            off[0] = fx->offset[0];
            off[1] = fx->offset[1];
            off[2] = fx->offset[2];
        }
        if (flags & PFX_AT_ORIGIN) {
            local = 1;
            at[0] = off[0]; at[1] = off[1]; at[2] = off[2];
        } else if (pos != 0) {
            const float *q = GPTR(const float, pos);
            at[0] = q[0] + off[0];
            at[1] = q[1] + off[1];
            at[2] = q[2] + off[2];
        } else {
            at[0] = off[0]; at[1] = off[1]; at[2] = off[2];
        }
        ret = PlayerFxStart(player, fx, frame + 0x48, local, flags, effect);
    }
    if (fx->sound >= 0 && (flags & PFX_PSYS_MASK) == 0)
        guest(FN_FX_SOUND, (uint32_t)fx->sound, 0xE0, frame + 0x48, 0, 0, 0); /* position unset for flash entries */
    if (flags & PFX_SHAKE) {
        CameraShakeStart(0, 0, 0x5A, gdl_bits_float(0x3DCCCCCDu), 100);
    }
    if (flags & PFX_LEVEL_EVENT)
        ItemLevelEvent();
    if (fx->next >= 0)
        PlayerFxTrigger(player, fx->next, pos, local, ret);
    gdl_guest_frame_release();
    return ret;
}

/* 0x800399C4: the player's aim direction times scale: facing x and z, the vertical aim (on surfaces with flag 0x8
 * limited to 0.707 and, when positive, raised to at least 0.5). */
void PlayerAimVector(gaddr player, float scale, float *out)
{
    uint8_t *p = gdl_host(player);
    float y = PLR(p, float, PL_AIM_Y), x, z;
    if (PLR(p, uint32_t, PL_SURFACE_FLAGS) & 8u) {
        if (!(y <= fbits(0x3F34FDF4u))) y = fbits(0x3F34FDF4u); /* 0.707 */
        if (0.0f < y && !(0.5f <= y)) y = 0.5f;
    }
    x = PLR(p, float, 0x28);
    z = PLR(p, float, 0x30);
    x = x * scale;
    out[0] = x;
    out[1] = y * scale;
    out[2] = z * scale;
}

/* 0x80039A54: start the effect of DAMG entry `damage` (its SFXX entry at the entry's offset, plus extra) and give it
 * the attack: hit flags by type, damage, area, mode, gravity, impact sounds, spin and motion along the aim.
 * Returns the effect id or a negative value. */
int32_t PlayerDamageFx(gaddr player, gaddr damage, int32_t local, gaddr extra)
{
    GDL_SAVED_OWN(0x007F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 (saved_width_own.py) */
    PlayerDamageDef *d = GPTR(PlayerDamageDef, damage);
    int32_t index = GVAR(int32_t, player), id;
    gaddr frame = gdl_guest_frame(0x70), fxa;
    float *pos = GPTR(float, frame + 0x18), *vel = GPTR(float, frame + 0x28), *spin = GPTR(float, frame + 0x38);
    const float *m = GPTR(const float, player + PL_MATRIX);
    uint32_t eflags = 0, motion_vel = 0, motion_spin = 0;
    uint16_t t;
    Effect *e;

    if (local) {
        pos[0] = d->offset[0]; pos[1] = d->offset[1]; pos[2] = d->offset[2];
        if (extra != 0) {
            MatInverseTransformPoint(GPTR(const float, extra), GPTR(float, extra), m);
            goto add_extra;
        }
    } else if (extra != 0) {
        MatRotateVec2(d->offset, pos, m);
    add_extra:
        pos[0] = GPTR(float, extra)[0] + pos[0];
        pos[1] = GPTR(float, extra)[1] + pos[1];
        pos[2] = GPTR(float, extra)[2] + pos[2];
    } else {
        MatTransformPoint(d->offset, pos, m);
    }
    id = PlayerFxTrigger(player, d->fx, frame + 0x18, local, -1);
    if (id < 0) {
        gdl_guest_frame_release();
        return id;
    }
    fxa = FxEntry(index, d->fx);
    t = (uint16_t)(d->type - 2);
    switch ((int16_t)t) {
    case 0: eflags = 0x0E; break;            /* type 2 */
    case 1: eflags = 0x3A; break;            /* type 3 */
    case 2: case 4: case 5: case 7: eflags = 0x2A; break; /* types 4, 6, 7, 9 */
    default: break;                          /* types 5, 8 and the rest */
    }
    eflags |= 0x100;
    if (d->flags & PDMG_NO_BIT4) eflags &= ~4u;
    if (d->mode & 0x20000u) eflags |= 0x20000u;
    e = FxSlot(id);
    e->flags |= eflags;
    if ((GPTR(PlayerFx, fxa)->flags & PFX_FLOOR) && d->sound < 0)
        EffectSnapToFloor(id, e->node + 0x3C);
    if (d->angle_y != 0.0f)
        MatRotateY(d->angle_y, GPTR(float, FxSlot(id)->node + 0x3C));
    if (d->angle_x != 0.0f)
        MatRotateX(d->angle_x, GPTR(float, FxSlot(id)->node + 0x3C));
    if (!(0.0f <= d->damage)) {
        if (d->sound >= 0) {
            PlayerFx *s = GPTR(PlayerFx, FxEntry(index, d->sound));
            EffectSetSoundUser(id, s->effect, (uint32_t)s->sound, (uint32_t)s->sound);
        }
        gdl_guest_frame_release();
        return id;
    }
    e = FxSlot(id);
    e->param_98 = d->damage;
    e->gravity = d->gravity;
    e->param_a4 = d->area;
    e->mode = d->mode;
    e->size_rate = d->count;
    if (0.0f < d->delay)
        *(float *)&e->word_5c = GVAR(float, G_ANIM_TIME_T) + d->delay;
    e->param_a8 = (int16_t)(index + 1);
    if (d->sound >= 0) {
        PlayerFx *s = GPTR(PlayerFx, FxEntry(index, d->sound));
        EffectSetSoundUser(id, s->effect, (uint32_t)s->sound, (uint32_t)s->sound);
        if (s->flags & PFX_FLOOR)
            e->flags |= 0x200000u;
    }
    if (d->spin >= 0) {
        EffectSetSpin(id, GPTR(PlayerFx, FxEntry(index, d->spin))->effect, 0, d->spin_rate);
        if (d->flags & PDMG_SPIN_8000)
            FxSlot(id)->flags |= 0x8000u;
    }
    if (0.0f < d->speed_min) {
        float min = d->speed_min, diff = d->speed_max - min;
        float speed = diff * 0.5f + min;
        if (d->flags & PDMG_OWN_DIR) {
            vel[0] = GVAR(float, player + 0x28);
            vel[1] = GVAR(float, player + 0x2C);
            vel[2] = GVAR(float, player + 0x30);
        } else {
            PlayerAimVector(player, speed, vel);
        }
        if ((int16_t)d->type == 2) {
            if (d->angle_y != 0.0f)
                VecRotateY(vel, vel, d->angle_y);
            if ((d->flags & PDMG_TILT) && d->angle_x != 0.0f)
                VecTilt(vel, vel, d->angle_x);
        }
        motion_vel = frame + 0x28;
        if (GPTR(PlayerFx, fxa)->flags & PFX_RANDOM_SPIN) {
            spin[0] = RandFloat(fbits(0x3FC90FDBu)); /* pi / 2 */
            GVAR(uint32_t, frame + 0x3C) = 0;
            spin[2] = RandFloat(fbits(0x3FC90FDBu));
            motion_spin = frame + 0x38;
        }
    }
    EffectSetMotion(id, motion_vel, motion_spin, d->lifetime, d->radius);
    if (1 < GVAR(int32_t, G_GAME_MODE_T) && (GVAR(uint32_t, G_GAME_FLAGS_T) & 2u))
        guest(FN_COLLISION_ARC, (uint32_t)id, 0, 0, 0, 0, 0);
    gdl_guest_frame_release();
    return id;
}

/* 0x80039FE0: step DAMG entry `index` and its chain over the animation interval (t0, t1] (frames): the rumble at the
 * start, the frame-1 missile event, the weapon node, and while the entry is active its effect (types other than 0, 5
 * and 10) or its missiles (type 10: a fan on the first frame of a single-frame entry, otherwise one missile every
 * `count` frames, its angle optionally ramped).  target becomes G_FX_TARGET. */
void PlayerDamageStep(gaddr player, int32_t index, float t0, float t1, gaddr target, gaddr extra)
{
    GDL_SAVED_OWN(0x40FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 fp (saved_width_own.py) */
    PlayerDamageDef *d;
    uint8_t *p = gdl_host(player);
    float last, first;
    gaddr frame;
    float *dir;
    if (index < 0)
        return;
    frame = gdl_guest_frame(0x80);
    dir = GPTR(float, frame + 0x18);
    d = GPTR(PlayerDamageDef, PlayerDataOf(GVAR(int32_t, player))->damage + (uint32_t)index * 0x58u);
    last = (float)d->last;
    first = (float)d->first;
    if (first <= t1 && (last < 0.0f || t0 < last)) {
        uint32_t strength;
        int ok = 1;
        if (d->flags & PDMG_RUMBLE_L) strength = 0xBF4CCCCDu;       /* -0.8 */
        else if (d->flags & PDMG_RUMBLE_M) strength = 0xBF19999Au;  /* -0.6 */
        else if (d->flags & PDMG_RUMBLE_S) strength = 0xBECCCCCDu;  /* -0.4 */
        else ok = 0;
        if (ok) {
            gdl_guest_regs r = { { 0 } };
            r.f12 = 0x3D088889u; /* 1/30 */
            r.f14 = strength;
            gdl_guest_call(FN_RUMBLE, &r);
            PLR(p, float, 0x754) = 2.0f;
            if (target != 0) GVAR(float, target + 0x754) = 2.0f;
        }
    }
    if (last < 0.0f) last = first;
    else last = last + 1.0f;
    if (t0 < 1.0f && 1.0f <= t1 && d->missile >= 0)
        guest(FN_MISSILE_EVENT, (uint32_t)(int32_t)d->missile, GVAR(uint32_t, player), player + 0x44, 0, 0, 0);
    if (d->flags & PDMG_WEAPON_NODE) {
        gaddr node;
        if (first <= t1 && t1 < last) {
            node = PLR(p, gaddr, PL_WEAPON_NODE);
            if (node != 0) MBNodeSetFlags(node, 2, 0);
        } else {
            node = PLR(p, gaddr, PL_WEAPON_NODE);
            if (node != 0) MBNodeClearFlags(node, 2, 0);
        }
    }
    if (d->flags & PDMG_ONE_FRAME) last = first;
    if (!(first <= t1) || !(t0 < last))
        goto chain;
    if (0.0f <= d->damage) {
        float rage = PLR(p, float, 0x75C), hold = PLR(p, float, PL_RAGE_HOLD);
        rage = rage - hold;
        PLR(p, float, PL_RAGE_HOLD) = 0.0f;
        PLR(p, float, 0x75C) = rage;
    }
    GVAR(gaddr, G_FX_TARGET) = target;
    switch ((int16_t)d->type) {
    case 0:
    case 5:
        break;
    case 2:
        PlayerDamageFx(player, gdl_guest(d), 0, extra);
        break;
    case 10: {
        int32_t fired = 0, k;
        uint32_t st[2] = { PLR(p, uint32_t, PL_POWER_FLAGS), 0 };
        if (t1 == t0)
            break;
        if (first == last) {
            /* a fan of missiles on the first frame */
            if (d->count == 0.0f) {
                VecRotateY(GPTR(const float, player + 0x28), dir, d->angle_y);
                st[0] = PLR(p, uint32_t, PL_POWER_FLAGS);
                fired = (int32_t)guest(FN_MISSILES_FIRE, player, frame + 0x18, 0xBF800000u, 0x40000000u, 2, st);
            } else {
                float f = 0.0f;
                do {
                    int32_t n;
                    VecRotateY(GPTR(const float, player + 0x28), dir, d->angle_y * f);
                    dir[0] = dir[0] * fbits(0x3E99999Au); /* 0.3 */
                    dir[1] = dir[1] * 1.5f;
                    dir[2] = dir[2] * fbits(0x3E99999Au);
                    st[0] = PLR(p, uint32_t, PL_POWER_FLAGS);
                    n = (int32_t)guest(FN_MISSILES_FIRE, player, frame + 0x18, 0x40A00000u, 0x40000000u, 2, st);
                    f = f + 1.0f / d->count;
                    fired += n;
                } while (f < 1.0f);
            }
        } else {
            float angle;
            if (0.0f < d->count) {
                float r = gdl_fmodf(t1 - first, d->count);
                if ((int32_t)r != 0)
                    break;
            }
            angle = d->angle_y;
            if (d->flags & (PDMG_RAMP | PDMG_RAMP_DOWN)) {
                float f;
                if (first < last) f = (t1 - first) / (last - first);
                else f = 1.0f;
                if (d->flags & PDMG_RAMP_DOWN) f = 1.0f - f;
                angle = angle * f;
            }
            VecRotateY(GPTR(const float, player + 0x28), dir, angle);
            dir[1] = 1.0f;
            dir[0] = dir[0] * d->offset[0];
            dir[1] = d->offset[1];
            dir[2] = dir[2] * d->offset[2];
            st[0] = PLR(p, uint32_t, PL_POWER_FLAGS);
            fired = (int32_t)guest(FN_MISSILES_FIRE, player, frame + 0x18, 0xBF800000u, 0x40000000u, 2, st);
            for (k = 0; k < fired; k++) {
                int32_t eid = GVAR(int32_t, G_MISSILE_IDS + (uint32_t)k * 4u);
                Effect *e;
                if (eid < 0) continue;
                e = FxSlot(eid);
                if (0.0f < d->lifetime)
                    e->lifetime = e->lifetime * d->lifetime;
                if ((d->flags & PDMG_NO_TRAIL) && e->trail != 0) {
                    MBPolyFree(GPTR(MBPoly, e->trail));
                    e->trail = 0;
                }
            }
            if (!(t1 <= first + 1.0f))
                fired = 0;
        }
        if (0 < fired && (PLR(p, uint32_t, PL_POWER_FLAGS) & 0x100000u))
            guest(FN_POWER_USE_T, player, 5, 0x100000u, 0x3F800000u, 0, 0);
        break;
    }
    default:
        PlayerDamageFx(player, gdl_guest(d), 1, extra);
        break;
    }
chain:
    if (d->next >= 0)
        PlayerDamageStep(player, d->next, t0, t1, target, extra);
    gdl_guest_frame_release();
}

/* 0x8003A5B4: forget the item, weapon and power-up tree files (texture sets -1). */
void ItemTreesReset(void)
{
    GVAR(gaddr, G_ITEMS_TREE_COMMON_T) = 0;
    GVAR(int32_t, G_ITEMS_TEXMOD_COMMON_T) = -1;
    GVAR(gaddr, G_ITEMS_TREE_LEVEL_T) = 0;
    GVAR(int32_t, G_ITEMS_TEXMOD_LEVEL_T) = -1;
    GVAR(gaddr, G_WEAPONS_TREE_T) = 0;
    GVAR(int32_t, G_WEAPONS_TEXMOD_T) = -1;
    GVAR(gaddr, G_POWERUPS_TREE_T) = 0;
    GVAR(int32_t, G_POWERUPS_TEXMOD_T) = -1;
}

/* 0x8003A5FC: start a level's item set: a new root node for the items (flag 4) and empty item, world-object and exit
 * tables; the item random seed comes from the CPU counter. */
void ItemsLevelReset(void)
{
    gaddr node = MBNewNode(GVAR(gaddr, G_MB_LAYER_WORLD_T), G_MAT_IDENTITY_T, 1);
    GVAR(gaddr, G_ITEM_ROOT_NODE_T) = node;
    MBNodeSetFlags(node, 4, 0);
    GVAR(gaddr, G_ITEMS) = 0;
    GVAR(int32_t, G_ITEM_COUNT_T) = 0;
    GVAR(int32_t, G_ITEM_CAPACITY_T) = 0;
    GVAR(int32_t, G_ITEM_SEARCH_T) = 0;
    GVAR(int32_t, G_WOBJ_COUNT_T) = 0;
    GVAR(int32_t, G_ITEMS_CD70) = 0;
    GVAR(int32_t, G_ITEMS_C488) = 0;
    GVAR(uint32_t, G_EXIT_POS_T) = 0;
    GVAR(uint32_t, G_EXIT_POS_T + 4) = 0;
    GVAR(uint32_t, G_EXIT_POS_T + 8) = 0;
    GVAR(gaddr, G_EXIT_ITEM_T) = 0;
    GVAR(uint32_t, G_ITEM_SEED_T) = guest(FN_READ_CP0_T, 0, 0, 0, 0, 0, 0);
    GVAR(int32_t, G_LEVEL_EVENT_COUNT_T) = 0;
    GVAR(int32_t, G_LEVEL_EVENT_SEEN_T) = 0;
}
