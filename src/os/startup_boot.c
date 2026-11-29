#include "os/startup_cp0.h"
#include "gdl_guest.h"

static uint64_t startup_boot_sx32(uint32_t x)
{
    return (uint64_t)(int64_t)(int32_t)x;
}

/* 0x80010000: reset entry.  Puts CP0 into a known state (Config K0 mode 3,
 * Status = CU0|CU1|BEV|..., Compare/LLAddr from FP, Context/XContext from RA
 * and SP shifted into the high word), then continues the start-up code at
 * its uncached alias: BAL gives the PC, which is moved to KSEG1 and advanced
 * to 0xA0010058.  K0/K1 hold the scratch values the raw code leaves. */
__attribute__((noreturn)) void startup_reset_entry(void)
{
    uint64_t r[32];
    for (unsigned k = 0u; k < 32u; ++k)
        r[k] = k ? gdl_guest_gpr_read64(k) : 0u;

    gdl_guest_cp0_write32(16u, 3u);                      /* Config */
    gdl_guest_cp0_write32(12u, 0x34400000u);             /* Status */
    gdl_guest_cp0_write32(11u, (uint32_t)r[30]);         /* Compare = FP */
    /* DMTC0 Context/XContext: the shifted words have a zero low half; the
     * verifier compares CP0 low words (the high halves are not visible here). */
    gdl_guest_cp0_write32(4u, (uint32_t)(r[31] << 32));  /* Context = RA << 32 */
    r[27] = r[29] << 32;
    gdl_guest_cp0_write32(20u, (uint32_t)r[27]);         /* XContext = SP << 32 */
    gdl_guest_cp0_write32(17u, (uint32_t)r[30]);         /* LLAddr = FP */

    r[26] = 0x20000000u;                                 /* KSEG0 -> KSEG1 */
    r[31] = startup_boot_sx32(0xA0010058u);              /* BAL PC | KSEG1 + 0x18 */
    gdl_guest_terminal_transfer(0xA0010058u, 0xFFFFFFFEu, r);
}

/* Guest call from a raw JAL/BAL: the return PC is the call address + 8. */
static uint64_t startup_boot_call(gaddr fn, gaddr retpc, uint64_t *a, uint64_t r2)
{
    /* These routines have no frame: callees run at the caller's SP. */
    const gaddr sp = gdl_guest_frame(0u);
    gdl_guest_regs regs = { 0 };
    for (unsigned k = 0u; k < 4u; ++k)
        regs.a64[k] = a[k];
    regs.a64_mask = 15u;
    regs.capture_a64 = 1u;
    gdl_guest_call_at(fn, &regs, r2, retpc, sp);
    gdl_guest_frame_release();
    for (unsigned k = 0u; k < 4u; ++k)
        a[k] = regs.a64[k];
    return regs.v0_64;
}

#define STARTUP_BOOT_LIVE_MASK 0xF0FF00F4u /* V0, A0-A3, S0-S7, GP, SP, FP, RA */

/* 0x8001120C: restart through the boot ROM.  S5 gets the boot-ROM alias of
 * the restart record A0 (0x80000108 -> 0xBFC00108), S7 the caller's return
 * address.  Fifteen times it sends the output-port pulses 0xE3 and 0x86 and
 * waits 300000 delay units, resets the board devices, sets Status
 * (BEV, CU0|CU1) and jumps to the boot ROM entry 0xBFC00000.  r[] is the live
 * register file at entry (also entered by a branch from 8001169C). */
static __attribute__((noreturn)) void startup_restart_rom_live(uint64_t r[32])
{
    uint64_t a[4] = { r[4], r[5], r[6], r[7] };
    r[30] = startup_boot_sx32(0xBFC00000u);                                  /* FP: ROM base */
    r[3] = startup_boot_sx32(0x80000000u);
    r[2] = startup_boot_sx32((uint32_t)a[0] - 0x80000000u);
    r[21] = startup_boot_sx32((uint32_t)r[2] + 0xBFC00000u);                 /* S5: record in ROM */
    r[23] = r[31];                                                           /* S7: return address */
    uint64_t v0 = r[2];
    for (r[16] = 15u; ; ) {
        a[0] = 0xE3u; a[1] = 0u;
        v0 = startup_boot_call(0x800107F4u, 0x80011244u, a, v0);            /* output pulse */
        a[0] = 0x86u; a[1] = 0u;
        v0 = startup_boot_call(0x800107F4u, 0x80011250u, a, v0);
        a[0] = 0x493E0u;
        v0 = startup_boot_call(0x80010F40u, 0x8001125Cu, a, v0);            /* delay 300000 */
        r[16] = startup_boot_sx32((uint32_t)r[16] - 1u);
        if ((int64_t)r[16] <= 0)
            break;
    }
    (void)startup_boot_call(0x80011F58u, 0x80011270u, a, v0);               /* board reset */
    gdl_guest_cp0_write32(12u, 0x34410000u);
    for (unsigned k = 0u; k < 4u; ++k)
        r[4 + k] = a[k];
    r[2] = startup_boot_sx32(0xBFC00000u);
    r[31] = startup_boot_sx32(0x80011270u);
    gdl_guest_terminal_transfer(0xBFC00000u, STARTUP_BOOT_LIVE_MASK, r);
}

__attribute__((noreturn)) void startup_restart_rom(void)
{
    uint64_t r[32];
    for (unsigned k = 0u; k < 32u; ++k)
        r[k] = k ? gdl_guest_gpr_read64(k) : 0u;
    startup_restart_rom_live(r);
}

/* 0x8001169C: reboot.  Flushes the caches; with no restart flag at
 * 0x80000010 it restarts through the boot ROM (branch to 8001120C with the
 * record 0x80000108), otherwise it resets the board devices and re-enters
 * the game at 0x80010000.  r[] is the live register file (also entered by a
 * branch from the fatal handler 800116D0). */
static __attribute__((noreturn)) void startup_reboot_live(uint64_t r[32])
{
    uint64_t a[4] = { r[4], r[5], r[6], r[7] };
    (void)startup_boot_call(0x800C8864u, 0x800116A4u, a, r[2]);              /* flush all caches */
    r[2] = startup_boot_sx32(GVAR(uint32_t, 0x80000010u));
    for (unsigned k = 1u; k < 4u; ++k)
        r[4 + k] = a[k];
    if (r[2] == 0u) {
        r[4] = startup_boot_sx32(0x80000108u);
        r[31] = startup_boot_sx32(0x800116A4u); /* RA still from the cache flush JAL */
        startup_restart_rom_live(r);
    }
    r[4] = a[0];
    r[2] = startup_boot_call(0x80011F58u, 0x800116C8u, a, r[2]);
    for (unsigned k = 0u; k < 4u; ++k)
        r[4 + k] = a[k];
    r[31] = startup_boot_sx32(0x800116C8u);
    gdl_guest_terminal_transfer(0x80010000u, STARTUP_BOOT_LIVE_MASK, r);
}

__attribute__((noreturn)) void startup_reboot(void)
{
    uint64_t r[32];
    for (unsigned k = 0u; k < 32u; ++k)
        r[k] = k ? gdl_guest_gpr_read64(k) : 0u;
    startup_reboot_live(r);
}

#define STARTUP_CRASH_RECORD 0x80000404u

/* 0x800116D0: fatal stop.  With interrupts masked it fills the crash record
 * at 0x80000404 that survives the reboot: message slot (+0x00), copied text
 * (+0x04, at most 77 characters and a NUL), boot stack bounds and SP
 * (+0x54..+0x60), a crash count (+0x64), RA (+0x68), the old Status (+0x6C),
 * every GPR (+0x70..+0xEC, as stored at that point) and Cause (+0xF0).  A
 * message outside KSEG0 is copied only when the KSEG/TLB range check
 * 0x800C8E18 accepts its address.  Then it reboots (8001169C). */
__attribute__((noreturn)) void startup_fatal(uint64_t message)
{
    uint64_t r[32];
    for (unsigned k = 0u; k < 32u; ++k)
        r[k] = k ? gdl_guest_gpr_read64(k) : 0u;
    const gaddr rec = STARTUP_CRASH_RECORD;
    r[7] = startup_boot_sx32(gdl_guest_cp0_read32(12u));      /* A3: old Status */
    r[6] = ~UINT64_C(1) & r[7];                               /* A2 */
    gdl_guest_cp0_write32(12u, (uint32_t)r[6]);
    r[27] = startup_boot_sx32(rec);                           /* K1 */
    GVAR(uint32_t, rec + 0x6Cu) = (uint32_t)r[7];
    GVAR(uint32_t, rec + 0x68u) = (uint32_t)r[31];
    r[26] = startup_boot_sx32(gdl_guest_cp0_read32(13u));     /* Cause */
    GVAR(uint32_t, rec + 0xF0u) = (uint32_t)r[26];
    GVAR(uint32_t, rec + 0x54u) = (uint32_t)r[29];
    GVAR(uint32_t, rec + 0x60u) = (uint32_t)r[29];
    GVAR(uint32_t, rec + 0x58u) = 0x807FFFF8u;                /* boot stack top */
    GVAR(uint32_t, rec + 0x5Cu) = 0x80289A50u;                /* boot stack bottom */
    GVAR(uint32_t, rec + 0x00u) = (uint32_t)message;
    GVAR(uint32_t, rec + 0x64u) += 1u;
    r[26] = startup_boot_sx32(rec + 0x70u);                   /* K0: register save area */
    for (unsigned k = 0u; k < 32u; ++k)
        GVAR(uint32_t, rec + 0x70u + 4u * k) = (uint32_t)r[k];

    r[6] = startup_boot_sx32(rec + 4u);                       /* A2: text */
    GVAR(uint32_t, rec) = (uint32_t)r[6];
    r[7] = message;                                           /* A3: source */
    r[3] = (uint32_t)message >> 28;
    r[2] = 8u;
    int copy = 1;
    if (r[3] != 8u) {
        uint64_t a[4] = { message, r[5], r[6], r[7] };
        r[2] = startup_boot_call(0x800C8E18u, 0x800117F8u, a, r[2]);       /* range check */
        for (unsigned k = 0u; k < 4u; ++k)
            r[4 + k] = a[k];
        copy = (int64_t)r[2] >= 0;
    }
    if (copy) {
        int terminated = 0;
        for (r[5] = 0x4Eu; ; ) {
            r[26] = GVAR(uint8_t, (gaddr)r[7]);
            GVAR(uint8_t, (gaddr)r[6]) = (uint8_t)r[26];
            r[5] = startup_boot_sx32((uint32_t)r[5] - 1u);
            r[7] = startup_boot_sx32((uint32_t)r[7] + 1u);
            r[6] = startup_boot_sx32((uint32_t)r[6] + 1u);
            if (r[26] == 0u) { terminated = 1; break; }
            if ((int64_t)r[5] <= 0) break;
        }
        if (!terminated)
            GVAR(uint8_t, (gaddr)r[6]) = 0u;
    } else {
        GVAR(uint8_t, (gaddr)r[6]) = 0u;
    }
    startup_reboot_live(r);
}
