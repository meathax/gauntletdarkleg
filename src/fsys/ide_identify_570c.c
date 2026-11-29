#include "fsys/ide.h"
#include "fsys/qio_sx.h"
#include "engine/gdl_engine.h"

#include <stdint.h>

#define IDE_FN_SET_INTERRUPT 0x800111C8u
#define IDE_FN_DELAY_30      0x80010F40u
#define IDE_FN_TIMEKEEPER    0x800DD808u
#define IDE_FN_QIO_QUERY     0x800E80A0u
#define IDE_FN_MALLOC        0x800CE120u
#define IDE_FN_CONFIG_WRITE  0x800F74F8u
#define IDE_FN_DELAY         0x800DD944u
#define IDE_FN_ERROR_LOG     0x800F7AACu
#define IDE_FN_STRCMP_N      0x8011C198u

#define IDE_DRIVE_TABLE      0x80214538u
#define IDE_INIT_DONE        0x80214520u
#define IDE_BUSY             0x80214524u
#define IDE_CONTROLLER       0x80214534u
#define IDE_TICK             0x8021D294u
#define IDE_DMA_ALIGNMENT    0x8015AE90u
#define IDE_POLL_CALLBACK    0x8021D35Cu
#define IDE_TIMER_LIMIT      0x708u

static uint64_t ide_identify_elapsed(uint32_t now, uint32_t start)
{
    /* SUBU is a word operation here: it wraps at 32 bits, then sign extends
       before the following SLTIU compares the full register. */
    uint32_t elapsed = now - start;
    return (uint64_t)(int64_t)(int32_t)elapsed;
}

/* 0x800F570C initializes both ATA channels, identifies ready drives, and applies their modes. */
uint64_t ide_800f570c(void)
{
    GDL_SAVED_OWN(0x40FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 fp (saved_width_own.py) */
    qio_sx_saves(0x40FF0000u);
    gaddr frame = gdl_guest_frame(0x40u);
    uint32_t interrupt_mask = qio_call4(IDE_FN_SET_INTERRUPT, 0x7F00u, 0u, 0u, 0u);
    uint8_t latch = gdl_hw_read8(0xA4800003u);
    gdl_hw_write8(0xA4800003u, (uint8_t)(latch & 0xFDu));
    (void)qio_call4(IDE_FN_DELAY_30, 0x1Eu, 0u, 0u, 0u);
    latch = gdl_hw_read8(0xA4800003u);
    gdl_hw_write8(0xA4800003u, (uint8_t)(latch | 2u));
    (void)qio_call4(IDE_FN_SET_INTERRUPT, interrupt_mask, 0u, 0u, 0u);

    GVAR(uint32_t, IDE_DRIVE_TABLE + 0x7Cu) = 0u;
    GVAR(uint32_t, IDE_DRIVE_TABLE + 0x84u) = 0u;
    (void)ide_800f2c10();

    uint32_t prior_timekeeper = 0u;
    if (GVAR(uint32_t, IDE_BUSY) == 0u)
        prior_timekeeper = qio_call4(IDE_FN_TIMEKEEPER, 7u, 0u, 0u, 0u);
    GVAR(uint32_t, frame + 0x10u) = prior_timekeeper;
    uint32_t start_tick = GVAR(uint32_t, IDE_TICK);
    (void)qio_call4(IDE_FN_CONFIG_WRITE, GVAR(gaddr, 0x80214534u),
                      0x14u, 0xC0210C40u, 0u);

    /* The raw signed blez loop exits immediately after the primary drive. */
    for (uint32_t drive_index = 0u; drive_index < 1u; ++drive_index) {
        gaddr drive = IDE_DRIVE_TABLE + drive_index * 0xCCu;

        if (GVAR(uint32_t, IDE_BUSY) != 0u) {
            if (GVAR(uint32_t, drive + 0x8Cu) == 0u)
                (void)ide_800f5458(drive_index, drive);
            continue;
        }

        if (drive_index != 0u)
            (void)qio_call4(IDE_FN_QIO_QUERY, 0x8014F25Cu, 0u, 0u, 0u);

        /* These stores precede the per-drive state check in the raw body. */
        GVAR(gaddr, drive + 4u) = 0xA40003F6u;
        GVAR(gaddr, drive) = 0xA40001F0u;

        if ((drive_index & 1u) == 0u) {
            uint32_t alignment = GVAR(uint32_t, IDE_DMA_ALIGNMENT + 0x20u);
            uint32_t allocation_size = drive + alignment + 0x2Fu;
            allocation_size &= 0u - alignment;
            allocation_size |= 0x20000000u;
            /* The raw SW in the JAL delay slot saves the pre-call size here. */
            GVAR(uint32_t, drive + 0x70u) = allocation_size;
            /* Raw A2 survives the preceding config write and is passed unchanged here. */
            uint32_t allocation = qio_call4(
                IDE_FN_MALLOC, GVAR(gaddr, 0x8021D2ACu), 0x2020u,
                0xC0210C40u, IDE_DMA_ALIGNMENT);
            /* The raw BEQZ delay slot saves v0 before testing the null result. */
            GVAR(uint32_t, drive + 0x80u) = allocation;
            if (allocation == 0u) {
                (void)qio_call4(IDE_FN_TIMEKEEPER,
                                  GVAR(uint32_t, frame + 0x10u), 0u, 0u, 0u);
                gdl_guest_frame_release();
                return 0x340Au;
            }
            GVAR(uint32_t, drive + 0x80u) =
                (allocation - 1u + alignment) & (0u - alignment);
        } else {
            GVAR(uint32_t, drive + 0x70u) = GVAR(uint32_t, drive - 0x5Cu);
            GVAR(uint32_t, drive + 0x80u) = GVAR(uint32_t, drive - 0x4Cu);
        }

        GVAR(uint32_t, drive + 0x84u) = 0u;
        GVAR(uint32_t, drive + 0x88u) = (drive_index & 1u) != 0u ? 0x10u : 0u;
        GVAR(uint32_t, drive + 0xB0u) = 0u;
        GVAR(uint32_t, drive + 0xB4u) = 0u;
        GVAR(uint32_t, drive + 0x90u) = 0u;
        GVAR(uint32_t, drive + 0x94u) = 0u;
        GVAR(uint32_t, drive + 0x98u) = 0u;
        GVAR(uint32_t, drive + 0xA0u) = 0u;
        GVAR(uint32_t, drive + 0x9Cu) = 0u;
        GVAR(uint32_t, drive + 0x8Cu) = 1u;
        (void)ide_800f2fb4(drive);

        uint8_t status = 0u;
        uint64_t elapsed = ide_identify_elapsed(GVAR(uint32_t, IDE_TICK), start_tick);
        if (elapsed < IDE_TIMER_LIMIT) {
            for (;;) {
                gaddr status_register = GVAR(gaddr, drive + 4u);
                uint8_t first = gdl_hw_read8(status_register);
                uint8_t second = gdl_hw_read8(status_register);
                status = first;

                if (first != second) {
                    elapsed = ide_identify_elapsed(GVAR(uint32_t, IDE_TICK), start_tick);
                    if (elapsed < IDE_TIMER_LIMIT)
                        continue;
                    break;
                }
                if (status == 0xFFu)
                    break;

                gaddr callback = GVAR(gaddr, IDE_POLL_CALLBACK);
                if (callback != 0u) {
                    uint32_t now = GVAR(uint32_t, IDE_TICK);
                    uint32_t remaining = IDE_TIMER_LIMIT -
                        (uint32_t)ide_identify_elapsed(now, start_tick);
                    uint64_t product = (uint64_t)remaining * 0x88888889u;
                    uint32_t high = (uint32_t)(product >> 32);
                    (void)qio_call4(callback, drive_index, high >> 5,
                                      status, high);
                }

                if ((GVAR(uint32_t, IDE_TICK) & 0xFu) != 0u)
                    gdl_hw_write8(0xA4207000u, 0u);
                (void)qio_call4(IDE_FN_DELAY, 0u, 0u, 0u, 0u);

                if ((status & 0xD0u) == 0x50u)
                    break;
                elapsed = ide_identify_elapsed(GVAR(uint32_t, IDE_TICK), start_tick);
                if (elapsed >= IDE_TIMER_LIMIT)
                    break;
            }
        }

        if ((status & 0xD0u) != 0x50u)
            continue;
        status = gdl_hw_read8(GVAR(gaddr, drive + 4u));
        if ((status & 0x80u) != 0u)
            continue;
        if (ide_800f2ddc(drive) != 0u)
            continue;

        if (GVAR(uint32_t, IDE_INIT_DONE) == 0u) {
            (void)qio_call4(IDE_FN_ERROR_LOG, 0x29u, 0x800F2F04u, 0u, 0u);
            GVAR(uint32_t, IDE_INIT_DONE) = 1u;
        }

        gaddr identify_output = GVAR(gaddr, drive + 0x80u);
        if (ide_800f52c8(drive, identify_output) != 0u)
            continue;

        /* Reload the pointer after IDENTIFY: the output can alias the drive record. */
        gaddr identify = GVAR(gaddr, drive + 0x80u);
        GVAR(uint32_t, drive + 0x90u) = GVAR(uint16_t, identify + 2u);
        GVAR(uint32_t, drive + 0x94u) = GVAR(uint16_t, identify + 6u);
        GVAR(uint32_t, drive + 0x98u) = GVAR(uint16_t, identify + 0x0Cu);
        GVAR(uint32_t, drive + 0x9Cu) =
            (uint32_t)GVAR(uint16_t, identify + 0x0Cu) *
            (uint32_t)GVAR(uint16_t, identify + 6u);
        GVAR(uint32_t, drive + 0xA8u) = GVAR(uint16_t, identify + 0x82u);
        GVAR(uint32_t, drive + 0xACu) = GVAR(uint16_t, identify + 0x86u);
        GVAR(uint32_t, drive + 0xA4u) = GVAR(uint8_t, identify + 0x5Eu);
        GVAR(uint32_t, drive + 0xA0u) = GVAR(uint32_t, identify + 0x78u);

        if (qio_call4(IDE_FN_STRCMP_N, identify + 0x36u,
                        0x8014F2D8u, 6u, 0u) == 0u)
            GVAR(uint32_t, drive + 0xC8u) |= 1u;

        GVAR(uint32_t, drive + 0xBCu) = GVAR(uint16_t, identify + 0x7Eu);
        GVAR(uint32_t, drive + 0xC0u) = GVAR(uint16_t, identify + 0xB0u);
        uint32_t transfer_modes =
            ((uint32_t)GVAR(uint16_t, identify + 0x80u) & 3u) << 3;
        uint32_t shift = (uint32_t)(GVAR(uint8_t, identify + 0x67u) & 7u) + 1u;
        transfer_modes |= (1u << shift) - 1u;
        GVAR(uint32_t, drive + 0xB8u) = transfer_modes;
        (void)ide_800f5458(drive_index, drive);
        GVAR(uint32_t, drive + 0x8Cu) = 0u;
    }

    if (GVAR(uint32_t, IDE_BUSY) == 0u) {
        (void)qio_call4(IDE_FN_TIMEKEEPER,
                          GVAR(uint32_t, frame + 0x10u), 0u, 0u, 0u);
        GVAR(uint32_t, IDE_BUSY) = 1u;
    }

    gdl_guest_frame_release();
    return 0u;
}
