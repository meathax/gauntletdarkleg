/* Module "character_select", screens between levels (wave 1c): the per-frame update of the level-end screen
 * (0x800876AC).  See character_select.h. */
#include "gdl_fp.h"
#include "character_select.h"
#include "game/player.h"
#include "engine/mb_tree.h"
#include "ui/text.h"
#include "math/gdl_math.h"   /* RandFloat, VecRotateY, VecTilt */

#define I32(a) GVAR(int32_t, a)
#define U32(a) GVAR(uint32_t, a)
#define F32(a) GVAR(float, a)
#define PLAYER_AT(i) ((gaddr)(G_PLAYERS + (uint32_t)(i) * PLAYER_STRIDE))
#define REC(r) GPTR(Player, r)

/* 0x800876AC  One frame of the screen between levels (state 0x4017 or 0x4012).  The world animations, the texture
 * animations of the files and of the players and the special texture changes tick.  With one player (game flags
 * bit 2) the end time of the screen is held 5 s ahead.  CS_LEVELADV_STEP then selects:
 *  0 when the end time is up: it is set 99 s ahead, the step is 1, the screen's music (stream B, message kind + 3)
 *    starts and the wizard is created;
 *  1 until the end time is up the text of the message (RuneTextReveal of CS_LEVELADV_MSG: reveal index
 *    CS_LEVELADV_REVEAL, frame counter / 2, 16 characters) is revealed step by step: a step that returned a
 *    positive count waits 60 fields, then the next index; a negative one waits 60 fields, then sets the index to -1
 *    (end of the text), after which the end time is pulled in to 5 s ahead; at the end time the step becomes 99;
 *    the wizard is placed in each case;
 *  99 the music (stream B part 9) ends the screen: the players in state 1 become state 7 (state 7 stays), each one
 *    that the passport check reports is committed, the wizard is placed and 1 is returned.
 * In the other steps the players in state 7 are placed in the line-up in order of those with a new level
 * (CS_LEVELADV_TO >= 0; LineupPlace) and attached to the floor.  Returns 0 except when the screen is over (1). */
int32_t LevelAdvUpdate(void)
{
    GDL_SAVED_OWN(0x001F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 (saved_width_own.py) */
    int32_t placed = 0;
    int32_t step;
    float left;

    gdl_guest_frame(0x48);
    gdl_call_i4(FN_CS_WORLD_ANIMS_UPDATE, 0, 0, 0, 0);
    if (U32(CS_ANIM_TICK_FLAG) != 0)
        gdl_call_i4(FN_CS_ANIM_FILE_TICK, 0, 0, 0, 0);
    for (int32_t i = 0; i < 4; i++)
        gdl_call_i4(FN_CS_PLAYER_FILES_TICK, (uint32_t)i, 0, 0, 0);
    gdl_call_i4(FN_CS_TEXMOD_TICK, 0, 0, 0, 0);
    if ((U32(CS_GAME_FLAGS) & 4) != 0)
        F32(CS_LEVELADV_END_TIME) = F32(CS_GAME_TIME) + 5.0f;
    left = F32(CS_LEVELADV_END_TIME) - F32(CS_GAME_TIME);
    step = I32(CS_LEVELADV_STEP);
    if (step == 1) {
        if (left < 0.0f) {
            I32(CS_LEVELADV_STEP) = 99;
        } else if (I32(CS_LEVELADV_REVEAL) < 0) {
            if (F32(CS_GAME_TIME) + 5.0f < F32(CS_LEVELADV_END_TIME))
                F32(CS_LEVELADV_END_TIME) = F32(CS_GAME_TIME) + 5.0f;
        } else {
            int32_t got;

            I32(CS_LEVELADV_COUNT) = I32(CS_LEVELADV_COUNT) + I32(CS_FIELDS_THIS_FRAME);
            got = (int32_t)gdl_call_i4(FN_CS_RUNE_REVEAL, U32(CS_LEVELADV_MSG), (uint32_t)I32(CS_LEVELADV_REVEAL),
                                       (uint32_t)(I32(CS_LEVELADV_COUNT) >> 1), 0x10);
            if (got > 0) {
                if (I32(CS_LEVELADV_WAIT) < 0x3C) {
                    I32(CS_LEVELADV_WAIT) = I32(CS_LEVELADV_WAIT) + I32(CS_FIELDS_THIS_FRAME);
                } else {
                    I32(CS_LEVELADV_COUNT) = 0;
                    I32(CS_LEVELADV_WAIT) = 0;
                    I32(CS_LEVELADV_REVEAL) = I32(CS_LEVELADV_REVEAL) + 1;
                }
            } else if (got < 0) {
                if (I32(CS_LEVELADV_WAIT) < 0x3C)
                    I32(CS_LEVELADV_WAIT) = I32(CS_LEVELADV_WAIT) + I32(CS_FIELDS_THIS_FRAME);
                else
                    I32(CS_LEVELADV_REVEAL) = -1;
            }
        }
        gdl_call_i4(FN_CS_WIZARD_PLACE, CS_WIZARD_POS, 0, 0, 0);
    } else if (step < 2) {
        if (step == 0 && left < 0.0f) {
            F32(CS_LEVELADV_END_TIME) = F32(CS_GAME_TIME) + 99.0f;
            I32(CS_LEVELADV_STEP) = 1;
            gdl_call_i4(FN_CS_AUDIO_STREAM_B, (uint32_t)(I32(CS_LEVELADV_MSG_KIND) + 3), 0, 0, 0);
            gdl_call_i4(FN_CS_WIZARD_CREATE, CS_WIZARD_POS, 0, 0, 0);
        }
    } else if (step == 99) {
        gdl_call_i4(FN_CS_AUDIO_STREAM_B, 9, 0, 0, 0);
        for (int32_t i = 0; i < 4; i++) {
            gaddr rec = PLAYER_AT(i);

            if (REC(rec)->state == 7 || REC(rec)->state == 1) {
                REC(rec)->state = 7;
                if (gdl_call_i4(FN_CS_PASSPORT_KEEP, rec, 0, 0, 0) != 0)
                    gdl_call_i4(FN_CS_PASSPORT_COMMIT, rec, 0, 0, 0);
            }
        }
        gdl_call_i4(FN_CS_WIZARD_PLACE, CS_WIZARD_POS, 0, 0, 0);
        gdl_guest_frame_release();
        return 1;
    }
    for (int32_t i = 0; i < 4; i++) {
        gaddr rec = PLAYER_AT(i);

        if (REC(rec)->state == 7) {
            int32_t slot = placed;

            if (I32(CS_LEVELADV_TO + (uint32_t)i * 4u) >= 0) {
                placed++;
                gdl_call_i4(FN_CS_LINEUP_PLACE, rec, (uint32_t)slot, 0, 0);
            }
            gdl_call_i4(FN_CS_FLOOR_ATTACH, rec, 0, 0, 0);
        }
    }
    gdl_guest_frame_release();
    return 0;
}

/* the plume of sparks: EffectStartPlume(position record, velocity, size, 6.0, 0x258) (bridged, stack word) */
static void spark_plume(gaddr pos, gaddr vel, float size)
{
    gdl_guest_regs r = { { 0 } };

    r.a[0] = pos;
    r.a[1] = vel;
    r.a[2] = gdl_fbits(size);
    r.a[3] = gdl_fbits(6.0f);
    r.stack[0] = 0x258;
    r.stack_words = 1;
    gdl_guest_call(FN_CS_SPARK_PLUME, &r);
}

/* MBOX_FindTexture(name, 0, set, set, 1) as guest code (the mode is the stack word) */
static int32_t find_texture(gaddr name, int32_t set)
{
    gdl_guest_regs r = { { 0 } };

    r.a[0] = name;
    r.a[1] = 0;
    r.a[2] = (uint32_t)set;
    r.a[3] = (uint32_t)set;
    r.stack[0] = 1;
    r.stack_words = 1;
    gdl_guest_call(FN_CS_FIND_TEXTURE, &r);
    return (int32_t)r.v0;
}

/* 0x80086818  One frame of the promotion screen (state 0x4012), steps in CS_LEVELADV_STEP (end time CS_LEVELADV_END_TIME):
 *  0..3 the player of that number (when it has a new level, CS_LEVELADV_TO >= 0): at the end time its level is the new one,
 *       its model files are those of CS_LEVELADV_FILES (level / 10 selects the model), it is unloaded, loaded again and a
 *       plume and the help message 0x65 start at its node; seven seconds on, the next step;
 *  4    two seconds, then the fade-out (5);
 *  5    fade (the blit CS_TRANSITION_BLIT turns transparent over the last second); step 9 when the time is up;
 *  9    next slot (CsNextSlot): none: step 0x14; else the retire world, one player, the screen set-up, two seconds, step 10;
 *  10   the slot's player becomes level 99 at the end time (plume and help message again, 16 s, step 11), the
 *       "<character>_BANNER" texture is put on the BANNER blit unless game flags bit 1 is set;
 *  11   fade in / out and the text reveal (RuneTextReveal 0x96 after the last 7 s), sparks flying off two points (a plume
 *       with random direction and size each, then a random wait of 1.0 to 1.5 s) and the camera swings in (yaw speed up to
 *       pi / 6 a second, distance and pitch change); at the end time the next slot, step 9;
 *  0x14 with nobody to show step 0x5A, else the first score-code screen (0x15);
 *  0x15 the first player from the slot CS_SLOT_CUR on whose passport is missing a record (PassportMissing) gets the
 *       "contest2" screen: its code text (HiscoreMakeCode) and the four sweepstakes page blits; 60 s, 0x16;
 *  0x16 the pages: when the end time is up or after the second time when button 0x800 is pressed the next page of the four
 *       blits (sweepstakes_pg<page><n>) shows, page 2 for ten seconds, the rest six; page 1 prints the code; after page 5 0x17;
 *  0x17 the passport of the player is committed, its legend entry added and found, 0x18;
 *  0x18 the hiscore screen updates; when it is done the next slot's screen (0x15);
 *  0x5A at the end time 99;
 *  99   the music ends the screen: players in state 1 become state 7 and their passports are committed; returns 1.
 * In every other step the players in state 7 are put in the line-up and attached to the floor (as LevelAdvUpdate).  Returns 0 else. */
int32_t LevelAdvPromoteUpdate(void)
{
    GDL_SAVED_OWN(0x003F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(0x98);
    gaddr text = frame + 0x18;
    gaddr vec = frame + 0x38;
    int32_t step;
    int32_t placed = 0;
    float left;

    if (I32(CS_LEVELADV_STEP) < 0x14) {
        gdl_call_i4(FN_CS_WORLD_ANIMS_UPDATE, 0, 0, 0, 0);
        if (U32(CS_ANIM_TICK_FLAG) != 0)
            gdl_call_i4(FN_CS_ANIM_FILE_TICK, 0, 0, 0, 0);
        for (int32_t i = 0; i < 4; i++)
            gdl_call_i4(FN_CS_PLAYER_FILES_TICK, (uint32_t)i, 0, 0, 0);
        gdl_call_i4(FN_CS_TEXMOD_TICK, 0, 0, 0, 0);
        gdl_call_i4(FN_CS_EFFECTS_UPDATE, 0, 0, 0, 0);
        if ((U32(CS_GAME_FLAGS) & 4) != 0)
            F32(CS_LEVELADV_END_TIME) = F32(CS_GAME_TIME) + 5.0f;
    }
    step = I32(CS_LEVELADV_STEP);
    left = F32(CS_LEVELADV_END_TIME) - F32(CS_GAME_TIME);
    if ((uint32_t)step < 100u) {
        switch (step) {
        case 0: case 1: case 2: case 3:
            if (left < 0.0f) {
                int32_t to = I32(CS_LEVELADV_TO + (uint32_t)step * 4u);

                if (to < 0) {
                    I32(CS_LEVELADV_STEP) = step + 1;
                } else {
                    gaddr rec = PLAYER_AT(step);
                    gaddr files = G_PLAYER_FILES + (uint32_t)step * 0x3Cu;
                    gaddr mine = CS_LEVELADV_FILES + (uint32_t)step * 0x3Cu;
                    uint32_t effect;

                    REC(rec)->level = to;
                    I32(files) = REC(rec)->character;
                    I32(files + 4) = REC(rec)->level / 10;
                    I32(files + 0xC) = I32(mine + 0xC);
                    I32(files + 0x10) = I32(mine + 0x10);
                    I32(files + 0x20) = I32(mine + 0x20);
                    gdl_call_i4(FN_CS_PLAYER_UNLOAD, (uint32_t)step, 0, 0, 0);
                    gdl_call_i4(FN_CS_PLAYER_LOAD, (uint32_t)step, rec, 0, 0);
                    effect = gdl_call_i4(FN_CS_EFFECT_TABLE, 0, (uint32_t)step, 0, 0);
                    gdl_call_i4(FN_CS_EFFECT_PARENT, effect, U32(rec + 0xC), 0, 0);
                    gdl_call_i4(FN_CS_HELP_SHOW, 0x65, (uint32_t)step, rec + 0x44, 0);
                    I32(CS_LEVELADV_STEP) = I32(CS_LEVELADV_STEP) + 1;
                    F32(CS_LEVELADV_END_TIME) = F32(CS_GAME_TIME) + 7.0f;
                }
            }
            break;
        case 4:
            if (left < 0.0f) {
                I32(CS_LEVELADV_STEP) = 5;
                F32(CS_LEVELADV_END_TIME) = F32(CS_GAME_TIME) + 2.0f;
            }
            break;
        case 5:
            if (left <= 0.0f) {
                I32(CS_LEVELADV_STEP) = 9;
            } else if (left < 1.0f) {
                F32(CS_LEVELADV_FADE) = left + left + -1.0f;
                if (U32(CS_TRANSITION_BLIT) != 0)
                    GPTR(uint8_t, U32(CS_TRANSITION_BLIT))[5] = (uint8_t)(int32_t)(left * 255.0f);
            }
            break;
        case 9:
            if (CsNextSlot() == 0) {
                I32(CS_LEVELADV_STEP) = 0x14;
            } else {
                gdl_call_i4(FN_CS_LEVELADV_WORLD_LOAD, (uint32_t)I32(CS_SLOT_CUR), 1, 0, 0);
                gdl_call_i4(FN_CS_LEVELADV_PLAYER_ONE, 0, 0, 0, 0);
                gdl_call_i4(FN_CS_LEVELADV_SCREEN_INIT, 0, 0, 0, 0);
                I32(CS_LEVELADV_STEP) = 10;
                F32(CS_LEVELADV_END_TIME) = F32(CS_GAME_TIME) + 2.0f;
            }
            break;
        case 10: {
            gaddr rec;
            uint32_t effect;
            int32_t slot;

            if (I32(CS_LEVELADV_ACTIVE) < 2)
                gdl_call_i4(FN_CS_AUDIO_STREAM_A, 2, 0, 0, 0);
            I32(CS_LEVELADV_ACTIVE) = 2;
            if (left < 0.0f) {
                slot = I32(CS_SLOT_CUR);
                rec = PLAYER_AT(slot);
                REC(rec)->level = 99;
                MBNodeSetFlags(U32(rec + 0xC), 8, 0);
                effect = gdl_call_i4(FN_CS_EFFECT_TABLE, 0, (uint32_t)slot, 0, 0);
                gdl_call_i4(FN_CS_EFFECT_PARENT, effect, U32(rec + 0xC), 0, 0);
                gdl_call_i4(FN_CS_HELP_SHOW, 0x65, (uint32_t)slot, rec + 0x44, 0);
                I32(CS_LEVELADV_STEP) = I32(CS_LEVELADV_STEP) + 1;
                F32(CS_LEVELADV_END_TIME) = F32(CS_GAME_TIME) + 16.0f;
            }
            if ((U32(CS_GAME_FLAGS) & 2) == 0) {
                int32_t first, second;

                gdl_call_i4(FN_CS_SPRINTF, text, STR_CS_BANNER_FMT, CS_CLASS_ABBR + (uint32_t)I32(PLAYER_AT(I32(CS_SLOT_CUR)) + 4) * 4u, 0);
                first = find_texture(STR_CS_BANNER, I32(CS_LEVELADV_WORLD));
                second = find_texture(text, I32(CS_LEVELADV_WORLD));
                if (first > 0) {
                    uint32_t record = gdl_call_i4(FN_CS_TEXTURE_RECORD, (uint32_t)second, 0, 0, 0);

                    gdl_call_i4(FN_CS_TEXTURE_RECORD_SET, (uint32_t)first, record, 0, 0);
                }
            }
            break;
        }
        case 11: {
            if (left <= 0.0f) {
                I32(CS_SLOT_CUR) = I32(CS_SLOT_CUR) + 1;
                if (!(I32(CS_SLOT_CUR) < 4))
                    I32(CS_SLOT_CUR) = -1;
                I32(CS_LEVELADV_STEP) = 9;
            } else if (left < 1.0f) {
                F32(CS_LEVELADV_FADE) = left + left + -1.0f;
                if (U32(CS_TRANSITION_BLIT) != 0)
                    GPTR(uint8_t, U32(CS_TRANSITION_BLIT))[5] = (uint8_t)(int32_t)(left * 255.0f);
            } else if (left < 7.0f) {
                if (I32(CS_LEVELADV_ACTIVE) < 3) {
                    I32(CS_LEVELADV_ACTIVE) = 3;
                    gdl_call_i4(FN_CS_AUDIO_STREAM_A, 3, 0, 0, 0);
                }
                gdl_call_i4(FN_CS_RUNE_REVEAL, 0x96, 0, (uint32_t)(int32_t)((7.0f - left) * 30.0f), 0x10);
            }
            for (uint32_t i = 0; i < 2; i++) {
                if (F32(CS_SPARK_TIMES + i * 4u) <= F32(CS_GAME_TIME)) {
                    float r1 = RandFloat(0.5f);
                    float r2 = RandFloat(3.0f);
                    float size = r1 + 1.0f;
                    float scale = r2 + 6.0f;
                    float angle = F32(CS_SPARK_ANGLES + i * 4u);
                    float r3 = RandFloat(gdl_bits_float(0x3F060A92u));
                    float a2;

                    a2 = r3 + gdl_bits_float(0x3F860A92u);
                    VecRotateY(GPTR(const float, CS_SPARK_AXIS), GPTR(float, vec), angle);
                    VecTilt(GPTR(const float, vec), GPTR(float, vec), -a2);
                    F32(vec) = F32(vec) * scale;
                    F32(vec + 4) = F32(vec + 4) * scale;
                    F32(vec + 8) = F32(vec + 8) * scale;
                    spark_plume(CS_SPARK_POS + i * 0xCu, vec, size);
                    F32(CS_SPARK_TIMES + i * 4u) = F32(CS_GAME_TIME) + 1.0f + RandFloat(0.5f);
                }
            }
            {
                float yaw_v = F32(CS_FRAME_TIME) * gdl_bits_float(0x3F060A92u) + F32(CS_CAM_YAW_V);
                float limit = gdl_bits_float(0x3F060A92u);
                float yaw;

                F32(CS_CAM_YAW_V) = yaw_v;
                if (yaw_v < 0.0f)
                    yaw_v = 0.0f;
                else if (!(yaw_v <= limit))
                    yaw_v = limit;
                F32(CS_CAM_YAW_V) = yaw_v;
                yaw = yaw_v * F32(CS_FRAME_TIME) + F32(CS_CAM_YAW);
                F32(CS_CAM_YAW) = yaw;
                F32(CS_CAM_DIST) = F32(CS_CAM_DIST) - F32(CS_FRAME_TIME);
                F32(CS_CAM_PITCH) = F32(CS_FRAME_TIME) * gdl_bits_float(0xBD0EFA36u) + F32(CS_CAM_PITCH);
            }
            break;
        }
        case 0x14:
            if (I32(CS_LEVELADV_SPARE) == 0) {
                I32(CS_LEVELADV_STEP) = 0x5A;
                break;
            }
            I32(CS_LEVELADV_STEP) = I32(CS_LEVELADV_STEP) + 1;
            I32(CS_SLOT_CUR) = 0;
            /* fall through */
        case 0x15: {
            int32_t i = I32(CS_SLOT_CUR);

            if (i < 4) {
                gaddr rec = PLAYER_AT(i);

                for (; i < 4; i++, rec += PLAYER_STRIDE) {
                    if (I32(CS_SLOTS + (uint32_t)i * 4u) < 0)
                        continue;
                    if (gdl_call_i4(FN_CS_PASSPORT_KEEP, rec, 0, 0, 0) != 0)
                        break;
                }
            }
            if (i == 4) {
                I32(CS_LEVELADV_STEP) = 0x5A;
                F32(CS_LEVELADV_END_TIME) = F32(CS_GAME_TIME) + 5.0f;
            } else {
                gdl_call_i4(FN_CS_SHOW_STATIC, (uint32_t)-1, 1, (uint32_t)-1, 0);
                gdl_call_i4(FN_CS_HUD_VISIBLE, 1, 0, 0, 0);
                I32(CS_SLOT_CUR) = i;
                gdl_call_i4(FN_CS_ANIM_FILE_LOAD, STR_CS_CONTEST, 0, 1, (uint32_t)-1);
                gdl_call_i4(FN_CS_MAKE_CODE, CS_LEVELADV_CODE, PLAYER_AT(I32(CS_SLOT_CUR)), 0, 0);
                for (int32_t k = 0; k < 4; k++) {
                    gdl_call_i4(FN_CS_SPRINTF, text, STR_CS_SWEEP_V, (uint32_t)k, 0);
                    I32(CS_LEVELADV_BLITS + (uint32_t)k * 4u) =
                        (int32_t)gdl_call_i4(FN_CS_ADD_BLIT_BY_NAME, text, U32(CS_SWEEP_XY + (uint32_t)k * 8u), U32(CS_SWEEP_XY + (uint32_t)k * 8u + 4), 0);
                }
                I32(CS_LEVELADV_PAGE) = 1;
                I32(CS_LEVELADV_STEP) = I32(CS_LEVELADV_STEP) + 1;
                F32(CS_LEVELADV_END_TIME) = F32(CS_GAME_TIME) + 60.0f;
                F32(CS_PROMO_TIME2) = F32(CS_GAME_TIME) + 15.0f;
            }
            break;
        }
        case 0x16:
            if (left <= 0.0f || (F32(CS_PROMO_TIME2) <= F32(CS_GAME_TIME) && (U32(CS_BUTTONS_CCF4) & 0x800) != 0)) {
                if (I32(CS_LEVELADV_PAGE) >= 6) {
                    I32(CS_LEVELADV_STEP) = I32(CS_LEVELADV_STEP) + 1;
                    break;
                }
                for (int32_t k = 0; k < 4; k++) {
                    gdl_call_i4(FN_CS_SPRINTF, text, STR_CS_SWEEP_PAGE, (uint32_t)I32(CS_LEVELADV_PAGE), (uint32_t)k);
                    gdl_call_i4(FN_CS_BLIT_SET_TEXTURE, U32(CS_LEVELADV_BLITS + (uint32_t)k * 4u), text, 0, 0);
                }
                I32(CS_LEVELADV_PAGE) = I32(CS_LEVELADV_PAGE) + 1;
                if (I32(CS_LEVELADV_PAGE) == 2) {
                    F32(CS_LEVELADV_END_TIME) = F32(CS_GAME_TIME) + 10.0f;
                    F32(CS_PROMO_TIME2) = F32(CS_GAME_TIME) + 5.0f;
                } else {
                    F32(CS_LEVELADV_END_TIME) = F32(CS_GAME_TIME) + 6.0f;
                    F32(CS_PROMO_TIME2) = F32(CS_GAME_TIME) + 2.0f;
                }
            }
            if (I32(CS_LEVELADV_PAGE) == 1) {
                F32(frame + 0x10) = 1.0f;
                U32(frame + 0x14) = CS_LEVELADV_CODE;
                TextPrintfScaled(-0x100, 0x12C, 7, 0xFFFFFF, 1.0f, CS_LEVELADV_CODE);
            }
            break;
        case 0x17:
            gdl_call_i4(FN_CS_SHOW_STATIC, (uint32_t)-1, 1, (uint32_t)-1, 0);
            gdl_call_i4(FN_CS_HUD_VISIBLE, 1, 0, 0, 0);
            gdl_call_i4(FN_CS_HISCORE_LOAD, 1, gdl_fbits(10.0f), 0, 0);
            gdl_call_i4(FN_CS_PASSPORT_COMMIT, PLAYER_AT(I32(CS_SLOT_CUR)), 0, 0, 0);
            gdl_call_i4(FN_CS_LEGEND_ADD, (uint32_t)I32(CS_SLOT_CUR), 0, 0, 0);
            gdl_call_i4(FN_CS_LEGEND_FIND, (uint32_t)I32(CS_SLOT_CUR), 0, 0, 0);
            I32(CS_LEVELADV_STEP) = I32(CS_LEVELADV_STEP) + 1;
            break;
        case 0x18:
            if (gdl_call_i4(FN_CS_HISCORE_UPDATE, 0, 0, 0, 0) != 0) {
                I32(CS_LEVELADV_STEP) = 0x15;
                I32(CS_SLOT_CUR) = I32(CS_SLOT_CUR) + 1;
            }
            break;
        case 0x5A:
            if (left < 0.0f)
                I32(CS_LEVELADV_STEP) = 99;
            break;
        case 99:
            gdl_call_i4(FN_CS_AUDIO_STREAM_A, 99, 0, 0, 0);
            for (int32_t i = 0; i < 4; i++) {
                gaddr rec = PLAYER_AT(i);

                if (REC(rec)->state == 7 || REC(rec)->state == 1) {
                    REC(rec)->state = 7;
                    if (gdl_call_i4(FN_CS_PASSPORT_KEEP, rec, 0, 0, 0) != 0)
                        gdl_call_i4(FN_CS_PASSPORT_COMMIT, rec, 0, 0, 0);
                }
            }
            gdl_guest_frame_release();
            return 1;
        default:
            break;
        }
    }
    for (int32_t i = 0; i < 4; i++) {
        gaddr rec = PLAYER_AT(i);

        if (REC(rec)->state == 7) {
            int32_t slot = placed;

            if (I32(CS_LEVELADV_TO + (uint32_t)i * 4u) >= 0) {
                placed++;
                gdl_call_i4(FN_CS_LINEUP_PLACE, rec, (uint32_t)slot, 0, 0);
            }
            gdl_call_i4(FN_CS_FLOOR_ATTACH, rec, 0, 0, 0);
        }
    }
    gdl_guest_frame_release();
    return 0;
}
