/* World-to-screen helpers and per-game statistics of module frame_misc. */
#include "gdl_fp.h"
#include "frame_misc.h"
#include "anim_fp_events.h"
#include "camera.h"
#include "math/gdl_math.h"
#include "libc/gdl_libc.h"

/* 0x80060B90
 * Limit how fast a game camera's render position may change.  The step of
 * this frame (render position minus the position of the previous frame)
 * may differ from the step of the previous frame by at most 10 * dt per
 * axis, and may not turn back faster than the previous step was going.
 * Smoothing is off (step forgotten) while either freeze flag is set or the
 * camera is not in mode 3, and for the first three frames after that.
 * Every FP instruction is reported at its raw PC (anim_fp_events.h); the limit is computed
 * first, in the delay slot of the first freeze test. */
void CameraSmoothPosition(int32_t camera)
{
    float *cam = GPTR(float, G_GAME_CAMERAS + (uint32_t)camera * 0x140u);
    float *pos = cam + 0x28 / 4, *prev = cam + 0x34 / 4, *step = cam + 0x40 / 4;
    float limit = anim_fp_mul(GVAR(float, G_DT), 10.0f, 0x80060BC8u);

    if (GVAR(int32_t, G_CAMERA_FREEZE) != 0 || GVAR(int32_t, G_CAMERA_FREEZE2) != 0 || ((const uint32_t *)cam)[0xBC / 4] != 3) {
        ((uint32_t *)step)[0] = 0; /* stored as words */
        ((uint32_t *)step)[1] = 0; /* stored as words */
        ((uint32_t *)step)[2] = 0; /* stored as words */
        GVAR(int32_t, G_CAMERA_SETTLE) = 0;
    } else if (GVAR(int32_t, G_CAMERA_SETTLE) < 3) {
        GVAR(int32_t, G_CAMERA_SETTLE) = GVAR(int32_t, G_CAMERA_SETTLE) + 1;
    } else {
        float d[3], change[3];
        int i;

        d[0] = anim_fp_sub(pos[0], prev[0], 0x80060C08u);
        d[1] = anim_fp_sub(pos[1], prev[1], 0x80060C18u);
        d[2] = anim_fp_sub(pos[2], prev[2], 0x80060C28u);
        change[0] = anim_fp_sub(d[0], step[0], 0x80060C34u);
        change[1] = anim_fp_sub(d[1], step[1], 0x80060C40u);
        change[2] = anim_fp_sub(d[2], step[2], 0x80060C58u);
        for (i = 0; i < 3; i++) {
            anim_fp_compare(0.0f, d[i], 0x80060C70u);
            if (0.0f < d[i]) {
                anim_fp_compare(limit, change[i], 0x80060C80u);
                if (limit < change[i])
                    change[i] = limit;
                anim_fp_compare(step[i], 0.0f, 0x80060C90u);
                if (step[i] < 0.0f) {
                    anim_fp_compare(-step[i], change[i], 0x80060CA4u); /* after the neg.s, which raises no event */
                    if (-step[i] < change[i])
                        change[i] = -step[i];
                }
            }
            anim_fp_compare(d[i], 0.0f, 0x80060CB4u);
            if (d[i] < 0.0f) {
                anim_fp_compare(change[i], -limit, 0x80060CC8u);
                if (change[i] < -limit)
                    change[i] = -limit;
                anim_fp_compare(0.0f, step[i], 0x80060CDCu);
                if (0.0f < step[i]) {
                    anim_fp_compare(change[i], -step[i], 0x80060CF0u);
                    if (change[i] < -step[i])
                        change[i] = -step[i];
                }
            }
        }
        d[0] = anim_fp_add(step[0], change[0], 0x80060D1Cu);
        d[1] = anim_fp_add(step[1], change[1], 0x80060D2Cu);
        d[2] = anim_fp_add(step[2], change[2], 0x80060D3Cu);
        pos[0] = anim_fp_add(prev[0], d[0], 0x80060D48u); /* stored before the next add, as the original */
        pos[1] = anim_fp_add(prev[1], d[1], 0x80060D58u);
        pos[2] = anim_fp_add(prev[2], d[2], 0x80060D68u);
        step[0] = d[0];
        step[1] = d[1];
        step[2] = d[2];
    }
    {
        float x = pos[0], y = pos[1], z = pos[2];
        prev[0] = x;
        prev[1] = y;
        prev[2] = z;
    }
}

/* MBWorldToScreen into a temporary pair of shorts. */
static void world_to_screen(gaddr matrix, const float *point, int16_t *sx, int16_t *sy)
{
    gaddr out = gdl_guest_alloca(8);

    gdl_call_i4(FN_MB_WORLD_TO_SCREEN, gdl_guest(point), matrix, 0, out);
    *sx = GPTR(int16_t, out)[0];
    *sy = GPTR(int16_t, out)[1];
}

/* 0x800612DC
 * Screen position of a world point seen by game camera `camera`, as floats. */
void CamWorldToScreen(int32_t camera, float *x, float *y, const float *point)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    int16_t sx, sy;

    world_to_screen(G_GAME_CAMERAS + (uint32_t)camera * 0x140u + 4u, point, &sx, &sy);
    *x = (float)sx;
    *y = (float)sy;
}

/* 0x80061350
 * Screen position of a world point in the current view, as floats.  The
 * first argument is not used. */
void ViewWorldToScreenF(int32_t unused, float *x, float *y, const float *point)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    int16_t sx, sy;

    (void)unused;
    world_to_screen(GVAR(gaddr, G_MB_CUR_VIEW) + 0x64u, point, &sx, &sy);
    *x = anim_fp_cvt_s_w(sx, 0x8006138Cu); /* each cvt.s.w clears the FCR31 Cause field */
    *y = anim_fp_cvt_s_w(sy, 0x8006139Cu);
}

/* 0x800613B8
 * Screen position of a world point in the current view, as integers; y is
 * scaled from the 384-line design height to the display height.  The FP
 * instructions are reported at their raw PCs (anim_fp_events.h). */
void ViewWorldToScreenInt(int32_t unused, int32_t *x, int32_t *y, const float *point)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    int16_t sx, sy;
    int32_t height;

    (void)unused;
    world_to_screen(GVAR(gaddr, G_MB_CUR_VIEW) + 0x64u, point, &sx, &sy);
    *x = sx;
    height = GVAR(int32_t, G_SCREEN_HEIGHT);
    if (height == 0x180)
        *y = sy;
    else
    {
        /* one FP instruction per statement: the raw order of the events */
        float fy = anim_fp_cvt_s_w(sy, 0x80061424u);
        float fh;
        fy = anim_fp_mul(fy, 384.0f, 0x80061428u);
        fh = anim_fp_cvt_s_w(height, 0x80061430u);
        fy = anim_fp_div(fy, fh, 0x80061434u);
        *y = anim_fp_trunc_w_s(fy, 0x80061438u);
    }
}

/* 0x80061454
 * Start-up: no statistics record is open, for the game or for any of the
 * four players. */
void StatReset(void)
{
    uint8_t *players = GPTR(uint8_t, G_STAT_PLAYER_OPEN);
    int i;

    GVAR(uint8_t, G_STAT_GAME_OPEN) = 0;
    for (i = 3; i >= 0; i--)
        players[i] = 0;
}

/* 0x80061670
 * Flat index of a statistics slot.  The argument packs a group number
 * (bits 8 and up) and a slot within the group (low byte).  The index is
 * the total size of the groups before it plus the slot, the slot limited
 * to the last one of its group.  Returns -1 when one of the earlier groups
 * has a negative size. */
int32_t StatSlotIndex(int32_t packed)
{
    const int32_t *sizes = GPTR(int32_t, G_STAT_LEVEL_SIZES);
    int32_t slot = packed & 0xFF;
    int32_t group = packed >> 8;
    int32_t base = 0, i, last;

    for (i = 0; i < group; i++) {
        int32_t size = sizes[i];
        base += size;
        if (size < 0)
            return -1;
    }
    last = GPTR(int32_t, G_STAT_LEVEL_SIZES + (uint32_t)group * 4u)[0] - 1;
    if (last < slot)
        slot = last;
    return base + slot;
}

/* 0x80061484
 * Close the statistics of every player whose record is open (with the
 * player's credits) and then of the game. */
void StatEndAll(void)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    const uint8_t *open = GPTR(uint8_t, G_STAT_PLAYER_OPEN);
    int32_t p;

    for (p = 0; p < 4; p++) {
        if (open[p] != 0)
            StatEndGame(p, GPTR(int32_t, G_PLAYERS + (uint32_t)p * 0x964u + 0x76Cu)[0]);
    }
    if (GVAR(uint8_t, G_STAT_GAME_OPEN) != 0)
        StatGameEnd();
}

/* 0x80061508 */
void StatGameBegin(void)
{
    gdl_call_i4(FN_STAT_BIT_SET, 4, 0, 0, 0);
    GVAR(uint8_t, G_STAT_GAME_OPEN) = 1;
}

/* 0x80061530 */
void StatGameEnd(void)
{
    gdl_call_i4(FN_STAT_BIT_CLOSE, 4, 0, 0, 0);
    GVAR(uint8_t, G_STAT_GAME_OPEN) = 0;
}

/* 0x80061558
 * Open the statistics record of a player (audit counter 0x10 counts it). */
void StatPlayerBegin(int32_t player)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    gdl_call_i4(FN_STAT_BIT_SET, (uint32_t)player, 0, 0, 0);
    gdl_call_i4(FN_AUDIT_ADD, 0x10, 1, 0, 0);
    GPTR(uint8_t, G_STAT_PLAYER_OPEN)[player] = 1;
}

/* 0x8006159C
 * Close the statistics record of a player.  Ending with no credits is
 * reported unless game_services_800c45e4 says otherwise. */
void StatEndGame(int32_t player, int32_t credits)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    if (credits == 0 && gdl_call_i4(FN_GAME_SERVICES_C45E4, 0, 0, 0, 0) == 0)
        gdl_call_i4(FN_FATAL_ERROR_FM, STR_STAT_END_GAME, (uint32_t)player, 0, 0);
    gdl_call_i4(FN_STAT_BIT_CLOSE, (uint32_t)player, (uint32_t)credits, 0, 0);
    StatHistogram4((uint32_t)credits);
    GPTR(uint8_t, G_STAT_PLAYER_OPEN)[player] = 0;
}

/* 0x80061610 */
void StatAuditCount11(void)
{
    gdl_call_i4(FN_AUDIT_ADD, 0x11, 1, 0, 0);
}

/* 0x80061630 */
void StatHistogram3(uint32_t value)
{
    gdl_call_i4(FN_AUDIT_HISTOGRAM, 3, value, 0, 0);
}

/* 0x80061650 */
void StatHistogram4(uint32_t value)
{
    gdl_call_i4(FN_AUDIT_HISTOGRAM, 4, value, 0, 0);
}

/* 0x800616D8
 * Add to a statistics slot of bank 0 (an invalid slot is ignored). */
void StatSlotAdd0(int32_t packed, int32_t amount)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    int32_t index = StatSlotIndex(packed);

    if (index >= 0)
        gdl_call_i4(FN_AUDIT_SLOT_ADD, 0, (uint32_t)index, (uint32_t)amount, 0);
}

/* 0x80061710
 * Add to a statistics slot of bank 1. */
void StatSlotAdd1(int32_t packed, int32_t amount)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    int32_t index = StatSlotIndex(packed);

    if (index >= 0)
        gdl_call_i4(FN_AUDIT_SLOT_ADD, 1, (uint32_t)index, (uint32_t)amount, 0);
}

/* ---- camera mode selection, one camera at a time (called every frame by CameraUpdateAll) ---- */

/* One cursor of the debug camera: step it up or down and wrap it (up: at `wrap` or the count of the records). */
static void cam_cursor_step(gaddr cursor, int32_t step, int32_t wrap_down, gaddr count_addr, int32_t wrap_up)
{
    if (step < 0) {
        GVAR(int32_t, cursor) = GVAR(int32_t, cursor) - 1;
        if (GVAR(int32_t, cursor) < 0)
            GVAR(int32_t, cursor) = count_addr != 0 ? GVAR(int32_t, count_addr) - 1 : wrap_down;
    } else {
        GVAR(int32_t, cursor) = GVAR(int32_t, cursor) + 1;
        if (count_addr != 0) {
            if (GVAR(int32_t, count_addr) <= GVAR(int32_t, cursor))
                GVAR(int32_t, cursor) = 0;
        } else if (wrap_up < GVAR(int32_t, cursor)) {
            GVAR(int32_t, cursor) = 0;
        }
    }
}

/* 0x80060194
 * Choose the mode of game camera `cam` from the game state.  In the states in which the cameras are not touched
 * nothing happens.  In gameplay (camera 0 only): the level camera mode, or the standard one (mode 3, sub-mode 2)
 * which also restarts the look-at history; with the debug controls enabled (game flag 4 and player 0 in play)
 * the switches walk through the debug camera cycle and its focus cursors.  Last, in mode 3 a left or right
 * switch turns the view by a quarter. */
void CameraSelectMode(int32_t cam)
{
    GDL_SAVED_OWN(0x001F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 (saved_width_own.py) */
    int32_t gs = GVAR(int32_t, G_GAME_STATE);
    int32_t step;
    gaddr cam0 = G_GAME_CAMERAS;

    if (gs > 0x4014) {
        if (gs < 0x8008) {
            if (0x8005 < gs)
                return;
            if (gs < 0x4018)
                return;
            if (gs == 0x8003)
                return;
            goto default_mode;
        }
        if (gs == 0x8008) {
            if (cam == 0) {
                int32_t walked = GVAR(int32_t, cam0 + CAM_WALK_MILESTONE);

                if (walked < 2 && -1 < walked) {
                    GVAR(int32_t, G_FIELDS_THIS_FRAME) = 1;
                    GVAR(int32_t, G_DEBUG_CAMERA) = 0;
                    GVAR(int32_t, cam0 + CAM_WALK_MILESTONE) = walked + 1;
                    return;
                }
                if ((GVAR(uint32_t, G_GAME_FLAGS_RAW) & 4) == 0) {
                    GVAR(int32_t, G_DEBUG_CAMERA) = 0;
                    return;
                }
                CameraCopyIndex(0, 1);
                CameraSetModes(1, 5, 0);
                GVAR(int32_t, G_DEBUG_CAMERA) = 0;
                GVAR(int32_t, G_CUR_CAMERA) = 1;
                GVAR(int32_t, cam0 + CAM_STRIDE + CAM_ACTIVE) = 1;
                GVAR(int32_t, cam0 + CAM_STRIDE + CAM_VIEW_STATE) = 0;
                return;
            }
            if (cam != 1)
                return;
            if ((GVAR(uint32_t, G_GAME_FLAGS) & 4) == 0) {
                CameraSetModes(1, 0, GVAR(int32_t, cam0 + CAM_STRIDE + CAM_SUBMODE));
                GVAR(int32_t, G_CUR_CAMERA) = 0;
                GVAR(int32_t, cam0 + CAM_STRIDE + CAM_ACTIVE) = 0;
            }
            return;
        }
        if (gs == 0x8009)
            return;
        goto default_mode;
    }
    if (gs < 0x4013) {
        if (gs == 0x400C)
            return;
        if (gs < 0x400D) {
            if (gs == 0x400A)
                return;
            if (gs != 0x400B)
                goto default_mode;
        } else if (gs != 0x400F) {
            if (0x400E < gs && 0x4010 < gs)
                return;
            goto default_mode;
        }
    }

    /* gameplay states: only camera 0 */
    if (cam != 0)
        return;
    if (GVAR(int32_t, G_CAMERA_FREEZE) != 0)
        return;
    step = 0;
    if ((GVAR(uint32_t, G_GAME_FLAGS) & 4) == 0 || GVAR(int32_t, G_PLAYERS + PL_STATE) == 0) {
        /* normal play */
        int32_t level = GVAR(int32_t, G_CAM_D16C);

        if (level < 0 || GVAR(int32_t, G_CAMERA_CF20) == 0) {
            if (CameraSetModes(0, 3, 2) == 0)
                goto tail;
            if (gs == 0x400B) {
                GVAR(int32_t, cam0 + CAM_VIEW_STATE) = 3;
            } else {
                GVAR(int32_t, cam0 + CAM_VIEW_STATE) = 1;
                if (GVAR(int32_t, cam0 + CAM_MODE_PREV) == 4)
                    GVAR(int32_t, cam0 + CAM_VIEW_STATE) = 0;
            }
            GVAR(int32_t, G_CAM_CED8) = 5;
        } else {
            if (level < 0x1E || (0x23 < level && (0x27 < level || level < 0x26)) ||
                (GVAR(int32_t, G_CAMERA_CF20) != 0 && 1 < GVAR(int32_t, G_CAM_TRACKED_COUNT))) {
                if (CameraSetModes(0, GVAR(int32_t, G_CAM_LEVEL_MODES + (uint32_t)(level - 0x1E) * 4u), 2) != 0)
                    GVAR(int32_t, G_DEBUG_CAMERA) = 0;
                goto tail;
            }
            if (CameraSetModes(0, 3, 2) == 0)
                goto tail;
            if (gs == 0x400B) {
                GVAR(int32_t, cam0 + CAM_VIEW_STATE) = 3;
            } else {
                GVAR(int32_t, cam0 + CAM_VIEW_STATE) = 1;
                if (GVAR(int32_t, cam0 + CAM_MODE_PREV) == 4)
                    GVAR(int32_t, cam0 + CAM_VIEW_STATE) = 0;
            }
        }
        GVAR(int32_t, G_CAM_TARGET_HIST_N) = 0;
        GVAR(int32_t, G_TRANSMITTER_CT) = -1;
        GVAR(int32_t, G_DEBUG_CAMERA) = 0;
        goto tail;
    }

    /* debug controls: walk the cycle of modes and the focus cursors */
    {
        int32_t advanced = 0, skip;
        uint32_t sel, sw;

        do {
            if ((GVAR(uint32_t, G_GAME_FLAGS_RAW) & 0x40) != 0) {
                GVAR(int32_t, G_DEBUG_CAMERA) = 0;
                GVAR(uint32_t, G_CAM_MODE_CYCLE) = (GVAR(uint32_t, G_CAM_MODE_CYCLE) & 0x3C) | ((GVAR(uint32_t, G_CAM_MODE_CYCLE) + 1) & 3);
            }
            if ((GVAR(uint32_t, G_GAME_FLAGS_RAW) & 0x80) != 0 || advanced) {
                uint32_t next;

                GVAR(int32_t, G_DEBUG_CAMERA) = 0;
                next = (GVAR(uint32_t, G_CAM_MODE_CYCLE) + 4) & 0x3C;
                if (0x24 < next)
                    next = 0;
                GVAR(uint32_t, G_CAM_MODE_CYCLE) = next | (GVAR(uint32_t, G_CAM_MODE_CYCLE) & 3);
            }
            skip = 0;
            sel = GVAR(uint32_t, G_CAM_MODE_CYCLE);
            {
                int32_t kind = GPTR(int32_t, G_CAM_DBG_SUBMODES)[(int32_t)((int32_t)sel < 0 ? sel + 3 : sel) >> 2];

                if (GVAR(int32_t, G_OBJECT_COUNT) == 0 && kind == 7)
                    skip = 1;
                else if (GVAR(int32_t, G_CREATURE_COUNT) == 0 && kind == 6)
                    skip = 1;
                else if (GVAR(int32_t, G_LOOKOUT_COUNT) == 0 && kind == 9)
                    skip = 1;
                else if (GVAR(int32_t, G_MILESTONE_COUNT) == 0 && kind == 8)
                    skip = 1;
                else if (GVAR(int32_t, G_TRANSMITTER_COUNT) == 0 && kind == 10)
                    skip = 1;
            }
            advanced = 1;
        } while (skip);

        sw = GVAR(uint32_t, G_DEBUG_SWITCHES);
        if ((sw & 0x400) == 0) {
            if ((sw & 0x200) != 0) {
                step = -1;
                switch (GVAR(int32_t, cam0 + CAM_SUBMODE)) {
                case 5: cam_cursor_step(cam0 + CAM_CUR_PLAYER, -1, 3, 0, 0); break;
                case 6: cam_cursor_step(cam0 + CAM_CUR_CREATURE, -1, 0x18, 0, 0); break;
                case 7: cam_cursor_step(cam0 + CAM_CUR_OBJECT, -1, 0, G_OBJECT_COUNT, 0); break;
                case 8: cam_cursor_step(cam0 + CAM_CUR_MILESTONE, -1, 0, G_MILESTONE_COUNT, 0); break;
                case 9: cam_cursor_step(cam0 + CAM_CUR_LOOKOUT, -1, 0, G_LOOKOUT_COUNT, 0); break;
                case 10: cam_cursor_step(cam0 + CAM_CUR_TRANSMITTER, -1, 0, G_TRANSMITTER_COUNT, 0); break;
                default: step = 0; break;
                }
            }
        } else {
            step = 1;
            switch (GVAR(int32_t, cam0 + CAM_SUBMODE)) {
            case 5: cam_cursor_step(cam0 + CAM_CUR_PLAYER, 1, 0, 0, 3); break;
            case 6: cam_cursor_step(cam0 + CAM_CUR_CREATURE, 1, 0, 0, 0x18); break;
            case 7: cam_cursor_step(cam0 + CAM_CUR_OBJECT, 1, 0, G_OBJECT_COUNT, 0); break;
            case 8: cam_cursor_step(cam0 + CAM_CUR_MILESTONE, 1, 0, G_MILESTONE_COUNT, 0); break;
            case 9: cam_cursor_step(cam0 + CAM_CUR_LOOKOUT, 1, 0, G_LOOKOUT_COUNT, 0); break;
            case 10: cam_cursor_step(cam0 + CAM_CUR_TRANSMITTER, 1, 0, G_TRANSMITTER_COUNT, 0); break;
            default: step = 0; break;
            }
        }

        {
            uint32_t v = GVAR(uint32_t, G_CAM_MODE_CYCLE);
            int32_t sub_i = (int32_t)((int32_t)v < 0 ? v + 3 : v) >> 2;
            int32_t mode_i = (int32_t)v - sub_i * 4;

            if (GVAR(int32_t, cam0 + CAM_MODE) != GPTR(int32_t, G_CAM_DBG_MODES)[mode_i] ||
                GVAR(int32_t, cam0 + CAM_SUBMODE) != GPTR(int32_t, G_CAM_DBG_SUBMODES)[sub_i] || step != 0) {
                uint32_t changed;

                changed = CameraSetModes(0, GPTR(int32_t, G_CAM_DBG_MODES)[mode_i], GPTR(int32_t, G_CAM_DBG_SUBMODES)[sub_i]);
                if (changed != 0 || step != 0) {
                    int32_t sub;

                    if (GVAR(int32_t, cam0 + CAM_MODE) == 4) {
                        if (GVAR(int32_t, cam0 + CAM_SUBMODE) == 2)
                            GVAR(gaddr, cam0 + CAM_FOLLOW_NODE) = CameraFocusFirst();
                        else
                            GVAR(gaddr, cam0 + CAM_FOLLOW_NODE) = G_ITEM_TRACK_DEFAULT;
                    }
                    sub = GVAR(int32_t, cam0 + CAM_SUBMODE);
                    if (sub == 3) {
                        GVAR(gaddr, cam0 + CAM_FOCUS_REC) = CameraFocusFirst();
                    } else if (sub == 5) {
                        GVAR(gaddr, cam0 + CAM_FOCUS_REC) = step < 1 ? CameraFocusPlayerPrev(0) : CameraFocusPlayerNext(0);
                    } else if (sub == 6) {
                        GVAR(gaddr, cam0 + CAM_FOCUS_REC) = step < 1 ? CameraFocusCreaturePrev(0) : CameraFocusCreatureNext(0);
                    } else if (sub == 7) {
                        GVAR(gaddr, cam0 + CAM_FOCUS_REC) = step < 1 ? CameraFocusObjectPrev(0) : CameraFocusObjectNext(0);
                    } else if (sub == 8) {
                        GVAR(gaddr, cam0 + CAM_FOCUS_REC) = step < 1 ? CameraFocusMilestonePrev(0) : CameraFocusMilestoneNext(0);
                    } else if (sub == 9) {
                        GVAR(gaddr, cam0 + CAM_FOCUS_REC) = step < 1 ? CameraFocusLookoutPrev(0) : CameraFocusLookoutNext(0);
                    } else if (sub == 10) {
                        if (step < 1)
                            CameraFocusTransmitterPrev(0);
                        else
                            CameraFocusTransmitterNext(0);
                    } else if (sub == 2) {
                        if (GVAR(int32_t, G_CAM_TRACKED_COUNT) == 0)
                            CameraTrackAdd(G_ITEM_TRACK_DEFAULT);
                    }
                    GVAR(int32_t, cam0 + CAM_VIEW_STATE) = 0;
                }
            }
        }
    }

tail:
    /* in mode 3 a left or right switch (game flags 0x40 / 0x80) turns the view by a quarter */
    if (GVAR(int32_t, cam0 + CAM_MODE) != 3)
        return;
    if (GVAR(int32_t, G_DEBUG_CAMERA) != 0)
        return;
    if (GVAR(int32_t, G_TRANSMITTER_ALL) != 0)
        return;
    step = -1;
    if ((GVAR(uint32_t, G_GAME_FLAGS_RAW) & 0xC0) == 0)
        return;
    if ((GVAR(uint32_t, G_GAME_FLAGS_RAW) & 0x40) != 0)
        step = 1;
    GVAR(int32_t, G_CAM_TURN_HOLD) = 600;
    GVAR(int32_t, G_CAM_TURN_DIR) = step;
    GVAR(int32_t, G_DEBUG_CAMERA) = 1;
    GVAR(uint32_t, G_CAM_DEBUG_YAW) = GPTR(uint32_t, G_CAM_DIRECTION_YAW)[GVAR(int32_t, G_CAM_DIRECTION)];
    GVAR(int32_t, G_CAM_DIRECTION) = (GVAR(int32_t, G_CAM_DIRECTION) + step) & 3;
    return;

default_mode:
    if (cam != 0) {
        CameraSetModes(cam, 1, 0);
        return;
    }
    if (CameraSetModes(0, 1, 0) != 0)
        GVAR(int32_t, G_DEBUG_CAMERA) = 0;
}

/* ---- the per-frame camera driver ---- */
int32_t PlayerCameraTargetIndex(void);                  /* 0x8001F52C (player.h) */
void MBSetCameraThunk(const float *pos, const float *rot); /* 0x800A0C68 (mb_core.h) */

/* Screen position of tracked object `slot` (an absolute state of 1 means in use): its centre (+0x38 of its node) goes
 * to offsets `first` (x) and first + 4 (bottom), its +0x28 point to first + 8 and first + 12 (top); every value is
 * kept within +-2000. */
static void track_screen(gaddr slot, uint32_t first)
{
    static const float limit = 2000.0f;
    uint32_t k;

    CamWorldToScreen(0, GPTR(float, slot + first), GPTR(float, slot + first + 4), GPTR(float, GVAR(gaddr, slot + TRK_NODE) + 0x38u));
    for (k = 0; k < 2; k++) {
        float *v = GPTR(float, slot + first + 4 * k);

        if (*v < -limit)
            *v = -limit;
        else if (limit < *v)
            *v = limit;
    }
    CamWorldToScreen(0, GPTR(float, slot + first + 8), GPTR(float, slot + first + 12), GPTR(float, GVAR(gaddr, slot + TRK_NODE) + 0x28u));
    for (k = 2; k < 4; k++) {
        float *v = GPTR(float, slot + first + 4 * k);

        if (*v < -limit)
            *v = -limit;
        else if (limit < *v)
            *v = limit;
    }
}

/* 0x80060DC8
 * Camera update of one logic frame: the screen box of every tracked object (before the cameras move, offsets
 * +0x14.., and again after them, +0x24..), then for every camera in use the mode selection, its behaviour
 * (unless paused) and the integration of its velocities, the debug overlay, and the renderer's camera. */
void CameraUpdateAll(void)
{
    GDL_SAVED_OWN(0x007F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 (saved_width_own.py) */
    int32_t i;

    GVAR(uint32_t, G_CAM_EDGE_ENABLE) = PlayerCameraTargetIndex() == 0;
    for (i = 0; i < CAM_TRACKED_MAX; i++) {
        gaddr slot = G_CAM_TRACKED + (uint32_t)i * TRK_STRIDE;
        int32_t state = GVAR(int32_t, slot + TRK_ACTIVE);

        if (state < 0)
            state = -state;
        if (state == 1)
            track_screen(slot, 0x14);
    }
    GVAR(int32_t, G_CAM_MOVED) = 0;
    if (GVAR(int32_t, G_PAUSED) == 0 && GVAR(int32_t, G_HELP_PAUSE) == 0 && 0 < GVAR(int32_t, G_CAM_TURN_HOLD))
        GVAR(int32_t, G_CAM_TURN_HOLD) = GVAR(int32_t, G_CAM_TURN_HOLD) - GVAR(int32_t, G_FIELDS_THIS_FRAME);
    for (i = 0; i < 6; i++) {
        gaddr cam = G_GAME_CAMERAS + (uint32_t)i * CAM_STRIDE;

        if (GVAR(int32_t, cam + CAM_ACTIVE) == 1) {
            if (GVAR(int32_t, G_PAUSED) == 0 && GVAR(int32_t, G_HELP_PAUSE) == 0) {
                GVAR(int32_t, G_CAM_MOVED) = 0;
                CameraSelectMode(i);
                CameraFollowApply(i);
            }
            if (GVAR(int32_t, cam + CAM_MODE) != 0)
                CameraIntegrate(i, GVAR(int32_t, G_CAM_OFS_USED));
        }
    }
    for (i = 0; i < CAM_TRACKED_MAX; i++) {
        gaddr slot = G_CAM_TRACKED + (uint32_t)i * TRK_STRIDE;
        int32_t state = GVAR(int32_t, slot + TRK_ACTIVE);

        if (state < 0)
            state = -state;
        if (state == 1)
            track_screen(slot, 0x24);
    }
    CameraDebugPrint();
    {
        gaddr cam = G_GAME_CAMERAS + (uint32_t)GVAR(int32_t, G_CUR_CAMERA) * CAM_STRIDE;

        MBSetCameraThunk(GPTR(float, cam + CAM_RENDER_POS), GPTR(float, cam + CAM_ROT));
    }
}

/* ---- matrix from a direction, audit code of the operator pages ---- */

static float from_bits_fm(uint32_t u) { return gdl_bits_float(u); }

#define G_MATRIX_UP 0x80158D0Cu          /* float[3] [C] (data): (0, 1, 0), the up vector of the basis */
#define G_MATRIX_UP_FLIPPED 0x80158D3Cu  /* float[3] [C] (data): (0, 0, 1) */
#define G_MATRIX_UP_FLIPPED2 0x80158D48u /* float[3] [C] (data): (0, 0, -1) */
#define G_MAT3_IDENTITY_FM 0x80158D60u   /* float[9] [C] (data): identity */

/* 0x80061134
 * Rotation matrix whose third row (m[6..8]) is the normalised direction `dir`.  A direction shorter than 0.001
 * gives the identity.  The first row (m[0..2]) is the cross product of a reference vector (0, 1, 0), or (0, 0, 1)
 * / (0, 0, -1) when the direction is almost vertical, with the direction, normalised; the second row is the
 * cross product of the direction and the first.  (No more than the stored row order is claimed.) */
void CameraBasisFromForward(const float *dir, float *m)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    float *fwd = m + 6;
    float *up = m + 3;
    float len;

    fwd[0] = dir[0];
    fwd[1] = dir[1];
    fwd[2] = dir[2];
    len = VecNormalize(fwd);
    if (len < from_bits_fm(0x3A83126Fu)) { /* 0.001 */
        MatCopy3x3(GPTR(float, G_MAT3_IDENTITY_FM), m);
        return;
    } else {
        const float *ref;

        if (fwd[2] * fwd[2] + fwd[0] * fwd[0] < from_bits_fm(0x38D1B717u)) { /* 0.0001 */
            if (0.0f < fwd[1])
                ref = GPTR(float, G_MATRIX_UP_FLIPPED);
            else
                ref = GPTR(float, G_MATRIX_UP_FLIPPED2);
        } else {
            ref = GPTR(float, G_MATRIX_UP);
        }
        up[0] = ref[0];
        up[1] = ref[1];
        up[2] = ref[2];
        m[0] = up[1] * fwd[2] - up[2] * fwd[1];
        m[1] = up[2] * fwd[0] - up[0] * fwd[2];
        m[2] = up[0] * fwd[1] - up[1] * fwd[0];
        VecNormalize(m);
        up[0] = fwd[1] * m[2] - fwd[2] * m[1];
        up[1] = fwd[2] * m[0] - fwd[0] * m[2];
        up[2] = fwd[0] * m[1] - fwd[1] * m[0];
    }
}

/* 0x80061748
 * Audit code: four letters, '-', four letters.  A number is formed from the last digits of the board's serial
 * number (characters 0, 1, 2 and 5 as decimal digits) and `number` modulo 100 (as the fifth and sixth decimal
 * digit); each output letter is the matching character of `key` shifted by five bits of that number and mapped to
 * 'A'..'Z' / '2'..'7'.  The first four use the number's bits 0..19, the last four start from the number again. */
void AuditCodeEncode(char *out, const char *key, int32_t number)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    char serial[16];
    gaddr *p = GPTR(gaddr, gdl_call_i4(FN_FM_SERIAL_NUMBER, 0, 0, 0, 0));
    int32_t value, rest, i;

    gdl_strcpy(serial, GPTR(char, *p));
    value = (int32_t)serial[0] - 0x30 + ((int32_t)serial[1] - 0x30) * 10 + ((int32_t)serial[2] - 0x30) * 100 +
            ((int32_t)serial[5] - 0x30) * 1000 + (number % 100) * 10000;
    rest = value;
    for (i = 0; i < 4; i++) {
        int32_t v = ((rest & 0x1F) - 0x41) + (int32_t)(int8_t)key[i];

        if (!(v < 0x20))
            v -= 0x20;
        out[i] = (char)(v < 0x1A ? v + 0x41 : v + 0x18);
        rest >>= 5;
    }
    out[4] = '-';
    rest = value;
    for (i = 0; i < 4; i++) {
        int32_t v = ((rest & 0x1F) - 0x41) + (int32_t)(int8_t)key[4 + i];

        if (!(v < 0x20))
            v -= 0x20;
        out[5 + i] = (char)(v < 0x1A ? v + 0x41 : v + 0x18);
        rest >>= 5;
    }
    out[9] = 0;
}

/* 0x800618F8
 * The code of the next audit page: the running number is audit counter 0x4D (low byte), counted up by one, and the
 * code is made from the page key G_AUDIT_CODE_KEY. */
void AuditCodeNext(char *out)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    uint32_t n = gdl_call_i4(FN_AUDIT_READ, 0x4D, 0, 0, 0) & 0xFFu;

    gdl_call_i4(FN_AUDIT_ADD, 0x4D, 1, 0, 0);
    AuditCodeEncode(out, GPTR(const char, GVAR(gaddr, G_AUDIT_CODE_KEY)), (int32_t)n);
}
