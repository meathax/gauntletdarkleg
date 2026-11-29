/* 0x800F5F20: the operator-menu hard-drive test.
 *
 * It initialises the IDE driver (0x800F5688), reports "Hard Drive Connected:"
 * for each drive slot (one in this build), opens /rd<n> and /null, prints the
 * drive's identify string, sector count and transfer mode, and then reads the
 * whole drive in 63-sector blocks for ever, showing the block LBA, the
 * transfer rate (current, minimum and maximum, in MB/s with three decimals),
 * correctable and uncorrectable error counts, the last error text and a list
 * of bad sectors.  The 0x600000 buttons end the test; the two IOQs are then
 * closed and freed.  Returns 0.
 *
 * Frame (0x7F40 bytes; all locals live in it as in the original because the
 * helpers receive pointers into it):
 *   +0x0018 text buffer (0x50)           +0x7EE8 minimum rate
 *   +0x7ED0 completed passes             +0x7EEC maximum rate
 *   +0x7ED4 /rd<n> IOQ                    +0x7EF0 Count ticks per microsecond / 2
 *   +0x7ED8 /null IOQ                     +0x7EF4 headers shown (1 errors, 2 correctables)
 *   +0x7EDC drive record                  +0x7EF8 / +0x7EFC bad-sector list row / column
 *   +0x7EE0 uncorrectable errors          +0x7F00 32-byte aligned sector buffer
 *   +0x7EE4 correctable errors            +0x7F04..+0x7F10 IOQ, error-text buffer, Count rate, 1/1000 */
#include "fsys/ide.h"
#include "fsys/qio_sx.h"
#include "gdl_guest.h"
#include "engine/gdl_engine.h"
#include "game/game_main.h" /* gdl_guest_idle */

#define DT_CPU_HZ        0x8021D300u /* s32 Count ticks per second */
#define DT_COLUMNS       0x8021D31Cu
#define DT_ROWS          0x8021D324u
#define DT_DIP_FLAGS     0x8021D290u
#define DT_DRIVES        0x80214538u /* drive records, 0xCC bytes each */
#define DT_MODE_NAMES    0x80158E44u /* transfer-mode names, indexed by mode >> 4 */
#define DT_MAGIC_1000    0x10624DD3u /* 2^38 / 1000 */

#define DT_BUFFER        0x7F00u
#define DT_IOQ           0x7ED4u
#define DT_NULL_IOQ      0x7ED8u
#define DT_DRIVE         0x7EDCu
#define DT_PASSES        0x7ED0u
#define DT_UNCORRECTED   0x7EE0u
#define DT_CORRECTED     0x7EE4u
#define DT_RATE_MIN      0x7EE8u
#define DT_RATE_MAX      0x7EECu
#define DT_TICKS_PER_US2 0x7EF0u
#define DT_SHOWN         0x7EF4u
#define DT_BAD_ROW       0x7EF8u
#define DT_BAD_COLUMN    0x7EFCu
#define DT_READ_IOQ      0x7F04u
#define DT_ERROR_TEXT    0x7F08u
#define DT_TICK_RATE     0x7F0Cu
#define DT_DIV1000       0x7F10u

typedef struct dt_state {
    gaddr frame;
    gdl_guest_regs args; /* A0..A3 as the original holds them between calls */
} dt_state;

static uint64_t dt_sx(uint32_t value)
{
    return (uint64_t)(int64_t)(int32_t)value;
}

#define L(off) GVAR(uint32_t, st->frame + (off))

/* One raw JAL: A0..A3 as set by the caller or left live by the previous call;
 * `stack` words are the outgoing arguments at sp+0x10. */
static uint64_t dt_call(dt_state *st, gaddr target, uint32_t return_pc,
                        uint32_t stack_words, uint32_t stack0, uint32_t stack1)
{
    gdl_guest_regs *a = &st->args;
    a->a64_mask = 0x0Fu;
    a->capture_a64 = 1u;
    a->use_callsite = 1u;
    a->callsite_pc = return_pc;
    a->callsite_sp = st->frame;
    for (unsigned i = 0u; i < 4u; ++i)
        a->a[i] = (uint32_t)a->a64[i];
    a->stack_words = stack_words;
    a->stack[0] = stack0;
    a->stack[1] = stack1;
    qio_guest_call(target, a);
    a->stack_words = 0u;
    a->stack[0] = 0u;
    a->stack[1] = 0u;
    return a->v0_64;
}

static void dt_set(dt_state *st, uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3)
{
    st->args.a64[0] = a0;
    st->args.a64[1] = a1;
    st->args.a64[2] = a2;
    st->args.a64[3] = a3;
}

static uint64_t dt_text(dt_state *st, uint32_t column, uint32_t row,
                        uint32_t text, uint32_t color, uint32_t return_pc)
{
    dt_set(st, dt_sx(column), dt_sx(row), dt_sx(text), dt_sx(color));
    return dt_call(st, 0x800DF8A8u, return_pc, 0u, 0u, 0u);
}

static void dt_idle(dt_state *st, uint32_t return_pc)
{
    st->args.a64[0] = 0u;
    (void)dt_call(st, 0x800DD944u, return_pc, 0u, 0u, 0u);
}

/* df69c(column, row, value, width) with the stack words (1, color). */
static void dt_number(dt_state *st, uint32_t column, uint32_t row,
                      uint32_t value, uint32_t width, uint32_t color,
                      uint32_t return_pc)
{
    dt_set(st, dt_sx(column), dt_sx(row), dt_sx(value), dt_sx(width));
    (void)dt_call(st, 0x800DF69Cu, return_pc, 2u, 1u, color);
}

static int32_t dt_half(uint32_t value)
{
    return (int32_t)value / 2;
}

/* "%3d.%03d" of a rate in units of 1/1000 MB/s: signed for the current
 * rate, unsigned (MULTU) for the minimum and the maximum. */
static void dt_rate_text(dt_state *st, uint32_t rate, int is_signed,
                         uint32_t row, uint32_t print_pc, uint32_t text_pc)
{
    uint32_t whole;
    if (is_signed) {
        const int64_t product = (int64_t)(int32_t)rate * (int64_t)(int32_t)DT_MAGIC_1000;
        whole = (uint32_t)(((int32_t)(uint32_t)((uint64_t)product >> 32) >> 6) -
                           ((int32_t)rate >> 31));
    } else {
        const uint64_t product = (uint64_t)rate * DT_MAGIC_1000;
        whole = (uint32_t)(product >> 32) >> 6;
    }
    const uint32_t fraction = rate - whole * 1000u;
    dt_set(st, dt_sx(st->frame + 0x18u), 0x50u,
           (uint64_t)(int64_t)(int32_t)0x8014F480u, dt_sx(whole)); /* "%3d.%03d" */
    (void)dt_call(st, 0x80114DB8u, print_pc, 1u, fraction, 0u);
    (void)dt_text(st, 0xCu, row, st->frame + 0x18u, 0x800u, text_pc);
}

/* MIPS SLTI/SLT on the full register. */
static int dt_lt64(uint64_t a, int64_t b)
{
    return (int64_t)a < b;
}

uint64_t ide_800f5f20(void)
{
    GDL_SAVED_OWN(0x40FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 fp (saved_width_own.py) */
    qio_sx_saves(0x40FF0000u);
    uint64_t saved[10];
    for (unsigned i = 0u; i < 8u; ++i)
        saved[i] = gdl_guest_gpr_read64(16u + i);
    saved[8] = gdl_guest_gpr_read64(30u);
    saved[9] = gdl_guest_gpr_read64(31u);

    dt_state state = { 0u, { { 0u, 0u, 0u, 0u } } };
    dt_state *st = &state;
    st->frame = gdl_guest_frame(0x7F40u);
    for (unsigned i = 0u; i < 4u; ++i)
        st->args.a64[i] = gdl_guest_gpr_read64(4u + i);

    L(0x7F28u) = (uint32_t)saved[4];
    L(0x7F3Cu) = (uint32_t)saved[9];
    L(0x7F38u) = (uint32_t)saved[8];
    L(0x7F34u) = (uint32_t)saved[7];
    L(0x7F30u) = (uint32_t)saved[6];
    L(0x7F2Cu) = (uint32_t)saved[5];
    L(0x7F24u) = (uint32_t)saved[3];
    L(0x7F20u) = (uint32_t)saved[2];
    L(0x7F1Cu) = (uint32_t)saved[1];
    L(0x7F18u) = (uint32_t)saved[0];
    L(DT_PASSES) = 0u;
    L(DT_IOQ) = 0u;
    L(DT_NULL_IOQ) = 0u;
    L(DT_UNCORRECTED) = 0u;
    L(DT_CORRECTED) = 0u;
    L(DT_RATE_MIN) = 0u;
    L(DT_RATE_MAX) = 0u;
    L(DT_SHOWN) = 0u;
    L(DT_BAD_ROW) = 0u;
    L(DT_BAD_COLUMN) = 0u;
    L(DT_TICKS_PER_US2) = (uint32_t)((int32_t)GVAR(uint32_t, DT_CPU_HZ) / 2000000);
    L(DT_BUFFER) = (st->frame + 0x87u) & ~0x1Fu;

    uint32_t row = 3u; /* s4 */
    st->args.a64[0] = 0x8800u;
    (void)dt_call(st, 0x800C96D4u, 0x800F5FB8u, 0u, 0u, 0u);
    (void)dt_text(st, 2u, row, 0x8014F334u, 0u, 0x800F5FD0u); /* "Hard Drive Connected: " */
    dt_idle(st, 0x800F5FD8u);
    st->args.a64[0] = 4u;
    st->args.a64[1] = 2u;
    (void)dt_call(st, 0x800F5EBCu, 0x800F5FE4u, 0u, 0u, 0u);
    const uint64_t init = dt_call(st, 0x800F5688u, 0x800F5FECu, 0u, 0u, 0u);
    (void)dt_call(st, 0x800F5EE0u, 0x800F5FF4u, 0u, 0u, 0u);
    st->args.a64[0] = init;

    if (!dt_lt64(init, 2)) {
        /* "Error doing ide_init()" and the error text, until a 0x600000 button */
        st->args.a64[1] = dt_sx(st->frame + 0x18u);
        st->args.a64[2] = 0x50u;
        (void)dt_call(st, 0x800F1DDCu, 0x800F600Cu, 0u, 0u, 0u);
        (void)dt_text(st, UINT32_MAX, (uint32_t)dt_half(GVAR(uint32_t, DT_COLUMNS)),
                      0x8014F34Cu, 0x1000u, 0x800F6038u);
        (void)dt_text(st, UINT32_MAX, (uint32_t)dt_half(GVAR(uint32_t, DT_COLUMNS)) + 2u,
                      st->frame + 0x18u, 0x1800u, 0x800F605Cu);
        for (;;) {
            st->args.a64[0] = 0x600000u;
            if ((dt_call(st, 0x800E7DD4u, 0x800F6064u, 0u, 0u, 0u) & 0x600000u) != 0u)
                break;
            dt_idle(st, 0x800F6078u);
        }
        gdl_guest_frame_release();
        return 0u;
    }
    dt_idle(st, 0x800F6088u);

    /* "Yes"/" No" per drive slot; a present drive is one whose 0x800F2FB4
     * merge leaves +0x8C clear. */
    uint32_t present = 0u, count = 0u, line = 0x17u;
    int32_t slot = 0;
    gaddr record = DT_DRIVES;
    do {
        st->args.a64[0] = dt_sx(record);
        (void)dt_call(st, 0x800F2FB4u, 0x800F60B0u, 0u, 0u, 0u);
        if (GVAR(uint32_t, record + 0x8Cu) != 0u) {
            (void)dt_text(st, line, row, 0x8014F364u, 0x1000u, 0x800F60CCu); /* " No " */
        } else {
            (void)dt_text(st, line, row, 0x8014F36Cu, 0x800u, 0x800F60E4u);  /* "Yes " */
            present |= 1u << ((uint32_t)slot & 31u);
            ++count;
        }
        line += 4u;
        ++slot;
        record += 0xCCu;
    } while (slot <= 0);
    ++row;

    if (present == 0u) {
        st->args.a64[0] = 0x740000u;
        (void)dt_call(st, 0x800E7DD4u, 0x800F6114u, 0u, 0u, 0u);
        for (;;) {
            st->args.a64[0] = 0x740000u;
            if ((dt_call(st, 0x800E7DD4u, 0x800F6120u, 0u, 0u, 0u) & 0x740000u) != 0u)
                break;
            dt_idle(st, 0x800F6134u);
        }
        gdl_guest_frame_release();
        return 0u;
    }

    uint64_t drive;
    if (count < 2u) {
        drive = 0u;
        if ((present & 1u) == 0u) {
            do {
                ++drive;
            } while ((((int32_t)present >> ((uint32_t)drive & 31u)) & 1) == 0);
        }
    } else {
        st->args.a64[0] = dt_sx(present);
        st->args.a64[1] = dt_sx(0x8014F374u); /* "Select drive to test:" */
        drive = dt_call(st, 0x800F5B70u, 0x800F6158u, 0u, 0u, 0u);
        if ((int64_t)drive < 0)
            goto close_and_return;
    }
    L(DT_DRIVE) = DT_DRIVES + (uint32_t)drive * 0xCCu;

    /* open /rd<n> and wait for its completion status */
    L(DT_IOQ) = (uint32_t)dt_call(st, 0x800E8288u, 0x800F61B0u, 0u, 0u, 0u);
    dt_set(st, dt_sx(st->frame + 0x18u), 0x50u, dt_sx(0x8014F38Cu), drive); /* "/rd%d" */
    (void)dt_call(st, 0x80114DB8u, 0x800F61CCu, 0u, 0u, 0u);
    st->args.a64[0] = dt_sx(L(DT_IOQ));
    st->args.a64[1] = dt_sx(st->frame + 0x18u);
    st->args.a64[2] = 2u;
    (void)dt_call(st, 0x800E8C78u, 0x800F61DCu, 0u, 0u, 0u);
    if (GVAR(uint32_t, L(DT_IOQ) + 0x14u) == 0u) {
        do {
            gdl_guest_idle();
        } while (GVAR(uint32_t, L(DT_IOQ) + 0x14u) == 0u);
    }
    ++row;
    st->args.a64[0] = dt_sx(L(DT_DRIVE));
    (void)dt_call(st, 0x800F2FB4u, 0x800F6208u, 0u, 0u, 0u);
    dt_idle(st, 0x800F6210u);
    st->args.a64[0] = dt_sx(L(DT_DRIVE));
    st->args.a64[1] = dt_sx(L(DT_BUFFER));
    (void)dt_call(st, 0x800F52C8u, 0x800F6220u, 0u, 0u, 0u);

    /* identify model string (truncated at byte 0x5D), sector count, mode */
    GVAR(uint8_t, L(DT_BUFFER) + 0x5Du) = 0u;
    (void)dt_text(st, 2u, row, L(DT_BUFFER) + 0x36u, 0x800u, 0x800F6240u);
    row += 2u;
    (void)dt_text(st, 2u, row, 0x8014F394u, 0u, 0x800F625Cu); /* "Logical sectors available:" */
    const uint32_t sectors_shown = GVAR(uint32_t, L(DT_DRIVE) + 0xA0u);
    dt_set(st, dt_sx(sectors_shown), 0xAu, 1u, sectors_shown == 0u ? 0x1000u : 0x800u);
    (void)dt_call(st, 0x800DF6FCu, 0x800F627Cu, 0u, 0u, 0u);
    st->args.a64[0] = dt_sx(0x8014F3C4u); /* ", " */
    st->args.a64[1] = 0u;
    (void)dt_call(st, 0x800DF4D4u, 0x800F628Cu, 0u, 0u, 0u);
    const int32_t mode_class = (int32_t)GVAR(uint32_t, L(DT_DRIVE) + 0xC4u) >> 4;
    st->args.a64[0] = dt_sx(GVAR(uint32_t, DT_MODE_NAMES + (uint32_t)mode_class * 4u));
    st->args.a64[1] = 0x800u;
    (void)dt_call(st, 0x800DF4D4u, 0x800F62B4u, 0u, 0u, 0u);
    st->args.a64[0] = dt_sx(0x8014F3C8u); /* " mode " */
    st->args.a64[1] = 0u;
    (void)dt_call(st, 0x800DF4D4u, 0x800F62C4u, 0u, 0u, 0u);
    dt_set(st, GVAR(uint32_t, L(DT_DRIVE) + 0xC4u) & 0xFu, 1u, 0u, 0x800u);
    (void)dt_call(st, 0x800DF6FCu, 0x800F62E0u, 0u, 0u, 0u);
    ++row;

    if (GVAR(uint32_t, L(DT_DRIVE) + 0xA0u) == 0u) {
        (void)dt_text(st, UINT32_MAX, (uint32_t)dt_half(GVAR(uint32_t, DT_COLUMNS)),
                      0x8014F3D0u, 0x1000u, 0x800F631Cu); /* "Drive appears inoperative" */
        for (;;) {
            st->args.a64[0] = 0x740000u;
            if ((dt_call(st, 0x800E7DD4u, 0x800F6324u, 0u, 0u, 0u) & 0x740000u) != 0u)
                break;
            dt_idle(st, 0x800F6338u);
        }
        goto close_and_return;
    }

    dt_idle(st, 0x800F6348u);
    GVAR(uint32_t, L(DT_IOQ) + 0x10u) = 0x1D4C00u;
    row += (GVAR(uint32_t, DT_DIP_FLAGS) & 0x10u) != 0u ? 2u : 3u;
    (void)dt_text(st, 8u, row, 0x8014F3ECu, 0u, 0x800F638Cu);         /* "LBA  MB/sec" */
    (void)dt_text(st, 0xCu, row + 1u, 0x8014F3F8u, 0u, 0x800F63A4u);  /* "00.000 avg" */
    (void)dt_text(st, 0xCu, row + 2u, 0x8014F404u, 0u, 0x800F63BCu);  /* "00.000 min" */
    (void)dt_text(st, 0xCu, row + 3u, 0x8014F410u, 0u, 0x800F63D4u);  /* "00.000 max" */
    (void)dt_text(st, 2u, row + 5u, 0x8014F41Cu, 0u, 0x800F63ECu);    /* "Tests completed: " */
    dt_idle(st, 0x800F63F4u);
    L(DT_NULL_IOQ) = (uint32_t)dt_call(st, 0x800E8288u, 0x800F63FCu, 0u, 0u, 0u);
    st->args.a64[0] = dt_sx(L(DT_NULL_IOQ));
    st->args.a64[1] = dt_sx(0x8014F430u); /* "/null" */
    st->args.a64[2] = 2u;
    (void)dt_call(st, 0x800E8C78u, 0x800F6414u, 0u, 0u, 0u);

    {
        const uint32_t ioq = L(DT_IOQ);
        const uint32_t rate = GVAR(uint32_t, DT_CPU_HZ);
        L(DT_ERROR_TEXT) = st->frame + 0x7E88u;
        const uint32_t ioq_again = L(DT_IOQ);
        L(DT_READ_IOQ) = ioq;
        L(DT_TICK_RATE) = rate;
        L(DT_DIV1000) = DT_MAGIC_1000;
        GVAR(uint32_t, ioq_again + 0x14u) = 0u;
    }

    /* the read passes, for ever: only the 0x600000 buttons leave */
    uint32_t blocks_timed = 0u; /* s8: sectors in the current rate window */
    for (;;) {
        blocks_timed = 0u;
        dt_number(st, 0x13u, row + 5u, L(DT_PASSES), 4u, 0x800u, 0x800F646Cu);
        st->args.a64[0] = 0u;
        (void)dt_call(st, 0x800DD944u, 0x800F6474u, 0u, 0u, 0u);
        uint32_t ticks = 0u;   /* s5 */
        uint32_t lba = 0u;     /* s3 */
        uint32_t total = GVAR(uint32_t, L(DT_DRIVE) + 0xA0u);
        if (total != 0u) {
            uint32_t block = 0x3Fu; /* s1 */
            do {
                if (total < lba + block)
                    block = total - lba;
                dt_number(st, 2u, row + 1u, lba, 9u, 0x800u, 0x800F64C0u);
                st->args.a64[0] = 0x48u;
                const uint32_t errors_before =
                    (uint32_t)dt_call(st, 0x800CAF68u, 0x800F64C8u, 0u, 0u, 0u);
                const uint32_t start = (uint32_t)dt_call(st, 0x80010FBCu, 0x800F64D0u, 0u, 0u, 0u);
                dt_set(st, dt_sx(L(DT_READ_IOQ)), dt_sx(lba), dt_sx(L(DT_BUFFER)),
                       dt_sx(block << 9));
                uint32_t status = (uint32_t)dt_call(st, 0x800E8948u, 0x800F64E8u, 0u, 0u, 0u);
                if (status == 0u) {
                    do {
                        gdl_guest_idle();
                        status = GVAR(uint32_t, L(DT_READ_IOQ) + 0x14u);
                    } while (status == 0u);
                }
                const uint32_t end = (uint32_t)dt_call(st, 0x80010FBCu, 0x800F650Cu, 0u, 0u, 0u);
                st->args.a64[0] = 0x600000u;
                if ((dt_call(st, 0x800E7DD4u, 0x800F6518u, 0u, 0u, 0u) & 0x600000u) != 0u)
                    goto close_and_return;
                st->args.a64[0] = 0x48u;
                const uint32_t errors_after =
                    (uint32_t)dt_call(st, 0x800CAF68u, 0x800F6530u, 0u, 0u, 0u);
                if (errors_after != errors_before) {
                    L(DT_CORRECTED) += errors_after - errors_before;
                    if ((L(DT_SHOWN) & 2u) == 0u) {
                        (void)dt_text(st, 5u, row + 7u, 0x8014F438u, 0u, 0x800F6568u); /* "Correctables:" */
                        L(DT_SHOWN) |= 2u;
                    }
                    dt_number(st, 0x13u, row + 7u, L(DT_CORRECTED), 4u, 0x1800u, 0x800F6598u);
                }

                if ((status & 0xFFu) == 0u) {
                    /* a good block: accumulate time; every half second of
                     * Count ticks show the rate */
                    lba += block;
                    ticks += end - start;
                    blocks_timed += block;
                    if (dt_half(L(DT_TICK_RATE)) < (int32_t)ticks) {
                        const uint32_t per_us2 = L(DT_TICKS_PER_US2);
                        if (per_us2 == 0u) {
                            /* DIVU by zero: the compiler's BREAK 7 at 0x800F676C */
                            enum { DT_BREAK_GPR_MASK = (1u << 2) | (1u << 3) | (0xFu << 4) | (1u << 9) |
                                                       (0xFFu << 16) | (1u << 29) | (1u << 30) | (1u << 31) };
                            uint64_t live[32] = { 0u };
                            live[2] = 1u;                    /* SLT result */
                            live[3] = 0x600000u;             /* LUI at 0x800F6518 */
                            for (unsigned i = 0u; i < 4u; ++i)
                                live[4u + i] = st->args.a64[i];
                            live[9] = 0u;                    /* the zero divisor */
                            live[16] = dt_sx(status);
                            live[17] = dt_sx(block);
                            live[18] = dt_sx(errors_before);
                            live[19] = dt_sx(lba);
                            live[20] = dt_sx(row);
                            live[21] = dt_sx(ticks);
                            live[22] = dt_sx(end);
                            live[23] = dt_sx(start);
                            live[29] = dt_sx(st->frame);
                            live[30] = dt_sx(blocks_timed);
                            live[31] = dt_sx(errors_after != errors_before ? 0x800F6598u : 0x800F6530u);
                            gdl_guest_break(0x800F676Cu, 0x0007000Du, DT_BREAK_GPR_MASK, live);
                        }
                        const uint32_t microseconds2 = ticks / per_us2;
                        /* (q + 499) / 1000 rounds to milliseconds (signed SMULT) */
                        const uint32_t rounded = microseconds2 + 0x1F3u;
                        const int64_t p = (int64_t)(int32_t)rounded * (int64_t)(int32_t)DT_MAGIC_1000;
                        const int32_t millis = ((int32_t)(uint32_t)((uint64_t)p >> 32) >> 6) -
                                               ((int32_t)rounded >> 31);
                        const int32_t bytes = (int32_t)((blocks_timed << 9) + 0x1FFu);
                        /* millis is at least 1000 here: ticks > rate/2 and
                         * per_us2 <= rate/2000000 make the quotient >= 1000000 */
                        const uint32_t current = (uint32_t)(bytes / millis);
                        const uint32_t minimum = L(DT_RATE_MIN);
                        if (minimum == 0u || current < minimum)
                            L(DT_RATE_MIN) = current;
                        uint32_t maximum = L(DT_RATE_MAX);
                        if (maximum < current) maximum = current;
                        L(DT_RATE_MAX) = maximum;
                        dt_rate_text(st, current, 1, row + 1u, 0x800F6830u, 0x800F6844u);
                        dt_rate_text(st, L(DT_RATE_MIN), 0, row + 2u, 0x800F688Cu, 0x800F68A0u);
                        blocks_timed = 0u;
                        ticks = 0u;
                        dt_rate_text(st, L(DT_RATE_MAX), 0, row + 3u, 0x800F68F0u, 0x800F6904u);
                        dt_idle(st, 0x800F690Cu);
                    }
                } else {
                    /* a failed block: skip the sectors the IOQ reports, show
                     * the error and list the next bad sector */
                    const uint32_t error_row = (GVAR(uint32_t, DT_DIP_FLAGS) & 0x10u) != 0u ?
                                               row - 1u : row - 2u;
                    lba += (uint32_t)((int32_t)GVAR(uint32_t, L(DT_READ_IOQ) + 0x18u) / 512);
                    if ((L(DT_SHOWN) & 1u) == 0u) {
                        (void)dt_text(st, 2u, error_row, 0x8014F448u, 0u, 0x800F65F8u);   /* "Last error: " */
                        (void)dt_text(st, 3u, row + 6u, 0x8014F458u, 0u, 0x800F6610u);   /* "Uncorrectables:" */
                        (void)dt_text(st, 0x19u, row, 0x8014F468u, 0u, 0x800F6628u);     /* "List of bad sectors:" */
                        L(DT_SHOWN) |= 1u;
                    }
                    L(DT_UNCORRECTED) += 1u;
                    dt_set(st, dt_sx(GVAR(uint32_t, L(DT_READ_IOQ) + 0x14u)),
                           dt_sx(L(DT_ERROR_TEXT)), 0x41u, st->args.a64[3]);
                    (void)dt_call(st, 0x800F1DDCu, 0x800F6654u, 0u, 0u, 0u);
                    st->args.a64[0] = 0xEu;
                    st->args.a64[1] = dt_sx(error_row);
                    st->args.a64[2] = dt_sx(GVAR(uint32_t, DT_ROWS) - 0xFu);
                    (void)dt_call(st, 0x800DF334u, 0x800F666Cu, 0u, 0u, 0u);
                    (void)dt_text(st, 0xEu, error_row, L(DT_ERROR_TEXT), 0x1800u, 0x800F6680u);
                    dt_number(st, 0x13u, row + 6u, L(DT_UNCORRECTED), 4u, 0x1000u, 0x800F66A4u);
                    dt_idle(st, 0x800F66ACu);

                    const int32_t column = (int32_t)L(DT_BAD_COLUMN);
                    int show = 1;
                    if (column == 0 || (int32_t)(GVAR(uint32_t, DT_ROWS) - 9u) < column) {
                        /* the line is full (or the list is new): next line */
                        if (!((int32_t)L(DT_BAD_ROW) < (int32_t)(GVAR(uint32_t, DT_COLUMNS) - 3u))) {
                            show = 0; /* the list area is full */
                            dt_idle(st, 0x800F690Cu);
                        } else {
                            const uint32_t bad_row = L(DT_BAD_ROW);
                            L(DT_BAD_ROW) = (bad_row == 0u ? row : bad_row) + 1u;
                            L(DT_BAD_COLUMN) = 0x18u;
                        }
                    }
                    if (show) {
                        dt_number(st, L(DT_BAD_COLUMN), L(DT_BAD_ROW), lba, 8u, 0x1000u, 0x800F6724u);
                        lba += 1u;
                        L(DT_BAD_COLUMN) += 8u;
                    }
                }
                total = GVAR(uint32_t, L(DT_DRIVE) + 0xA0u);
                block = 0x3Fu;
            } while (lba < total);
        }
        L(DT_PASSES) += 1u;
    }

close_and_return:
    if (L(DT_IOQ) != 0u) {
        st->args.a64[0] = dt_sx(L(DT_IOQ));
        (void)dt_call(st, 0x800E92D4u, 0x800F6944u, 0u, 0u, 0u);
        st->args.a64[0] = dt_sx(L(DT_IOQ));
        (void)dt_call(st, 0x800E83D0u, 0x800F6950u, 0u, 0u, 0u);
    }
    if (L(DT_NULL_IOQ) != 0u) {
        st->args.a64[0] = dt_sx(L(DT_NULL_IOQ));
        (void)dt_call(st, 0x800E92D4u, 0x800F6964u, 0u, 0u, 0u);
        st->args.a64[0] = dt_sx(L(DT_NULL_IOQ));
        (void)dt_call(st, 0x800E83D0u, 0x800F6970u, 0u, 0u, 0u);
    }
    gdl_guest_frame_release();
    return 0u;
}
