/* 0x8011A08C: visit active FILE records in the reentrancy glue chain. */
#include "stream_walk.h"
uint32_t gdl_fwalk(gaddr reent, gaddr callback)
{
    GDL_SAVED_OWN(0x001F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 (saved_width_own.py) */
    uint32_t result = 0;
    gaddr glue = reent + 0x1fcu;
    while (glue != 0) {
        uint32_t remaining = GVAR(uint32_t, glue + 4) - 1u;
        gaddr stream = GVAR(gaddr, glue + 8);
        while ((int32_t)remaining >= 0) {
            if (GVAR(int16_t, stream + 0x0c) != 0)
                result |= gdl_call_i4(callback, stream, 0, 0, 0);
            remaining--;
            stream += 0x58;
        }
        glue = GVAR(gaddr, glue);
    }
    return result;
}
