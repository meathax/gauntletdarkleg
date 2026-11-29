#include "ioasic_priv.h"

/* 0x800D3364: pop the last coin-option record while preserving interrupt state. */
int32_t ioasic_800d3364(void)
{
    uint32_t sr = irq_set(0x7F00u);
    int32_t index = (int32_t)IA_U32(0x8020E260u);
    if (index < 0) {
        IA_U32(0x8020E2A0u) = 0x8000u;
        IA_U32(0x8020E29Cu) = 2u;
    } else {
        uint32_t record = 0x8020E300u + (uint32_t)index * 12u;
        IA_U32(0x8020E29Cu) = IA_U32(record);
        IA_U32(0x8020E2A0u) = IA_U32(record + 4u);
        IA_U32(record) = 0;
        IA_U32(0x8020E260u) = (uint32_t)(index - 1);
        IA_U32(record + 4u) = 0;
        if (index == 0) {
            IA_U32(0x8020E250u) = 3u;
            IA_U32(0x8020E24Cu) = IA_U32(0x8020E250u);
        }
    }
    irq_set(sr);
    return (int32_t)IA_U32(0x8020E260u) + 1;
}

/* 0x800D3468: reset a nonempty coin-option stack and its audio command defaults. */
int32_t ioasic_800d3468(void)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    uint32_t sr = irq_set(0x7F00u);
    uint32_t next_index = IA_U32(0x8020E260u) + 1u;
    if (next_index != 0) {
        IA_U32(0x8020E2A0u) = 0x8000u;
        IA_U32(0x8020E29Cu) = 2u;
        IA_U32(0x8020E260u) = 0xFFFFFFFFu;
        IA_U32(0x8020E2A8u) = 0x00400000u;
        IA_U32(0x8020E2A4u) = 0x00002000u;
        IA_U32(0x8020E250u) = 3u;
        IA_U32(0x8020E24Cu) = IA_U32(0x8020E250u);
    }
    irq_set(sr);
    return (int32_t)next_index;
}
