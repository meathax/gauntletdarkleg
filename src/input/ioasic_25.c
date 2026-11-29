#include "input/ioasic.h"
#include "engine/gdl_engine.h"

#define FN_PIC_RESULT 0x800DAA20u
#define FN_READY_CHECK 0x800DACC8u
#define FN_ASIC_LOCK 0x800111C8u
#define FN_PLAYER_UPDATE 0x800D67D8u
#define FN_ASIC_INIT 0x800D2ECCu
#define IA_REG_ENABLE 0xA4A00006u
#define IA_PLAYER_FLAGS 0x8020FCF0u

static uint64_t ioasic_25_call64(gaddr fn)
{
    gdl_guest_regs regs = { 0 };
    gdl_guest_call(fn, &regs);
    return regs.v0_64;
}

static uint32_t ioasic_25_call1(gaddr fn, uint32_t a0)
{
    gdl_guest_regs regs = { 0 };
    regs.a[0] = a0;
    gdl_guest_call(fn, &regs);
    return regs.v0;
}

/* 0x800D2FDC: disable ASIC control bits, update player IO state, then initialize. */
void ioasic_800d2fdc(void)
{
    if (ioasic_25_call64(FN_PIC_RESULT) == UINT64_MAX &&
        ioasic_25_call64(FN_READY_CHECK) == 0u) {
        const uint32_t token = ioasic_25_call1(FN_ASIC_LOCK, 0x7F00u);
        const uint16_t enable = gdl_hw_read16(IA_REG_ENABLE);
        gdl_hw_write16(IA_REG_ENABLE, (uint16_t)(enable & 0xFF37u));
        (void)ioasic_25_call1(FN_ASIC_LOCK, token);
        if ((IA_U16(IA_PLAYER_FLAGS) & 1u) != 0u)
            (void)ioasic_25_call1(FN_PLAYER_UPDATE, 0u);
        (void)ioasic_25_call1(FN_ASIC_INIT, 0u);
    }
}
