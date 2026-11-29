#include "ioasic_priv.h"

/* 0x800D357C: reset audio command defaults and clear the active selection. */
void ioasic_800d357c(void)
{
    uint32_t sr = irq_set(0x7F00u);
    IA_U32(0x8020E2A8u) = 0x00400000u;
    IA_U32(0x8020E2A4u) = 0x00002000u;
    IA_U32(0x8020E270u) = 0;
    irq_set(sr);
}

/* 0x800D35C4: publish or clear the audio stream descriptor under the IRQ lock. */
void ioasic_800d35c4(uint32_t param)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    uint32_t sr = irq_set(0x7F00u);
    if (param == 0) {
        IA_U32(0x8020E274u) = 0;
        IA_U32(0x8020E438u) = 0;
    } else {
        IA_U32(0x8020E274u) = 1;
        IA_U32(0x8020E438u) = param;
        IA_U32(0x8020E43Cu) = 0x8020E28Eu;
    }
    irq_set(sr);
}
