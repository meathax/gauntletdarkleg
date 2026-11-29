/* Module viewers, part 2: the model viewer (0x80067B70) and the frame / ambient screen (0x80069AC8).  Developer screens: the
 * debug controller (not read in play) steps their selections.  Both keep one object node ("AAANULLOBJ" at 0x8012C0B4) whose
 * rotation and position the pads move. */
#include "viewers_common.h"

#define VV_MODEL_SEL     0x8019EAF0u /* int: selected model */
#define VV_MODEL_COUNT   0x8019EAECu /* int: models in the list */
#define VV_MODEL_ROWS    0x8019EB00u /* int[]: selected part of each model */
#define VV_MODEL_LISTS   0x8019EC68u /* gaddr: 8-byte records per model (+0 part records of 24 bytes, +4 their number) */
#define VV_MODEL_STEP    0x8019EC74u /* int: animation step of the selected part (+0x16 of the part record: its length) */
#define VV_MODEL_LAST    0x80154F34u /* int: model of the last information update */
#define VV_MODEL_LAST_ROW 0x80154F38u /* int: part of the last information update */
#define VV_INFO_MODEL    0x8015780Cu /* float: model number handed to the information panel */
#define VV_INFO_STEP     0x80157834u /* float: part / step handed to the information panel */
#define VV_INFO_SCROLL   0x8015785Cu /* float: -1.0 */
#define VV_PAD_STEP      0x8021D6E0u /* u32: held buttons of pad 0 (0x400 steps the animation) */
#define VV_PAD_FLAGS     0x8021D6F0u /* u32: held buttons of pad 1 (0x800 sets the node flag 0x200000) */
#define VV_NODE_FLAG_VIEW 0x200000u

/* 0x80067B70
 * The model viewer: sets up an empty object node with one light on the first call, then every frame steps the selected model
 * (list of "M%d" tabs on line 2) and its part, looks the part's object up, updates the information panel numbers when the
 * selection changed, steps the animation counter, rotates / moves the node with the pads and prints the name, the RAD / LOD /
 * TRIS / OBJ / DEF / ID line (line 44) and the POS / PYR line (line 45).  Returns 1 (and tears the node down) when the exit
 * button is pressed. */
uint32_t DebugModelViewer(void)
{
    GDL_SAVED_OWN(0x00FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(0xA8);
    gaddr text = frame + 0x28u;
    gaddr list, node, info, lod;
    uint32_t sel, row, old_row, found, state, step, done;
    uint32_t args[6];

    if (DBG_U32(VV_NODE) == 0) {
        vv_lights();
        DBG_U32(VV_NODE) = gdl_call_i4(FN_VV_MB_NEW_NODE, 0x8012C0B4u, 0x80158D60u, 0, 0);
        DBG_U32(VV_CLEAR_SEL) = 1;
        DBG_U32(VV_MODEL_STEP) = 0;
    }
    vv_clear_color();
    sel = (uint32_t)DebugStepInt(0, 0, DBG_I32(VV_MODEL_SEL), 0, DBG_I32(VV_MODEL_COUNT));
    DBG_U32(VV_MODEL_SEL) = sel;
    list = DBG_U32(VV_MODEL_LISTS) + sel * 8u;
    old_row = DBG_U32(VV_MODEL_ROWS + sel * 4u);
    row = (uint32_t)DebugStepInt(1, 0, DBG_I32(VV_MODEL_ROWS + sel * 4u), 0, DBG_I32(list + 4));
    sel = DBG_U32(VV_MODEL_SEL);
    DBG_U32(VV_MODEL_ROWS + sel * 4u) = row;
    if (row != old_row)
        DBG_U32(VV_MODEL_STEP) = 0;
    row = DBG_U32(VV_MODEL_ROWS + sel * 4u);
    found = gdl_call_i4(FN_VV_MB_FIND_OBJECT, DBG_U32(list) + row * 24u, sel, sel, 1);
    step = DBG_U32(VV_MODEL_STEP);
    sel = DBG_U32(VV_MODEL_SEL);
    if (sel != DBG_U32(VV_MODEL_LAST) || DBG_U32(VV_MODEL_ROWS + sel * 4u) != DBG_U32(VV_MODEL_LAST_ROW)) {
        DBG_F32(VV_INFO_MODEL) = (float)(int32_t)sel;
        DBG_F32(VV_INFO_STEP) = (float)(int32_t)((found + step) & 0xFFFFu);
        DBG_U32(VV_MODEL_LAST) = sel;
        DBG_U32(VV_INFO_SCROLL) = 0xBF800000u;
        DBG_U32(VV_MODEL_LAST_ROW) = DBG_U32(VV_MODEL_ROWS + sel * 4u);
    }
    gdl_call_i4(FN_VV_MB_SET_OBJECT, DBG_U32(VV_NODE), 0, 0, 0);
    vv_texture_override();
    if (DBG_U32(VV_PAD_STEP) & 0x400u) {
        /* step the animation counter; it wraps at the length of the part */
        gaddr part = DBG_U32(list) + DBG_U32(VV_MODEL_ROWS + DBG_U32(VV_MODEL_SEL) * 4u) * 24u;

        step = DBG_U32(VV_MODEL_STEP) + 1;
        DBG_U32(VV_MODEL_STEP) = step;
        if ((int32_t)GVAR(int16_t, part + 0x16) < (int32_t)step)
            DBG_U32(VV_MODEL_STEP) = 0;
    }
    if (DBG_U32(VV_PAD_FLAGS) & 0x800u)
        gdl_call_i4(FN_VV_NODE_SET_FLAGS, DBG_U32(VV_NODE), VV_NODE_FLAG_VIEW, 0, 0);
    else
        gdl_call_i4(FN_VV_NODE_CLEAR_FLAGS, DBG_U32(VV_NODE), VV_NODE_FLAG_VIEW, 0, 0);
    vv_update_rotation();
    vv_update_position(VV_MODEL_DEFAULT_POS);
    vv_node_position();
    vv_tab_list(text, 0x8012C0C0u, 4, VV_MODEL_COUNT, VV_MODEL_SEL);
    state = vv_svc_state(0x1C00);
    node = DBG_U32(VV_NODE);
    lod = (uint32_t)(GVAR(uint8_t, node + 1) & 0xFu); /* detail level of the node */
    info = DBG_U32(node + 0x14) + (lod << 5) + 0xCu;  /* its record */
    vv_name_line((int32_t)DBG_U32(VV_MODEL_SEL));
    node = DBG_U32(VV_NODE);
    args[0] = DBG_U32(DBG_U32(node + 0x14) + 4);
    args[1] = lod;
    args[2] = DBG_U32(info + 0x10);
    args[3] = (uint32_t)GVAR(uint16_t, node + 0x10);
    args[4] = DBG_U32(VV_MODEL_LAST_ROW);
    args[5] = DBG_U32(DBG_U32(node + 0x14) + 0x84);
    vv_text(2, 0x2C, 0x8012C0C8u, args, 6);
    args[0] = DBG_U32(VV_POS);
    args[1] = DBG_U32(VV_POS + 4);
    args[2] = DBG_U32(VV_POS + 8);
    args[3] = DBG_U32(VV_ANG_X);
    args[4] = DBG_U32(VV_ANG_X + 4);
    args[5] = DBG_U32(VV_ANG_ROLL);
    vv_text(2, 0x2D, 0x8012C0FCu, args, 6);
    vv_svc_state(state);
    gdl_call_i4(FN_VV_MODEL_VIEW_79D0, list, 0, 0, 0);
    done = (DBG_U32(VV_PAD_STATE) & 0x100u) != 0;
    if (done) {
        gdl_call_i4(FN_VV_MB_RESET, 0, 0, 0, 0);
        DBG_U32(VV_NODE) = 0;
    }
    gdl_guest_frame_release();
    return done;
}

/* ---- the frame / ambient screen ---- */
#define VV_MOVIE_VALUE   0x80155004u /* float: frame position returned by RTMovieUpdate */
#define VV_PLAYBACK_OFF  0x8021CBB4u /* int: non-zero while the game clock is stopped */
#define VV_MOVIE_ENABLED 0x8021CC4Cu /* int */
#define VV_PAD_AMBIENT   0x8021D6ECu /* u32: held buttons of pad 0 (0x400 / 0x800 step the ambient level) */
#define FN_VV_MOVIE_START 0x8009C4C4u /* RTMovieStart(0, node) */
#define FN_VV_MOVIE_CAMERA_RELEASE 0x8009C574u /* RTMovieCameraRelease(0) */
#define FN_VV_MOVIE_UPDATE 0x8009CD4Cu /* float RTMovieUpdate(0, running): result in f0 */

/* 0x80069AC8
 * The frame / ambient screen: the same node and controls as the model viewer without the model lists; the node plays the movie
 * of the current level (RTMovieUpdate each frame; its result is shown as "FRAME") and pad 0 steps the ambient level (0.05 per
 * frame).  Lines 44 and 45 show FRAME / AMBIENT and POS / PYR.  Returns 1 on the exit button, after releasing the movie camera
 * and resetting the viewers. */
uint32_t DebugFrameAmbientViewer(void)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    gaddr node;
    gdl_guest_regs r = { { 0 } };
    uint32_t state, done, pad;
    uint32_t args[6];

    gdl_guest_frame(0x50);

    if (DBG_U32(VV_NODE) == 0) {
        vv_lights();
        DBG_U32(VV_AMBIENT) = 0;
        node = gdl_call_i4(FN_VV_MB_NEW_NODE, 0x8012C0B4u, 0x80158D60u, 0, 0);
        DBG_U32(VV_NODE) = node;
        gdl_call_i4(FN_VV_MOVIE_START, 0, node, 0, 0);
        DBG_U32(VV_CLEAR_SEL) = 1;
        if (DBG_U32(VV_MOVIE_ENABLED) == 0) {
            DBG_U32(VV_DEFAULT_POS) = DBG_U32(VV_MODEL_DEFAULT_POS);
            DBG_U32(VV_DEFAULT_POS + 8) = DBG_U32(VV_MODEL_DEFAULT_POS + 8);
            DBG_U32(VV_DEFAULT_POS + 4) = DBG_U32(VV_MODEL_DEFAULT_POS + 4);
            DBG_U32(VV_DEFAULT_POS) = 0xC0800000u;
            DBG_U32(VV_DEFAULT_POS + 8) = 0xC1C80000u;
        } else {
            DBG_U32(VV_DEFAULT_POS) = 0;
            DBG_U32(VV_DEFAULT_POS + 4) = 0;
            DBG_U32(VV_DEFAULT_POS + 8) = 0;
        }
        DBG_U32(VV_MOVIE_VALUE) = 0;
        DBG_U32(VV_POS) = DBG_U32(VV_DEFAULT_POS);
        DBG_U32(VV_POS + 4) = DBG_U32(VV_DEFAULT_POS + 4);
        DBG_U32(VV_POS + 8) = DBG_U32(VV_DEFAULT_POS + 8);
    }
    vv_clear_color();
    r.a[1] = DBG_U32(VV_PLAYBACK_OFF) == 0;
    gdl_guest_call(FN_VV_MOVIE_UPDATE, &r);
    DBG_U32(VV_MOVIE_VALUE) = r.f0;
    vv_update_rotation();
    vv_update_position(VV_DEFAULT_POS);
    pad = DBG_U32(VV_PAD_AMBIENT);
    if (pad & 0x400u)
        DBG_F32(VV_AMBIENT) = DBG_F32(VV_AMBIENT) + gdl_bits_float(0x3D4CCCCDu);
    if (pad & 0x800u)
        DBG_F32(VV_AMBIENT) = DBG_F32(VV_AMBIENT) - gdl_bits_float(0x3D4CCCCDu);
    vv_node_position();
    vv_texture_override();
    state = vv_svc_state(0x1C00);
    args[0] = DBG_U32(VV_MOVIE_VALUE);
    args[1] = DBG_U32(VV_AMBIENT);
    vv_text(2, 0x2C, 0x8012C2FCu, args, 2);
    args[0] = DBG_U32(VV_POS);
    args[1] = DBG_U32(VV_POS + 4);
    args[2] = DBG_U32(VV_POS + 8);
    args[3] = DBG_U32(VV_ANG_X);
    args[4] = DBG_U32(VV_ANG_X + 4);
    args[5] = DBG_U32(VV_ANG_ROLL);
    vv_text(2, 0x2D, 0x8012C0FCu, args, 6);
    vv_svc_state(state);
    done = (DBG_U32(VV_PAD_STATE) & 0x100u) != 0;
    if (done) {
        gdl_call_i4(FN_VV_MB_RESET, 0, 0, 0, 0);
        DBG_U32(VV_NODE) = 0;
        gdl_call_i4(FN_VV_MOVIE_CAMERA_RELEASE, 0, 0, 0, 0);
        gdl_call_i4(FN_VV_RESET, 0, 0, 0, 0);
    }
    gdl_guest_frame_release();
    return done;
}
