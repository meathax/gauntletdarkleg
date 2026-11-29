#include "input/ioasic.h"
#include "engine/gdl_engine.h"

#define FN_DELAY_1000 0x80010F40u
#define IA_REG_ENABLE 0xA4A00006u
#define IA_REG_CONFIG 0xA4A00012u
#define IA_REG_READY 0xA4A00016u
#define IA_REG_KICK 0xA4207000u
#define IA_TIMER 0x8021D294u
#define IA_SETUP_TICK 0x8020E294u
#define IA_SETUP_A 0x8020E250u
#define IA_SETUP_B 0x8020E24Cu
#define IA_SETUP_HALF 0x8020E290u

extern void gdl_guest_idle(void);

static void ioasic_24_delay_1000(void)
{
    gdl_guest_regs regs = { 0 };
    regs.a[0] = 1000u;
    gdl_guest_call(FN_DELAY_1000, &regs);
}

/* 0x800D39A4: configure the IO ASIC, wait for its ready code, and enable it. */
uint64_t ioasic_800d39a4(void)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
#ifdef GDL_DECOMP_LIVE_STACK
    gdl_guest_ioasic24_begin_frame();
#else
    (void)gdl_guest_frame(0x20u);
#endif
    uint16_t value;
    uint32_t start;
    uint64_t result = UINT64_MAX;

    value = gdl_hw_read16(IA_REG_ENABLE);
    gdl_hw_write16(IA_REG_ENABLE, (uint16_t)(value & 0xFF3Fu));
    IA_U32(IA_SETUP_A) = 0u;
    IA_U32(IA_SETUP_B) = IA_U32(IA_SETUP_A);
    IA_U16(IA_SETUP_HALF) = 0u;
    IA_U32(IA_SETUP_TICK) = 0x004C4BA4u;

    value = gdl_hw_read16(IA_REG_CONFIG);
    gdl_hw_write16(IA_REG_CONFIG, (uint16_t)(value & 0xFFFEu));
    ioasic_24_delay_1000();
    value = gdl_hw_read16(IA_REG_CONFIG);
    gdl_hw_write16(IA_REG_CONFIG, (uint16_t)(value | 0x0001u));
    value = gdl_hw_read16(IA_REG_CONFIG);
    gdl_hw_write16(IA_REG_CONFIG, (uint16_t)(value | 0x000Au));
    value = gdl_hw_read16(IA_REG_CONFIG);
    gdl_hw_write16(IA_REG_CONFIG, (uint16_t)(value & 0xFFFBu));
    ioasic_24_delay_1000();
    value = gdl_hw_read16(IA_REG_CONFIG);
    gdl_hw_write16(IA_REG_CONFIG, (uint16_t)(value | 0x0004u));

    start = IA_U32(IA_TIMER);
#ifdef GDL_DECOMP_LIVE_STACK
    result = gdl_guest_ioasic24_wait(
        start, (uint32_t)(IA_U32(IA_TIMER) - start) < 0x3Cu);
#else
    if ((uint32_t)(IA_U32(IA_TIMER) - start) < 0x3Cu) {
        for (;;) {
            gdl_guest_idle();
            if (gdl_hw_read16(IA_REG_READY) == 10u) {
                IA_U32(IA_SETUP_A) = 1u;
                IA_U32(IA_SETUP_B) = IA_U32(IA_SETUP_A);
                result = 0u;
                break;
            }
            if ((IA_U32(IA_TIMER) & 0xFu) == 0u)
                gdl_hw_write8(IA_REG_KICK, 0u);
            if ((uint32_t)(IA_U32(IA_TIMER) - start) >= 0x3Cu)
                break;
        }
    }

    value = gdl_hw_read16(IA_REG_ENABLE);
    gdl_hw_write16(IA_REG_ENABLE, (uint16_t)(value | 0x00C0u));
#endif
    gdl_guest_frame_release();
    return result;
}
