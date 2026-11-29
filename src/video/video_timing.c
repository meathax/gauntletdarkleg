/* 0x800DD9EC: measure the display timing and install the frame interrupt.
 *
 * Uses the VRC5074 timer T2 (control 0xBFA001E0, enable 0xBFA001E4, counter
 * 0xBFA001E8) as a free-running down-counter and the Voodoo vertical-retrace
 * line register (FBI base 0xA8000000 + 0x204) to time one frame and sixteen
 * scan lines, then derives the CPU clock rate, the line period and the vblank
 * line for the timekeeper record (0x80210068), and the CP0 Count rate in
 * 0x8021D300 / 0x8021D308.  Finally it installs the timekeeper's exception
 * handlers, enables the frame interrupt, shows the "starting" text and waits
 * 180 frames.  If the interrupt has already reported (record+0x10) after the
 * first ten frames, the handler setup is left as it is.
 *
 * All timer, retrace, interrupt-controller and port accesses are ordered
 * device bus operations in original program order; nested routines are
 * called at their original JAL+8 return addresses with the live frame. */
#include "video_runtime.h"

#include "engine/gdl_engine.h"

#define FN_PCI_APERTURE   0x800F7830u /* pci_select_aperture_base */
#define FN_TK_RECORD      0x800DD200u /* timekeeper_800dd200: the record */
#define FN_SET_STATUS     0x800111C8u /* startup_set_status: CP0 Status, old */
#define FN_SST_VRETRACE   0x801023F0u /* 1 while not in vertical retrace */
#define FN_COUNT          0x80010FBCu /* startup_count: CP0 Count */
#define FN_SST_SCREEN     0x80105644u
#define FN_DCS_TIMER      0x800DA274u
#define FN_EXC_REGISTER   0x800F7AACu /* os_exception_register_handler */
#define FN_TK_FRAME_WAIT  0x800DD944u
#define FN_TK_MODE_SWAP   0x800DD808u
#define FN_VIDEO_TEXT     0x800DF8A8u
#define FN_VIDEO_SST_COLOR 0x800DE48Cu

#define T2_CONTROL  0xBFA001E0u
#define T2_ENABLE   0xBFA001E4u
#define T2_COUNTER  0xBFA001E8u
#define PORT_MAIN   0xA4200000u
#define PORT_IRQ    0xA4201000u

#define G_SCREEN_HEIGHT 0x8021D30Cu
#define G_TEXT_ROWS     0x8021D31Cu
#define G_COUNT_RATE    0x8021D300u
#define G_COUNT_LINE    0x8021D308u
#define G_FRAMES        0x8021D294u

typedef struct timing_regs {
    uint64_t r2;
    uint64_t a[4];
    uint64_t s[8];
} timing_regs;

static uint64_t timing_sign32(uint32_t value)
{
    return (uint64_t)(int64_t)(int32_t)value;
}

static void timing_call(timing_regs *L, gaddr fn, gaddr ret_pc, gaddr frame)
{
    gdl_guest_regs regs = { { 0u, 0u, 0u, 0u } };
    for (uint32_t i = 0u; i < 4u; ++i) {
        regs.a[i] = (uint32_t)L->a[i];
        regs.a64[i] = L->a[i];
    }
    regs.a64_mask = 0x0Fu;
    regs.capture_a64 = 0x0Fu;
    regs.use_s0_64 = 1u; regs.s0_64 = L->s[0];
    regs.use_s1_64 = 1u; regs.s1_64 = L->s[1];
    regs.use_s2_64 = 1u; regs.s2_64 = L->s[2];
    regs.use_s3_64 = 1u; regs.s3_64 = L->s[3];
    regs.use_s4_64 = 1u; regs.s4_64 = L->s[4];
    regs.use_s5_64 = 1u; regs.s5_64 = L->s[5];
    regs.live_gpr_mask = (UINT32_C(1) << 22) | (UINT32_C(1) << 23);
    regs.live_gpr[22] = L->s[6];
    regs.live_gpr[23] = L->s[7];
    gdl_guest_call_at(fn, &regs, L->r2, ret_pc, frame);
    L->r2 = regs.v0_64;
    for (uint32_t i = 0u; i < 4u; ++i)
        L->a[i] = regs.a64[i];
    L->s[0] = regs.s0_64; L->s[1] = regs.s1_64;
    L->s[2] = regs.s2_64; L->s[3] = regs.s3_64;
    L->s[4] = regs.s4_64; L->s[5] = regs.s5_64;
    L->s[6] = regs.live_gpr[22];
    L->s[7] = regs.live_gpr[23];
}

/* Wait for the start of the next vertical retrace: first until the Voodoo
 * leaves retrace (FN_SST_VRETRACE returns nonzero), then until it enters it. */
static void timing_wait_retrace(timing_regs *L, gaddr out_pc, gaddr in_pc,
                                gaddr frame)
{
    do {
        timing_call(L, FN_SST_VRETRACE, out_pc, frame);
    } while (L->r2 == 0u);
    do {
        timing_call(L, FN_SST_VRETRACE, in_pc, frame);
    } while (L->r2 != 0u);
}

/* 1,000,000 * round(ticks / divisor / 10), the Count rate in whole MHz:
 * ticks * magic >> (32 + 10) divides by the measured frame's Count span. */
static uint32_t timing_count_rate(uint32_t ticks, uint32_t magic)
{
    const uint32_t scaled =
        (uint32_t)(((uint64_t)ticks * magic) >> 32) >> 10;
    const uint32_t tenths = scaled + 5u;
    const uint32_t mhz = (uint32_t)(((uint64_t)tenths * 0xCCCCCCCDu) >> 32) >> 3;
    return mhz * 1000000u;
}

uint64_t video_800dd9ec(void)
{
    GDL_SAVED_OWN(0x00FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 (saved_width_own.py) */
    const gaddr frame = gdl_guest_frame(0x40u);
    uint64_t entry[9];
    for (uint32_t i = 0u; i < 8u; ++i) {
        entry[i] = gdl_guest_gpr_read64(16u + i);
        GVAR(uint32_t, frame + 0x18u + i * 4u) = (uint32_t)entry[i];
    }
    entry[8] = gdl_guest_gpr_read64(31u);
    GVAR(uint32_t, frame + 0x38u) = (uint32_t)entry[8];

    timing_regs L;
    L.r2 = gdl_guest_entry_r2();
    for (uint32_t i = 0u; i < 4u; ++i)
        L.a[i] = gdl_guest_gpr_read64(4u + i);
    for (uint32_t i = 0u; i < 8u; ++i)
        L.s[i] = entry[i];

    /* The FBI aperture of board 0 and its vertical-retrace line register. */
    L.a[0] = 0u;
    timing_call(&L, FN_PCI_APERTURE, 0x800DDA1Cu, frame);
    const gaddr vretrace = (gaddr)((uint32_t)L.r2 + 0x204u);
    L.s[1] = timing_sign32(vretrace);
    timing_call(&L, FN_TK_RECORD, 0x800DDA24u, frame);
    const gaddr record = (gaddr)(uint32_t)L.r2;

    /* Save T2, stop it, load it with all ones and start it again. */
    L.s[5] = timing_sign32(T2_COUNTER);
    L.s[3] = timing_sign32(T2_CONTROL);
    const uint32_t saved_control = gdl_hw_read32(T2_CONTROL);
    const uint32_t saved_enable = gdl_hw_read32(T2_ENABLE);
    gdl_hw_write32(T2_ENABLE, 0u);
    gdl_hw_write32(T2_CONTROL, 0xFFFFFFFFu);
    gdl_hw_write32(T2_COUNTER, 0xFFFFFFFFu);
    L.s[2] = timing_sign32(record);
    gdl_hw_write32(T2_ENABLE, 1u);
    GVAR(uint32_t, frame + 0x10u) = saved_control;
    GVAR(uint32_t, frame + 0x14u) = saved_enable;

    /* Interrupts off while measuring. */
    L.a[0] = 0x7F00u;
    L.a[1] = timing_sign32(saved_control);
    L.a[2] = timing_sign32(saved_enable);
    L.r2 = timing_sign32(record);
    timing_call(&L, FN_SET_STATUS, 0x800DDA68u, frame);
    const uint64_t saved_status = L.r2;
    L.s[0] = saved_status;

    /* One frame: T2 and CP0 Count at a retrace start, then T2 at the next. */
    timing_wait_retrace(&L, 0x800DDA74u, 0x800DDA84u, frame);
    uint32_t t2_start = gdl_hw_read32(T2_COUNTER);
    L.s[4] = timing_sign32(t2_start);
    timing_call(&L, FN_COUNT, 0x800DDA98u, frame);
    const uint32_t count_start = (uint32_t)L.r2;
    L.s[7] = L.r2;
    timing_wait_retrace(&L, 0x800DDAA4u, 0x800DDAB4u, frame);
    const uint32_t t2_frame_end = gdl_hw_read32(T2_COUNTER);
    const uint32_t frame_ticks = t2_start - t2_frame_end;
    L.s[6] = timing_sign32(frame_ticks);

    /* Sixteen scan lines: wait for the line register to change, sample T2,
     * then count sixteen further changes. */
    const uint32_t first = gdl_hw_read32(vretrace) & 0x7FFu;
    uint32_t line = gdl_hw_read32(vretrace) & 0x7FFu;
    if (line == first) {
        do {
            line = gdl_hw_read32(vretrace) & 0x7FFu;
        } while (line == first);
    }
    t2_start = gdl_hw_read32(T2_COUNTER);
    L.s[4] = timing_sign32(t2_start);
    for (int32_t changes = 0; changes < 16; ++changes) {
        uint32_t next;
        do {
            next = gdl_hw_read32(vretrace) & 0x7FFu;
        } while (next == line);
        line = next;
    }
    const uint32_t t2_lines_end = gdl_hw_read32(T2_COUNTER);
    L.s[0] = timing_sign32(t2_lines_end);
    L.a[0] = saved_status;
    L.r2 = 0u;
    timing_call(&L, FN_SET_STATUS, 0x800DDB20u, frame);

    /* T2 ticks per scan line, rounded; scan lines per frame. */
    const uint32_t line_ticks = (t2_start - t2_lines_end + 8u) >> 4;
    L.s[0] = line_ticks;
    if (line_ticks == 0u) {
        uint64_t gpr[32] = { 0u };
        gpr[2] = timing_sign32(t2_start - t2_lines_end + 8u);
        for (uint32_t i = 0u; i < 8u; ++i)
            gpr[16u + i] = L.s[i];
        gpr[29] = timing_sign32(frame);
        gpr[31] = timing_sign32(0x800DDB20u);
        gdl_guest_break(0x800DDB34u, 0x0007000Du, UINT32_C(0xA0FF0004), gpr);
    }
    const uint32_t frame_lines = frame_ticks / line_ticks;
    GVAR(uint32_t, record + 0x34u) = line_ticks;
    GVAR(uint32_t, record + 0x38u) = frame_lines;
    GVAR(uint32_t, record + 0x3Cu) = frame_ticks;
    L.r2 = frame_lines;
    timing_call(&L, FN_SST_SCREEN, 0x800DDB50u, frame);
    GVAR(uint32_t, record + 0x44u) = (uint32_t)L.r2;
    if (GVAR(uint32_t, G_SCREEN_HEIGHT) == 0x100u)
        GVAR(uint32_t, record + 0x40u) = 0x39u;
    if ((int32_t)GVAR(uint32_t, G_SCREEN_HEIGHT) >= 0x180)
        GVAR(uint32_t, record + 0x40u) = 0x3Cu;

    /* Restore T2. */
    gdl_hw_write32(T2_ENABLE, 0u);
    gdl_hw_write32(T2_CONTROL, GVAR(uint32_t, frame + 0x10u));
    const uint32_t reloaded = gdl_hw_read32(T2_CONTROL);
    gdl_hw_write32(T2_COUNTER, reloaded);
    gdl_hw_write32(T2_ENABLE, GVAR(uint32_t, frame + 0x14u));
    L.r2 = timing_sign32(reloaded);
    timing_wait_retrace(&L, 0x800DDBA4u, 0x800DDBB4u, frame);
    L.s[3] = timing_sign32(0x80220000u);
    L.s[0] = timing_sign32(0x80220000u);

    /* CP0 Count rate over the measured frame (low-resolution modes). */
    if (GVAR(uint32_t, G_SCREEN_HEIGHT) == 0x100u) {
        L.r2 = 0x100u;
        timing_call(&L, FN_COUNT, 0x800DDBD4u, frame);
        GVAR(uint32_t, G_COUNT_RATE) =
            timing_count_rate((uint32_t)L.r2 - count_start, 0x95CBEC1Bu);
    }
    if ((int32_t)GVAR(uint32_t, G_SCREEN_HEIGHT) >= 0x180) {
        L.r2 = 0u;
        timing_call(&L, FN_COUNT, 0x800DDC3Cu, frame);
        GVAR(uint32_t, G_COUNT_RATE) =
            timing_count_rate((uint32_t)L.r2 - count_start, 0x9D414457u);
    }
    GVAR(uint32_t, G_COUNT_LINE) = (uint32_t)(((uint64_t)GVAR(uint32_t,
        G_COUNT_RATE) * 0x431BDE83u) >> 32) >> 19;

    /* Wait (at most two scan-line changes) until the beam is past the
     * vblank line, one line before the end of the frame at the latest. */
    uint32_t vblank_line = GVAR(uint32_t, record + 0x44u) + 4u;
    if ((int32_t)GVAR(uint32_t, record + 0x38u) < (int32_t)vblank_line)
        vblank_line = GVAR(uint32_t, record + 0x38u) - 1u;
    L.r2 = 0u;
    for (int32_t pass = 0; pass < 2; ++pass) {
        (void)gdl_hw_read32(vretrace);
        uint32_t a, b;
        do {
            a = gdl_hw_read32(vretrace) & 0x7FFu;
            b = gdl_hw_read32(vretrace) & 0x7FFu;
        } while (a == b);
        if (vblank_line < a) {
            L.r2 = 1u;
            break;
        }
    }

    /* Sound timer from the frame period, then the timekeeper handlers. */
    L.a[0] = frame_ticks >> 4;
    timing_call(&L, FN_DCS_TIMER, 0x800DDD08u, frame);
    GVAR(uint32_t, record + 0x10u) = 0u;
    GVAR(uint32_t, record + 0x08u) = 0u;
    GVAR(uint32_t, record + 0x28u) = 0u;
    GVAR(uint32_t, record + 0x2Cu) = 4u;
    GVAR(uint32_t, record + 0x30u) = 0xFFFFFFFFu;
    GVAR(uint32_t, record + 0x18u) = 0u;
    L.a[0] = 7u;
    L.a[1] = timing_sign32(0x800DD6A8u);
    L.r2 = timing_sign32(0xFFFFFFFFu);
    timing_call(&L, FN_EXC_REGISTER, 0x800DDD3Cu, frame);
    gdl_hw_write8(PORT_MAIN, gdl_hw_read8(PORT_MAIN) & 0xF7u);
    const uint8_t port = gdl_hw_read8(PORT_MAIN) | 0x08u;
    gdl_hw_write8(PORT_MAIN, port);
    L.r2 = port;
    L.a[0] = 0x32u;
    L.a[1] = timing_sign32(0x800DD62Cu);
    timing_call(&L, FN_EXC_REGISTER, 0x800DDD6Cu, frame);
    L.a[0] = 10u;
    timing_call(&L, FN_TK_FRAME_WAIT, 0x800DDD74u, frame);
    L.r2 = timing_sign32(GVAR(uint32_t, record + 0x10u));
    L.a[0] = 0x32u;
    if (GVAR(uint32_t, record + 0x10u) != 0u) {
        /* The frame interrupt already reports: keep the setup. */
        GVAR(uint32_t, record + 0x30u) = 0u;
        goto done;
    }

    /* No frame interrupt yet: drop the 0x32 handler, mask the port line,
     * and run the timekeeper in mode 7 with exception 2 masked while the
     * start-up text shows for 180 frames. */
    L.a[1] = 0u;
    timing_call(&L, FN_EXC_REGISTER, 0x800DDD88u, frame);
    gdl_hw_write8(PORT_IRQ, gdl_hw_read8(PORT_IRQ) & 0xDFu);
    GVAR(uint32_t, record + 0x30u) = 1u;
    GVAR(uint32_t, record + 0x18u) = 1u;
    L.a[0] = 7u;
    L.r2 = 1u;
    timing_call(&L, FN_TK_MODE_SWAP, 0x800DDDB4u, frame);
    const uint64_t saved_mode = L.r2;
    L.a[0] = 2u;
    L.a[1] = 0u;
    L.s[3] = saved_mode;
    timing_call(&L, FN_EXC_REGISTER, 0x800DDDC4u, frame);
    const uint64_t saved_handler = L.r2;
    L.s[2] = saved_handler;
    {
        const int32_t rows = (int32_t)GVAR(uint32_t, G_TEXT_ROWS);
        L.a[0] = timing_sign32(0xFFFFFFFFu);
        L.a[1] = timing_sign32((uint32_t)(rows / 2));
        L.a[2] = timing_sign32(0x8014BBACu);
        L.a[3] = 0x1000u;
    }
    timing_call(&L, FN_VIDEO_TEXT, 0x800DDDF0u, frame);
    const uint32_t start = GVAR(uint32_t, G_FRAMES);
    L.s[0] = timing_sign32(start);
    L.s[1] = timing_sign32(0x80220000u);
    while (GVAR(uint32_t, G_FRAMES) - start < 0xB4u) {
        L.a[0] = 0u;
        L.r2 = 1u;
        timing_call(&L, FN_TK_FRAME_WAIT, 0x800DDE14u, frame);
    }
    L.r2 = 0u;
    timing_call(&L, FN_VIDEO_SST_COLOR, 0x800DDE30u, frame);
    L.a[0] = saved_mode;
    timing_call(&L, FN_TK_MODE_SWAP, 0x800DDE38u, frame);
    L.a[0] = 2u;
    L.a[1] = saved_handler;
    timing_call(&L, FN_EXC_REGISTER, 0x800DDE44u, frame);

done:
    gdl_guest_frame_release();
    for (uint32_t i = 0u; i < 4u; ++i)
        gdl_guest_gpr_out_set(4u + i, L.a[i]);
    for (uint32_t i = 0u; i < 8u; ++i)
        gdl_guest_gpr_out_set(16u + i,
            timing_sign32(GVAR(uint32_t, frame + 0x18u + i * 4u)));
    gdl_guest_gpr_out_set(31u, timing_sign32(GVAR(uint32_t, frame + 0x38u)));
    return L.r2;
}

/* Publish the live A0-A3 and S0-S7 a frameless wrapper leaves behind. */
static void timing_publish(const timing_regs *L)
{
    for (uint32_t i = 0u; i < 4u; ++i)
        gdl_guest_gpr_out_set(4u + i, L->a[i]);
    for (uint32_t i = 0u; i < 8u; ++i)
        gdl_guest_gpr_out_set(16u + i, L->s[i]);
}

static void timing_load(timing_regs *L)
{
    L->r2 = gdl_guest_entry_r2();
    for (uint32_t i = 0u; i < 4u; ++i)
        L->a[i] = gdl_guest_gpr_read64(4u + i);
    for (uint32_t i = 0u; i < 8u; ++i)
        L->s[i] = gdl_guest_gpr_read64(16u + i);
}

/* 0x800DE0F8: bring up the software display.  Opens the Glide window,
 * resets the raster position latch (0x8021D3D0 = 0xFFFF), clears both text
 * layers (0x800DFF70(0, 0)), selects aux-callback mode 2, clears the colour
 * buffers, loads the palette map, measures the display timing, starts the
 * timekeeper (0x800DD20C(1)), enables the Nile PCI interrupt lines
 * (0xBFA000F8 |= 0xC0), marks the display up (0x802100E4 = 1) and waits ten
 * frames. */
uint64_t video_800de0f8(void)
{
    const gaddr frame = gdl_guest_frame(0x18u);
    const uint64_t entry_ra = gdl_guest_gpr_read64(31u);
    GVAR(uint32_t, frame + 0x10u) = (uint32_t)entry_ra;
    timing_regs L;
    timing_load(&L);

    timing_call(&L, 0x800DDEB4u, 0x800DE108u, frame); /* GlideOpenWindow */
    L.a[0] = 0u;
    L.a[1] = 0u;
    L.r2 = 0xFFFFu;
    GVAR(uint32_t, 0x8021D3D0u) = 0xFFFFu;
    timing_call(&L, 0x800DFF70u, 0x800DE120u, frame);
    L.a[0] = 2u;
    timing_call(&L, 0x800E04FCu, 0x800DE128u, frame);
    timing_call(&L, FN_VIDEO_SST_COLOR, 0x800DE130u, frame);
    timing_call(&L, 0x800DE544u, 0x800DE138u, frame); /* VideoInitPaletteMap */
    timing_call(&L, 0x800DD9ECu, 0x800DE140u, frame); /* timing measurement */
    L.a[0] = 1u;
    timing_call(&L, 0x800DD20Cu, 0x800DE148u, frame);

    const uint32_t control = gdl_hw_read32(0xBFA000F8u) | 0xC0u;
    gdl_hw_write32(0xBFA000F8u, control);
    L.a[0] = 10u;
    L.r2 = 1u;
    GVAR(uint32_t, 0x802100E4u) = 1u;
    timing_call(&L, FN_TK_FRAME_WAIT, 0x800DE170u, frame);

    gdl_guest_frame_release();
    timing_publish(&L);
    gdl_guest_gpr_out_set(31u, timing_sign32((uint32_t)entry_ra));
    return L.r2;
}

/* 0x800DF0A8: the operator's resolution choice.  Runs the choice menu
 * (spec 0x8014BB50, current choice 0x802100E0, flags 0x1A000000), stores the
 * new choice and brings the display up again with it. */
uint64_t video_800df0a8(void)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    const gaddr frame = gdl_guest_frame(0x18u);
    const uint64_t entry_s0 = gdl_guest_gpr_read64(16u);
    const uint64_t entry_ra = gdl_guest_gpr_read64(31u);
    GVAR(uint32_t, frame + 0x10u) = (uint32_t)entry_s0;
    GVAR(uint32_t, frame + 0x14u) = (uint32_t)entry_ra;
    timing_regs L;
    timing_load(&L);

    const gaddr settings = 0x80210000u;
    L.s[0] = timing_sign32(settings);
    L.a[0] = timing_sign32(0x8014BB50u);
    L.a[1] = timing_sign32(GVAR(uint32_t, settings + 0xE0u));
    L.a[2] = 0x1A000000u;
    timing_call(&L, 0x800E5C58u, 0x800DF0CCu, frame); /* StChoiceMenuDefault */
    GVAR(uint32_t, settings + 0xE0u) = (uint32_t)L.r2;
    timing_call(&L, 0x800DE0F8u, 0x800DF0D4u, frame);

    gdl_guest_frame_release();
    timing_publish(&L);
    gdl_guest_gpr_out_set(16u, timing_sign32((uint32_t)entry_s0));
    gdl_guest_gpr_out_set(31u, timing_sign32((uint32_t)entry_ra));
    return 0u;
}
