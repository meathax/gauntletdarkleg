#include "fsys/ide.h"
#include "fsys/qio_sx.h"
#include "engine/gdl_engine.h"

#define IDE_FN_CONFIG_GET 0x800F74D8u
#define IDE_FN_CONFIG_SET 0x800F74F8u

static uint32_t ide_identify_pack_limit(uint32_t primary, uint32_t factor,
                                        uint32_t direct_limit)
{
    uint32_t limit = direct_limit;
    if (limit == 0u)
        limit = primary - factor;
    limit -= 1u;
    if ((int32_t)limit <= 0)
        limit = 0xFu;
    return (factor << 4) | limit;
}

/* 0x800F5458 applies the selected IDENTIFY transfer modes to one ATA device. */
uint64_t ide_800f5458(uint32_t drive_index, gaddr drive)
{
    GDL_SAVED_OWN(0x000F0000u); /* raw SW/LW: s0 s1 s2 s3 (saved_width_own.py) */
    qio_sx_saves(0x000F0000u);
    (void)gdl_guest_frame(0x28u);

    uint32_t capabilities = GVAR(uint32_t, drive + 0xB8u);
    uint32_t mode = 4u;
    for (;;) {
        if (((capabilities >> mode) & 1u) != 0u || mode == 0u)
            break;
        --mode;
    }

    GVAR(uint32_t, drive + 0xC4u) = mode;
    uint32_t mode_value = ide_identify_pack_limit(
        GVAR(uint32_t, 0x8014F278u + mode * 4u),
        GVAR(uint32_t, 0x8014F28Cu + mode * 4u),
        GVAR(uint32_t, 0x8014F2A0u + mode * 4u));
    GVAR(uint32_t, drive + 0xB4u) = mode_value;

    uint32_t feature_mode = mode | 8u;
    uint32_t config_mode_value = mode_value;
    uint32_t flags = GVAR(uint32_t, drive + 0xBCu);
    if ((GVAR(uint32_t, 0x8021D290u) & 0x200u) == 0u && (flags & 0x3Fu) != 0u) {
        uint32_t feature_index = (flags & 4u) != 0u ? 2u :
                                 (flags & 2u) != 0u ? 1u : 0u;
        uint32_t feature_value = ide_identify_pack_limit(
            GVAR(uint32_t, 0x8014F2B4u + feature_index * 4u),
            GVAR(uint32_t, 0x8014F2C0u + feature_index * 4u),
            GVAR(uint32_t, 0x8014F2CCu + feature_index * 4u));
        feature_mode = feature_index | 0x20u;
        config_mode_value = feature_value;
        GVAR(uint32_t, drive + 0xB0u) = feature_value;
        GVAR(uint32_t, drive + 0xC4u) = feature_index + 0x10u;
    }

    gaddr controller = GVAR(gaddr, 0x80214534u);
    uint32_t config_value = qio_call4(IDE_FN_CONFIG_GET, controller, 0x15u, 0u, 0u);
    if (drive_index == 0u) {
        config_value = (config_value & 0xFFFF0000u) | 0xC000u | config_mode_value;
    } else {
        config_value = (config_value & 0xFF00FFFFu) | (config_mode_value << 16);
    }
    (void)qio_call4(IDE_FN_CONFIG_SET, controller, 0x15u, config_value, 0u);

    (void)ide_800f2fb4(drive);
    if ((GVAR(uint32_t, drive + 0xC8u) & 1u) != 0u) {
        (void)ide_800f2e3c(drive, 2u, 0u);
        (void)ide_800f2e3c(drive, 7u, 0xFAu);
        (void)ide_800f2ddc(drive);
        (void)ide_800f2e3c(drive, 7u, 0xF9u);
        (void)ide_800f2ddc(drive);
    }

    (void)ide_800f2e3c(drive, 2u, (uint8_t)feature_mode);
    (void)ide_800f2e3c(drive, 1u, 3u);
    (void)ide_800f2e3c(drive, 7u, 0xEFu);
    uint64_t result = ide_800f2ddc(drive);

    gdl_guest_frame_release();
    return result;
}
