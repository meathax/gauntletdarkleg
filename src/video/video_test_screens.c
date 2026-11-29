/* Operator video test screens: colour bars (0x800DE678), convergence grid
 * (0x800DE858) and screen frames (0x800DEE6C).
 *
 * Each screen saves the timekeeper mode word (0x800DD808), then loops: kick
 * the watchdog and wait a frame (0x800DD944), read the player switches through
 * switches(0x740000) (0x800E7DD4), leave on any button of the 0x600000 group,
 * step to the next page on a button of the 0x140000 group, and redraw.  On the
 * way out it reselects board 0 and restores the timekeeper mode word.
 *
 * Every nested routine is called at its original JAL+8 return address with
 * the live frame and the caller's live A0-A3, S0-S7, FP and hidden R2, so a
 * raw callee sees the register state the original gives it. */
#include "video_test_screens.h"

#include "engine/gdl_engine.h"

#define FN_TK_MODE_SWAP     0x800DD808u /* timekeeper_800dd808: set mode, return old */
#define FN_TK_FRAME_WAIT    0x800DD944u /* watchdog kick + frame wait */
#define FN_TK_SWAP          0x800DD224u /* buffer swap through the timekeeper */
#define FN_SWITCHES         0x800E7DD4u
#define FN_GR_SST_SELECT    0x80105510u
#define FN_GR_BUSY          0x80102440u /* nonzero while the Voodoo is busy */
#define FN_GR_BUFFER_CLEAR  0x800FEB7Cu
#define FN_LFB_LOCK         0x8010086Cu
#define FN_LFB_UNLOCK       0x80100BD0u
#define FN_ST_PROMPT        0x800C9570u
#define FN_VIDEO_CLEAR      0x800DE3F0u
#define FN_VIDEO_SST_COLOR  0x800DE48Cu
#define FN_VIDEO_BOX        0x800DE17Cu
#define FN_VIDEO_SCREEN_BOX 0x800DE5D8u
#define FN_VIDEO_TEXT_AT    0x800DF4FCu
#define FN_VIDEO_CLEAR_RECT 0x800DF334u
#define FN_VIDEO_TEXT       0x800DF8A8u
#define FN_VIDEO_NUMBER     0x800DF734u
#define FN_VIDEO_DIGITS     0x800DEB1Cu
#define FN_VIDEO_OVERLAY    0x800E031Cu

#define SWITCH_EXIT  0x00600000u
#define SWITCH_NEXT  0x00140000u
#define SWITCH_MASK  0x00740000u

#define G_SCREEN_HEIGHT 0x8021D30Cu
#define G_SCREEN_WIDTH  0x8021D318u
#define G_TEXT_ROWS     0x8021D31Cu
#define G_FONT_HEIGHT   0x8014BE64u

/* The live register state a test screen carries between its calls. */
typedef struct screen_regs {
    uint64_t r2;
    uint64_t a[4];
    uint64_t s[8];
    uint64_t fp;
} screen_regs;

static uint64_t screen_sign32(uint32_t value)
{
    return (uint64_t)(int64_t)(int32_t)value;
}

static void screen_load_entry(screen_regs *L)
{
    L->r2 = gdl_guest_entry_r2();
    for (uint32_t i = 0u; i < 4u; ++i)
        L->a[i] = gdl_guest_gpr_read64(4u + i);
    for (uint32_t i = 0u; i < 8u; ++i)
        L->s[i] = gdl_guest_gpr_read64(16u + i);
    L->fp = gdl_guest_gpr_read64(30u);
}

/* JAL fn with return address ret_pc; the first stack_words outgoing argument
 * words are already in the frame at SP+0x10. */
static void screen_call(screen_regs *L, gaddr fn, gaddr ret_pc, gaddr frame,
                        uint32_t stack_words)
{
    gdl_guest_regs regs = { { 0u, 0u, 0u, 0u } };
    for (uint32_t i = 0u; i < 4u; ++i) {
        regs.a[i] = (uint32_t)L->a[i];
        regs.a64[i] = L->a[i];
    }
    regs.a64_mask = 0x0Fu;
    regs.capture_a64 = 0x0Fu;
    for (uint32_t i = 0u; i < stack_words; ++i)
        regs.stack[i] = GVAR(uint32_t, frame + 0x10u + i * 4u);
    regs.stack_words = stack_words;
    regs.use_s0_64 = 1u; regs.s0_64 = L->s[0];
    regs.use_s1_64 = 1u; regs.s1_64 = L->s[1];
    regs.use_s2_64 = 1u; regs.s2_64 = L->s[2];
    regs.use_s3_64 = 1u; regs.s3_64 = L->s[3];
    regs.use_s4_64 = 1u; regs.s4_64 = L->s[4];
    regs.use_s5_64 = 1u; regs.s5_64 = L->s[5];
    regs.live_gpr_mask = (UINT32_C(1) << 22) | (UINT32_C(1) << 23) |
                         (UINT32_C(1) << 30);
    regs.live_gpr[22] = L->s[6];
    regs.live_gpr[23] = L->s[7];
    regs.live_gpr[30] = L->fp;
    gdl_guest_call_at(fn, &regs, L->r2, ret_pc, frame);
    L->r2 = regs.v0_64;
    for (uint32_t i = 0u; i < 4u; ++i)
        L->a[i] = regs.a64[i];
    L->s[0] = regs.s0_64; L->s[1] = regs.s1_64;
    L->s[2] = regs.s2_64; L->s[3] = regs.s3_64;
    L->s[4] = regs.s4_64; L->s[5] = regs.s5_64;
    L->s[6] = regs.live_gpr[22];
    L->s[7] = regs.live_gpr[23];
    L->fp = regs.live_gpr[30];
}

/* Save S0-S7, FP and RA as words at the frame offsets the prologue uses. */
static void screen_save(gaddr frame, const uint32_t offset[10],
                        uint64_t entry[10])
{
    for (uint32_t i = 0u; i < 8u; ++i)
        entry[i] = gdl_guest_gpr_read64(16u + i);
    entry[8] = gdl_guest_gpr_read64(30u);
    entry[9] = gdl_guest_gpr_read64(31u);
    for (uint32_t i = 0u; i < 10u; ++i)
        GVAR(uint32_t, frame + offset[i]) = (uint32_t)entry[i];
}

/* Epilogue: LW restores of S0-S7, FP and RA from the frame. */
static void screen_restore(gaddr frame, const uint32_t offset[10],
                           const screen_regs *L)
{
    gdl_guest_frame_release();
    for (uint32_t i = 0u; i < 4u; ++i)
        gdl_guest_gpr_out_set(4u + i, L->a[i]);
    for (uint32_t i = 0u; i < 8u; ++i)
        gdl_guest_gpr_out_set(16u + i,
            screen_sign32(GVAR(uint32_t, frame + offset[i])));
    gdl_guest_gpr_out_set(30u, screen_sign32(GVAR(uint32_t, frame + offset[8])));
    gdl_guest_gpr_out_set(31u, screen_sign32(GVAR(uint32_t, frame + offset[9])));
}

/* Wait until the Voodoo is idle (the original polls in a tight JAL loop). */
static void screen_wait_idle(screen_regs *L, gaddr ret_pc, gaddr frame)
{
    do {
        screen_call(L, FN_GR_BUSY, ret_pc, frame, 0u);
    } while (L->r2 != 0u);
}

/* 0x800DE678: colour bars.  Nine pages from the table at 0x8014BD84 (8-byte
 * entries: page name, bar colour); each page draws the board-0 prompts, the
 * previous page name (cleared), the new page name and a full-screen box in the
 * page colour with the text overlay.  After 90 idle frames on one page the
 * screen redraws once without the overlay. */
uint64_t video_800de678(void)
{
    GDL_SAVED_OWN(0x40FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 fp (saved_width_own.py) */
    static const uint32_t save_offset[10] = {
        0x18u, 0x1Cu, 0x20u, 0x24u, 0x28u, 0x2Cu, 0x30u, 0x34u, 0x38u, 0x3Cu
    };
    const gaddr frame = gdl_guest_frame(0x40u);
    uint64_t entry[10];
    screen_regs L;
    screen_load_entry(&L);
    screen_save(frame, save_offset, entry);

    const gaddr pages = 0x8014BD84u;
    uint32_t idle_frames = 0x5Au;         /* S3 */
    uint32_t page = 0u;                   /* S1 */
    int32_t shown = -1;                   /* S4: page on screen, -1 = none */
    L.s[3] = idle_frames;
    L.s[1] = page;
    L.s[4] = screen_sign32((uint32_t)shown);
    L.a[0] = page;
    screen_call(&L, FN_TK_MODE_SWAP, 0x800DE6B8u, frame, 0u);
    GVAR(uint32_t, frame + 0x10u) = (uint32_t)L.r2; /* saved mode */
    screen_call(&L, FN_VIDEO_CLEAR, 0x800DE6C0u, frame, 0u);
    L.s[7] = screen_sign32(pages);
    L.fp = screen_sign32(0x80150000u);
    L.r2 = screen_sign32(0x80150000u);

    for (;;) {
        L.a[0] = 0u;
        screen_call(&L, FN_TK_FRAME_WAIT, 0x800DE6D4u, frame, 0u);
        screen_wait_idle(&L, 0x800DE6DCu, frame);
        L.a[0] = screen_sign32(SWITCH_MASK);
        screen_call(&L, FN_SWITCHES, 0x800DE6ECu, frame, 0u);
        const uint32_t pressed = (uint32_t)L.r2;
        if ((pressed & SWITCH_EXIT) != 0u)
            break;
        if ((pressed & SWITCH_NEXT) != 0u) {
            ++page;
            if (page >= 9u)
                page = 0u;
            L.s[1] = page;
        }
        const gaddr entry_page = pages + page * 8u;
        L.a[2] = screen_sign32(entry_page);
        L.r2 = (uint64_t)page << 3;
        const uint32_t color = GVAR(uint32_t, entry_page + 4u);
        L.s[2] = screen_sign32(color);
        L.s[0] = 0u;

        if (shown != (int32_t)page) {
            idle_frames = 0x5Au;
            L.s[3] = idle_frames;
            L.s[6] = screen_sign32(pages + (uint32_t)shown * 8u);
            L.s[5] = screen_sign32(entry_page);
            /* One pass per board; this build has board 0 only. */
            for (uint32_t board = 0u; (int32_t)board <= 0; ++board) {
                L.a[0] = board;
                screen_call(&L, FN_GR_SST_SELECT, 0x800DE744u, frame, 0u);
                L.a[0] = screen_sign32(GVAR(uint32_t, G_TEXT_ROWS) - 2u);
                L.a[1] = screen_sign32(0x8014B578u);
                L.a[2] = screen_sign32(0x8014B4D0u);
                L.a[3] = 0x8800u;
                screen_call(&L, FN_ST_PROMPT, 0x800DE768u, frame, 0u);
                L.a[0] = L.r2;
                L.a[1] = screen_sign32(0x8014BE14u);
                L.a[2] = screen_sign32(0x8014B510u);
                L.a[3] = 0x8800u;
                screen_call(&L, FN_ST_PROMPT, 0x800DE780u, frame, 0u);
                L.a[0] = screen_sign32(0xFFFFFFFFu);
                if (shown >= 0) {
                    L.a[1] = 2u;
                    L.a[2] = screen_sign32(GVAR(uint32_t, (gaddr)L.s[6]));
                    L.a[3] = 0u;
                    screen_call(&L, FN_VIDEO_TEXT_AT, 0x800DE798u, frame, 0u);
                }
                L.a[0] = screen_sign32(0xFFFFFFFFu);
                L.a[1] = 2u;
                L.a[2] = screen_sign32(GVAR(uint32_t, (gaddr)L.s[5]));
                L.a[3] = 0x9C00u;
                L.s[0] = board + 1u;
                screen_call(&L, FN_VIDEO_TEXT, 0x800DE7B0u, frame, 0u);
                L.a[0] = L.s[2];
                L.a[1] = 1u;
                screen_call(&L, FN_VIDEO_SCREEN_BOX, 0x800DE7BCu, frame, 0u);
            }
            shown = (int32_t)page;
            L.s[4] = screen_sign32((uint32_t)shown);
            continue;
        }

        if (idle_frames == 0u)
            continue;
        --idle_frames;
        L.s[3] = idle_frames;
        if (idle_frames != 0u)
            continue;
        /* The page has been idle for 90 frames: redraw without the overlay. */
        L.s[0] = 0u;
        screen_call(&L, FN_VIDEO_CLEAR, 0x800DE7E8u, frame, 0u);
        for (uint32_t board = 0u; (int32_t)board <= 0; ++board) {
            L.a[0] = board;
            screen_call(&L, FN_GR_SST_SELECT, 0x800DE7F0u, frame, 0u);
            L.a[0] = L.s[2];
            L.a[1] = 0u;
            screen_call(&L, FN_VIDEO_SCREEN_BOX, 0x800DE7FCu, frame, 0u);
            L.s[0] = board + 1u;
        }
    }

    L.a[0] = 0u;
    screen_call(&L, FN_GR_SST_SELECT, 0x800DE818u, frame, 0u);
    L.a[0] = screen_sign32(GVAR(uint32_t, frame + 0x10u));
    screen_call(&L, FN_TK_MODE_SWAP, 0x800DE824u, frame, 0u);
    screen_restore(frame, save_offset, &L);
    return 0u;
}

/* 0x800DE858: convergence grid.  Three colours from the table at 0x8014BE28
 * (8-byte entries: name, 15-bit colour).  The grid is drawn straight into the
 * locked LFB: every 16th column and row plus the centre dot of each 16x16
 * cell in the colour, everything else black.  Then the old and new colour
 * names, the colour value, the board-0 prompt and the text overlay. */
uint64_t video_800de858(void)
{
    GDL_SAVED_OWN(0x40FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 fp (saved_width_own.py) */
    static const uint32_t save_offset[10] = {
        0x38u, 0x3Cu, 0x40u, 0x44u, 0x48u, 0x4Cu, 0x50u, 0x54u, 0x58u, 0x5Cu
    };
    const gaddr frame = gdl_guest_frame(0x60u);
    uint64_t entry[10];
    screen_regs L;
    screen_load_entry(&L);
    screen_save(frame, save_offset, entry);

    const gaddr colors = 0x8014BE28u;
    const gaddr lock_info = frame + 0x18u;
    uint32_t color = 0x00FFu;          /* S1: the grid colour, doubled */
    uint32_t selected = 0u;            /* S2 */
    int32_t shown = -1;                /* S3 */
    L.s[2] = selected;
    L.s[3] = screen_sign32((uint32_t)shown);
    L.s[1] = color;
    L.a[0] = selected;
    GVAR(uint32_t, lock_info) = 0x14u; /* lock info size */
    L.r2 = 0x14u;
    screen_call(&L, FN_TK_MODE_SWAP, 0x800DE8A0u, frame, 0u);
    GVAR(uint32_t, frame + 0x30u) = (uint32_t)L.r2; /* saved mode */
    screen_call(&L, FN_VIDEO_SST_COLOR, 0x800DE8A8u, frame, 0u);
    L.s[5] = screen_sign32(lock_info);
    L.s[6] = screen_sign32(colors);
    L.fp = screen_sign32(0x80220000u);
    L.s[7] = 8u;
    L.r2 = screen_sign32(0x80150000u);

    for (;;) {
        L.a[0] = 0u;
        screen_call(&L, FN_TK_FRAME_WAIT, 0x800DE8C4u, frame, 0u);
        L.a[0] = screen_sign32(SWITCH_MASK);
        screen_call(&L, FN_SWITCHES, 0x800DE8CCu, frame, 0u);
        const uint32_t pressed = (uint32_t)L.r2;
        if ((pressed & SWITCH_EXIT) != 0u)
            break;
        L.r2 = screen_sign32(pressed & SWITCH_NEXT);
        if ((pressed & SWITCH_NEXT) != 0u) {
            ++selected;
            if (selected >= 3u)
                selected = 0u;
            L.s[2] = selected;
            L.r2 = selected < 3u ? 1u : 0u;
        }
        L.s[0] = 0u;
        if (shown == (int32_t)selected)
            continue;

        const gaddr entry_color = colors + selected * 8u;
        L.s[4] = screen_sign32(entry_color);
        for (uint32_t board = 0u; (int32_t)board <= 0; ++board) {
            L.a[0] = board;
            screen_call(&L, FN_GR_SST_SELECT, 0x800DE910u, frame, 0u);
            L.a[0] = 0u; L.a[1] = 0u; L.a[2] = 0u;
            screen_call(&L, FN_GR_BUFFER_CLEAR, 0x800DE920u, frame, 0u);
            L.a[0] = 1u; L.a[1] = 1u; L.a[2] = 1u; L.a[3] = 1u;
            GVAR(uint32_t, frame + 0x10u) = 0u;
            GVAR(uint32_t, frame + 0x14u) = (uint32_t)L.s[5];
            screen_call(&L, FN_LFB_LOCK, 0x800DE93Cu, frame, 0u);
            if (L.r2 == 0u)
                break; /* the lock failed: skip drawing and the unlock */

            color = GVAR(uint32_t, entry_color + 4u);
            color |= color << 16;
            L.s[1] = screen_sign32(color);
            const gaddr lfb = GVAR(uint32_t, lock_info + 4u);
            int32_t y = 0;
            for (; y < (int32_t)GVAR(uint32_t, G_SCREEN_HEIGHT); ++y) {
                gaddr pixel = lfb + ((uint32_t)y << 11);
                const uint32_t cell_y = (uint32_t)y & 15u;
                for (int32_t x = 0; x < (int32_t)GVAR(uint32_t, G_SCREEN_WIDTH);
                     ++x) {
                    const uint32_t cell_x = (uint32_t)x & 15u;
                    const int line = cell_x == 0u || cell_y == 0u ||
                                     (cell_x == 8u && cell_y == 8u);
                    /* The LFB is a device aperture: ordered bus stores. */
                    gdl_hw_write16(pixel, line ? (uint16_t)color : 0u);
                    pixel += 2u;
                }
            }
            L.a[0] = 1u; L.a[1] = 1u;
            L.s[0] = board + 1u;
            screen_call(&L, FN_LFB_UNLOCK, 0x800DE9ECu, frame, 0u);
        }

        L.a[1] = 2u;
        if (shown >= 0) {
            L.a[0] = screen_sign32(0xFFFFFFFFu);
            L.a[2] = screen_sign32(GVAR(uint32_t, colors + (uint32_t)shown * 8u));
            L.a[3] = 0x9C00u;
            L.r2 = screen_sign32(colors + (uint32_t)shown * 8u);
            screen_call(&L, FN_VIDEO_TEXT_AT, 0x800DEA18u, frame, 0u);
            L.a[0] = screen_sign32(0xFFFFFFFFu);
            L.a[1] = 3u;
            L.a[2] = 8u;
            screen_call(&L, FN_VIDEO_CLEAR_RECT, 0x800DEA28u, frame, 0u);
        }
        L.a[0] = screen_sign32(0xFFFFFFFFu);
        L.a[1] = 2u;
        L.a[2] = screen_sign32(GVAR(uint32_t, colors + selected * 8u));
        L.a[3] = 0x9C00u;
        L.r2 = screen_sign32(colors + selected * 8u);
        screen_call(&L, FN_VIDEO_TEXT, 0x800DEA44u, frame, 0u);
        L.a[0] = screen_sign32(0xFFFFFFFFu);
        L.a[1] = 3u;
        L.a[2] = L.s[1];
        L.a[3] = 8u;
        GVAR(uint32_t, frame + 0x10u) = 0u;
        GVAR(uint32_t, frame + 0x14u) = 0x9C00u;
        L.r2 = 0x9C00u;
        screen_call(&L, FN_VIDEO_NUMBER, 0x800DEA64u, frame, 2u);
        L.a[0] = screen_sign32(GVAR(uint32_t, G_TEXT_ROWS) - 4u);
        L.a[1] = screen_sign32(0x8014BE14u);
        L.a[2] = screen_sign32(0x8014B510u);
        L.a[3] = 0x8800u;
        L.r2 = screen_sign32(0x80220000u);
        screen_call(&L, FN_ST_PROMPT, 0x800DEA88u, frame, 0u);
        screen_wait_idle(&L, 0x800DEA90u, frame);
        L.s[0] = 0u;
        for (uint32_t board = 0u; (int32_t)board <= 0; ++board) {
            L.a[0] = board;
            screen_call(&L, FN_GR_SST_SELECT, 0x800DEAA4u, frame, 0u);
            L.a[0] = 0u;
            screen_call(&L, FN_VIDEO_OVERLAY, 0x800DEAACu, frame, 0u);
            L.s[0] = board + 1u;
            screen_call(&L, FN_TK_SWAP, 0x800DEAB4u, frame, 0u);
        }
        screen_wait_idle(&L, 0x800DEAC4u, frame);
        shown = (int32_t)selected;
        L.s[3] = screen_sign32((uint32_t)shown);
    }

    L.a[0] = 0u;
    screen_call(&L, FN_GR_SST_SELECT, 0x800DEADCu, frame, 0u);
    L.a[0] = screen_sign32(GVAR(uint32_t, frame + 0x30u));
    screen_call(&L, FN_TK_MODE_SWAP, 0x800DEAE8u, frame, 0u);
    screen_restore(frame, save_offset, &L);
    return 0u;
}

/* 0x800DEE6C: screen frames.  A button press advances a mode counter: bit 1
 * selects black instead of grey (0x3DEF) frames, bit 0 the text overlay.  The
 * screen draws the digit strip (0x800DEB1C), whose result is the strip width,
 * and four boxes: top and bottom bands one font height tall and the left and
 * right bands as wide as the strip. */
uint64_t video_800dee6c(void)
{
    GDL_SAVED_OWN(0x40FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 fp (saved_width_own.py) */
    static const uint32_t save_offset[10] = {
        0x20u, 0x24u, 0x28u, 0x2Cu, 0x30u, 0x34u, 0x38u, 0x3Cu, 0x40u, 0x44u
    };
    const gaddr frame = gdl_guest_frame(0x48u);
    uint64_t entry[10];
    screen_regs L;
    screen_load_entry(&L);
    screen_save(frame, save_offset, entry);

    int32_t mode = -1;                    /* S4 */
    uint32_t redraw = 1u;                 /* S7 */
    L.s[4] = screen_sign32((uint32_t)mode);
    L.s[7] = redraw;
    L.a[0] = 0u;
    screen_call(&L, FN_TK_MODE_SWAP, 0x800DEEA8u, frame, 0u);
    GVAR(uint32_t, frame + 0x18u) = (uint32_t)L.r2; /* saved mode */
    L.s[6] = screen_sign32(0x80220000u);
    L.fp = screen_sign32(0x80150000u);
    const uint32_t band = GVAR(uint32_t, G_FONT_HEIGHT);
    L.s[3] = screen_sign32(band);
    L.s[5] = screen_sign32(0x80220000u);

    for (;;) {
        L.a[0] = screen_sign32(SWITCH_MASK);
        screen_call(&L, FN_SWITCHES, 0x800DEEC4u, frame, 0u);
        const uint32_t pressed = (uint32_t)L.r2;
        if ((pressed & SWITCH_EXIT) != 0u)
            break;
        L.r2 = screen_sign32(pressed & SWITCH_NEXT);
        if ((pressed & SWITCH_NEXT) != 0u) {
            redraw = 1u;
            mode = (int32_t)((uint32_t)mode + redraw);
            L.s[7] = redraw;
            L.s[4] = screen_sign32((uint32_t)mode);
        }

        if (redraw != 0u) {
            redraw = 0u;
            L.s[7] = 0u;
            L.s[1] = 0u;
            screen_wait_idle(&L, 0x800DEF00u, frame);
            const uint32_t gray = ((uint32_t)mode & 2u) != 0u ? 0u : 0x3DEFu;
            L.s[0] = gray;
            for (uint32_t board = 0u; (int32_t)board <= 0; ) {
                L.a[0] = board;
                screen_call(&L, FN_GR_SST_SELECT, 0x800DEF1Cu, frame, 0u);
                L.a[0] = 0u; L.a[1] = 0u; L.a[2] = 0xFFFFu;
                screen_call(&L, FN_GR_BUFFER_CLEAR, 0x800DEF2Cu, frame, 0u);
                L.a[0] = screen_sign32(0x8014BD70u);
                screen_call(&L, FN_VIDEO_DIGITS, 0x800DEF38u, frame, 0u);
                const int32_t strip = (int32_t)(uint32_t)L.r2;
                L.s[2] = L.r2;
                L.a[0] = 0u;
                if (strip < 0)
                    break;

                const uint32_t width = GVAR(uint32_t, G_SCREEN_WIDTH);
                ++board;
                L.s[1] = board;
                GVAR(uint32_t, frame + 0x10u) = gray;
                GVAR(uint32_t, frame + 0x14u) = gray;
                L.a[1] = 0u;
                L.a[2] = screen_sign32(width - 1u);
                L.a[3] = screen_sign32(GVAR(uint32_t, G_FONT_HEIGHT));
                screen_call(&L, FN_VIDEO_BOX, 0x800DEF64u, frame, 2u);

                uint32_t height = GVAR(uint32_t, G_SCREEN_HEIGHT);
                uint32_t w = GVAR(uint32_t, G_SCREEN_WIDTH);
                GVAR(uint32_t, frame + 0x10u) = gray;
                GVAR(uint32_t, frame + 0x14u) = gray;
                L.a[0] = 0u;
                L.a[1] = screen_sign32(height - band);
                L.a[2] = screen_sign32(w - 1u);
                L.a[3] = screen_sign32(height - 1u);
                screen_call(&L, FN_VIDEO_BOX, 0x800DEF88u, frame, 2u);

                height = GVAR(uint32_t, G_SCREEN_HEIGHT);
                GVAR(uint32_t, frame + 0x10u) = gray;
                GVAR(uint32_t, frame + 0x14u) = gray;
                L.a[0] = 0u;
                L.a[1] = screen_sign32(band);
                L.a[2] = L.s[2];
                L.a[3] = screen_sign32(height - band);
                screen_call(&L, FN_VIDEO_BOX, 0x800DEFA8u, frame, 2u);

                w = GVAR(uint32_t, G_SCREEN_WIDTH);
                height = GVAR(uint32_t, G_SCREEN_HEIGHT);
                GVAR(uint32_t, frame + 0x10u) = gray;
                GVAR(uint32_t, frame + 0x14u) = gray;
                L.a[0] = screen_sign32(w - (uint32_t)strip);
                L.a[1] = screen_sign32(band);
                L.a[2] = screen_sign32(w - 1u);
                L.a[3] = screen_sign32(height - band);
                screen_call(&L, FN_VIDEO_BOX, 0x800DEFC8u, frame, 2u);
            }
            screen_wait_idle(&L, 0x800DEFDCu, frame);
            L.s[1] = 0u;
            const uint32_t overlay = (uint32_t)mode & 1u;
            L.s[0] = overlay;
            for (uint32_t board = 0u; (int32_t)board <= 0; ) {
                L.a[0] = board;
                screen_call(&L, FN_GR_SST_SELECT, 0x800DEFF4u, frame, 0u);
                if (overlay != 0u) {
                    L.a[0] = 0u;
                    screen_call(&L, FN_VIDEO_OVERLAY, 0x800DF004u, frame, 0u);
                }
                ++board;
                L.s[1] = board;
                screen_call(&L, FN_TK_SWAP, 0x800DF00Cu, frame, 0u);
            }
            screen_wait_idle(&L, 0x800DF01Cu, frame);
        }
        L.a[0] = 0u;
        screen_call(&L, FN_TK_FRAME_WAIT, 0x800DF02Cu, frame, 0u);
    }

    L.a[0] = 0u;
    screen_call(&L, FN_GR_SST_SELECT, 0x800DF03Cu, frame, 0u);
    L.a[0] = screen_sign32(GVAR(uint32_t, frame + 0x18u));
    screen_call(&L, FN_TK_MODE_SWAP, 0x800DF048u, frame, 0u);
    screen_restore(frame, save_offset, &L);
    return 0u;
}
