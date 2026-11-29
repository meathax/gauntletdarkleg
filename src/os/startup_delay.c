#include "os/startup_cp0.h"
#include "gdl_guest.h"

/* 0x80010F40: busy-wait `units` periods on the CP0 Count register.
 *
 * Count ticks at half the pipeline clock, so the ticks per unit follow the
 * CPU: R5000-family parts (PRId implementation 0x27 or 0x28) use the
 * Config.EC system-clock ratio (100 ticks for EC 0, 150 for EC 1, 125
 * otherwise); every other CPU uses 125.  The wait compares the unsigned
 * 32-bit tick distance from the first Count read, so it survives one Count
 * wrap.  Leaves V0 = start Count, V1 = last distance, A0 = target and AT = 0,
 * all sign-extended as the MIPS64 word instructions produce them. */
uint64_t startup_delay(uint64_t units)
{
    const uint32_t implementation = (gdl_guest_cp0_read32(15u) >> 8) & 0xFFu; /* PRId */
    const uint32_t clock_ratio = (gdl_guest_cp0_read32(16u) >> 28) & 7u;    /* Config.EC */
    uint32_t ticks_per_unit;
    if (implementation == 0x27u || implementation == 0x28u) {
        if (clock_ratio == 0u)
            ticks_per_unit = 100u;
        else if (clock_ratio == 1u)
            ticks_per_unit = 150u;
        else
            ticks_per_unit = 125u;
    } else {
        ticks_per_unit = 125u;
    }

    const uint64_t start = (uint64_t)(int64_t)(int32_t)gdl_guest_cp0_read32(9u);
    /* MULTU then MFLO: the low product word, sign-extended. */
    const uint64_t target = (uint64_t)(int64_t)(int32_t)(ticks_per_unit * (uint32_t)units);
    uint64_t elapsed;
    do {
        elapsed = (uint64_t)(int64_t)(int32_t)(gdl_guest_cp0_read32(9u) - (uint32_t)start);
    } while (elapsed < target);

    gdl_guest_gpr_out_set(1u, 0u);      /* AT: the final SLTU result */
    gdl_guest_gpr_out_set(3u, elapsed); /* V1 */
    gdl_guest_gpr_out_set(4u, target);  /* A0 */
    return start;
}
