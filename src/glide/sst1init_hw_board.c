/* Voodoo board bring-up helpers of the sst1init hardware layer
 * (0x80108908..0x80108ACC, 0x8010AA4C..0x8010AB54). */
#include "glide_hw.h"

/* Globals of the board-initialisation layer. */
#define G_SST_SLI_DETECT_DONE  0x8021CB58u /* uint32_t: SLI detection already ran */
#define G_SST_SLI_DETECTED     0x8021CB5Cu /* uint32_t: SLI pair detected (result of 0x8010AA4C) */
#define G_SST_BOARD_COUNT      0x8021D3FCu /* uint32_t: number of board descriptors found */
#define G_SST_CURRENT_BOARD    0x8021D404u /* gaddr: current 236-byte board descriptor */
#define G_SST_PCI_BOARDS_FOUND 0x8021D400u /* uint32_t: Voodoo boards found on the PCI bus */
#define G_SST_BOARD_LIST       0x8021D3E8u /* gaddr: first board node (next at +0xD8) */
#define G_SST_ACTIVE_BOARD     0x8021D3F0u /* gaddr: board node that accepted the mode */

#define FN_SST1_READ32         0x800FCAC0u /* sst1InitRead32: ordered register read */
#define FN_SST1_HW_8010851C    0x8010851Cu /* probe frame-buffer memory size */
#define FN_SST1_HW_80108430    0x80108430u /* program the video timing registers */
#define FN_SST1_HW_80108908    0x80108908u /* read memory/revision/SLI configuration */
#define FN_SST1_HW_8010AA4C_ADDR 0x8010AA4Cu /* detect a chained SLI board */
#define FN_SST1_HW_8010AB54    0x8010AB54u /* full board initialisation worker */
#define FN_SST1_HW_8010D18C    0x8010D18Cu /* select a board descriptor by code */
#define FN_SST1_800FD9C0       0x800FD9C0u /* set the board's video/fbi enable state */
#define FN_PCI_FIND_DEVICE     0x800F76B0u /* find a PCI device by vendor/device id */
#define FN_SST1_HW_8010FDC0    0x8010FDC0u /* look up the video timing record of a mode */
#define FN_SST1_HW_8010DD50    0x8010DD50u /* open the board in a video mode */
#define FN_SST1_HW_801119B0    0x801119B0u /* try to set a video mode on one board */
#define FN_SST1_HW_80111FBC    0x80111FBCu /* set the mode through the board list */
#define FN_SST1_HW_80111800    0x80111800u /* read a board configuration register */
#define FN_SST1_HW_801118EC    0x801118ECu /* write a board configuration register */
#define FN_SST1_DELAY          0x80010F40u /* busy-wait a number of microseconds */
#define FN_SST1_IDLE           0x800FC008u /* wait until the board is idle */
#define FN_SST1_WRITE32        0x800FC928u /* sst1InitWrite32: ordered register write */
#define FN_SST1_SET_VIDEO      0x800FB3E4u /* program the video timing for a resolution */
#define FN_SST1_HW_80112678    0x80112678u /* DAC set-up variant 2 */
#define FN_SST1_HW_801120C4    0x801120C4u /* DAC set-up variant 3 */
#define FN_SST1_HW_8011239C    0x8011239Cu /* DAC set-up variant 4 */
#define G_SST_REG_STACK_COUNT  0x8021D408u /* int32_t: entries on the register save stack */
#define G_SST_REG_STACK        0x80289920u /* uint32_t[16]: register save stack */
#define G_SST_DAC_KIND         0x8021D418u /* uint32_t: 1 = mode set through the board list */
#define G_SST_FB_BASE          0x8021D40Cu /* uint32_t: current board frame-buffer base */
#define G_SST_VIDEO_RES        0x80150900u /* uint32_t[3]: resolution, refresh, colour arguments */

static uint64_t board_sx32(uint32_t value)
{
    return (uint64_t)(int64_t)(int32_t)value;
}

/* Live argument and saved registers around one guest call. a[] holds the full
 * a0..a3 (updated with what the callee leaves in them); s[k] is passed when bit k
 * of s_mask is set. Calls use the exact return PC and hidden r2 (call-at tuples). */
typedef struct board_regs {
    uint64_t a[4];
    uint64_t s[3];
    uint32_t s_mask;
    uint32_t stack[3];    /* outgoing stack argument words at sp+0x10.. */
    uint32_t stack_words;
    uint32_t f12;         /* single-precision first argument when use_f12 is set */
    uint32_t use_f12;
} board_regs;

static void board_regs_entry(board_regs *r)
{
    for (uint32_t k = 0u; k < 4u; ++k)
        r->a[k] = gdl_guest_gpr_read64(4u + k);
    r->s_mask = 0u;
    r->stack_words = 0u;
    r->use_f12 = 0u;
}

static uint64_t board_call(gaddr target, board_regs *r, uint64_t entry_r2,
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
        regs.preserve_fp_args = 1u;   /* the callee sees the live FPR12/FPR14 */
    }
    regs.stack_words = r->stack_words;
    for (uint32_t k = 0u; k < r->stack_words; ++k)
        regs.stack[k] = r->stack[k];
    if (r->s_mask & 1u) { regs.use_s0_64 = 1u; regs.s0_64 = r->s[0]; }
    if (r->s_mask & 2u) { regs.use_s1_64 = 1u; regs.s1_64 = r->s[1]; }
    if (r->s_mask & 4u) { regs.use_s2_64 = 1u; regs.s2_64 = r->s[2]; }
    gdl_guest_call_at(target, &regs, entry_r2, return_pc, frame);
    for (uint32_t k = 0u; k < 4u; ++k)
        r->a[k] = regs.a64[k];
    return regs.v0_64;
}

/* 0x80108908: read the board's memory, revision and SLI configuration into its info record. */
uint64_t sst1init_hw_80108908(uint64_t device, uint64_t info64)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    const gaddr frame = gdl_guest_frame(0x20u);
    const gaddr info = (gaddr)(uint32_t)info64;
    board_regs r;
    uint64_t value;

    board_regs_entry(&r);
    r.a[0] = device;
    r.a[1] = info64;
    r.s[0] = info64;
    r.s[1] = device;
    r.s_mask = 3u;

    value = board_call(FN_SST1_HW_8010851C, &r, gdl_guest_gpr_read64(2u), 0x80108924u, frame);
    GVAR(uint32_t, info + 0x68u) = (uint32_t)value;            /* frame-buffer size */

    r.a[0] = board_sx32((uint32_t)device + 0x21Cu);
    value = board_call(FN_SST1_READ32, &r, value, 0x80108930u, frame);
    value = board_sx32(((uint32_t)value & 0x700u) >> 8);
    GVAR(uint32_t, info + 0x60u) = (uint32_t)value;            /* fbi revision */

    r.a[0] = board_sx32((uint32_t)device + 0x244u);
    value = board_call(FN_SST1_READ32, &r, value, 0x80108944u, frame);
    value = board_sx32(((uint32_t)value >> 5) & 0xFu);
    GVAR(uint32_t, info + 0x28u) = (uint32_t)value;            /* tmu configuration */

    r.a[0] = board_sx32((uint32_t)device + 0x24Cu);
    value = board_call(FN_SST1_READ32, &r, value, 0x80108958u, frame);
    value &= 1u;
    if (value != 0u) {
        value = board_sx32(GVAR(uint32_t, info + 0x28u)) | 0x10u;
        GVAR(uint32_t, info + 0x28u) = (uint32_t)value;
    }

    r.a[0] = device;
    value = board_call(FN_SST1_HW_8010AA4C_ADDR, &r, value, 0x80108978u, frame);
    GVAR(uint32_t, info + 0xBCu) = (uint32_t)value;            /* SLI detected */

    gdl_guest_frame_release();
    return 1u;
}

/* 0x80108994: select the board with this code and copy its 236-byte descriptor out. */
uint64_t sst1init_hw_80108994(uint64_t board_code, uint64_t output64)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    const gaddr frame = gdl_guest_frame(0x18u);
    board_regs r;

    board_regs_entry(&r);
    r.a[0] = board_code;
    r.a[1] = output64;
    r.s[0] = output64;
    r.s_mask = 1u;
    const uint64_t found = board_call(FN_SST1_HW_8010D18C, &r, gdl_guest_gpr_read64(2u),
                                      0x801089A8u, frame);
    if (found == 1u) {
        const gaddr source = GVAR(gaddr, G_SST_CURRENT_BOARD);
        const gaddr output = (gaddr)(uint32_t)output64;
        for (uint32_t offset = 0u; offset < 0xECu; offset += 4u)
            GVAR(uint32_t, output + offset) = GVAR(uint32_t, source + offset);
    }
    gdl_guest_frame_release();
    return found;
}

/* 0x80108A1C: retry the memory probe and timing set-up up to five times, then enable video. */
uint64_t sst1init_hw_80108a1c(uint64_t device, uint64_t info64)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    const gaddr frame = gdl_guest_frame(0x20u);
    const gaddr info = (gaddr)(uint32_t)info64;
    uint64_t result = 0u;
    uint64_t value;
    uint32_t attempt = 0u;
    board_regs r;

    if (device == 0u)
        goto done;
    if (GVAR(uint32_t, info + 0x84u) != 0xDEADu) {
        result = 1u;   /* the info record was not prepared for a reset */
        goto done;
    }

    board_regs_entry(&r);
    r.s[1] = device;
    r.s[2] = info64;
    r.s_mask = 7u;
    value = 1u;
    do {
        r.s[0] = board_sx32(attempt);
        r.a[0] = device;
        r.a[1] = info64;
        value = board_call(FN_SST1_HW_80108908, &r, value, 0x80108A5Cu, frame);
        if (value != 0u) {
            r.a[0] = device;
            r.a[1] = info64;
            value = board_call(FN_SST1_HW_80108430, &r, value, 0x80108A70u, frame);
            if (value != 0u)
                break;
        }
        attempt += 1u;
        value = 1u;    /* slti result while another attempt remains */
    } while ((int32_t)attempt < 5);

    if (attempt != 5u) {
        r.s[0] = board_sx32(attempt);
        r.a[0] = device;
        r.a[1] = 0u;
        value = board_call(FN_SST1_800FD9C0, &r, 5u, 0x80108AA4u, frame);
        r.a[0] = device;
        r.a[1] = 1u;
        (void)board_call(FN_SST1_800FD9C0, &r, value, 0x80108AB0u, frame);
        result = 1u;
    }

done:
    gdl_guest_frame_release();
    return result;
}

/* 0x8010AA4C: detect once whether a second board is chained (SLI) and return the answer. */
uint64_t sst1init_hw_8010aa4c(uint64_t device)
{
    GDL_SAVED_OWN(0x40000000u); /* raw SW/LW: fp (saved_width_own.py) */
    const gaddr frame = gdl_guest_frame(0x20u);
    board_regs r;

    board_regs_entry(&r);
    /* The original spills a0 into its caller's argument slot and a local. */
    GVAR(uint32_t, frame + 0x20u) = (uint32_t)device;
    if (GVAR(uint32_t, G_SST_SLI_DETECT_DONE) == 0u) {
        GVAR(uint32_t, G_SST_SLI_DETECT_DONE) = 1u;
        const uint32_t base = GVAR(uint32_t, frame + 0x20u);
        GVAR(uint32_t, frame + 0x10u) = base;
        const uint64_t address = board_sx32(base + 0x244u);
        r.a[0] = address;
        const uint64_t status = board_call(FN_SST1_READ32, &r, address, 0x8010AAB0u, frame);
        if ((status & 0x4000u) != 0u && GVAR(uint32_t, G_SST_BOARD_COUNT) >= 2u)
            GVAR(uint32_t, G_SST_SLI_DETECTED) = 1u;
    }
    const uint64_t result = board_sx32(GVAR(uint32_t, G_SST_SLI_DETECTED));
    gdl_guest_frame_release();
    return result;
}

/* 0x8010AB08: initialise a board with the full (non-resume) set-up. */
uint64_t sst1init_hw_8010ab08(uint64_t device)
{
    GDL_SAVED_OWN(0x40000000u); /* raw SW/LW: fp (saved_width_own.py) */
    const gaddr frame = gdl_guest_frame(0x18u);
    board_regs r;

    board_regs_entry(&r);
    GVAR(uint32_t, frame + 0x18u) = (uint32_t)device;   /* spilled to the caller's slot */
    r.a[0] = board_sx32(GVAR(uint32_t, frame + 0x18u));
    r.a[1] = 1u;
    const uint64_t result = board_call(FN_SST1_HW_8010AB54, &r, gdl_guest_gpr_read64(2u),
                                       0x8010AB2Cu, frame);
    gdl_guest_frame_release();
    return result;
}

/* 0x8010DA28: count the Voodoo2 boards (3dfx 0x121A:0x0002) on the PCI bus; only slot 0 is probed. */
uint64_t sst1init_hw_8010da28(void)
{
    GDL_SAVED_OWN(0x40000000u); /* raw SW/LW: fp (saved_width_own.py) */
    const gaddr frame = gdl_guest_frame(0x28u);
    const gaddr found_device = frame + 0x1Cu;
    board_regs r;

    board_regs_entry(&r);
    GVAR(uint32_t, G_SST_PCI_BOARDS_FOUND) = 0u;
    /* The loop bound is "index == 0", so the probe runs exactly once. */
    for (uint32_t index = 0u; index == 0u; ++index) {
        const uint64_t local = board_sx32(found_device);
        r.a[0] = 0x121Au;
        r.a[1] = 2u;
        r.a[2] = local;
        r.a[3] = board_sx32(index);
        if (board_call(FN_PCI_FIND_DEVICE, &r, local, 0x8010DA98u, frame) != 0u)
            GVAR(uint32_t, G_SST_PCI_BOARDS_FOUND) += 1u;
    }
    const uint64_t result = board_sx32(GVAR(uint32_t, G_SST_PCI_BOARDS_FOUND));
    gdl_guest_frame_release();
    return result;
}

/* 0x8010DB44: open a board in a resolution/refresh mode, choosing triple or double
 * buffering from the frame-buffer memory the mode needs. */
uint64_t sst1init_hw_8010db44(uint64_t device64, uint64_t resolution64,
                              uint64_t refresh64, uint64_t unused)
{
    GDL_SAVED_OWN(0x40000000u); /* raw SW/LW: fp (saved_width_own.py) */
    const gaddr frame = gdl_guest_frame(0x38u);
    const uint64_t device = board_sx32((uint32_t)device64);
    uint64_t result = 0u;
    board_regs r;
    (void)unused;

    board_regs_entry(&r);
    if (device == 0u)
        goto done;
    r.a[0] = device;
    result = board_call(FN_SST1_HW_8010D18C, &r, device, 0x8010DB88u, frame);
    if (result == 0u)
        goto done;

    r.a[0] = board_sx32((uint32_t)resolution64);
    r.a[1] = board_sx32((uint32_t)refresh64);
    const uint64_t timing = board_sx32((uint32_t)board_call(FN_SST1_HW_8010FDC0, &r, result,
                                                            0x8010DBDCu, frame));
    result = 0u;
    if (timing == 0u)
        goto done;

    const gaddr board = GVAR(gaddr, G_SST_CURRENT_BOARD);
    const uint32_t fb_megabytes = GVAR(uint32_t, board + 0x68u);
    uint32_t memory = fb_megabytes == 1u ? 0x100u : fb_megabytes == 2u ? 0x200u : 0x400u;
    if (GVAR(uint32_t, board + 0xBCu) != 0u)
        memory <<= 1;                                  /* SLI doubles the memory */

    const uint32_t pages = GVAR(uint32_t, (gaddr)timing + 0x28u);
    uint32_t triple_buffer;
    if (pages * 3u < memory)
        triple_buffer = 1u;
    else if (pages * 2u < memory)
        triple_buffer = 0u;
    else
        goto done;                                     /* not even two buffers fit */

    r.a[0] = device;
    r.a[1] = board_sx32((uint32_t)resolution64);
    r.a[2] = board_sx32((uint32_t)refresh64);
    r.a[3] = 2u;                                       /* colour buffers */
    r.stack[0] = triple_buffer;
    r.stack[1] = 0u;
    r.stack[2] = 1u;
    r.stack_words = 3u;
    result = board_call(FN_SST1_HW_8010DD50, &r, 1u, 0x8010DD28u, frame);

done:
    gdl_guest_frame_release();
    return result;
}

/* 0x80111FBC: walk the board list and set the mode on the first board that accepts it
 * (up to 100 tries per board); that board becomes the active one. */
uint64_t sst1init_hw_80111fbc(uint64_t mode64)
{
    GDL_SAVED_OWN(0x40000000u); /* raw SW/LW: fp (saved_width_own.py) */
    const gaddr frame = gdl_guest_frame(0x28u);
    uint64_t result = 0u;
    board_regs r;

    board_regs_entry(&r);
    for (gaddr node = GVAR(gaddr, G_SST_BOARD_LIST); node != 0u;
         node = GVAR(gaddr, node + 0xD8u)) {
        if (GVAR(uint32_t, node + 0xC8u) == 0u)
            continue;
        for (uint32_t attempt = 0u; attempt < 100u; ++attempt) {
            r.a[0] = board_sx32((uint32_t)mode64);
            r.a[1] = board_sx32(GVAR(uint32_t, node + 0xC8u));
            result = board_sx32((uint32_t)board_call(FN_SST1_HW_801119B0, &r,
                                                     board_sx32(node), 0x80112034u, frame));
            if (result == 1u) {
                GVAR(gaddr, G_SST_ACTIVE_BOARD) = node;
                break;
            }
        }
        if (result == 1u)
            break;
    }
    gdl_guest_frame_release();
    return result;
}

/* 0x801119B0: run a register script on one board. Each 16-byte op is
 * { u8 kind, u8 reg, u16 pad, u32 value, u32 mask, op *next }:
 * 0 write value; 1 read, mask, or value, write back; 2 read; 3 read and require value;
 * 4 read and push on the register stack; 5 pop, mask, or value, write.
 * Returns 0 on a failed check, a stack underflow or overflow or an unknown kind, else 1. */
uint64_t sst1init_hw_801119b0(uint64_t device64, uint64_t script64)
{
    GDL_SAVED_OWN(0x40000000u); /* raw SW/LW: fp (saved_width_own.py) */
    const gaddr frame = gdl_guest_frame(0x28u);
    const uint64_t device = board_sx32((uint32_t)device64);
    uint64_t result = 1u;
    board_regs r;

    board_regs_entry(&r);
    for (gaddr op = (gaddr)(uint32_t)script64; op != 0u; op = GVAR(gaddr, op + 0xCu)) {
        const uint32_t kind = GVAR(uint8_t, op);
        const uint32_t reg = GVAR(uint8_t, op + 1u);
        const uint64_t op64 = board_sx32(op);
        uint64_t value;

        r.a[0] = device;
        r.a[1] = reg;
        switch (kind) {
        case 0u:
            r.a[2] = board_sx32(GVAR(uint32_t, op + 4u));
            (void)board_call(FN_SST1_HW_801118EC, &r, reg, 0x80111A20u, frame);
            continue;
        case 1u:
            value = board_call(FN_SST1_HW_80111800, &r, op64, 0x80111A54u, frame);
            r.a[0] = device;
            r.a[1] = reg;
            r.a[2] = board_sx32(((uint32_t)value & GVAR(uint32_t, op + 8u)) |
                                GVAR(uint32_t, op + 4u));
            (void)board_call(FN_SST1_HW_801118EC, &r, reg, 0x80111AB4u, frame);
            continue;
        case 5u: {
            /* The entry below the new top is read before the underflow check. */
            const uint32_t top = GVAR(uint32_t, G_SST_REG_STACK_COUNT) - 1u;
            GVAR(uint32_t, G_SST_REG_STACK_COUNT) = top;
            value = GVAR(uint32_t, G_SST_REG_STACK + top * 4u);
            if ((int32_t)top < 0) {
                result = 0u;
                goto done;
            }
            r.a[2] = board_sx32(((uint32_t)value & GVAR(uint32_t, op + 8u)) |
                                GVAR(uint32_t, op + 4u));
            (void)board_call(FN_SST1_HW_801118EC, &r, reg, 0x80111B78u, frame);
            continue;
        }
        case 2u:
            (void)board_call(FN_SST1_HW_80111800, &r, op64, 0x80111BACu, frame);
            continue;
        case 4u: {
            value = board_call(FN_SST1_HW_80111800, &r, op64, 0x80111BE0u, frame);
            const uint32_t count = GVAR(uint32_t, G_SST_REG_STACK_COUNT);
            GVAR(uint32_t, G_SST_REG_STACK + count * 4u) = (uint32_t)value;
            GVAR(uint32_t, G_SST_REG_STACK_COUNT) = count + 1u;
            if (count + 1u == 16u) {
                result = 0u;            /* the stack is full */
                goto done;
            }
            continue;
        }
        case 3u:
            value = board_call(FN_SST1_HW_80111800, &r, op64, 0x80111C64u, frame);
            if (value != board_sx32(GVAR(uint32_t, op + 4u))) {
                result = 0u;
                goto done;
            }
            continue;
        default:
            result = 0u;
            goto done;
        }
    }
done:
    gdl_guest_frame_release();
    return result;
}

/* 0x80111CD0: with the PCI init registers 0x214/0x218 saved, enable the DAC access
 * bits, set the video mode, run the DAC set-up that recognises the board, set the
 * mode again and restore the registers. Returns the DAC set-up result (0 on failure). */
uint64_t sst1init_hw_80111cd0(uint64_t device64)
{
    GDL_SAVED_OWN(0x40000000u); /* raw SW/LW: fp (saved_width_own.py) */
    const gaddr frame = gdl_guest_frame(0x38u);
    const uint32_t device = (uint32_t)device64;
    const gaddr local = frame + 0x18u;
    uint64_t result = 0u;
    uint64_t r2;
    board_regs r;

    board_regs_entry(&r);
    if (device == 0u)
        goto done;

#define CALL1(fn, a0, entry_r2, pc) (r.a[0] = (a0), board_call((fn), &r, (entry_r2), (pc), frame))
#define CALL2(fn, a0, a1, entry_r2, pc) \
    (r.a[0] = (a0), r.a[1] = (a1), board_call((fn), &r, (entry_r2), (pc), frame))
    {
        const uint64_t dev = board_sx32(device);
        const uint64_t init0 = board_sx32(device + 0x214u);
        const uint64_t init1 = board_sx32(device + 0x218u);

        r2 = CALL1(FN_SST1_DELAY, 10u, 0u, 0x80111D34u);
        (void)CALL1(FN_SST1_IDLE, dev, r2, 0x80111D40u);
        const uint32_t saved_init0 = (uint32_t)CALL1(FN_SST1_READ32, init0, init0, 0x80111D54u);
        const uint32_t saved_init1 = (uint32_t)CALL1(FN_SST1_READ32, init1, init1, 0x80111D6Cu);
        r2 = CALL1(FN_SST1_READ32, init0, init0, 0x80111D84u) | 0x100u;
        (void)CALL2(FN_SST1_WRITE32, init0, r2, r2, 0x80111DA4u);
        r2 = CALL1(FN_SST1_READ32, init1, init1, 0x80111DB8u) & 0xFFFFFFFFFFBFFFFFull;
        r2 = CALL2(FN_SST1_WRITE32, init1, r2, r2, 0x80111DDCu);
        r2 = CALL1(FN_SST1_DELAY, 10u, r2, 0x80111DE8u);
        (void)CALL1(FN_SST1_IDLE, dev, r2, 0x80111DF4u);

        GVAR(uint32_t, local) = 5u;
        r.a[0] = board_sx32(GVAR(uint32_t, G_SST_VIDEO_RES));
        r.a[1] = board_sx32(GVAR(uint32_t, G_SST_VIDEO_RES + 4u));
        r.a[2] = board_sx32(GVAR(uint32_t, G_SST_VIDEO_RES + 8u));
        r.a[3] = board_sx32(GVAR(uint32_t, G_SST_FB_BASE));
        r.stack[0] = local;
        r.stack_words = 1u;
        r2 = board_call(FN_SST1_SET_VIDEO, &r, board_sx32(local), 0x80111E2Cu, frame);
        r.stack_words = 0u;
        if (r2 == 0u)
            goto done;

        r2 = CALL1(FN_SST1_DELAY, 10u, r2, 0x80111E4Cu);
        (void)CALL1(FN_SST1_IDLE, dev, r2, 0x80111E58u);
        const uint64_t dac_kind = board_sx32(GVAR(uint32_t, G_SST_DAC_KIND));
        if (dac_kind == 1u) {
            result = CALL1(FN_SST1_HW_80111FBC, dev, dac_kind, 0x80111E78u);
        } else {
            /* Try the DAC set-ups in turn until one reports 1. */
            result = board_sx32((uint32_t)CALL1(FN_SST1_HW_80112678, dev, dac_kind, 0x80111E90u));
            if (result != 1u) {
                result = board_sx32((uint32_t)CALL1(FN_SST1_HW_801120C4, dev, result, 0x80111EB8u));
                if (result != 1u)
                    result = CALL1(FN_SST1_HW_8011239C, dev, result, 0x80111EE0u);
            }
        }
        result = board_sx32((uint32_t)result);

        GVAR(uint32_t, local) = 3u;
        r.a[0] = board_sx32(GVAR(uint32_t, G_SST_VIDEO_RES));
        r.a[1] = board_sx32(GVAR(uint32_t, G_SST_VIDEO_RES + 4u));
        r.a[2] = board_sx32(GVAR(uint32_t, G_SST_VIDEO_RES + 8u));
        r.a[3] = board_sx32(GVAR(uint32_t, G_SST_FB_BASE));
        r.stack[0] = local;
        r.stack_words = 1u;
        r2 = board_call(FN_SST1_SET_VIDEO, &r, board_sx32(local), 0x80111F20u, frame);
        r.stack_words = 0u;
        if (r2 == 0u) {
            result = 0u;
            goto done;
        }
        r2 = CALL1(FN_SST1_DELAY, 10u, r2, 0x80111F40u);
        (void)CALL1(FN_SST1_IDLE, dev, r2, 0x80111F4Cu);
        (void)CALL2(FN_SST1_WRITE32, init0, board_sx32(saved_init0), init0, 0x80111F64u);
        r2 = CALL2(FN_SST1_WRITE32, init1, board_sx32(saved_init1), init1, 0x80111F7Cu);
        r2 = CALL1(FN_SST1_DELAY, 10u, r2, 0x80111F88u);
        (void)CALL1(FN_SST1_IDLE, dev, r2, 0x80111F94u);
    }
#undef CALL1
#undef CALL2
done:
    gdl_guest_frame_release();
    return result;
}

/* Glide library state set up by 0x801114CC. */
#define G_GLIDE_INITIALIZED    0x80258238u /* uint32_t: result of the first initialisation */
#define G_GLIDE_DEBUG_LEVEL    0x80258218u /* uint32_t */
#define G_GLIDE_STATE_ZERO_A   0x8025825Cu /* six uint32_t flags cleared at start-up: 25C, 260, 264, 258, 274, 278 */
#define G_GLIDE_ENV_A          0x8025827Cu /* int32_t: environment overrides, -1 = unset (27C, 280, 26C, 268) */
#define G_GLIDE_ENV_ZERO       0x80258270u /* int32_t: environment override defaulting to 0 */
#define G_GLIDE_ALPHA_MASK     0x80258284u /* uint32_t: 0xFFFF */
#define G_GLIDE_MAX_LOD        0x80258288u /* uint32_t: 0x3F */
#define G_GLIDE_FLOAT_BASE     0x8025823Cu /* 0x23C = 0, then floats 0.5, 1.0, 255.0 and a 0.5-epsilon at 0x254 */
#define G_GLIDE_CURRENT_GC     0x80258214u /* gaddr: current Glide context */
#define G_GLIDE_GC_TABLE_PTR   0x8025821Cu /* gaddr: points at the context table 0x802582F4 */
#define G_GLIDE_BOARD_RECORDS  0x802582CCu /* int32_t count followed by 36-byte board records */
#define G_GLIDE_GC_ARRAY       0x802896F0u /* 0x31424-byte Glide contexts, one per board */
#define G_GLIDE_ERROR_CALLBACK 0x8021D3E4u /* void (*)(const char *message, int fatal) */

#define FN_GLIDE_DEBUG_INIT    0x8010665Cu
#define FN_GLIDE_SET_ERROR_FN  0x80106B64u
#define FN_GLIDE_ERROR_DEFAULT 0x80106B70u
#define FN_SST1_DEBUG_LEVEL    0x800FB904u
#define FN_SST1_HW_80110D08    0x80110D08u /* find and map every board */
#define FN_SST1_ERROR_TEXT     0x800FB8FCu
#define FN_SPRINTF             0x8011BA20u
#define FN_PCI_ERROR_TEXT      0x800F7848u
#define FN_SST1_HW_80111394    0x80111394u
#define FN_GLIDE_MIP_OFFSETS   0x801056D0u

/* 0x801114CC: one-time Glide initialisation: debug output, library defaults, board
 * discovery (with an error report through the error callback on failure), per-board
 * context reset and the mip-map offset tables. Returns the board discovery result. */
uint64_t sst1init_hw_801114cc(void)
{
    GDL_SAVED_OWN(0x40000000u); /* raw SW/LW: fp (saved_width_own.py) */
    const gaddr frame = gdl_guest_frame(0xA8u);
    const gaddr message = frame + 0x18u;
    board_regs r;
    uint64_t r2;

    board_regs_entry(&r);
    if (GVAR(uint32_t, G_GLIDE_INITIALIZED) != 0u) {
        const uint64_t done = board_sx32(GVAR(uint32_t, G_GLIDE_INITIALIZED));
        gdl_guest_frame_release();
        return done;
    }

    r2 = board_call(FN_GLIDE_DEBUG_INIT, &r, 0u, 0x801114FCu, frame);
    r.a[0] = board_sx32(FN_GLIDE_ERROR_DEFAULT);
    r2 = board_call(FN_GLIDE_SET_ERROR_FN, &r, r2, 0x8011150Cu, frame);
    r2 = board_call(FN_SST1_DEBUG_LEVEL, &r, r2, 0x80111514u, frame);
    GVAR(uint32_t, G_GLIDE_DEBUG_LEVEL) = (uint32_t)r2;

    GVAR(uint32_t, 0x8025825Cu) = 0u;
    GVAR(uint32_t, 0x80258260u) = 0u;
    GVAR(uint32_t, 0x80258264u) = 0u;
    GVAR(uint32_t, 0x80258258u) = 0u;
    GVAR(uint32_t, 0x80258274u) = 0u;
    GVAR(uint32_t, 0x80258278u) = 0u;
    /* Environment overrides are compiled out: every getenv branch is dead. */
    GVAR(int32_t, 0x8025827Cu) = -1;
    GVAR(int32_t, 0x80258280u) = -1;
    GVAR(int32_t, 0x8025826Cu) = -1;
    GVAR(int32_t, 0x80258268u) = -1;
    GVAR(int32_t, G_GLIDE_ENV_ZERO) = 0;
    GVAR(uint32_t, G_GLIDE_ALPHA_MASK) = 0xFFFFu;
    GVAR(uint32_t, G_GLIDE_MAX_LOD) = 0x3Fu;
    GVAR(uint32_t, 0x8025823Cu) = 0u;
    GVAR(uint32_t, 0x80258240u) = 0x3F000000u;   /* 0.5f */
    GVAR(uint32_t, 0x80258244u) = 0x3F800000u;   /* 1.0f */
    GVAR(uint32_t, 0x80258248u) = 0x437F0000u;   /* 255.0f */
    GVAR(uint32_t, 0x80258254u) = 0x3F0000A8u;   /* 0.5f plus 168 ulp */
    GVAR(uint32_t, G_GLIDE_CURRENT_GC) = 0u;
    GVAR(uint32_t, G_GLIDE_GC_TABLE_PTR) = 0x802582F4u;

    const uint64_t found = board_call(FN_SST1_HW_80110D08, &r, board_sx32(0x802582F4u),
                                      0x801116ECu, frame);
    if ((uint32_t)found == 0u) {
        uint32_t text = message;
        GVAR(uint32_t, frame + 0x98u) = text;
        r2 = board_call(FN_SST1_ERROR_TEXT, &r, board_sx32(message), 0x8011170Cu, frame);
        if (r2 == 0u) {
            r.a[0] = board_sx32(message);
            r.a[1] = board_sx32(0x80150BA0u);
            r.a[2] = board_sx32(0x80150BCCu);
            r.a[3] = board_sx32(0x80150BE4u);
            (void)board_call(FN_SPRINTF, &r, board_sx32(message), 0x8011173Cu, frame);
        } else {
            text = (uint32_t)board_call(FN_PCI_ERROR_TEXT, &r, r2, 0x8011174Cu, frame);
            GVAR(uint32_t, frame + 0x98u) = text;
        }
        const uint32_t callback = GVAR(uint32_t, G_GLIDE_ERROR_CALLBACK);
        r.a[0] = board_sx32(text);
        r.a[1] = 1u;
        (void)board_call(callback, &r, board_sx32(callback), 0x80111768u, frame);
    }

    for (int32_t board = 0; board < GVAR(int32_t, G_GLIDE_BOARD_RECORDS); ++board) {
        GVAR(uint32_t, G_GLIDE_GC_ARRAY + (uint32_t)board * 0x31424u) = 0u;
        r.a[0] = board_sx32((uint32_t)board);
        r.a[1] = board_sx32(G_GLIDE_BOARD_RECORDS);
        (void)board_call(FN_SST1_HW_80111394, &r, board_sx32((uint32_t)board), 0x801117C0u, frame);
    }
    (void)board_call(FN_GLIDE_MIP_OFFSETS, &r, 0u, 0x801117DCu, frame);
    GVAR(uint32_t, G_GLIDE_INITIALIZED) = (uint32_t)found;
    gdl_guest_frame_release();
    return board_sx32((uint32_t)found);
}

#define FN_SST1_GET_VIDEO      0x800FB340u /* read the video timing for a resolution */
#define FN_SST1_IDLE_NOWAIT    0x800FB934u /* flush the board's command stream */

/* 0x8010A7B8: bring up the SLI slave of a board: program the slave's video timing
 * with the SLI bits cleared, release its reset (bit 23 of init register 0x214) until
 * the bit reads back clear (at most ten tries), then release the master the same way.
 * Returns 1 on success or when the board has no slave, else 0. */
uint64_t sst1init_hw_8010a7b8(uint64_t master64)
{
    GDL_SAVED_OWN(0x40000000u); /* raw SW/LW: fp (saved_width_own.py) */
    const gaddr frame = gdl_guest_frame(0x38u);
    const gaddr video_in = frame + 0x24u;
    const gaddr video_out = frame + 0x20u;
    const uint32_t master = (uint32_t)master64;
    uint64_t result = 0u;
    uint64_t r2;
    board_regs r;

    board_regs_entry(&r);
    r.a[0] = board_sx32(master);
    if (board_call(FN_SST1_HW_8010D18C, &r, board_sx32(master), 0x8010A7E0u, frame) == 0u)
        goto done;

    const gaddr board = GVAR(gaddr, G_SST_CURRENT_BOARD);
    const uint32_t slave = GVAR(uint32_t, board + 0xC4u);
    if (slave == 0u) {
        result = 1u;
        goto done;
    }
    GVAR(uint32_t, board + 0xC4u) = 0u;

    const uint64_t slave64 = board_sx32(slave);
    const uint64_t slave_init0 = board_sx32(slave + 0x214u);
    r2 = board_sx32(board);
    for (uint32_t attempt = 0u;;) {
        r.a[0] = slave64;
        if (board_call(FN_SST1_HW_8010D18C, &r, r2, 0x8010A854u, frame) == 0u)
            goto done;

        r.a[0] = board_sx32(GVAR(uint32_t, G_SST_VIDEO_RES));
        r.a[1] = board_sx32(GVAR(uint32_t, G_SST_VIDEO_RES + 4u));
        r.a[2] = board_sx32(GVAR(uint32_t, G_SST_VIDEO_RES + 8u));
        r.a[3] = board_sx32(GVAR(uint32_t, G_SST_FB_BASE));
        r.stack[0] = video_in;
        r.stack_words = 1u;
        r2 = board_call(FN_SST1_GET_VIDEO, &r, board_sx32(video_in), 0x8010A898u, frame);
        if (r2 == 0u) {
            r.stack_words = 0u;
            goto done;
        }
        GVAR(uint32_t, video_out) = GVAR(uint32_t, video_in) & 0x007FF3FFu;   /* SLI bits off */
        r.a[0] = board_sx32(GVAR(uint32_t, G_SST_VIDEO_RES));
        r.a[1] = board_sx32(GVAR(uint32_t, G_SST_VIDEO_RES + 4u));
        r.a[2] = board_sx32(GVAR(uint32_t, G_SST_VIDEO_RES + 8u));
        r.a[3] = board_sx32(GVAR(uint32_t, G_SST_FB_BASE));
        r.stack[0] = video_out;
        r2 = board_call(FN_SST1_SET_VIDEO, &r, board_sx32(video_out), 0x8010A8F0u, frame);
        r.stack_words = 0u;
        if (r2 == 0u)
            goto done;

        r.a[0] = slave_init0;
        r2 = board_call(FN_SST1_READ32, &r, slave_init0, 0x8010A918u, frame) & 0xFFFFFFFFFF7FFFFFull;
        r.a[0] = slave_init0;
        r.a[1] = r2;
        r2 = board_call(FN_SST1_WRITE32, &r, r2, 0x8010A93Cu, frame);
        r.a[0] = slave64;
        (void)board_call(FN_SST1_IDLE_NOWAIT, &r, r2, 0x8010A948u, frame);
        r.a[0] = slave_init0;
        r2 = board_call(FN_SST1_READ32, &r, slave_init0, 0x8010A95Cu, frame) & 0x00800000u;
        if (r2 == 0u)
            break;                      /* the slave left reset */
        attempt += 1u;
        if (attempt >= 10u)
            goto done;
        r2 = 1u;                        /* sltiu result */
    }

    {
        const uint64_t master_init0 = board_sx32(master + 0x214u);
        r.a[0] = board_sx32(master);
        if (board_call(FN_SST1_HW_8010D18C, &r, 0u, 0x8010A9D0u, frame) == 0u)
            goto done;
        r.a[0] = master_init0;
        r2 = board_call(FN_SST1_READ32, &r, master_init0, 0x8010A9F8u, frame) & 0xFFFFFFFFFF7FFFFFull;
        r.a[0] = master_init0;
        r.a[1] = r2;
        r2 = board_call(FN_SST1_WRITE32, &r, r2, 0x8010AA1Cu, frame);
        r.a[0] = board_sx32(master);
        (void)board_call(FN_SST1_IDLE_NOWAIT, &r, r2, 0x8010AA28u, frame);
        result = 1u;
    }
done:
    gdl_guest_frame_release();
    return result;
}

#define G_SST_BOARDS_FOUND_ONCE 0x8021CB68u /* uint32_t: board discovery already ran */
#define G_GLIDE_BOARD_COUNT     0x802582CCu /* int32_t: boards with a Glide context */
#define G_GLIDE_BOARD_TABLE     0x802582D0u /* 36-byte records: type, fb MB, fbi rev+0x100, tmus, sli, {tmu rev, tmu MB}[] */
#define G_GLIDE_GC0             0x802582F4u /* first 0x31424-byte Glide context */
#define GLIDE_GC_STRIDE         0x31424u
#define G_GLIDE_GC_OPEN         0x80289714u /* uint32_t in each context: board usable */
#define FN_SST1_HW_8010DB10     0x8010DB10u /* select the board's PCI enable state */
#define FN_SST1_HW_8010B740     0x8010B740u /* initialise the board's frame buffer and TMUs */
#define FN_SST1_HW_8010AB08     0x8010AB08u
#define FN_SST1_HW_80108994     0x80108994u
#define FN_MEMSET               0x800CD8D0u
#define FN_PCI_SET_COMMAND      0x800F7840u /* write a PCI command/enable word */

/* 0x80110D08: discover the Voodoo board(s) once: map and initialise each one, read its
 * descriptor and fill the Glide board table and per-board Glide context (memory bases,
 * TMU layout). A board that fails initialisation is disabled again. Returns 1 when a
 * board was set up (on later calls: whether any board exists). */
uint64_t sst1init_hw_80110d08(void)
{
    GDL_SAVED_OWN(0x40000000u); /* raw SW/LW: fp (saved_width_own.py) */
    const gaddr frame = gdl_guest_frame(0x140u);
    const gaddr info = frame + 0x20u;          /* 236-byte copy of the board descriptor */
    const uint32_t max_boards = 1u;
    const uint32_t min_fb_mb = 4u;
    uint32_t sli_toggle = 0u;
    uint32_t slot = 0u;
    uint32_t result = 0u;
    board_regs r;

    board_regs_entry(&r);
    if (GVAR(uint32_t, G_SST_BOARDS_FOUND_ONCE) != 0u) {
        result = GVAR(int32_t, G_GLIDE_BOARD_COUNT) != 0;
        goto done;
    }

    for (uint32_t pci_index = 0u; pci_index < max_boards; ++pci_index) {
        uint32_t ready = 0u;
        gaddr have_info = 0u;

        r.a[0] = board_sx32(pci_index);
        const uint32_t device = (uint32_t)board_call(FN_SST1_HW_8010AB08, &r, 1u, 0x80110D78u, frame);
        const uint64_t device64 = board_sx32(device);
        if (device != 0u) {
            r.a[0] = device64;
            r.a[1] = board_sx32(info);
            if (board_call(FN_SST1_HW_80108994, &r, board_sx32(info), 0x80110D9Cu, frame) != 0u) {
                GVAR(uint32_t, info + 4u) = device;
                have_info = info;
            }
        }
        if (device == 0u || have_info == 0u || GVAR(uint32_t, info + 0x20u) < min_fb_mb)
            continue;

        const gaddr table = G_GLIDE_BOARD_TABLE + slot * 36u;
        const gaddr gc = G_GLIDE_GC0 + slot * GLIDE_GC_STRIDE;
        GVAR(uint32_t, table) = 3u;                       /* Voodoo2 */
        uint64_t r2 = board_sx32(sli_toggle);
        if (sli_toggle == 0u) {
            r.a[0] = device64;
            r.a[1] = 1u;
            r2 = board_call(FN_SST1_HW_8010DB10, &r, 0u, 0x80110E28u, frame);
        }
        r.a[0] = device64;
        uint64_t ok = board_call(FN_SST1_HW_8010B740, &r, r2, 0x80110E34u, frame);
        if (ok != 0u) {
            r.a[0] = device64;
            r.a[1] = board_sx32(info);
            ok = board_call(FN_SST1_HW_80108994, &r, board_sx32(info), 0x80110E50u, frame);
        }
        if (ok != 0u) {
            GVAR(uint32_t, gc + 0x00u) = device;              /* register base */
            GVAR(uint32_t, gc + 0x04u) = device;
            GVAR(uint32_t, gc + 0x0Cu) = device + 0x400000u;  /* LFB */
            GVAR(uint32_t, gc + 0x08u) = device + 0x800000u;  /* texture memory */
            GVAR(uint32_t, gc + 0x3DCu) = 0xFFu;
            GVAR(uint32_t, gc + 0x3E0u) = GVAR(uint32_t, info + 0x38u);
            GVAR(uint32_t, gc + 0x10u) = GVAR(uint32_t, info + 0xC4u);
            const uint32_t sli = GVAR(uint32_t, info + 0xBCu);
            GVAR(uint32_t, gc + 0x3F4u) = sli;
            GVAR(uint32_t, table + 0x10u) = sli;
            sli_toggle = GVAR(uint32_t, info + 0xBCu) != 0u ? (sli_toggle == 0u) : 0u;
            GVAR(uint32_t, gc + 0x3E8u) = GVAR(uint32_t, info + 0x90u);
            GVAR(uint32_t, gc + 0x3E4u) = GVAR(uint32_t, info + 0x68u);
            GVAR(uint32_t, G_GLIDE_BOARD_COUNT) += 1u;
            GVAR(uint32_t, table + 0x08u) = GVAR(uint32_t, info + 0x20u) + 0x100u;
            GVAR(uint32_t, table + 0x04u) = GVAR(uint32_t, info + 0x68u);
            GVAR(uint32_t, table + 0x0Cu) = GVAR(uint32_t, info + 0x90u);
            for (uint32_t tmu = 0u; tmu < GVAR(uint32_t, info + 0x90u); ++tmu) {
                const uint32_t tmu_mb = GVAR(uint32_t, info + 0x9Cu + tmu * 4u);
                const gaddr tmu_state = gc + 0x3A4u + tmu * 28u;
                GVAR(uint32_t, table + 0x14u + tmu * 8u) = GVAR(uint32_t, info + 0x84u);
                GVAR(uint32_t, table + 0x18u + tmu * 8u) = tmu_mb;
                r.a[0] = board_sx32(tmu_state);
                r.a[1] = 0u;
                r.a[2] = 0x1Cu;
                (void)board_call(FN_MEMSET, &r, board_sx32(tmu_state), 0x801111E4u, frame);
                GVAR(uint32_t, tmu_state + 0x04u) = tmu_mb << 20;   /* TMU memory size */
                GVAR(int32_t, tmu_state + 0x10u) = -1;
                GVAR(int32_t, tmu_state + 0x0Cu) = -1;
            }
            ready = 1u;
            GVAR(uint32_t, G_GLIDE_GC_OPEN + slot * GLIDE_GC_STRIDE) = 1u;
            result = 1u;
            slot += 1u;
        }
        if (ready == 0u && device != 0u) {
            r.a[0] = device64;
            r.a[1] = 0u;
            r2 = board_call(FN_SST1_HW_8010DB10, &r, device64, 0x8011131Cu, frame);
            r.a[0] = device64;
            r.a[1] = 0x01000000u;
            (void)board_call(FN_PCI_SET_COMMAND, &r, r2, 0x8011132Cu, frame);
        }
    }
    GVAR(uint32_t, G_SST_BOARDS_FOUND_ONCE) = 1u;
done:
    gdl_guest_frame_release();
    return board_sx32(result);
}

#define G_SST_CDB8_CLEAR       0x8021D3ECu /* uint32_t: cleared when a board is re-initialised */
#define G_SST_CB64_FLAG        0x8021CB64u /* uint32_t: cleared after the re-initialisation */
#define FN_SST1_SET_CLUT       0x800FCB24u /* load the default colour look-up table */
#define FN_SST1_GAMMA          0x800FC2D0u /* enable the board's video output */
#define FN_SST1_HW_80112A3C    0x80112A3Cu /* build a gamma table for a gamma value */
#define FN_SST1_HW_8010FB28    0x8010FB28u /* load a gamma table into the DAC */
#define FN_SST1_HW_8010A7B8    0x8010A7B8u
#define FN_SST1_FINISH         0x800FB46Cu /* end of the board initialisation sequence */

/* 0x8010CDB8: re-initialise a board (and its SLI slave): reload the CLUT when needed,
 * bring up the slave, then for each board reset the FBI/TREX FIFOs and graphics
 * pipeline (init registers 0x210..0x218), enable video and load a gamma 3.0 table.
 * Returns 1, or 0 when a board cannot be selected or the slave fails. */
uint64_t sst1init_hw_8010cdb8(uint64_t device64)
{
    GDL_SAVED_OWN(0x40000000u); /* raw SW/LW: fp (saved_width_own.py) */
    const gaddr frame = gdl_guest_frame(0x50u);
    const gaddr gamma_table = frame + 0x30u;
    const uint32_t device = (uint32_t)device64;
    const uint64_t dev = board_sx32(device);
    uint64_t result = 0u;
    uint64_t r2;
    board_regs r;

    board_regs_entry(&r);
    if (device == 0u)
        goto done;
    r.a[0] = dev;
    if (board_call(FN_SST1_HW_8010D18C, &r, dev, 0x8010CDF8u, frame) == 0u)
        goto done;

    GVAR(uint32_t, G_SST_CDB8_CLEAR) = 0u;
    const gaddr board = GVAR(gaddr, G_SST_CURRENT_BOARD);
    const uint32_t has_slave = GVAR(uint32_t, board + 0xC4u) != 0u;
    const uint32_t slave = GVAR(uint32_t, board + 0xC4u);
    r.a[0] = dev;
    (void)board_call(FN_SST1_IDLE_NOWAIT, &r, board_sx32(GVAR(gaddr, G_SST_CURRENT_BOARD)),
                     0x8010CE44u, frame);

    const gaddr current = GVAR(gaddr, G_SST_CURRENT_BOARD);
    uint64_t clut_r2 = board_sx32(current);
    int load_clut = GVAR(uint32_t, current + 0x58u) != 0u;
    if (!load_clut) {
        clut_r2 = GVAR(volatile uint32_t, device + 0x24Cu) & 0x100u;   /* fbiInit3 bit 8 */
        load_clut = clut_r2 != 0u;
    }
    r2 = clut_r2;
    if (load_clut) {
        r.a[0] = dev;
        r.a[1] = 0u;
        r.a[2] = 0u;
        r.a[3] = 0u;
        r.stack[0] = 0u;
        r.stack[1] = 0u;
        r.stack_words = 2u;
        r2 = board_call(FN_SST1_SET_CLUT, &r, clut_r2, 0x8010CE94u, frame);
        r.stack_words = 0u;
    }
    r.a[0] = dev;
    (void)board_call(FN_SST1_IDLE_NOWAIT, &r, r2, 0x8010CEA0u, frame);
    if (has_slave) {
        r.a[0] = dev;
        if (board_call(FN_SST1_HW_8010A7B8, &r, 1u, 0x8010CEB8u, frame) == 0u)
            goto done;
    }

    for (uint32_t pass = 0u;;) {
        const uint32_t unit = pass == 0u ? device : slave;
        const uint64_t unit64 = board_sx32(unit);
        const uint64_t init0 = board_sx32(unit + 0x214u);
        const uint64_t init1 = board_sx32(unit + 0x218u);
        const uint64_t init2 = board_sx32(unit + 0x210u);

        r.a[0] = unit64;
        if (board_call(FN_SST1_HW_8010D18C, &r, unit64, 0x8010CF28u, frame) == 0u)
            goto done;

#define RD(addr, pc) (r.a[0] = (addr), board_call(FN_SST1_READ32, &r, (addr), (pc), frame))
#define WR(addr, value, pc) (r2 = (value), r.a[0] = (addr), r.a[1] = r2, \
                             board_call(FN_SST1_WRITE32, &r, r2, (pc), frame))
#define IDLE(entry_r2, pc) (r.a[0] = unit64, board_call(FN_SST1_IDLE, &r, (entry_r2), (pc), frame))
        (void)WR(init0, RD(init0, 0x8010CF60u) | 0x1100u, 0x8010CF80u);   /* FIFO resets */
        (void)WR(init1, RD(init1, 0x8010CF94u) & 0xFFFFFFFFFFBFFFFFull, 0x8010CFB8u);
        r2 = WR(init2, RD(init2, 0x8010CFCCu) | 6u, 0x8010CFECu);         /* pipeline reset */
        (void)IDLE(r2, 0x8010CFF8u);
        r2 = WR(init2, RD(init2, 0x8010D00Cu) & ~(uint64_t)4u, 0x8010D02Cu);
        (void)IDLE(r2, 0x8010D038u);
        r2 = WR(init2, RD(init2, 0x8010D04Cu) & ~(uint64_t)2u, 0x8010D06Cu);
        r2 = IDLE(r2, 0x8010D078u);
        r.a[0] = unit64;
        r.a[1] = 1u;
        r2 = board_call(FN_SST1_GAMMA, &r, r2, 0x8010D088u, frame);
        (void)IDLE(r2, 0x8010D094u);
#undef RD
#undef WR
#undef IDLE
        r.a[1] = board_sx32(gamma_table);
        r.f12 = 0x41F00000u;                                              /* 30.0f */
        r.use_f12 = 1u;
        (void)board_call(FN_SST1_HW_80112A3C, &r, board_sx32(gamma_table), 0x8010D0ACu, frame);
        r.use_f12 = 0u;
        r.a[0] = unit64;
        r.a[1] = board_sx32(gamma_table);
        (void)board_call(FN_SST1_HW_8010FB28, &r, board_sx32(gamma_table), 0x8010D0C0u, frame);

        const gaddr selected = GVAR(gaddr, G_SST_CURRENT_BOARD);
        GVAR(uint32_t, selected + 0xC8u) = 0u;
        r.a[0] = board_sx32(GVAR(uint32_t, GVAR(gaddr, G_SST_CURRENT_BOARD) + 4u));
        r.a[1] = 0x01000000u;
        (void)board_call(FN_PCI_SET_COMMAND, &r, board_sx32(GVAR(gaddr, G_SST_CURRENT_BOARD)),
                         0x8010D0FCu, frame);
        pass += 1u;
        if (pass >= 2u || !has_slave)
            break;
    }

    r.a[0] = dev;
    r2 = board_call(FN_SST1_IDLE_NOWAIT, &r, 0u, 0x8010D148u, frame);
    (void)board_call(FN_SST1_FINISH, &r, r2, 0x8010D150u, frame);
    GVAR(uint32_t, G_SST_CB64_FLAG) = 0u;
    result = 1u;
done:
    gdl_guest_frame_release();
    return result;
}
