#include "ioasic_priv.h"

/* 0x800D2FB0: add the boot-status high bit when the IOASIC is in state three. */
uint32_t BootPost_helper_2fb0(void)
{
    uint32_t value = IA_U32(0x8020E2ACu);
    if (IA_U32(0x8020E24Cu) == 3u)
        value |= 0x80000000u;
    return value;
}

/* 0x800D3060: report whether the IOASIC state is active and not fully ready. */
int32_t ioasic_800d3060(void)
{
    int32_t state = (int32_t)IA_U32(0x8020E24Cu);
    if (state < 3)
        return -1;
    return state != 4;
}

/* 0x800D34FC: read the two option words for a one-based IOASIC configuration index. */
int32_t ioasic_800d34fc(int32_t index, uint32_t out_a, uint32_t out_b)
{
    int32_t entry = index - 1;
    if (entry < 0)
        return -1;
    int32_t last_entry = (int32_t)IA_U32(0x8020E260u);
    if (last_entry < entry || last_entry < 0)
        return -1;

    uint32_t record = 0x8020E300u + (uint32_t)entry * 12u;
    IA_U16(out_a) = IA_U16(record + 8u);
    IA_U16(out_b) = IA_U16(record + 10u);
    return 0;
}

/* 0x800D3994: clear the audio-stream error state. */
void AudioStreamError_helper_3994(void)
{
    IA_U32(0x8020FD04u) = 0;
}
