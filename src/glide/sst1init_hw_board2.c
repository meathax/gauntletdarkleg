/* Voodoo board mapping and register initialisation of the sst1init hardware layer
 * (0x8010AB54..0x8010C4D8): the board-mapping worker and the init-register set-up. */
#include "glide_hw.h"

/* Globals of the board-mapping layer. */
#define G_SST_BOARDS_MAPPED    0x8021CB60u /* uint32_t: the PCI boards were mapped (set at the end of 0x8010AB54) */
#define G_SST_PCI_OPENED       0x8021CB64u /* uint32_t: the PCI library was opened (0x8010D2FC ran) */
#define G_SST_D418             0x8021D418u /* uint32_t: result of 0x800FB8F4 kept by the mapping worker */
#define G_SST_BOARD_COUNT      0x8021D3FCu /* uint32_t: Voodoo2 boards counted on the PCI bus */
#define G_SST_PCI_BOARDS_FOUND 0x8021D400u /* uint32_t: boards found by the PCI scan */
#define G_SST_CURRENT_BOARD    0x8021D404u /* gaddr: current 236-byte board record */
#define G_SST_PCI_DEVICE       0x8021D40Cu /* uint32_t: PCI device number of the current board */
#define G_SST_BOARD_RECORDS    0x80289960u /* 236-byte board records */
#define SST_BOARD_RECORD_SIZE  236u

/* Board record fields. */
#define BOARD_BASE             0x04u /* uint32_t: mapped register base (0 = no board) */
#define BOARD_PHYS_BASE        0x0Cu /* uint32_t: PCI base address 0 */
#define BOARD_PCI_DEVICE       0x14u /* uint32_t: PCI device number */
#define BOARD_PCI_REG_18       0x18u /* uint32_t: copy of PCI configuration register (descriptor 0x8014FE50) */
#define BOARD_PCI_REG_1C       0x1Cu /* uint32_t: copy of PCI configuration register (descriptor 0x8014FE5C) */
#define BOARD_FBI_REVISION     0x20u /* uint32_t: init-enable bits 12..15 */
#define BOARD_INIT_REV_HI      0x24u /* uint32_t: init-enable bits 16..19 */
#define BOARD_FIELD_2C         0x2Cu
#define BOARD_ACTIVE           0xCCu /* uint32_t: 1 = the board selected by the mapping worker */
#define BOARD_INACTIVE         0xD0u

/* PCI configuration register descriptors (three words passed by value: offset, size, access). */
#define PCIREG_BASE_ADDRESS_0  0x8014FEC8u
#define PCIREG_REVISION        0x8014FE80u
#define PCIREG_INIT_ENABLE     0x80150900u
#define PCIREG_BUS_SNOOP_0     0x8015090Cu
#define PCIREG_BUS_SNOOP_1     0x80150918u
#define PCIREG_FE5C            0x8014FE5Cu
#define PCIREG_FE50            0x8014FE50u
#define PCIREG_COMMAND         0x8014FE68u

#define FN_SST1_8010D18C       0x8010D18Cu /* select the board record of a register base */
#define FN_SST1_8010DA28       0x8010DA28u /* count the Voodoo2 boards on the PCI bus */
#define FN_SST1_8010D2FC       0x8010D2FCu /* open the PCI library */
#define FN_SST1_800FB8F4       0x800FB8F4u
#define FN_SST1_RETURN_1       0x800FB8ECu /* returns 1 */
#define FN_PCI_CONFIGURE_BAR   0x800F7740u /* map a PCI card: (vendor, device, size, &device_number, card, bar) */
#define FN_PCI_GET_CONFIG      0x800FB340u /* read a PCI configuration register: (reg by value, device, &value) */
#define FN_PCI_SET_CONFIG      0x800FB3E4u /* write a PCI configuration register: (reg by value, device, &value) */
#define FN_SST1_IDLE           0x800FC008u /* wait until the board is idle */
#define FN_SST1_800FC0C4       0x800FC0C4u /* board stall/flush after an init-enable change */
#define FN_SST1_WRITE32        0x800FC928u /* sst1InitWrite32 */
#define FN_SST1_READ32         0x800FCAC0u /* sst1InitRead32 */
#define FN_SST1_800DA108       0x800DA108u /* called with 1 when a board cannot be mapped */
#define FN_SST1_8010F5B8       0x8010F5B8u /* select the board's video timing source */
#define FN_SST1_DELAY          0x80010F40u /* busy-wait a number of microseconds */
#define FN_SST1_80111CD0       0x80111CD0u /* probe the DAC with the init registers saved */
#define FN_SST1_80112A3C       0x80112A3Cu /* build a gamma table for a float exponent */
#define FN_SST1_8010FB28       0x8010FB28u /* load a gamma table */
#define FN_SST1_8010F830       0x8010F830u /* apply a register patch descriptor */
#define FN_SST1_8010C4D8       0x8010C4D8u /* ordered video/TMU initialisation */
#define FN_SST1_80108A1C       0x80108A1Cu /* memory probe and timing set-up with retries */

static uint64_t board2_sx32(uint32_t value)
{
    return (uint64_t)(int64_t)(int32_t)value;
}

static gaddr board2_record(uint32_t index)
{
    return G_SST_BOARD_RECORDS + index * SST_BOARD_RECORD_SIZE;
}

/* Live argument registers around one guest call (as in sst1init_hw_board.c): a[] holds the
 * full a0..a3 and is updated with what each callee leaves there; stack[] are the outgoing
 * words at sp+0x10.. Calls use the exact return PC and hidden r2. */
typedef struct board2_regs {
    uint64_t a[4];
    uint32_t stack[2];
    uint32_t stack_words;
    uint32_t f12;
    uint32_t use_f12;
} board2_regs;

static void board2_regs_entry(board2_regs *r)
{
    for (uint32_t k = 0u; k < 4u; ++k)
        r->a[k] = gdl_guest_gpr_read64(4u + k);
    r->stack_words = 0u;
    r->use_f12 = 0u;
}

static uint64_t board2_call(gaddr target, board2_regs *r, uint64_t entry_r2,
                            gaddr return_pc, gaddr frame)
{
    gdl_guest_regs regs = { 0 };
    for (uint32_t k = 0u; k < 4u; ++k) {
        regs.a[k] = (uint32_t)r->a[k];
        regs.a64[k] = r->a[k];
    }
    regs.a64_mask = 15u;
    regs.capture_a64 = 1u;
    if (r->use_f12) {
        regs.f12 = r->f12;
        regs.preserve_fp_args = 0u;
    } else {
        regs.preserve_fp_args = 1u;
    }
    regs.stack_words = r->stack_words;
    for (uint32_t k = 0u; k < r->stack_words; ++k)
        regs.stack[k] = r->stack[k];
    gdl_guest_call_at(target, &regs, entry_r2, return_pc, frame);
    for (uint32_t k = 0u; k < 4u; ++k)
        r->a[k] = regs.a64[k];
    r->stack_words = 0u;
    r->use_f12 = 0u;
    return regs.v0_64;
}

/* A PCI configuration access: the descriptor's three words in a0..a2, the device number in
 * a3 and the value pointer as the fifth (stack) argument. */
static uint64_t board2_pci(gaddr target, board2_regs *r, gaddr descriptor, gaddr value,
                           uint64_t entry_r2, gaddr return_pc, gaddr frame)
{
    r->a[0] = board2_sx32(GVAR(uint32_t, descriptor));
    r->a[1] = board2_sx32(GVAR(uint32_t, descriptor + 4u));
    r->a[2] = board2_sx32(GVAR(uint32_t, descriptor + 8u));
    r->a[3] = board2_sx32(GVAR(uint32_t, G_SST_PCI_DEVICE));
    r->stack[0] = value;
    r->stack_words = 1u;
    return board2_call(target, r, entry_r2, return_pc, frame);
}

/* 0x8010AB54: map the Voodoo2 boards on the PCI bus (once) and select one of them.
 * On the first call it opens the PCI library, clears board record 0, maps the board
 * (3dfx 0x121A:0x0002, 16 MB), reads its PCI base address, revision and init-enable
 * register (rejecting an early revision), and enables memory access. On later calls it
 * re-enables memory decoding of the boards already mapped. With `reset_boards` it then
 * takes every found board out of the snoop/remap state and re-selects its timing source.
 * Finally it marks board `index` (0 or 1) as the active one and returns its register
 * base, or 0 on any failure. */
uint64_t sst1init_hw_8010ab54(uint64_t index64, uint64_t reset_boards64)
{
    GDL_SAVED_OWN(0x40000000u); /* raw SW/LW: fp (saved_width_own.py) */
    const gaddr frame = gdl_guest_frame(0x58u);
    const gaddr local_value = frame + 0x28u;     /* value written by a PCI set */
    const gaddr local_scratch = frame + 0x2Cu;   /* loop counter, reused as a PCI read target */
    const gaddr local_revision = frame + 0x40u;
    const gaddr local_init = frame + 0x44u;
    const uint32_t index = (uint32_t)index64;
    const uint32_t reset_boards = (uint32_t)reset_boards64;
    uint64_t result = 0u;
    uint64_t v;
    uint32_t base = 0u;
    board2_regs r;

    board2_regs_entry(&r);

    if (GVAR(uint32_t, G_SST_BOARDS_MAPPED) == 0u) {
        v = board2_call(FN_SST1_800FB8F4, &r, 0u, 0x8010ABC4u, frame);
        GVAR(uint32_t, G_SST_D418) = (uint32_t)v;
        v = board2_call(FN_SST1_8010DA28, &r, v, 0x8010ABD4u, frame);
        GVAR(uint32_t, G_SST_BOARD_COUNT) = (uint32_t)v;
        if (GVAR(uint32_t, G_SST_BOARD_COUNT) == 0u)
            goto done;
    }
    if (GVAR(uint32_t, G_SST_PCI_OPENED) == 0u) {
        (void)board2_call(FN_SST1_8010D2FC, &r, 0u, 0x8010AC40u, frame);
        GVAR(uint32_t, G_SST_PCI_OPENED) = 1u;
        GVAR(uint32_t, G_SST_BOARDS_MAPPED) = 0u;
    }

    if (GVAR(uint32_t, G_SST_BOARDS_MAPPED) == 0u) {
        /* First mapping. The card loop runs once (cards 0..0). */
        uint32_t mapped = 0u;
        (void)board2_call(FN_SST1_8010D2FC, &r, 0u, 0x8010AC88u, frame);
        {
            const gaddr record = board2_record(0u);
            GVAR(uint32_t, record + BOARD_BASE) = 0u;
            GVAR(uint32_t, record + BOARD_PHYS_BASE) = 0u;
            GVAR(uint32_t, record + BOARD_PCI_DEVICE) = 0xDEADu;
            GVAR(uint32_t, record + BOARD_FBI_REVISION) = 0xDEADu;
            GVAR(uint32_t, record + BOARD_PCI_REG_1C) = 0xDEADu;
            GVAR(uint32_t, record + BOARD_PCI_REG_18) = 0xDEADu;
        }
        for (uint32_t card = 0u; card != 1u; card += 1u) {
            r.a[0] = board2_sx32(0x121Au);
            r.a[1] = board2_sx32(2u);
            r.a[2] = board2_sx32(0x01000000u);
            r.a[3] = board2_sx32(G_SST_PCI_DEVICE);
            r.stack[0] = card;
            r.stack[1] = 0u;
            r.stack_words = 2u;
            v = board2_call(FN_PCI_CONFIGURE_BAR, &r, board2_sx32(card), 0x8010ADFCu, frame);
            base = (uint32_t)v;
            if (base == 0u) {
                r.a[0] = 1u;
                (void)board2_call(FN_SST1_800DA108, &r, 0u, 0x8010B134u, frame);
                continue;
            }
            const gaddr record = board2_record(mapped);
            GVAR(uint32_t, record + BOARD_BASE) = base;
            v = board2_pci(FN_PCI_GET_CONFIG, &r, PCIREG_BASE_ADDRESS_0, record + BOARD_PHYS_BASE,
                           board2_sx32(record + BOARD_PHYS_BASE), 0x8010AE8Cu, frame);
            if (v == 0u)
                goto done;
            GVAR(uint32_t, record + BOARD_PCI_DEVICE) = GVAR(uint32_t, G_SST_PCI_DEVICE);
            v = board2_pci(FN_PCI_GET_CONFIG, &r, PCIREG_REVISION, local_revision,
                           board2_sx32(local_revision), 0x8010AF00u, frame);
            if (v == 0u)
                goto done;
            v = board2_pci(FN_PCI_GET_CONFIG, &r, PCIREG_INIT_ENABLE, local_init,
                           board2_sx32(local_init), 0x8010AF44u, frame);
            if (v == 0u)
                goto done;
            {
                const uint32_t init = GVAR(uint32_t, local_init);
                const uint32_t high = (init & 0x000F0000u) >> 16;
                GVAR(uint32_t, record + BOARD_INIT_REV_HI) = high;
                GVAR(uint32_t, local_init) = (init & 0xF000u) >> 12;
            }
            /* A board other than device 2 needs at least revision 4. */
            if (GVAR(uint32_t, local_revision) != 2u && GVAR(uint32_t, local_init) < 4u)
                goto done;
            GVAR(uint32_t, record + BOARD_FBI_REVISION) = GVAR(uint32_t, local_init);
            v = board2_pci(FN_PCI_GET_CONFIG, &r, PCIREG_FE5C, record + BOARD_PCI_REG_1C,
                           board2_sx32(record + BOARD_PCI_REG_1C), 0x8010B04Cu, frame);
            if (v == 0u)
                goto done;
            v = board2_pci(FN_PCI_GET_CONFIG, &r, PCIREG_FE50, record + BOARD_PCI_REG_18,
                           board2_sx32(record + BOARD_PCI_REG_18), 0x8010B0B4u, frame);
            if (v == 0u)
                goto done;
            GVAR(uint32_t, local_value) = 2u;             /* memory space enable */
            v = board2_pci(FN_PCI_SET_CONFIG, &r, PCIREG_COMMAND, local_value,
                           board2_sx32(local_value), 0x8010B100u, frame);
            if (v == 0u)
                goto done;
            mapped += 1u;
        }
    } else {
        /* Already mapped: program base address 0 of the board again (size probe with all
         * ones, then the physical base) and enable memory decoding (one board). */
        uint32_t board = 0u;
        (void)board2_call(FN_SST1_RETURN_1, &r, board2_sx32(GVAR(uint32_t, G_SST_BOARDS_MAPPED)),
                          0x8010B160u, frame);
        for (uint32_t card = 0u; card != 1u; card += 1u) {
            const gaddr record = board2_record(board);
            base = GVAR(uint32_t, record + BOARD_BASE);
            GVAR(uint32_t, G_SST_PCI_DEVICE) = GVAR(uint32_t, record + BOARD_PCI_DEVICE);
            GVAR(uint32_t, local_value) = 0xFFFFFFFFu;
            v = board2_pci(FN_PCI_SET_CONFIG, &r, PCIREG_BASE_ADDRESS_0, local_value,
                           board2_sx32(local_value), 0x8010B214u, frame);
            if (v == 0u)
                goto done;
            v = board2_pci(FN_PCI_GET_CONFIG, &r, PCIREG_BASE_ADDRESS_0, local_revision,
                           board2_sx32(local_revision), 0x8010B258u, frame);
            if (v == 0u)
                goto done;
            GVAR(uint32_t, local_value) = base & 0x1FFFFFF0u;
            v = board2_pci(FN_PCI_SET_CONFIG, &r, PCIREG_BASE_ADDRESS_0, local_value,
                           board2_sx32(local_value), 0x8010B2B0u, frame);
            if (v == 0u)
                goto done;
            GVAR(uint32_t, local_value) = 2u;
            v = board2_pci(FN_PCI_SET_CONFIG, &r, PCIREG_COMMAND, local_value,
                           board2_sx32(local_value), 0x8010B2FCu, frame);
            if (v == 0u)
                goto done;
            board += 1u;
        }
    }

    if (reset_boards != 0u) {
        for (uint32_t board = 0u; board < GVAR(uint32_t, G_SST_PCI_BOARDS_FOUND); board += 1u) {
            const gaddr record = board2_record(board);
            base = GVAR(uint32_t, record + BOARD_BASE);
            if (base == 0u)
                goto done;
            GVAR(uint32_t, G_SST_PCI_DEVICE) = GVAR(uint32_t, record + BOARD_PCI_DEVICE);
            GVAR(gaddr, G_SST_CURRENT_BOARD) = record;
            const uint64_t init0 = board2_sx32(base + 0x214u);
            r.a[0] = init0;
            v = board2_call(FN_SST1_READ32, &r, init0, 0x8010B420u, frame);
            if ((v & 0x00800000u) != 0u) {
                /* Snooping on: clear the snoop/remap bits of the init-enable register. */
                v = board2_pci(FN_PCI_GET_CONFIG, &r, PCIREG_INIT_ENABLE, local_scratch,
                               board2_sx32(local_scratch), 0x8010B470u, frame);
                if (v == 0u)
                    goto done;
                GVAR(uint32_t, local_value) = GVAR(uint32_t, local_scratch) & 0x007FF3FFu;
                v = board2_pci(FN_PCI_SET_CONFIG, &r, PCIREG_INIT_ENABLE, local_value,
                               board2_sx32(local_value), 0x8010B4C8u, frame);
                if (v == 0u)
                    goto done;
                r.a[0] = init0;
                v = board2_call(FN_SST1_READ32, &r, init0, 0x8010B4F0u, frame);
                v &= 0xFFFFFFFFFF7FFFFFull;
                r.a[0] = init0;
                r.a[1] = v;
                v = board2_call(FN_SST1_WRITE32, &r, v, 0x8010B514u, frame);
                r.a[0] = board2_sx32(base);
                (void)board2_call(FN_SST1_800FC0C4, &r, v, 0x8010B520u, frame);
            }
            if (GVAR(uint32_t, G_SST_BOARDS_MAPPED) == 0u) {
                r.a[0] = board2_sx32(base);
                r.a[1] = 0u;
                (void)board2_call(FN_SST1_8010F5B8, &r, 0u, 0x8010B540u, frame);
            }
        }
    }

    GVAR(uint32_t, G_SST_BOARDS_MAPPED) = 1u;
    if (index >= 2u)
        goto done;
    {
        const gaddr record = board2_record(index);
        base = GVAR(uint32_t, record + BOARD_BASE);
        if (base == 0u)
            goto done;
        GVAR(uint32_t, record + BOARD_ACTIVE) = 1u;
        GVAR(uint32_t, record + BOARD_INACTIVE) = 0u;
        GVAR(uint32_t, record + BOARD_FIELD_2C) = 0u;
        result = board2_sx32(base);
    }
done:
    gdl_guest_frame_release();
    return result;
}

/* Board record fields used by the register set-up. */
#define BOARD_MEM_PROBE        0x84u /* uint32_t: 0xDEAD = let 0x80108A1C probe the memory again */
#define BOARD_FIELD_A4         0xA4u
#define BOARD_FIELD_A8         0xA8u
#define BOARD_FIELD_AC         0xACu
#define BOARD_FIELD_B0         0xB0u
#define BOARD_FIELD_B4         0xB4u
#define BOARD_INIT_ENABLE      0xB8u /* uint32_t: PCI init-enable register read back at the end */
#define BOARD_FIELD_C8         0xC8u
#define SST1_PATCH_801594B0    0x801594B0u /* register patch descriptor applied after the reset */

/* Read-modify-write of one board register through sst1InitRead32/sst1InitWrite32:
 * new = (old & and_mask) | or_mask on the full 64-bit read result. *last receives the
 * write's return value (the hidden r2 of the next call). */
static void board2_rmw(board2_regs *r, uint32_t device, uint32_t offset, uint64_t and_mask,
                       uint64_t or_mask, gaddr read_pc, gaddr write_pc, gaddr frame,
                       uint64_t *last)
{
    const uint64_t address = board2_sx32(device + offset);
    uint64_t v;
    r->a[0] = address;
    v = board2_call(FN_SST1_READ32, r, address, read_pc, frame);
    v = (v & and_mask) | or_mask;
    r->a[0] = address;
    r->a[1] = v;
    *last = board2_call(FN_SST1_WRITE32, r, v, write_pc, frame);
}

static void board2_write(board2_regs *r, uint32_t device, uint32_t offset, uint64_t value,
                         gaddr write_pc, gaddr frame, uint64_t *last)
{
    const uint64_t address = board2_sx32(device + offset);
    r->a[0] = address;
    r->a[1] = value;
    *last = board2_call(FN_SST1_WRITE32, r, address, write_pc, frame);
}

static void board2_idle(board2_regs *r, uint32_t device, gaddr return_pc, gaddr frame,
                        uint64_t *last)
{
    r->a[0] = board2_sx32(device);
    *last = board2_call(FN_SST1_IDLE, r, *last, return_pc, frame);
}

/* Stall the board, fence (SYNC) and wait 300 us: a do { } while (0) block of the
 * original. return_pc is the return address of the stall call. */
static void board2_stall(board2_regs *r, uint32_t device, gaddr return_pc, gaddr frame,
                         uint64_t *last)
{
    r->a[0] = board2_sx32(device);
    *last = board2_call(FN_SST1_800FC0C4, r, *last, return_pc, frame);
    gdl_guest_sync(return_pc);
    r->a[0] = 300u;
    *last = board2_call(FN_SST1_DELAY, r, *last, return_pc + 0x10u, frame);
}

/* 0x8010B740: initialise a mapped board's registers: select its record, set the PCI
 * init-enable and two bus-snoop registers, pulse the resets through init registers
 * 0x210/0x214, load the default init values, probe the DAC, build and load a gamma table
 * (exponent 16.0), configure the frame-buffer interface, apply the register patch, clear
 * a group of registers, run the memory probe with timing set-up (0x80108A1C) between two
 * ordered video/TMU initialisations, and read the init-enable register back into the
 * board record. Returns 1 on success, 0 on any failure. */
uint64_t sst1init_hw_8010b740(uint64_t device64)
{
    GDL_SAVED_OWN(0x40000000u); /* raw SW/LW: fp (saved_width_own.py) */
    const gaddr frame = gdl_guest_frame(0x58u);
    const gaddr local_value = frame + 0x18u;   /* value written by a PCI set; the always-1 flag */
    const gaddr gamma_table = frame + 0x30u;
    const uint32_t device = (uint32_t)device64;
    const uint64_t dev = board2_sx32(device);
    const uint32_t fbi_mem_config = (8u << 13) | (8u << 17) | 0x40u;   /* two delays of 8 */
    uint64_t result = 0u;
    uint64_t v;
    gaddr board;
    board2_regs r;

    board2_regs_entry(&r);
    if (device == 0u)
        goto done;
    r.a[0] = dev;
    v = board2_call(FN_SST1_8010D18C, &r, dev, 0x8010B780u, frame);
    if (v == 0u)
        goto done;

    (void)board2_call(FN_SST1_RETURN_1, &r, v, 0x8010B7E4u, frame);
    GVAR(uint32_t, local_value) = 1u;
    v = board2_pci(FN_PCI_SET_CONFIG, &r, PCIREG_INIT_ENABLE, local_value,
                   board2_sx32(local_value), 0x8010B81Cu, frame);
    if (v == 0u)
        goto done;
    GVAR(uint32_t, local_value) = 0u;
    v = board2_pci(FN_PCI_SET_CONFIG, &r, PCIREG_BUS_SNOOP_0, local_value,
                   board2_sx32(local_value), 0x8010B864u, frame);
    if (v == 0u)
        goto done;
    GVAR(uint32_t, local_value) = 0u;
    v = board2_pci(FN_PCI_SET_CONFIG, &r, PCIREG_BUS_SNOOP_1, local_value,
                   board2_sx32(local_value), 0x8010B8ACu, frame);
    if (v == 0u)
        goto done;

    board2_stall(&r, device, 0x8010B8CCu, frame, &v);
    board2_write(&r, device, 0x21Cu, fbi_mem_config, 0x8010B964u, frame, &v);
    board2_stall(&r, device, 0x8010B970u, frame, &v);
    board2_rmw(&r, device, 0x214u, ~0ull, 0x100u, 0x8010B9A4u, 0x8010B9C4u, frame, &v);
    board2_stall(&r, device, 0x8010B9D0u, frame, &v);
    board2_rmw(&r, device, 0x210u, ~0ull, 0x6u, 0x8010BA04u, 0x8010BA24u, frame, &v);
    board2_idle(&r, device, 0x8010BA30u, frame, &v);
    board2_rmw(&r, device, 0x210u, ~(uint64_t)0x4u, 0u, 0x8010BA44u, 0x8010BA64u, frame, &v);
    board2_idle(&r, device, 0x8010BA70u, frame, &v);
    board2_rmw(&r, device, 0x210u, ~(uint64_t)0x2u, 0u, 0x8010BA84u, 0x8010BAA4u, frame, &v);
    board2_idle(&r, device, 0x8010BAB0u, frame, &v);

    board2_write(&r, device, 0x210u, 0x1C10u, 0x8010BAC8u, frame, &v);
    board2_write(&r, device, 0x214u, 0x00201102u, 0x8010BAE4u, frame, &v);
    board2_write(&r, device, 0x218u, board2_sx32(0x80000040u), 0x8010BB00u, frame, &v);
    board2_write(&r, device, 0x21Cu, fbi_mem_config, 0x8010BB30u, frame, &v);
    board2_write(&r, device, 0x200u, 1u, 0x8010BB48u, frame, &v);
    board2_write(&r, device, 0x244u, 0x00408000u, 0x8010BB64u, frame, &v);
    board2_write(&r, device, 0x248u, 0u, 0x8010BB7Cu, frame, &v);
    GVAR(uint32_t, GVAR(gaddr, G_SST_CURRENT_BOARD) + BOARD_FIELD_B4) = 0u;
    board2_write(&r, device, 0x24Cu, 0x08080000u, 0x8010BBA0u, frame, &v);
    board2_idle(&r, device, 0x8010BBACu, frame, &v);

    GVAR(uint32_t, local_value) = 3u;
    v = board2_pci(FN_PCI_SET_CONFIG, &r, PCIREG_INIT_ENABLE, local_value,
                   board2_sx32(local_value), 0x8010BBE4u, frame);
    if (v == 0u)
        goto done;
    r.a[0] = dev;
    v = board2_call(FN_SST1_80111CD0, &r, v, 0x8010BC04u, frame);
    if (v == 0u)
        goto done;

    board = GVAR(gaddr, G_SST_CURRENT_BOARD);
    GVAR(uint32_t, board + BOARD_FIELD_A4) = 0x5441u;
    board = GVAR(gaddr, G_SST_CURRENT_BOARD);
    GVAR(uint32_t, board + BOARD_FIELD_AC) = 0xF420u;
    board = GVAR(gaddr, G_SST_CURRENT_BOARD);
    GVAR(uint32_t, board + BOARD_FIELD_A8) = 0x5441u;
    board = GVAR(gaddr, G_SST_CURRENT_BOARD);
    GVAR(uint32_t, board + BOARD_FIELD_B0) = 0xF420u;

    r.a[1] = board2_sx32(gamma_table);
    r.f12 = 0x41800000u;                         /* 16.0f */
    r.use_f12 = 1u;
    v = board2_call(FN_SST1_80112A3C, &r, board2_sx32(gamma_table), 0x8010BDB0u, frame);
    if (v == 0u)
        goto done;
    r.a[0] = dev;
    r.a[1] = board2_sx32(gamma_table);
    v = board2_call(FN_SST1_8010FB28, &r, board2_sx32(gamma_table), 0x8010BDD8u, frame);
    if (v == 0u)
        goto done;
    GVAR(uint32_t, GVAR(gaddr, G_SST_CURRENT_BOARD) + BOARD_FIELD_C8) = 0u;

    board2_rmw(&r, device, 0x214u, ~(uint64_t)0x2u, 0u, 0x8010BE60u, 0x8010BE80u, frame, &v);
    board2_rmw(&r, device, 0x200u, ~(uint64_t)0x1u, 0u, 0x8010BEA4u, 0x8010BEC4u, frame, &v);
    board2_idle(&r, device, 0x8010BED0u, frame, &v);
    board2_rmw(&r, device, 0x214u, ~0ull, 0x8u, 0x8010BEE4u, 0x8010BF04u, frame, &v);
    board2_rmw(&r, device, 0x218u, ~(uint64_t)0x600u, 0u, 0x8010BF18u, 0x8010BF38u, frame, &v);
    board2_rmw(&r, device, 0x200u, ~0ull, 0x2u, 0x8010BF4Cu, 0x8010BF6Cu, frame, &v);
    board2_rmw(&r, device, 0x21Cu, ~0ull, 0x1u, 0x8010BF80u, 0x8010BFA0u, frame, &v);
    board2_rmw(&r, device, 0x210u, ~0ull, 0x8u, 0x8010BFB4u, 0x8010BFD4u, frame, &v);
    board2_rmw(&r, device, 0x218u, 0x007FFFFFu, 0x18000000u, 0x8010BFE8u, 0x8010C014u, frame, &v);
    board2_idle(&r, device, 0x8010C020u, frame, &v);
    board2_rmw(&r, device, 0x218u, ~0ull, 0x00400000u, 0x8010C034u, 0x8010C054u, frame, &v);
    board2_idle(&r, device, 0x8010C060u, frame, &v);
    /* The original tests a local it has just set to 1, so only this arm runs. */
    GVAR(uint32_t, local_value) = 1u;
    board2_rmw(&r, device, 0x218u, ~0ull, 0x00200080u, 0x8010C0ACu, 0x8010C0D0u, frame, &v);
    board2_idle(&r, device, 0x8010C164u, frame, &v);

    r.a[0] = dev;
    r.a[1] = board2_sx32(SST1_PATCH_801594B0);
    r.a[2] = 0u;
    v = board2_call(FN_SST1_8010F830, &r, v, 0x8010C17Cu, frame);
    board2_idle(&r, device, 0x8010C188u, frame, &v);

    board2_write(&r, device, 0x148u, 0u, 0x8010C1A0u, frame, &v);
    board2_write(&r, device, 0x144u, 0u, 0x8010C1B8u, frame, &v);
    board2_write(&r, device, 0x130u, 0u, 0x8010C1D0u, frame, &v);
    board2_write(&r, device, 0x118u, 0x64u, 0x8010C1E8u, frame, &v);
    board2_write(&r, device, 0x11Cu, 0x64u, 0x8010C200u, frame, &v);
    board2_write(&r, device, 0x110u, 0x600u, 0x8010C218u, frame, &v);
    board2_write(&r, device, 0x124u, 0u, 0x8010C230u, frame, &v);
    board2_write(&r, device, 0x120u, 1u, 0x8010C248u, frame, &v);
    board2_idle(&r, device, 0x8010C254u, frame, &v);
    r.a[0] = dev;
    v = board2_call(FN_SST1_8010C4D8, &r, v, 0x8010C260u, frame);

    board = GVAR(gaddr, G_SST_CURRENT_BOARD);
    GVAR(uint32_t, board + BOARD_MEM_PROBE) = 0xDEADu;
    r.a[0] = dev;
    r.a[1] = board2_sx32(GVAR(gaddr, G_SST_CURRENT_BOARD));
    v = board2_call(FN_SST1_80108A1C, &r, board2_sx32(board), 0x8010C284u, frame);
    if (v == 0u)
        goto done;
    board2_idle(&r, device, 0x8010C2B4u, frame, &v);
    r.a[0] = dev;
    v = board2_call(FN_SST1_8010C4D8, &r, v, 0x8010C2C0u, frame);
    board2_idle(&r, device, 0x8010C2CCu, frame, &v);

    /* Two more arms behind a local set to 1 just before its test. */
    GVAR(uint32_t, local_value) = 1u;
    board2_rmw(&r, device, 0x210u, ~0ull, 0x800u, 0x8010C318u, 0x8010C338u, frame, &v);
    board2_idle(&r, device, 0x8010C344u, frame, &v);
    GVAR(uint32_t, local_value) = 1u;
    board2_rmw(&r, device, 0x210u, ~0ull, 0x1000u, 0x8010C390u, 0x8010C3B0u, frame, &v);
    board2_idle(&r, device, 0x8010C3BCu, frame, &v);

    board2_write(&r, device, 0x204u, 0u, 0x8010C3D4u, frame, &v);
    board2_write(&r, device, 0x208u, 0u, 0x8010C3ECu, frame, &v);
    board2_write(&r, device, 0x20Cu, 0u, 0x8010C404u, frame, &v);
    board2_write(&r, device, 0x220u, 0u, 0x8010C41Cu, frame, &v);
    board2_write(&r, device, 0x224u, 0u, 0x8010C434u, frame, &v);
    board2_write(&r, device, 0x230u, 0u, 0x8010C44Cu, frame, &v);
    board2_idle(&r, device, 0x8010C458u, frame, &v);

    board = GVAR(gaddr, G_SST_CURRENT_BOARD);
    v = board2_pci(FN_PCI_GET_CONFIG, &r, PCIREG_INIT_ENABLE, board + BOARD_INIT_ENABLE,
                   board2_sx32(board), 0x8010C490u, frame);
    if (v == 0u)
        goto done;
    result = 1u;
done:
    gdl_guest_frame_release();
    return result;
}
