#include "pci.h"
#include "engine/gdl_engine.h"

static uint64_t pci_diag_sx32(uint32_t value)
{
    return (uint64_t)(int64_t)(int32_t)value;
}

/* 0x800F8284. Copy one bounded text chunk, preferring the last space as a break. */
uint64_t os_copy_wrapped_text_chunk(uint64_t destination, uint64_t source,
                                    uint64_t max_length)
{
    const gaddr dst = (gaddr)destination;
    const gaddr src = (gaddr)source;
    gaddr scan = src;
    gaddr last_space = src;
    int32_t index = 0;
    uint64_t result;

    if ((int8_t)GVAR(uint8_t, src) == 0) {
        GVAR(uint8_t, dst) = 0u;
        result = 0u;
    } else {
        for (;;) {
            const uint32_t offset = (uint32_t)index;
            const uint8_t ch = GVAR(uint8_t, scan);
            index = (int32_t)(offset + 1u); /* MIPS ADDIU sign-extends its word result. */
            if (ch == 0x20u)
                last_space = scan;
            GVAR(uint8_t, (gaddr)(dst + offset)) = ch;
            scan = (gaddr)(scan + 1u);

            if (pci_diag_sx32((uint32_t)index) != max_length) {
                if ((int8_t)GVAR(uint8_t, scan) != 0)
                    continue;
                GVAR(uint8_t, (gaddr)(dst + (uint32_t)index)) = 0u;
                result = pci_diag_sx32((uint32_t)(scan - src));
                break;
            }

            const int32_t distance = (int32_t)(uint32_t)(scan - last_space);
            if (distance < index) {
                index = (int32_t)((uint32_t)index - (uint32_t)distance);
                scan = (gaddr)(last_space + 1u);
                result = pci_diag_sx32((uint32_t)(scan - src));
            } else {
                GVAR(uint8_t, (gaddr)(dst + (uint32_t)index - 1u)) = (uint8_t)'-';
                scan = (gaddr)(scan - 1u);
                result = pci_diag_sx32((uint32_t)(scan - src));
            }
            GVAR(uint8_t, (gaddr)(dst + (uint32_t)index)) = 0u;
            break;
        }
    }

    gdl_guest_gpr_out_set(4u, destination);
    gdl_guest_gpr_out_set(5u, source);
    gdl_guest_gpr_out_set(6u, max_length);
    gdl_guest_gpr_out_set(7u, pci_diag_sx32((uint32_t)index));
    return result;
}

typedef struct pci_diag_poll_live {
    uint64_t a[4];
    uint64_t s0;
    uint64_t s1;
    uint64_t s2;
} pci_diag_poll_live;

static uint64_t pci_diag_poll_call(gaddr target, uint64_t entry_r2,
                                   uint32_t return_pc, gaddr frame,
                                   pci_diag_poll_live *live)
{
    gdl_guest_regs regs = { 0 };
    for (unsigned k = 0; k < 4u; ++k)
        regs.a64[k] = live->a[k];
    regs.a64_mask = 15u;
    regs.capture_a64 = 1u;
    regs.use_s0_64 = 1u;
    regs.s0_64 = live->s0;
    regs.use_s1_64 = 1u;
    regs.s1_64 = live->s1;
    regs.use_s2_64 = 1u;
    regs.s2_64 = live->s2;
    gdl_guest_call_at(target, &regs, entry_r2, return_pc, frame);
    for (unsigned k = 0; k < 4u; ++k)
        live->a[k] = regs.a64[k];
    live->s0 = regs.s0_64;
    live->s1 = regs.s1_64;
    live->s2 = regs.s2_64;
    return regs.v0_64;
}

/* 0x800F8304: bounded three-success PCI status poll with timer fallback. */
uint64_t os_pci_status_poll_wait(uint64_t a0, uint64_t a1,
                                 uint64_t a2, uint64_t a3)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    const gaddr frame = gdl_guest_frame(0x20u);
    const uint64_t saved_s0 = gdl_guest_gpr_read64(16u);
    const uint64_t saved_s1 = gdl_guest_gpr_read64(17u);
    const uint64_t saved_s2 = gdl_guest_gpr_read64(18u);
    const uint64_t saved_ra = gdl_guest_gpr_read64(31u);
    GVAR(uint32_t, frame + 0x10u) = (uint32_t)saved_s0;
    GVAR(uint32_t, frame + 0x14u) = (uint32_t)saved_s1;
    GVAR(uint32_t, frame + 0x18u) = (uint32_t)saved_s2;
    GVAR(uint32_t, frame + 0x1Cu) = (uint32_t)saved_ra;

    pci_diag_poll_live live = { { a0, a1, a2, a3 },
        UINT64_C(0x4B0), saved_s1, saved_s2 };
    live.a[0] = 0x26u;
    uint64_t v0 = pci_diag_poll_call(0x800CAF68u,
        gdl_guest_gpr_read64(2u), 0x800F8324u, frame, &live);
    v0 = (uint32_t)v0 & 0x100u;
    if ((uint32_t)v0 != 0u)
        live.s0 = UINT64_C(0x7FFFFFFF);
    live.s0 = pci_diag_sx32((uint32_t)live.s0 - 1u);

    /* BLEZ delay slot clears S1; the loop body then installs its S2 mask. */
    live.s1 = 0u;
    live.s2 = UINT64_C(0x740000);
    while ((int32_t)(uint32_t)live.s0 > 0) {
        v0 = pci_diag_poll_call(0x800DD9B4u, v0, 0x800F834Cu,
                                frame, &live);
        live.a[0] = UINT64_C(0x740000); /* E7DD4 JAL delay slot. */
        v0 = pci_diag_poll_call(0x800E7DD4u, v0, 0x800F8350u,
                                frame, &live);
        v0 = (uint32_t)v0 & (uint32_t)live.s2;
        live.s0 = pci_diag_sx32((uint32_t)live.s0 - 1u); /* beq delay slot */
        if ((uint32_t)v0 == 0u) {
            if ((int32_t)(uint32_t)live.s0 <= 0)
                break;
            continue;
        }
        live.s1 = pci_diag_sx32((uint32_t)live.s1 + 1u);
        v0 = (int32_t)(uint32_t)live.s1 < 3 ? 1u : 0u;
        if ((uint32_t)v0 == 0u)
            break;
        if ((int32_t)(uint32_t)live.s0 <= 0)
            break;
    }

    for (unsigned k = 0; k < 4u; ++k)
        gdl_guest_gpr_out_set(4u + k, live.a[k]);
    gdl_guest_gpr_out_set(16u, pci_diag_sx32(GVAR(uint32_t, frame + 0x10u)));
    gdl_guest_gpr_out_set(17u, pci_diag_sx32(GVAR(uint32_t, frame + 0x14u)));
    gdl_guest_gpr_out_set(18u, pci_diag_sx32(GVAR(uint32_t, frame + 0x18u)));
    gdl_guest_gpr_out_set(31u, pci_diag_sx32(GVAR(uint32_t, frame + 0x1Cu)));
    gdl_guest_frame_release();
    return v0;
}

/* 0x800F8390: resolve a status callback, then dispatch its device context. */
uint64_t os_pci_diag_context_dispatch(uint64_t a0, uint64_t a1,
                                     uint64_t a2, uint64_t a3)
{
    GDL_SAVED_OWN(0x000F0000u); /* raw SW/LW: s0 s1 s2 s3 (saved_width_own.py) */
    const gaddr frame = gdl_guest_frame(0x38u);
    const uint64_t saved_s0 = gdl_guest_gpr_read64(16u);
    const uint64_t saved_s1 = gdl_guest_gpr_read64(17u);
    const uint64_t saved_s2 = gdl_guest_gpr_read64(18u);
    const uint64_t saved_s3 = gdl_guest_gpr_read64(19u);
    const uint64_t saved_ra = gdl_guest_gpr_read64(31u);
    GVAR(uint32_t, frame + 0x2Cu) = (uint32_t)saved_s3;
    GVAR(uint32_t, frame + 0x24u) = (uint32_t)saved_s1;
    GVAR(uint32_t, frame + 0x30u) = (uint32_t)saved_ra;
    GVAR(uint32_t, frame + 0x28u) = (uint32_t)saved_s2;
    GVAR(uint32_t, frame + 0x20u) = (uint32_t)saved_s0;

    pci_diag_poll_live live = { { a0, a1, a2, a3 }, saved_s0, a1, saved_s2 };
    live.a[0] = 0x4Eu;
    uint64_t v0 = pci_diag_poll_call(0x800CAF68u,
        gdl_guest_gpr_read64(2u), 0x800F83B8u, frame, &live);
    live.s0 = v0;
    live.a[0] = live.s0;
    live.s2 = pci_diag_sx32(frame + 0x18u);
    live.a[1] = live.s2;
    v0 = pci_diag_poll_call(0x800CBF90u, v0, 0x800F83C8u,
                            frame, &live);
    live.a[0] = v0;
    if (v0 == 0u) {
        live.s0 = 0u;
        live.a[0] = 0u;
        live.a[1] = live.s2; /* second JAL delay slot */
        v0 = pci_diag_poll_call(0x800CBF90u, v0, 0x800F83E4u,
                                frame, &live);
        live.a[0] = v0;
    }

    if (live.s1 == 0u)
        live.s1 = pci_diag_sx32(0x8014F868u);
    live.a[1] = pci_diag_sx32(GVAR(uint32_t, frame + 0x18u));
    live.a[2] = pci_diag_sx32(0x8014F878u);
    GVAR(uint32_t, frame + 0x10u) = (uint32_t)live.s1;
    const gaddr context = (gaddr)a0;
    live.a[3] = pci_diag_sx32(GVAR(uint32_t, (gaddr)(context + 0x68u)));
    v0 = pci_diag_poll_call(0x80114DB8u, v0, 0x800F840Cu,
                            frame, &live);

    live.a[0] = live.s0;
    live.s0 = pci_diag_sx32((uint32_t)live.s0 + 1u); /* CBFFC JAL delay slot */
    v0 = pci_diag_poll_call(0x800CBFFCu, v0, 0x800F8418u,
                            frame, &live);
    live.a[0] = 0x4Eu;
    live.a[1] = live.s0; /* CB050 JAL delay slot */
    v0 = pci_diag_poll_call(0x800CB050u, v0, 0x800F8424u,
                            frame, &live);

    for (unsigned k = 0; k < 4u; ++k)
        gdl_guest_gpr_out_set(4u + k, live.a[k]);
    gdl_guest_gpr_out_set(16u, pci_diag_sx32(GVAR(uint32_t, frame + 0x20u)));
    gdl_guest_gpr_out_set(17u, pci_diag_sx32(GVAR(uint32_t, frame + 0x24u)));
    gdl_guest_gpr_out_set(18u, pci_diag_sx32(GVAR(uint32_t, frame + 0x28u)));
    gdl_guest_gpr_out_set(19u, pci_diag_sx32(GVAR(uint32_t, frame + 0x2Cu)));
    gdl_guest_gpr_out_set(31u, pci_diag_sx32(GVAR(uint32_t, frame + 0x30u)));
    gdl_guest_frame_release();
    return v0;
}

/* 0x800F8444: render one PCI state and, when bounded, its mapped region list. */
uint64_t FUN_800f8444(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3)
{
    GDL_SAVED_OWN(0x40FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 fp (saved_width_own.py) */
    static const uint32_t saved_regs[] = { 16u, 17u, 18u, 19u, 20u,
                                            21u, 22u, 23u, 30u, 31u };
    static const uint32_t saved_offsets[] = { 0x68u, 0x6Cu, 0x70u, 0x74u,
                                               0x78u, 0x7Cu, 0x80u, 0x84u,
                                               0x88u, 0x8Cu };
    const gaddr frame = gdl_guest_frame(0x90u);
    const gaddr state = (gaddr)a0;
    uint64_t saved[10];
    for (unsigned i = 0; i < 10u; ++i) {
        saved[i] = gdl_guest_gpr_read64(saved_regs[i]);
        GVAR(uint32_t, frame + saved_offsets[i]) = (uint32_t)saved[i];
    }

    pci_diag_poll_live live = { { a0, a1, a2, a3 }, saved[0], saved[1], a2 };
    uint64_t r2 = gdl_guest_gpr_read64(2u);
    const uint32_t event = GVAR(uint32_t, state + 0x64u);
    if ((int32_t)event < 0) {
        r2 = pci_diag_sx32((uint32_t)-42);
        if (event != (uint32_t)-42) {
            GVAR(uint32_t, state + 0x64u) = 0u;
            GVAR(uint32_t, state + 0x68u) = 0u;
            GVAR(uint32_t, state + 0x54u) = 0u;
            GVAR(uint32_t, state + 0x60u) = 0u;
            GVAR(uint32_t, state) = 0u;
            goto epilogue;
        }
    }

    live.a[0] = pci_diag_sx32(event);
    r2 = pci_diag_sx32((uint32_t)live.a[0] - 39u);
    const uint64_t event_delta = r2;
    r2 = event_delta < 22u ? 1u : 0u;
    if (r2 != 0u) {
        live.a[1] = 1u;
        r2 = pci_diag_poll_call(0x800CB1F0u, r2, 0x800F84C0u,
                                frame, &live);
        GVAR(uint32_t, state + 0x64u) = 0u;
    }

    r2 = pci_diag_sx32(GVAR(uint32_t, state));
    if ((uint32_t)r2 == 0u) {
        r2 = pci_diag_sx32(GVAR(uint32_t, state + 0x68u));
        if ((uint32_t)r2 == 0u) {
            r2 = pci_diag_sx32(GVAR(uint32_t, state + 0x54u));
            if ((uint32_t)r2 == 0u) {
                GVAR(uint32_t, state + 0x64u) = 0u;
                goto epilogue;
            }
        }
    }

    live.a[0] = a0;
    live.a[1] = pci_diag_sx32(GVAR(uint32_t, state));
    r2 = pci_diag_poll_call(0x800F8390u, r2, 0x800F84FCu,
                            frame, &live);
    live.s1 = live.s2;
    r2 = pci_diag_poll_call(0x800DE48Cu, r2, 0x800F8508u,
                            frame, &live);
    live.s2 = pci_diag_sx32((uint32_t)live.s1 + 3u);

    live.a[1] = pci_diag_sx32(GVAR(uint32_t, state));
    r2 = (int64_t)live.s1 < (int64_t)live.s2 ? 1u : 0u;
    if ((uint32_t)live.a[1] == 0u) {
        live.a[1] = live.s1;
        live.s1 = pci_diag_sx32((uint32_t)live.s1 + 1u);
        live.a[0] = UINT64_MAX;
        live.a[2] = pci_diag_sx32(0x8014F868u);
        live.a[3] = 0u;
        r2 = pci_diag_poll_call(0x800DF8A8u, r2, 0x800F8580u,
                                frame, &live);
    } else if ((uint32_t)r2 != 0u) {
        uint64_t s4;
        live.s0 = pci_diag_sx32((uint32_t)live.a[1]);
        for (;;) {
            live.a[0] = pci_diag_sx32(frame + 0x10u);
            live.a[1] = live.s0;
            live.a[2] = pci_diag_sx32(GVAR(uint32_t, 0x8021D324u) - 1u);
            r2 = pci_diag_poll_call(0x800F8284u, r2, 0x800F8534u,
                                    frame, &live);
            s4 = r2;
            live.a[0] = UINT64_MAX;
            live.a[1] = live.s1;
            live.a[2] = pci_diag_sx32(frame + 0x10u);
            live.a[3] = 0u;
            r2 = pci_diag_poll_call(0x800DF8A8u, r2, 0x800F854Cu,
                                    frame, &live);
            live.s1 = pci_diag_sx32((uint32_t)live.s1 + 1u);
            const int more = (int64_t)live.s1 < (int64_t)live.s2;
            live.s0 = pci_diag_sx32((uint32_t)live.s0 + (uint32_t)s4);
            r2 = more ? 1u : 0u;
            if (!more)
                break;
        }
        live.a[1] = live.s1;
    }

    live.a[1] = live.s1;
    live.a[2] = pci_diag_sx32(0x8014F888u);
    live.a[3] = 0u;
    live.s1 = pci_diag_sx32((uint32_t)live.s1 + 1u);
    uint64_t s3 = live.a[3];
    uint64_t s4 = live.a[3];
    uint64_t s6 = 32u;
    live.s0 = pci_diag_sx32(0x8014F8B0u);

    uint32_t coordinate = GVAR(uint32_t, 0x8021D324u) - 24u;
    uint32_t coordinate_sign = coordinate >> 31;
    coordinate += coordinate_sign;
    live.a[0] = pci_diag_sx32((uint32_t)((int32_t)coordinate >> 1));
    r2 = coordinate_sign;
    r2 = pci_diag_poll_call(0x800DF8A8u, r2, 0x800F85BCu,
                            frame, &live);
    live.a[0] = pci_diag_sx32(GVAR(uint32_t, state + 0x68u));
    live.a[1] = 8u;
    live.a[2] = 0u;
    live.a[3] = live.a[2];
    r2 = pci_diag_poll_call(0x800DF794u, r2, 0x800F85D0u,
                            frame, &live);
    live.a[0] = pci_diag_sx32(0x8014F88Cu);
    live.a[1] = 0u;
    r2 = pci_diag_poll_call(0x800DF4D4u, r2, 0x800F85E0u,
                            frame, &live);
    live.a[0] = pci_diag_sx32(GVAR(uint32_t, state + 0x54u));
    live.a[1] = 8u;
    live.a[2] = 0u;
    live.a[3] = 0u;
    r2 = pci_diag_poll_call(0x800DF794u, r2, 0x800F85F4u,
                            frame, &live);

    live.a[1] = live.s1;
    live.a[2] = pci_diag_sx32(0x8014F894u);
    live.a[3] = 0u;
    coordinate = GVAR(uint32_t, 0x8021D324u) - 27u;
    coordinate_sign = coordinate >> 31;
    coordinate += coordinate_sign;
    live.s1 = pci_diag_sx32((uint32_t)live.s1 + 1u);
    live.a[0] = pci_diag_sx32((uint32_t)((int32_t)coordinate >> 1));
    r2 = coordinate_sign;
    r2 = pci_diag_poll_call(0x800DF8A8u, r2, 0x800F8620u,
                            frame, &live);
    live.a[0] = pci_diag_sx32(GVAR(uint32_t, state + 0x6Cu));
    live.a[1] = 8u;
    live.a[2] = 0u;
    live.a[3] = 0u;
    r2 = pci_diag_poll_call(0x800DF794u, r2, 0x800F8634u,
                            frame, &live);
    live.a[0] = pci_diag_sx32(0x8014F898u);
    live.a[1] = 0u;
    r2 = pci_diag_poll_call(0x800DF4D4u, r2, 0x800F8644u,
                            frame, &live);
    live.a[0] = pci_diag_sx32(GVAR(uint32_t, state + 0xF0u));
    live.a[1] = 8u;
    live.a[2] = 0u;
    live.a[3] = 0u;
    r2 = pci_diag_poll_call(0x800DF794u, r2, 0x800F8658u,
                            frame, &live);
    live.a[1] = live.s1;
    live.a[2] = pci_diag_sx32(0x8014F8A4u);
    live.a[3] = 0u;
    coordinate = GVAR(uint32_t, 0x8021D324u) - 17u;
    coordinate_sign = coordinate >> 31;
    coordinate += coordinate_sign;
    live.a[0] = pci_diag_sx32((uint32_t)((int32_t)coordinate >> 1));
    r2 = coordinate_sign;
    r2 = pci_diag_poll_call(0x800DF8A8u, r2, 0x800F8680u,
                            frame, &live);
    live.a[0] = pci_diag_sx32(GVAR(uint32_t, state + 0xF4u));
    live.a[1] = 8u;
    live.a[2] = 0u;
    live.a[3] = 0u;
    r2 = pci_diag_poll_call(0x800DF794u, r2, 0x800F8694u,
                            frame, &live);

    live.s2 = pci_diag_sx32((uint32_t)state + 0x70u);
    live.s0 = pci_diag_sx32(0x8014F8B0u);
    for (unsigned index = 0; index < 32u; ++index) {
        r2 = s4 & 3u;
        if ((uint32_t)r2 != 0u) {
            s3 = pci_diag_sx32((uint32_t)s3 + 12u);
        } else {
            live.s1 = pci_diag_sx32((uint32_t)live.s1 + 1u);
            s3 = 1u;
        }
        live.a[0] = s3;
        live.a[1] = live.s1;
        live.a[2] = pci_diag_sx32(GVAR(uint32_t, (gaddr)live.s0));
        live.a[3] = 0u;
        live.s0 = pci_diag_sx32((uint32_t)live.s0 + 4u);
        s4 = pci_diag_sx32((uint32_t)s4 + 1u);
        r2 = pci_diag_poll_call(0x800DF8A8u, r2, 0x800F86D0u,
                                frame, &live);
        live.a[0] = pci_diag_sx32(GVAR(uint32_t, (gaddr)live.s2));
        live.s2 = pci_diag_sx32((uint32_t)live.s2 + 4u);
        live.a[1] = 8u;
        live.a[2] = 0u;
        live.a[3] = live.a[2];
        r2 = pci_diag_poll_call(0x800DF794u, r2, 0x800F86E8u,
                                frame, &live);
        if (s4 >= s6) {
            r2 = 0u;
            break;
        }
    }
    live.s1 = pci_diag_sx32((uint32_t)live.s1 + 1u);

    live.a[0] = pci_diag_sx32(GVAR(uint32_t, state + 0x54u));
    s3 = 0u;
    s6 = (uint32_t)live.a[0] & 3u;
    s4 = live.s1;
    if (s6 == 0u) {
        live.s2 = pci_diag_sx32(GVAR(uint32_t, state + 0x60u));
        if (live.s2 != 0u) {
            live.s0 = live.a[0];
            uint64_t end = pci_diag_sx32(GVAR(uint32_t, state + 0x5Cu));
            r2 = (uint64_t)end < (uint64_t)live.s0 ? 1u : 0u;
            if ((uint32_t)r2 != 0u) {
                uint64_t begin = pci_diag_sx32(GVAR(uint32_t, state + 0x58u));
                r2 = (uint64_t)live.s0 < (uint64_t)begin ? 1u : 0u;
                if ((uint32_t)r2 != 0u) {
                    const uint64_t fp = pci_diag_sx32(0x80150000u);
                    const uint64_t s7 = pci_diag_sx32(0x80150000u);
                    for (;;) {
                        uint64_t limit = pci_diag_sx32(GVAR(uint32_t, 0x8021D31Cu));
                        live.s1 = pci_diag_sx32((uint32_t)live.s1 + 1u);
                        limit = pci_diag_sx32((uint32_t)limit - 1u);
                        r2 = (int64_t)live.s1 < (int64_t)limit ? 1u : 0u;
                        if ((uint32_t)r2 != 0u) {
                            live.a[0] = s3;
                            live.a[1] = live.s1;
                            live.a[2] = pci_diag_sx32((uint32_t)fp - 1616u);
                            live.a[3] = 0u;
                            r2 = pci_diag_poll_call(0x800DF8A8u, r2, 0x800F8768u,
                                                    frame, &live);
                            live.a[0] = live.s0;
                            live.a[1] = 8u;
                            live.a[2] = 0u;
                            live.a[3] = 0u;
                            r2 = pci_diag_poll_call(0x800DF794u, r2, 0x800F877Cu,
                                                    frame, &live);
                            live.a[0] = pci_diag_sx32((uint32_t)s7 - 1612u);
                            live.a[1] = 0u;
                            r2 = pci_diag_poll_call(0x800DF4D4u, r2, 0x800F8788u,
                                                    frame, &live);
                            live.a[0] = pci_diag_sx32(GVAR(uint32_t, (gaddr)live.s2));
                            live.a[1] = 8u;
                            live.a[2] = 0u;
                            live.a[3] = 0u;
                            r2 = pci_diag_poll_call(0x800DF794u, r2, 0x800F879Cu,
                                                    frame, &live);
                            live.s0 = pci_diag_sx32((uint32_t)live.s0 + 4u);
                            live.s2 = pci_diag_sx32((uint32_t)live.s2 + 4u);
                        } else {
                            uint64_t x = pci_diag_sx32(GVAR(uint32_t, 0x8021D324u));
                            s3 = pci_diag_sx32((uint32_t)s3 + 20u);
                            x = pci_diag_sx32((uint32_t)x - 20u);
                            r2 = (int64_t)s3 < (int64_t)x ? 1u : 0u;
                            live.s1 = s4;
                            if ((uint32_t)r2 == 0u)
                                break;
                            live.s0 = pci_diag_sx32((uint32_t)live.s0 + 4u);
                            live.s2 = pci_diag_sx32((uint32_t)live.s2 + 4u);
                        }
                        if (live.s2 == 0u)
                            break;
                        end = pci_diag_sx32(GVAR(uint32_t, state + 0x5Cu));
                        r2 = (uint64_t)end < (uint64_t)live.s0 ? 1u : 0u;
                        if ((uint32_t)r2 == 0u)
                            break;
                        begin = pci_diag_sx32(GVAR(uint32_t, state + 0x58u));
                        r2 = (uint64_t)live.s0 < (uint64_t)begin ? 1u : 0u;
                        if ((uint32_t)r2 == 0u)
                            break;
                    }
                }
            }
        }
    }

    live.a[0] = UINT64_MAX;
    live.a[2] = pci_diag_sx32(0x8014F9B8u);
    live.a[1] = pci_diag_sx32(GVAR(uint32_t, 0x8021D31Cu));
    live.a[3] = 0x8800u;
    live.a[1] = pci_diag_sx32((uint32_t)live.a[1] + (uint32_t)live.a[0]);
    r2 = pci_diag_sx32(0x80220000u); /* raw LUI V0 at 0x800F87E8 */
    r2 = pci_diag_poll_call(0x800DF8A8u, r2, 0x800F87FCu,
                            frame, &live);
    live.a[0] = UINT64_MAX;
    r2 = pci_diag_poll_call(0x800DCFCCu, r2, 0x800F8804u,
                            frame, &live);
    r2 = pci_diag_poll_call(0x800F8304u, r2, 0x800F880Cu,
                            frame, &live);
    live.a[0] = 0u;
    r2 = pci_diag_poll_call(0x800DCFCCu, r2, 0x800F8814u,
                            frame, &live);
    r2 = pci_diag_poll_call(0x800DE48Cu, r2, 0x800F881Cu,
                            frame, &live);
    GVAR(uint32_t, state) = 0u;
    GVAR(uint32_t, state + 0x68u) = 0u;
    GVAR(uint32_t, state + 0x54u) = 0u;
    GVAR(uint32_t, state + 0x60u) = 0u;

epilogue:
    for (unsigned k = 0; k < 4u; ++k)
        gdl_guest_gpr_out_set(4u + k, live.a[k]);
    for (unsigned i = 0; i < 10u; ++i)
        gdl_guest_gpr_out_set(saved_regs[i],
            pci_diag_sx32(GVAR(uint32_t, frame + saved_offsets[i])));
    gdl_guest_frame_release();
    return r2;
}

/* 0x800F885C: evaluate PCI status and dispatch the active device state. */
uint64_t os_pci_irq_state_dispatch(uint64_t a0, uint64_t a1,
                                   uint64_t a2, uint64_t a3)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    const gaddr frame = gdl_guest_frame(0x18u);
    const gaddr state = 0x80000404u;
    const uint64_t saved_s0 = gdl_guest_gpr_read64(16u);
    const uint64_t saved_ra = gdl_guest_gpr_read64(31u);
    GVAR(uint32_t, frame + 0x10u) = (uint32_t)saved_s0;
    GVAR(uint32_t, frame + 0x14u) = (uint32_t)saved_ra;

    pci_diag_poll_live live = { { a0, a1, a2, a3 },
        pci_diag_sx32(state), gdl_guest_gpr_read64(17u),
        gdl_guest_gpr_read64(18u) };
    live.a[3] = pci_diag_sx32(0x80000000u); /* entry LUI A3,0x8000 */
    live.a[0] = pci_diag_sx32(GVAR(uint32_t, state + 0x54u));
    live.a[1] = pci_diag_sx32(GVAR(uint32_t, state + 0x64u));
    GVAR(uint32_t, state + 0x5Cu) = 0x80289A50u;
    GVAR(uint32_t, state + 0x58u) = GVAR(uint32_t, 0x80000024u);
    GVAR(uint32_t, state + 0x60u) = (uint32_t)live.a[0];

    uint64_t v0 = pci_diag_sx32(0x80289A50u);
    uint32_t status = 0u;
    uint16_t mmio_status = 0u;
    int render = 0;
    if ((int32_t)(uint32_t)live.a[1] > 0) {
        /* The store at 0x800F8894 is the BGTZ delay slot. */
        render = 1;
    } else {
        const uint32_t active = GVAR(uint32_t, state);
        v0 = pci_diag_sx32(active);
        if (active != 0u) {
            render = 1; /* BNE delay slot leaves A0 = S0. */
        } else {
            live.a[2] = pci_diag_sx32(GVAR(uint32_t, 0x8021D290u));
            status = (uint32_t)live.a[2];
            uint32_t zero_status = (status & 0x80u) == 0u ? 1u : 0u;
            mmio_status = gdl_hw_read16(0xA4A00008u);
            const uint64_t inverse_a1 = ~live.a[1];
            const uint32_t mmio_ready = ((uint16_t)~mmio_status) & 1u;
            if (mmio_ready != 0u && inverse_a1 == 0u)
                zero_status = 1u; /* MOVZ A0,V0,V1 */
            if (inverse_a1 != 0u)
                zero_status = 0u; /* MOVN A0,ZERO,V0 */
            live.a[0] = zero_status;

            if (zero_status != 0u) {
                GVAR(uint32_t, state + 0x64u) = 39u;
                GVAR(uint32_t, state) = 0x8014F9D4u;
                v0 = pci_diag_sx32(0x8014F9D4u);
                render = 1;
            } else {
                v0 = status & 0x4000u;
                if (v0 != 0u && live.a[1] == UINT64_MAX) {
                    live.a[0] = live.s0;
                    live.a[1] = pci_diag_sx32(0x8014F9D4u);
                    v0 = pci_diag_poll_call(0x800F8390u, v0, 0x800F8908u,
                                            frame, &live);
                    live.a[0] = 39u;
                    live.a[1] = 1u;
                    v0 = pci_diag_poll_call(0x800CB1F0u, v0, 0x800F8914u,
                                            frame, &live);
                }
                /* Both branch-likely exits converge on the 0x800F891C clears. */
                GVAR(uint32_t, state + 0x64u) = 0u;
                GVAR(uint32_t, state) = 0u;
                GVAR(uint32_t, state + 0x68u) = 0u;
                GVAR(uint32_t, state + 0x54u) = 0u;
                GVAR(uint32_t, state + 0x60u) = 0u;
            }
        }
    }

    if (render) {
        live.a[0] = live.s0;
        live.a[1] = 61u;
        live.a[2] = 1u;
        v0 = pci_diag_poll_call(0x800F8444u, v0, 0x800F8950u,
                                frame, &live);
    }
    v0 = pci_diag_poll_call(0x800C88F0u, v0, 0x800F8958u,
                            frame, &live);
    for (unsigned k = 0; k < 4u; ++k)
        gdl_guest_gpr_out_set(4u + k, live.a[k]);
    gdl_guest_gpr_out_set(16u, pci_diag_sx32(GVAR(uint32_t, frame + 0x10u)));
    gdl_guest_gpr_out_set(31u, pci_diag_sx32(GVAR(uint32_t, frame + 0x14u)));
    gdl_guest_frame_release();
    return v0;
}

