/* 0x800CD9B8: original single-entry name lookup. */
#include "gdl_os.h"
#include "runtime_lookup.h"

uint32_t OsLookupNamedValue(uint32_t name)
{
    if (!name)
        return 0;
    for (;;) {
        uint32_t label = GVAR(uint32_t, 0x8013E67Cu);
        if (!label)
            return 0;
        if (gdl_call_i4(0x8011BDC4u, label, name, 0, 0) == 0)
            return GVAR(uint32_t, GVAR(uint32_t, 0x8013E678u));
        /* The original backedge reloads this same label. It never advances
         * s0 (0x8013E674); a persistent mismatch therefore does not return. */
    }
}
