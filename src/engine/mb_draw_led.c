/* MB renderer, mesh drawing: the status display byte (the board's two-digit LED, physical 0x04800000).
 * The mesh walkers write a code to it when a stream holds an item they do not know. */
#include "gdl_fp.h"
#include "mb_draw.h"

#define G_LED_CODES_29 0x80157DDCu /* u8[29] at a stride of 4: code of each boot step */
#define G_LED_CODES_6 0x80157DA8u  /* u8[6] at a stride of 4 */
#define G_LED_CYCLE_6 0x80157DC4u  /* u8[6] at a stride of 4: the six-step cycle */

/* 0x800B382C
 * Show a code.  With mask non-zero only the low seven bits are shown. */
void StatusLed(uint32_t code, int32_t mask)
{
    gdl_hw_write8(G_STATUS_LED_ADDR, (uint8_t)(mask ? (code & 0x7F) : code));
}

/* 0x800B3848
 * Show the code of boot step `step` (0..28; any other step shows 0xBF). */
void StatusLedBootCode(int32_t step, int32_t mask)
{
    uint32_t code = step < 0x1D ? GVAR(uint8_t, G_LED_CODES_29 + (uint32_t)step * 4) : 0xBFu;

    gdl_hw_write8(G_STATUS_LED_ADDR, (uint8_t)(mask ? (code & 0x7F) : code));
}

/* 0x800B3884
 * Show the code of step `step` of the table of six (0..5; any other step shows 0xBF). */
void StatusLedStepCode(int32_t step, int32_t mask)
{
    uint32_t code = step < 6 ? GVAR(uint8_t, G_LED_CODES_6 + (uint32_t)step * 4) : 0xBFu;

    gdl_hw_write8(G_STATUS_LED_ADDR, (uint8_t)(mask ? (code & 0x7F) : code));
}

/* 0x800B38C0
 * Show the code of step `step` modulo six of the cycle table.  The remainder keeps the sign of the step
 * and indexes the table backwards for a negative one. */
void StatusLedCycle(int32_t step, int32_t mask)
{
    uint32_t code = GVAR(uint8_t, G_LED_CYCLE_6 + (uint32_t)(step % 6) * 4);

    gdl_hw_write8(G_STATUS_LED_ADDR, (uint8_t)(mask ? (code & 0x7F) : code));
}

/* 0x800B3914
 * Advance the six-step cycle by `delta` and show its code. */
void StatusLedCycleAdvance(int32_t delta, int32_t mask)
{
    int32_t phase = (GVAR(int32_t, G_STATUS_LED_PHASE) + delta) % 6;

    GVAR(int32_t, G_STATUS_LED_PHASE) = phase;
    StatusLedCycle(phase, mask);
}

/* 0x800B3968
 * Show the low byte of a code (the walkers' error path calls it with mask 0).  The display routine StatusLed
 * is called through the bridge: tools/decomp_verify models it, shared with the file loaders. */
void MBDrawStatusCode(uint32_t code, int32_t mask)
{
    gdl_call_i4(FN_STATUS_LED, code & 0xFFu, (uint32_t)mask, 0, 0);
}
