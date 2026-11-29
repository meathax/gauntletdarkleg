#include "input/ioasic.h"

#define FN_IOASIC_DEVICE_UPDATE 0x800D4F2Cu

/* 0x800D3340: clear the callback state and forward its three inputs.  The raw routine tail-returns the v0 of
 * 0x800D4F2C (DcsStartAsync, int32: negative while the board is busy); the bank loader of game_sound_load.c
 * (0x800D3340 through FN_DCS_BANK_LOAD) loops while it is negative. */
int32_t ioasic_800d3340(uint32_t path, uint32_t record, uint32_t mode)
{
    IA_U32(0x8020E268u) = 0u;
    return (int32_t)gdl_call_i4(FN_IOASIC_DEVICE_UPDATE, path, record, mode, 0u);
}
