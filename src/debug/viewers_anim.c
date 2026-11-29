/* Module viewers, part 2: the animation viewer (0x80068FB8).  Developer screen: the debug controller (not read in play) steps its
 * selections.  The list helpers (0x80068D48 names, 0x80068EB4 frames) are in viewers_menu.c. */
#include "viewers_common.h"

#define VV_ANIM_SEL      0x8019EAF8u /* int: selected animation file */
#define VV_ANIM_COUNT    0x8019EAF4u /* int: number of animation files (copy of 0x8021CF70 made at set-up) */
#define VV_ANIM_ROWS     0x8019EB80u /* int[]: selected animation of each file */
#define VV_ANIM_FRAMES   0x8019EBD0u /* int[]: selected frame of each file */
#define VV_ANIM_FRAME    0x8019EC78u /* int: selected frame of the animation shown */
#define VV_ANIM_ENTRY    0x8019EC7Cu /* gaddr: animation record the tree was built for */
#define VV_ANIM_TREE     0x8019EC80u /* Atree: +0 root node, +0x14 s16 number of frames, +0x1C word shown as FRAME, +0x38 s16 */
#define VV_ANIM_TABLE    0x8019EC84u /* gaddr: sequence table of the tree: 48-byte records (+0x22 s16 = frames per second) */
#define VV_ANIM_POS      0x8019ECCCu /* float: playback position of the animation, -1.0 = restart */
#define VV_ANIM_FILES    0x8022CDA0u /* gaddr[]: animation file per entry (+0 number of animations, +4 table of 36-byte records) */
#define VV_ANIM_ENABLED  0x8022CD50u /* int[]: >= 0 when the file has texture animations to scan */
#define VV_ANIM_PARAMS   0x8022CDF0u /* 16-byte records: build parameters per file */
#define VV_ANIM_BUILD_KEEP 0x8021D260u /* int: saved and restored around AtreeBuild when non-zero */
#define VV_ANIM_STEP_PAD 0x8021D6E0u /* u32: held buttons of pad 0: 0x400 next animation, 0x200 previous */
#define VV_ANIM_AMBIENT_PAD 0x8021D6ECu /* u32: held buttons: 0x400 / 0x800 step the ambient level */
#define VV_ANIM_GAME_DT  0x8021CF5Cu /* float: seconds of the last frame */
#define VV_ANIM_LOCAL_COUNT 0x8021CF70u /* int */
#define VV_PLAYBACK_STOPPED 0x8021CBB4u /* int: non-zero while the game clock is stopped */

#define FN_VV_ATREE_BUILD  0x8006D7A0u /* AtreeBuild(record, tree, parameters, 0): the root node */
#define FN_VV_ATREE_FREE   0x8006E0BCu /* AtreeFreeTree(tree) */
#define FN_VV_ATREE_FRAME  0x8006E6D0u /* AtreeSetFrame(tree, sequence, frame, apply) */
#define FN_VV_TEX_ANIMS    0x8006F010u /* AnimFileTexAnimsTick(file) */
#define FN_VV_TEX_SCROLL   0x8006F17Cu /* called with the file when the selection changes (TexmodAddScroll) */
#define FN_VV_NODE_REPARENT 0x800ABAF0u /* MBNodeReparent(node, parent) */
#define FN_VV_NODE_BRIGHTNESS 0x800AC5F8u /* MBNodeSetBrightness(node, brightness, flag) */

/* 0x80068FB8
 * The animation viewer: the object node as in the model viewer, a tab per animation file on line 2 ("%d "), the file name,
 * the name and frame lists (helpers 0x80068D48 and 0x80068EB4) and a line with the frame count / rate / ambient level.  Pad 0
 * steps the file (DebugStepInt), the animation (0x400 / 0x200 buttons) and the frame; a change of the selected animation frees and
 * rebuilds the animation tree under the node.  The playback position advances by the frame rate every frame unless the game
 * clock is stopped and is applied with AtreeSetFrame.  Returns 1 on the exit button. */
uint32_t DebugAnimViewer(void)
{
    GDL_SAVED_OWN(0x40FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 fp (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(0xA8);
    gaddr text = frame + 0x28u;
    gaddr file, entry, slot, table, tree;
    uint32_t sel, prev, state, pad, done, flag;
    uint32_t args[6];


    if (DBG_U32(VV_NODE) == 0) {
        vv_lights();
        DBG_U32(VV_AMBIENT) = 0;
        DBG_U32(VV_NODE) = gdl_call_i4(FN_VV_MB_NEW_NODE, 0x8012C0B4u, 0x80158D60u, 0, 0);
        DBG_U32(VV_CLEAR_SEL) = 1;
        DBG_U32(VV_ANIM_SEL) = 0;
        DBG_U32(VV_ANIM_FRAME) = 0;
        DBG_U32(VV_ANIM_ENTRY) = 0;
        DBG_U32(VV_ANIM_TREE) = 0;
        DBG_U32(VV_ANIM_POS) = 0xBF800000u;
        DBG_U32(VV_ANIM_COUNT) = DBG_U32(VV_ANIM_LOCAL_COUNT);
        DBG_U32(VV_DEFAULT_POS) = DBG_U32(VV_MODEL_DEFAULT_POS);
        DBG_U32(VV_DEFAULT_POS + 4) = DBG_U32(VV_MODEL_DEFAULT_POS + 4);
        DBG_U32(VV_DEFAULT_POS + 8) = DBG_U32(VV_MODEL_DEFAULT_POS + 8);
        DBG_U32(VV_DEFAULT_POS) = 0xC0800000u;
        DBG_U32(VV_DEFAULT_POS + 8) = 0xC1C80000u;
        DBG_U32(VV_POS) = 0xC0800000u;
        DBG_U32(VV_POS + 4) = DBG_U32(VV_MODEL_DEFAULT_POS + 4);
        DBG_U32(VV_POS + 8) = 0xC1C80000u;
    }
    vv_clear_color();
    prev = DBG_U32(VV_ANIM_SEL);
    sel = (uint32_t)DebugStepInt(0, 0, (int32_t)prev, 0, DBG_I32(VV_ANIM_COUNT));
    file = DBG_U32(VV_ANIM_FILES + sel * 4u);
    DBG_U32(VV_ANIM_SEL) = sel;
    if (sel != prev) {
        DBG_U32(VV_ANIM_FRAME) = DBG_U32(VV_ANIM_FRAMES + sel * 4u);
        if (-1 < DBG_I32(VV_ANIM_ENABLED + sel * 4u) && DBG_U32(file) != 0)
            gdl_call_i4(FN_VV_TEX_SCROLL, file, 0, 0, 0);
        DBG_U32(VV_ANIM_POS) = 0xBF800000u;
    }
    entry = 0;
    if (file == 0 || DBG_U32(file) == 0) {
        DBG_U32(VV_ANIM_ROWS + DBG_U32(VV_ANIM_SEL) * 4u) = 0;
    } else {
        table = DBG_U32(file + 4);
        if (table != 0) {
            entry = file + DBG_U32(table + DBG_U32(VV_ANIM_ROWS + DBG_U32(VV_ANIM_SEL) * 4u) * 36u + 0x20);
            DBG_U32(VV_ANIM_FRAME) = (uint32_t)DebugStepInt(1, 0, DBG_I32(VV_ANIM_FRAME), 0, DBG_I32(entry + 0x14));
        } else {
            entry = 0;
            DBG_U32(VV_ANIM_FRAME) = 0;
        }
        DBG_U32(VV_ANIM_FRAMES + DBG_U32(VV_ANIM_SEL) * 4u) = DBG_U32(VV_ANIM_FRAME);
    }
    if (file != 0 && entry != 0) {
        flag = 0;
        if (DBG_U32(VV_ANIM_STEP_PAD) & 0x400u) {
            slot = VV_ANIM_ROWS + DBG_U32(VV_ANIM_SEL) * 4u;
            DBG_U32(slot) = DBG_U32(slot) + 1;
            if (!((int32_t)DBG_U32(slot) < DBG_I32(file)))
                DBG_U32(slot) = 0;
            flag = 1;
        }
        if (DBG_U32(VV_ANIM_STEP_PAD) & 0x200u) {
            slot = VV_ANIM_ROWS + DBG_U32(VV_ANIM_SEL) * 4u;
            DBG_U32(slot) = DBG_U32(slot) - 1;
            if ((int32_t)DBG_U32(slot) < 0)
                DBG_U32(slot) = DBG_U32(file) - 1;
            flag = 1;
        }
        if (flag) {
            entry = file + DBG_U32(DBG_U32(file + 4) + DBG_U32(VV_ANIM_ROWS + DBG_U32(VV_ANIM_SEL) * 4u) * 36u + 0x20);
            if (!(DBG_I32(VV_ANIM_FRAME) < DBG_I32(entry + 0x14))) {
                DBG_U32(VV_ANIM_FRAME) = 0;
                DBG_U32(VV_ANIM_FRAMES + DBG_U32(VV_ANIM_SEL) * 4u) = 0;
            }
        }
    }
    tree = VV_ANIM_TREE;
    flag = 0;
    if (DBG_U32(VV_ANIM_TREE) != 0) {
        if (entry == DBG_U32(VV_ANIM_ENTRY))
            flag = 1; /* the tree is already built for this animation: keep it */
        else
            gdl_call_i4(FN_VV_ATREE_FREE, tree, 0, 0, 0);
    }
    if (!flag) {
        if (entry != 0) {
            uint32_t keep = DBG_U32(VV_ANIM_BUILD_KEEP);
            uint32_t root = gdl_call_i4(FN_VV_ATREE_BUILD, entry, tree, VV_ANIM_PARAMS + DBG_U32(VV_ANIM_SEL) * 16u, 0);

            DBG_U32(VV_ANIM_TREE) = root;
            if (DBG_U32(VV_ANIM_BUILD_KEEP) != 0)
                DBG_U32(VV_ANIM_BUILD_KEEP) = keep;
            gdl_call_i4(FN_VV_NODE_REPARENT, DBG_U32(root), DBG_U32(VV_NODE), 0, 0);
        } else {
            DBG_U32(VV_ANIM_TREE) = 0;
        }
        DBG_U32(VV_ANIM_POS) = 0xBF800000u;
        DBG_U32(VV_ANIM_ENTRY) = entry;
    }
    if (entry != 0) {
        if (DBG_U32(VV_PLAYBACK_STOPPED) == 0) {
            int32_t frames = (int32_t)GVAR(int16_t, DBG_U32(VV_ANIM_TABLE) + DBG_U32(VV_ANIM_FRAME) * 48u + 0x22u);

            if (0 < frames)
                DBG_F32(VV_ANIM_POS) = DBG_F32(VV_ANIM_POS) + (30.0f / (float)frames) * (DBG_F32(VV_ANIM_GAME_DT) * 30.0f);
            else
                DBG_F32(VV_ANIM_POS) = DBG_F32(VV_ANIM_POS) + DBG_F32(VV_ANIM_GAME_DT) * 30.0f;
            if (DBG_F32(VV_ANIM_POS) < 0.0f)
                DBG_U32(VV_ANIM_POS) = 0;
        }
        GVAR(uint16_t, VV_ANIM_TREE + 0x38) = 1;
        if ((float)(int32_t)GVAR(int16_t, VV_ANIM_TREE + 0x14) <= DBG_F32(VV_ANIM_POS))
            DBG_U32(VV_ANIM_POS) = 0;
        if (0.0f <= DBG_F32(VV_ANIM_POS))
            gdl_call_i4(FN_VV_ATREE_FRAME, tree, DBG_U32(VV_ANIM_FRAME), (uint32_t)(int32_t)DBG_F32(VV_ANIM_POS), 2);
        gdl_call_i4(FN_VV_NODE_BRIGHTNESS, DBG_U32(DBG_U32(VV_ANIM_TREE)), (uint32_t)(int32_t)(DBG_F32(VV_AMBIENT) * 255.0f), 1,
                    0);
        if (file != 0)
            gdl_call_i4(FN_VV_TEX_ANIMS, file, 0, 0, 0);
    }
    vv_update_rotation();
    vv_update_position(VV_DEFAULT_POS);
    pad = DBG_U32(VV_ANIM_AMBIENT_PAD);
    if (pad & 0x400u)
        DBG_F32(VV_AMBIENT) = DBG_F32(VV_AMBIENT) + gdl_bits_float(0x3D4CCCCDu);
    if (pad & 0x800u)
        DBG_F32(VV_AMBIENT) = DBG_F32(VV_AMBIENT) - gdl_bits_float(0x3D4CCCCDu);
    vv_node_position();
    vv_texture_override();
    vv_tab_list(text, 0x8012C2C4u, 3, VV_ANIM_COUNT, VV_ANIM_SEL);
    state = vv_svc_state(0x1C00);
    if (entry != 0)
        vv_name_line((int32_t)GVAR(int16_t, entry + 0x36));
    args[0] = DBG_U32(VV_ANIM_TREE + 0x1C);
    args[1] = (uint32_t)((int32_t)GVAR(int16_t, VV_ANIM_TREE + 0x14) - 1);
    args[2] = entry != 0 ? (uint32_t)(int32_t)GVAR(int16_t, DBG_U32(entry) + DBG_U32(VV_ANIM_FRAME) * 48u + 0x22u) : 0;
    args[3] = DBG_U32(VV_AMBIENT);
    vv_text(2, 0x2C, 0x8012C2C8u, args, 4);
    args[0] = DBG_U32(VV_POS);
    args[1] = DBG_U32(VV_POS + 4);
    args[2] = DBG_U32(VV_POS + 8);
    args[3] = DBG_U32(VV_ANG_X);
    args[4] = DBG_U32(VV_ANG_X + 4);
    args[5] = DBG_U32(VV_ANG_ROLL);
    vv_text(2, 0x2D, 0x8012C0FCu, args, 6);
    vv_svc_state(state);
    if (file != 0)
        DebugAnimViewer_helper_8d48(file);
    if (entry != 0)
        DebugAnimViewer_helper_8eb4(entry);
    done = (DBG_U32(VV_PAD_STATE) & 0x100u) != 0;
    if (done) {
        gdl_call_i4(FN_VV_MB_RESET, 0, 0, 0, 0);
        DBG_U32(VV_NODE) = 0;
    }
    
    gdl_guest_frame_release();
    return done;
}
