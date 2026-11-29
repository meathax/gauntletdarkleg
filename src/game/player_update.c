/* Player module: per-frame helpers of PlayerUpdate (module player). */
#include "gdl_fp.h"
#include "game/camera.h" /* camera module called as C (harness owner round 5) */
#include "player.h"

/* 0x8001FBE0
 * Health of a playing player: an optional drain (every drain_period fields,
 * outside the paused flags 0x5 and level mode 12, the player takes one point
 * of damage), and the low-health heartbeat (beat timer counting fields; the
 * next beat in 30, 60 or 120 fields by health).  Returns -1 for a player
 * without health, else 0. */
int32_t PlayerHealthTick(gaddr player, int32_t heartbeat)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    Player *p = GPTR(Player, player);
    int32_t index = p->index;
    float h;

    if (p->drain_period != 0 && p->state == 1 && (GVAR(uint32_t, G_GAME_FLAGS) & 5u) == 0 && GVAR(int32_t, G_LEVEL_MODE) != 12) {
        int32_t t = p->drain_time + GVAR(int32_t, G_FIELDS_THIS_FRAME);
        p->drain_time = t;
        if (!(t < p->drain_period)) {
            p->drain_time = t - p->drain_period;
            PlayerDamage(index, -1.0f, 0, 0, 0);
        }
    }
    if (p->health <= 0.0f)
        return -1;
    if (heartbeat == 0)
        return 0;
    if (!(p->health <= 200.0f))
        return 0;
    p->beat_timer = (uint16_t)(p->beat_timer - GVAR(uint16_t, G_FIELDS_THIS_FRAME));
    if ((int16_t)p->beat_timer > 0)
        return 0;
    if ((p->flags_f8 & 0x110000u) == 0)
        gdl_call_i4(FN_SOUND_HEARTBEAT, (uint32_t)index, 0, 0, 0);
    h = p->health;
    if (100.0f <= h)
        p->beat_timer = 120;
    else if (25.0f <= h)
        p->beat_timer = 60;
    else
        p->beat_timer = 30;
    return 0;
}

/* 0x800200AC
 * Hit flash of the player model: the brightness decays by 0.9 per frame
 * (cleared below 0.05) and the node gets the brightness from before the decay;
 * then the flash state is stepped, and when it ends on a node with a texture
 * override below -1 the override and the brightness are reset. */
void PlayerFlashUpdate(gaddr player)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    Player *p = GPTR(Player, player);
    float b = p->bright;

    if (b != 0.0f) {
        float d = b * 0.9f;
        p->bright = d;
        if (__builtin_fabsf(d) < 0.05f) {
            p->bright = 0.0f;
            b = 0.0f;
        }
        gdl_call_i4(FN_MB_NODE_SET_BRIGHTNESS, p->node, (uint32_t)(int32_t)(b * 255.0f), 1, 0);
    }
    if (0.0f < p->flash.period)
        p->flash_on = 1;
    else if (p->flash_on != 0)
        p->flash_on = 0;
    if (gdl_call_i4(FN_FLASH_EFFECT_STEP, player + 0x734, p->node, 0, 0) == 0 && GVAR(int16_t, p->node + 0x2C) < -1) {
        gdl_call_i4(FN_MB_NODE_SET_TEX_OVERRIDE, p->node, 0xFFFFFFFFu, 0, 1);
        gdl_call_i4(FN_MB_NODE_SET_BRIGHTNESS, p->node, 0, 1, 0);
    }
}

/* 0x800201A8
 * Draw the player's three initials ('_' shown as a space) at its screen
 * position, the y coordinate scaled from the 384-line design height. */
void PlayerDrawInitials(gaddr player)
{
    Player *p = GPTR(Player, player);
    gaddr frame = gdl_guest_frame(0x28), buf = frame + 0x18;
    gdl_guest_regs r = { { 0 } };
    int32_t i, x, y, h;
    float fy;

    for (i = 0; i < 3; i++) {
        uint8_t ch = p->initials[i];
        GVAR(uint8_t, buf + (uint32_t)i) = ch;
        if ((int8_t)ch == '_')
            GVAR(uint8_t, buf + (uint32_t)i) = ' ';
    }
    GVAR(uint8_t, buf + 3) = 0;
    x = (int32_t)p->screen_x;
    h = GVAR(int32_t, G_SCREEN_HEIGHT);
    if (h == 0x180)
        fy = p->screen_y;
    else
        fy = p->screen_y * 384.0f / (float)h;
    y = (int32_t)fy;
    r.a[0] = 0u - (uint32_t)x;
    r.a[1] = 0x180u - (uint32_t)y;
    r.a[2] = 7;
    r.a[3] = 0x00FFFFFFu;
    r.stack[0] = gdl_fbits(0.5f);
    r.stack[1] = buf;
    r.stack_words = 2;
    gdl_guest_call(FN_TEXT_PRINTF_SCALED, &r);
    gdl_guest_frame_release();
}

/* 0x8001F62C
 * Pace of the game from the players' records (skipped while paused).  Each
 * player in the game gets its seconds of play per credit and a pace factor
 * (the base pace over its minutes-measure per second of play: 1 during the
 * first 600 frames, 0.1-clamped divisor, 10 at most), printed as
 * "m:ss pace" in game mode > 0; then the overall difficulty
 * (G_PACE_DIFFICULTY, 0..10), the smoothed speed G_PACE_SPEED (it follows the
 * difficulty by 1/3600 per field up, four times that down, once the average
 * play time reaches 60 frames) and its inverse G_PACE_SPEED_INV. */
void PlayersPaceUpdate(void)
{
    GDL_SAVED_OWN(0x40FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 fp (saved_width_own.py) */
    gdl_guest_regs r = { { 0 } };
    float base, total = 0.0f, f;
    int32_t i, count = 0, frames_sum = 0, credits_sum = 0, avg = 1;

    if ((GVAR(int32_t, G_PAUSED) | GVAR(int32_t, G_HELP_PAUSE)) != 0)
        return;
    gdl_guest_call(FN_MAIN_16888, &r);
    base = gdl_bits_float(r.f0) * GVAR(float, G_PACE_TABLE + (uint32_t)GVAR(int32_t, G_PACE_INDEX) * 4u);
    for (i = 0; i < PLAYER_COUNT; i++) {
        Player *p = PlayerAt(i);
        int32_t frames, credits, minutes;
        float d;

        if (p->state == 0)
            continue;
        d = p->pace_8b8 - (p->pace_8b4 - p->pace_1c8);
        count++;
        frames = p->play_time;
        credits = p->credits;
        frames_sum += frames;
        credits_sum += credits;
        minutes = (int32_t)d;
        if (!(0 < minutes))
            minutes = 1;
        total = total + (float)minutes;
        if (credits != 0)
            p->play_rate = (float)frames / ((float)credits * 60.0f);
        else
            p->play_rate = 0.0f;
        if (p->play_time >= 601) {
            float per = (float)minutes * 60.0f / (float)p->play_time;
            if (per <= 0.1f)
                per = 0.1f;
            f = base / per;
            if (10.0f <= f)
                f = 10.0f;
        } else {
            f = 1.0f;
        }
        p->pace = f;
        if (GVAR(int32_t, G_GAME_MODE) <= 0 || (GVAR(uint32_t, G_GAME_FLAGS) & 2u) != 0 || GVAR(int32_t, G_GAME_STATE) != 0x400F)
            continue;
        {
            int32_t t = p->play_time, minutes_shown = t / 3600;
            gdl_guest_regs pr = { { GVAR(gaddr, G_PLAYER_NAMES + (uint32_t)i * 4u), 0x2B, STR_PACE_FMT, (uint32_t)minutes_shown } };
            pr.stack[0] = (uint32_t)((t - minutes_shown * 3600) / 60);
            pr.stack[1] = gdl_fbits(p->pace);
            GVAR(int32_t, G_DEBUG_PRINT_ON) = 1;
            pr.stack_words = 2;
            gdl_guest_call(FN_DEBUG_PRINT_AT, &pr);
            GVAR(int32_t, G_DEBUG_PRINT_ON) = 0;
        }
    }
    if (credits_sum != 0)
        GVAR(float, G_PACE_RATE) = (float)frames_sum / ((float)credits_sum * 60.0f);
    else
        GVAR(float, G_PACE_RATE) = 0.0f;
    if (count != 0)
        avg = frames_sum / count;
    if (!(1.0f <= total))
        total = 1.0f;
    if (0.0f < (float)frames_sum) {
        float per = total * 60.0f / (float)frames_sum;
        GVAR(float, G_PACE_SKILL) = per;
        if (per <= 0.01f)
            per = 0.01f;
        base = base / per;
        if (base < 0.0f || 10.0f < base)
            base = 10.0f;
    } else {
        base = 0.0f;
        GVAR(float, G_PACE_SKILL) = base;
    }
    GVAR(float, G_PACE_DIFFICULTY) = base;
    if (GVAR(int32_t, G_LEVEL_STATE) < 0) {
        /* loading the common items: capped by the base pace times the frames of play / 15 (1..10) */
        float lim = GVAR(float, G_PACE_TABLE + (uint32_t)GVAR(int32_t, G_PACE_INDEX) * 4u) * (float)frames_sum;
        float cap;
        lim = lim * gdl_bits_float(0x3C888F86u) /* 0.016667 */;
        lim = lim * 4.0f;
        cap = 1.0f;
        if (!(lim < 1.0f)) {
            cap = 10.0f;
            if (lim <= 10.0f)
                cap = lim;
        }
        if (!(base <= cap))
            base = cap;
    }
    if (GVAR(int32_t, G_PACE_FIXED) > 0) {
        GVAR(float, G_PACE_SPEED) = 1.0f;
    } else if (GVAR(int32_t, G_GAME_MODE) == 3) {
        GVAR(float, G_PACE_SPEED) = base;
    } else if (avg < 60) {
        GVAR(float, G_PACE_SPEED) = 1.0f;
    } else {
        float step = (float)GVAR(int32_t, G_FIELDS_THIS_FRAME) * gdl_bits_float(0x3991A2B4u); /* 1/3600 */
        float cur = GVAR(float, G_PACE_SPEED), next;
        int reach;
        if (base < cur) {
            next = -(step * 4.0f - cur);
            reach = next <= base;
        } else {
            next = cur + step;
            reach = base <= next;
        }
        GVAR(float, G_PACE_SPEED) = reach ? base : next;
    }
    f = GVAR(float, G_PACE_SPEED);
    GVAR(float, G_PACE_SPEED_INV) = 0.1f < f ? 1.0f / f : 10.0f;
}

/* 0x8001FD2C
 * A player leaving the level (exit timer +0x1AE).  On the first call with a
 * destination the timer starts at 50 fields, the exit sound plays once, the
 * destination level (+0x768) is chosen from the character-select state and
 * the death-light flash starts.  While the timer runs the player rises
 * (0.3 per field in level B5, otherwise sinks 0.12) until above its start;
 * when it runs out the player is in state 7 and the camera and passport are
 * told. */
void PlayerExitTick(gaddr player, int32_t dest)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    Player *p = GPTR(Player, player);
    float v0, v1, v2, fields;

    if (p->exit_timer == 0 && dest != 0) {
        int32_t sel;
        p->exit_timer = 50;
        if (GVAR(int32_t, G_CAMERA_FREEZE2) == 0) {
            gdl_call_i4(FN_SOUND_EXIT, player + 0x34, 0, 0, 0);
            GVAR(int32_t, G_CAMERA_FREEZE2) = 1;
        }
        sel = GVAR(int32_t, G_CHARACTER_SELECT);
        p->exit_top = p->exit_base;
        if (0xFFFF < sel)
            p->exit_dest = sel - 0x10000;
        else if (sel >= 13)
            p->exit_dest = GVAR(int32_t, G_DEMO_LEVEL);
        else if (sel >= 3)
            p->exit_dest = ((sel - 3) & 0xFF) | 0xC00;
        else if (sel == 2)
            p->exit_dest = dest >= 0 ? dest : GVAR(int32_t, G_EXIT_DEST_2);
        else if (sel >= 0)
            p->exit_dest = dest >= 0 ? dest : (int32_t)gdl_call_i4(FN_WORLD_F198, 1, 0, 0, 0);
        else
            p->exit_dest = dest >= 0 ? dest : (int32_t)gdl_call_i4(FN_WORLD_F2B8, 1, 0, 0, 0);
        if (!(GVAR(int32_t, G_CHARACTER_SELECT) > 0))
            p->exit_dest = (int32_t)gdl_call_i4(FN_WORLD_F198, 1, 0, 0, 0);
        {
            gdl_guest_regs r = { { player + 0x734, GVAR(uint32_t, G_EFFECT_TEXMOD_LIGHT), 10, gdl_fbits(0.5f) } };
            r.stack[0] = 1;
            r.stack_words = 1;
            gdl_guest_call(FN_FLASH_STATE_INIT, &r);
        }
    }
    p->exit_timer = (uint16_t)(p->exit_timer - GVAR(uint16_t, G_FIELDS_THIS_FRAME));
    if (!((int16_t)p->exit_timer > 0)) {
        p->exit_timer = 0;
        if (p->state == 7)
            return;
        p->state = 7;
        CameraTrackRemove(player + 0x0C);
        if (gdl_call_i4(FN_PASSPORT_65048, player, 0, 0, 0) != 0)
            gdl_call_i4(FN_PASSPORT_64A8C, player, 0, 0, 0);
        return;
    }
    if (!(p->exit_top < p->pos[1] + (p->exit_7e4 + p->exit_7e4) + 1.0f))
        return;
    v0 = 0.0f;
    v1 = gdl_call_i4(FN_STRCMP, GVAR(gaddr, G_LEVEL_INFO) + 8, STR_LEVEL_B5, 0, 0) == 0 ? 0.3f : -0.12f;
    v2 = 0.0f;
    fields = (float)GVAR(int32_t, G_FIELDS_THIS_FRAME);
    v0 = v0 * fields;
    v1 = v1 * fields;
    v2 = v2 * fields;
    p->pos[0] = p->pos[0] + v0;
    p->pos[1] = p->pos[1] + v1;
    p->pos[2] = p->pos[2] + v2;
}
