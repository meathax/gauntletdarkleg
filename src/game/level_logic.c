/* Module "level_logic" (0x8002394C .. 0x800255D8): HUD extras of the players,
 * attaching players to moving nodes, the enemy type table, the milestone
 * route, enemy target selection and the per-level enemy resets.  See
 * level_logic.h. */
#include "gdl_fp.h"
#include "ui/select_screens.h" /* HudNumbersDraw called as C (harness owner round 5) */
#include "game/world.h" /* world module called as C (harness owner round 5) */
#include "game/camera.h" /* camera module called as C (harness owner round 5) */
#include "level_logic.h"
#include "pickups_hud.h"
#include "engine/mb_tree.h"
#include "math/gdl_math.h"
#include "libc/gdl_libc.h"
#include "libm/gdl_libm.h"
#include "game/collision.h"
#include "game/frame_misc.h"
#include "ui/text.h"

#define PLAYER(i) (G_PLAYERS + (uint32_t)(i) * PLAYER_STRIDE)
#define CREATURE(i) (G_CREATURES + (uint32_t)(i) * CREATURE_STRIDE_LL)
#define MILESTONE(i) (G_LL_MILESTONES + (uint32_t)(i) * MILESTONE_STRIDE)
#define I32(a) GVAR(int32_t, a)
#define U32(a) GVAR(uint32_t, a)
#define F32(a) GVAR(float, a)
#define BLIT(a) GPTR(MBBlit, a)
/* the five rows of G_HUD_BLITS_E (gaddr[11][4], one column per player) used here */
#define HUD_E(row, player) (G_HUD_BLITS_E + (uint32_t)(row) * 16u + (uint32_t)(player) * 4u)

static float from_bits(uint32_t u) { return gdl_bits_float(u); }
#define F_PI from_bits(0x40490FDBu)      /* 3.1415927 */
#define F_MINUS_PI from_bits(0xC0490FDBu)
#define F_TWO_PI from_bits(0x40C90FDBu)
#define F_FAR from_bits(0x47C35000u)     /* 100000: "no candidate yet" */
#define F_TWO_THIRDS from_bits(0x3F2AC083u) /* 0.667 */
#define F_ONE_THIRD from_bits(0x3EAA7EFAu)  /* 0.333 */

/* Distance from b to a, with the library sqrtf as the original's fallback
 * for a NaN result of the sqrt instruction; *dy_out gets a.y - b.y. */
static float distance3(const float *a, const float *b, float *dy_out)
{
    float dx = a[0] - b[0];
    float dy = a[1] - b[1];
    float dz = a[2] - b[2];
    float sum = dx * dx + dy * dy + dz * dz;
    float d = __builtin_sqrtf(sum);

    if (d != d)
        d = gdl_call_f1(FN_SQRTF_LL, sum);
    if (dy_out)
        *dy_out = dy;
    return d;
}

/* Debug text at a text column and row (game_services_800c41b8, variadic);
 * `arg` goes in a3 and, with nwords = 1, `extra` in the first stack word of
 * the caller's guest frame.  The text it formats depends on stale stack
 * contents below the caller (seen in HudUpdatePlayers cases: a digit in place
 * of a space when the call ran at another stack pointer; overwriting the
 * frame words after the argument changes nothing), so the callers run it at
 * the original's stack pointer: they hold the original's frame. */
static void debug_text(int32_t col, int32_t row, gaddr fmt, uint32_t arg, uint32_t extra, uint32_t nwords)
{
    gdl_guest_regs r = { { (uint32_t)col, (uint32_t)row, fmt, arg } };
    r.stack[0] = extra;
    r.stack_words = nwords;
    gdl_guest_call(FN_DEBUG_TEXT, &r);
}

/* 0x8002394C  Debug overlay of one player in a level: the floor name (or
 * "NO FLOOR"), the position with the screen coordinates and a counter.  The
 * floor name is passed as the format (with a stale a3). */
void DebugDrawPlayerFloor(int32_t player)
{
    GDL_SAVED_OWN(0x000F0000u); /* raw SW/LW: s0 s1 s2 s3 (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(0x48);
    gaddr p = PLAYER(player);
    gaddr name;
    int32_t col;

    /* the column table is copied into the frame (+0x18) and indexed there */
    for (uint32_t k = 0; k < 4; k++)
        I32(frame + 0x18u + 4u * k) = I32(G_LL_DEBUG_COLUMNS + 4u * k);
    if (I32(G_GAME_STATE) != 0x400F) {
        gdl_guest_frame_release();
        return;
    }
    gdl_call_i4(FN_DEBUG_TEXT_COLOUR, 0x8800, 0, 0, 0);
    ViewWorldToScreenF(0, GPTR(float, frame + 0x28), GPTR(float, frame + 0x2C), GPTR(float, p + PLR_SCREEN_POINT));
    I32(G_LL_DEBUG_TEXT_FLAG) = 1;
    name = STR_NO_FLOOR;
    if (U32(p + PLR_FLOOR_NAME) != 0 && F32(G_LL_MOVES + (uint32_t)player * 0x1Cu + 0x18u) != 0.0f) {
        name = U32(p + PLR_FLOOR_NAME);
    } else if (U32(p + PLR_FLOOR_NAME2) != 0) {
        name = U32(p + PLR_FLOOR_NAME2);
    }
    col = I32(frame + 0x18u + 4u * (uint32_t)player);
    debug_text(col, 0x2A, name, 0, 0, 0);
    debug_text(col, 0x2B, STR_F72_D4, U32(p + PLR_POS), (uint32_t)(int32_t)F32(frame + 0x28), 1);
    debug_text(col, 0x2C, STR_F72_D4, U32(p + PLR_POS + 4), (uint32_t)(int32_t)F32(frame + 0x2C), 1);
    debug_text(col, 0x2D, STR_F72_D2, U32(p + PLR_POS + 8), U32(p + PLR_DEBUG_938), 1);
    I32(G_LL_DEBUG_TEXT_FLAG) = 0;
    gdl_call_i4(FN_DEBUG_TEXT_COLOUR, (uint32_t)-1, 0, 0, 0);
    gdl_guest_frame_release();
}

/* 0x80023AF0  Debug overlay of the enemy targeting: for every player in
 * state 1 or 6 the number of enemies close to him and his TIME/CR value,
 * then "RAMP" and the number of active players. */
void DebugDrawTargets(void)
{
    GDL_SAVED_OWN(0x00FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(0x48);

    for (uint32_t k = 0; k < 4; k++)
        I32(frame + 0x10u + 4u * k) = I32(G_LL_DEBUG_COLUMNS + 4u * k);
    gdl_call_i4(FN_DEBUG_TEXT_COLOUR, 0x8800, 0, 0, 0);
    for (int32_t i = 0; i < 4; i++) {
        gaddr p = PLAYER(i);
        int32_t state = I32(p + PLR_STATE);

        if (state == 1 || state == 6) {
            int32_t col = I32(frame + 0x10u + 4u * (uint32_t)i);
            debug_text(col, 0x2B, STR_TARGET, U32(p + PLR_TARGETED), 0, 0);
            debug_text(col, 0x2C, STR_TIME_CR, U32(p + PLR_TIME_CR), 0, 0);
        }
    }
    debug_text(0x1E, 0x2B, STR_RAMP, 0, 0, 0);
    debug_text(0x1F, 0x2C, STR_D2, U32(G_ACTIVE_PLAYERS), 0, 0);
    gdl_call_i4(FN_DEBUG_TEXT_COLOUR, (uint32_t)-1, 0, 0, 0);
    gdl_guest_frame_release();
}

/* 0x80023C24  Number of bits set among bits 0..12 of the player's item bits. */
int32_t PlayerItemBitCount(int32_t player)
{
    uint32_t bits = U32(PLAYER(player) + PLR_ITEM_BITS);
    int32_t n = 0;

    for (int32_t k = 0; k < 13; k++)
        if ((bits & (1u << k)) != 0)
            n++;
    return n;
}

/* 0x80023C84  While the item timer runs: show each playing player's item
 * count ("x%d") with its icon (row 8 of HUD_BLITS_E) and the HUD_BLITS_C
 * icons of the bits in +0x7BC, and the HUD_BLITS_B icons of the bits in
 * +0x7B8; otherwise hide them all. */
void HudUpdateItemIcons(void)
{
    GDL_SAVED_OWN(0x40FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 fp (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(0x40);
    int32_t timer = I32(G_ITEM_ICON_TIMER);

    if (timer <= 0) {
        for (int32_t i = 0; i < 4; i++) {
            if (U32(HUD_E(8, i)) != 0)
                BLIT(U32(HUD_E(8, i)))->hidden = 1;
            for (int32_t k = 0; k < 8; k++) {
                gaddr b = U32(G_HUD_BLITS_C + (uint32_t)i * 0x20u + (uint32_t)k * 4u);
                if (b != 0)
                    BLIT(b)->hidden = 1;
            }
        }
        gdl_guest_frame_release();
        return;
    }
    timer -= I32(G_FIELDS_THIS_FRAME);
    I32(G_ITEM_ICON_TIMER) = timer;
    if (timer < 0)
        I32(G_ITEM_ICON_TIMER) = 0;
    for (int32_t i = 0; i < 4; i++) {
        gaddr p = PLAYER(i);
        int32_t state = I32(p + PLR_STATE);

        if (state == 1 || state == 4 || state == 6 || state == 7) {
            int32_t count;
            if (U32(HUD_E(8, i)) != 0)
                BLIT(U32(HUD_E(8, i)))->hidden = 0;
            count = PlayerItemBitCount(i);
            /* Center single- and double-digit counts in the same space beside the rune. */
            const float scale = 1.10f;
            GVAR(float, frame + 0x10) = scale;
            GVAR(gaddr, frame + 0x14) = STR_X_D;
            GVAR(int32_t, frame + 0x18) = count;
            const int32_t centre = GVAR(uint16_t, G_POPUP_COLUMN_X + (uint32_t)i * 2u) + 0x17;
            TextPrintfScaled(-centre, 0x126, 1, 0x00FF00FFu, scale, STR_X_D);
            for (int32_t k = 0; k < 8; k++) {
                gaddr b = U32(G_HUD_BLITS_C + (uint32_t)i * 0x20u + (uint32_t)k * 4u);
                if (b != 0)
                    BLIT(b)->hidden = (uint8_t)(((I32(p + PLR_ITEM_BITS2) >> k) ^ 1) & 1);
            }
        } else {
            if (U32(HUD_E(8, i)) != 0)
                BLIT(U32(HUD_E(8, i)))->hidden = 1;
            for (int32_t k = 0; k < 8; k++) {
                gaddr b = U32(G_HUD_BLITS_C + (uint32_t)i * 0x20u + (uint32_t)k * 4u);
                if (b != 0)
                    BLIT(b)->hidden = 1;
            }
        }
        if ((I32(G_GAME_STATE) & 0x8000) == 0 && (state == 1 || state == 7)) {
            for (int32_t k = 0; k < 12; k++) {
                gaddr b = U32(G_HUD_BLITS_B + (uint32_t)i * 0x30u + (uint32_t)k * 4u);
                if (b != 0)
                    BLIT(b)->hidden = (U32(p + PLR_ITEM_BITS) & (1u << k)) == 0;
            }
        }
    }
    gdl_guest_frame_release();
}

/* 0x80023F04  Per-frame HUD update of one player (player >= 0, only when
 * present) or of all four (player < 0; then also the sound debug overlay
 * and the item icons).  Nothing in the attract sequence.  Ends by moving the
 * "IT" marker above the column of the player who is IT. */
void HudUpdatePlayers(int32_t player)
{
    GDL_SAVED_OWN(0x40FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 fp (saved_width_own.py) */
    /* the original's frame, so that the guest routines called from here run
     * at the original's stack pointer (see debug_text) */
    gaddr frame = gdl_guest_frame(0x38);
    int32_t targets_overlay = 0;
    int32_t i, end;

    (void)frame;
    if ((I32(G_GAME_STATE) & 0x8000) != 0 && I32(G_LL_ATTRACT) != 0) {
        gdl_guest_frame_release();
        return;
    }
    if (player < 0) {
        i = 0;
        end = 4;
        if (I32(G_LL_DEBUG_TARGETS) != 0 && (U32(G_GAME_FLAGS) & 2) != 0)
            targets_overlay = -1;
    } else {
        if ((U32(G_PLAYERS_IN_GAME) & (1u << (player & 31))) == 0) {
            gdl_guest_frame_release();
            return;
        }
        i = player;
        end = player + 1;
    }
    for (; i < end; i++) {
        gaddr p = PLAYER(i);
        int32_t state;

        if ((U32(G_PLAYERS_IN_GAME) & (1u << (i & 31))) == 0)
            continue;
        state = I32(p + PLR_STATE);
        if (state == 0xB)
            continue;
        if (state != 0) {
            gdl_call_i4(FN_KEY_ICON, (uint32_t)i, 0, 0, 0);
            state = I32(p + PLR_STATE);
        }
        if (state == 0) {
            if (GVAR(int16_t, p + PLR_HUD_DELAY) <= 0)
                continue;
            state = I32(p + PLR_STATE);
        }
        if (state == 4 || I32(p + PLR_HUD_ON) == 0)
            continue;
        HudNumbersDraw(i);
        if ((U32(G_GAME_FLAGS) & 2) != 0 && I32(p + PLR_STATE) == 1 && targets_overlay == 0)
            DebugDrawPlayerFloor(i);
    }
    if (targets_overlay != 0)
        DebugDrawTargets();
    if (player < 0) {
        gdl_call_i4(FN_AUDIO_DEBUG_DRAW, 0, 0, 0, 0);
        HudUpdateItemIcons();
    }
    if (U32(G_IT_BLIT) != 0) {
        MBFreeBlit(U32(G_IT_BLIT));
        U32(G_IT_BLIT) = 0;
    }
    {
        int32_t it = I32(G_IT_PLAYER);
        if (it >= 0 && (U32(G_PLAYERS_IN_GAME) & (1u << (it & 31))) != 0) {
            gaddr b = MBAddBlitByName(STR_IT, (int16_t)(GVAR(uint16_t, G_POPUP_COLUMN_X + (uint32_t)it * 2u) + 0x1A), -0x15D);
            U32(G_IT_BLIT) = b;
            BLIT(b)->width = 0x20;
            BLIT(b)->height = 0x20;
        }
    }
    gdl_guest_frame_release();
}

/* 0x80024170  Hide every HUD blit of a player (rows A..D and four rows of E;
 * these must exist) and free row 2 of E, rows 0 and 1 of E
 * (HudFreePlayerBars), then the empty routine of the missiles module. */
void HudHidePlayer(int32_t player)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    for (int32_t k = 0; k < 7; k++)
        BLIT(U32(G_HUD_BLITS_A + (uint32_t)player * 0x1Cu + (uint32_t)k * 4u))->hidden = 1;
    for (int32_t k = 0; k < 12; k++)
        BLIT(U32(G_HUD_BLITS_B + (uint32_t)player * 0x30u + (uint32_t)k * 4u))->hidden = 1;
    for (int32_t k = 0; k < 8; k++)
        BLIT(U32(G_HUD_BLITS_C + (uint32_t)player * 0x20u + (uint32_t)k * 4u))->hidden = 1;
    for (int32_t k = 0; k < 4; k++)
        BLIT(U32(G_HUD_BLITS_D + (uint32_t)player * 0x10u + (uint32_t)k * 4u))->hidden = 1;
    if (U32(HUD_E(2, player)) != 0) {
        MBFreeBlit(U32(HUD_E(2, player)));
        U32(HUD_E(2, player)) = 0;
    }
    BLIT(U32(HUD_E(3, player)))->hidden = 1;
    BLIT(U32(HUD_E(4, player)))->hidden = 1;
    BLIT(U32(HUD_E(9, player)))->hidden = 1;
    BLIT(U32(HUD_E(10, player)))->hidden = 1;
    HudFreePlayerBars(player);
    gdl_call_i4(FN_MISSILES_EMPTY, (uint32_t)player, 0, 0, 0);
}

/* 0x800242FC  Free the player's blits of rows 0 and 1 of HUD_BLITS_E. */
void HudFreePlayerBars(int32_t player)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    if (U32(HUD_E(0, player)) != 0) {
        MBFreeBlit(U32(HUD_E(0, player)));
        U32(HUD_E(0, player)) = 0;
    }
    if (U32(HUD_E(1, player)) != 0) {
        MBFreeBlit(U32(HUD_E(1, player)));
        U32(HUD_E(1, player)) = 0;
    }
}

/* 0x8002436C  Attach the player's node to `parent`: save the position, give
 * the node an identity rotation and (when given) the translation `offset`,
 * update the floor context and mark the player as attached (flag 0x20). */
void PlayerAttachToNode(gaddr player, gaddr parent, const float *offset)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    F32(player + PLR_POS_SAVE) = F32(player + PLR_POS);
    F32(player + PLR_POS_SAVE + 4) = F32(player + PLR_POS + 4);
    F32(player + PLR_POS_SAVE + 8) = F32(player + PLR_POS + 8);
    MBNodeReparent(U32(player + PLR_NODE_PTR), parent);
    MatCopy3x4(GPTR(float, G_LL_IDENTITY), GPTR(float, U32(player + PLR_NODE_PTR) + 0x3Cu));
    if (offset != 0) {
        GPTR(MBNode, U32(player + PLR_NODE_PTR))->matrix[9] = offset[0];
        GPTR(MBNode, U32(player + PLR_NODE_PTR))->matrix[10] = offset[1];
        GPTR(MBNode, U32(player + PLR_NODE_PTR))->matrix[11] = offset[2];
    }
    WorldAttachFromNode(player + PLR_NODE_PTR, player + PLR_ATTACH_B, player + PLR_ATTACH_ORIGIN);
    GVAR(uint16_t, player + PLR_FLAGS_8FE_LL) |= 0x20;
}

/* 0x80024410  Attach the player to `parent` at the position `pos` (NULL: the
 * default position) relative to its attach origin, and set flag 0x4000. */
void PlayerAttachAt(gaddr player, gaddr parent, const float *pos)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    float offset[3];

    if (pos == 0)
        pos = GPTR(float, G_LL_ATTACH_DEFAULT);
    offset[0] = pos[0] - F32(player + PLR_ATTACH_ORIGIN);
    offset[1] = pos[1] - F32(player + PLR_ATTACH_ORIGIN + 4);
    offset[2] = pos[2] - F32(player + PLR_ATTACH_ORIGIN + 8);
    PlayerAttachToNode(player, parent, offset);
    U32(player + PLR_FLAGS_860) |= 0x4000;
}

/* 0x80024484  Detach the player's node: with restore == 1 the saved position
 * comes back first; the node gets the position, the parent becomes the
 * default parent and the attached flag (0x20) is cleared. */
void PlayerDetachFromNode(gaddr player, int32_t restore)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    if (restore == 1) {
        F32(player + PLR_POS) = F32(player + PLR_POS_SAVE);
        F32(player + PLR_POS + 4) = F32(player + PLR_POS_SAVE + 4);
        F32(player + PLR_POS + 8) = F32(player + PLR_POS_SAVE + 8);
    }
    GPTR(MBNode, U32(player + PLR_NODE_PTR))->matrix[9] = F32(player + PLR_POS);
    GPTR(MBNode, U32(player + PLR_NODE_PTR))->matrix[10] = F32(player + PLR_POS + 4);
    GPTR(MBNode, U32(player + PLR_NODE_PTR))->matrix[11] = F32(player + PLR_POS + 8);
    MBNodeReparent(U32(player + PLR_NODE_PTR), U32(G_PLAYERS_NODE));
    GVAR(uint16_t, player + PLR_FLAGS_8FE_LL) &= 0xFFDF;
}

/* 0x80024504  Detach without restoring the position and clear flag 0x4000. */
void PlayerDetach(gaddr player)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    PlayerDetachFromNode(player, 0);
    U32(player + PLR_FLAGS_860) &= ~0x4000u;
}

/* 0x8002453C  Enemy type of a name (case ignored).  "BOSSGEN" is the boss
 * type of the level unless it equals the level number.  -1: unknown. */
int32_t EnemyTypeFromName(const char *name)
{
    GDL_SAVED_OWN(0x001F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 (saved_width_own.py) */
    if (gdl_strcasecmp(name, GPTR(const char, STR_LL_BOSSGEN)) == 0) {
        int32_t boss = I32(G_LL_BOSS_TYPE);
        return boss != I32(G_LEVEL_STATE) ? boss : -1;
    }
    for (uint32_t i = 0; i < ENEMY_TYPE_COUNT; i++) {
        const EnemyTypeEntry *e = GPTR(const EnemyTypeEntry, G_ENEMY_TYPES + i * 0x24u);
        if (gdl_strcasecmp(name, e->name) == 0)
            return e->type;
    }
    return -1;
}

/* 0x800245F4  File name stem of an enemy type, 0 if unknown. */
gaddr EnemyTypeName(int32_t type)
{
    for (uint32_t i = 0; i < ENEMY_TYPE_COUNT; i++)
        if (I32(G_ENEMY_TYPES + i * 0x24u) == type)
            return G_ENEMY_TYPES + i * 0x24u + 0x04u;
    return 0;
}

/* 0x80024634  Upper-case label of an enemy type, 0 if unknown. */
gaddr EnemyTypeLabel(int32_t type)
{
    for (uint32_t i = 0; i < ENEMY_TYPE_COUNT; i++)
        if (I32(G_ENEMY_TYPES + i * 0x24u) == type)
            return G_ENEMY_TYPES + i * 0x24u + 0x14u;
    return 0;
}

/* 0x80024674  Build the upper-case file name of an enemy: the type's stem,
 * then the variant (0 counts as 1) as a digit for 1..3 (and anything outside
 * 4..7) or as the letter A, B, S, F for 4..7, then "L1" if level1 is set.
 * Returns the static buffer. */
gaddr EnemyFileName(int32_t type, int32_t variant, int32_t level1)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    int32_t v = variant != 0 ? variant : 1;
    char *buf = GPTR(char, G_LL_NAME_BUF);
    gdl_guest_regs r = { { G_LL_NAME_BUF } };

    if (variant < 0 || variant < 4 || variant >= 8) {
        r.a[2] = EnemyTypeName(type);
        r.a[1] = STR_S_D;
        r.a[3] = (uint32_t)v;
    } else {
        r.a[2] = EnemyTypeName(type);
        r.a[1] = STR_S_C;
        r.a[3] = (uint32_t)(int32_t)GVAR(int8_t, G_LL_VARIANT_LETTERS + (uint32_t)v);
    }
    gdl_guest_call(FN_SPRINTF_LL, &r);
    if (level1 != 0)
        gdl_strcat(buf, GPTR(const char, STR_L1));
    for (uint32_t i = 0; i < gdl_strlen(buf); i++) {
        uint8_t c = (uint8_t)buf[i];
        if ((GVAR(uint8_t, G_LL_CTYPE + (uint32_t)(int32_t)(int8_t)c) & 2) != 0)
            buf[i] = (char)(c - 0x20);
        else
            buf[i] = (char)c;
    }
    return G_LL_NAME_BUF;
}

/* 0x80024794  Build the milestone route: start at the milestone nearest the
 * route start, then follow MilestoneFindNext (within 10 degrees) until it
 * returns a milestone already on the route. */
void MilestoneRouteBuild(void)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    int32_t cur, next;

    for (int32_t k = 127; k >= 0; k--)
        I32(G_LL_ROUTE + 4u * (uint32_t)k) = -1;
    I32(G_LL_ROUTE_COUNT) = 0;
    cur = MilestoneNearest(GPTR(float, G_LL_ROUTE_START));
    for (;;) {
        int32_t n = I32(G_LL_ROUTE_COUNT);
        I32(G_LL_ROUTE + 4u * (uint32_t)n) = cur;
        I32(G_LL_ROUTE_COUNT) = n + 1;
        next = MilestoneFindNext(cur, from_bits(0x3E32B8C3u)); /* 10 degrees */
        if (I32(G_LL_ROUTE_COUNT) > 0) {
            int32_t j, count = I32(G_LL_ROUTE_COUNT);
            for (j = 0; j < count; j++)
                if (I32(G_LL_ROUTE + 4u * (uint32_t)j) == next)
                    break;
            if (j < I32(G_LL_ROUTE_COUNT))
                return;
        }
        if (cur == next)
            return;
        cur = next;
    }
}

/* 0x80024884  Index of the nearest player in play (state 1) to the
 * creature's position, -1 if none is nearer than 100000. */
int32_t CreatureNearestPlayer(gaddr creature)
{
    GDL_SAVED_OWN(0x001F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 (saved_width_own.py) */
    float best = F_FAR;
    int32_t found = -1;

    for (int32_t i = 0; i < 4; i++) {
        gaddr p = PLAYER(i);
        float d;

        if (I32(p + PLR_STATE) != 1)
            continue;
        d = distance3(GPTR(float, creature + CRT_POS), GPTR(float, p + PLR_WORLD_POS), 0);
        if (d < best) {
            best = d;
            found = i;
        }
    }
    return found;
}

/* 0x80024974  Choose the target player of a creature.  The player who is
 * "IT" is taken whenever he can be.  Otherwise the target is re-chosen when
 * there is none, when it left play, or every eighth frame (staggered by the
 * creature index): the player in sight range with the lowest score (the
 * distance, plus his bonus beyond 5x the creature's +0x21C) inside the field
 * of view.  Type 0x1B only notes the nearest player with flag 0x80000.
 * Within 50 units the creature is close: the player's counters go up. */
void CreatureSelectTarget(int32_t index)
{
    GDL_SAVED_OWN(0x000F0000u); /* raw SW/LW: s0 s1 s2 s3 (saved_width_own.py) */
    gaddr c = CREATURE(index);
    float best_special = F_FAR;
    int32_t first;
    int32_t it;

    for (first = 0; first < 4; first++)
        if (I32(PLAYER(first) + PLR_STATE) == 1)
            break;
    if (first >= 4)
        GVAR(int16_t, c + CRT_CLOSE) = 0;
    it = I32(G_IT_PLAYER);
    if (it >= 0) {
        gaddr p = PLAYER(it);
        if (I32(p + PLR_STATE) == 1 && (U32(p + PLR_FLAGS_FC) & 4) == 0 &&
            !(I32(c + CRT_TYPE) == ENEMY_TYPE_DEATH && (U32(p + PLR_FLAGS_F8) & 0x80000) != 0)) {
            float d;
            GVAR(uint16_t, c + CRT_TARGET_PREV) = GVAR(uint16_t, c + CRT_TARGET);
            GVAR(uint16_t, c + CRT_TARGET) = GVAR(uint16_t, G_IT_PLAYER);
            d = distance3(GPTR(float, c + CRT_POS), GPTR(float, p + PLR_WORLD_POS), 0);
            F32(c + CRT_TARGET_DIST) = d;
            F32(c + CRT_TARGET_SCORE) = d + F32(PLAYER(I32(G_IT_PLAYER)) + PLR_THREAT);
            goto close_check;
        }
    }
    {
        int32_t rechoose;
        int16_t target = GVAR(int16_t, c + CRT_TARGET);

        if (target < 0)
            rechoose = 1;
        else if (I32(PLAYER(target) + PLR_STATE) != 1)
            rechoose = -1;
        else
            rechoose = (I32(G_FRAME_COUNT) & 7) == (index & 7);
        if (rechoose == 0)
            goto close_check;
    }
    GVAR(int16_t, c + CRT_TARGET_PREV) = GVAR(int16_t, c + CRT_TARGET);
    GVAR(int16_t, c + CRT_TARGET) = -1;
    F32(c + CRT_TARGET_SCORE) = F_FAR;
    F32(c + CRT_TARGET_DIST) = F_FAR;
    if (I32(c + CRT_TYPE) == ENEMY_TYPE_DEATH)
        I32(c + CRT_SPECIAL_TARGET) = -1;
    for (int32_t i = first; i < 4; i++) {
        gaddr p = PLAYER(i);
        float d, score;

        if (I32(p + PLR_STATE) != 1 || (U32(p + PLR_FLAGS_FC) & 4) != 0)
            continue;
        d = distance3(GPTR(float, c + CRT_POS), GPTR(float, p + PLR_WORLD_POS), 0);
        if (F32(c + CRT_RANGE) < d)
            continue;
        if (I32(c + CRT_TYPE) == ENEMY_TYPE_DEATH && (U32(p + PLR_FLAGS_F8) & 0x80000) != 0) {
            if (d < best_special) {
                best_special = d;
                I32(c + CRT_SPECIAL_TARGET) = i;
            }
            continue;
        }
        score = d;
        if (F32(c + CRT_SCORE_SCALE) * from_bits(0x40A00000u) < score) /* 5.0 */
            score = score + F32(p + PLR_THREAT);
        if (!(score < F32(c + CRT_TARGET_SCORE)))
            continue;
        if (F32(c + CRT_FOV) < F_PI) {
            float angle;
            angle = HeadingTo(GPTR(const float, p + PLR_WORLD_POS), GPTR(const float, c + CRT_POS)) - F32(c + CRT_HEADING);
            if (F32(c + CRT_FOV) < __builtin_fabsf(angle))
                continue;
        }
        F32(c + CRT_TARGET_SCORE) = score;
        F32(c + CRT_TARGET_DIST) = d;
        GVAR(int16_t, c + CRT_TARGET) = (int16_t)i;
    }
close_check:
    if (GVAR(int16_t, c + CRT_TARGET) >= 0) {
        if (F32(c + CRT_TARGET_DIST) <= from_bits(0x42480000u)) { /* 50.0 */
            gaddr p;
            GVAR(int16_t, c + CRT_CLOSE) = 1;
            p = PLAYER(GVAR(int16_t, c + CRT_TARGET));
            I32(p + PLR_TARGETED) = I32(p + PLR_TARGETED) + 1;
            p = PLAYER(GVAR(int16_t, c + CRT_TARGET));
            F32(p + PLR_THREAT) = F32(p + PLR_THREAT) + from_bits(0x40000000u); /* 2.0 */
        }
    } else {
        F32(c + CRT_TARGET_DIST) = 0.0f;
        F32(c + CRT_TARGET_SCORE) = 0.0f;
    }
}

/* 0x80024DE8  Look for the nearest object of kind 2 (definition word 0) near
 * the creature (grid query of radius 20) once; forgotten again when the
 * creature's target is within 14 units. */
void CreatureFindObject(int32_t index)
{
    GDL_SAVED_OWN(0x003F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 (saved_width_own.py) */
    gaddr c = CREATURE(index);
    int32_t i;

    if (GVAR(int16_t, c + CRT_TARGET) >= 0 && F32(c + CRT_TARGET_DIST) <= from_bits(0x41600000u)) { /* 14.0 */
        I32(c + CRT_OBJ_FOUND) = 0;
        I32(c + CRT_OBJ_INDEX) = -1;
        F32(c + CRT_OBJ_DIST) = F_FAR;
        return;
    }
    if (I32(c + CRT_OBJ_FOUND) != 0)
        return;
    CollGridObjectQueryBegin(GPTR(float, c + CRT_QUERY_POS), from_bits(0x41A00000u)); /* 20.0 */
    while ((i = CollGridObjectQueryNext()) >= 0) {
        gaddr o = U32(G_ITEMS) + (uint32_t)i * OBJECT_STRIDE;
        float d;

        if (GVAR(int16_t, o + 0xAC) == -1)
            continue;
        if (I32(U32(o)) != 2)
            continue;
        if (GVAR(int8_t, o + 0xB5) != 0)
            continue;
        d = distance3(GPTR(float, o + 0x2C), GPTR(float, c + CRT_QUERY_POS), 0);
        if (d < F32(c + CRT_OBJ_DIST)) {
            F32(c + CRT_OBJ_DIST) = d;
            I32(c + CRT_OBJ_INDEX) = i;
            I32(c + CRT_OBJ_FOUND) = 1;
        }
    }
}

/* 0x80024F80  Index of the milestone nearest to pos (first of equals),
 * -1 if there is none nearer than 100000. */
int32_t MilestoneNearest(const float *pos)
{
    GDL_SAVED_OWN(0x001F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 (saved_width_own.py) */
    float best = F_FAR;
    int32_t found = -1;

    for (int32_t i = 0; i < I32(G_LL_MILESTONE_COUNT); i++) {
        float d = distance3(pos, GPTR(float, MILESTONE(i) + 0x28u), 0);
        if (d < best) {
            found = i;
            best = d;
        }
    }
    return found;
}

/* Wrap an angle that is at most one turn off into (-pi, pi]. */
static float wrap_pi(float a)
{
    if (F_PI < a)
        return a - F_TWO_PI;
    if (a <= F_MINUS_PI)
        return a + F_TWO_PI;
    return a;
}

/* 0x80025074  The milestone that follows `from`: among the others within
 * max_angle of the direction behind `from` (its forward vector turned by
 * pi), the nearest, or the second nearest when that one has the smaller
 * height difference.  If none: `from` itself (with a debug message while the
 * markers are shown).  A negative `from` is returned as is. */
int32_t MilestoneFindNext(int32_t from, float max_angle)
{
    GDL_SAVED_OWN(0x003F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 (saved_width_own.py) */
    gaddr m = MILESTONE(from);
    gaddr ref;
    float heading;
    float best = F_FAR, second = F_FAR, best_dy = F_FAR, second_dy = F_FAR;
    int32_t best_i = -1, second_i = -1;

    if (from < 0)
        return from;
    ref = gdl_guest_alloca(16);
    F32(ref) = F32(m + 0x28);
    F32(ref + 4) = F32(m + 0x2C);
    F32(ref + 8) = F32(m + 0x30);
    heading = wrap_pi(gdl_atan2f(F32(m + 0x1C), F32(m + 0x24)) + F_PI);
    for (int32_t i = 0; i < I32(G_LL_MILESTONE_COUNT); i++) {
        float angle, d, dy;

        if (i == from)
            continue;
        angle = wrap_pi(HeadingTo(GPTR(const float, MILESTONE(i) + 0x28u), GPTR(const float, ref)) - heading);
        if (!(__builtin_fabsf(angle) <= max_angle))
            continue;
        d = distance3(GPTR(float, MILESTONE(i) + 0x28u), GPTR(float, ref), &dy);
        if (d < best) {
            second_i = best_i;
            second = best;
            second_dy = best_dy;
            best_i = i;
            best = d;
            best_dy = __builtin_fabsf(dy);
        } else if (d < second) {
            second_i = i;
            second = d;
            second_dy = __builtin_fabsf(dy);
        }
    }
    if (!(best_dy <= second_dy))
        best_i = second_i;
    if (best_i >= 0)
        return best_i;
    if (I32(G_LL_MARKERS_SHOW) != 0)
        gdl_call_i4(FN_DEBUG_PRINTF_LL, STR_NO_MILESTONE, (uint32_t)from, 0, 0);
    return from;
}

/* 0x80025334  Reset the per-level enemy file tables. */
void EnemyTablesReset(void)
{
    for (uint32_t i = 0; i < 0x29; i++) {
        U32(G_LL_LEVEL_FILES + 4u * i) = 0;
        I32(G_LL_ENEMY_FILE_TYPE + 4u * i) = -1;
        U32(G_LL_LEVEL_FILE_KIND + 4u * i) = 0;
    }
    for (int32_t k = 5; k >= 0; k--)
        I32(G_LL_ENEMY_SLOTS + 4u * (uint32_t)k) = -1;
    I32(G_LL_ENEMY_15B5A0) = 0;
    I32(G_LL_ENEMY_CD2C) = -1;
}

/* 0x800253B4  Reset the 25 creature records, make the creatures' node under
 * the world layer and clear the creature tables. */
void CreaturesReset(void)
{
    gaddr node;

    for (int32_t i = 0; i < CREATURE_COUNT_MAX; i++) {
        gaddr c = CREATURE(i);
        I32(c + CRT_IN_USE) = 0;
        I32(c + CRT_FIELD_04) = 0;
        I32(c + CRT_FIELD_38) = 2;
        I32(c + CRT_FIELD_200) = 0;
        I32(c + CRT_FIELD_54) = 0;
        I32(c + CRT_FIELD_1BC) = 0;
        I32(c + CRT_FIELD_1C0) = 0;
    }
    node = MBNewNode(U32(G_LL_LAYER_WORLD), G_LL_IDENTITY, 1);
    U32(G_LL_CREATURE_NODE) = node;
    I32(G_LL_CREATURE_COUNT) = CREATURE_COUNT_MAX;
    I32(G_LL_CREATURE_CD38) = 0;
    I32(G_ENEMY_LEADER) = -1;
    I32(G_LL_CREATURE_CD24) = -1;
    I32(G_LL_CREATURE_CD34) = 0;
    for (uint32_t k = 0; k < 0x100; k++) {
        U32(G_LL_CREATURE_TAB_A + 4u * k) = 0;
        U32(G_LL_CREATURE_TAB_B + 4u * k) = 0;
    }
}

/* 0x80025488  Value of an enemy type for a range: the full value beyond
 * 2/3 of the type's range (and always for type 0x1B), 2/3 of it beyond 1/3,
 * 1/3 of it otherwise. */
float EnemyTypeValue(int32_t type, float range)
{
    float r = F32(G_LL_TYPE_RANGE + ((uint32_t)type << 2));
    float far = r * F_TWO_THIRDS;
    float near = r * F_ONE_THIRD;

    if (far < range || type == ENEMY_TYPE_DEATH)
        return F32(G_LL_TYPE_VALUE + ((uint32_t)type << 2));
    if (near < range)
        return F32(G_LL_TYPE_VALUE + ((uint32_t)type << 2)) * F_TWO_THIRDS;
    return F32(G_LL_TYPE_VALUE + ((uint32_t)type << 2)) * F_ONE_THIRD;
}

/* 0x8002550C  Band of a range for an enemy type: 3 beyond 2/3 of the type's
 * range, 2 beyond 1/3, 1 above 0, else 0. */
int32_t EnemyTypeBand(int32_t type, float range)
{
    float r = F32(G_LL_TYPE_RANGE + ((uint32_t)type << 2));
    float far = r * F_TWO_THIRDS;
    float near = r * F_ONE_THIRD;

    if (far < range)
        return 3;
    if (near < range)
        return 2;
    return 0.0f < range ? 1 : 0;
}

/* 0x80025574  Per-level value of an enemy type: for types below 25, 1/3 of
 * the type's range times the level; above, the range itself.  Type 26 is
 * 1.5 times stronger in level mode 6. */
float EnemyTypeLevelValue(uint32_t type, int32_t level)
{
    float v = F32(G_LL_TYPE_RANGE + (type << 2));

    if (type < 25)
        v = v * F_ONE_THIRD * (float)level;
    if (type == 26 && I32(G_LEVEL_MODE) == 6)
        v = v * from_bits(0x3FC00000u); /* 1.5 */
    return v;
}
