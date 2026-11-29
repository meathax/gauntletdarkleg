#include "pci.h"
#include "engine/gdl_engine.h"

typedef struct irq_live_args {
    uint64_t a[4];
    uint64_t s0;
    uint64_t saved_s0;
    uint64_t s1;
} irq_live_args;

static uint64_t irq_sx32(uint32_t value)
{
    return (uint64_t)(int64_t)(int32_t)value;
}

static void irq_publish_args(const irq_live_args *live)
{
    for (unsigned k = 0; k < 4; ++k)
        gdl_guest_gpr_out_set(4u + k, live->a[k]);
    gdl_guest_gpr_out_set(16u, irq_sx32((uint32_t)live->saved_s0));
}

static uint64_t irq_call_at(gaddr target, uint64_t entry_r2,
                            uint32_t return_pc, gaddr frame,
                            irq_live_args *live, int capture_args)
{
    gdl_guest_regs regs = { 0 };
    for (unsigned k = 0; k < 4; ++k)
        regs.a64[k] = live->a[k];
    regs.a64_mask = 15u;
    regs.capture_a64 = capture_args != 0;
    regs.use_s0_64 = 1u;
    regs.s0_64 = live->s0;
    regs.use_s1_64 = 1u;
    regs.s1_64 = live->s1;
    gdl_guest_call_at(target, &regs, entry_r2, return_pc, frame);
    if (capture_args) {
        for (unsigned k = 0; k < 4; ++k)
            live->a[k] = regs.a64[k];
    }
    live->s0 = regs.s0_64;
    live->s1 = regs.s1_64;
    return regs.v0_64;
}

static uint64_t irq_call_common(uint64_t entry_r2, uint32_t return_pc,
                                gaddr frame, irq_live_args *live,
                                uint64_t arg0)
{
    live->a[0] = arg0;
    const uint64_t result = irq_call_at(0x800F7B68u, entry_r2, return_pc,
                                        frame, live, 0);
    /* The JAL delay slot leaves the raw common-handler argument in A0. */
    return result;
}

static void irq_init_live(irq_live_args *live, uint64_t a0, uint64_t a1,
                          uint64_t a2, uint64_t a3)
{
    live->a[0] = a0;
    live->a[1] = a1;
    live->a[2] = a2;
    live->a[3] = a3;
    live->saved_s0 = gdl_guest_gpr_read64(16u);
    live->s0 = live->saved_s0;
    live->s1 = gdl_guest_gpr_read64(17u);
}

/* 0x800F7B68: clear one PCI controller source bit for each pending group. */
uint64_t os_irq_service_groups(uint64_t pending, uint64_t a1,
                               uint64_t a2, uint64_t a3)
{
    (void)a1;
    (void)a2;
    (void)a3;
    for (unsigned bit = 0; bit < 16u; ++bit) {
        if (!(pending & (UINT64_C(1) << bit)))
            continue;
        const uint32_t address = 0xBFA00088u + (bit >= 8u ? 4u : 0u);
        const uint32_t mask = UINT32_C(1) << (bit + 3u);
        const uint32_t status = gdl_hw_read32(address);
        gdl_hw_write32(address, status & ~mask);
    }
    return 0u;
}

/* 0x800F7BF4: service the eight callback sources in BFA00090 status. */
uint64_t os_irq_service_pci_status90(uint64_t a0, uint64_t a1,
                                     uint64_t a2, uint64_t a3)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    static const uint32_t bits[8] = {
        0x00000001u, 0x00000002u, 0x00000004u, 0x00000008u,
        0x00000010u, 0x00000080u, 0x00004000u, 0x00008000u
    };
    static const uint32_t callback_slots[8] = {
        0x8021D378u, 0x8021D3A8u, 0x8021D37Cu, 0x8021D3A0u,
        0x8021D374u, 0x8021D390u, 0x8021D3B4u, 0x8021D3C4u
    };
    static const uint32_t clear_masks[8] = {
        0xFFFFFFFEu, 0xFFFFFFFDu, 0xFFFFFFFBu, 0xFFFFFFF7u,
        0xFFFFFFEFu, 0xFFFFFF7Fu, 0xFFFFBFFFu, 0xFFFF7FFFu
    };
    static const uint32_t return_pcs[8] = {
        0x800F7C2Cu, 0x800F7C4Cu, 0x800F7C6Cu, 0x800F7C8Cu,
        0x800F7CACu, 0x800F7CCCu, 0x800F7CECu, 0x800F7D10u
    };
    static const uint64_t entry_r2[8] = {
        UINT64_C(0xFFFFFFFFFFFFFFFE), UINT64_C(0xFFFFFFFFFFFFFFFD),
        UINT64_C(0xFFFFFFFFFFFFFFFB), UINT64_C(0xFFFFFFFFFFFFFFF7),
        UINT64_C(0xFFFFFFFFFFFFFFEF), UINT64_C(0xFFFFFFFFFFFFFF7F),
        UINT64_C(0xFFFFFFFFFFFFBFFF), UINT64_C(0xFFFFFFFFFFFF7FFF)
    };
    const gaddr frame = gdl_guest_frame(0x18u);
    uint32_t pending = gdl_hw_read32(0xBFA00090u);
    irq_live_args live;
    irq_init_live(&live, a0, a1, a2, a3);
    live.s0 = irq_sx32(pending);

    for (unsigned k = 0; k < 8; ++k) {
        if (!(pending & bits[k]))
            continue;
        /* Read each slot at its raw point: earlier callbacks may replace it. */
        const gaddr callback = GVAR(uint32_t, callback_slots[k]);
        if (callback) {
            pending &= clear_masks[k]; /* jalr delay slot */
            live.s0 = irq_sx32(pending);
            (void)irq_call_at(callback, entry_r2[k], return_pcs[k], frame,
                              &live, 1);
            pending = (uint32_t)live.s0;
        }
    }

    const uint32_t residual = pending & 0xFFFFu;
    uint64_t result = residual;
    if (residual)
        result = irq_call_common((uint64_t)residual, 0x800F7D24u, frame,
                                 &live, irq_sx32(pending));

    irq_publish_args(&live);
    gdl_guest_frame_release();
    return result;
}

/* 0x800F7DC4: service BFA00094 bit 0x0400, then residual low groups. */
uint64_t os_irq_service_pci_status94_0400(uint64_t a0, uint64_t a1,
                                          uint64_t a2, uint64_t a3)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    const gaddr frame = gdl_guest_frame(0x18u);
    uint32_t pending = gdl_hw_read32(0xBFA00094u);
    irq_live_args live;
    irq_init_live(&live, a0, a1, a2, a3);
    live.s0 = irq_sx32(pending);

    if (pending & 0x00000400u) {
        const gaddr callback = GVAR(uint32_t, 0x8021D38Cu);
        if (callback) {
            pending &= 0xFFFFFBFFu; /* jalr delay slot; raw r2 = -1025 */
            live.s0 = irq_sx32(pending);
            (void)irq_call_at(callback, UINT64_C(0xFFFFFFFFFFFFFBFF),
                              0x800F7DFCu, frame, &live, 1);
            pending = (uint32_t)live.s0;
        }
    }

    const uint32_t residual = pending & 0xFFFFu;
    uint64_t result = residual;
    if (residual)
        result = irq_call_common((uint64_t)residual, 0x800F7E10u, frame,
                                 &live, irq_sx32(pending));

    irq_publish_args(&live);
    gdl_guest_frame_release();
    return result;
}

/* 0x800F7E20: service BFA00094 bit 0x08000000 and high residual groups. */
uint64_t os_irq_service_pci_status94_08000000(uint64_t a0, uint64_t a1,
                                              uint64_t a2, uint64_t a3)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    const gaddr frame = gdl_guest_frame(0x18u);
    uint32_t pending = gdl_hw_read32(0xBFA00094u);
    irq_live_args live;
    irq_init_live(&live, a0, a1, a2, a3);
    live.s0 = irq_sx32(pending);

    if (pending & 0x08000000u) {
        const gaddr callback = GVAR(uint32_t, 0x8021D360u);
        if (callback) {
            pending &= 0xF7FFFFFFu; /* jalr delay slot */
            live.s0 = irq_sx32(pending);
            (void)irq_call_at(callback, UINT64_C(0xFFFFFFFFF7FFFFFF),
                              0x800F7E60u, frame, &live, 1);
            pending = (uint32_t)live.s0;
        }
    }

    const uint32_t residual = pending & 0xFFFF0000u;
    const uint64_t raw_r2 = irq_sx32(residual);
    uint64_t result = raw_r2;
    if (residual)
        result = irq_call_common(raw_r2, 0x800F7E78u, frame, &live,
                                 (uint64_t)(pending >> 16));

    irq_publish_args(&live);
    gdl_guest_frame_release();
    return result;
}

/* 0x800F7E88: service BFA00098 bits 0x0100/0x1000. */
uint64_t os_irq_service_pci_status98(uint64_t a0, uint64_t a1,
                                     uint64_t a2, uint64_t a3)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    static const uint32_t bits[2] = { 0x00000100u, 0x00001000u };
    static const uint32_t slots[2] = { 0x8021D3B8u, 0x8021D394u };
    static const uint32_t masks[2] = { 0xFFFFFEFFu, 0xFFFFEFFFu };
    static const uint32_t pcs[2] = { 0x800F7EC0u, 0x800F7EE0u };
    static const uint64_t entry_r2[2] = {
        UINT64_C(0xFFFFFFFFFFFFFEFF), UINT64_C(0xFFFFFFFFFFFFEFFF)
    };
    const gaddr frame = gdl_guest_frame(0x18u);
    uint32_t pending = gdl_hw_read32(0xBFA00098u);
    irq_live_args live;
    irq_init_live(&live, a0, a1, a2, a3);
    live.s0 = irq_sx32(pending);

    for (unsigned k = 0; k < 2; ++k) {
        if (!(pending & bits[k]))
            continue;
        const gaddr callback = GVAR(uint32_t, slots[k]);
        if (callback) {
            pending &= masks[k];
            live.s0 = irq_sx32(pending);
            (void)irq_call_at(callback, entry_r2[k], pcs[k], frame,
                              &live, 1);
            pending = (uint32_t)live.s0;
        }
    }

    const uint32_t residual = pending & 0xFFFFu;
    uint64_t result = residual;
    if (residual)
        result = irq_call_common((uint64_t)residual, 0x800F7EF4u, frame,
                                 &live, irq_sx32(pending));

    irq_publish_args(&live);
    gdl_guest_frame_release();
    return result;
}

/* 0x800F8078: service the six byte-status sources at A4202000. */
uint64_t os_irq_service_a4202000(uint64_t a0, uint64_t a1,
                                 uint64_t a2, uint64_t a3)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    static const uint8_t bits[6] = { 0x01u, 0x02u, 0x04u, 0x08u, 0x10u, 0x20u };
    static const uint32_t slots[6] = {
        0x8021D384u, 0x8021D3BCu, 0x8021D388u,
        0x8021D3C0u, 0x8021D398u, 0x8021D3ACu
    };
    static const uint32_t pcs[6] = {
        0x800F80B0u, 0x800F80E8u, 0x800F8120u,
        0x800F8158u, 0x800F8190u, 0x800F81C8u
    };
    static const uint32_t clear_masks[6] = {
        0xFEu, 0xFDu, 0xFBu, 0xF7u, 0xEFu, 0xDFu
    };
    const gaddr frame = gdl_guest_frame(0x18u);
    uint32_t status = gdl_hw_read8(0xA4202000u);
    irq_live_args live;
    irq_init_live(&live, a0, a1, a2, a3);
    live.s0 = status;
    uint64_t result = UINT64_C(0xFFFFFFFF80220000); /* final branch delay LUI when bit 0x20 is absent */

    for (unsigned k = 0; k < 6; ++k) {
        if (!(status & bits[k])) {
            if (k == 5u)
                result = UINT64_C(0xFFFFFFFF80220000);
            continue;
        }
        const gaddr callback = GVAR(uint32_t, slots[k]);
        if (callback) {
            result = irq_call_at(callback, irq_sx32(callback), pcs[k],
                                 frame, &live, 1);
            status = (uint8_t)live.s0;
        } else {
            uint8_t latch = gdl_hw_read8(0xA4201000u);
            latch &= (uint8_t)clear_masks[k];
            gdl_hw_write8(0xA4201000u, latch);
            result = latch;
        }
    }

    irq_publish_args(&live);
    gdl_guest_frame_release();
    return result;
}
