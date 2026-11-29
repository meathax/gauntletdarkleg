#include "eeprom_clock_calibration.h"
#include "engine/gdl_engine.h"

/* 0x800CC904. Wait for an RTC seconds transition, then estimate CPU frequency
   from the timer delta. Preserve the supplied fallback on the timeout path. */
uint64_t EepromCalibrateClock(uint64_t seconds, uint64_t initial_count, uint64_t fallback)
{
    GDL_SAVED_OWN(0x001F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 (saved_width_own.py) */
    gdl_guest_frame(0x28);
    uint32_t polls = 0;
    uint8_t first = gdl_hw_read8(0xa4607ff9u);
    uint8_t current = gdl_hw_read8(0xa4607ff9u);
    if (first == current) {
        while (polls <= 6999999u) {
            current = gdl_hw_read8(0xa4607ff9u);
            ++polls;
            if (first != current) break;
        }
    }
    uint32_t count = gdl_call_i4(0x80010fbcu, 0, 0, 0, 0);
    if (polls <= 6999999u) {
        uint32_t minutes = gdl_call_i4(0x800db8f8u, gdl_hw_read8(0xa4607ffau), 0, 0, 0);
        uint32_t second = gdl_call_i4(0x800db8f8u, gdl_hw_read8(0xa4607ff9u), 0, 0, 0);
        uint32_t now = minutes * 60u + second;
        if ((uint64_t)(int64_t)(int32_t)now < seconds) now += 3600;
        uint32_t elapsed = now - (uint32_t)seconds;
        if (!elapsed) __builtin_trap(); /* original BREAK 7 at 0x800CC9DC */
        uint32_t frequency = (count - (uint32_t)initial_count) / elapsed + 500000u;
        frequency = (uint32_t)(((uint64_t)frequency * 0x431bde83u) >> 50);
        GVAR(uint32_t, 0x8021d308u) = frequency;
        fallback = (uint64_t)(int64_t)(int32_t)(frequency * 2000000u);
    }
    gdl_guest_frame_release();
    return fallback;
}
