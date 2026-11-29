/* 0x800F5B70: drive-selection prompt of the IDE drive test.
 *
 * `mask` has one bit per drive that answered; only drive 0 exists in this
 * build (the selection wraps at index 1), and a mask without bit 0 returns 0
 * at once.  Otherwise the title and the two-line "To begin test, / To select
 * drive," prompt are drawn, the selection starts at the first present drive,
 * and the switches are polled: up/down (0x404 / 0x808) step to the previous /
 * next present drive, P1 START or TEST (0x140000) accept, and the 0x600000
 * buttons cancel with -1.  The selection line is redrawn after any key.  On
 * exit the prompt lines are cleared and the selection is returned. */
#include "fsys/ide.h"
#include "fsys/qio_sx.h"
#include "gdl_guest.h"
#include "engine/gdl_engine.h"

#define SCREEN_COLUMNS 0x8021D31Cu
#define SCREEN_ROWS    0x8021D324u

static uint64_t ide_5b70_sx(uint32_t value)
{
    return (uint64_t)(int64_t)(int32_t)value;
}

/* One raw JAL with the A registers the original holds at that point. */
static uint64_t ide_5b70_call(gaddr target, gdl_guest_regs *args,
                              uint32_t return_pc, gaddr frame)
{
    args->a64_mask = 0x0Fu;
    args->capture_a64 = 1u;
    args->use_callsite = 1u;
    args->callsite_pc = return_pc;
    args->callsite_sp = frame;
    for (unsigned i = 0u; i < 4u; ++i)
        args->a[i] = (uint32_t)args->a64[i];
    qio_guest_call(target, args);
    return args->v0_64;
}

static int ide_5b70_present(uint32_t mask, int32_t drive)
{
    return (((int32_t)mask >> ((uint32_t)drive & 31u)) & 1) != 0;
}

uint64_t ide_800f5b70(uint32_t mask, uint32_t title)
{
    GDL_SAVED_OWN(0x007F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 (saved_width_own.py) */
    qio_sx_saves(0x007F0000u);
    uint32_t saved[8];
    for (unsigned i = 0u; i < 7u; ++i)
        saved[i] = (uint32_t)gdl_guest_gpr_read64(16u + i);
    saved[7] = (uint32_t)gdl_guest_gpr_read64(31u);
    const gaddr frame = gdl_guest_frame(0x30u);
    GVAR(uint32_t, frame + 0x1Cu) = saved[3];
    GVAR(uint32_t, frame + 0x10u) = saved[0];
    GVAR(uint32_t, frame + 0x2Cu) = saved[7];
    GVAR(uint32_t, frame + 0x28u) = saved[6];
    GVAR(uint32_t, frame + 0x24u) = saved[5];
    GVAR(uint32_t, frame + 0x20u) = saved[4];
    GVAR(uint32_t, frame + 0x18u) = saved[2];
    GVAR(uint32_t, frame + 0x14u) = saved[1];

    const int32_t columns = (int32_t)GVAR(uint32_t, SCREEN_COLUMNS);
    if ((mask & 1u) == 0u) {
        gdl_guest_frame_release();
        return 0u;
    }

    gdl_guest_regs args = { { 0u, 0u, 0u, 0u } };
    args.a64[0] = UINT64_MAX;
    args.a64[1] = ide_5b70_sx((uint32_t)(columns / 2));
    args.a64[2] = ide_5b70_sx(title);                   /* the title (A1 copied to A2) */
    args.a64[3] = 0u;
    (void)ide_5b70_call(0x800DF8A8u, &args, 0x800F5BDCu, frame);

    args.a64[0] = ide_5b70_sx((uint32_t)columns - 3u);
    args.a64[1] = ide_5b70_sx(0x8014F2E0u);             /* "To begin test," */
    args.a64[2] = ide_5b70_sx(0x8014B510u);             /* "Press P1 START or TEST" */
    args.a64[3] = 0x8800u;
    const uint64_t row = ide_5b70_call(0x800C9570u, &args, 0x800F5BF8u, frame);
    args.a64[0] = row;
    args.a64[1] = ide_5b70_sx(0x8014F2F0u);             /* "To select drive," */
    args.a64[2] = ide_5b70_sx(0x8014B568u);             /* "Use Joystick" */
    args.a64[3] = 0x8800u;
    const uint64_t last_row = ide_5b70_call(0x800C9570u, &args, 0x800F5C14u, frame);


    int32_t selected = -1;
    do {
        ++selected;
        if (!(selected < 1)) selected = 0;
    } while (!ide_5b70_present(mask, selected));

    int redraw = 1;
    for (;;) {
        args.a64[0] = 0x140C0Cu;
        const uint64_t switches = ide_5b70_call(0x800E7DD4u, &args, 0x800F5C50u, frame);
        const uint64_t keys = switches & 0x740C0Cu;
        if (keys != 0u) {
            if ((keys & 0x600000u) != 0u) {
                selected = -1;
                break;
            }
            if ((keys & 0x140000u) != 0u)
                break;
            if ((switches & 0x404u) != 0u) {
                do {
                    --selected;
                    if (!(-1 < selected)) selected = 0;
                } while (!ide_5b70_present(mask, selected));
            }
            if ((keys & 0x808u) != 0u) {
                do {
                    ++selected;
                    if (!(selected < 1)) selected = 0;
                } while (!ide_5b70_present(mask, selected));
            }
            redraw = 1;
        }
        /* 0x800F5CD4: the delay slot of the redraw test loads the upper half
         * of the string address into A2 whether or not the line is redrawn. */
        args.a64[2] = ide_5b70_sx(0x80150000u);
        if (redraw) {
            const int32_t rows = (int32_t)GVAR(uint32_t, SCREEN_ROWS);
            const int32_t cols = (int32_t)GVAR(uint32_t, SCREEN_COLUMNS);
            args.a64[0] = ide_5b70_sx((uint32_t)((int32_t)((uint32_t)rows - 4u) / 2 - 1));
            args.a64[1] = ide_5b70_sx((uint32_t)(cols / 2 + 2));
            args.a64[2] = ide_5b70_sx(0x8014F304u);     /* " " */
            args.a64[3] = 0x1C00u;
            (void)ide_5b70_call(0x800DF8A8u, &args, 0x800F5D1Cu, frame);
            for (int32_t drive = 0; drive <= 0; ++drive) {
                uint32_t color = 0x1000u;
                if (ide_5b70_present(mask, drive))
                    color = drive == selected ? 0x9800u : 0u;
                args.a64[0] = ide_5b70_sx((uint32_t)drive);
                args.a64[1] = 1u;
                args.a64[2] = 0u;
                args.a64[3] = color;
                (void)ide_5b70_call(0x800DF6FCu, &args, 0x800F5D48u, frame);
                args.a64[0] = ide_5b70_sx(0x8014F308u); /* "   " */
                args.a64[1] = 0u;
                (void)ide_5b70_call(0x800DF4D4u, &args, 0x800F5D54u, frame);
            }
            redraw = 0;
        }
        args.a64[0] = 0u;
        (void)ide_5b70_call(0x800DD944u, &args, 0x800F5D6Cu, frame);
    }

    /* clear the prompt lines and the selection line */
    const uint32_t first = (uint32_t)last_row + 1u;
    args.a64[0] = 1u;
    args.a64[1] = ide_5b70_sx(first);
    args.a64[2] = ide_5b70_sx(GVAR(uint32_t, SCREEN_ROWS) - 2u);
    (void)ide_5b70_call(0x800DF334u, &args, 0x800F5D90u, frame);
    args.a64[0] = 1u;
    args.a64[1] = ide_5b70_sx(first + 1u);
    args.a64[2] = ide_5b70_sx(GVAR(uint32_t, SCREEN_ROWS) - 2u);
    (void)ide_5b70_call(0x800DF334u, &args, 0x800F5DA4u, frame);
    args.a64[0] = 1u;
    args.a64[1] = ide_5b70_sx((uint32_t)((int32_t)GVAR(uint32_t, SCREEN_COLUMNS) / 2));
    args.a64[2] = ide_5b70_sx(GVAR(uint32_t, SCREEN_ROWS) - 2u);
    (void)ide_5b70_call(0x800DF334u, &args, 0x800F5DC8u, frame);
    args.a64[0] = 1u;
    args.a64[1] = ide_5b70_sx((uint32_t)((int32_t)GVAR(uint32_t, SCREEN_COLUMNS) / 2 + 2));
    args.a64[2] = ide_5b70_sx(GVAR(uint32_t, SCREEN_ROWS) - 2u);
    (void)ide_5b70_call(0x800DF334u, &args, 0x800F5DECu, frame);
    gdl_guest_frame_release();
    return ide_5b70_sx((uint32_t)selected);
}
