#include <string.h>
#include "os/boot_post.h"
#include "engine/gdl_engine.h"
#include "gdl_guest.h"

/* 0x800CCA4C (module boot): the power-on self-test main routine ("BootPost"), 2,484 bytes, 60 call sites.
 *
 *   1. start-up: default the Count rate (250,000,000 Hz, word 0x8021D300), board set-up (0x800DA160, 0x800DB620),
 *      wait for the real-time clock seconds byte to tick (at most 6,999,999 reads; a tick that never comes marks
 *      the clock "stopped"), Count at boot and RTC minutes*60+seconds.
 *   2. the EEPROM image check (0x800CABB8, up to 8 tries), the flags it and the start-up signal set, the CPU
 *      banner ("CPU=%s-%d.%d, SCACHE=...", from Config and PRId), the optional file-system object
 *      (0x800E8288/0x800EE224) and the status port pulses (0xA4800000).
 *   3. the message loop: one pass per frame while the timer S3 counts down or a flag is pending.
 *   4. clock calibration from the Count/RTC difference (0x800CC904), then the board reset sequence.
 *
 * The original keeps its state in registers across the loop and the calls; the C does the same, because the
 * verifier compares the live register file at every call (s0..s7, fp, r2, return PC, sp) through the call
 * models.  Register names: s1 = message flags (1 and 2: EEPROM/start-up errors to report, 4: file-system
 * request pending, 8: operator prompt pending), s3 = time left (frames), s4 = "shown" flags, s5 = file-system
 * request object, s6 = RTC poll count, s7 = RTC minutes*60+seconds, fp = frames left for the progress display.
 * v0 is tracked as b.r2 because some callees see it (hidden r2 at the JAL).
 *
 * The original saves s0..s7, fp, ra in its 0xF8-byte frame; locals: 0xC0 last progress word, 0xC4 countdown
 * (0xF0), 0xC8 Count at boot.  Outgoing stack arguments are at sp+0x10..sp+0x2C, a buffer at sp+0x30 (file
 * system request) and sp+0x70 (error text, 0x50 bytes). */

#define BOOT_FRAME 0xF8u
#define BOOT_LOCAL_PROGRESS 0xC0u
#define BOOT_LOCAL_COUNTDOWN 0xC4u
#define BOOT_LOCAL_COUNT 0xC8u
#define BOOT_ERR_BUFFER 0x70u
#define BOOT_FS_BUFFER 0x30u

#define BOOT_RATE       0x8021D300u /* Count ticks per second (word) */
#define BOOT_RATE_AUX   0x8021D308u
#define BOOT_RECORD     0x8021D2CCu /* pointer stored from the 0x80126170 magic record */
#define BOOT_START_FLAG 0x8021D298u /* start-up signal: nonzero reports a start-up error */
#define BOOT_EEPROM_WORD 0x8021D290u
#define BOOT_SCREEN_W   0x8021D31Cu
#define BOOT_SCREEN_H   0x8021D324u
#define BOOT_NO_BOARD   0x80011F50u /* nonzero: no operator hardware, skip the operator prompt */
#define BOOT_MAGIC_REC  0x80126170u
#define BOOT_RECORD_DEFAULT 0x8014BAFCu

#define BOOT_RTC_SECONDS 0xA4607FF9u
#define BOOT_RTC_MINUTES 0xA4607FFAu
#define BOOT_STATUS_PORT 0xA4800000u
#define BOOT_SWITCH_HI   0xA4A00008u
#define BOOT_SWITCH_LO   0xA4A0000Au
#define BOOT_ROM_WORD    0xBFA00208u

#define BOOT_RTC_LIMIT 0x6ACFBFu /* RTC polls before the clock counts as stopped (0x6ACFC0 marks it) */
#define BOOT_DELAY 0xC350u

enum {
    FN_BOARD_A = 0x800DA160u, FN_BOARD_B = 0x800DB620u, FN_COUNT = 0x80010FBCu, FN_BCD = 0x800DB8F8u,
    FN_DELAY = 0x80010F40u, FN_SWAP = 0x800DD808u, FN_SET_STATUS = 0x800111C8u, FN_REGISTER = 0x800F7AACu,
    FN_EEPROM_CHECK = 0x800CABB8u, FN_EEPROM_FIELD = 0x800CAF68u, FN_CONFIG_CU = 0x80010FCCu,
    FN_IDE_PROBE = 0x800F570Cu, FN_QIO_GET = 0x800E8288u, FN_QIO_REQUEST = 0x800EE224u,
    FN_IOASIC_INIT = 0x800D2ECCu, FN_VIDEO_A = 0x800DE0F8u, FN_VIDEO_B = 0x800DE544u,
    FN_OPTIONS = 0x800DCFCCu, FN_UART_INIT = 0x800CF290u, FN_WATCHDOG = 0x800DB5B8u,
    FN_CONFIG = 0x80011158u, FN_PROC_ID = 0x800111A8u, FN_TEXT_FORMAT = 0x800CEAF0u, FN_SWITCHES = 0x800E7DD4u,
    FN_TEXT = 0x800DF8A8u, FN_TEXT_CLEAR = 0x800DF334u, FN_QIO_ERRMSG = 0x800F1DDCu, FN_TEXT_CURSOR = 0x800DF4D4u,
    FN_QIO_FREE = 0x800E83D0u, FN_POLL = 0x800D2FB0u, FN_IOASIC_ACK = 0x800D30E8u, FN_CALIBRATE = 0x800CC904u,
    FN_TIME_ALARM = 0x800DB430u, FN_FRAME_WAIT = 0x800DD944u, FN_PCI_STATE = 0x800F885Cu, FN_VIDEO_C = 0x800DE48Cu
};

typedef struct boot_live {
    gaddr sp;
    uint64_t s0, s1, s2, s3, s4, s5, s6, s7, fp;
    uint64_t r2;      /* v0 as the next callee sees it (hidden r2) */
    uint32_t st[8];   /* outgoing stack words sp+0x10.. */
} boot_live;

static uint64_t boot_sx(uint32_t v)
{
    return (uint64_t)(int64_t)(int32_t)v;
}

/* One raw JAL: the callee runs at the function's sp with the live callee-saved registers and r2; the JAL's
 * return PC is the call address + 8. */
static uint64_t boot_call(boot_live *b, gaddr fn, gaddr ret_pc, uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3,
                          unsigned nstack)
{
    gdl_guest_regs r;
    memset(&r, 0, sizeof r);
    r.a64[0] = a0; r.a64[1] = a1; r.a64[2] = a2; r.a64[3] = a3;
    r.a64_mask = 15u;
    for (unsigned k = 0u; k < nstack; ++k)
        r.stack[k] = b->st[k];
    r.stack_words = nstack;
    r.use_s0_64 = 1u; r.s0_64 = b->s0;
    r.use_s1_64 = 1u; r.s1_64 = b->s1;
    r.use_s2_64 = 1u; r.s2_64 = b->s2;
    r.use_s3_64 = 1u; r.s3_64 = b->s3;
    r.use_s4_64 = 1u; r.s4_64 = b->s4;
    r.use_s5_64 = 1u; r.s5_64 = b->s5;
    r.live_gpr_mask = (1u << 22) | (1u << 23) | (1u << 30);
    r.live_gpr[22] = b->s6; r.live_gpr[23] = b->s7; r.live_gpr[30] = b->fp;
    gdl_guest_call_at(fn, &r, b->r2, ret_pc, b->sp);
    b->s0 = r.s0_64; b->s1 = r.s1_64; b->s2 = r.s2_64; b->s3 = r.s3_64; b->s4 = r.s4_64; b->s5 = r.s5_64;
    b->s6 = r.live_gpr[22]; b->s7 = r.live_gpr[23]; b->fp = r.live_gpr[30];
    b->r2 = r.v0_64;
    return b->r2;
}

#define CALL(FN, RET, A0, A1, A2, A3, N) boot_call(&b, (FN), (RET), (A0), (A1), (A2), (A3), (N))

/* Text column for a message: (screen width - 12) / 2, rounded toward zero; *sign is the sign bit of
 * width - 12 (the raw code leaves it in v0). */
static uint32_t boot_half_width(uint64_t *sign)
{
    const uint32_t w = GVAR(uint32_t, BOOT_SCREEN_W) - 12u;
    *sign = w >> 31;
    return (uint32_t)((int32_t)(w + (uint32_t)*sign) >> 1);
}

/* Print one message at column half + add and set v0 as the original leaves it (the sign bit). */
static void boot_text(boot_live *b, gaddr ret_pc, uint32_t add, gaddr text, uint32_t color)
{
    uint64_t sign;
    const uint32_t half = boot_half_width(&sign);
    b->r2 = sign;
    boot_call(b, FN_TEXT, ret_pc, 4u, boot_sx(half + add), boot_sx(text), boot_sx(color), 0u);
}

/* Clear the operator text row (0x800DF334); v0 = 0x80220000 as the raw code leaves it. */
static void boot_clear_row(boot_live *b, gaddr ret_pc, uint32_t add)
{
    uint64_t sign;
    const uint32_t half = boot_half_width(&sign);
    b->r2 = boot_sx(0x80220000u);
    boot_call(b, FN_TEXT_CLEAR, ret_pc, 4u, boot_sx(half + add), boot_sx(GVAR(uint32_t, BOOT_SCREEN_H) - 4u), 0u, 0u);
}

uint64_t boot_post(void)
{
    GDL_SAVED_OWN(0x40FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 fp (saved_width_own.py) */
    boot_live b;
    memset(&b, 0, sizeof b);
    b.sp = gdl_guest_frame(BOOT_FRAME);
    const gaddr sp = b.sp;
    /* s0, s2, s6, s7 keep the caller's values until the code first sets them */
    b.s0 = gdl_guest_gpr_read64(16u);
    b.s2 = gdl_guest_gpr_read64(18u);
    b.s6 = gdl_guest_gpr_read64(22u);
    b.s7 = gdl_guest_gpr_read64(23u);
    b.fp = 0u; b.s5 = 0u; b.s3 = 0u; b.s1 = 0u; b.s4 = 0u;
    GVAR(uint32_t, sp + BOOT_LOCAL_PROGRESS) = 0u;
    GVAR(uint32_t, sp + BOOT_LOCAL_COUNTDOWN) = 0xF0u;

    b.r2 = boot_sx(GVAR(uint32_t, BOOT_RATE));
    if (b.r2 == 0u) {
        GVAR(uint32_t, BOOT_RATE) = 250000000u;
        b.r2 = 0x7Du;
        GVAR(uint32_t, BOOT_RATE_AUX) = 0x7Du;
    }
    b.s6 = 0u;                                                          /* delay slot of the first call */
    CALL(FN_BOARD_A, 0x800CCAC4u, 0, 0, 0, 0, 0u);
    CALL(FN_BOARD_B, 0x800CCACCu, 0, 0, 0, 0, 0u);

    /* wait for the RTC seconds byte to change */
    const uint8_t first = gdl_hw_read8(BOOT_RTC_SECONDS);
    b.r2 = gdl_hw_read8(BOOT_RTC_SECONDS);
    b.s7 = first;
    if (first == (uint8_t)b.r2) {
        for (;;) {
            b.r2 = BOOT_RTC_LIMIT < b.s6;
            if (b.r2)
                break;
            b.r2 = gdl_hw_read8(BOOT_RTC_SECONDS);
            b.s6 += 1u;                                                 /* delay slot, taken or not */
            if (first != (uint8_t)b.r2)
                break;
        }
    }
    CALL(FN_COUNT, 0x800CCB14u, 0, 0, 0, 0, 0u);                       /* Count at boot */
    GVAR(uint32_t, sp + BOOT_LOCAL_COUNT) = (uint32_t)b.r2;
    b.r2 = boot_call(&b, FN_BCD, 0x800CCB28u, gdl_hw_read8(BOOT_RTC_MINUTES), 0, 0, 0, 0u);
    b.s0 = b.r2;                                                       /* delay slot of the next call */
    CALL(FN_BCD, 0x800CCB3Cu, gdl_hw_read8(BOOT_RTC_SECONDS), 0, 0, 0, 0u);
    {
        const uint32_t m60 = (uint32_t)(((uint32_t)b.s0 << 4) - (uint32_t)b.s0) << 2;
        b.s7 = boot_sx(m60 + (uint32_t)b.r2);                          /* minutes * 60 + seconds */
    }
    b.r2 = 0xF8u;
    gdl_hw_write8(BOOT_STATUS_PORT, 0xF8u);
    CALL(FN_DELAY, 0x800CCB60u, BOOT_DELAY, 0, 0, 0, 0u);

    if (GVAR(uint32_t, BOOT_MAGIC_REC) == 0xDEADBEEFu) {
        GVAR(uint32_t, BOOT_RECORD) = GVAR(uint32_t, BOOT_MAGIC_REC + 4u);
        b.r2 = boot_sx(0x80220000u);
    } else {
        GVAR(uint32_t, BOOT_RECORD) = BOOT_RECORD_DEFAULT;
        b.r2 = boot_sx(BOOT_RECORD_DEFAULT);
    }
    CALL(FN_SWAP, 0x800CCBA0u, 7, 0, 0, 0, 0u);
    CALL(FN_SET_STATUS, 0x800CCBA8u, 0x7F01u, 0, 0, 0, 0u);
    b.r2 = boot_sx(BOOT_STATUS_PORT);
    gdl_hw_write8(BOOT_STATUS_PORT, 0x80u);
    CALL(FN_DELAY, 0x800CCBBCu, BOOT_DELAY, 0, 0, 0, 0u);
    CALL(FN_REGISTER, 0x800CCBCCu, 2, boot_sx(0x800CC8E8u), 0, 0, 0u);
    b.s2 = b.r2;                                                       /* handler saved for the restore below */

    /* EEPROM image check, up to eight tries; every failure raises message flag 2 */
    b.s0 = 0u;
    for (;;) {
        CALL(FN_EEPROM_CHECK, 0x800CCBDCu, 0, 0, 0, 0, 0u);
        if ((int64_t)b.r2 >= 0)
            break;
        b.s0 += 1u;
        b.r2 = (int64_t)b.s0 < 8;
        b.s1 |= 2u;                                                    /* delay slot of the loop branch */
        if (!b.r2)
            break;
    }
    b.r2 = boot_sx(GVAR(uint32_t, BOOT_START_FLAG));
    if (b.r2 != 0u)
        b.s1 |= 1u;
    b.r2 = 0xB4u;
    if (b.s1 & 3u)
        b.s3 = 0xB4u;
    CALL(FN_EEPROM_FIELD, 0x800CCC18u, 0x26, 0, 0, 0, 0u);
    {
        const uint64_t word = b.r2 & UINT64_C(0xFFFFFFFFFFFFFFFC);
        const uint32_t config_bit = (((uint32_t)word >> 3) ^ 1u) & 1u;
        GVAR(uint32_t, BOOT_EEPROM_WORD) = (uint32_t)word;            /* delay slot of the next call */
        b.r2 = word;
        CALL(FN_CONFIG_CU, 0x800CCC38u, config_bit, 0, 0, 0, 0u);
    }

    /* operator board and file-system request */
    b.r2 = boot_sx(GVAR(uint32_t, BOOT_NO_BOARD));
    if (b.r2 != 0u) {
        b.s4 |= 4u;
    } else {
        b.r2 = gdl_hw_read16(BOOT_SWITCH_HI) & 0x80u;
        if (b.r2 == 0u) {
            b.r2 = boot_sx(0xA4A00000u);                               /* delay slot lui */
            b.s4 |= 4u;
        } else {
            b.r2 = gdl_hw_read16(BOOT_SWITCH_LO) & 0x10u;
            if (b.r2 == 0u) {
                b.s4 |= 4u;
            } else {
                CALL(FN_IDE_PROBE, 0x800CCC7Cu, 0, 0, 0, 0, 0u);
                if (b.r2 != 0u) {
                    b.s4 |= 4u;
                } else {
                    CALL(FN_QIO_GET, 0x800CCC8Cu, 0, 0, 0, 0, 0u);
                    b.s5 = b.r2;
                    b.r2 = 0x3Cu;                                      /* delay slot of the null test */
                    if (b.s5 != 0u) {
                        GVAR(uint32_t, sp + 0x10u) = 0x3Cu;
                        b.st[0] = 0x3Cu;
                        CALL(FN_QIO_REQUEST, 0x800CCCB8u, b.s5, boot_sx(0x8013E370u), boot_sx(0x8013E378u),
                             boot_sx(sp + BOOT_FS_BUFFER), 1u);
                        b.s1 |= 4u;
                        b.fp = 0x78u;
                    }
                }
            }
        }
    }

    /* operator prompt set-up and the status port sequence */
    CALL(FN_IOASIC_INIT, 0x800CCCD0u, UINT64_MAX, 0, 0, 0, 0u);
    b.s1 |= 8u;
    b.s0 = boot_sx(BOOT_STATUS_PORT);
    b.r2 = 0x90u;
    gdl_hw_write8(BOOT_STATUS_PORT, 0x90u);
    CALL(FN_DELAY, 0x800CCCE8u, BOOT_DELAY, 0, 0, 0, 0u);
    CALL(FN_VIDEO_A, 0x800CCCF0u, 0, 0, 0, 0, 0u);
    CALL(FN_REGISTER, 0x800CCCFCu, 2, b.s2, 0, 0, 0u);
    CALL(FN_VIDEO_B, 0x800CCD04u, 0, 0, 0, 0, 0u);
    b.r2 = 0x88u;
    gdl_hw_write8(BOOT_STATUS_PORT, 0x88u);
    CALL(FN_DELAY, 0x800CCD14u, BOOT_DELAY, 0, 0, 0, 0u);
    CALL(FN_OPTIONS, 0x800CCD1Cu, 0, 0, 0, 0, 0u);
    b.r2 = 0x83u;
    gdl_hw_write8(BOOT_STATUS_PORT, 0x83u);
    CALL(FN_DELAY, 0x800CCD2Cu, BOOT_DELAY, 0, 0, 0, 0u);
    CALL(FN_UART_INIT, 0x800CCD34u, 0xD, 0, 0, 0, 0u);
    b.r2 = 0xC6u;
    gdl_hw_write8(BOOT_STATUS_PORT, 0xC6u);
    b.s2 = boot_sx(0xBFA00000u);                                       /* delay slot of the next call */
    CALL(FN_DELAY, 0x800CCD48u, BOOT_DELAY, 0, 0, 0, 0u);
    b.s2 |= 0x208u;                                                    /* delay slot of the next call */
    CALL(FN_WATCHDOG, 0x800CCD50u, 0, 0, 0, 0, 0u);
    CALL(FN_CONFIG, 0x800CCD58u, 0, 0, 0, 0, 0u);
    b.s0 = b.r2;                                                       /* delay slot of the next call */
    CALL(FN_PROC_ID, 0x800CCD60u, 0, 0, 0, 0, 0u);

    /* CPU banner: "CPU=%s-%d.%d, SCACHE=..." from PRId and Config */
    {
        const uint64_t prid = b.r2;
        const uint32_t revision = (uint32_t)prid & 0xFFu;
        const uint32_t implementation = (uint32_t)((int32_t)(uint32_t)prid >> 8) & 0xFFu;
        uint32_t name, cache, tag;
        if (implementation == 0x27u) {
            name = 0x8013E37Cu;
            if ((b.s0 & UINT64_C(0xFFFFFFFF80000008)) == 8u) {
                tag = 0x8013E388u;
                cache = 0x800u;
            } else {
                tag = 0x8013E384u;
                cache = 0x1800u;
            }
        } else {
            name = 0x8013E38Cu;
            tag = 0x8013E390u;
            cache = 0x1C00u;
        }
        b.st[0] = name;
        b.st[1] = revision >> 4;
        b.st[2] = revision & 0xFu;
        b.st[3] = cache;
        b.st[4] = tag;
        b.st[5] = 0x1C00u;
        const uint32_t rom = (uint32_t)(int32_t)gdl_hw_read32(BOOT_ROM_WORD) & 0xFFu;
        b.st[6] = (2 < (int64_t)rom) ? 0x800u : 0x1800u;
        b.st[7] = rom;
        for (unsigned k = 0u; k < 8u; ++k)
            GVAR(uint32_t, sp + 0x10u + 4u * k) = b.st[k];
        b.s0 = boot_sx(0x80220000u);
        uint64_t sign;
        const uint32_t half = boot_half_width(&sign);
        b.r2 = sign;
        CALL(FN_TEXT_FORMAT, 0x800CCE3Cu, 4, boot_sx(half), 0x1C00, boot_sx(0x8013E398u), 8u);
    }
    CALL(FN_SWITCHES, 0x800CCE44u, UINT64_MAX, 0, 0, 0, 0u);
    b.r2 = BOOT_RTC_LIMIT < b.s6;
    if (b.r2) {                                                        /* the clock never ticked */
        boot_text(&b, 0x800CCE80u, 8u, 0x8013E3C8u, 0x1800u);
        b.r2 = 0x10Du < (int64_t)b.s3;
        if (!b.r2)
            b.s3 = 0x10Eu;
    }

    /* the message loop */
    while ((int64_t)b.s3 > 0 || b.s1 != 0u) {
        b.r2 = b.s1 & 4u;
        if (b.s1 & 4u) {                                               /* file-system request pending */
            const uint32_t status = GVAR(uint32_t, (uint32_t)b.s5 + 0x14u);
            b.r2 = boot_sx(status);
            b.s2 = boot_sx(0x80220000u);
            if (status == 0u) {
                /* still loading: show the progress word, restart the display timer when it changes */
                const uint32_t progress = GVAR(uint32_t, (uint32_t)b.s5 + 0x18u);
                GVAR(uint32_t, sp + 0x10u) = 0x800u;
                b.st[0] = 0x800u;
                b.st[2] = 0x1C00u;
                GVAR(uint32_t, sp + 0x18u) = 0x1C00u;
                b.st[1] = progress;
                GVAR(uint32_t, sp + 0x14u) = progress;
                {
                    uint64_t sign;
                    const uint32_t half = boot_half_width(&sign);
                    b.r2 = sign;
                    CALL(FN_TEXT_FORMAT, 0x800CCEF0u, 4, boot_sx(half + 2u), 0x1C00, boot_sx(0x8013E3F4u), 3u);
                }
                if (GVAR(uint32_t, (uint32_t)b.s5 + 0x18u) != GVAR(uint32_t, sp + BOOT_LOCAL_PROGRESS)) {
                    GVAR(uint32_t, sp + BOOT_LOCAL_PROGRESS) = GVAR(uint32_t, (uint32_t)b.s5 + 0x18u);
                    b.fp = 0x78u;
                }
            } else {
                /* finished: clear the row, then show the error text or the done message */
                boot_clear_row(&b, 0x800CCF3Cu, 2u);
                b.s1 &= ~UINT64_C(4);
                const uint32_t code = GVAR(uint32_t, (uint32_t)b.s5 + 0x14u);
                b.r2 = code & 0xFFu;
                if ((code & 0xFFu) != 0u) {
                    b.s0 = boot_sx(sp + BOOT_ERR_BUFFER);
                    b.s3 = 0xB4u;                                      /* delay slot of the call */
                    CALL(FN_QIO_ERRMSG, 0x800CCF68u, boot_sx(code), b.s0, 0x50, 0, 0u);
                    boot_text(&b, 0x800CCF94u, 2u, 0x8013E420u, 0x1000u);
                    CALL(FN_TEXT_CURSOR, 0x800CCFA0u, b.s0, 0x1800, 0, 0, 0u);
                } else {
                    b.s4 |= 4u;                                        /* delay slot of the s1 test */
                    if (b.s1 == 0u)
                        b.r2 = (int64_t)b.s3 < 8;                      /* nothing else pending and time left: stay quiet */
                    if (b.s1 != 0u || !b.r2)
                        boot_text(&b, 0x800CCFE8u, 2u, 0x8013E434u, 0x1C00u);
                }
                CALL(FN_QIO_FREE, 0x800CCFF0u, b.s5, 0, 0, 0, 0u);
                b.s5 = 0u;
            }
        }
        if (b.s1 & 3u) {                                               /* EEPROM / start-up messages */
            const gaddr text = (b.s1 & 2u) ? 0x8013E450u : 0x8013E468u;
            boot_text(&b, 0x800CD040u, 6u, text, 0x1000u);
            b.s1 &= ~UINT64_C(3);
        }
        b.r2 = 0x6A0000u;                                              /* delay slot of the s4 test */
        if (!(b.s4 & 8u)) {                                            /* operator prompt */
            CALL(FN_POLL, 0x800CD05Cu, 0, 0, 0, 0, 0u);
            const uint64_t poll = b.r2;
            b.r2 = boot_sx(0x7FFF0000u);                               /* delay slot lui */
            if ((int64_t)poll >= 0) {
                const uint32_t left = GVAR(uint32_t, sp + BOOT_LOCAL_COUNTDOWN) - 1u;
                GVAR(uint32_t, sp + BOOT_LOCAL_COUNTDOWN) = left;
                if ((int32_t)left >= 0) {
                    boot_text(&b, 0x800CD278u, 4u, 0x8013E4A4u, 0x1C00u);
                } else {
                    b.r2 = UINT64_MAX;
                    if (left == 0xFFFFFFFFu) {                         /* countdown ran out */
                        b.s0 = boot_sx(0x80220000u);
                        b.s3 = 0xB4u;
                        boot_clear_row(&b, 0x800CD0B8u, 4u);
                        boot_text(&b, 0x800CD0E4u, 4u, 0x8013E484u, 0x1000u);
                        b.r2 = boot_sx(GVAR(uint32_t, BOOT_NO_BOARD));
                        b.s4 |= 8u;                                    /* delay slot */
                        int skip = 0;
                        if (b.r2 == 0u) {
                            b.r2 = gdl_hw_read16(BOOT_SWITCH_HI) & 0x80u;
                            if (b.r2 != 0u) {
                                b.r2 = gdl_hw_read16(BOOT_SWITCH_LO) & 0x10u;
                                skip = b.r2 != 0u;
                            }
                        }
                        if (!skip)
                            b.s1 &= ~UINT64_C(8);
                    }
                }
            } else if (((uint32_t)poll & 0x7FFFFFFFu) == 0u) {         /* exactly the sign bit: operator confirmed */
                b.r2 = (uint32_t)poll & 0x7FFFFFFFu;
                b.s4 |= 8u;
                b.s1 &= ~UINT64_C(8);
                b.s0 = boot_sx(0x80220000u);
                boot_clear_row(&b, 0x800CD194u, 4u);
                boot_text(&b, 0x800CD1C0u, 4u, 0x8013E4BCu, 0x1C00u);
                CALL(FN_IOASIC_ACK, 0x800CD1C8u, UINT64_MAX, 0, 0, 0, 0u);
                CALL(FN_IOASIC_ACK, 0x800CD1D0u, boot_sx(0xFFFFFFFEu), 0, 0, 0, 0u);
            } else {
                b.r2 = boot_sx(GVAR(uint32_t, BOOT_NO_BOARD));
                b.s4 |= 8u;                                            /* delay slot */
                int keep = 0;
                if (b.r2 == 0u) {
                    b.r2 = gdl_hw_read16(BOOT_SWITCH_HI) & 0x80u;
                    if (b.r2 != 0u) {
                        b.r2 = gdl_hw_read16(BOOT_SWITCH_LO) & 0x10u;
                        keep = b.r2 != 0u;
                    }
                }
                if (!keep)
                    b.s1 &= ~UINT64_C(8);
                b.s0 = boot_sx(0x80220000u);
                b.s3 = 0xB4u;
                boot_clear_row(&b, 0x800CD24Cu, 4u);
                boot_text(&b, 0x800CD278u, 4u, 0x8013E4D4u, 0x1000u);
            }
        }

        /* Count against the RTC time: past 0x3FFFFFFF the clock is recalibrated once */
        b.r2 = b.s1 & b.s4;                                            /* delay slot of the RTC test */
        if (!(BOOT_RTC_LIMIT < b.s6)) {
            CALL(FN_COUNT, 0x800CD294u, 0, 0, 0, 0, 0u);
            b.r2 = boot_sx((uint32_t)b.r2 - (uint32_t)b.s7);
            if (b.r2 > 0x3FFFFFFFu) {
                b.s6 = 0x6ACFC0u;
                const uint64_t count = boot_sx(GVAR(uint32_t, sp + BOOT_LOCAL_COUNT));
                const uint64_t rate = boot_sx(GVAR(uint32_t, BOOT_RATE));
                CALL(FN_CALIBRATE, 0x800CD2C8u, b.s7, count, rate, 0, 0u);
                GVAR(uint32_t, BOOT_RATE) = (uint32_t)b.r2;
            }
            b.r2 = b.s1 & b.s4;
        }
        b.r2 &= 4u;
        if (b.r2 != 0u) {
            b.s3 = boot_sx((uint32_t)b.s3 - 1u);
        } else {
            b.fp = boot_sx((uint32_t)b.fp - 1u);
            if ((int64_t)b.fp > 0)
                b.s3 = boot_sx((uint32_t)b.s3 + 1u);                   /* branch-likely delay slot */
            b.s3 = boot_sx((uint32_t)b.s3 - 1u);
        }
        b.r2 = (int64_t)b.s3 < -0x258;
        if ((int64_t)b.s3 == -0x258) {                                 /* ran out of time: say so, wait 2 s */
            b.r2 = b.s1 & b.s4 & 8u;
            boot_text(&b, 0x800CD348u, 0xAu, (b.r2 != 0u) ? 0x8013E4FCu : 0x8013E528u, 0x1000u);
            CALL(FN_TIME_ALARM, 0x800CD350u, 0x7D0, 0, 0, 0, 0u);
            b.r2 = (int64_t)b.s3 < -0x258;
        }
        if (!b.r2)
            CALL(FN_FRAME_WAIT, 0x800CD364u, 0, 0, 0, 0, 0u);
    }

    /* done: last status pulse, clock calibration, board reset */
    b.r2 = boot_sx(BOOT_STATUS_PORT);
    gdl_hw_write8(BOOT_STATUS_PORT, 0xA1u);
    CALL(FN_DELAY, 0x800CD384u, BOOT_DELAY, 0, 0, 0, 0u);
    b.r2 = BOOT_RTC_LIMIT < b.s6;
    if (!b.r2) {
        const uint64_t rate = boot_sx(GVAR(uint32_t, BOOT_RATE));
        const uint64_t count = boot_sx(GVAR(uint32_t, sp + BOOT_LOCAL_COUNT));
        CALL(FN_CALIBRATE, 0x800CD3ACu, b.s7, count, rate, 0, 0u);
        GVAR(uint32_t, BOOT_RATE) = (uint32_t)b.r2;
    }
    CALL(FN_PCI_STATE, 0x800CD3C0u, 0, 0, 0, 0, 0u);
    CALL(FN_VIDEO_C, 0x800CD3C8u, 0, 0, 0, 0, 0u);
    CALL(FN_FRAME_WAIT, 0x800CD3D0u, 0, 0, 0, 0, 0u);
    gdl_guest_frame_release();
    return b.r2;
}
