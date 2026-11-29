/* 0x8010173C: grSstWinOpen's context setup body.
 *
 * This entry has four register slots and three O32 stack slots.  The first
 * register slot is unused.  The raw SW/LW spills normalize a1..a3 to words;
 * stack slots are words too.  The helper calls below stay guest calls where
 * their bodies are not accepted, preserving the original call boundary and
 * allowing the verifier to inspect each consumed slot and SP.
 */
#include <stdint.h>
#include "glide/glide_api.h"

#define GC_WORD(gc, index) GVAR(int32_t, (gc) + (uint32_t)(index) * 4u)
#define GC_UWORD(gc, index) GVAR(uint32_t, (gc) + (uint32_t)(index) * 4u)

static int64_t grwin_sign32(uint32_t value)
{
    return (int64_t)(int32_t)value;
}

static uint64_t grwin_call(gaddr function, const uint32_t arg[4],
                           const uint32_t *stack, uint32_t stack_words)
{
    gdl_guest_regs regs = { { 0u, 0u, 0u, 0u } };
    for (uint32_t i = 0u; i < 4u; ++i)
        regs.a[i] = arg[i];
    for (uint32_t i = 0u; i < stack_words; ++i)
        regs.stack[i] = stack[i];
    regs.stack_words = stack_words;
    gdl_guest_call(function, &regs);
    return regs.v0_64;
}

static uint64_t grwin_call_a0_64(gaddr function, uint64_t a0,
                                 uint32_t a1, uint32_t a2, uint32_t a3)
{
    gdl_guest_regs regs = { { 0u, 0u, 0u, 0u } };
    regs.a64_mask = 1u;
    regs.a64[0] = a0;
    regs.a[1] = a1;
    regs.a[2] = a2;
    regs.a[3] = a3;
    gdl_guest_call(function, &regs);
    return regs.v0_64;
}

static uint64_t grwin_call0(gaddr function)
{
    const uint32_t arg[4] = { 0u, 0u, 0u, 0u };
    return grwin_call(function, arg, 0, 0u);
}

static uint64_t grwin_call1(gaddr function, uint32_t a0)
{
    const uint32_t arg[4] = { a0, 0u, 0u, 0u };
    return grwin_call(function, arg, 0, 0u);
}

static uint64_t grwin_call2(gaddr function, uint32_t a0, uint32_t a1)
{
    const uint32_t arg[4] = { a0, a1, 0u, 0u };
    return grwin_call(function, arg, 0, 0u);
}

static uint64_t grwin_call3(gaddr function, uint32_t a0, uint32_t a1,
                            uint32_t a2)
{
    const uint32_t arg[4] = { a0, a1, a2, 0u };
    return grwin_call(function, arg, 0, 0u);
}

static uint64_t grwin_call4(gaddr function, uint32_t a0, uint32_t a1,
                            uint32_t a2, uint32_t a3)
{
    const uint32_t arg[4] = { a0, a1, a2, a3 };
    return grwin_call(function, arg, 0, 0u);
}

static uint64_t grwin_call5(gaddr function, uint32_t a0, uint32_t a1,
                            uint32_t a2, uint32_t a3, uint32_t s0)
{
    const uint32_t arg[4] = { a0, a1, a2, a3 };
    const uint32_t stack[1] = { s0 };
    return grwin_call(function, arg, stack, 1u);
}

static uint64_t grwin_call7(gaddr function, uint32_t a0, uint32_t a1,
                            uint32_t a2, uint32_t a3,
                            uint32_t s0, uint32_t s1, uint32_t s2)
{
    const uint32_t arg[4] = { a0, a1, a2, a3 };
    const uint32_t stack[3] = { s0, s1, s2 };
    return grwin_call(function, arg, stack, 3u);
}

static uint64_t grwin_call6(gaddr function, uint32_t a0, uint32_t a1,
                            uint32_t a2, uint32_t a3,
                            uint32_t s0, uint32_t s1)
{
    const uint32_t arg[4] = { a0, a1, a2, a3 };
    const uint32_t stack[2] = { s0, s1 };
    return grwin_call(function, arg, stack, 2u);
}

static uint64_t grwin_call_float12(gaddr function, uint32_t f12)
{
    gdl_guest_regs regs = { { 0u, 0u, 0u, 0u } };
    regs.f12 = f12;
    gdl_guest_call(function, &regs);
    return regs.v0_64;
}

static void grwin_configure_tmu(uint32_t tmu)
{
    (void)grwin_call3(0x801025CCu, tmu, 1u, 1u);
    (void)grwin_call4(0x80105940u, tmu, 0u, 1u, 0x3F800000u);
    (void)grwin_call3(0x80102A68u, tmu, 0u, 0u);
    (void)grwin_call2(0x80102B5Cu, tmu, 0u);
    (void)grwin_call3(0x80102C38u, tmu, 0u, 0u);
    (void)grwin_call7(0x8010269Cu, tmu, 0u, 0u, 0u,
                     0u, 0u, 0u);
}

uint64_t FUN_8010173c(uint64_t unused_a0, uint64_t raw_a1,
                      uint64_t raw_a2, uint64_t raw_a3,
                      uint32_t stack0, uint32_t stack1, uint32_t stack2)
{
    GDL_SAVED_OWN(0x40FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 fp (saved_width_own.py) */
    (void)unused_a0;
    const int32_t mode = (int32_t)(uint32_t)raw_a1;
    const int32_t parameter3 = (int32_t)(uint32_t)raw_a2;
    const int32_t parameter4 = (int32_t)(uint32_t)raw_a3;
    int32_t slot6 = (int32_t)stack1;
    const int32_t slot7 = (int32_t)stack2;
    const int32_t saved_slot6 = slot6 == 1 ? 2 : slot6;
    const uint32_t slot6_was_one = slot6 == 1 ? 1u : 0u;

    const gaddr frame = gdl_guest_frame(0x148u);
    /* The raw prologue spills a1-a3 into the caller's O32 home words. */
    GVAR(uint32_t, frame + 0x14Cu) = (uint32_t)raw_a1;
    GVAR(uint32_t, frame + 0x150u) = (uint32_t)raw_a2;
    GVAR(uint32_t, frame + 0x154u) = (uint32_t)raw_a3;
    const gaddr gc = GVAR(gaddr, G_GR_GC);
    GC_UWORD(gc, 0xE4u) = slot6_was_one;

    int32_t initialized = GC_WORD(gc, 0xC506u) != 0;
    if (!initialized && mode > 2 && mode != 0x0B && mode != 0x0F && mode != 0xFF)
        initialized = 1;
    if (!initialized) {
        gdl_guest_frame_release();
        return 0u;
    }

    if (GC_WORD(gc, 0xC508u) != 0) {
        while (GC_WORD(gc, 0xC508u) != 0) {
            if (GC_WORD(gc, 0xC507u) == 0)
                break;
            (void)grwin_call0(0x80102184u);
        }
    } else {
        if (grwin_call0(0x800FB8ECu) == 0u) {
            gdl_guest_frame_release();
            return 0u;
        }

        const int32_t board_index = GVAR(int32_t, 0x80258214u);
        uint64_t board = grwin_call1(0x8010AB08u, (uint32_t)board_index);
        const uint64_t expected_board = (uint64_t)grwin_sign32((uint32_t)GC_WORD(gc, 1u));
        if (board != 0u && board == expected_board) {
            (void)grwin_call_a0_64(0x8010DB10u, board, 1u, 0u, 0u);
            if (grwin_call_a0_64(0x8010B740u, board, 0u, 0u, 0u) == 0u) {
                gdl_guest_frame_release();
                return 0u;
            }
        } else {
            gdl_guest_frame_release();
            return 0u;
        }

        if (GC_WORD(gc, 4u) != 0) {
            const uint32_t next_board_index = (uint32_t)board_index + 1u;
            board = grwin_call1(0x8010AB08u, next_board_index);
            const uint64_t expected_second = (uint64_t)grwin_sign32((uint32_t)GC_WORD(gc, 4u));
            if (board == 0u || board != expected_second) {
                gdl_guest_frame_release();
                return 0u;
            }
            if (grwin_call_a0_64(0x8010B740u, board, 0u, 0u, 0u) == 0u) {
                gdl_guest_frame_release();
                return 0u;
            }
            GC_WORD(gc, 4u) = 0;
        }
        GC_WORD(gc, 0xC508u) = 1;
    }

    GVAR(gaddr, frame + 0x118u) = gc + 0x30000u;
    int32_t selector = GVAR(int32_t, 0x8025827Cu);
    if (selector == -1)
        selector = saved_slot6;
    int32_t auxiliary = GVAR(int32_t, 0x80258280u);
    if (auxiliary == -1)
        auxiliary = slot7;

    uint64_t ready;
    for (;;) {
        const int32_t same_pair = selector == saved_slot6 && auxiliary == slot7;
        const uint32_t stack[3] = {
            (uint32_t)auxiliary, (uint32_t)GC_WORD(gc, 0xC506u), 1u
        };
        const uint32_t args[4] = {
            (uint32_t)GC_WORD(gc, 1u), (uint32_t)mode,
            (uint32_t)parameter3, (uint32_t)selector
        };
        ready = grwin_call(0x8010DD50u, args, stack, 3u);
        if (ready != 0u || same_pair)
            break;
        auxiliary = slot7;
        selector = saved_slot6;
    }
    /* The raw branch delay slot at 8010196C writes s2 to oldSP+0x18. */
    GVAR(uint32_t, frame + 0x160u) = (uint32_t)auxiliary;
    if (ready == 0u) {
        gdl_guest_frame_release();
        return 0u;
    }

    if (GC_WORD(gc, 0xFDu) != 0) {
        GC_WORD(gc, 4u) = GC_WORD(gc, 0xC509u);
        GC_WORD(gc, 0xC50Du) = 0;
        if (GC_WORD(gc, 4u) == 0) {
            gdl_guest_frame_release();
            return 0u;
        }
        const uint32_t stack[3] = {
            GVAR(uint32_t, frame + 0x160u),
            (uint32_t)GC_WORD(gc, 0xC506u), 1u
        };
        const uint32_t args[4] = {
            (uint32_t)GC_WORD(gc, 4u), (uint32_t)mode,
            (uint32_t)parameter3, (uint32_t)selector
        };
        ready = grwin_call(0x8010DD50u, args, stack, 3u);
        if (ready == 0u) {
            gdl_guest_frame_release();
            return 0u;
        }
    }
    if (ready == 0u) {
        gdl_guest_frame_release();
        return 0u;
    }

    if (grwin_call2(0x80108994u, (uint32_t)GC_WORD(gc, 1u), frame + 0x20u) == 0u) {
        gdl_guest_frame_release();
        return 0u;
    }

    uint64_t result = 1u;
    if (GVAR(int32_t, frame + 0xE0u) == 0) {
        if (GC_WORD(gc, 0xFDu) == 0) {
            const int32_t global_board = GVAR(int32_t, 0x80258214u);
            if (GVAR(uint32_t, 0x802582CCu) != (uint32_t)global_board + 1u) {
                (void)grwin_call1(0x800FB934u, (uint32_t)GC_WORD(gc, 0u));
                (void)grwin_call2(0x8010DB10u, (uint32_t)GC_WORD(gc, 0u), 0u);
                (void)grwin_call2(0x8010DB10u, (uint32_t)GC_WORD(gc, 0xC509u), 1u);
                (void)grwin_call1(0x8010CDB8u, (uint32_t)GC_WORD(gc, 0u));
                GC_WORD(gc, 0xC508u) = 0;
                (void)grwin_call0(0x800FB8ECu);
                if (GC_WORD(gc, 0x18A11u) == 0) {
                    const uint32_t next_board_index = (uint32_t)global_board + 1u;
                    const uint64_t second = grwin_call1(0x8010AB08u, next_board_index);
                    const uint64_t expected = (uint64_t)grwin_sign32((uint32_t)GC_WORD(gc, 0xC509u));
                    if (second == 0u || second != expected) {
                        gdl_guest_frame_release();
                        return 0u;
                    }
                    if (grwin_call_a0_64(0x8010B740u, second, 0u, 0u, 0u) == 0u) {
                        gdl_guest_frame_release();
                        return 0u;
                    }
                    GC_WORD(gc, 0x18A11u) = 1;
                }
                const uint32_t stack[3] = {
                    GVAR(uint32_t, frame + 0x160u),
                    (uint32_t)GC_WORD(gc, 0xC506u), 1u
                };
                const uint32_t args[4] = {
                    (uint32_t)GC_WORD(gc, 0xC509u), (uint32_t)mode,
                    (uint32_t)parameter3, (uint32_t)selector
                };
                if (grwin_call(0x8010DD50u, args, stack, 3u) == 0u) {
                    gdl_guest_frame_release();
                    return 0u;
                }
                /* Raw 80101B1C swaps the active and pending context words. */
                for (uint32_t i = 0u; i < 4u; ++i) {
                    const int32_t active = GC_WORD(gc, i);
                    GC_WORD(gc, i) = GC_WORD(gc, 0xC509u + i);
                    GC_WORD(gc, 0xC509u + i) = active;
                }
                if (GC_WORD(gc, 0xFDu) != 0) {
                    GC_WORD(gc, 4u) = GC_WORD(gc, 0xC509u);
                    GC_WORD(gc, 0xC50Du) = 0;
                    (void)grwin_call2(0x8010DB10u, (uint32_t)GC_WORD(gc, 4u), 0u);
                    (void)grwin_call2(0x8010DB10u, (uint32_t)GC_WORD(gc, 0u), 1u);
                }
                GC_WORD(gc, 0xFEu) = 1;
            }
        } else {
            if (grwin_call2(0x80108994u, (uint32_t)GC_WORD(gc, 4u), frame + 0x20u) == 0u) {
                gdl_guest_frame_release();
                return 0u;
            }
            result = 1u;
            if (GVAR(int32_t, frame + 0xE0u) != 0) {
                for (uint32_t i = 0u; i < 4u; ++i) {
                    const int32_t active = GC_WORD(gc, i);
                    GC_WORD(gc, i) = GC_WORD(gc, 0xC509u + i);
                    GC_WORD(gc, 0xC509u + i) = active;
                }
                if (GC_WORD(gc, 0xFDu) != 0) {
                    GC_WORD(gc, 4u) = GC_WORD(gc, 0xC509u);
                    GC_WORD(gc, 0xC50Du) = 0;
                    (void)grwin_call2(0x8010DB10u, (uint32_t)GC_WORD(gc, 4u), 0u);
                    (void)grwin_call2(0x8010DB10u, (uint32_t)GC_WORD(gc, 0u), 1u);
                }
                GC_WORD(gc, 0xFEu) = 1;
            }
        }
    }

    if (result == 0u) {
        gdl_guest_frame_release();
        return 0u;
    }
    if (GC_WORD(gc, 0xFDu) != 0 &&
        grwin_call2(0x80108ACCu, (uint32_t)GC_WORD(gc, 1u),
                    (uint32_t)GC_WORD(gc, 4u)) == 0u) {
        gdl_guest_frame_release();
        return 0u;
    }

    /* LUI a1,0x100 at 80101BD8 produces 0x01000000. */
    (void)grwin_call2(0x800FB8DCu, (uint32_t)GC_WORD(gc, 0u), 0x01000000u);

    int32_t width = 0;
    int32_t height = 0;
    const int32_t display_config = GC_WORD(gc, 0xC506u);
    if (display_config != 0) {
        width = GVAR(int32_t, (gaddr)display_config + 0x18u);
        height = GVAR(int32_t, (gaddr)display_config + 0x1Cu);
    } else {
        switch (mode) {
        case 3:  width = 0x200; height = 0x180; break;
        case 4:  width = 0x280; height = 200;    break;
        case 5:  width = 0x280; height = 0x15E;  break;
        case 6:  width = 0x280; height = 400;    break;
        case 7:  width = 0x280; height = 0x1E0;  break;
        case 8:  width = 800;   height = 600;    break;
        case 9:  width = 0x3C0; height = 0x2D0;  break;
        case 10: width = 0x358; height = 0x1E0;  break;
        case 11: width = 0x200; height = 0x100;  break;
        case 12: width = 0x400; height = 0x300;  break;
        case 13: width = 0x500; height = 0x400;  break;
        case 14: width = 0x640; height = 0x4B0;  break;
        default: break; /* outside the documented mode domain */
        }
    }

    GC_WORD(gc, 0xFBu) = selector;
    GC_WORD(gc, 0xFCu) = auxiliary;
    GVAR(int32_t, frame + 0x114u) = 0;
    if (grwin_call2(0x80108994u, (uint32_t)GC_WORD(gc, 0u), frame + 0x20u) == 0u) {
        gdl_guest_frame_release();
        return 0u;
    }

    GVAR(uint32_t, frame + 0x110u) = 0u;
    const uint32_t fcb_stack[2] = { frame + 0x114u, 0x80105C48u };
    const uint32_t fcb_args[4] = {
        (uint32_t)GC_WORD(gc, 1u), 1u,
        frame + 0x110u, gc + 0x368u
    };
    result = grwin_call6(0x800FCB24u, fcb_args[0], fcb_args[1],
                         fcb_args[2], fcb_args[3],
                         fcb_stack[0], fcb_stack[1]);
    if (result == 0u) {
        gdl_guest_frame_release();
        return 0u;
    }

    const uint32_t scratch = GVAR(uint32_t, frame + 0x114u);
    const uint32_t gc_base = GC_UWORD(gc, 0u);
    /* LW v1,0x1E8(a0) at 0x80101D60: a Voodoo register (GC word 1 is the SST base, 0xA8000000 in the game),
     * so it is read on the device bus in raw order, not from RAM. */
    const uint32_t heap_extent = (uint32_t)gdl_guest_bus_read_at(0x80101D60u, 0u,
                                                                 (gaddr)(uint32_t)GC_WORD(gc, 1u) + 0x1E8u, 4u);
    GC_UWORD(gc, 0xDCu) = (GC_UWORD(gc, 0xDAu) << 4) | 0x18u;
    GC_UWORD(gc, 0xD8u) = gc_base + 0x00200000u;
    GC_UWORD(gc, 0xD9u) = GC_UWORD(gc, 0xD8u) + scratch;
    GC_UWORD(gc, 0xE1u) = scratch - 0x20u;
    GC_UWORD(gc, 0xDBu) = scratch;
    GC_UWORD(gc, 0xE0u) = scratch - 0x24u;
    GC_UWORD(gc, 0xDFu) = scratch - 0x24u;
    GC_UWORD(gc, 0xDDu) = GC_UWORD(gc, 0xD8u);
    GC_UWORD(gc, 0xDEu) = GC_UWORD(gc, 0xD8u) + (heap_extent - GC_UWORD(gc, 0xDAu));
    GC_UWORD(gc, 0xE2u) = 0u;
    GC_UWORD(gc, 0xE3u) = 0u;
    GC_WORD(gc, 0xC507u) = 1;
    GC_WORD(gc, 0xCFu) = width;
    GC_WORD(gc, 0xD0u) = height;
    GC_WORD(gc, 0xC7u) = selector;
    GC_WORD(gc, 0xC8u) = parameter4;
    GC_WORD(gc, 0xF7u) = mode;
    GC_WORD(gc, 0xF8u) = parameter3;
    GC_WORD(gc, 0xE6u) = -1;
    GC_WORD(gc, 0xE7u) = -1;
    GC_WORD(gc, 0xC500u) = 0;
    GC_WORD(gc, 0xE8u) = 0x400;

    for (uint32_t i = 0x98u; i <= 0xA1u; ++i)
        GC_WORD(gc, i) = 0;
    GC_WORD(gc, 0xA3u) = 0;
    GC_WORD(gc, 0xA4u) = 0;
    GC_WORD(gc, 0xA5u) = 0;

    const uint32_t board_index = (uint32_t)GVAR(int32_t, 0x80258214u);
    const uint32_t board_row = 0x802582D0u + board_index * 0x24u;
    const int32_t unit_count = GC_WORD(gc, 0xFAu);
    for (int32_t unit = 0; unit < unit_count; ++unit) {
        uint32_t unit_flag = 0x80000000u;
        if (GVAR(int32_t, board_row) == 0 &&
            GVAR(int32_t, 0x802582E4u + board_index * 0x24u + (uint32_t)unit * 8u) == 0)
            unit_flag = 0u;
        const uint32_t row = (uint32_t)unit * 0x30u;
        GC_UWORD(gc, 0xA6u + row / 4u) = unit_flag;
        GC_WORD(gc, 0xA7u + row / 4u) = 0;
        GC_WORD(gc, 0xA8u + row / 4u) = 0;
        GC_WORD(gc, 0xA9u + row / 4u) = 0;
        GC_WORD(gc, 0xAAu + row / 4u) = 0;
        GC_WORD(gc, 0xABu + row / 4u) = 0;
        GC_WORD(gc, 0xACu + row / 4u) = 0;
        GC_WORD(gc, 0xADu + row / 4u) = 1;
        GC_WORD(gc, 0xAEu + row / 4u) = 8;
        GC_WORD(gc, 0xAFu + row / 4u) = 8;
        GC_WORD(gc, 0xB0u + row / 4u) = 3;
        GC_WORD(gc, 0xB1u + row / 4u) = 0;
    }

    GC_WORD(gc, 0x9Bu) = 0x14001;
    (void)grwin_call2(0x8010482Cu, 3u, 0u);
    (void)grwin_call1(0x80102500u, stack0);
    (void)grwin_call4(0x800FE6A4u, 4u, 0u, 4u, 0u);
    (void)grwin_call1(0x800FEA4Cu, 7u);
    (void)grwin_call1(0x800FEAE8u, 0u);
    (void)grwin_call1(0x800FF070u, 0u);
    (void)grwin_call1(0x800FF668u, 0xFFFFFFFFu);
    (void)grwin_call4(0x800FF1E4u, 0u, 0u,
                      (uint32_t)GC_WORD(gc, 0xCFu),
                      (uint32_t)GC_WORD(gc, 0xD0u));
    /* Raw 80101D04 keeps the 0x800FCB24 result in s4 (MOVE s4,v0) until the epilogue's MOVE v0,s4.  0x800FF1E4
     * saves s0-s5 with SW and reloads them with LW on every path, so s4 comes back as the sign extension of its
     * low word (own_flow.tsv full_all 0x003F0000). */
    result = (uint64_t)grwin_sign32((uint32_t)result);
    (void)grwin_call1(0x80104078u, 0u);
    (void)grwin_call5(0x800FF360u, 3u, 8u, 0u, 0u, 0u);
    (void)grwin_call5(0x800FE798u, 3u, 8u, 1u, 2u, 0u);
    (void)grwin_call2(0x800FF598u, 1u, 0u);
    (void)grwin_call1(0x800FF7E4u, 0u);
    (void)grwin_call1(0x800FF810u, 0u);
    (void)grwin_call1(0x800FFA10u, 0u);
    (void)grwin_call1(0x800FF930u, 0u);
    (void)grwin_call1(0x800FF8A0u, 1u);
    (void)grwin_call1(0x800FF810u, 0u);
    (void)grwin_call1(0x800FFAF4u, 2u);
    (void)grwin_call1(0x800FFBD0u, 0u);
    (void)grwin_call1(0x800FFCC0u, 0u);
    (void)grwin_call_float12(0x801024D4u, 0x3FD9999Au);
    (void)grwin_call0(0x801052D8u);

    /* Raw 80101FA8 reloads GC+0x3E8 after the helper call above. */
    const int32_t tmu_count = GC_WORD(gc, 0xFAu);
    if (tmu_count == 3) {
        (void)grwin_call3(0x801025CCu, 2u, 1u, 1u);
        (void)grwin_call4(0x80105940u, 2u, 0u, 1u, 0x3F800000u);
        (void)grwin_call3(0x80102A68u, 2u, 0u, 0u);
        (void)grwin_call2(0x80102B5Cu, 2u, 0u);
        (void)grwin_call3(0x80102C38u, 2u, 0u, 0u);
        (void)FUN_80104f54(2u, 0u);
        (void)grwin_call7(0x8010269Cu, 2u, 0u, 0u, 0u,
                          0u, 0u, 0u);
    }
    if (tmu_count == 2 || tmu_count == 3)
        grwin_configure_tmu(1u);
    if (tmu_count == 1 || tmu_count == 2 || tmu_count == 3) {
        grwin_configure_tmu(0u);
    }

    (void)grwin_call1(0x80100848u, 0xFFu);
    (void)grwin_call1(0x80100858u, 0u);
    GVAR(uint32_t, 0x80258224u) = 1u;
    gdl_guest_frame_release();
    return result;
}
