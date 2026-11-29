#include "input/ioasic.h"

#define FN_IOASIC_OPTIONS_CALLBACK 0x8008F54Cu
#define IA_OPTIONS_RECORD_SLOT     0x8021D2CCu

/* 0x800D28F0: invoke the callback installed by the menu builder. */
uint32_t ioasic_800d28f0(void)
{
    uint32_t record = IA_U32(IA_OPTIONS_RECORD_SLOT);
    uint32_t callback_result = gdl_call_i4(
        FN_IOASIC_OPTIONS_CALLBACK, IA_U32(record + 4u), 0u, 0u, 0u);
    (void)callback_result;
    return 0u;
}
