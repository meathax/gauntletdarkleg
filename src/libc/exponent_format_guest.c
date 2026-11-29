#include "exponent_format_guest.h"
/* 80118434..80118624: scientific formatting after the guest digit converter. */
void gdl_exponent_format_guest(gaddr context, gaddr buffer, uint32_t bits,
                               uint32_t precision, uint32_t format, uint32_t flags)
{
    GDL_SAVED_OWN(0x000F0000u); /* raw SW/LW: s0 s1 s2 s3 (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(0x48u);
    gdl_guest_regs r = {0};
    uint8_t marker = (uint8_t)format;
    r.a[0] = context; r.a[1] = bits; r.a[2] = 2u; r.a[3] = precision + 1u;
    r.stack[0] = frame + 0x20u; r.stack[1] = frame + 0x24u;
    r.stack[2] = frame + 0x28u; r.stack_words = 3;
    gdl_guest_call(0x8011DE44u, &r);
    gaddr input = r.v0;
    uint8_t first = GVAR(uint8_t, input); input++;
    GVAR(uint8_t, buffer) = first; buffer++;
    if (flags || precision != 0u) {
        GVAR(uint8_t, buffer) = '.'; buffer++;
    }
    while (GVAR(uint8_t, input) != 0u && (int32_t)precision > 0) {
        uint8_t value = GVAR(uint8_t, input); input++;
        GVAR(uint8_t, buffer) = value; buffer++; precision--;
    }
    if (marker == 'g') marker = 'e';
    else if (marker == 'G') marker = 'E';
    else while ((int32_t)precision > 0) {
        GVAR(uint8_t, buffer) = '0'; buffer++; precision--;
    }
    GVAR(uint8_t, buffer) = marker; buffer++;
    uint32_t exponent = GVAR(uint32_t, frame + 0x20u) - 1u;
    GVAR(uint32_t, frame + 0x20u) = exponent;
    if ((int32_t)exponent < 0) {
        GVAR(uint8_t, buffer) = '-'; buffer++;
        exponent = 0u - GVAR(uint32_t, frame + 0x20u);
        GVAR(uint32_t, frame + 0x20u) = exponent;
    } else {
        GVAR(uint8_t, buffer) = '+'; buffer++;
    }
    if ((int32_t)exponent >= 100) {
        int32_t hundreds = (int32_t)exponent / 100;
        GVAR(uint8_t, buffer) = (uint8_t)((uint32_t)hundreds + '0'); buffer++;
        exponent = GVAR(uint32_t, frame + 0x20u) - (uint32_t)hundreds * 100u;
        GVAR(uint32_t, frame + 0x20u) = exponent;
    }
    int32_t tens = (int32_t)GVAR(uint32_t, frame + 0x20u) / 10;
    GVAR(uint8_t, buffer) = (uint8_t)((uint32_t)tens + '0'); buffer++;
    exponent = GVAR(uint32_t, frame + 0x20u) - (uint32_t)tens * 10u;
    GVAR(uint32_t, frame + 0x20u) = exponent;
    GVAR(uint8_t, buffer + 1u) = 0;
    GVAR(uint8_t, buffer) = (uint8_t)(exponent + '0');
    gdl_guest_frame_release();
}
