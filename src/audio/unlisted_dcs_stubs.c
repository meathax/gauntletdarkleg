/* Dead stubs of the DCS driver range that docs/symbols/ghidra_functions.tsv does not list (docs/symbols/unlisted_code.md,
 * rows 0x800DA0F0 .. 0x800DA7E8; module unlisted, agent p8_items 2026-11-17).  None of them has a caller in the executable:
 * no jal, no code pointer in data.  They look like the library stubs of the C runtime the driver was built with (an abort
 * that traps, a trap loop, "return 0" system calls that only spill their arguments, two accessors of one word each and a
 * software-interrupt request). */
#include "gdl_guest.h"
#include "audio/unlisted_dcs_stubs.h"

#define G_DCS_STUB_WORD_FFA8 0x8020FFA8u /* u32: swapped by DcsStubSwapWord */
#define G_DCS_STUB_WORD_D2FC 0x8021D2FCu /* u32: read by DcsStubGetWord */

static void dcs_stub_break(uint32_t pc)
{
    uint64_t live[32] = { 0 };
    for (uint32_t reg = 1u; reg < 32u; ++reg)
        live[reg] = gdl_guest_gpr_read64(reg);
    gdl_guest_break(pc, 0x0000000Du, 0xFFFFFFFEu, live);
}

/* 0x800DA0F0  BREAK 0, then return: the BREAK exception is raised with every register still the caller's (a handler that
 * resumed at EPC+4 would return to the caller). */
void DcsStubBreakReturn(void) { dcs_stub_break(0x800DA0F0u); }

/* 0x800DA0FC  BREAK 0 in an endless loop ("BREAK 0; J 0x800DA0FC"): the same fatal stop as 0x800DA108. */
void DcsStubBreakLoop(void)
{
    for (;;)
        dcs_stub_break(0x800DA0FCu);
}

/* 0x800DA114  returns 0 */
int32_t DcsStubReturnZero(void) { return 0; }

/* 0x800DA11C  clears the word at p when p is not null; returns 0 */
int32_t DcsStubClearWord(uint32_t *p)
{
    if (p != 0)
        *p = 0;
    return 0;
}

/* 0x800DA12C  spills a0..a3 into the caller's argument home area (sp + 0 .. 0xC); returns 0 */
int32_t DcsStubHomeArgs4(uint32_t a0, uint32_t a1, uint32_t a2, uint32_t a3)
{
    const gaddr sp = (gaddr)gdl_guest_gpr_read64(29u);
    GVAR(uint32_t, sp) = a0;
    GVAR(uint32_t, sp + 4u) = a1;
    GVAR(uint32_t, sp + 8u) = a2;
    GVAR(uint32_t, sp + 12u) = a3;
    return 0;
}

/* 0x800DA144  spills a1..a3 into the home area (sp + 4 .. 0xC); returns 0 */
int32_t DcsStubHomeArgs3(uint32_t a0, uint32_t a1, uint32_t a2, uint32_t a3)
{
    const gaddr sp = (gaddr)gdl_guest_gpr_read64(29u);
    (void)a0;
    GVAR(uint32_t, sp + 4u) = a1;
    GVAR(uint32_t, sp + 8u) = a2;
    GVAR(uint32_t, sp + 12u) = a3;
    return 0;
}

/* 0x800DA158 / 0x800DA578  empty */
void DcsStubNop158(void) {}
void DcsStubNop578(void) {}

/* 0x800DA580  stores value in the word 0x8020FFA8 and returns its previous contents */
uint32_t DcsStubSwapWord(uint32_t value)
{
    const uint32_t old = GVAR(uint32_t, G_DCS_STUB_WORD_FFA8);
    GVAR(uint32_t, G_DCS_STUB_WORD_FFA8) = value;
    return old;
}

/* 0x800DA590  returns the word 0x8021D2FC */
uint32_t DcsStubGetWord(void) { return GVAR(uint32_t, G_DCS_STUB_WORD_D2FC); }

/* 0x800DA7D4  requests software interrupt 0: sets bit 8 (IP0) of CP0 Cause (register 13; unlisted_code.md said Status:
 * the mfc0/mtc0 name register 13). */
void DcsStubSoftInt0(void) { gdl_guest_cp0_write32(13u, gdl_guest_cp0_read32(13u) | 0x100u); }
