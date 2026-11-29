#include "pci.h"
#include "engine/gdl_engine.h"

/* 0x800F7514. Search an inclusive slot range, accepting FFFF as any device. */
uint64_t pci_find_range(uint64_t vendor, uint64_t device, int64_t first, int64_t last)
{
    GDL_SAVED_OWN(0x001F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 (saved_width_own.py) */
    (void)gdl_guest_frame(0x28u);
    uint64_t result = UINT64_MAX;
    for (int64_t slot = first; slot <= last; slot = (int32_t)((uint32_t)slot + 1u)) {
        gdl_guest_regs regs = {0};
        regs.a64_mask = 1;
        regs.a64[0] = (uint64_t)slot;
        regs.a[0] = (uint32_t)slot;
        gdl_guest_call(0x800F74D8u, &regs);
        uint64_t identity = regs.v0_64;
        if ((identity & 0xFFFFu) == vendor &&
            (device == 0xFFFFu || (uint32_t)identity >> 16 == device)) {
            result = (uint64_t)slot;
            break;
        }
    }
    gdl_guest_frame_release();
    return result;
}

/* 0x800F75B0. Find the first vendor match in the device's normal PCI slots. */
uint64_t pci_find_any_device_range(uint64_t vendor, uint64_t a1, uint64_t a2, uint64_t a3)
{
    (void)a1; (void)a2; (void)a3;
    (void)gdl_guest_frame(0x18u);
    uint64_t result = pci_find_range(vendor, 0xFFFFu, 1, 5);
    gdl_guest_frame_release();
    return result;
}

/* 0x800F7814. Locate the fixed 3dfx vendor in PCI slots 1 through 5. */
uint64_t pci_find_vendor_121a(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3)
{
    (void)a0; (void)a1; (void)a2; (void)a3;
    (void)gdl_guest_frame(0x18u);
    gdl_guest_regs regs = {0};
    regs.a64_mask = 1u;
    regs.a[0] = 0x121Au;
    regs.a64[0] = 0x121Au;
    gdl_guest_call(0x800F75B0u, &regs);
    gdl_guest_frame_release();
    return regs.v0_64;
}

/* 0x800F7830. Select the A800/A900 aperture base from the boolean selector. */
uint64_t pci_select_aperture_base(uint64_t selector, uint64_t a1, uint64_t a2, uint64_t a3)
{
    (void)a1; (void)a2; (void)a3;
    const uint32_t base = selector ? 0xA9000000u : 0xA8000000u;
    return (uint64_t)(int64_t)(int32_t)base;
}

/* 0x800F7840. Return the no-device result. */
uint64_t pci_no_device_value(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3)
{
    (void)a0; (void)a1; (void)a2; (void)a3;
    return 0; /* no PCI device */
}

/* 0x800F7848. Return the address of the fixed PCI data table. */
uint64_t pci_8014f570_address(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3)
{
    (void)a0; (void)a1; (void)a2; (void)a3;
    return (uint64_t)(int64_t)(int32_t)0x8014F570u;
}

/* 0x800F7740. Probe a BAR and configure its allocated PCI aperture. */
uint64_t pci_configure_bar(uint64_t vendor, uint64_t device, uint64_t a2,
                           uint64_t slot_output, uint64_t ordinal, uint64_t config_reg)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    (void)a2;
    (void)gdl_guest_frame(0x20u);
    gdl_guest_regs find = {0};
    find.a64_mask = 0xFu;
    find.a[0] = (uint32_t)vendor; find.a64[0] = vendor;
    find.a[1] = (uint32_t)device; find.a64[1] = device;
    find.a[2] = (uint32_t)slot_output; find.a64[2] = slot_output;
    find.a[3] = (uint32_t)ordinal; find.a64[3] = (uint64_t)(int64_t)(int32_t)(uint32_t)ordinal;
    gdl_guest_call(0x800F76B0u, &find);

    uint64_t result = 0;
    if (find.v0_64 != 0) {
        const uint64_t slot = (uint64_t)(int64_t)(int32_t)GVAR(uint32_t, (gaddr)slot_output);
        const uint32_t reg_word = (uint32_t)config_reg + 4u;
        const uint64_t reg = (uint64_t)(int64_t)(int32_t)reg_word;
        gdl_guest_regs write_probe = {0};
        write_probe.a64_mask = 7u;
        write_probe.a[0] = (uint32_t)slot; write_probe.a64[0] = slot;
        write_probe.a[1] = (uint32_t)reg; write_probe.a64[1] = reg;
        write_probe.a[2] = UINT32_MAX; write_probe.a64[2] = UINT64_MAX;
        gdl_guest_call(0x800F74F8u, &write_probe);

        gdl_guest_regs read_bar = {0};
        read_bar.a64_mask = 3u;
        read_bar.a[0] = (uint32_t)slot; read_bar.a64[0] = slot;
        read_bar.a[1] = (uint32_t)reg; read_bar.a64[1] = reg;
        gdl_guest_call(0x800F74D8u, &read_bar);
        const uint64_t bar = read_bar.v0_64;
        if ((int64_t)bar < 0) {
            const uint64_t align_mask = (bar & 1u) ? UINT64_C(0xFFFFFFFFFFFFFFF8) : UINT64_C(0xFFFFFFFFFFFFFFF0);
            const uint32_t request_word = 0u - (uint32_t)(bar & align_mask);
            const uint64_t request = (uint64_t)(int64_t)(int32_t)request_word;
            const uint64_t allocation = (bar & 1u) ? pci_alloc_a400_pool(request, 0, 0, 0) :
                                                       pci_alloc_a800_pool(request, 0, 0, 0);
            const uint64_t mapped = allocation & UINT64_C(0x1FFFFFFF);
            gdl_guest_regs write_base = {0};
            write_base.a64_mask = 7u;
            write_base.a[0] = (uint32_t)slot; write_base.a64[0] = slot;
            write_base.a[1] = (uint32_t)reg; write_base.a64[1] = reg;
            write_base.a[2] = (uint32_t)mapped; write_base.a64[2] = mapped;
            gdl_guest_call(0x800F74F8u, &write_base);
            result = allocation;
        } else {
            result = bar & UINT64_C(0xFFFFFFFFFFFFFFF0);
        }
    }
    gdl_guest_frame_release();
    return result;
}

static uint16_t pci_status_mask_read(void)
{
    return gdl_hw_read16(0xA4A00006u);
}

static void pci_status_mask_delay_1ms(void)
{
    gdl_guest_regs regs = {0};
    regs.a64_mask = 1u;
    regs.a[0] = 1000u;
    regs.a64[0] = 1000u;
    gdl_guest_call(0x80010F40u, &regs);
}

/* 0x800F79E8. Wait until every requested PCI status-mask bit is asserted. */
uint64_t pci_wait_status_mask(uint64_t record, uint64_t a1, uint64_t a2, uint64_t a3)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    (void)a1; (void)a2; (void)a3;
    (void)gdl_guest_frame(0x20u);
    const gaddr status = (gaddr)record + 8u;
    const uint32_t required = GVAR(uint32_t, status);
    if (required != 0) {
        uint16_t current = pci_status_mask_read();
        while ((uint32_t)(current & required) != required) {
            do {
                current = pci_status_mask_read();
                gdl_hw_write16(0xA4A00006u,
                               (uint16_t)(current | GVAR(uint16_t, status)));
                pci_status_mask_delay_1ms();
                current = pci_status_mask_read();
            } while ((uint32_t)(current & required) != required);
            pci_status_mask_delay_1ms();
            current = pci_status_mask_read();
        }
    }
    gdl_guest_frame_release();
    return 0;
}

/* 0x800F75D4. Reserve size bytes from the guest {base,length} range record. */
uint64_t pci_range_reserve(uint64_t record, uint64_t size)
{
    const gaddr range = (gaddr)record;
    const uint32_t base = GVAR(uint32_t, range);
    const uint32_t length = GVAR(uint32_t, range + 4u);

    /* Preserve the original SUBU/AND/ADDU word semantics, including sign
       extension before the full-width unsigned availability comparison. */
    const uint32_t low_size = (uint32_t)size;
    const uint64_t alignment = size & (uint64_t)(int64_t)(int32_t)(0u - low_size);
    const uint32_t aligned = (uint32_t)(base + (uint32_t)alignment - 1u) &
                             (0u - (uint32_t)alignment);
    const uint32_t delta = aligned - base;
    const uint64_t available = (uint64_t)(int64_t)(int32_t)(length - delta);
    if (available < size)
        return 0;

    GVAR(uint32_t, range + 4u) = length - (delta + low_size);
    GVAR(uint32_t, range) = aligned + low_size;
    return (uint64_t)(int64_t)(int32_t)aligned;
}

/* 0x800F7628. Lazily initialize the 128 MiB PCI memory aperture. */
uint64_t pci_alloc_a800_pool(uint64_t size, uint64_t a1, uint64_t a2, uint64_t a3)
{
    (void)a1; (void)a2; (void)a3;
    (void)gdl_guest_frame(0x18u);
    if (GVAR(uint32_t, 0x80214668u) == 0) {
        GVAR(uint32_t, 0x80214668u) = 0xA8000000u;
        GVAR(uint32_t, 0x8021466Cu) = 0x08000000u;
    }
    const uint64_t result = pci_range_reserve(0x80214668u, size);
    gdl_guest_frame_release();
    return result;
}

/* 0x800F7668. Lazily initialize the 2 MiB PCI I/O aperture. */
uint64_t pci_alloc_a400_pool(uint64_t size, uint64_t a1, uint64_t a2, uint64_t a3)
{
    (void)a1; (void)a2; (void)a3;
    (void)gdl_guest_frame(0x18u);
    if (GVAR(uint32_t, 0x80214670u) == 0) {
        GVAR(uint32_t, 0x80214670u) = 0xA4000400u;
        GVAR(uint32_t, 0x80214674u) = 0x001FFCu << 8;
    }
    const uint64_t result = pci_range_reserve(0x80214670u, size);
    gdl_guest_frame_release();
    return result;
}

/* 0x800F76B0. Return the zero-based matching device ordinal among slots 1..5. */
uint32_t pci_find_device(uint64_t vendor, uint64_t device, uint64_t output, int64_t ordinal)
{
    GDL_SAVED_OWN(0x003F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 (saved_width_own.py) */
    (void)gdl_guest_frame(0x30u);
    int64_t first = 1;
    uint64_t slot;
    do {
        slot = pci_find_range(vendor, device, first, 5);
        ordinal = (int32_t)((uint32_t)ordinal - 1u);
        first = (int32_t)((uint32_t)slot + 1u);
    } while (slot != UINT64_MAX && ordinal >= 0);
    if (slot != UINT64_MAX)
        GVAR(uint32_t, (gaddr)output) = (uint32_t)slot;
    gdl_guest_frame_release();
    return slot != UINT64_MAX;
}
