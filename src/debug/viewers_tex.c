/* Module viewers, part 2: the texture viewer (0x8006845C).  Developer screen: the debug controller (not read in play) steps its
 * selections. */
#include "viewers_common.h"

#define VV_TEX_SEL       0x8019EAF0u /* int: selected texture list (one per loaded texture file) */
#define VV_TEX_COUNT     0x8019EAECu /* int: number of lists */
#define VV_TEX_ROWS      0x8019EB40u /* int[]: selected texture of each list */
#define VV_TEX_BLIT      0x8019EC40u /* gaddr: blit that shows the texture (0 while the 3D view is on) */
#define VV_TEX_QUADS     0x8019EC48u /* gaddr[8]: polygon instances of the 3D view; 0 = none */
#define VV_TEX_FILES     0x8019EC6Cu /* gaddr: 48-byte records per list (+0xC = number of textures) */
#define VV_TEX_VIEWS     0x80247F30u /* gaddr[]: view data per list (+0x64 = number of textures) */
#define VV_TEX_RECORDS   0x80249B30u /* gaddr[]: texture records (0x50 bytes each) per list */
#define VV_TEX_3D        0x80154FACu /* int: 1 = show the texture on eight quads in the world instead of the blit */
#define VV_TEX_MARK      0x80154FB0u /* gaddr: record of the marked texture (its +3 bit 4 is cleared at the start of each frame
                                      * and set again at the end) */
#define VV_TEX_QUAD_SRC  0x80154F3Cu /* 8 records of 16 bytes: screen positions of the four corners of each quad */
#define VV_TEX_SCREEN    0x8022C294u /* the screen matrix of the corner conversion */
#define VV_TEX_FORMAT_NAMES 0x80154FF4u /* gaddr[4]: names of the pixel formats */
#define VV_TEX_LOD_NAMES 0x80154FB4u /* gaddr[]: names of the LOD / aspect settings */
#define VV_TEX_PAD_MOVE  0x8021D6F4u /* u32: held buttons of pad 1 (0x20 / 0x80 move the blit in x, 0x2 / 0x8 in y) */
#define VV_TEX_PAD_HIDE  0x8021D6F0u /* u32: held buttons of pad 1 (0x200 hides the information lines) */
#define VV_TEX_PAD_NEW2  0x8021D794u /* u32: new buttons of pad 1 (0x800 flips bit 4 of the blit flags) */
/* new buttons of pad 0 (VV_PAD_STATE + 0): 0x800 toggles the 3D view, 0x400 marks the texture, 0x100 exits */

#define FN_VV_POLY_FREE    0x800A52B8u /* MBPolyFree(poly) */
#define FN_VV_POLY_ADD     0x800A5324u /* MBPolyInstanceAdd(texture, count, flags, vertices) */
#define FN_VV_TEX_NAME     0x800A6C2Cu /* MBTextureNameById(id): finds the texture, result unused here */
#define FN_VV_TEX_NAME_OR_UNKNOWN 0x800A6CA0u /* MBTextureNameByIdOrUnknown(id) */
#define FN_VV_SCREEN_TO_WORLD 0x800AAF2Cu /* MBScreenToWorld(screen xy, matrix, distance, out) */
#define FN_VV_FREE_BLIT    0x800AD738u /* MBFreeBlit(blit) */
#define FN_VV_ADD_BLIT     0x800AD79Cu /* MBAddBlit(x, y, width, height, a, b) */

/* 0x8006845C
 * The texture viewer.  The blit that shows the selected texture is created (0x100 wide) while the 3D view is off; with the
 * 3D view on, eight quads with the texture stand in the world and the blit is freed (each switch builds or frees the other).
 * Every frame steps the list and the texture (the 'M%d' tabs on line 2, the file name on line 3, the "%04d name" rows of the
 * helper 0x80068310), points the blit / quads at the selected texture, prints the information lines (flags, size, format,
 * LOD, packet words, base, relocation) unless the hide button is held, moves the blit with the pad and handles the buttons
 * (toggle 3D view, flip a blit flag, mark the texture, exit).  Returns 1 and tears everything down on exit. */
uint32_t DebugTextureViewer(void)
{
    GDL_SAVED_OWN(0x40FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 fp (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(0xC8);
    gaddr text = frame + 0x20u;
    gaddr view, file, record, blit;
    uint32_t sel, row, id, flags, state, state2, done;
    uint32_t args[5];
    uint32_t i;

    if (DBG_U32(VV_TEX_MARK) != 0)
        GVAR(uint8_t, DBG_U32(VV_TEX_MARK) + 3) = (uint8_t)(GVAR(uint8_t, DBG_U32(VV_TEX_MARK) + 3) & 0xEFu);
    if (DBG_U32(VV_TEX_3D) == 0) {
        if (DBG_U32(VV_TEX_BLIT) == 0) {
            gdl_guest_regs r = { { 0, 0, 0x100u, 0xFFFFFFC0u } };

            r.stack[0] = 0xFFFFFFFEu;
            r.stack[1] = 0xFFFFFFFEu;
            r.stack_words = 2;
            gdl_guest_call(FN_VV_ADD_BLIT, &r);
            DBG_U32(VV_TEX_BLIT) = r.v0;
            DBG_U32(VV_CLEAR_SEL) = 0;
        }
        if (DBG_U32(VV_TEX_QUADS) != 0) {
            for (i = 0; i < 8; i++)
                gdl_call_i4(FN_VV_POLY_FREE, DBG_U32(VV_TEX_QUADS + i * 4u), 0, 0, 0);
            DBG_U32(VV_TEX_QUADS) = 0;
        }
    } else {
        if (DBG_U32(VV_TEX_QUADS) == 0) {
            /* the four corners of each quad are converted to the world (12 bytes each at frame+0x60), then the quad is made */
            for (i = 0; i < 8; i++) {
                uint32_t k;

                for (k = 0; k < 4; k++)
                    gdl_call_i4(FN_VV_SCREEN_TO_WORLD, VV_TEX_QUAD_SRC + k * 4u + i * 16u, VV_TEX_SCREEN, 0x41200000u,
                                frame + 0x60u + k * 12u);
                DBG_U32(VV_TEX_QUADS + i * 4u) = gdl_call_i4(FN_VV_POLY_ADD, 0, 4, 0, frame + 0x60u);
            }
        }
        if (DBG_U32(VV_TEX_BLIT) != 0) {
            gdl_call_i4(FN_VV_FREE_BLIT, DBG_U32(VV_TEX_BLIT), 0, 0, 0);
            DBG_U32(VV_TEX_BLIT) = 0;
        }
    }
    vv_clear_color();
    sel = (uint32_t)DebugStepInt(0, 0, DBG_I32(VV_TEX_SEL), 0, DBG_I32(VV_TEX_COUNT));
    view = DBG_U32(VV_TEX_VIEWS + sel * 4u);
    file = DBG_U32(VV_TEX_FILES) + sel * 48u;
    DBG_U32(VV_TEX_SEL) = sel;
    row = (uint32_t)DebugStepInt(1, 0, DBG_I32(VV_TEX_ROWS + sel * 4u), 0, DBG_I32(view + 100));
    sel = DBG_U32(VV_TEX_SEL);
    DBG_U32(VV_TEX_ROWS + sel * 4u) = row;
    if (DBG_U32(VV_TEX_3D) == 0) {
        DBG_U32(DBG_U32(VV_TEX_BLIT)) = (row & 0xFFFFu) | (sel << 16);
    } else {
        for (i = 0; i < 8; i++)
            DBG_U32(DBG_U32(VV_TEX_QUADS + i * 4u) + 4) = (uint32_t)GVAR(uint16_t, VV_TEX_ROWS + sel * 4u) | (sel << 16);
    }
    vv_tab_list(text, 0x8012C0C0u, 4, VV_TEX_COUNT, VV_TEX_SEL);
    vv_name_line((int32_t)DBG_U32(VV_TEX_SEL));
    sel = DBG_U32(VV_TEX_SEL);
    id = (uint32_t)GVAR(uint16_t, VV_TEX_ROWS + sel * 4u) | (sel << 16);
    DebugTextureViewer_helper_8310(view, sel);
    state = vv_svc_state(0x1C00);
    if (0 < DBG_I32(view + 100))
        record = DBG_U32(VV_TEX_RECORDS + sel * 4u) + DBG_U32(VV_TEX_ROWS + sel * 4u) * 0x50u;
    else
        record = 0;
    if (record != 0 && (DBG_U32(VV_TEX_PAD_HIDE) & 0x200u) == 0) {
        uint32_t fmt, mode, base, last, aspect, w, h, levels, k;
        int32_t shift;

        flags = DBG_U32(record + 0x1C);
        gdl_call_i4(FN_VV_TEX_NAME, id, 0, 0, 0);
        if (flags & 0x70000000u) {
            /* the texture uses both texture units, the wrong one, or is too big: "BOTHTMU WRONGTMU TOOBIG" */
            state2 = vv_svc_state(0x1000);
            args[0] = (flags & 0x10000000u) ? 0x8012C1D4u : 0x8012C1E0u;
            args[1] = (flags & 0x20000000u) ? 0x8012C1E4u : 0x8012C1E0u;
            args[2] = (flags & 0x40000000u) ? 0x8012C1F0u : 0x8012C1E0u;
            vv_text(0x18, 0x27, 0x8012C1CCu, args, 3);
            vv_svc_state(state2);
        }
        /* size line: width and height from the first level (the aspect bits shrink one of them), number of levels */
        fmt = DBG_U32(record + 0x14);
        base = (fmt & 0x3Fu) >> 2;
        last = (fmt & 0xFC0u) >> 8;
        aspect = (fmt >> 21) & 3u;
        shift = 8 - (int32_t)aspect - (int32_t)base;
        if ((fmt & 0x100000u) == 0) {
            w = 1;
            if (!(shift < 0))
                w = 1u << ((uint32_t)shift & 31u);
            h = 1u << ((8u - base) & 31u);
        } else {
            w = 1u << ((8u - base) & 31u);
            h = 1;
            if (!(shift < 0))
                h = 1u << ((uint32_t)shift & 31u);
        }
        levels = last - base + 1u;
        args[0] = w;
        args[1] = h;
        args[2] = levels;
        args[3] = (int32_t)levels < 2 ? 0x8012C1E0u : 0x8012C208u;
        vv_text(0x2D, 0x28, 0x8012C1F8u, args, 4);
        mode = DBG_U32(record + 0x10);
        k = (mode >> 6) & 1u;
        if (mode & 0x80u)
            k |= 2u;
        args[0] = DBG_U32(VV_TEX_FORMAT_NAMES + k * 4u);
        vv_text(0x2D, 0x29, 0x8012C20Cu, args, 1);
        k = (DBG_U32(record + 0x10) & 0xF00u) >> 8;
        args[0] = k;
        args[1] = DBG_U32(VV_TEX_LOD_NAMES + k * 4u);
        vv_text(0x2D, 0x2A, 0x8012C210u, args, 2);
        args[0] = (flags & 1u) ? 0x5A604u : 0x59604u;
        args[1] = DBG_U32(record + 0x10);
        args[2] = DBG_U32(record + 0x14);
        args[3] = DBG_U32(record + 0xC);
        vv_text(2, 0x2B, 0x8012C21Cu, args, 4);
        args[0] = DBG_U32(file + 0xC);
        args[1] = DBG_U32(record + 8);
        args[2] = (GVAR(uint8_t, record + 3) & 1u) ? 0x8012C26Cu : 0x8012C1E0u;
        args[3] = (GVAR(uint8_t, record + 3) & 2u) ? 0x8012C278u : 0x8012C1E0u;
        args[4] = (GVAR(uint8_t, record + 3) & 4u) ? 0x8012C280u : 0x8012C1E0u;
        vv_text(2, 0x2C, 0x8012C24Cu, args, 5);
        args[3] = gdl_call_i4(FN_VV_TEX_NAME_OR_UNKNOWN, id, 0, 0, 0);
        args[0] = flags;
        args[1] = flags & 1u;
        args[2] = id & 0xFFFFu;
        vv_text(2, 0x2D, 0x8012C288u, args, 4);
        if (DBG_U32(VV_TEX_MARK) != 0) {
            vv_svc_state(0x1000);
            vv_text(0x1E, 0x2A, 0x8012C2ACu, args, 0);
        }
    }
    vv_svc_state(state);
    blit = DBG_U32(VV_TEX_BLIT);
    if (blit != 0) {
        /* pad 1 moves the blit: 0x20 / 0x80 in x, 0x2 / 0x8 in y */
        if (DBG_U32(VV_TEX_PAD_MOVE) & 0x20u)
            GVAR(uint16_t, blit + 8) = (uint16_t)(GVAR(uint16_t, blit + 8) - 1u);
        if (DBG_U32(VV_TEX_PAD_MOVE) & 0x80u) {
            blit = DBG_U32(VV_TEX_BLIT);
            GVAR(uint16_t, blit + 8) = (uint16_t)(GVAR(uint16_t, blit + 8) + 1u);
        }
        if (DBG_U32(VV_TEX_PAD_MOVE) & 0x2u) {
            blit = DBG_U32(VV_TEX_BLIT);
            GVAR(uint16_t, blit + 10) = (uint16_t)(GVAR(uint16_t, blit + 10) + 1u);
        }
        if (DBG_U32(VV_TEX_PAD_MOVE) & 0x8u) {
            blit = DBG_U32(VV_TEX_BLIT);
            GVAR(uint16_t, blit + 10) = (uint16_t)(GVAR(uint16_t, blit + 10) - 1u);
        }
    }
    if (DBG_U32(VV_PAD_STATE) & 0x800u)
        DBG_U32(VV_TEX_3D) = DBG_U32(VV_TEX_3D) == 0;
    if (DBG_U32(VV_TEX_PAD_NEW2) & 0x800u) {
        blit = DBG_U32(VV_TEX_BLIT);
        if (blit != 0)
            GVAR(uint16_t, blit + 6) = (uint16_t)(GVAR(uint16_t, blit + 6) ^ 0x10u);
    }
    if (DBG_U32(VV_PAD_STATE) & 0x400u) {
        if (DBG_U32(VV_TEX_MARK) == 0)
            DBG_U32(VV_TEX_MARK) = record;
        else
            DBG_U32(VV_TEX_MARK) = 0;
    }
    if (DBG_U32(VV_PAD_STATE) & 0x100u) {
        gdl_call_i4(FN_VV_MB_RESET, 0, 0, 0, 0);
        DBG_U32(VV_TEX_BLIT) = 0;
        DBG_U32(VV_TEX_QUADS) = 0;
        DBG_U32(VV_TEX_MARK) = 0;
        done = 1;
    } else {
        done = 0;
        if (DBG_U32(VV_TEX_MARK) != 0) {
            DBG_U32(VV_TEX_MARK) = record;
            GVAR(uint8_t, record + 3) = (uint8_t)(GVAR(uint8_t, record + 3) | 0x10u);
        }
    }
    gdl_guest_frame_release();
    return done;
}
