/* 0x800FCAC0: read a register word, wait two guest units, and return r2. */
#include "debug/gdl_debug.h"
#include "glide/sst1init_runtime.h"

uint64_t sst1InitRead32(gaddr address)
{
    GDL_SAVED_OWN(0x40000000u); /* raw SW/LW: fp (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(0x20u);
    gaddr register_address;
    uint32_t value;

    *GPTR(gaddr, frame + 0x20u) = address;
    register_address = *GPTR(gaddr, frame + 0x20u);
    value = gdl_hw_read32(register_address);
    *GPTR(uint32_t, frame + 0x10u) = value;

    (void)gdl_call_i4(0x80010F40u, 2u, 0u, 0u, 0u);

    value = *GPTR(uint32_t, frame + 0x10u);
    gdl_guest_frame_release();
    return (uint64_t)(int64_t)(int32_t)value;
}

#define SST1INIT_WRITE32_FRAME_BYTES 0x20u

/* 0x800FC928: follow the raw fallback conditions, using the board hook on its selected path. */
uint64_t sst1InitWrite32(gaddr address, uint32_t value)
{
    GDL_SAVED_OWN(0x40000000u); /* raw SW/LW: fp (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(SST1INIT_WRITE32_FRAME_BYTES);
    gaddr first_board;
    gaddr base;
    gaddr address_home;
    uint32_t offset;
    uint32_t blocked = 0u;

    *GPTR(gaddr, frame + 0x20u) = address;
    *GPTR(uint32_t, frame + 0x24u) = value;

    first_board = GVAR(gaddr, 0x8021D404u);
    address_home = *GPTR(gaddr, frame + 0x20u);
    base = *GPTR(gaddr, first_board + 4u);
    offset = address_home - base;
    *GPTR(uint32_t, frame + 0x10u) = offset;

    first_board = GVAR(gaddr, 0x8021D404u);
    if (first_board == 0u) {
        blocked = 1u;
    } else {
        gaddr callback_board = GVAR(gaddr, 0x8021D404u);
        gaddr callback = *GPTR(gaddr, callback_board + 0xD8u);
        if (callback == 0u) {
            blocked = 1u;
        } else {
            gaddr flags_board = GVAR(gaddr, 0x8021D404u);
            if (*GPTR(uint32_t, flags_board + 0x5Cu) != 0u)
                blocked = 1u;
        }
    }

    if (blocked == 0u) {
        offset = *GPTR(uint32_t, frame + 0x10u);
        if (offset == 4u ||
            (offset >= 0x1E0u && offset < 0x201u) ||
            (offset >= 0x208u && offset < 0x225u) ||
            (offset >= 0x22Cu && offset < 0x23Du) ||
            (offset >= 0x244u && offset < 0x24Du))
            blocked = 1u;
    }

    *GPTR(uint32_t, frame + 0x14u) = blocked;
    blocked = *GPTR(uint32_t, frame + 0x14u);
    if (blocked == 0u) {
        gaddr callback_board = GVAR(gaddr, 0x8021D404u);
        gaddr callback = *GPTR(gaddr, callback_board + 0xD8u);
        gdl_guest_regs regs = { 0 };
        regs.a[0] = *GPTR(gaddr, frame + 0x20u);
        regs.a[1] = *GPTR(uint32_t, frame + 0x24u);
        gdl_guest_call(callback, &regs);
        uint64_t result = regs.v0_64;
        gdl_guest_frame_release();
        return result;
    }

    address_home = *GPTR(gaddr, frame + 0x20u);
    value = *GPTR(uint32_t, frame + 0x24u);
    gdl_hw_write32(address_home, value);
    gdl_guest_frame_release();
    return (uint64_t)(int64_t)(int32_t)address_home;
}

#define SST1INIT_FC008_FRAME_BYTES 0x20u

/* 0x800FC008: wait for six consecutive FC0C4 status returns with bit 0x80 clear. */
uint64_t sst1init_800fc008(uint64_t status_address)
{
    GDL_SAVED_OWN(0x40000000u); /* raw SW/LW: fp (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(SST1INIT_FC008_FRAME_BYTES);
    gaddr address_home;
    uint32_t status;
    uint32_t attempts;

    /* Raw SW a0 then LW precede the zero test, so only the low word decides null. */
    *GPTR(gaddr, frame + 0x20u) = (gaddr)status_address;
    address_home = *GPTR(gaddr, frame + 0x20u);
    if (address_home == 0u) {
        gdl_guest_frame_release();
        return 0u;
    }

    *GPTR(uint32_t, frame + 0x10u) = 0u;
    for (;;) {
        status = (uint32_t)gdl_call_i4(0x800FC0C4u,
                                      (int32_t)*GPTR(gaddr, frame + 0x20u),
                                      0, 0, 0);
        if ((status & 0x80u) != 0u) {
            *GPTR(uint32_t, frame + 0x10u) = 0u;
            continue;
        }

        attempts = *GPTR(uint32_t, frame + 0x10u) + 1u;
        *GPTR(uint32_t, frame + 0x10u) = attempts;
        if (attempts >= 6u) {
            gdl_guest_frame_release();
            return (uint64_t)1u;
        }
    }
}

#define SST1INIT_FC0C4_FRAME_BYTES 0x20u

/* 0x800FC0C4: read the status word through 0x800FCAC0 and return full r2. */
uint64_t sst1init_800fc0c4(uint64_t status_address)
{
    GDL_SAVED_OWN(0x40000000u); /* raw SW/LW: fp (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(SST1INIT_FC0C4_FRAME_BYTES);
    gaddr address_home;
    uint64_t result;

    /* Raw SW a0 / LW sequence uses only the low guest address word. */
    *GPTR(gaddr, frame + 0x20u) = (gaddr)status_address;
    address_home = *GPTR(gaddr, frame + 0x20u);
    *GPTR(gaddr, frame + 0x10u) = address_home;
    address_home = *GPTR(gaddr, frame + 0x10u);

    result = sst1InitRead32(address_home);
    gdl_guest_frame_release();
    return (uint64_t)result;
}

#define SST1INIT_FB3E4_FRAME_BYTES 0x18u

/* 0x800FB3E4: reject a read-only request or dispatch one PCI config write. */
#define SST1INIT_FB340_FRAME_BYTES 0x20u

static void sst1init_fb340_call_guest(gaddr target, gdl_guest_regs *regs,
                                      uint64_t *s1_state)
{
    regs->capture_a64 = 1u;
    regs->use_s1_64 = 1u;
    regs->s1_64 = *s1_state;
    gdl_guest_call(target, regs);
    *s1_state = regs->s1_64;
}

/* 0x800FB340: delay, read one PCI configuration word, and return the field. */
uint64_t sst1init_800fb340(uint64_t register_address, uint64_t unused_arg,
                           uint64_t access_mode, uint64_t pci_slot,
                           gaddr output_pointer)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(SST1INIT_FB340_FRAME_BYTES);
    const uint32_t register_word = (uint32_t)register_address;
    const uint32_t unused_word = (uint32_t)unused_arg;
    const uint32_t mode_word = (uint32_t)access_mode;
    uint32_t output_word = (uint32_t)output_pointer;
    uint32_t pci_value;
    uint64_t s1_state = pci_slot;
    uint64_t count_a2;
    uint64_t count_a3;
    uint64_t unused_compare;

    /* Raw homes a0/a1, then the bne delay-slot homes the low a2 word. */
    *GPTR(uint32_t, frame + 0x20u) = register_word;
    *GPTR(uint32_t, frame + 0x24u) = unused_word;
    *GPTR(uint32_t, frame + 0x28u) = mode_word;

    /* The raw BNE compares full a2 before its delay-slot SW. */
    if (access_mode == 1u) {
        GVAR(uint32_t, 0x8021D3D8u) = 0x8014FF40u;
        gdl_guest_frame_release();
        return 0u;
    }

    /* lw s0,0x30(sp) reads the fifth O32 argument from entry sp+0x10. */
    if (output_word == 0u) {
        gdl_guest_frame_release();
        return 1u;
    }

    /* jal Count, with its delay-slot a0=20; carry volatile a2/a3 and s1
     * through the exact guest bridge for the following PCI-read call. */
    {
        gdl_guest_regs count_regs = { 0 };
        count_regs.a[0] = 20u;
        count_regs.a[1] = unused_word;
        count_regs.a[2] = mode_word;
        count_regs.a[3] = (uint32_t)pci_slot;
        count_regs.a64[0] = 20u;
        count_regs.a64[1] = unused_arg;
        count_regs.a64[2] = access_mode;
        count_regs.a64[3] = pci_slot;
        count_regs.a64_mask = 0xFu;
        sst1init_fb340_call_guest(0x80010F40u, &count_regs, &s1_state);
        count_a2 = count_regs.a64[2];
        count_a3 = count_regs.a64[3];
    }

    /* Raw jal's delay slot shifts the homed register index before PCI read. */
    {
        gdl_guest_regs read_regs = { 0 };
        const uint32_t register_index = register_word >> 2;
        read_regs.a[0] = (uint32_t)s1_state;
        read_regs.a[1] = register_index;
        read_regs.a[2] = (uint32_t)count_a2;
        read_regs.a[3] = (uint32_t)count_a3;
        read_regs.a64[0] = s1_state;
        read_regs.a64[1] = register_index;
        read_regs.a64[2] = count_a2;
        read_regs.a64[3] = count_a3;
        read_regs.a64_mask = 0xFu;
        sst1init_fb340_call_guest(0x800F74D8u, &read_regs, &s1_state);

        /* Raw first stores the full word. Its two sltiu branches replace that
         * value only for indices 0..2; indices >=3 keep the full PCI word. */
        pci_value = (uint32_t)read_regs.v0_64;
        *GPTR(uint32_t, output_word) = pci_value;
        unused_compare = (uint64_t)(int64_t)(int32_t)
            *GPTR(uint32_t, frame + 0x24u);
        if (unused_compare < 2u) {
            pci_value &= 0xFFu;
            *GPTR(uint32_t, output_word) = pci_value;
        } else if (unused_compare < 3u) {
            pci_value &= 0xFFFFu;
            *GPTR(uint32_t, output_word) = pci_value;
        }
    }

    gdl_guest_frame_release();
    return 1u;
}

#define SST1INIT_FB3E4_FRAME_BYTES 0x18u

/* 0x800FB3E4: reject a read-only request or dispatch one PCI config write. */

uint64_t sst1init_800fb3e4(uint64_t register_address, uint64_t unused_arg,
                           uint64_t access_mode, uint64_t pci_slot)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(SST1INIT_FB3E4_FRAME_BYTES);
    uint32_t low_register;
    gaddr value_pointer;
    uint32_t value;

    /* Raw SW homes the first three arguments; BEQ tests full a2 before its
     * delay-slot SW stores only a2's low word at frame+0x20. */
    *GPTR(uint32_t, frame + 0x18u) = (uint32_t)register_address;
    *GPTR(uint32_t, frame + 0x1Cu) = (uint32_t)unused_arg;
    *GPTR(uint32_t, frame + 0x20u) = (uint32_t)access_mode;

    if (access_mode == 0u) {
        GVAR(uint32_t, 0x8021D3D8u) = 0x8014FF64u;
        gdl_guest_frame_release();
        return 0u;
    }

    (void)gdl_call_i4(0x80010F40u, 0x14u, 0u, 0u, 0u);

    /* Raw reloads the fifth O32 word after Count, then dereferences it. */
    low_register = *GPTR(uint32_t, frame + 0x18u);
    value_pointer = *GPTR(gaddr, frame + 0x28u);
    value = *GPTR(uint32_t, value_pointer);

    /* a3 was copied to s0 in the original and reaches PCI write as full r4. */
    {
        gdl_guest_regs regs = { { 0u, low_register >> 2, value, 0u } };
        regs.a64[0] = pci_slot;
        regs.a64_mask = 1u;
        gdl_guest_call(0x800F74F8u, &regs);
    }

    gdl_guest_frame_release();
    return 1u;
}

#define SST1INIT_FC2D0_FRAME_BYTES 0x20u

/* 0x800FC2D0: apply the selected board's mode bits to registers 0x210/0x214. */
static uint64_t sst1init_fc2d0_call64(gaddr target, uint64_t a0, uint64_t a1,
                                      uint32_t a64_mask)
{
    gdl_guest_regs regs = { 0 };
    regs.a[0] = (uint32_t)a0;
    regs.a[1] = (uint32_t)a1;
    if ((a64_mask & 1u) != 0u)
        regs.a64[0] = a0;
    if ((a64_mask & 2u) != 0u)
        regs.a64[1] = a1;
    regs.a64_mask = a64_mask;
    gdl_guest_call(target, &regs);
    return regs.v0_64;
}

static uint64_t sst1init_fc2d0_sext32(uint32_t value)
{
    return (uint64_t)(int64_t)(int32_t)value;
}

uint64_t sst1init_800fc2d0(uint64_t board_arg, uint64_t action_arg)
{
    GDL_SAVED_OWN(0x40000000u); /* raw SW/LW: fp (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(SST1INIT_FC2D0_FRAME_BYTES);
    uint32_t board;
    uint32_t action;
    uint32_t field_offset;
    uint64_t value;
    uint64_t address;

    *GPTR(uint32_t, frame + 0x20u) = (uint32_t)board_arg;
    *GPTR(uint32_t, frame + 0x24u) = (uint32_t)action_arg;
    *GPTR(uint32_t, frame + 0x10u) = *GPTR(uint32_t, frame + 0x20u);

    board = *GPTR(uint32_t, frame + 0x20u);
    if ((uint32_t)sst1init_fc2d0_call64(
            0x8010D18Cu, sst1init_fc2d0_sext32(board), 0u, 1u) == 0u) {
        gdl_guest_frame_release();
        return 0u;
    }

    action = *GPTR(uint32_t, frame + 0x24u);
    field_offset = action != 0u ? 0xD0u : 0xCCu;

    board = *GPTR(uint32_t, frame + 0x10u);
    address = sst1init_fc2d0_sext32(board + 0x210u);
    value = sst1init_fc2d0_call64(0x800FCAC0u, address, 0u, 1u);
    value &= ~UINT64_C(1);

    board = GVAR(gaddr, 0x8021D404u);
    value |= sst1init_fc2d0_sext32(*GPTR(uint32_t, board + field_offset));

    board = *GPTR(uint32_t, frame + 0x10u);
    address = sst1init_fc2d0_sext32(board + 0x210u);
    (void)sst1init_fc2d0_call64(0x800FC928u, address, value, 3u);

    board = *GPTR(uint32_t, frame + 0x10u);
    address = sst1init_fc2d0_sext32(board + 0x214u);
    value = sst1init_fc2d0_call64(0x800FCAC0u, address, 0u, 1u);
    if (action != 0u)
        value |= UINT64_C(0x1000);
    else
        value &= ~UINT64_C(0x1000);

    board = *GPTR(uint32_t, frame + 0x10u);
    address = sst1init_fc2d0_sext32(board + 0x214u);
    (void)sst1init_fc2d0_call64(0x800FC928u, address, value, 3u);

    gdl_guest_frame_release();
    return 1u;
}

#define SST1INIT_FC438_FRAME_BYTES 0x30u

static uint64_t sst1init_fc438_guest_call(gaddr target, uint32_t a0,
                                          int has_a1, uint32_t a1)
{
    gdl_guest_regs regs = { 0 };
    regs.a[0] = a0;
    regs.a64[0] = (uint64_t)(int64_t)(int32_t)a0;
    regs.a64_mask = 1u;
    if (has_a1 != 0) {
        regs.a[1] = a1;
        regs.a64[1] = (uint64_t)(int64_t)(int32_t)a1;
        regs.a64_mask |= 2u;
    }
    gdl_guest_call(target, &regs);
    return regs.v0_64;
}

static uint32_t sst1init_fc438_read32(gaddr address)
{
    return (uint32_t)sst1init_fc438_guest_call(0x800FCAC0u, address, 0, 0u);
}

static void sst1init_fc438_write32(gaddr address, uint32_t value)
{
    (void)sst1init_fc438_guest_call(0x800FC928u, address, 1, value);
}

static void sst1init_fc438_delay(int32_t units)
{
    (void)gdl_call_i4(0x80010F40u, units, 0, 0, 0);
}

/* 0x800FC438: program the board's two register banks and retry status up to five times. */
uint64_t sst1init_800fc438(uint64_t board_arg)
{
    GDL_SAVED_OWN(0x40000000u); /* raw SW/LW: fp (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(SST1INIT_FC438_FRAME_BYTES);
    gaddr board;
    uint32_t status;
    uint32_t attempts;
    uint32_t index;
    uint32_t board_info;
    uint32_t value;
    uint64_t result;

    /* Raw SW/LW homes a0 as a word before the null test and helper call. */
    *GPTR(uint32_t, frame + 0x30u) = (uint32_t)board_arg;
    *GPTR(uint32_t, frame + 0x10u) = *GPTR(uint32_t, frame + 0x30u);
    *GPTR(uint32_t, frame + 0x1Cu) = 0u;
    *GPTR(uint32_t, frame + 0x24u) = 1u;
    board = *GPTR(uint32_t, frame + 0x10u);
    if (board == 0u) {
        gdl_guest_frame_release();
        return 0u;
    }

    result = gdl_call_i4(0x8010D18Cu, (int32_t)board, 0, 0, 0);
    if (result == 0u) {
        gdl_guest_frame_release();
        return 0u;
    }

    status = sst1init_fc438_read32(board + 0x21Cu);
    *GPTR(uint32_t, frame + 0x14u) = status;

    for (;;) {
        attempts = *GPTR(uint32_t, frame + 0x1Cu) + 1u;
        *GPTR(uint32_t, frame + 0x1Cu) = attempts;
        if (attempts >= 6u)
            break;

        board = *GPTR(uint32_t, frame + 0x10u);
        status = *GPTR(uint32_t, frame + 0x14u);
        sst1init_fc438_write32(board + 0x21Cu, status | 0x40u);
        sst1init_fc438_delay(100);

        *GPTR(uint32_t, frame + 0x20u) = 0u;
        for (;;) {
            index = *GPTR(uint32_t, frame + 0x20u);
            if ((int32_t)index >= 2)
                break;
            board = *GPTR(uint32_t, frame + 0x10u);
            board_info = GVAR(gaddr, 0x8021D404u);
            value = *GPTR(uint32_t, board_info + 0xA4u + index * 4u);
            sst1init_fc438_write32(
                board + 0x31Cu + (UINT32_C(0x800) << index), value);
            sst1init_fc438_delay(100);
            *GPTR(uint32_t, frame + 0x20u) = index + 1u;
        }

        *GPTR(uint32_t, frame + 0x20u) = 0u;
        for (;;) {
            index = *GPTR(uint32_t, frame + 0x20u);
            if ((int32_t)index >= 2)
                break;
            board = *GPTR(uint32_t, frame + 0x10u);
            board_info = GVAR(gaddr, 0x8021D404u);
            value = *GPTR(uint32_t, board_info + 0xACu + index * 4u);
            sst1init_fc438_write32(
                board + 0x320u + (UINT32_C(0x800) << index), value);
            sst1init_fc438_delay(100);
            *GPTR(uint32_t, frame + 0x20u) = index + 1u;
        }

        *GPTR(uint32_t, frame + 0x20u) = 0u;
        for (;;) {
            index = *GPTR(uint32_t, frame + 0x20u);
            if ((int32_t)index >= 2)
                break;
            board = *GPTR(uint32_t, frame + 0x10u);
            board_info = GVAR(gaddr, 0x8021D404u);
            value = *GPTR(uint32_t, board_info + 0xACu + index * 4u);
            sst1init_fc438_write32(
                board + 0x320u + (UINT32_C(0x800) << index),
                value | 0x180000u);
            sst1init_fc438_delay(100);
            *GPTR(uint32_t, frame + 0x20u) = index + 1u;
        }

        sst1init_fc438_delay(500);
        *GPTR(uint32_t, frame + 0x20u) = 1u;
        for (;;) {
            index = *GPTR(uint32_t, frame + 0x20u);
            if ((int32_t)index < 0)
                break;
            board = *GPTR(uint32_t, frame + 0x10u);
            board_info = GVAR(gaddr, 0x8021D404u);
            value = *GPTR(uint32_t, board_info + 0xACu + index * 4u);
            sst1init_fc438_write32(
                board + 0x320u + (UINT32_C(0x800) << index), value);
            sst1init_fc438_delay(500);
            *GPTR(uint32_t, frame + 0x20u) = index - 1u;
        }

        board = *GPTR(uint32_t, frame + 0x10u);
        (void)sst1init_fc438_guest_call(0x800FBF34u, board, 0, 0u);
        board = *GPTR(uint32_t, frame + 0x10u);
        (void)sst1init_fc438_guest_call(0x800FC828u, board, 0, 0u);

        if (*GPTR(uint32_t, frame + 0x24u) != 0u) {
            board = *GPTR(uint32_t, frame + 0x10u);
            status = *GPTR(uint32_t, frame + 0x14u);
            sst1init_fc438_write32(board + 0x21Cu, status & ~0x40u);
            sst1init_fc438_delay(500);
        }

        board = *GPTR(uint32_t, frame + 0x10u);
        result = sst1init_fc438_guest_call(0x800FC0C4u, board, 0, 0u);
        status = (uint32_t)result;
        if ((status & 0x100u) == 0u)
            break;
    }

    if (*GPTR(uint32_t, frame + 0x1Cu) == 6u) {
        gdl_guest_frame_release();
        return 0u;
    }

    board = *GPTR(uint32_t, frame + 0x10u);
    sst1init_fc438_write32(board + 0x00F00000u, 0xDEADBEEFu);
    board = *GPTR(uint32_t, frame + 0x10u);
    (void)sst1init_fc438_guest_call(0x800FB934u, board, 0, 0u);
    gdl_guest_frame_release();
    return 1u;
}

#define SST1INIT_FC828_FRAME_BYTES 0x20u

/* 0x800FC828: set register 0x210's control bits with three reads and writes. */
uint64_t sst1init_800fc828(uint64_t board_arg)
{
    GDL_SAVED_OWN(0x40000000u); /* raw SW/LW: fp (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(SST1INIT_FC828_FRAME_BYTES);
    uint32_t board_word;
    uint64_t board;
    uint64_t address;
    uint64_t value;

    /* Raw SW/LW homes a0 as a word, then sign-extends it with LW. */
    *GPTR(uint32_t, frame + 0x20u) = (uint32_t)board_arg;
    *GPTR(uint32_t, frame + 0x10u) = *GPTR(uint32_t, frame + 0x20u);
    board_word = *GPTR(uint32_t, frame + 0x10u);
    board = sst1init_fc2d0_sext32(board_word);
    address = board + UINT64_C(0x210);

    value = sst1init_fc2d0_call64(0x800FCAC0u, address, 0u, 1u);
    value |= UINT64_C(6);
    (void)sst1init_fc2d0_call64(0x800FC928u, address, value, 3u);
    (void)gdl_call_i4(0x80010F40u, 100, 0, 0, 0);

    value = sst1init_fc2d0_call64(0x800FCAC0u, address, 0u, 1u);
    value &= ~UINT64_C(4);
    (void)sst1init_fc2d0_call64(0x800FC928u, address, value, 3u);
    (void)gdl_call_i4(0x80010F40u, 500, 0, 0, 0);

    value = sst1init_fc2d0_call64(0x800FCAC0u, address, 0u, 1u);
    value &= ~UINT64_C(2);
    (void)sst1init_fc2d0_call64(0x800FC928u, address, value, 3u);
    (void)gdl_call_i4(0x80010F40u, 500, 0, 0, 0);

    gdl_guest_frame_release();
    return UINT64_C(1);
}

#define SST1INIT_FCB24_FRAME_BYTES 0x48u

static uint64_t sst1init_fcb24_call7(gaddr target, uint64_t a0, uint64_t a1,
                                     uint64_t a2, uint64_t a3,
                                     uint32_t stack0, uint32_t stack1,
                                     uint32_t stack2)
{
    gdl_guest_regs regs = { 0 };
    regs.a[0] = (uint32_t)a0;
    regs.a[1] = (uint32_t)a1;
    regs.a[2] = (uint32_t)a2;
    regs.a[3] = (uint32_t)a3;
    regs.a64[0] = a0;
    regs.a64[1] = a1;
    regs.a64[2] = a2;
    regs.a64[3] = a3;
    regs.a64_mask = 0xFu;
    regs.stack[0] = stack0;
    regs.stack[1] = stack1;
    regs.stack[2] = stack2;
    regs.stack_words = 3u;
    gdl_guest_call(target, &regs);
    return regs.v0_64;
}

static void sst1init_fcb24_configure_board(uint32_t board_word)
{
    uint64_t board = sst1init_fc2d0_sext32(board_word);
    uint64_t address = board + UINT64_C(0x24C);
    uint64_t value = sst1init_fc2d0_call64(0x800FCAC0u, address, 0u, 1u);

    (void)sst1init_fc2d0_call64(0x800FC928u, address,
                               value & ~UINT64_C(0x100), 3u);

    address = board + UINT64_C(0x210);
    value = sst1init_fc2d0_call64(0x800FCAC0u, address, 0u, 1u);
    (void)sst1init_fc2d0_call64(0x800FC928u, address,
                               value | UINT64_C(0x1802), 3u);

    (void)sst1init_fc2d0_call64(0x800FC0C4u, board, 0u, 1u);
    (void)sst1init_fc2d0_call64(0x800FC0C4u, board, 0u, 1u);
    (void)sst1init_fc2d0_call64(0x800FC0C4u, board, 0u, 1u);

    value = sst1init_fc2d0_call64(0x800FCAC0u, address, 0u, 1u);
    (void)sst1init_fc2d0_call64(0x800FC928u, address,
                               value & ~UINT64_C(2), 3u);
}

/* 0x800FCB24: select the board path, initialize mode registers, and size LFB output. */
uint64_t sst1init_800fcb24(uint64_t board_arg, uint64_t mode_arg,
                           uint64_t output_address_arg,
                           uint64_t offset_output_arg)
{
    GDL_SAVED_OWN(0x40000000u); /* raw SW/LW: fp (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(SST1INIT_FCB24_FRAME_BYTES);
    uint32_t board;
    uint32_t mode;
    uint32_t record;
    uint32_t secondary;
    uint32_t output_address;
    uint32_t offset_output;
    uint32_t size_output;
    uint32_t size_output_pointer;
    uint32_t sixth_stack_arg;
    uint64_t board64;
    uint64_t address;
    uint64_t value;
    uint64_t result;

    /* Raw homes a0-a3 as words; later LW instructions sign-extend those words. */
    *GPTR(uint32_t, frame + 0x48u) = (uint32_t)board_arg;
    *GPTR(uint32_t, frame + 0x4Cu) = (uint32_t)mode_arg;
    *GPTR(uint32_t, frame + 0x50u) = (uint32_t)output_address_arg;
    *GPTR(uint32_t, frame + 0x54u) = (uint32_t)offset_output_arg;
    *GPTR(uint32_t, frame + 0x20u) = *GPTR(uint32_t, frame + 0x48u);
    *GPTR(uint32_t, frame + 0x30u) = 0u;
    *GPTR(uint32_t, frame + 0x34u) = 0u;

    board = *GPTR(uint32_t, frame + 0x20u);
    /* The raw null branch reloads the word stored at frame+0x20. */
    if (board == 0u) {
        gdl_guest_frame_release();
        return 0u;
    }

    board64 = sst1init_fc2d0_sext32(board);
    result = sst1init_fc2d0_call64(0x8010D18Cu, board64, 0u, 1u);
    if ((uint32_t)result == 0u) {
        gdl_guest_frame_release();
        return 0u;
    }

    record = GVAR(gaddr, 0x8021D404u);
    if (*GPTR(uint32_t, record + 0x58u) == 0u) {
        board = *GPTR(uint32_t, frame + 0x20u);
        address = sst1init_fc2d0_sext32(board) + UINT64_C(0x24C);
        value = sst1init_fc2d0_call64(0x800FCAC0u, address, 0u, 1u);
        if (((uint32_t)value & 0x100u) == 0u) {
            (void)sst1init_fc2d0_call64(0x800FB934u,
                                        sst1init_fc2d0_sext32(board), 0u, 1u);
        } else {
            (void)sst1init_fc2d0_call64(0x800FBB88u,
                                        sst1init_fc2d0_sext32(board), 0u, 1u);
        }
    } else {
        board = *GPTR(uint32_t, frame + 0x20u);
        (void)sst1init_fc2d0_call64(0x800FBB88u,
                                    sst1init_fc2d0_sext32(board), 0u, 1u);
    }

    mode = *GPTR(uint32_t, frame + 0x4Cu);
    if (mode == 0u) {
        record = GVAR(gaddr, 0x8021D404u);
        *GPTR(uint32_t, record + 0xD8u) = 0u;
        record = GVAR(gaddr, 0x8021D404u);
        *GPTR(uint32_t, record + 0x58u) = 0u;

        board = *GPTR(uint32_t, frame + 0x20u);
        sst1init_fcb24_configure_board(board);

        record = GVAR(gaddr, 0x8021D404u);
        secondary = *GPTR(uint32_t, record + 0xC4u);
        if (secondary != 0u) {
            *GPTR(uint32_t, frame + 0x38u) = secondary;
            secondary = *GPTR(uint32_t, frame + 0x38u);
            sst1init_fcb24_configure_board(secondary);

            result = sst1init_fc2d0_call64(
                0x8010D18Cu, sst1init_fc2d0_sext32(secondary), 0u, 1u);
            if ((uint32_t)result == 0u) {
                gdl_guest_frame_release();
                return 0u;
            }

            record = GVAR(gaddr, 0x8021D404u);
            *GPTR(uint32_t, record + 0xD8u) = 0u;
            record = GVAR(gaddr, 0x8021D404u);
            *GPTR(uint32_t, record + 0x58u) = 0u;
        }

        gdl_guest_frame_release();
        return UINT64_C(1);
    }

    board = *GPTR(uint32_t, frame + 0x20u);
    (void)sst1init_fc2d0_call64(0x800FB934u,
                                sst1init_fc2d0_sext32(board), 0u, 1u);
    board = *GPTR(uint32_t, frame + 0x20u);
    address = sst1init_fc2d0_sext32(board) + UINT64_C(0x200);
    value = sst1init_fc2d0_call64(0x800FCAC0u, address, 0u, 1u);
    *GPTR(uint32_t, frame + 0x24u) = (uint32_t)value;

    value = *GPTR(uint32_t, frame + 0x24u) & UINT32_C(0x3FF00);
    value >>= 8;
    *GPTR(uint32_t, frame + 0x28u) = (uint32_t)value;
    value = (uint32_t)value << 12;
    *GPTR(uint32_t, frame + 0x28u) = (uint32_t)value;

    record = GVAR(gaddr, 0x8021D404u);
    switch (*GPTR(uint32_t, record + 0x68u)) {
    case 4u:
        size_output = (0x400u - (uint32_t)(value >> 12)) << 12;
        break;
    case 2u:
        size_output = (0x200u - (uint32_t)(value >> 12)) << 12;
        break;
    default:
        size_output = (0x100u - (uint32_t)(value >> 12)) << 12;
        break;
    }
    *GPTR(uint32_t, frame + 0x2Cu) = size_output;
    if (size_output > 0x40000u) {
        size_output = 0x40000u;
        *GPTR(uint32_t, frame + 0x2Cu) = size_output;
    }

    output_address = *GPTR(uint32_t, frame + 0x50u);
    board = *GPTR(uint32_t, frame + 0x48u);
    *GPTR(uint32_t, output_address) = board + 0x200000u;
    offset_output = *GPTR(uint32_t, frame + 0x54u);
    *GPTR(uint32_t, offset_output) = (uint32_t)value;
    size_output = *GPTR(uint32_t, frame + 0x2Cu);
    size_output_pointer = *GPTR(uint32_t, frame + 0x58u);
    *GPTR(uint32_t, size_output_pointer) = size_output;
    sixth_stack_arg = *GPTR(uint32_t, frame + 0x5Cu);
    *GPTR(uint32_t, frame + 0x10u) = *GPTR(uint32_t, frame + 0x30u);
    *GPTR(uint32_t, frame + 0x14u) = *GPTR(uint32_t, frame + 0x34u);
    *GPTR(uint32_t, frame + 0x18u) = sixth_stack_arg;

    board = *GPTR(uint32_t, frame + 0x48u);
    result = sst1init_fcb24_call7(
        0x800FD034u, sst1init_fc2d0_sext32(board), 0u,
        sst1init_fc2d0_sext32((uint32_t)value),
        sst1init_fc2d0_sext32(size_output),
        *GPTR(uint32_t, frame + 0x10u),
        *GPTR(uint32_t, frame + 0x14u),
        *GPTR(uint32_t, frame + 0x18u));
    if ((uint32_t)result == 0u) {
        gdl_guest_frame_release();
        return 0u;
    }

    record = GVAR(gaddr, 0x8021D404u);
    secondary = *GPTR(uint32_t, record + 0xC4u);
    if (secondary != 0u) {
        *GPTR(uint32_t, frame + 0x10u) = *GPTR(uint32_t, frame + 0x30u);
        *GPTR(uint32_t, frame + 0x14u) = *GPTR(uint32_t, frame + 0x34u);
        *GPTR(uint32_t, frame + 0x18u) = *GPTR(uint32_t, frame + 0x5Cu);
        result = sst1init_fcb24_call7(
            0x800FD034u, sst1init_fc2d0_sext32(secondary), 0u,
            sst1init_fc2d0_sext32((uint32_t)value),
            sst1init_fc2d0_sext32(size_output),
            *GPTR(uint32_t, frame + 0x10u),
            *GPTR(uint32_t, frame + 0x14u),
            *GPTR(uint32_t, frame + 0x18u));
        if ((uint32_t)result == 0u) {
            gdl_guest_frame_release();
            return 0u;
        }
    }

    /* Final completion of the nonzero-mode path. */
    gdl_guest_frame_release();
    return UINT64_C(1);
}

#define SST1INIT_FB934_FRAME_BYTES 0x18u

/* 0x800FB934: validate a register against the board table and access policy. */
uint64_t sst1init_800fb934(uint64_t register_address)
{
    GDL_SAVED_OWN(0x40000000u); /* raw SW/LW: fp (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(SST1INIT_FB934_FRAME_BYTES);
    gaddr address_home;
    gaddr board;
    uint64_t lookup_result;
    uint32_t startup_mode;
    uint32_t access_flags;
    uint32_t second_address;

    /* Raw SW a0 / LW a0 normalizes to the low guest word before BNEZ. */
    *GPTR(gaddr, frame + 0x18u) = (gaddr)register_address;
    address_home = *GPTR(gaddr, frame + 0x18u);
    if (address_home == 0u) {
        gdl_guest_frame_release();
        return 0u;
    }

    lookup_result = gdl_call_i4(0x8010D18Cu, (int32_t)address_home, 0, 0, 0);
    if (lookup_result == 0u) {
        gdl_guest_frame_release();
        return 0u;
    }

    startup_mode = *GPTR(uint32_t, 0x8021D3ECu);
    if (startup_mode != 0u) {
        gdl_guest_frame_release();
        return 1u;
    }

    board = GVAR(gaddr, 0x8021D404u);
    access_flags = *GPTR(uint32_t, board + 0x5Cu);
    if (access_flags != 0u) {
        board = GVAR(gaddr, 0x8021D404u);
        second_address = *GPTR(uint32_t, board + 0xC4u);
        if (second_address == 0u) {
            (void)gdl_call_i4(0x800FBEA0u, (int32_t)address_home, 0, 0, 0);
        } else {
            (void)gdl_call_i4(0x800FBEA0u, (int32_t)address_home, 0, 0, 0);
            board = GVAR(gaddr, 0x8021D404u);
            second_address = *GPTR(uint32_t, board + 0xC4u);
            (void)gdl_call_i4(0x800FBEA0u, (int32_t)second_address, 0, 0, 0);
        }
    } else {
        board = GVAR(gaddr, 0x8021D404u);
        second_address = *GPTR(uint32_t, board + 0xC4u);
        if (second_address == 0u) {
            (void)gdl_call_i4(0x800FBCCCu, (int32_t)address_home, 1, 0, 0);
        } else {
            (void)gdl_call_i4(0x800FBCCCu, (int32_t)address_home, 1, 0, 0);
            board = GVAR(gaddr, 0x8021D404u);
            second_address = *GPTR(uint32_t, board + 0xC4u);
            (void)gdl_call_i4(0x800FBCCCu, (int32_t)second_address, 0, 0, 0);
        }
    }

    gdl_guest_frame_release();
    return 1u;
}
#define SST1INIT_FBEA0_FRAME_BYTES 0x20u

/* 0x800FBEA0: poll FC0C4 until six consecutive register reads have low six
 * bits set. Test MMIO inputs are finite generated traces, not device capture. */
uint64_t sst1init_800fbea0(uint64_t status_address)
{
    GDL_SAVED_OWN(0x40000000u); /* raw SW/LW: fp (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(SST1INIT_FBEA0_FRAME_BYTES);
    uint32_t clear_count = 0u;

    *GPTR(gaddr, frame + 0x20u) = (gaddr)status_address;
    *GPTR(uint32_t, frame + 0x10u) = 0u;
    for (;;) {
        gaddr address_home = *GPTR(gaddr, frame + 0x20u);
        uint64_t value = sst1init_800fc0c4(
            (uint64_t)(int64_t)(int32_t)address_home);

        if (((uint32_t)value & 0x3Fu) == 0x3Fu) {
            clear_count = *GPTR(uint32_t, frame + 0x10u) + 1u;
            *GPTR(uint32_t, frame + 0x10u) = clear_count;
            if (clear_count >= 6u)
                break;
        } else {
            clear_count = 0u;
            *GPTR(uint32_t, frame + 0x10u) = 0u;
        }
    }

    gdl_guest_frame_release();
    return 0u;
}

#define SST1INIT_FBF34_FRAME_BYTES 0x20u

/* 0x800FBF34: clear one board register, then wait for three clear reads. */
uint64_t sst1init_800fbf34(uint64_t status_address)
{
    GDL_SAVED_OWN(0x40000000u); /* raw SW/LW: fp (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(SST1INIT_FBF34_FRAME_BYTES);
    uint32_t address_word = (uint32_t)status_address;
    uint32_t clear_count = 0u;

    /* Raw SW a0 / LW a0 makes the null check observe the low guest word. */
    *GPTR(uint32_t, frame + 0x20u) = address_word;
    address_word = *GPTR(uint32_t, frame + 0x20u);
    if (address_word == 0u) {
        gdl_guest_frame_release();
        return 0u;
    }

    (void)sst1InitWrite32((gaddr)(address_word + 0x120u), 0u);
    *GPTR(uint32_t, frame + 0x10u) = 0u;
    for (;;) {
        address_word = *GPTR(uint32_t, frame + 0x20u);
        uint64_t value = sst1init_800fc0c4(
            (uint64_t)(int64_t)(int32_t)address_word);

        if (((uint32_t)value & 0x80u) != 0u) {
            clear_count = 0u;
            *GPTR(uint32_t, frame + 0x10u) = 0u;
        } else {
            clear_count = *GPTR(uint32_t, frame + 0x10u) + 1u;
            *GPTR(uint32_t, frame + 0x10u) = clear_count;
            if (clear_count >= 3u)
                break;
        }
    }

    gdl_guest_frame_release();
    return 1u;
}

#define SST1INIT_FD9C0_FRAME_BYTES 0x38u
#define SST1INIT_FD9C0_POLL_MASK 0x0FFF0000u

static uint64_t sst1init_fd9c0_sext32(uint32_t value)
{
    return (uint64_t)(int64_t)(int32_t)value;
}

static uint64_t sst1init_fd9c0_call1(gaddr target, uint32_t arg0)
{
    gdl_guest_regs regs = { 0 };

    regs.a[0] = arg0;
    regs.a64[0] = sst1init_fd9c0_sext32(arg0);
    regs.a64_mask = 1u;
    gdl_guest_call(target, &regs);
    return regs.v0_64;
}

static uint64_t sst1init_fd9c0_call_register(gaddr target,
                                              gaddr output_pointer)
{
    uint32_t arg0 = GVAR(uint32_t, 0x80150B60u);
    uint32_t arg1 = GVAR(uint32_t, 0x80150B64u);
    uint32_t arg2 = GVAR(uint32_t, 0x80150B68u);
    uint32_t arg3 = GVAR(uint32_t, 0x8021D40Cu);
    uint32_t args[4] = { arg0, arg1, arg2, arg3 };
    gdl_guest_regs regs = { 0 };
    uint32_t i;

    for (i = 0u; i < 4u; ++i) {
        regs.a[i] = args[i];
        regs.a64[i] = sst1init_fd9c0_sext32(args[i]);
    }
    regs.a64_mask = 0xFu;
    regs.stack[0] = output_pointer;
    regs.stack_words = 1u;
    gdl_guest_call(target, &regs);
    return regs.v0_64;
}

/* 0x800FD9C0: program one of two register paths and poll bits 16..27 clear. */
uint64_t sst1init_800fd9c0(uint64_t board_arg, uint64_t selector_arg)
{
    GDL_SAVED_OWN(0x40000000u); /* raw SW/LW: fp (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(SST1INIT_FD9C0_FRAME_BYTES);
    uint32_t board_word;
    uint32_t selector;
    uint32_t value;
    uint32_t attempts;
    uint64_t result;
    gaddr board_info;

    /* The raw prologue homes both arguments as words before its first call. */
    *GPTR(uint32_t, frame + 0x38u) = (uint32_t)board_arg;
    *GPTR(uint32_t, frame + 0x3Cu) = (uint32_t)selector_arg;
    *GPTR(uint32_t, frame + 0x28u) = 0xFFFu;
    *GPTR(uint32_t, frame + 0x2Cu) = 0u;

    board_word = *GPTR(uint32_t, frame + 0x38u);
    result = sst1init_fd9c0_call1(0x8010D18Cu, board_word);
    if (result == 0u) {
        gdl_guest_frame_release();
        return 0u;
    }

    selector = *GPTR(uint32_t, frame + 0x3Cu);
    if ((int32_t)selector == 0) {
        *GPTR(uint32_t, frame + 0x18u) =
            *GPTR(uint32_t, frame + 0x28u) << 16;
        if (sst1init_fd9c0_call_register(0x800FB3E4u,
                                         frame + 0x18u) == 0u) {
            gdl_guest_frame_release();
            return 0u;
        }

        if (sst1init_fd9c0_call_register(0x800FB340u,
                                         frame + 0x1Cu) == 0u) {
            gdl_guest_frame_release();
            return 0u;
        }

        value = (*GPTR(uint32_t, frame + 0x28u) << 16) | 0x10000000u;
        *GPTR(uint32_t, frame + 0x18u) = value;
        if (sst1init_fd9c0_call_register(0x800FB3E4u,
                                         frame + 0x18u) == 0u) {
            gdl_guest_frame_release();
            return 0u;
        }

        for (;;) {
            attempts = *GPTR(uint32_t, frame + 0x2Cu) + 1u;
            *GPTR(uint32_t, frame + 0x2Cu) = attempts;
            if (sst1init_fd9c0_call_register(0x800FB340u,
                                             frame + 0x1Cu) == 0u) {
                gdl_guest_frame_release();
                return 0u;
            }
            value = *GPTR(uint32_t, frame + 0x1Cu);
            if ((value & SST1INIT_FD9C0_POLL_MASK) == 0u)
                break;
        }

        if (sst1init_fd9c0_call_register(0x800FB340u,
                                         frame + 0x1Cu) == 0u) {
            gdl_guest_frame_release();
            return 0u;
        }
        value = *GPTR(uint32_t, frame + 0x1Cu) & 0xFFFFu;
        *GPTR(uint32_t, frame + 0x1Cu) = value;
        *GPTR(uint32_t, frame + 0x20u) = value;
        board_info = GVAR(gaddr, 0x8021D404u);
        *GPTR(uint32_t, board_info + 0x7Cu) =
            *GPTR(uint32_t, frame + 0x20u);
    } else {
        *GPTR(uint32_t, frame + 0x18u) =
            (*GPTR(uint32_t, frame + 0x28u) << 16) | 0x20000000u;
        if (sst1init_fd9c0_call_register(0x800FB3E4u,
                                         frame + 0x18u) == 0u) {
            gdl_guest_frame_release();
            return 0u;
        }

        if (sst1init_fd9c0_call_register(0x800FB340u,
                                         frame + 0x1Cu) == 0u) {
            gdl_guest_frame_release();
            return 0u;
        }

        value = (*GPTR(uint32_t, frame + 0x28u) << 16) | 0x30000000u;
        *GPTR(uint32_t, frame + 0x18u) = value;
        if (sst1init_fd9c0_call_register(0x800FB3E4u,
                                         frame + 0x18u) == 0u) {
            gdl_guest_frame_release();
            return 0u;
        }

        for (;;) {
            attempts = *GPTR(uint32_t, frame + 0x2Cu) + 1u;
            *GPTR(uint32_t, frame + 0x2Cu) = attempts;
            if (sst1init_fd9c0_call_register(0x800FB340u,
                                             frame + 0x1Cu) == 0u) {
                gdl_guest_frame_release();
                return 0u;
            }
            value = *GPTR(uint32_t, frame + 0x1Cu);
            if ((value & SST1INIT_FD9C0_POLL_MASK) == 0u)
                break;
        }

        if (sst1init_fd9c0_call_register(0x800FB340u,
                                         frame + 0x1Cu) == 0u) {
            gdl_guest_frame_release();
            return 0u;
        }
        value = *GPTR(uint32_t, frame + 0x1Cu) & 0xFFFFu;
        *GPTR(uint32_t, frame + 0x1Cu) = value;
        *GPTR(uint32_t, frame + 0x24u) = value;
        board_info = GVAR(gaddr, 0x8021D404u);
        *GPTR(uint32_t, board_info + 0x80u) =
            *GPTR(uint32_t, frame + 0x24u);
    }

    value = *GPTR(uint32_t, frame + 0x1Cu);
    gdl_guest_frame_release();
    return sst1init_fd9c0_sext32(value);
}

#define SST1INIT_FB450_FRAME_BYTES 0x18u
#define SST1INIT_FB540_FRAME_BYTES 0x18u
#define SST1INIT_FB55C_FRAME_BYTES 0x28u

static uint64_t sst1init_remaining_sx32(uint32_t value)
{
    return (uint64_t)(int64_t)(int32_t)value;
}

static uint64_t sst1init_remaining_call1(gaddr target, uint64_t argument,
                                         uint64_t entry_r2, gaddr callsite_pc,
                                         gaddr callsite_sp)
{
    gdl_guest_regs regs = { 0 };
    regs.a[0] = (uint32_t)argument;
    regs.a64[0] = argument;
    regs.a64_mask = 1u;
    gdl_guest_call_at(target, &regs, entry_r2, callsite_pc, callsite_sp);
    return regs.v0_64;
}

/* 0x800FB450: save RA in its exact frame and forward all four full-width GPR arguments. */
uint64_t sst1init_800fb450(uint64_t a0, uint64_t a1,
                           uint64_t a2, uint64_t a3)
{
    const uint64_t args[4] = { a0, a1, a2, a3 };
    const uint64_t entry_r2 = gdl_guest_gpr_read64(2u);
    const uint64_t entry_ra = gdl_guest_gpr_read64(31u);
    gaddr frame = gdl_guest_frame(SST1INIT_FB450_FRAME_BYTES);
    gdl_guest_regs regs = { 0 };
    uint32_t index;

    *GPTR(uint32_t, frame + 0x10u) = (uint32_t)entry_ra;
    for (index = 0u; index < 4u; ++index) {
        regs.a[index] = (uint32_t)args[index];
        regs.a64[index] = args[index];
    }
    regs.a64_mask = 0x0Fu;
    gdl_guest_call_at(0x800DB3F8u, &regs, entry_r2, 0x800FB458u, frame);
    gdl_guest_gpr_out_set(31u,
        sst1init_remaining_sx32(*GPTR(uint32_t, frame + 0x10u)));

    gdl_guest_frame_release();
    return regs.v0_64;
}

/* 0x800FB540: preserve its exact wrapper frame and ISR helper callsite. */
uint64_t sst1init_800fb540(uint64_t a0, uint64_t a1,
                           uint64_t a2, uint64_t a3)
{
    const uint64_t args[4] = { a0, a1, a2, a3 };
    const uint64_t entry_r2 = gdl_guest_gpr_read64(2u);
    const uint64_t entry_ra = gdl_guest_gpr_read64(31u);
    gaddr frame = gdl_guest_frame(SST1INIT_FB540_FRAME_BYTES);
    gdl_guest_regs regs = { 0 };
    uint32_t index;

    *GPTR(uint32_t, frame + 0x10u) = (uint32_t)entry_ra;
    for (index = 0u; index < 4u; ++index) {
        regs.a[index] = (uint32_t)args[index];
        regs.a64[index] = args[index];
    }
    regs.a64_mask = UINT32_C(0x0F);
    gdl_guest_call_at(0x800FEF34u, &regs, entry_r2, 0x800FB548u, frame);
    gdl_guest_gpr_out_set(31u,
        sst1init_remaining_sx32(*GPTR(uint32_t, frame + 0x10u)));

    gdl_guest_frame_release();
    return regs.v0_64;
}

/* 0x800FB55C: callsite-aware FC008 waits around the exact 32-entry gamma write loop. */
static void sst1init_remaining_wait(uint64_t board_address, uint64_t entry_r2,
                                    gaddr callsite_pc, gaddr callsite_sp)
{
    (void)sst1init_remaining_call1(0x800FC008u, board_address, entry_r2,
                                   callsite_pc, callsite_sp);
}

uint64_t sst1init_800fb55c(uint64_t board_address, uint64_t color_bits,
                           uint64_t wait_flag)
{
    GDL_SAVED_OWN(0x000F0000u); /* raw SW/LW: s0 s1 s2 s3 (saved_width_own.py) */
    const uint64_t entry_r2 = gdl_guest_gpr_read64(2u);
    const uint64_t entry_ra = gdl_guest_gpr_read64(31u);
    const uint32_t saved_s0 = (uint32_t)gdl_guest_gpr_read64(16u);
    const uint32_t saved_s1 = (uint32_t)gdl_guest_gpr_read64(17u);
    const uint32_t saved_s2 = (uint32_t)gdl_guest_gpr_read64(18u);
    const uint32_t saved_s3 = (uint32_t)gdl_guest_gpr_read64(19u);
    gaddr frame = gdl_guest_frame(SST1INIT_FB55C_FRAME_BYTES);
    uint32_t index;

    *GPTR(uint32_t, frame + 0x10u) = saved_s0;
    *GPTR(uint32_t, frame + 0x14u) = saved_s1;
    *GPTR(uint32_t, frame + 0x18u) = saved_s2;
    *GPTR(uint32_t, frame + 0x1Cu) = saved_s3;
    *GPTR(uint32_t, frame + 0x20u) = (uint32_t)entry_ra;

    if (wait_flag != 0u)
        sst1init_remaining_wait(board_address, entry_r2, 0x800FB588u, frame);

    for (index = 0u; index < 32u; ++index) {
        uint32_t word;
        if (color_bits == 0u) {
            word = *GPTR(uint32_t, 0x80214688u + index * 4u);
        } else {
            word = (index << 24) |
                   ((uint32_t)color_bits & 0x00FF0000u) |
                   ((uint32_t)color_bits & 0x0000FF00u) |
                   ((uint32_t)color_bits & 0x000000FFu);
        }
        gdl_hw_write32((gaddr)(board_address + 0x228u), word);
    }

    gdl_hw_write32((gaddr)(board_address + 0x228u), 0x20FFFFFFu);

    if (wait_flag)
        sst1init_remaining_wait(board_address, UINT64_C(0x20FFFFFF),
                               0x800FB608u, frame);

    gdl_guest_gpr_out_set(16u, sst1init_remaining_sx32(*GPTR(uint32_t, frame + 0x10u)));
    gdl_guest_gpr_out_set(17u, sst1init_remaining_sx32(*GPTR(uint32_t, frame + 0x14u)));
    gdl_guest_gpr_out_set(18u, sst1init_remaining_sx32(*GPTR(uint32_t, frame + 0x18u)));
    gdl_guest_gpr_out_set(19u, sst1init_remaining_sx32(*GPTR(uint32_t, frame + 0x1Cu)));
    gdl_guest_gpr_out_set(31u, sst1init_remaining_sx32(*GPTR(uint32_t, frame + 0x20u)));

    gdl_guest_frame_release();
    return 0u;
}

#define SST1INIT_FB630_FRAME_BYTES 0x80u

static uint32_t sst1init_fb630_read32(uint32_t address)
{
    if ((address & 0xE0000000u) == 0xA0000000u)
        return gdl_hw_read32(address);
    return *GPTR(uint32_t, address);
}

static void sst1init_fb630_write32(uint32_t address, uint32_t value)
{
    if ((address & 0xE0000000u) == 0xA0000000u)
        gdl_hw_write32(address, value);
    else
        *GPTR(uint32_t, address) = value;
}

static float sst1init_fb630_power(float x, float exponent, uint64_t entry_r2,
                                 gaddr frame, gaddr callsite_pc)
{
    gdl_guest_regs regs = { 0 };
    regs.f12 = gdl_fbits(x);
    regs.f14 = gdl_fbits(exponent);
    gdl_guest_call_at(0x801167C0u, &regs, entry_r2, callsite_pc, frame);
    return gdl_bits_float(regs.f0);
}

/* 0x800FB630: preserve its 0x80 frame, exact callsites, 32 RGB entries, and
 * ordered legacy-table/Voodoo gamma-register writes. */
uint64_t sst1init_800fb630(uint64_t board_address, uint64_t red_gamma_bits,
                           uint64_t green_gamma_bits, uint64_t blue_gamma_bits,
                           uint64_t scale_bits, uint64_t offset_bits)
{
    GDL_SAVED_OWN(0x00FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 (saved_width_own.py) */
    static const uint32_t saved_regs[8] = {
        16u, 17u, 18u, 19u, 20u, 21u, 22u, 23u
    };
    const uint64_t entry_r2 = gdl_guest_gpr_read64(2u);
    const uint64_t entry_ra = gdl_guest_gpr_read64(31u);
    const uint32_t board = (uint32_t)board_address;
    const float red_gamma = gdl_bits_float((uint32_t)red_gamma_bits);
    const float green_gamma = gdl_bits_float((uint32_t)green_gamma_bits);
    const float blue_gamma = gdl_bits_float((uint32_t)blue_gamma_bits);
    const float scale = gdl_bits_float((uint32_t)scale_bits);
    const float offset = gdl_bits_float((uint32_t)offset_bits);
    gaddr frame = gdl_guest_frame(SST1INIT_FB630_FRAME_BYTES);
    uint32_t index;

    for (index = 0u; index < 8u; ++index) {
        const uint32_t saved = (uint32_t)gdl_guest_gpr_read64(saved_regs[index]);
        *GPTR(uint32_t, frame + 0x10u + index * 4u) = saved;
    }
    *GPTR(uint32_t, frame + 0x30u) = (uint32_t)entry_ra;

    (void)sst1init_remaining_call1(0x800FC008u, board_address, entry_r2,
                                   0x800FB698u, frame);
    {
        const uint32_t saved_status =
            sst1init_fb630_read32(board + 0x214u);
        const uint32_t cleared_status =
            sst1init_fb630_read32(board + 0x214u) & ~0x100u;
        *GPTR(uint32_t, frame + 0x34u) = saved_status & 0x100u;
        sst1init_fb630_write32(board + 0x214u, cleared_status);
    }
    (void)sst1init_remaining_call1(0x800FC008u, board_address, entry_r2,
                                   0x800FB6ECu, frame);

    /* The raw loop tests the incremented index against 0x101, so it also
     * emits the index-32 (x=256) terminal table/register entry. */
    for (index = 0u; index <= 256u; index += 8u) {
        const float x = (float)index / 255.0f;
        const float red_power = sst1init_fb630_power(
            x, 1.0f / red_gamma, entry_r2, frame, 0x800FB714u);
        const float green_power = sst1init_fb630_power(
            x, 1.0f / green_gamma, entry_r2, frame, 0x800FB750u);
        const float blue_power = sst1init_fb630_power(
            x, 1.0f / blue_gamma, entry_r2, frame, 0x800FB78Cu);
        const float red_scaled = red_power * scale;
        const float green_scaled = green_power * scale;
        const float blue_scaled = blue_power * scale;
        const float red_adjusted = red_scaled * 255.0f + 0.5f;
        const float green_adjusted = green_scaled * 255.0f + 0.5f;
        const float blue_adjusted = blue_scaled * 255.0f + 0.5f;
        const int32_t red_result = (int32_t)(offset + red_adjusted);
        const int32_t green_result = (int32_t)(offset + green_adjusted);
        const int32_t blue_result = (int32_t)(offset + blue_adjusted);
        const uint32_t red = red_result > 255 ? 255u : (uint32_t)red_result;
        const uint32_t green = green_result > 255 ? 255u : (uint32_t)green_result;
        const uint32_t blue = blue_result > 255 ? 255u : (uint32_t)blue_result;
        const uint32_t table_index = index >> 3;
        const uint32_t word = (table_index << 24) | (red << 16) |
                              (green << 8) | blue;

        *GPTR(uint32_t, 0x80214688u + table_index * 4u) = word;
        sst1init_fb630_write32(board + 0x228u, word);
    }

    (void)sst1init_remaining_call1(0x800FC008u, board_address, entry_r2,
                                   0x800FB7ECu, frame);
    if ((*GPTR(uint32_t, frame + 0x34u) & 0x100u) != 0u) {
        const uint32_t status = sst1init_fb630_read32(board + 0x214u);
        sst1init_fb630_write32(board + 0x214u, status | 0x100u);
    }

    for (index = 0u; index < 8u; ++index)
        gdl_guest_gpr_out_set(saved_regs[index],
            sst1init_remaining_sx32(*GPTR(uint32_t, frame + 0x10u + index * 4u)));
    gdl_guest_gpr_out_set(31u,
        sst1init_remaining_sx32(*GPTR(uint32_t, frame + 0x30u)));
    gdl_guest_frame_release();
    return 1u;
}

static uint64_t sst1init_remaining_call2(gaddr target, uint64_t argument0,
                                         uint64_t argument1, uint64_t entry_r2,
                                         gaddr callsite_pc, gaddr callsite_sp)
{
    gdl_guest_regs regs = { 0 };
    regs.a[0] = (uint32_t)argument0;
    regs.a[1] = (uint32_t)argument1;
    regs.a64[0] = argument0;
    regs.a64[1] = argument1;
    regs.a64_mask = 3u;
    gdl_guest_call_at(target, &regs, entry_r2, callsite_pc, callsite_sp);
    return regs.v0_64;
}

static uint64_t sst1init_remaining_call3(gaddr target, uint64_t argument0,
                                         uint64_t argument1, uint64_t argument2,
                                         uint64_t entry_r2, gaddr callsite_pc,
                                         gaddr callsite_sp)
{
    gdl_guest_regs regs = { 0 };
    regs.a[0] = (uint32_t)argument0;
    regs.a[1] = (uint32_t)argument1;
    regs.a[2] = (uint32_t)argument2;
    regs.a64[0] = argument0;
    regs.a64[1] = argument1;
    regs.a64[2] = argument2;
    regs.a64_mask = 7u;
    gdl_guest_call_at(target, &regs, entry_r2, callsite_pc, callsite_sp);
    return regs.v0_64;
}

#define SST1INIT_FBD8C_FRAME_BYTES 0x28u
#define SST1INIT_FBA78_FRAME_BYTES 0x20u

/* 0x800FBD8C: optionally clear register +0x120, then require three
 * consecutive reads with status bit 0x200 clear before the unsigned limit. */
uint64_t sst1init_800fbd8c(uint64_t status_address, uint64_t initialize,
                           uint64_t poll_limit)
{
    GDL_SAVED_OWN(0x40000000u); /* raw SW/LW: fp (saved_width_own.py) */
    const uint32_t entry_fp = (uint32_t)gdl_guest_gpr_read64(30u);
    const uint32_t entry_ra = (uint32_t)gdl_guest_gpr_read64(31u);
    gaddr frame = gdl_guest_frame(SST1INIT_FBD8C_FRAME_BYTES);
    const uint32_t status_word = (uint32_t)status_address;
    const uint32_t initialize_word = (uint32_t)initialize;
    const uint32_t limit_word = (uint32_t)poll_limit;
    uint32_t iteration;
    uint32_t clear_count;
    uint32_t result;

    *GPTR(uint32_t, frame + 0x20u) = entry_fp;
    *GPTR(uint32_t, frame + 0x24u) = entry_ra;
    *GPTR(uint32_t, frame + 0x28u) = status_word;
    *GPTR(uint32_t, frame + 0x2Cu) = initialize_word;
    *GPTR(uint32_t, frame + 0x30u) = limit_word;
    *GPTR(uint32_t, frame + 0x18u) = status_word;

    if (*GPTR(uint32_t, frame + 0x2Cu) != 0u) {
        const uint32_t write_address = status_word + 0x120u;
        (void)sst1init_remaining_call2(
            0x800FC928u, sst1init_remaining_sx32(write_address), 0u,
            sst1init_remaining_sx32(write_address), 0x800FBDD4u, frame);
    }

    *GPTR(uint32_t, frame + 0x14u) = 0u;
    *GPTR(uint32_t, frame + 0x10u) = 0u;
    for (;;) {
        iteration = *GPTR(uint32_t, frame + 0x14u) + 1u;
        *GPTR(uint32_t, frame + 0x14u) = iteration;
        if (iteration >= *GPTR(uint32_t, frame + 0x30u))
            break;

        {
            const uint32_t address_home = *GPTR(uint32_t, frame + 0x28u);
            const uint32_t status = (uint32_t)sst1init_remaining_call1(
                0x800FC0C4u, sst1init_remaining_sx32(address_home), 1u,
                0x800FBE10u, frame);
            if ((status & 0x200u) != 0u) {
                *GPTR(uint32_t, frame + 0x10u) = 0u;
                continue;
            }
        }

        clear_count = *GPTR(uint32_t, frame + 0x10u) + 1u;
        *GPTR(uint32_t, frame + 0x10u) = clear_count;
        if (clear_count >= 3u)
            break;
    }

    result = *GPTR(uint32_t, frame + 0x14u) <
             *GPTR(uint32_t, frame + 0x30u) ? 1u : 0u;
    gdl_guest_gpr_out_set(30u,
        sst1init_remaining_sx32(*GPTR(uint32_t, frame + 0x20u)));
    gdl_guest_gpr_out_set(31u,
        sst1init_remaining_sx32(*GPTR(uint32_t, frame + 0x24u)));
    gdl_guest_frame_release();
    return (uint64_t)result;
}

/* 0x800FBA78: locate the board descriptor, wait for its status, then wait
 * for the optional secondary status address stored at descriptor +0xC4. */
uint64_t sst1init_800fba78(uint64_t board_code, uint64_t poll_limit)
{
    GDL_SAVED_OWN(0x40000000u); /* raw SW/LW: fp (saved_width_own.py) */
    const uint32_t entry_fp = (uint32_t)gdl_guest_gpr_read64(30u);
    const uint32_t entry_ra = (uint32_t)gdl_guest_gpr_read64(31u);
    gaddr frame = gdl_guest_frame(SST1INIT_FBA78_FRAME_BYTES);
    const uint32_t board_word = (uint32_t)board_code;
    const uint32_t limit_word = (uint32_t)poll_limit;
    uint32_t board_home;
    uint32_t record;
    uint32_t second_address;
    uint32_t wait_result;
    uint32_t result = 0u;

    *GPTR(uint32_t, frame + 0x1Cu) = entry_ra;
    *GPTR(uint32_t, frame + 0x18u) = entry_fp;
    *GPTR(uint32_t, frame + 0x20u) = board_word;
    *GPTR(uint32_t, frame + 0x24u) = limit_word;
    board_home = *GPTR(uint32_t, frame + 0x20u);

    if (board_home != 0u) {
        wait_result = (uint32_t)sst1init_remaining_call1(
            0x8010D18Cu, sst1init_remaining_sx32(board_home),
            sst1init_remaining_sx32(board_home), 0x800FBAB4u, frame);
        if (wait_result != 0u) {
            record = GVAR(gaddr, 0x8021D404u);
            second_address = *GPTR(uint32_t, record + 0xC4u);
            if (second_address == 0u) {
                wait_result = (uint32_t)sst1init_remaining_call3(
                    0x800FBD8Cu, sst1init_remaining_sx32(board_home), 1u,
                    sst1init_remaining_sx32(limit_word),
                    sst1init_remaining_sx32(record), 0x800FBAF0u, frame);
                *GPTR(uint32_t, frame + 0x10u) = wait_result;
            } else {
                wait_result = (uint32_t)sst1init_remaining_call3(
                    0x800FBD8Cu, sst1init_remaining_sx32(board_home), 1u,
                    sst1init_remaining_sx32(limit_word),
                    sst1init_remaining_sx32(record), 0x800FBB10u, frame);
                if (wait_result != 0u) {
                    record = GVAR(gaddr, 0x8021D404u);
                    second_address = *GPTR(uint32_t, record + 0xC4u);
                    wait_result = (uint32_t)sst1init_remaining_call3(
                        0x800FBD8Cu,
                        sst1init_remaining_sx32(second_address), 0u,
                        sst1init_remaining_sx32(limit_word),
                        sst1init_remaining_sx32(record), 0x800FBB40u, frame);
                    *GPTR(uint32_t, frame + 0x10u) = wait_result;
                } else {
                    goto fba78_return;
                }
            }

            result = *GPTR(uint32_t, frame + 0x10u) != 0u ? 1u : 0u;
        }
    }

fba78_return:
    gdl_guest_gpr_out_set(30u,
        sst1init_remaining_sx32(*GPTR(uint32_t, frame + 0x18u)));
    gdl_guest_gpr_out_set(31u,
        sst1init_remaining_sx32(*GPTR(uint32_t, frame + 0x1Cu)));
    gdl_guest_frame_release();
    return (uint64_t)result;
}

#define SST1INIT_FBCCC_FRAME_BYTES 0x20u
#define SST1INIT_FBB88_FRAME_BYTES 0x18u

/* 0x800FBCCC: optionally clear +0x120, then poll until three consecutive
 * samples have status bit 0x200 clear. The target has no timeout argument. */
uint64_t sst1init_800fbccc(uint64_t status_address, uint64_t initialize)
{
    GDL_SAVED_OWN(0x40000000u); /* raw SW/LW: fp (saved_width_own.py) */
    const uint32_t entry_fp = (uint32_t)gdl_guest_gpr_read64(30u);
    const uint32_t entry_ra = (uint32_t)gdl_guest_gpr_read64(31u);
    gaddr frame = gdl_guest_frame(SST1INIT_FBCCC_FRAME_BYTES);
    const uint32_t address_word = (uint32_t)status_address;
    const uint32_t initialize_word = (uint32_t)initialize;
    uint64_t entry_r2 = 0u;
    uint32_t clear_count;

    *GPTR(uint32_t, frame + 0x18u) = entry_fp;
    *GPTR(uint32_t, frame + 0x1Cu) = entry_ra;
    *GPTR(uint32_t, frame + 0x20u) = address_word;
    *GPTR(uint32_t, frame + 0x24u) = initialize_word;
    *GPTR(uint32_t, frame + 0x14u) = address_word;

    if (*GPTR(uint32_t, frame + 0x24u) != 0u) {
        const uint32_t write_address =
            *GPTR(uint32_t, frame + 0x14u) + 0x120u;
        entry_r2 = sst1init_remaining_call2(
            0x800FC928u, sst1init_remaining_sx32(write_address), 0u,
            sst1init_remaining_sx32(write_address), 0x800FBD08u, frame);
    }

    *GPTR(uint32_t, frame + 0x10u) = 0u;
    for (;;) {
        const uint32_t address_home = *GPTR(uint32_t, frame + 0x20u);
        const uint64_t status = sst1init_remaining_call1(
            0x800FC0C4u, sst1init_remaining_sx32(address_home),
            entry_r2, 0x800FBD28u, frame);

        if (((uint32_t)status & 0x200u) != 0u) {
            *GPTR(uint32_t, frame + 0x10u) = 0u;
            entry_r2 = status;
            continue;
        }

        clear_count = *GPTR(uint32_t, frame + 0x10u) + 1u;
        *GPTR(uint32_t, frame + 0x10u) = clear_count;
        entry_r2 = clear_count < 3u ? 1u : 0u;
        if (clear_count >= 3u)
            break;
    }

    gdl_guest_gpr_out_set(30u,
        sst1init_remaining_sx32(*GPTR(uint32_t, frame + 0x18u)));
    gdl_guest_gpr_out_set(31u,
        sst1init_remaining_sx32(*GPTR(uint32_t, frame + 0x1Cu)));
    gdl_guest_frame_release();
    return entry_r2;
}

/* 0x800FBB88: validate the board, then select either the six-clear FBI wait
 * or the three-consecutive-bit-0x200-clear helper for primary/secondary ports. */
uint64_t sst1init_800fbb88(uint64_t board_address)
{
    GDL_SAVED_OWN(0x40000000u); /* raw SW/LW: fp (saved_width_own.py) */
    const uint32_t entry_fp = (uint32_t)gdl_guest_gpr_read64(30u);
    const uint32_t entry_ra = (uint32_t)gdl_guest_gpr_read64(31u);
    gaddr frame = gdl_guest_frame(SST1INIT_FBB88_FRAME_BYTES);
    uint32_t board_word = (uint32_t)board_address;
    uint32_t lookup_result = 0u;
    uint32_t result = 0u;

    *GPTR(uint32_t, frame + 0x10u) = entry_fp;
    *GPTR(uint32_t, frame + 0x14u) = entry_ra;
    *GPTR(uint32_t, frame + 0x18u) = board_word;
    board_word = *GPTR(uint32_t, frame + 0x18u);

    if (board_word != 0u) {
        lookup_result = (uint32_t)sst1init_remaining_call1(
            0x8010D18Cu, sst1init_remaining_sx32(board_word),
            sst1init_remaining_sx32(board_word), 0x800FBBB8u, frame);
        if (lookup_result != 0u) {
            if (GVAR(uint32_t, 0x8021D3ECu) != 0u) {
                result = 1u;
            } else {
                const uint32_t record_word =
                    (uint32_t)GVAR(gaddr, 0x8021D404u);
                const uint32_t state_value =
                    *GPTR(uint32_t, record_word + 0x5Cu);
                const uint32_t second_address =
                    *GPTR(uint32_t, record_word + 0xC4u);

                if (state_value != 0u) {
                    const gaddr first_pc = second_address != 0u
                        ? 0x800FBC30u : 0x800FBC1Cu;
                    (void)sst1init_remaining_call1(
                        0x800FBEA0u,
                        sst1init_remaining_sx32(board_word),
                        sst1init_remaining_sx32(record_word), first_pc, frame);
                    if (second_address != 0u) {
                        (void)sst1init_remaining_call1(
                            0x800FBEA0u,
                            sst1init_remaining_sx32(second_address),
                            sst1init_remaining_sx32(record_word),
                            0x800FBC44u, frame);
                    }
                } else {
                    const gaddr first_pc = second_address != 0u
                        ? 0x800FBC88u : 0x800FBC70u;
                    (void)sst1init_remaining_call2(
                        0x800FBCCCu,
                        sst1init_remaining_sx32(board_word), 0u,
                        sst1init_remaining_sx32(record_word), first_pc, frame);
                    if (second_address != 0u) {
                        (void)sst1init_remaining_call2(
                            0x800FBCCCu,
                            sst1init_remaining_sx32(second_address), 0u,
                            sst1init_remaining_sx32(record_word),
                            0x800FBCA0u, frame);
                    }
                }
                result = 1u;
            }
        }
    }

    gdl_guest_gpr_out_set(30u,
        sst1init_remaining_sx32(*GPTR(uint32_t, frame + 0x10u)));
    gdl_guest_gpr_out_set(31u,
        sst1init_remaining_sx32(*GPTR(uint32_t, frame + 0x14u)));
    gdl_guest_frame_release();
    return (uint64_t)result;
}

#define SST1INIT_FD584_FRAME_BYTES 0x20u
#define SST1INIT_FD4AC_FRAME_BYTES 0x18u
#define SST1INIT_FD7AC_FRAME_BYTES 0x20u
#define SST1INIT_FD6C8_FRAME_BYTES 0x18u

/* 0x800FD584: inspect the command register and, when permitted, mark the
 * descriptor active, clear status bit 0x200, then perform three status waits. */
uint64_t sst1init_800fd584(uint64_t board_address)
{
    GDL_SAVED_OWN(0x40000000u); /* raw SW/LW: fp (saved_width_own.py) */
    const uint32_t entry_fp = (uint32_t)gdl_guest_gpr_read64(30u);
    const uint32_t entry_ra = (uint32_t)gdl_guest_gpr_read64(31u);
    gaddr frame = gdl_guest_frame(SST1INIT_FD584_FRAME_BYTES);
    const uint32_t board_word = (uint32_t)board_address;
    uint32_t lookup_result = 0u;
    uint32_t result = 0u;

    *GPTR(uint32_t, frame + 0x18u) = entry_fp;
    *GPTR(uint32_t, frame + 0x1Cu) = entry_ra;
    *GPTR(uint32_t, frame + 0x20u) = board_word;
    *GPTR(uint32_t, frame + 0x10u) = board_word;

    if (*GPTR(uint32_t, frame + 0x10u) != 0u) {
        lookup_result = (uint32_t)sst1init_remaining_call1(
            0x8010D18Cu, sst1init_remaining_sx32(board_word),
            sst1init_remaining_sx32(board_word), 0x800FD5BCu, frame);
        if (lookup_result != 0u) {
            const uint32_t address = board_word + 0x24Cu;
            const uint64_t first_status = sst1init_remaining_call1(
                0x800FCAC0u, sst1init_remaining_sx32(address),
                sst1init_remaining_sx32(address), 0x800FD5E4u, frame);
            const uint32_t record_word =
                (uint32_t)GVAR(gaddr, 0x8021D404u);
            const uint32_t state58 = *GPTR(uint32_t, record_word + 0x58u);

            if (((uint32_t)first_status & 0x100u) == 0u && state58 == 0u) {
                result = 1u;
            } else if (*GPTR(uint32_t, record_word + 0x5Cu) != 0u) {
                result = 1u;
            } else {
                uint64_t entry_r2;
                const uint64_t second_status = sst1init_remaining_call1(
                    0x800FCAC0u, sst1init_remaining_sx32(address),
                    sst1init_remaining_sx32(address), 0x800FD658u, frame);
                const uint64_t write_value = second_status &
                    ~UINT64_C(0x200);
                uint64_t write_result;

                *GPTR(uint32_t, record_word + 0x5Cu) = 1u;
                write_result = sst1init_remaining_call2(
                    0x800FC928u, sst1init_remaining_sx32(address),
                    sst1init_remaining_sx32((uint32_t)write_value),
                    write_value, 0x800FD678u, frame);
                entry_r2 = write_result;
                entry_r2 = sst1init_remaining_call1(
                    0x800FC0C4u, sst1init_remaining_sx32(board_word),
                    entry_r2, 0x800FD684u, frame);
                entry_r2 = sst1init_remaining_call1(
                    0x800FC0C4u, sst1init_remaining_sx32(board_word),
                    entry_r2, 0x800FD690u, frame);
                (void)sst1init_remaining_call1(
                    0x800FC0C4u, sst1init_remaining_sx32(board_word),
                    entry_r2, 0x800FD69Cu, frame);
                result = 1u;
            }
        }
    }

    gdl_guest_gpr_out_set(30u,
        sst1init_remaining_sx32(*GPTR(uint32_t, frame + 0x18u)));
    gdl_guest_gpr_out_set(31u,
        sst1init_remaining_sx32(*GPTR(uint32_t, frame + 0x1Cu)));
    gdl_guest_frame_release();
    return (uint64_t)result;
}

/* 0x800FD4AC: perform the board readiness wait, configure the primary port,
 * and configure the descriptor's optional secondary port. */
uint64_t sst1init_800fd4ac(uint64_t board_address)
{
    GDL_SAVED_OWN(0x40000000u); /* raw SW/LW: fp (saved_width_own.py) */
    const uint32_t entry_fp = (uint32_t)gdl_guest_gpr_read64(30u);
    const uint32_t entry_ra = (uint32_t)gdl_guest_gpr_read64(31u);
    gaddr frame = gdl_guest_frame(SST1INIT_FD4AC_FRAME_BYTES);
    const uint32_t board_word = (uint32_t)board_address;
    uint64_t result = 0u;

    *GPTR(uint32_t, frame + 0x10u) = entry_fp;
    *GPTR(uint32_t, frame + 0x14u) = entry_ra;
    *GPTR(uint32_t, frame + 0x18u) = board_word;

    if (*GPTR(uint32_t, frame + 0x18u) != 0u) {
        const uint64_t lookup_result = sst1init_remaining_call1(
            0x8010D18Cu, sst1init_remaining_sx32(board_word),
            sst1init_remaining_sx32(board_word), 0x800FD4DCu, frame);
        if ((uint32_t)lookup_result != 0u) {
            const uint64_t ready_result = sst1init_remaining_call1(
                0x800FB934u, sst1init_remaining_sx32(board_word),
                lookup_result, 0x800FD4FCu, frame);
            const uint64_t first_result = sst1init_remaining_call1(
                0x800FD584u, sst1init_remaining_sx32(board_word),
                ready_result, 0x800FD508u, frame);
            if ((uint32_t)first_result != 0u) {
                const uint32_t record_word =
                    (uint32_t)GVAR(gaddr, 0x8021D404u);
                const uint32_t second_address =
                    *GPTR(uint32_t, record_word + 0xC4u);
                if (second_address == 0u) {
                    result = 1u;
                } else {
                    const uint64_t second_result =
                        sst1init_remaining_call1(
                            0x800FD584u,
                            sst1init_remaining_sx32(second_address),
                            sst1init_remaining_sx32(record_word),
                            0x800FD544u, frame);
                    result = (uint32_t)second_result != 0u ? 1u : 0u;
                }
            }
        }
    }

    gdl_guest_gpr_out_set(30u,
        sst1init_remaining_sx32(*GPTR(uint32_t, frame + 0x10u)));
    gdl_guest_gpr_out_set(31u,
        sst1init_remaining_sx32(*GPTR(uint32_t, frame + 0x14u)));
    gdl_guest_frame_release();
    return result;
}

/* 0x800FD7AC: when descriptor state is active, set bit 0x200, clear the
 * descriptor state, then perform three status waits. */
uint64_t sst1init_800fd7ac(uint64_t board_address)
{
    GDL_SAVED_OWN(0x40000000u); /* raw SW/LW: fp (saved_width_own.py) */
    const uint32_t entry_fp = (uint32_t)gdl_guest_gpr_read64(30u);
    const uint32_t entry_ra = (uint32_t)gdl_guest_gpr_read64(31u);
    gaddr frame = gdl_guest_frame(SST1INIT_FD7AC_FRAME_BYTES);
    const uint32_t board_word = (uint32_t)board_address;
    uint32_t lookup_result = 0u;
    uint32_t result = 0u;

    *GPTR(uint32_t, frame + 0x18u) = entry_fp;
    *GPTR(uint32_t, frame + 0x1Cu) = entry_ra;
    *GPTR(uint32_t, frame + 0x20u) = board_word;
    *GPTR(uint32_t, frame + 0x10u) = board_word;

    if (*GPTR(uint32_t, frame + 0x10u) != 0u) {
        lookup_result = (uint32_t)sst1init_remaining_call1(
            0x8010D18Cu, sst1init_remaining_sx32(board_word),
            sst1init_remaining_sx32(board_word), 0x800FD7E4u, frame);
        if (lookup_result != 0u) {
            const uint32_t record_word =
                (uint32_t)GVAR(gaddr, 0x8021D404u);
            const uint32_t state58 = *GPTR(uint32_t, record_word + 0x58u);

            if (state58 != 0u &&
                *GPTR(uint32_t, record_word + 0x5Cu) != 0u) {
                const uint32_t address = board_word + 0x24Cu;
                const uint64_t status = sst1init_remaining_call1(
                    0x800FCAC0u, sst1init_remaining_sx32(address),
                    sst1init_remaining_sx32(address), 0x800FD848u, frame);
                const uint64_t write_value = status | UINT64_C(0x200);
                uint64_t entry_r2 = sst1init_remaining_call2(
                    0x800FC928u, sst1init_remaining_sx32(address),
                    sst1init_remaining_sx32((uint32_t)write_value),
                    write_value, 0x800FD868u, frame);

                *GPTR(uint32_t, record_word + 0x5Cu) = 0u;
                entry_r2 = sst1init_remaining_call1(
                    0x800FC0C4u, sst1init_remaining_sx32(board_word),
                    entry_r2, 0x800FD880u, frame);
                entry_r2 = sst1init_remaining_call1(
                    0x800FC0C4u, sst1init_remaining_sx32(board_word),
                    entry_r2, 0x800FD88Cu, frame);
                (void)sst1init_remaining_call1(
                    0x800FC0C4u, sst1init_remaining_sx32(board_word),
                    entry_r2, 0x800FD898u, frame);
            }
            result = 1u;
        }
    }

    gdl_guest_gpr_out_set(30u,
        sst1init_remaining_sx32(*GPTR(uint32_t, frame + 0x18u)));
    gdl_guest_gpr_out_set(31u,
        sst1init_remaining_sx32(*GPTR(uint32_t, frame + 0x1Cu)));
    gdl_guest_frame_release();
    return (uint64_t)result;
}

/* 0x800FD6C8: wait for readiness, process secondary then primary status, and
 * wait for readiness again after the primary path succeeds. */
uint64_t sst1init_800fd6c8(uint64_t board_address)
{
    GDL_SAVED_OWN(0x40000000u); /* raw SW/LW: fp (saved_width_own.py) */
    const uint32_t entry_fp = (uint32_t)gdl_guest_gpr_read64(30u);
    const uint32_t entry_ra = (uint32_t)gdl_guest_gpr_read64(31u);
    gaddr frame = gdl_guest_frame(SST1INIT_FD6C8_FRAME_BYTES);
    const uint32_t board_word = (uint32_t)board_address;
    uint64_t result = 0u;

    *GPTR(uint32_t, frame + 0x10u) = entry_fp;
    *GPTR(uint32_t, frame + 0x14u) = entry_ra;
    *GPTR(uint32_t, frame + 0x18u) = board_word;

    if (*GPTR(uint32_t, frame + 0x18u) != 0u) {
        const uint64_t lookup_result = sst1init_remaining_call1(
            0x8010D18Cu, sst1init_remaining_sx32(board_word),
            sst1init_remaining_sx32(board_word), 0x800FD6F8u, frame);
        if ((uint32_t)lookup_result != 0u) {
            (void)sst1init_remaining_call1(
                0x800FB934u, sst1init_remaining_sx32(board_word),
                lookup_result, 0x800FD718u, frame);
            const uint32_t record_word =
                (uint32_t)GVAR(gaddr, 0x8021D404u);
            const uint32_t second_address =
                *GPTR(uint32_t, record_word + 0xC4u);
            uint64_t primary_r2 = sst1init_remaining_sx32(record_word);
            uint32_t continue_primary = 1u;

            if (second_address != 0u) {
                const uint64_t second_result = sst1init_remaining_call1(
                    0x800FD7ACu,
                    sst1init_remaining_sx32(second_address),
                    sst1init_remaining_sx32(record_word),
                    0x800FD740u, frame);
                if ((uint32_t)second_result == 0u)
                    continue_primary = 0u;
                else
                    primary_r2 = second_result;
            }

            if (continue_primary != 0u) {
                const uint64_t first_result = sst1init_remaining_call1(
                    0x800FD7ACu, sst1init_remaining_sx32(board_word),
                    primary_r2, 0x800FD760u, frame);
                if ((uint32_t)first_result != 0u) {
                    (void)sst1init_remaining_call1(
                        0x800FB934u,
                        sst1init_remaining_sx32(board_word), first_result,
                        0x800FD780u, frame);
                    result = 1u;
                }
            }
        }
    }

    gdl_guest_gpr_out_set(30u,
        sst1init_remaining_sx32(*GPTR(uint32_t, frame + 0x10u)));
    gdl_guest_gpr_out_set(31u,
        sst1init_remaining_sx32(*GPTR(uint32_t, frame + 0x14u)));
    gdl_guest_frame_release();
    return result;
}


/* Four qualified SST1 targets; raw extents and receipt are recorded per module. */
#define SST1INIT_FDE14_FRAME_BYTES 0x20u
static uint64_t sst1init_fde14_write32(uint32_t address, uint32_t value,
                                       uint64_t entry_r2,
                                       gaddr callsite_pc, gaddr frame)
{
    return sst1init_remaining_call2(
        0x800FC928u, sst1init_remaining_sx32(address),
        sst1init_remaining_sx32(value), entry_r2, callsite_pc, frame);
}

uint64_t sst1init_800fde14(uint64_t board_arg, uint64_t mode_arg,
                           uint64_t color_arg)
{
    GDL_SAVED_OWN(0x40000000u); /* raw SW/LW: fp (saved_width_own.py) */
    static const uint32_t colors[8] = {
        0x00FF0000u, 0x0000FFFFu, 0x00F0F0F0u, 0x000F0F0Fu,
        0x0055AA55u, 0x00AA55AAu, 0x005A5A5Au, 0x00A5A5A5u
    };
    static const gaddr color_callsites[8] = {
        0x800FE010u, 0x800FE024u, 0x800FE03Cu, 0x800FE054u,
        0x800FE06Cu, 0x800FE084u, 0x800FE09Cu, 0x800FE0B4u
    };
    const uint32_t entry_fp = (uint32_t)gdl_guest_gpr_read64(30u);
    const uint32_t entry_ra = (uint32_t)gdl_guest_gpr_read64(31u);
    gaddr frame = gdl_guest_frame(SST1INIT_FDE14_FRAME_BYTES);
    const uint32_t board = (uint32_t)board_arg;
    const uint32_t mode = (uint32_t)mode_arg;
    const uint32_t color = (uint32_t)color_arg;
    uint32_t record;
    uint32_t descriptor_color;
    uint32_t register_address;
    uint32_t final_value;
    uint32_t result = 0u;
    uint64_t last_r2;

    *GPTR(uint32_t, frame + 0x18u) = entry_fp;
    *GPTR(uint32_t, frame + 0x1Cu) = entry_ra;
    *GPTR(uint32_t, frame + 0x20u) = board;
    *GPTR(uint32_t, frame + 0x24u) = mode;
    *GPTR(uint32_t, frame + 0x28u) = color;

    last_r2 = sst1init_remaining_call1(
        0x8010D18Cu, sst1init_remaining_sx32(board),
        sst1init_remaining_sx32(board), 0x800FDE44u, frame);
    if ((uint32_t)last_r2 == 0u)
        goto fde14_return;

    last_r2 = sst1init_fde14_write32(board + 0x304u, 0u,
        sst1init_remaining_sx32(board + 0x304u), 0x800FDE70u, frame);
    last_r2 = sst1init_fde14_write32(board + 0x308u, 0u,
        sst1init_remaining_sx32(board + 0x308u), 0x800FDE88u, frame);
    last_r2 = sst1init_fde14_write32(board + 0x30Cu, 0u,
        sst1init_remaining_sx32(board + 0x30Cu), 0x800FDEA0u, frame);
    last_r2 = sst1init_fde14_write32(board + 0x108u, 0u,
        sst1init_remaining_sx32(board + 0x108u), 0x800FDEB8u, frame);
    last_r2 = sst1init_fde14_write32(board + 0x10Cu, 0u,
        sst1init_remaining_sx32(board + 0x10Cu), 0x800FDED0u, frame);
    last_r2 = sst1init_fde14_write32(board + 0x110u, 2u,
        sst1init_remaining_sx32(board + 0x110u), 0x800FDEE8u, frame);
    last_r2 = sst1init_fde14_write32(board + 0x104u, 0x08000001u,
        sst1init_remaining_sx32(board + 0x104u), 0x800FDF04u, frame);
    last_r2 = sst1init_fde14_write32(board + 0x00800000u, 0u,
        sst1init_remaining_sx32(board + 0x00800000u), 0x800FDF24u, frame);
    last_r2 = sst1init_fde14_write32(board + 0x00A00000u, 0u,
        sst1init_remaining_sx32(board + 0x00A00000u), 0x800FDF44u, frame);
    last_r2 = sst1init_fde14_write32(board + 0x00C00000u, 0u,
        sst1init_remaining_sx32(board + 0x00C00000u), 0x800FDF64u, frame);

    register_address = board + (0x800u << (mode & 31u)) + 0x320u;
    record = GVAR(gaddr, 0x8021D404u);
    descriptor_color = *GPTR(uint32_t,
        record + (mode << 2) + 0xACu);
    last_r2 = sst1init_fde14_write32(register_address,
        (descriptor_color & 0xFFFF0FFFu) | (color << 12),
        sst1init_remaining_sx32(register_address), 0x800FDFC0u, frame);

    last_r2 = sst1init_remaining_call2(
        0x800FBA78u, sst1init_remaining_sx32(board), 0x2710u,
        last_r2, 0x800FDFD0u, frame);
    if ((uint32_t)last_r2 == 0u)
        goto fde14_return;

    last_r2 = sst1init_fde14_write32(board + 0x120u, 3u,
        sst1init_remaining_sx32(board + 0x120u), 0x800FDFFCu, frame);
    for (uint32_t index = 0u; index < 8u; ++index) {
        last_r2 = sst1init_remaining_call3(
            0x800FE12Cu, sst1init_remaining_sx32(board),
            sst1init_remaining_sx32(mode),
            sst1init_remaining_sx32(colors[index]), last_r2,
            color_callsites[index], frame);
    }

    last_r2 = sst1init_remaining_call2(
        0x800FBA78u, sst1init_remaining_sx32(board), 0x2710u,
        last_r2, 0x800FE0C4u, frame);
    if ((uint32_t)last_r2 == 0u)
        goto fde14_return;

    register_address = board + 0x150u;
    final_value = (uint32_t)sst1init_remaining_call1(
        0x800FCAC0u, sst1init_remaining_sx32(register_address),
        sst1init_remaining_sx32(register_address), 0x800FE0ECu, frame);
    if (final_value != 0u)
        result = 0u;
    else
        result = 1u;

fde14_return:
    gdl_guest_gpr_out_set(30u,
        sst1init_remaining_sx32(*GPTR(uint32_t, frame + 0x18u)));
    gdl_guest_gpr_out_set(31u,
        sst1init_remaining_sx32(*GPTR(uint32_t, frame + 0x1Cu)));
    gdl_guest_frame_release();
    return (uint64_t)result;
}

#define SST1INIT_FB3E4_FRAME_BYTES 0x18u

/* 0x800FB3E4: reject a read-only request or dispatch one PCI config write. */


uint64_t sst1init_800fe400(uint64_t register_base, uint64_t x_arg,
                           uint64_t y_arg, uint64_t extent_arg)
{
    GDL_SAVED_OWN(0x40000000u); /* raw SW/LW: fp (saved_width_own.py) */
    const uint32_t entry_fp = (uint32_t)gdl_guest_gpr_read64(30u);
    const uint32_t entry_ra = (uint32_t)gdl_guest_gpr_read64(31u);
    gaddr frame = gdl_guest_frame(0x20u);
    const uint32_t base = (uint32_t)register_base;
    const uint32_t x = (uint32_t)x_arg;
    const uint32_t y = (uint32_t)y_arg;
    const uint32_t extent = (uint32_t)extent_arg;
    const uint32_t right = x + extent;
    const uint32_t bottom = y + extent;
    uint64_t result;

    *GPTR(uint32_t, frame + 0x20u) = base;
    *GPTR(uint32_t, frame + 0x24u) = x;
    *GPTR(uint32_t, frame + 0x28u) = y;
    *GPTR(uint32_t, frame + 0x2Cu) = extent;
    *GPTR(uint32_t, frame + 0x18u) = entry_fp;
    *GPTR(uint32_t, frame + 0x1Cu) = entry_ra;

    result = sst1InitWrite32(base + 0x08u, x << 4);
    result = sst1InitWrite32(base + 0x0Cu, y << 4);
    result = sst1InitWrite32(base + 0x10u, right << 4);
    result = sst1InitWrite32(base + 0x14u, y << 4);
    result = sst1InitWrite32(base + 0x18u, right << 4);
    result = sst1InitWrite32(base + 0x1Cu, bottom << 4);
    result = sst1InitWrite32(base + 0x34u, 0u);
    result = sst1InitWrite32(base + 0x38u, 0u);
    result = sst1InitWrite32(base + 0x3Cu, 0u);
    result = sst1InitWrite32(base + 0x20u, 0x000FF000u);
    result = sst1InitWrite32(base + 0x24u, 0u);
    result = sst1InitWrite32(base + 0x28u, 0u);
    result = sst1InitWrite32(base + 0x54u, 0u);
    result = sst1InitWrite32(base + 0x58u, 0u);
    result = sst1InitWrite32(base + 0x5Cu, 0u);
    result = sst1InitWrite32(base + 0x74u, 0u);
    result = sst1InitWrite32(base + 0x78u, 0u);
    result = sst1InitWrite32(base + 0x7Cu, 0u);
    result = sst1InitWrite32(base + 0x80u, 0u);
    result = sst1InitWrite32(base + 0x10u, x << 4);
    result = sst1InitWrite32(base + 0x14u, bottom << 4);
    result = sst1InitWrite32(base + 0x80u, UINT32_MAX);

    gdl_guest_gpr_out_set(30u,
        sst1init_remaining_sx32(*GPTR(uint32_t, frame + 0x18u)));
    gdl_guest_gpr_out_set(31u,
        sst1init_remaining_sx32(*GPTR(uint32_t, frame + 0x1Cu)));
    gdl_guest_frame_release();
    return result;
}

/* 0x800FE12C rearranges packed color fields and initializes color/clip state. */
uint64_t sst1init_800fe12c(uint64_t board_address, uint64_t mode_arg,
                           uint64_t color_arg)
{
    GDL_SAVED_OWN(0x40000000u); /* raw SW/LW: fp (saved_width_own.py) */
    const uint32_t entry_fp = (uint32_t)gdl_guest_gpr_read64(30u);
    const uint32_t entry_ra = (uint32_t)gdl_guest_gpr_read64(31u);
    gaddr frame = gdl_guest_frame(0x28u);
    const uint32_t board = (uint32_t)board_address;
    const uint32_t mode = (uint32_t)mode_arg;
    const uint32_t color = (uint32_t)color_arg;
    const uint32_t channels = ((color >> 2) & 0x3Fu) |
        (((color >> 10) & 0x3Fu) << 6) |
        (((color >> 18) & 0x3Fu) << 12) |
        (((color >> 26) & 0x3Fu) << 18);
    const uint32_t rotated = (((channels & 0x3Fu) << 2) |
        ((channels >> 4) & 0x3u) |
        (((channels >> 6) & 0x3Fu) << 10) |
        (((channels >> 10) & 0x3u) << 8) |
        (((channels >> 12) & 0x3Fu) << 18) |
        (((channels >> 16) & 0x3u) << 16) |
        (((channels >> 18) & 0x3Fu) << 26) |
        (((channels >> 22) & 0x3u) << 24)) & 0x00FFFFFFu;
    const uint32_t ordinary = ((color >> 2) & 0x3Fu) |
        (((color >> 10) & 0x3Fu) << 6) |
        (((color >> 18) & 0x3Fu) << 12) |
        (((color >> 26) & 0x3Fu) << 18);
    uint64_t result;

    *GPTR(uint32_t, frame + 0x28u) = board;
    *GPTR(uint32_t, frame + 0x2Cu) = mode;
    *GPTR(uint32_t, frame + 0x30u) = color;
    *GPTR(uint32_t, frame + 0x20u) = entry_fp;
    *GPTR(uint32_t, frame + 0x24u) = entry_ra;

    (void)sst1InitWrite32(board + 0x134u, rotated);
    (void)sst1InitWrite32(board + 0x138u, rotated | 0x1F000000u);
    if (mode == 0u) {
        (void)sst1InitWrite32(board + 0x300u, 0x04041600u);
    } else if (mode == 1u) {
        (void)sst1InitWrite32(board + 0xB00u, 0x600u);
        (void)sst1InitWrite32(board + 0x1300u, 0x04041600u);
        (void)sst1InitWrite32(board + 0x2300u, 0x04041600u);
    } else {
        (void)sst1InitWrite32(board + 0xB00u, 0x600u);
        (void)sst1InitWrite32(board + 0x1300u, 0x600u);
        (void)sst1InitWrite32(board + 0x2300u, 0x04041600u);
    }
    (void)sst1InitWrite32(board + 0x334u, ordinary | 0x80000000u);
    result = sst1init_800fe400(board, 0u, 0u, 0x80u);
    gdl_guest_gpr_out_set(30u,
        sst1init_remaining_sx32(*GPTR(uint32_t, frame + 0x20u)));
    gdl_guest_gpr_out_set(31u,
        sst1init_remaining_sx32(*GPTR(uint32_t, frame + 0x24u)));
    gdl_guest_frame_release();
    return result;
}

/* 0x800FC114 initializes the board's engine registers after status polling. */
uint64_t sst1init_800fc114(uint64_t board_address)
{
    GDL_SAVED_OWN(0x40000000u); /* raw SW/LW: fp (saved_width_own.py) */
    const uint32_t entry_fp = (uint32_t)gdl_guest_gpr_read64(30u);
    const uint32_t entry_ra = (uint32_t)gdl_guest_gpr_read64(31u);
    gaddr frame = gdl_guest_frame(0x28u);
    const uint32_t board = (uint32_t)board_address;
    uint32_t mode;
    uint32_t count;
    uint32_t status;
    uint32_t timer;
    uint64_t last_write = 0u;
    uint64_t final_entry_r2;

    *GPTR(uint32_t, frame + 0x20u) = entry_fp;
    *GPTR(uint32_t, frame + 0x24u) = entry_ra;
    *GPTR(uint32_t, frame + 0x28u) = board;
    *GPTR(uint32_t, frame + 0x10u) = board;

    (void)sst1init_remaining_call1(
        0x800FB934u, sst1init_remaining_sx32(board),
        sst1init_remaining_sx32(board), 0x800FC14Cu, frame);
    status = (uint32_t)sst1InitRead32(
        *GPTR(uint32_t, frame + 0x10u));
    mode = (status & 0xC00u) >> 10;
    *GPTR(uint32_t, frame + 0x14u) = mode;

    for (;;) {
        status = (uint32_t)sst1InitRead32(
            *GPTR(uint32_t, frame + 0x10u));
        if ((status & 0x40u) == 0u)
            continue;
        timer = (uint32_t)sst1InitRead32(
            *GPTR(uint32_t, frame + 0x10u) + 0x204u);
        if ((timer & 0xFFFu) >= 0x65u)
            continue;
        timer = (uint32_t)sst1InitRead32(
            *GPTR(uint32_t, frame + 0x10u) + 0x204u);
        if ((timer & 0xFFFu) < 0xAu)
            continue;
        break;
    }

    last_write = sst1InitWrite32(board + 0x128u, 1u);
    last_write = sst1InitWrite32(board + 0x120u, 0u);
    *GPTR(uint32_t, frame + 0x18u) = 0u;
    for (count = 0u; count < 17u; ++count) {
        *GPTR(uint32_t, frame + 0x18u) = count;
        last_write = sst1InitWrite32(board + 0x128u, 0u);
        last_write = sst1InitWrite32(board + 0x120u, 0u);
    }
    if (*GPTR(uint32_t, frame + 0x14u) != 0u) {
        last_write = sst1InitWrite32(board + 0x128u, 0u);
        last_write = sst1InitWrite32(board + 0x120u, 0u);
        final_entry_r2 = last_write;
    } else {
        final_entry_r2 = mode;
    }
    (void)sst1init_remaining_call1(
        0x800FB934u, sst1init_remaining_sx32(board), final_entry_r2,
        0x800FC2ACu, frame);

    gdl_guest_gpr_out_set(30u,
        sst1init_remaining_sx32(*GPTR(uint32_t, frame + 0x20u)));
    gdl_guest_gpr_out_set(31u,
        sst1init_remaining_sx32(*GPTR(uint32_t, frame + 0x24u)));
    gdl_guest_frame_release();
    return 1u;
}

/* 0x800FD034 passes a fifth stack argument to both PCI helpers. Keep that
 * output pointer in the guest caller frame and use the raw JAL+8 return PCs. */
static uint64_t sst1init_remaining_sx32(uint32_t value);
static uint64_t sst1init_remaining_call1(gaddr target, uint64_t argument,
                                         uint64_t entry_r2,
                                         gaddr callsite_pc,
                                         gaddr callsite_sp);
static uint64_t sst1init_remaining_call2(gaddr target, uint64_t argument0,
                                         uint64_t argument1,
                                         uint64_t entry_r2,
                                         gaddr callsite_pc,
                                         gaddr callsite_sp);
static uint64_t sst1init_fd034_call5(gaddr target,
                                     uint32_t a0, uint32_t a1,
                                     uint32_t a2, uint32_t a3,
                                     uint32_t stack0, uint64_t entry_r2,
                                     gaddr return_pc, gaddr callsite_sp)
{
    gdl_guest_regs regs = { 0 };
    const uint32_t args[4] = { a0, a1, a2, a3 };

    for (uint32_t i = 0u; i < 4u; ++i) {
        regs.a[i] = args[i];
        regs.a64[i] = sst1init_remaining_sx32(args[i]);
    }
    regs.a64_mask = 0x0Fu;
    regs.stack[0] = stack0;
    regs.stack_words = 1u;
    gdl_guest_call_at(target, &regs, entry_r2, return_pc, callsite_sp);
    return regs.v0_64;
}

/* 0x800FD034 initializes the board register block after descriptor lookup,
 * then performs two PCI result-pointer calls around the page-window writes. */


uint64_t sst1init_800fd034(uint64_t board_arg, uint64_t unused_arg,
                           uint64_t start_arg, uint64_t size_arg,
                           uint64_t flag0_arg, uint64_t flag1_arg,
                           uint64_t descriptor_value_arg)
{
    GDL_SAVED_OWN(0x40030000u); /* raw SW/LW: s0 s1 fp (saved_width_own.py) */
    const uint32_t entry_s0 = (uint32_t)gdl_guest_gpr_read64(16u);
    const uint32_t entry_s1 = (uint32_t)gdl_guest_gpr_read64(17u);
    const uint32_t entry_fp = (uint32_t)gdl_guest_gpr_read64(30u);
    const uint32_t entry_ra = (uint32_t)gdl_guest_gpr_read64(31u);
    gaddr frame = gdl_guest_frame(0x40u);
    const uint32_t board = (uint32_t)board_arg;
    const uint32_t start = (uint32_t)start_arg;
    const uint32_t size = (uint32_t)size_arg;
    const uint32_t start_page = start >> 12;
    const uint32_t end_page = (start + size - 1u) >> 12;
    uint64_t last_r2;
    uint32_t result = 0u;

    *GPTR(uint32_t, frame + 0x30u) = entry_s0;
    *GPTR(uint32_t, frame + 0x34u) = entry_s1;
    *GPTR(uint32_t, frame + 0x38u) = entry_fp;
    *GPTR(uint32_t, frame + 0x3Cu) = entry_ra;
    *GPTR(uint32_t, frame + 0x40u) = board;
    *GPTR(uint32_t, frame + 0x44u) = (uint32_t)unused_arg;
    *GPTR(uint32_t, frame + 0x48u) = start;
    *GPTR(uint32_t, frame + 0x4Cu) = size;
    *GPTR(uint32_t, frame + 0x18u) = board;
    *GPTR(uint32_t, frame + 0x28u) = start_page;
    *GPTR(uint32_t, frame + 0x2Cu) = end_page;

    last_r2 = sst1init_remaining_call1(
        0x8010D18Cu, sst1init_remaining_sx32(board),
        sst1init_remaining_sx32(board), 0x800FD0ACu, frame);
    if ((uint32_t)last_r2 == 0u)
        goto fd034_return;

    GVAR(uint32_t, 0x8021D3ECu) = 0u;
    GVAR(uint32_t, 0x8021D3ECu) = 0u;
    {
        const uint32_t board = *GPTR(uint32_t, frame + 0x18u);
        const uint32_t start = *GPTR(uint32_t, frame + 0x48u);
        const uint32_t flag0 = *GPTR(uint32_t, frame + 0x50u);
        const uint32_t flag1 = *GPTR(uint32_t, frame + 0x54u);
        const uint32_t descriptor_value = *GPTR(uint32_t, frame + 0x58u);
        const uint32_t start_page = *GPTR(uint32_t, frame + 0x28u);
        const uint32_t end_page = *GPTR(uint32_t, frame + 0x2Cu);
        uint32_t record;
        uint32_t saved_mask;
        uint32_t register_value;
        uint32_t transformed_pointer;
        uint64_t fd034_last_r2 = last_r2;
        uint32_t fd034_result = 0u;

        record = GVAR(uint32_t, 0x8021D404u);
        if (*GPTR(uint32_t, record + 0x58u) == 0u) {
            const uint32_t state = (uint32_t)sst1init_remaining_call1(
                0x800FCAC0u, sst1init_remaining_sx32(board + 0x24Cu),
                fd034_last_r2, 0x800FD130u, frame);
            fd034_last_r2 = sst1init_remaining_sx32(state);
            if ((state & 0x100u) == 0u) {
                fd034_last_r2 = sst1init_remaining_call1(
                    0x800FB934u, sst1init_remaining_sx32(board), fd034_last_r2,
                    0x800FD164u, frame);
            } else {
                fd034_last_r2 = sst1init_remaining_call1(
                    0x800FBB88u, sst1init_remaining_sx32(board), fd034_last_r2,
                    0x800FD150u, frame);
            }
        } else {
            fd034_last_r2 = sst1init_remaining_call1(
                0x800FBB88u, sst1init_remaining_sx32(board), fd034_last_r2,
                0x800FD150u, frame);
        }

        register_value = (uint32_t)sst1init_remaining_call1(
            0x800FCAC0u, sst1init_remaining_sx32(board + 0x210u),
            fd034_last_r2, 0x800FD178u, frame);
        fd034_last_r2 = sst1init_remaining_call2(
            0x800FC928u, sst1init_remaining_sx32(board + 0x210u),
            sst1init_remaining_sx32(register_value & ~0x3800u),
            fd034_last_r2, 0x800FD198u, frame);
        fd034_last_r2 = sst1init_remaining_call1(
            0x800FC0C4u, sst1init_remaining_sx32(board),
            fd034_last_r2, 0x800FD1A4u, frame);

        saved_mask = (uint32_t)sst1init_remaining_call1(
            0x800FCAC0u, sst1init_remaining_sx32(board + 0x24Cu),
            fd034_last_r2, 0x800FD1B8u, frame) & 0xF80C00FFu;
        *GPTR(uint32_t, frame + 0x1Cu) = saved_mask;
        fd034_last_r2 = sst1init_remaining_call2(
            0x800FC928u, sst1init_remaining_sx32(board + 0x24Cu),
            sst1init_remaining_sx32(saved_mask | 0x07F38000u),
            fd034_last_r2, 0x800FD1FCu, frame);
        fd034_last_r2 = sst1init_remaining_call1(
            0x800FC0C4u, sst1init_remaining_sx32(board),
            fd034_last_r2, 0x800FD208u, frame);

        fd034_last_r2 = sst1init_fd034_call5(
            0x800FB340u, GVAR(uint32_t, 0x80150900u),
            GVAR(uint32_t, 0x80150904u), GVAR(uint32_t, 0x80150908u),
            GVAR(uint32_t, 0x8021D40Cu), frame + 0x20u,
            fd034_last_r2, 0x800FD238u, frame);
        if ((uint32_t)fd034_last_r2 == 0u) {
            result = fd034_result;
            goto fd034_return;
        }

        transformed_pointer =
            (*GPTR(uint32_t, frame + 0x20u) & ~3u) | 1u;
        *GPTR(uint32_t, frame + 0x24u) = transformed_pointer;
        fd034_last_r2 = sst1init_fd034_call5(
            0x800FB3E4u, GVAR(uint32_t, 0x80150900u),
            GVAR(uint32_t, 0x80150904u), GVAR(uint32_t, 0x80150908u),
            GVAR(uint32_t, 0x8021D40Cu), frame + 0x24u,
            fd034_last_r2, 0x800FD290u, frame);
        if ((uint32_t)fd034_last_r2 == 0u) {
            result = fd034_result;
            goto fd034_return;
        }

        fd034_last_r2 = sst1init_remaining_call2(
            0x800FC928u, sst1init_remaining_sx32(board + 0x1E0u),
            sst1init_remaining_sx32((end_page << 16) | start_page),
            fd034_last_r2, 0x800FD2CCu, frame);
        fd034_last_r2 = sst1init_remaining_call1(
            0x800FC0C4u, sst1init_remaining_sx32(board),
            fd034_last_r2, 0x800FD2D8u, frame);
        fd034_last_r2 = sst1init_remaining_call2(
            0x800FC928u, sst1init_remaining_sx32(board + 0x1E8u),
            sst1init_remaining_sx32(start), fd034_last_r2, 0x800FD2F0u, frame);
        fd034_last_r2 = sst1init_remaining_call1(
            0x800FC0C4u, sst1init_remaining_sx32(board),
            fd034_last_r2, 0x800FD2FCu, frame);
        fd034_last_r2 = sst1init_remaining_call2(
            0x800FC928u, sst1init_remaining_sx32(board + 0x1ECu),
            sst1init_remaining_sx32(start - 4u), fd034_last_r2, 0x800FD31Cu, frame);
        fd034_last_r2 = sst1init_remaining_call1(
            0x800FC0C4u, sst1init_remaining_sx32(board),
            fd034_last_r2, 0x800FD328u, frame);
        fd034_last_r2 = sst1init_remaining_call2(
            0x800FC928u, sst1init_remaining_sx32(board + 0x1F0u),
            sst1init_remaining_sx32(start - 4u), fd034_last_r2, 0x800FD348u, frame);
        fd034_last_r2 = sst1init_remaining_call1(
            0x800FC0C4u, sst1init_remaining_sx32(board),
            fd034_last_r2, 0x800FD354u, frame);
        fd034_last_r2 = sst1init_remaining_call2(
            0x800FC928u, sst1init_remaining_sx32(board + 0x1F4u),
            0u, fd034_last_r2, 0x800FD36Cu, frame);
        fd034_last_r2 = sst1init_remaining_call1(
            0x800FC0C4u, sst1init_remaining_sx32(board),
            fd034_last_r2, 0x800FD378u, frame);
        fd034_last_r2 = sst1init_remaining_call2(
            0x800FC928u, sst1init_remaining_sx32(board + 0x1F8u),
            0u, fd034_last_r2, 0x800FD390u, frame);
        fd034_last_r2 = sst1init_remaining_call1(
            0x800FC0C4u, sst1init_remaining_sx32(board),
            fd034_last_r2, 0x800FD39Cu, frame);
        fd034_last_r2 = sst1init_remaining_call1(
            0x800FB934u, sst1init_remaining_sx32(board),
            fd034_last_r2, 0x800FD3A8u, frame);

        register_value = saved_mask | 0x07F38100u;
        if (flag0 == 0u)
            register_value |= 0x200u;
        if (flag1 != 0u)
            register_value |= 0x400u;
        fd034_last_r2 = sst1init_remaining_call2(
            0x800FC928u, sst1init_remaining_sx32(board + 0x24Cu),
            sst1init_remaining_sx32(register_value), fd034_last_r2,
            0x800FD3F0u, frame);
        fd034_last_r2 = sst1init_remaining_call1(
            0x800FC0C4u, sst1init_remaining_sx32(board),
            fd034_last_r2, 0x800FD3FCu, frame);

        transformed_pointer = *GPTR(uint32_t, frame + 0x20u) | 3u;
        *GPTR(uint32_t, frame + 0x24u) = transformed_pointer;
        fd034_last_r2 = sst1init_fd034_call5(
            0x800FB3E4u, GVAR(uint32_t, 0x80150900u),
            GVAR(uint32_t, 0x80150904u), GVAR(uint32_t, 0x80150908u),
            GVAR(uint32_t, 0x8021D40Cu), frame + 0x24u,
            fd034_last_r2, 0x800FD438u, frame);
        if ((uint32_t)fd034_last_r2 != 0u) {
            record = GVAR(uint32_t, 0x8021D404u);
            *GPTR(uint32_t, record + 0x58u) = 1u;
            *GPTR(uint32_t, record + 0xD8u) = descriptor_value;
            fd034_result = 1u;
        }
        result = fd034_result;
    }

fd034_return:
    gdl_guest_gpr_out_set(16u,
        sst1init_remaining_sx32(*GPTR(uint32_t, frame + 0x30u)));
    gdl_guest_gpr_out_set(17u,
        sst1init_remaining_sx32(*GPTR(uint32_t, frame + 0x34u)));
    gdl_guest_gpr_out_set(30u,
        sst1init_remaining_sx32(*GPTR(uint32_t, frame + 0x38u)));
    gdl_guest_gpr_out_set(31u,
        sst1init_remaining_sx32(*GPTR(uint32_t, frame + 0x3Cu)));
    gdl_guest_frame_release();
    return (uint64_t)result;
}
