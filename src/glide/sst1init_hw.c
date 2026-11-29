#include "glide_hw.h"
#include "gdl_fp.h"
#include "sst1init_runtime.h"

static uint64_t sst1init_hw_sx32_call_at(uint32_t value);
static uint64_t sst1init_hw_glide_call_state_at(gaddr target,
    uint64_t args[4], uint32_t arg_mask, uint32_t stack0,
    uint32_t stack1, uint32_t stack_words, uint64_t entry_r2,
    uint64_t s0, uint64_t s1, uint32_t saved_mask,
    uint32_t return_pc, gaddr frame);

/* 0x8010DB10: hardware initialization success predicate. */
uint32_t sst1init_hw_8010db10(uint32_t ignored0, uint32_t ignored1)
{
    GDL_SAVED_OWN(0x40000000u); /* raw SW/LW: fp (saved_width_own.py) */
    (void)ignored0;
    (void)ignored1;
    return 1u;
}

/* 0x8011046C: translate three recognized board codes to compact values. */
uint32_t sst1init_hw_8011046c(uint32_t code)
{
    GDL_SAVED_OWN(0x40000000u); /* raw SW/LW: fp (saved_width_own.py) */
    if (code == 0x55u)
        return 7u;
    if (code == 0x4Bu)
        return 3u;
    if (code == 0x78u)
        return 8u;
    return 0u;
}

/* 0x80107E64: combine three initialized table values into one code. */
uint32_t sst1init_hw_80107e64(uint32_t first_index, uint32_t second_index,
                               uint32_t third_index, gaddr output)
{
    uint32_t first = GVAR(uint32_t, 0x80214B58u + first_index * 4u);
    if (first == 0xFFFFFFFFu)
        return 0u;

    uint32_t second = GVAR(uint32_t, 0x80218B58u + second_index * 4u);
    if (second == 0xFFFFFFFFu)
        return 0u;

    uint32_t third = GVAR(uint32_t, 0x80214B58u + third_index * 4u);
    if (third == 0xFFFFFFFFu)
        return 0u;

    GVAR(uint32_t, output) = (first << 16) | (second << 8) | third;
    return 1u;
}

/* 0x8010D2A4: read one 32-bit field from the per-index board table. */
uint32_t sst1init_hw_8010d2a4(uint32_t index)
{
    GDL_SAVED_OWN(0x40000000u); /* raw SW/LW: fp (saved_width_own.py) */
    return GVAR(uint32_t, 0x80289964u + index * 236u);
}

/* 0x8010D18C: find a board descriptor by code and publish its guest record. */
uint32_t sst1init_hw_8010d18c(uint32_t board_code)
{
    GDL_SAVED_OWN(0x40000000u); /* raw SW/LW: fp (saved_width_own.py) */
    uint32_t index = 0u;
    uint32_t found = 0u;

    while (index < GVAR(uint32_t, 0x8021D3FCu)) {
        uint32_t record = 0x80289960u + index * 236u;
        if (GVAR(uint32_t, record + 4u) == board_code) {
            GVAR(uint32_t, 0x8021D40Cu) = GVAR(uint32_t, record + 0x14u);
            GVAR(uint32_t, 0x8021D404u) = record;
            found = 1u;
            index = GVAR(uint32_t, 0x8021D3FCu);
        }
        index += 1u;
    }

    return found;
}

/* 0x80111394: inspect one 36-byte initialization record by index. */
uint32_t sst1init_hw_80111394(uint32_t index, gaddr records)
{
    GDL_SAVED_OWN(0x40000000u); /* raw SW/LW: fp (saved_width_own.py) */
    uint32_t record = records + index * 36u;
    uint32_t type = *GPTR(volatile uint32_t, record + 4u);

    if (type != 0u) {
        type = *GPTR(volatile uint32_t, record + 4u);
        if (type != 3u) {
            /* The guest reload and comparison are retained although both exits agree. */
            type = *GPTR(volatile uint32_t, record + 4u);
            (void)type;
            return 1u;
        }
    }

    /* This guest load is part of the original control flow but does not affect its result. */
    (void)*GPTR(volatile uint32_t, record + 0x14u);

    uint32_t loop_counter = 0u;
    uint32_t observed_count;
    for (;;) {
        observed_count = *GPTR(volatile uint32_t, record + 0x10u);
        if ((int32_t)loop_counter < (int32_t)observed_count)
            loop_counter += 1u;
        else
            break;
    }
    return observed_count;
}

/* 0x8010D2FC: initialize the default 236-byte board descriptor. */
uint32_t sst1init_hw_8010d2fc(void)
{
    GDL_SAVED_OWN(0x40000000u); /* raw SW/LW: fp (saved_width_own.py) */
    static const struct {
        uint32_t offset;
        uint32_t value;
    } fields[] = {
        { 0x000u, 0x000000ECu },
        { 0x028u, 0x0000DEADu }, { 0x02Cu, 0x0000DEADu },
        { 0x030u, 0x0000DEADu }, { 0x034u, 0x0000DEADu },
        { 0x038u, 0x0000DEADu }, { 0x03Cu, 0x0000DEADu },
        { 0x040u, 0x0000DEADu }, { 0x044u, 0x0000DEADu },
        { 0x048u, 0x0000DEADu }, { 0x04Cu, 0u },
        { 0x050u, 0x0000DEADu }, { 0x054u, 0u },
        { 0x058u, 0u }, { 0x05Cu, 0u },
        { 0x060u, 0x0000DEADu }, { 0x064u, 0x0000DEADu },
        { 0x068u, 0u }, { 0x06Cu, 0u }, { 0x070u, 0u },
        { 0x074u, 0u }, { 0x078u, 0u },
        { 0x084u, 0x0000DEADu }, { 0x090u, 0x0000DEADu },
        { 0x094u, 0x0000DEADu }, { 0x098u, 0x0000DEADu },
        { 0x088u, 0x0000DEADu }, { 0x09Cu, 0u },
        { 0x0A4u, 0x0000DEADu }, { 0x0ACu, 0x0000DEADu },
        { 0x08Cu, 0x0000DEADu }, { 0x0A0u, 0u },
        { 0x0A8u, 0x0000DEADu }, { 0x0B0u, 0x0000DEADu },
        { 0x0B4u, 0u }, { 0x0B8u, 0u }, { 0x0BCu, 0u },
        { 0x0C0u, 0u }, { 0x0C4u, 0u }, { 0x0C8u, 0u },
        { 0x0CCu, 0u }, { 0x0D0u, 0u },
        { 0x0D4u, 0x0000DEADu },
    };

    for (uint32_t i = 0u; i < sizeof fields / sizeof fields[0]; ++i)
        GVAR(uint32_t, 0x80289960u + fields[i].offset) = fields[i].value;

    return 1u;
}

/* 0x8010FDC0: select the static board profile for a mode and device code. */
uint32_t sst1init_hw_8010fdc0(uint32_t mode, uint32_t device_code)
{
    GDL_SAVED_OWN(0x40000000u); /* raw SW/LW: fp (saved_width_own.py) */
    if (mode == 3u) {
        if (device_code == 8u)
            return 0x8015935Cu;

        uint32_t record = GVAR(uint32_t, 0x8021D404u);
        uint32_t enhanced = GVAR(uint32_t, record + 0xBCu) != 0u;
        if (device_code == 3u)
            return enhanced ? 0x80159290u : 0x8015924Cu;
        if (device_code == 7u)
            return enhanced ? 0x80159318u : 0x801592D4u;
        return enhanced ? 0x80159208u : 0x801591C4u;
    }

    if (mode == 6u) {
        if (device_code == 3u) return 0x801593E4u;
        if (device_code == 7u) return 0x80159428u;
        if (device_code == 8u) return 0x8015946Cu;
        return 0x801593A0u;
    }
    if (mode == 7u) {
        if (device_code == 3u) return 0x801594F4u;
        if (device_code == 7u) return 0x80159538u;
        if (device_code == 8u) return 0x8015957Cu;
        return 0x801594B0u;
    }
    if (mode == 8u) {
        if (device_code == 3u) return 0x80159604u;
        if (device_code == 7u) return 0x80159648u;
        if (device_code == 8u) return 0x8015968Cu;
        return 0x801595C0u;
    }
    if (mode == 9u) {
        if (device_code == 3u) return 0x80159758u;
        if (device_code == 7u) return 0x8015979Cu;
        return 0x80159714u;
    }
    if (mode == 10u)
        return 0x801596D0u;
    if (mode == 11u)
        return 0x80159180u;
    if (mode == 12u) {
        if (device_code == 3u) return 0x80159824u;
        if (device_code == 7u) return 0x80159868u;
        return 0x801597E0u;
    }

    return 0u;
}

/* Add to src/glide/sst1init_hw.c; requires gdl_guest.h and glide_hw.h. */
#include "gdl_guest.h"
#include "glide/glide_hw.h"

/* 0x80110504 bridges its unresolved helpers so their raw O32 stack and MMIO behavior remains active. */
#define FN_SST1INIT_HW_FIFO_SETUP 0x80106264u /* three 32-word arrays plus a stack-passed fifth argument */
#define FN_SST1INIT_HW_INIT_FINISH 0x800FB934u /* board ready/idle sequencing */
#define FN_SST1INIT_HW_READ32 0x800FCAC0u /* ordered register read followed by a two-cycle guest delay */

static uint32_t sst1init_hw_read32_guest(gaddr address)
{
    gdl_guest_regs regs = { { address, 0u, 0u, 0u } };
    gdl_guest_call(FN_SST1INIT_HW_READ32, &regs);
    return regs.v0;
}

static uint32_t sst1init_hw_10504_read32_at(gaddr address,
                                            uint32_t return_pc,
                                            gaddr frame)
{
    gdl_guest_regs regs = { { address, 0u, 0u, 0u } };
    gdl_guest_call_at(FN_SST1INIT_HW_READ32, &regs,
                      gdl_guest_gpr_read64(2u), return_pc, frame);
    return regs.v0;
}

static uint32_t sst1init_hw_fifo_setup_guest(gaddr base, gaddr colors)
{
    gdl_guest_regs regs = { { base, 32u, colors, colors } };
    regs.stack[0] = colors;
    regs.stack_words = 1u;
    gdl_guest_call(FN_SST1INIT_HW_FIFO_SETUP, &regs);
    return regs.v0;
}

static uint32_t sst1init_hw_init_finish_guest(gaddr base)
{
    gdl_guest_regs regs = { { base, 0u, 0u, 0u } };
    gdl_guest_call(FN_SST1INIT_HW_INIT_FINISH, &regs);
    return regs.v0;
}

/* 0x80110504: initialize FIFO state and select a stable hardware rectangle. */
uint32_t sst1init_hw_80110504(gaddr base)
{
    GDL_SAVED_OWN(0x40000000u); /* raw SW/LW: fp (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(0xC8u);
    GPTR(uint32_t, frame + 0xA8u)[0] = 0x5Cu;

    if (base == 0u) {
        gdl_guest_frame_release();
        return 0u;
    }
    if (!sst1init_hw_8010d18c(base)) {
        gdl_guest_frame_release();
        return 0u;
    }

    gaddr colors = frame + 0x20u;
    for (uint32_t i = 0u; i < 32u; ++i)
        GPTR(uint32_t, colors + i * 4u)[0] = 0x5Cu;
    (void)sst1init_hw_fifo_setup_guest(base, colors);
    (void)sst1init_hw_init_finish_guest(base);

    uint32_t wait_index = 0u;
    for (;;) {
        /* The guest reloads both values at 0x80110600/0x80110604 each iteration. */
        uint32_t record = GVAR(uint32_t, 0x8021D404u);
        uint32_t wait_count = GVAR(uint32_t, record + 0x38u) >> 2;
        if (wait_index >= wait_count)
            break;
        while ((sst1init_hw_10504_read32_at(base, 0x80110630u,
                                             frame) & 0x40u) == 0u) { }
        while ((sst1init_hw_10504_read32_at(base, 0x80110660u,
                                             frame) & 0x40u) != 0u) { }
        wait_index += 1u;
    }

    for (;;) {
        uint32_t status_before = sst1init_hw_10504_read32_at(
            base + 0x248u, 0x801106BCu, frame) & 0x1800u;
        uint32_t packed = sst1init_hw_10504_read32_at(
            base + 0x240u, 0x801106D8u, frame);
        uint32_t x = packed & 0x1FFFu;
        uint32_t y = (packed >> 16) & 0x7FFu;
        uint32_t status_after = sst1init_hw_10504_read32_at(
            base + 0x248u, 0x8011070Cu, frame) & 0x1800u;

        uint32_t record = GVAR(uint32_t, 0x8021D404u);
        uint32_t rect = GVAR(uint32_t, record + 0x4Cu);
        uint32_t left = GVAR(uint32_t, rect + 0x14u);
        if (x <= left + 10u)
            continue;

        record = GVAR(uint32_t, 0x8021D404u);
        rect = GVAR(uint32_t, record + 0x4Cu);
        left = GVAR(uint32_t, rect + 0x14u);
        record = GVAR(uint32_t, 0x8021D404u);
        uint32_t right = left + GVAR(uint32_t, record + 0x34u) - 10u;
        if (x >= right)
            continue;

        record = GVAR(uint32_t, 0x8021D404u);
        rect = GVAR(uint32_t, record + 0x4Cu);
        uint32_t top = GVAR(uint32_t, rect + 0x10u);
        record = GVAR(uint32_t, 0x8021D404u);
        rect = GVAR(uint32_t, record + 0x4Cu);
        uint32_t origin = GVAR(uint32_t, rect);
        if (y <= top + origin + 10u)
            continue;

        record = GVAR(uint32_t, 0x8021D404u);
        rect = GVAR(uint32_t, record + 0x4Cu);
        top = GVAR(uint32_t, rect + 0x10u);
        record = GVAR(uint32_t, 0x8021D404u);
        rect = GVAR(uint32_t, record + 0x4Cu);
        origin = GVAR(uint32_t, rect);
        record = GVAR(uint32_t, 0x8021D404u);
        uint32_t bottom = top + origin + GVAR(uint32_t, record + 0x30u) - 10u;
        if (y >= bottom || status_before != status_after)
            continue;

        record = GVAR(uint32_t, 0x8021D404u);
        GVAR(uint32_t, record + 0xC0u) = status_before != 0u ? 1u : 0u;
        gdl_guest_frame_release();
        return 1u;
    }
}
/* 0x80112ACC: choose a supported scale tier and nearest integer Voodoo ratio. */
static float sst1init_hw_f32_from_bits(uint32_t bits)
{
    union { uint32_t u; float f; } value = { bits };
    return value.f;
}

uint32_t sst1init_hw_80112acc(uint32_t ignored0, gaddr output, float scale)
{
    GDL_SAVED_OWN(0x40000000u); /* raw SW/LW: fp (saved_width_own.py) */
    (void)ignored0;

    uint32_t mode = 4u;
    float tier = 1.0f;
    if (scale >= 120.0f && scale <= 240.0f) {
        tier = 1.0f;
        mode = 0u;
    }
    float twice = scale + scale;
    if (twice >= 120.0f && twice <= 240.0f) {
        tier = 2.0f;
        mode = 1u;
    }
    float four_times = scale * 4.0f;
    if (four_times >= 120.0f && four_times <= 240.0f) {
        tier = 4.0f;
        mode = 2u;
    }
    float eight_times = scale * 8.0f;
    if (eight_times >= 120.0f && eight_times <= 240.0f) {
        tier = 8.0f;
        mode = 3u;
    }
    if (mode >= 4u)
        return 0u;

    float ratio = scale * tier;
    ratio = ratio * sst1init_hw_f32_from_bits(0x3D8F0968u);
    float best_error = 9999.0f;
    uint32_t best_height = 0u;
    uint32_t best_width = 0u;

    for (uint32_t i = 3u; i < 32u; ++i) {
        float fi = (float)i;
        float rounded = fi * ratio;
        rounded = rounded + 0.5f;
        int32_t numerator = (int32_t)rounded;
        float approximation = (float)numerator / fi;
        float error = approximation - ratio;
        if (error < 0.0f)
            error = -error;

        if (error < best_error && numerator >= 2 &&
            (uint32_t)(numerator - 2) < 127u) {
            best_error = error;
            best_height = i - 2u;
            best_width = (uint32_t)(numerator - 2);
        }
    }

    if (best_height == 0u)
        return 0u;

    GVAR(float, output) = scale;
    GVAR(uint32_t, output + 4u) = best_width;
    GVAR(uint32_t, output + 8u) = mode;
    GVAR(uint32_t, output + 12u) = best_height;
    if (scale < 37.0f) {
        GVAR(uint32_t, output + 16u) = 10u;
        GVAR(uint32_t, output + 20u) = 6u;
    } else if (scale < 45.0f) {
        GVAR(uint32_t, output + 16u) = 12u;
        GVAR(uint32_t, output + 20u) = 4u;
    } else if (scale < 58.0f) {
        GVAR(uint32_t, output + 16u) = 8u;
        GVAR(uint32_t, output + 20u) = 4u;
    } else if (scale < 66.0f) {
        GVAR(uint32_t, output + 16u) = 10u;
        GVAR(uint32_t, output + 20u) = 6u;
    } else {
        GVAR(uint32_t, output + 16u) = 10u;
        GVAR(uint32_t, output + 20u) = 8u;
    }
    return 1u;
}

/* 0x80112EFC: search the hardware width/height grid nearest the requested scale. */
uint32_t sst1init_hw_80112efc(uint32_t ignored0, gaddr output, float scale)
{
    GDL_SAVED_OWN(0x40000000u); /* raw SW/LW: fp (saved_width_own.py) */
    (void)ignored0;

    float best_error = 9999.0f;
    uint32_t best_height = 9999u;
    uint32_t best_mode = 0u;
    uint32_t best_width = 0u;
    const float minimum_ratio = 80.0f;
    const float maximum_ratio = 150.0f;
    const float ratio_unit = sst1init_hw_f32_from_bits(0x41651744u);

    for (uint32_t mode = 0u; mode < 4u; ++mode) {
        float mode_scale;
        if (mode == 0u)
            mode_scale = 1.0f;
        else if (mode == 1u)
            mode_scale = 2.0f;
        else if (mode == 2u)
            mode_scale = 4.0f;
        else
            mode_scale = 8.0f;

        for (uint32_t width = 0u; width < 64u; ++width) {
            float width_base = (float)width;
            float width_plus_two = width_base + 2.0f;
            float ratio_numerator = width_plus_two * ratio_unit;

            for (uint32_t height = 0u; height < 5u; ++height) {
                float height_base = (float)height;
                float height_plus_two = height_base + 2.0f;
                float unscaled_ratio = ratio_numerator / height_plus_two;
                float scaled_denominator = height_plus_two * mode_scale;
                float candidate = ratio_numerator / scaled_denominator;
                float error = scale - candidate;
                if (error < 0.0f)
                    error = -error;

                if (error < best_error &&
                    unscaled_ratio >= minimum_ratio &&
                    unscaled_ratio <= maximum_ratio) {
                    best_error = error;
                    best_mode = mode;
                    best_width = width;
                    best_height = height;
                }
            }
        }
    }

    if (best_height == 9999u)
        return 0u;

    GVAR(float, output) = scale;
    GVAR(uint32_t, output + 4u) = best_width;
    GVAR(uint32_t, output + 8u) = best_mode;
    GVAR(uint32_t, output + 12u) = best_height;
    GVAR(uint32_t, output + 16u) = 0u;
    GVAR(uint32_t, output + 20u) = 0u;
    return 1u;
}

static uint32_t sst1init_hw_call_i2(gaddr target, uint32_t a0, uint32_t a1)
{
    gdl_guest_regs regs = { 0 };
    regs.a[0] = a0;
    regs.a[1] = a1;
    gdl_guest_call(target, &regs);
    return regs.v0;
}

static void sst1init_hw_call_i3(gaddr target, uint32_t a0, uint32_t a1, uint32_t a2)
{
    gdl_guest_regs regs = { 0 };
    regs.a[0] = a0;
    regs.a[1] = a1;
    regs.a[2] = a2;
    gdl_guest_call(target, &regs);
}

/* 0x80113204: program the device registers from the six-word descriptor. */
uint32_t sst1init_hw_80113204(gaddr device, gaddr descriptor)
{
    GDL_SAVED_OWN(0x40000000u); /* raw SW/LW: fp (saved_width_own.py) */
    (void)gdl_guest_frame(0x18u);
    if (sst1init_hw_call_i2(0x801148D0u, device, 1u) == 0u) {
        gdl_guest_frame_release();
        return 0u;
    }

    sst1init_hw_call_i3(0x801118ECu, device, 0u, 0x4Cu);
    uint32_t parameter1 = GVAR(uint32_t, descriptor + 4u);
    sst1init_hw_call_i3(0x801118ECu, device, 2u, parameter1);

    sst1init_hw_call_i3(0x801118ECu, device, 0u, 0x4Du);
    uint32_t shifted_width = GVAR(uint32_t, descriptor + 8u) << 6;
    uint32_t width_low = GVAR(uint32_t, descriptor + 12u);
    sst1init_hw_call_i3(0x801118ECu, device, 2u, shifted_width | width_low);

    sst1init_hw_call_i3(0x801118ECu, device, 0u, 0x4Eu);
    uint32_t shifted_height = GVAR(uint32_t, descriptor + 16u) << 4;
    uint32_t height_low = GVAR(uint32_t, descriptor + 20u);
    sst1init_hw_call_i3(0x801118ECu, device, 2u, shifted_height | height_low);

    sst1init_hw_call_i3(0x801118ECu, device, 0u, 6u);
    uint32_t status = sst1init_hw_call_i2(0x80111800u, device, 2u);
    sst1init_hw_call_i3(0x801118ECu, device, 2u, status | 0xB0u);
    sst1init_hw_call_i3(0x801118ECu, device, 0u, 6u);

    uint32_t result = sst1init_hw_call_i2(0x801148D0u, device, 0u);
    gdl_guest_frame_release();
    return result != 0u;
}

/* 0x80113388: configure the device mode and restore two saved register words. */
static void sst1init_hw_80113388_flush(gaddr device)
{
    gdl_guest_regs regs = { 0 };
    regs.a[0] = device;
    gdl_guest_call(0x800FC008u, &regs);
}

static uint32_t sst1init_hw_80113388_probe(gaddr frame, uint32_t selector)
{
    gdl_guest_regs regs = { 0 };
    GPTR(uint32_t, frame + 0x18u)[0] = selector;
    regs.a[0] = GVAR(uint32_t, 0x80150900u);
    regs.a[1] = GVAR(uint32_t, 0x80150904u);
    regs.a[2] = GVAR(uint32_t, 0x80150908u);
    regs.a[3] = GVAR(uint32_t, 0x8021D40Cu);
    regs.stack[0] = frame + 0x18u;
    regs.stack_words = 1u;
    gdl_guest_call(0x800FB3E4u, &regs);
    return regs.v0;
}

/* 0x80113388: configure one hardware descriptor through the original guest-call boundaries. */
uint32_t sst1init_hw_80113388(gaddr device, gaddr descriptor)
{
    GDL_SAVED_OWN(0x40000000u); /* raw SW/LW: fp (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(0x38u);
    uint32_t saved214;
    uint32_t saved218;
    uint32_t status;

    sst1init_hw_80113388_flush(device);
    saved214 = sst1init_hw_read32_guest(device + 0x214u);
    saved218 = sst1init_hw_read32_guest(device + 0x218u);
    sst1init_hw_call_i2(0x800FC928u, device + 0x214u,
                        sst1init_hw_read32_guest(device + 0x214u) | 0x100u);
    sst1init_hw_call_i2(0x800FC928u, device + 0x218u,
                        sst1init_hw_read32_guest(device + 0x218u) & 0xFFBFFFFFu);
    sst1init_hw_80113388_flush(device);

    if (sst1init_hw_80113388_probe(frame, 5u) == 0u) {
        gdl_guest_frame_release();
        return 0u;
    }

    sst1init_hw_80113388_flush(device);
    sst1init_hw_call_i3(0x801118ECu, device, 7u, 0x0Eu);
    status = sst1init_hw_call_i2(0x80111800u, device, 5u);
    sst1init_hw_call_i3(0x801118ECu, device, 4u, 0u);
    sst1init_hw_call_i3(0x801118ECu, device, 5u,
                        GVAR(uint32_t, descriptor + 4u));
    sst1init_hw_call_i3(0x801118ECu, device, 5u,
                        (GVAR(uint32_t, descriptor + 8u) << 5) |
                        GVAR(uint32_t, descriptor + 12u));
    sst1init_hw_call_i3(0x801118ECu, device, 4u, 0x0Eu);
    sst1init_hw_call_i3(0x801118ECu, device, 5u,
                        (status & 0xFFFFFFF8u) | 0x20u);
    sst1init_hw_80113388_flush(device);

    if (sst1init_hw_80113388_probe(frame, 3u) == 0u) {
        gdl_guest_frame_release();
        return 0u;
    }

    sst1init_hw_80113388_flush(device);
    sst1init_hw_call_i2(0x800FC928u, device + 0x214u, saved214);
    sst1init_hw_call_i2(0x800FC928u, device + 0x218u, saved218);
    sst1init_hw_80113388_flush(device);
    gdl_guest_frame_release();
    return 1u;
}

/* 0x80113630: select a matching board mode and restore the original registers. */
uint32_t sst1init_hw_80113630(gaddr device, uint32_t key0, uint32_t key1,
                               uint32_t key2, uint32_t stack_key)
{
    GDL_SAVED_OWN(0x40000000u); /* raw SW/LW: fp (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(0x40u);
    uint32_t result = 0u;
    uint32_t saved214;
    uint32_t saved218;
    uint32_t context;
    uint32_t node;

    if (GVAR(uint32_t, 0x8021D3F0u) == 0u) {
        gdl_guest_frame_release();
        return 0u;
    }
    if (sst1init_hw_8010d18c(device) == 0u) {
        gdl_guest_frame_release();
        return 0u;
    }

    sst1init_hw_80113388_flush(device);
    saved214 = sst1init_hw_read32_guest(device + 0x214u);
    saved218 = sst1init_hw_read32_guest(device + 0x218u);
    sst1init_hw_call_i2(0x800FC928u, device + 0x214u,
                        sst1init_hw_read32_guest(device + 0x214u) | 0x100u);
    sst1init_hw_call_i2(0x800FC928u, device + 0x218u,
                        sst1init_hw_read32_guest(device + 0x218u) & 0xFFBFFFFFu);
    sst1init_hw_80113388_flush(device);
    if (sst1init_hw_80113388_probe(frame, 5u) == 0u) {
        gdl_guest_frame_release();
        return 0u;
    }

    sst1init_hw_80113388_flush(device);
    context = GVAR(uint32_t, 0x8021D3F0u);
    node = GVAR(uint32_t, context + 0xCCu);
    while (node != 0u) {
        if (GVAR(uint32_t, node + 0x00u) == key0 &&
            GVAR(uint32_t, node + 0x04u) == key1 &&
            GVAR(uint32_t, node + 0x08u) == key2 &&
            GVAR(uint32_t, node + 0x0Cu) == stack_key) {
            result = sst1init_hw_call_i2(0x801119B0u, device,
                                         GVAR(uint32_t, node + 0x10u));
            if (result == 1u) {
                result = 1u;
                break;
            }
        }
        node = GVAR(uint32_t, node + 0x14u);
    }

    if (sst1init_hw_80113388_probe(frame, 3u) == 0u) {
        gdl_guest_frame_release();
        return 0u;
    }
    sst1init_hw_80113388_flush(device);
    sst1init_hw_call_i2(0x800FC928u, device + 0x214u, saved214);
    sst1init_hw_call_i2(0x800FC928u, device + 0x218u, saved218);
    sst1init_hw_80113388_flush(device);
    gdl_guest_frame_release();
    return result;
}

/* 0x80113940: configure one device descriptor and clear two status bits. */
static uint32_t sst1init_hw_80113940_probe(gaddr device, uint32_t selector)
{
    return sst1init_hw_call_i2(0x801148D0u, device, selector);
}

static void sst1init_hw_80113940_flush(gaddr device)
{
    gdl_guest_regs regs = { 0 };
    regs.a[0] = device;
    gdl_guest_call(0x800FC008u, &regs);
}

static void sst1init_hw_80113940_delay(uint32_t milliseconds)
{
    gdl_guest_regs regs = { 0 };
    regs.a[0] = milliseconds;
    gdl_guest_call(0x80010F40u, &regs);
}

uint32_t sst1init_hw_80113940(gaddr device, gaddr descriptor)
{
    GDL_SAVED_OWN(0x40000000u); /* raw SW/LW: fp (saved_width_own.py) */
    (void)gdl_guest_frame(0x20u);

    uint32_t value = sst1init_hw_read32_guest(device + 0x210u);
    sst1init_hw_call_i2(0x800FC928u, device + 0x210u, value | 6u);
    sst1init_hw_80113940_flush(device);
    if (sst1init_hw_80113940_probe(device, 1u) == 0u) {
        gdl_guest_frame_release();
        return 0u;
    }

    sst1init_hw_call_i3(0x801118ECu, device, 0u, 0x6Cu);
    value = GVAR(uint32_t, descriptor + 4u);
    sst1init_hw_call_i3(0x801118ECu, device, 2u, value);
    sst1init_hw_call_i3(0x801118ECu, device, 0u, 0x6Du);
    value = (GVAR(uint32_t, descriptor + 8u) << 6) |
            GVAR(uint32_t, descriptor + 12u);
    sst1init_hw_call_i3(0x801118ECu, device, 2u, value);
    sst1init_hw_call_i3(0x801118ECu, device, 0u, 0x6Eu);
    value = (GVAR(uint32_t, descriptor + 16u) << 4) |
            GVAR(uint32_t, descriptor + 20u);
    sst1init_hw_call_i3(0x801118ECu, device, 2u, value);
    sst1init_hw_call_i3(0x801118ECu, device, 0u, 6u);
    value = sst1init_hw_call_i2(0x80111800u, device, 2u);
    sst1init_hw_call_i3(0x801118ECu, device, 2u, value | 0xBu);
    sst1init_hw_80113940_flush(device);

    if (sst1init_hw_80113940_probe(device, 0u) == 0u) {
        gdl_guest_frame_release();
        return 0u;
    }

    sst1init_hw_80113940_delay(1000u);
    value = sst1init_hw_read32_guest(device + 0x210u);
    sst1init_hw_call_i2(0x800FC928u, device + 0x210u, value & ~4u);
    sst1init_hw_80113940_flush(device);
    value = sst1init_hw_read32_guest(device + 0x210u);
    sst1init_hw_call_i2(0x800FC928u, device + 0x210u, value & ~2u);
    sst1init_hw_80113940_flush(device);
    gdl_guest_frame_release();
    return 1u;
}

/* 0x80113B90: configure the device after the saved readiness probe. */
static uint32_t sst1init_hw_80113b90_probe(gaddr frame, uint32_t key,
                                            uint32_t global0, uint32_t global1,
                                            uint32_t global2, uint32_t global3)
{
    gdl_guest_regs regs = { 0 };
    GPTR(uint32_t, frame + 0x18u)[0] = key;
    regs.a[0] = global0;
    regs.a[1] = global1;
    regs.a[2] = global2;
    regs.a[3] = global3;
    regs.stack[0] = frame + 0x18u;
    regs.stack_words = 1u;
    gdl_guest_call(0x800FB3E4u, &regs);
    return regs.v0;
}

static void sst1init_hw_80113b90_flush(gaddr device)
{
    gdl_guest_regs regs = { 0 };
    regs.a[0] = device;
    gdl_guest_call(0x800FC008u, &regs);
}

static void sst1init_hw_80113b90_delay(uint32_t milliseconds)
{
    gdl_guest_regs regs = { 0 };
    regs.a[0] = milliseconds;
    gdl_guest_call(0x80010F40u, &regs);
}

uint32_t sst1init_hw_80113b90(gaddr device, gaddr descriptor)
{
    GDL_SAVED_OWN(0x40000000u); /* raw SW/LW: fp (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(0x38u);
    uint32_t saved214;
    uint32_t saved218;
    uint32_t value;
    uint32_t status;
    uint32_t probe0;
    uint32_t probe1;
    uint32_t probe2;
    uint32_t probe3;

    value = sst1init_hw_read32_guest(device + 0x210u);
    sst1init_hw_call_i2(0x800FC928u, device + 0x210u, value | 6u);
    sst1init_hw_80113b90_delay(10u);
    sst1init_hw_80113b90_flush(device);
    saved214 = sst1init_hw_read32_guest(device + 0x214u);
    saved218 = sst1init_hw_read32_guest(device + 0x218u);
    value = sst1init_hw_read32_guest(device + 0x214u);
    sst1init_hw_call_i2(0x800FC928u, device + 0x214u, value | 0x100u);
    value = sst1init_hw_read32_guest(device + 0x218u);
    sst1init_hw_call_i2(0x800FC928u, device + 0x218u, value & 0xFFBFFFFFu);
    sst1init_hw_80113b90_delay(10u);
    sst1init_hw_80113b90_flush(device);

    probe0 = GVAR(uint32_t, 0x80150900u);
    probe1 = GVAR(uint32_t, 0x80150904u);
    probe2 = GVAR(uint32_t, 0x80150908u);
    probe3 = GVAR(uint32_t, 0x8021D40Cu);
    if (sst1init_hw_80113b90_probe(frame, 5u, probe0, probe1, probe2, probe3) == 0u) {
        gdl_guest_frame_release();
        return 0u;
    }
    sst1init_hw_80113b90_delay(10u);
    sst1init_hw_80113b90_flush(device);
    sst1init_hw_call_i3(0x801118ECu, device, 7u, 0x0Eu);
    status = sst1init_hw_call_i2(0x80111800u, device, 5u);
    sst1init_hw_call_i3(0x801118ECu, device, 4u, 10u);
    value = GVAR(uint32_t, descriptor + 4u);
    sst1init_hw_call_i3(0x801118ECu, device, 5u, value);
    value = (GVAR(uint32_t, descriptor + 8u) << 5) |
            GVAR(uint32_t, descriptor + 12u);
    sst1init_hw_call_i3(0x801118ECu, device, 5u, value);
    sst1init_hw_call_i3(0x801118ECu, device, 4u, 0x0Eu);
    sst1init_hw_call_i3(0x801118ECu, device, 5u, status & ~0x10u);
    sst1init_hw_80113b90_delay(10u);
    sst1init_hw_80113b90_flush(device);

    if (sst1init_hw_80113b90_probe(frame, 3u,
            GVAR(uint32_t, 0x80150900u), GVAR(uint32_t, 0x80150904u),
            GVAR(uint32_t, 0x80150908u), GVAR(uint32_t, 0x8021D40Cu)) == 0u) {
        gdl_guest_frame_release();
        return 0u;
    }
    sst1init_hw_80113b90_delay(10u);
    sst1init_hw_80113b90_flush(device);
    sst1init_hw_call_i2(0x800FC928u, device + 0x214u, saved214);
    sst1init_hw_call_i2(0x800FC928u, device + 0x218u, saved218);
    sst1init_hw_80113b90_delay(10u);
    sst1init_hw_80113b90_flush(device);
    sst1init_hw_80113b90_delay(1000u);
    value = sst1init_hw_read32_guest(device + 0x210u);
    sst1init_hw_call_i2(0x800FC928u, device + 0x210u, value & ~4u);
    sst1init_hw_80113b90_delay(100u);
    sst1init_hw_80113b90_flush(device);
    value = sst1init_hw_read32_guest(device + 0x210u);
    sst1init_hw_call_i2(0x800FC928u, device + 0x210u, value & ~2u);
    sst1init_hw_80113b90_delay(100u);
    sst1init_hw_80113b90_flush(device);
    gdl_guest_frame_release();
    return 1u;
}

/* 0x801142EC: probe the device, select a bitfield, and report the second probe. */
static uint64_t sst1init_hw_801142ec_probe(gaddr device, uint32_t selector)
{
    gdl_guest_regs regs = { 0 };
    regs.a[0] = device;
    regs.a[1] = selector;
    gdl_guest_call(0x801148D0u, &regs);
    return regs.v0;
}

static uint64_t sst1init_hw_801142ec_read(gaddr device, uint32_t selector)
{
    gdl_guest_regs regs = { 0 };
    regs.a[0] = device;
    regs.a[1] = selector;
    gdl_guest_call(0x80111800u, &regs);
    return regs.v0;
}

static void sst1init_hw_801142ec_write(gaddr device, uint32_t selector,
                                        uint64_t value)
{
    gdl_guest_regs regs = { 0 };
    regs.a[0] = device;
    regs.a[1] = selector;
    regs.a[2] = value;
    gdl_guest_call(0x801118ECu, &regs);
}

uint32_t sst1init_hw_801142ec(gaddr device, uint32_t mode)
{
    GDL_SAVED_OWN(0x40000000u); /* raw SW/LW: fp (saved_width_own.py) */
    if (sst1init_hw_801142ec_probe(device, 1u) == 0u) return 0u;

    sst1init_hw_801142ec_write(device, 0u, 1u);
    uint64_t value = sst1init_hw_801142ec_read(device, 2u);
    value = (value & UINT64_C(0xFFFFFFFFFFFFFF0F)) |
            (mode == 0u ? UINT64_C(0x52) : UINT64_C(0x32));
    sst1init_hw_801142ec_write(device, 2u, value);

    return sst1init_hw_801142ec_probe(device, 0u) != 0u ? 1u : 0u;
}

/* 0x8011440C: probe the device and restore its two control registers on success. */
static uint32_t sst1init_hw_8011440c_probe(gaddr frame, uint32_t key,
                                           uint32_t global0, uint32_t global1,
                                           uint32_t global2, uint32_t global3)
{
    gdl_guest_regs regs = { 0 };
    GPTR(uint32_t, frame + 0x18u)[0] = key;
    regs.a[0] = global0;
    regs.a[1] = global1;
    regs.a[2] = global2;
    regs.a[3] = global3;
    regs.stack[0] = frame + 0x18u;
    regs.stack_words = 1u;
    gdl_guest_call(0x800FB3E4u, &regs);
    return regs.v0;
}

static void sst1init_hw_8011440c_flush(gaddr device)
{
    gdl_guest_regs regs = { 0 };
    regs.a[0] = device;
    gdl_guest_call(0x800FC008u, &regs);
}

uint32_t sst1init_hw_8011440c(gaddr device, uint32_t mode)
{
    GDL_SAVED_OWN(0x40000000u); /* raw SW/LW: fp (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(0x30u);
    uint32_t saved214;
    uint32_t saved218;
    uint32_t value;
    uint32_t probe0, probe1, probe2, probe3;
    uint32_t final0, final1, final2, final3;

    sst1init_hw_8011440c_flush(device);
    saved214 = sst1init_hw_read32_guest(device + 0x214u);
    saved218 = sst1init_hw_read32_guest(device + 0x218u);
    value = sst1init_hw_read32_guest(device + 0x214u);
    sst1init_hw_call_i2(0x800FC928u, device + 0x214u, value | 0x100u);
    value = sst1init_hw_read32_guest(device + 0x218u);
    sst1init_hw_call_i2(0x800FC928u, device + 0x218u, value & 0xFFBFFFFFu);
    sst1init_hw_8011440c_flush(device);

    probe0 = GVAR(uint32_t, 0x80150900u);
    probe1 = GVAR(uint32_t, 0x80150904u);
    probe2 = GVAR(uint32_t, 0x80150908u);
    probe3 = GVAR(uint32_t, 0x8021D40Cu);
    if (sst1init_hw_8011440c_probe(frame, 5u, probe0, probe1, probe2, probe3) == 0u) {
        gdl_guest_frame_release();
        return 0u;
    }

    sst1init_hw_8011440c_flush(device);
    sst1init_hw_call_i3(0x801118ECu, device, 6u, mode == 0u ? 0x70u : 0x50u);
    sst1init_hw_8011440c_flush(device);

    final0 = GVAR(uint32_t, 0x80150900u);
    final1 = GVAR(uint32_t, 0x80150904u);
    final2 = GVAR(uint32_t, 0x80150908u);
    final3 = GVAR(uint32_t, 0x8021D40Cu);
    if (sst1init_hw_8011440c_probe(frame, 3u, final0, final1, final2, final3) == 0u) {
        gdl_guest_frame_release();
        return 0u;
    }

    sst1init_hw_8011440c_flush(device);
    sst1init_hw_call_i2(0x800FC928u, device + 0x214u, saved214);
    sst1init_hw_call_i2(0x800FC928u, device + 0x218u, saved218);
    sst1init_hw_8011440c_flush(device);
    gdl_guest_frame_release();
    return 1u;
}

/* 0x80114638: probe a device, walk its descriptor list, then restore registers. */
static void sst1init_hw_80114638_flush(gaddr device)
{
    gdl_guest_regs regs = { 0 };
    regs.a[0] = device;
    gdl_guest_call(0x800FC008u, &regs);
}

static uint32_t sst1init_hw_80114638_probe(gaddr frame, uint32_t key)
{
    gdl_guest_regs regs = { 0 };
    GVAR(uint32_t, frame + 0x18u) = key;
    regs.a[0] = GVAR(uint32_t, 0x80150900u);
    regs.a[1] = GVAR(uint32_t, 0x80150904u);
    regs.a[2] = GVAR(uint32_t, 0x80150908u);
    regs.a[3] = GVAR(uint32_t, 0x8021D40Cu);
    regs.stack[0] = frame + 0x18u;
    regs.stack_words = 1u;
    gdl_guest_call(0x800FB3E4u, &regs);
    return regs.v0;
}

uint32_t sst1init_hw_80114638(gaddr device, uint32_t key)
{
    GDL_SAVED_OWN(0x40000000u); /* raw SW/LW: fp (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(0x38u);
    uint32_t result = 0u;
    uint32_t saved214;
    uint32_t saved218;
    uint32_t context;
    uint32_t node;

    if (GVAR(uint32_t, 0x8021D3F0u) == 0u) {
        gdl_guest_frame_release();
        return 0u;
    }

    sst1init_hw_80114638_flush(device);
    saved214 = sst1init_hw_read32_guest(device + 0x214u);
    saved218 = sst1init_hw_read32_guest(device + 0x218u);
    sst1init_hw_call_i2(0x800FC928u, device + 0x214u,
                        sst1init_hw_read32_guest(device + 0x214u) | 0x100u);
    sst1init_hw_call_i2(0x800FC928u, device + 0x218u,
                        sst1init_hw_read32_guest(device + 0x218u) & 0xFFBFFFFFu);
    sst1init_hw_80114638_flush(device);

    if (sst1init_hw_80114638_probe(frame, 5u) == 0u) {
        gdl_guest_frame_release();
        return 0u;
    }

    sst1init_hw_80114638_flush(device);
    context = GVAR(uint32_t, 0x8021D3F0u);
    node = GVAR(uint32_t, context + 0xD4u);
    while (node != 0u) {
        if (GVAR(uint32_t, node + 0x00u) == key) {
            result = sst1init_hw_call_i2(0x801119B0u, device,
                                         GVAR(uint32_t, node + 0x04u));
            if (result == 1u) {
                result = 1u;
                break;
            }
        }
        node = GVAR(uint32_t, node + 0x08u);
    }

    sst1init_hw_80114638_flush(device);
    if (sst1init_hw_80114638_probe(frame, 3u) == 0u) {
        gdl_guest_frame_release();
        return 0u;
    }

    sst1init_hw_80114638_flush(device);
    sst1init_hw_call_i2(0x800FC928u, device + 0x214u, saved214);
    sst1init_hw_call_i2(0x800FC928u, device + 0x218u, saved218);
    sst1init_hw_80114638_flush(device);
    gdl_guest_frame_release();
    return result;
}

/* 0x801148D0: probe and configure one device readiness state. */
static void sst1init_hw_801148d0_flush(gaddr device)
{
    gdl_guest_regs regs = { 0 };
    regs.a[0] = device;
    gdl_guest_call(0x800FC008u, &regs);
}

static uint32_t sst1init_hw_801148d0_probe(gaddr frame, uint32_t key)
{
    gdl_guest_regs regs = { 0 };
    GVAR(uint32_t, frame + 0x18u) = key;
    regs.a[0] = GVAR(uint32_t, 0x80150900u);
    regs.a[1] = GVAR(uint32_t, 0x80150904u);
    regs.a[2] = GVAR(uint32_t, 0x80150908u);
    regs.a[3] = GVAR(uint32_t, 0x8021D40Cu);
    regs.stack[0] = frame + 0x18u;
    regs.stack_words = 1u;
    gdl_guest_call(0x800FB3E4u, &regs);
    return regs.v0;
}

uint32_t sst1init_hw_801148d0(gaddr device, uint32_t mode)
{
    GDL_SAVED_OWN(0x40000000u); /* raw SW/LW: fp (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(0x38u);
    uint32_t value;
    uint32_t first_status;
    uint32_t second_status;

    if (device == 0u) {
        gdl_guest_frame_release();
        return 0u;
    }

    sst1init_hw_801148d0_flush(device);
    if (mode == 0u) {
        sst1init_hw_call_i3(0x801118ECu, device, 0u, 1u);
        value = sst1init_hw_call_i2(0x80111800u, device, 2u);
        sst1init_hw_call_i3(0x801118ECu, device, 2u, value & ~1u);
        if (sst1init_hw_801148d0_probe(frame, 3u) == 0u) {
            gdl_guest_frame_release();
            return 0u;
        }

        sst1init_hw_801148d0_flush(device);
        value = GVAR(uint32_t, 0x8021CB7Cu);
        if (value != 0u)
            sst1init_hw_call_i2(0x800FC928u, device + 0x214u, value);
        value = GVAR(uint32_t, 0x8021CB80u);
        if (value != 0u)
            sst1init_hw_call_i2(0x800FC928u, device + 0x218u, value);
        sst1init_hw_801148d0_flush(device);
        gdl_guest_frame_release();
        return 1u;
    }

    GVAR(uint32_t, 0x8021CB7Cu) = sst1init_hw_read32_guest(device + 0x214u);
    GVAR(uint32_t, 0x8021CB80u) = sst1init_hw_read32_guest(device + 0x218u);
    value = sst1init_hw_read32_guest(device + 0x214u);
    sst1init_hw_call_i2(0x800FC928u, device + 0x214u, value | 0x100u);
    value = sst1init_hw_read32_guest(device + 0x218u);
    sst1init_hw_call_i2(0x800FC928u, device + 0x218u, value & 0xFFBFFFFFu);
    sst1init_hw_801148d0_flush(device);
    if (sst1init_hw_801148d0_probe(frame, 5u) == 0u) {
        gdl_guest_frame_release();
        return 0u;
    }

    sst1init_hw_801148d0_flush(device);
    for (uint32_t attempt = 0u; attempt < 100u; ++attempt) {
        sst1init_hw_801148d0_flush(device);
        sst1init_hw_call_i3(0x801118ECu, device, 0u, 0u);
        (void)sst1init_hw_call_i2(0x80111800u, device, 2u);
        (void)sst1init_hw_call_i2(0x80111800u, device, 2u);
        (void)sst1init_hw_call_i2(0x80111800u, device, 2u);
        (void)sst1init_hw_call_i2(0x80111800u, device, 2u);
        value = sst1init_hw_call_i2(0x80111800u, device, 2u);
        sst1init_hw_call_i3(0x801118ECu, device, 0u, 0u);
        (void)sst1init_hw_call_i2(0x80111800u, device, 2u);
        (void)sst1init_hw_call_i2(0x80111800u, device, 2u);
        (void)sst1init_hw_call_i2(0x80111800u, device, 2u);
        (void)sst1init_hw_call_i2(0x80111800u, device, 2u);
        sst1init_hw_call_i3(0x801118ECu, device, 2u, (value & 0xF0u) | 3u);

        sst1init_hw_call_i3(0x801118ECu, device, 0u, 2u);
        first_status = sst1init_hw_call_i2(0x80111800u, device, 2u);
        if (first_status != 0x84u && first_status != 0x97u)
            continue;

        sst1init_hw_call_i3(0x801118ECu, device, 0u, 3u);
        second_status = sst1init_hw_call_i2(0x80111800u, device, 2u);
        if (second_status == 9u) {
            sst1init_hw_801148d0_flush(device);
            gdl_guest_frame_release();
            return 1u;
        }
    }

    gdl_guest_frame_release();
    return 0u;
}

/* 0x80114DB8: make the variadic words contiguous for the Glide formatter. */
uint64_t glide_snprintf(uint64_t destination, uint64_t capacity, uint64_t format,
                        uint32_t first_argument)
{
    gaddr frame = gdl_guest_frame(0x18u);
    GVAR(uint32_t, frame + 0x20u) = (uint32_t)format;
    GVAR(uint32_t, frame + 0x24u) = first_argument;
    gdl_guest_regs formatter = {0};
    formatter.a64_mask = 7u;
    formatter.a64[0] = destination;
    formatter.a64[1] = capacity;
    formatter.a64[2] = format;
    formatter.a[3] = frame + 0x24u;
    gdl_guest_call(0x800FA1ACu, &formatter);
    gdl_guest_frame_release();
    return formatter.v0_64;
}

/* 0x8010C4D8: clear the Glide state record in raw call order. */
static void sst1init_hw_8010c4d8_write32(gaddr frame, uint32_t offset, uint32_t value)
{
    gdl_guest_regs regs = { 0 };
    /* The raw body reloads its object local at fp+0x14 before each store. */
    regs.a[0] = GPTR(uint32_t, frame + 0x14u)[0] + offset;
    regs.a[1] = value;
    gdl_guest_call(0x800FC928u, &regs);
}

static void sst1init_hw_8010c4d8_finish(gaddr frame)
{
    gdl_guest_regs regs = { 0 };
    /* The raw epilogue path reloads the original home slot at fp+0x20. */
    regs.a[0] = GPTR(uint32_t, frame + 0x20u)[0];
    gdl_guest_call(0x800FB934u, &regs);
}

void sst1init_hw_8010c4d8(gaddr object)
{
    GDL_SAVED_OWN(0x40000000u); /* raw SW/LW: fp (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(0x20u);
    /* Match sw a0,0x20(fp); lw v0,0x20(fp); sw v0,0x14(fp). */
    GPTR(uint32_t, frame + 0x20u)[0] = object;
    GPTR(uint32_t, frame + 0x14u)[0] = GPTR(uint32_t, frame + 0x20u)[0];
    static const struct { uint32_t offset; uint32_t value; } prefix[] = {
        { 0x008u, 0u },
        { 0x00Cu, 0u },
        { 0x010u, 0u },
        { 0x014u, 0u },
        { 0x018u, 0u },
        { 0x01Cu, 0u },
        { 0x020u, 0u },
        { 0x024u, 0u },
        { 0x028u, 0u },
        { 0x02Cu, 0u },
        { 0x030u, 0u },
        { 0x034u, 0u },
        { 0x038u, 0u },
        { 0x03Cu, 0u },
        { 0x040u, 0u },
        { 0x044u, 0u },
        { 0x048u, 0u },
        { 0x04Cu, 0u },
        { 0x050u, 0u },
        { 0x054u, 0u },
        { 0x058u, 0u },
        { 0x05Cu, 0u },
        { 0x060u, 0u },
        { 0x064u, 0u },
        { 0x068u, 0u },
        { 0x06Cu, 0u },
        { 0x070u, 0u },
        { 0x074u, 0u },
        { 0x078u, 0u },
        { 0x07Cu, 0u },
        { 0x104u, 0u },
        { 0x108u, 0u },
        { 0x10Cu, 0u },
        { 0x110u, 0u },
        { 0x114u, 0u },
        { 0x118u, 0u },
        { 0x11Cu, 0u },
        { 0x12Cu, 0u },
        { 0x130u, 0u },
        { 0x134u, 0u },
        { 0x138u, 0u },
        { 0x140u, 0u },
        { 0x144u, 0u },
        { 0x148u, 0u },
        { 0x260u, 0u },
        { 0x264u, 0u },
        { 0x268u, 0u },
        { 0x26Cu, 0u },
        { 0x270u, 0u },
        { 0x274u, 0u },
        { 0x278u, 0u },
        { 0x27Cu, 0u },
        { 0x280u, 0u },
        { 0x284u, 0u },
        { 0x288u, 0u },
        { 0x28Cu, 0u },
        { 0x290u, 0u },
        { 0x294u, 0u },
        { 0x298u, 0u },
        { 0x29Cu, 0u },
    };
    static const struct { uint32_t offset; uint32_t value; } suffix[] = {
        { 0x2C0u, 0u },
        { 0x2C4u, 0u },
        { 0x2C8u, 0u },
        { 0x2CCu, 0u },
        { 0x2D0u, 0u },
        { 0x2D4u, 0u },
        { 0x2D8u, 0u },
        { 0x2E0u, 0u },
        { 0x2E4u, 0u },
        { 0x2E8u, 0u },
        { 0x2ECu, 0u },
        { 0x2F0u, 0u },
        { 0x2F8u, 0u },
        { 0x300u, 0u },
        { 0x304u, 0u },
        { 0x308u, 0u },
        { 0x30Cu, 0u },
        { 0x310u, 0u },
        { 0x314u, 0u },
        { 0x318u, 0u },
    };

    for (uint32_t i = 0u; i < sizeof prefix / sizeof prefix[0]; ++i)
        sst1init_hw_8010c4d8_write32(frame, prefix[i].offset, prefix[i].value);

    sst1init_hw_8010c4d8_write32(frame, 0x120u, 3u);
    GPTR(uint32_t, frame + 0x10u)[0] = 0u;
    while (GPTR(uint32_t, frame + 0x10u)[0] < 0x20u) {
        uint32_t i = GPTR(uint32_t, frame + 0x10u)[0];
        sst1init_hw_8010c4d8_write32(frame, 0x160u + i * 4u, 0u);
        GPTR(uint32_t, frame + 0x10u)[0] = GPTR(uint32_t, frame + 0x10u)[0] + 1u;
    }

    for (uint32_t i = 0u; i < sizeof suffix / sizeof suffix[0]; ++i)
        sst1init_hw_8010c4d8_write32(frame, suffix[i].offset, suffix[i].value);

    GPTR(uint32_t, frame + 0x10u)[0] = 0u;
    while (GPTR(uint32_t, frame + 0x10u)[0] < 0x0Cu) {
        uint32_t i = GPTR(uint32_t, frame + 0x10u)[0];
        sst1init_hw_8010c4d8_write32(frame, 0x324u + i * 4u, 0u);
        GPTR(uint32_t, frame + 0x10u)[0] = GPTR(uint32_t, frame + 0x10u)[0] + 1u;
    }
    GPTR(uint32_t, frame + 0x10u)[0] = 0u;
    while (GPTR(uint32_t, frame + 0x10u)[0] < 0x0Cu) {
        uint32_t i = GPTR(uint32_t, frame + 0x10u)[0];
        sst1init_hw_8010c4d8_write32(frame, 0x354u + i * 4u, 0u);
        GPTR(uint32_t, frame + 0x10u)[0] = GPTR(uint32_t, frame + 0x10u)[0] + 1u;
    }

    sst1init_hw_8010c4d8_finish(frame);
    gdl_guest_frame_release();
}

/* 0x8010F390: configure one device register mode. */
static uint64_t sst1init_hw_8010f390_read_word(gaddr address)
{
    gdl_guest_regs regs = { 0 };
    regs.a[0] = address;
    gdl_guest_call(0x800FCAC0u, &regs);

    /* Raw 800FCAC0 loads with LW; its 64-bit v0 is the sign-extended word. */
    return (uint64_t)(int64_t)(int32_t)regs.v0;
}

static void sst1init_hw_8010f390_write_word(gaddr address, uint64_t value)
{
    gdl_guest_regs regs = { 0 };
    regs.a[0] = address;
    /* Raw 800FC928 stores a1 with SW; the bridge sign-extends this word. */
    regs.a[1] = (uint32_t)value;
    gdl_guest_call(0x800FC928u, &regs);
}

static void sst1init_hw_8010f390_flush(gaddr device)
{
    gdl_guest_regs regs = { 0 };
    regs.a[0] = device;
    gdl_guest_call(0x800FC0C4u, &regs);
}

/* 0x8010F390: apply the selected device register mode. */
uint64_t sst1init_hw_8010f390(gaddr device, uint32_t mode, uint32_t submode)
{
    GDL_SAVED_OWN(0x40000000u); /* raw SW/LW: fp (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(0x28u);
    uint64_t result = 0u;

    /* Match the original argument home slots and the three live locals. */
    GPTR(uint32_t, frame + 0x28u)[0] = device;
    GPTR(uint32_t, frame + 0x2Cu)[0] = mode;
    GPTR(uint32_t, frame + 0x30u)[0] = submode;
    GPTR(uint32_t, frame + 0x10u)[0] = GPTR(uint32_t, frame + 0x28u)[0];
    GPTR(uint32_t, frame + 0x14u)[0] = GPTR(uint32_t, frame + 0x2Cu)[0];
    GPTR(uint32_t, frame + 0x18u)[0] = GPTR(uint32_t, frame + 0x30u)[0];

    if (GPTR(uint32_t, frame + 0x10u)[0] == 0u)
        goto done;
    if (sst1init_hw_8010d18c(GPTR(uint32_t, frame + 0x28u)[0]) == 0u)
        goto done;

    uint32_t local_mode = GPTR(uint32_t, frame + 0x14u)[0];
    uint32_t local_submode = GPTR(uint32_t, frame + 0x18u)[0];
    uint64_t set_bits;
    if (local_mode == 2u && local_submode == 0u)
        set_bits = 0u;
    else if (local_mode == 2u && local_submode == 1u)
        set_bits = 0u;
    else if (local_mode == 3u && local_submode == 0u)
        set_bits = 0x200u;
    else if (local_mode == 3u && local_submode == 1u)
        set_bits = 0x400u;
    else
        goto done;

    gaddr read_address = GPTR(uint32_t, frame + 0x10u)[0] + 0x244u;
    uint64_t value = sst1init_hw_8010f390_read_word(read_address);
    value &= UINT64_C(0xFFFFFFFFFFFFF9FF);
    value |= set_bits;

    /* Raw F434 reloads the local device after FCAC0 returns. */
    gaddr write_address = GPTR(uint32_t, frame + 0x10u)[0] + 0x244u;
    sst1init_hw_8010f390_write_word(write_address, value);

    /* Raw F588 reloads the original home argument after FC928 returns. */
    sst1init_hw_8010f390_flush(GPTR(uint32_t, frame + 0x28u)[0]);
    result = 1u;

done:
    gdl_guest_frame_release();
    return result;
}

/* 0x80110874: select format-dependent filter modes and commit them to the board. */
uint32_t sst1init_hw_80110874(gaddr device_arg)
{
    GDL_SAVED_OWN(0x40000000u); /* raw SW/LW: fp (saved_width_own.py) */
    const gaddr frame = gdl_guest_frame(0x30u);
    const uint32_t entry_fp = (uint32_t)gdl_guest_gpr_read64(30u);
    const uint32_t entry_ra = (uint32_t)gdl_guest_gpr_read64(31u);
    const uint32_t device = (uint32_t)device_arg;
    const uint64_t signed_device = sst1init_hw_sx32_call_at(device);
    gaddr info;
    uint32_t format;
    uint32_t version;
    uint32_t alpha;
    uint32_t red;
    uint32_t green;
    uint32_t blue;
    uint64_t call_r2;
    uint64_t args[4] = { 0u, 0u, 0u, 0u };
    uint64_t result;

    /* Match the raw 0x30-byte prologue and its O32 a0 home word. */
    GVAR(uint32_t, frame + 0x2Cu) = entry_ra;
    GVAR(uint32_t, frame + 0x28u) = entry_fp;
    GVAR(uint32_t, frame + 0x30u) = device;
    GVAR(uint32_t, frame + 0x20u) = GVAR(uint32_t, frame + 0x30u);
    info = GVAR(gaddr, 0x8021D404u);
    format = GVAR(uint32_t, info + 0x28u);
    version = GVAR(uint32_t, info + 0x64u);

    if (format == 3u) {
        alpha = version < 0x51u ? 5u : 4u;
        red = version < 0x51u ? 7u : 6u;
        green = version < 0x51u ? 8u : 7u;
        blue = version < 0x51u ? 8u : 7u;
    } else if (format == 0x13u) {
        alpha = 4u;
        red = 5u;
        green = 6u;
        blue = 7u;
    } else {
        const uint32_t texture_limit = GVAR(uint32_t, info + 0x7Cu);
        const uint32_t output_count = GVAR(uint32_t, info + 0x90u);

        alpha = texture_limit < 5000u ? 3u : 4u;
        if (output_count < 3u) {
            blue = 6u;
        } else {
            args[0] = signed_device;
            args[1] = sst1init_hw_sx32_call_at(2u);
            args[2] = sst1init_hw_sx32_call_at(0xBu);
            args[3] = gdl_guest_gpr_read64(7u);
            result = sst1init_hw_glide_call_state_at(
                0x800FDE14u, args, 7u, 0u, 0u, 0u, 0u,
                0u, 0u, 0u, 0x801109FCu, frame);
            blue = (uint32_t)result == 1u ? 7u : 6u;
        }
        GVAR(uint32_t, frame + 0x18u) = blue;

        if (output_count < 2u) {
            green = 6u;
        } else {
            args[0] = signed_device;
            args[1] = sst1init_hw_sx32_call_at(1u);
            args[2] = sst1init_hw_sx32_call_at(0xBu);
            args[3] = gdl_guest_gpr_read64(7u);
            result = sst1init_hw_glide_call_state_at(
                0x800FDE14u, args, 7u, 0u, 0u, 0u, 0u,
                0u, 0u, 0u, 0x80110A5Cu, frame);
            green = (uint32_t)result == 1u ? 7u : 6u;
        }
        GVAR(uint32_t, frame + 0x14u) = green;

        /* The raw branch has v0 equal to the selected green mode at 10A94. */
        GVAR(uint32_t, frame + 0x1Cu) = alpha;
        GVAR(uint32_t, frame + 0x14u) = green;
        GVAR(uint32_t, frame + 0x18u) = blue;
        args[0] = signed_device;
        args[1] = 0u;
        args[2] = 0u;
        args[3] = gdl_guest_gpr_read64(7u);
        result = sst1init_hw_glide_call_state_at(
            0x800FC438u, args, 1u, 0u, 0u, 0u,
            sst1init_hw_sx32_call_at(green), 0u, 0u, 0u,
            0x80110A9Cu, frame);
        if ((uint32_t)result == 0u) {
            gdl_guest_frame_release();
            return 0u;
        }

        /* FC438 returned one, so raw v0 enters the mode-zero FDE14 call as one. */
        args[0] = signed_device;
        args[1] = 0u;
        args[2] = sst1init_hw_sx32_call_at(9u);
        args[3] = gdl_guest_gpr_read64(7u);
        result = sst1init_hw_glide_call_state_at(
            0x800FDE14u, args, 7u, 0u, 0u, 0u, 1u,
            0u, 0u, 0u, 0x80110AD4u, frame);
        red = (uint32_t)result == 1u ? 7u : 6u;
        GVAR(uint32_t, frame + 0x10u) = red;

        args[0] = signed_device;
        args[1] = 0u;
        args[2] = 0u;
        args[3] = gdl_guest_gpr_read64(7u);
        result = sst1init_hw_glide_call_state_at(
            0x800FC438u, args, 1u, 0u, 0u, 0u,
            sst1init_hw_sx32_call_at(red), 0u, 0u, 0u,
            0x80110B04u, frame);
        if ((uint32_t)result == 0u) {
            gdl_guest_frame_release();
            return 0u;
        }

        if (version < 0x55u) {
            alpha += 1u;
            red += 1u;
            green += 1u;
            blue += 1u;
            GVAR(uint32_t, frame + 0x1Cu) = alpha;
            GVAR(uint32_t, frame + 0x10u) = red;
            GVAR(uint32_t, frame + 0x14u) = green;
            GVAR(uint32_t, frame + 0x18u) = blue;
            call_r2 = sst1init_hw_sx32_call_at(blue - 1u);
        } else {
            call_r2 = 0u;
        }
    }

    GVAR(uint32_t, frame + 0x1Cu) = alpha;
    GVAR(uint32_t, frame + 0x10u) = red;
    GVAR(uint32_t, frame + 0x14u) = green;
    GVAR(uint32_t, frame + 0x18u) = blue;

    const uint64_t register_address =
        sst1init_hw_sx32_call_at(device + 0x21Cu);
    args[0] = register_address;
    args[1] = 0u;
    args[2] = 0u;
    args[3] = gdl_guest_gpr_read64(7u);
    const uint64_t register_value = sst1init_hw_glide_call_state_at(
        0x800FCAC0u, args, 1u, 0u, 0u, 0u, register_address,
        0u, 0u, 0u, 0x80110BE8u, frame);
    const uint64_t programmed_value =
        (register_value & UINT64_C(0xFFFFFFFFFFFE1FFF)) |
        ((uint64_t)alpha << 13);

    args[0] = register_address;
    args[1] = programmed_value;
    args[2] = 0u;
    args[3] = gdl_guest_gpr_read64(7u);
    call_r2 = sst1init_hw_glide_call_state_at(
        0x800FC928u, args, 3u, 0u, 0u, 0u, programmed_value,
        0u, 0u, 0u, 0x80110C18u, frame);

    args[0] = signed_device;
    args[1] = 0u;
    args[2] = 0u;
    args[3] = gdl_guest_gpr_read64(7u);
    (void)sst1init_hw_glide_call_state_at(
        0x800FC008u, args, 1u, 0u, 0u, 0u, call_r2,
        0u, 0u, 0u, 0x80110C24u, frame);

    GVAR(uint32_t, info + 0xACu) =
        (GVAR(uint32_t, info + 0xACu) & 0xFFFF0FFFu) | (red << 12);
    GVAR(uint32_t, info + 0xB0u) =
        (GVAR(uint32_t, info + 0xB0u) & 0xFFFF0FFFu) | (green << 12);
    GVAR(uint32_t, info + 0xB4u) =
        (GVAR(uint32_t, info + 0xB4u) & 0xFFFF0FFFu) | (blue << 12);

    args[0] = signed_device;
    args[1] = 0u;
    args[2] = 0u;
    args[3] = gdl_guest_gpr_read64(7u);
    result = sst1init_hw_glide_call_state_at(
        0x800FC438u, args, 1u, 0u, 0u, 0u,
        sst1init_hw_sx32_call_at(blue << 12), 0u, 0u, 0u,
        0x80110CC0u, frame);

    gdl_guest_frame_release();
    return (uint32_t)result != 0u ? 1u : 0u;
}

static void sst1init_hw_8010f5b8_post_enable(gaddr device)
{
    gdl_guest_regs regs = { 0 };
    regs.a[0] = device;
    regs.a[1] = 1u;
    gdl_guest_call(0x800FC2D0u, &regs);
}

uint64_t sst1init_hw_8010f5b8(gaddr device, uint32_t command)
{
    GDL_SAVED_OWN(0x40000000u); /* raw SW/LW: fp (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(0x20u);
    uint64_t result = 0u;

    GPTR(uint32_t, frame + 0x20u)[0] = device;
    GPTR(uint32_t, frame + 0x24u)[0] = command;
    GPTR(uint32_t, frame + 0x10u)[0] = GPTR(uint32_t, frame + 0x20u)[0];
    if (GPTR(uint32_t, frame + 0x10u)[0] == 0u)
        goto done;
    if (sst1init_hw_8010d18c(GPTR(uint32_t, frame + 0x20u)[0]) == 0u)
        goto done;

    uint64_t value = sst1init_hw_8010f390_read_word(
        GPTR(uint32_t, frame + 0x10u)[0] + 0x214u);
    value &= UINT64_C(0xFFFFFFFFFFFE5FFF);
    value |= UINT64_C(0x1000);
    gaddr write_address = GPTR(uint32_t, frame + 0x10u)[0] + 0x214u;
    sst1init_hw_8010f390_write_word(write_address, value);
    sst1init_hw_8010f390_flush(GPTR(uint32_t, frame + 0x20u)[0]);

    value = sst1init_hw_8010f390_read_word(
        GPTR(uint32_t, frame + 0x10u)[0] + 0x244u);
    value &= UINT64_C(0xFFFFFFFFFFFFE7FF);
    write_address = GPTR(uint32_t, frame + 0x10u)[0] + 0x244u;
    sst1init_hw_8010f390_write_word(write_address, value);
    sst1init_hw_8010f390_flush(GPTR(uint32_t, frame + 0x20u)[0]);

    if (GPTR(uint32_t, frame + 0x24u)[0] == 1u)
        sst1init_hw_8010f5b8_post_enable(GPTR(uint32_t, frame + 0x20u)[0]);
    result = 1u;

done:
    gdl_guest_frame_release();
    return result;
}

#include "gdl_fp.h"

/* 0x80113F54: scan the configured mode list and restore the device. */
static uint32_t sst1init_hw_80113f54_invalid_result(uint32_t sign)
{
    /* TRUNC.W.S returns 0x7fffffff when invalid; the positive arm then ORs in bit 31. */
    return sign != 0u ? 0x7FFFFFFFu : 0xFFFFFFFFu;
}

static uint32_t sst1init_hw_80113f54_trunc_u32(uint32_t bits)
{
    uint32_t sign = bits >> 31;
    uint32_t exponent = (bits >> 23) & 0xFFu;
    uint32_t fraction = bits & 0x7FFFFFu;
    if (exponent == 0xFFu) {
        /* C.LE.S is the first invalid operation for either quiet or signaling NaN. */
        if (fraction != 0u) {
            gdl_guest_fp_raise(GDL_FP_INVALID, 0x8011410Cu);
            /* Unordered C.LE.S is false, so a masked conversion follows the low arm. */
            gdl_guest_fp_raise(GDL_FP_INVALID, 0x80114118u);
            return 0x7FFFFFFFu;
        }
        /* Positive infinity converts after subtracting 2^31; negative infinity converts directly. */
        gdl_guest_fp_raise(GDL_FP_INVALID, sign != 0u ? 0x80114118u : 0x80114130u);
        return sst1init_hw_80113f54_invalid_result(sign);
    }
    int32_t unbiased = (int32_t)exponent - 127;
    if (unbiased < 0) return 0u;
    /* TRUNC.W.S receives x directly below 2^31 and x-2^31 otherwise. */
    if ((sign != 0u && (unbiased > 31 || (unbiased == 31 && fraction != 0u))) ||
        (sign == 0u && unbiased >= 32)) {
        gdl_guest_fp_raise(GDL_FP_INVALID, sign ? 0x80114118u : 0x80114130u);
        return sst1init_hw_80113f54_invalid_result(sign);
    }
    uint32_t significand = 0x800000u | fraction;
    if (unbiased >= 31) {
        if (sign != 0u) return 0x80000000u;
        return significand << 8;
    }
    uint32_t magnitude = unbiased >= 23
        ? significand << (uint32_t)(unbiased - 23)
        : significand >> (uint32_t)(23 - unbiased);
    return sign != 0u ? 0u - magnitude : magnitude;
}

static uint32_t sst1init_hw_80113f54_probe(gaddr frame, uint32_t key,
                                            uint32_t global0, uint32_t global1,
                                            uint32_t global2, uint32_t global3)
{
    gdl_guest_regs regs = { 0 };
    GPTR(uint32_t, frame + 0x18u)[0] = key;
    regs.a[0] = global0;
    regs.a[1] = global1;
    regs.a[2] = global2;
    regs.a[3] = global3;
    regs.stack[0] = frame + 0x18u;
    regs.stack_words = 1u;
    gdl_guest_call(0x800FB3E4u, &regs);
    return regs.v0;
}

static void sst1init_hw_80113f54_flush(gaddr device)
{
    gdl_guest_regs regs = { 0 };
    regs.a[0] = device;
    gdl_guest_call(0x800FC008u, &regs);
}

static void sst1init_hw_80113f54_delay(uint32_t milliseconds)
{
    gdl_guest_regs regs = { 0 };
    regs.a[0] = milliseconds;
    gdl_guest_call(0x80010F40u, &regs);
}

uint32_t sst1init_hw_80113f54(gaddr device, gaddr mode_pointer)
{
    GDL_SAVED_OWN(0x40000000u); /* raw SW/LW: fp (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(0x38u);
    uint32_t saved214;
    uint32_t saved218;
    uint32_t value;
    uint32_t result = 0u;
    uint32_t probe0;
    uint32_t probe1;
    uint32_t probe2;
    uint32_t probe3;

    if (GVAR(uint32_t, 0x8021D3F0u) == 0u) {
        gdl_guest_frame_release();
        return 0u;
    }
    value = sst1init_hw_read32_guest(device + 0x210u);
    sst1init_hw_call_i2(0x800FC928u, device + 0x210u, value | 6u);
    sst1init_hw_80113f54_flush(device);
    saved214 = sst1init_hw_read32_guest(device + 0x214u);
    saved218 = sst1init_hw_read32_guest(device + 0x218u);
    value = sst1init_hw_read32_guest(device + 0x214u);
    sst1init_hw_call_i2(0x800FC928u, device + 0x214u, value | 0x100u);
    value = sst1init_hw_read32_guest(device + 0x218u);
    sst1init_hw_call_i2(0x800FC928u, device + 0x218u, value & 0xFFBFFFFFu);
    sst1init_hw_80113f54_flush(device);

    probe0 = GVAR(uint32_t, 0x80150900u);
    probe1 = GVAR(uint32_t, 0x80150904u);
    probe2 = GVAR(uint32_t, 0x80150908u);
    probe3 = GVAR(uint32_t, 0x8021D40Cu);
    if (sst1init_hw_80113f54_probe(frame, 5u, probe0, probe1, probe2, probe3) == 0u) {
        gdl_guest_frame_release();
        return 0u;
    }
    sst1init_hw_80113f54_flush(device);

    uint32_t state = GVAR(uint32_t, 0x8021D3F0u);
    uint32_t node = GVAR(uint32_t, state + 0xD0u);
    while (node != 0u) {
        uint32_t mode = sst1init_hw_80113f54_trunc_u32(GVAR(uint32_t, mode_pointer));
        if (GVAR(uint32_t, node) == mode) {
            result = sst1init_hw_call_i2(0x801119B0u, device,
                                         GVAR(uint32_t, node + 4u));
            if (result == 1u) break;
        }
        node = GVAR(uint32_t, node + 8u);
    }

    probe0 = GVAR(uint32_t, 0x80150900u);
    probe1 = GVAR(uint32_t, 0x80150904u);
    probe2 = GVAR(uint32_t, 0x80150908u);
    probe3 = GVAR(uint32_t, 0x8021D40Cu);
    if (sst1init_hw_80113f54_probe(frame, 3u, probe0, probe1, probe2, probe3) == 0u)
        result = 0u;
    else {
        sst1init_hw_80113f54_flush(device);
        sst1init_hw_call_i2(0x800FC928u, device + 0x214u, saved214);
        sst1init_hw_call_i2(0x800FC928u, device + 0x218u, saved218);
        sst1init_hw_80113f54_flush(device);
        if (result == 1u) sst1init_hw_80113f54_delay(1000u);
        value = sst1init_hw_read32_guest(device + 0x210u);
        sst1init_hw_call_i2(0x800FC928u, device + 0x210u, value & ~4u);
        sst1init_hw_80113f54_flush(device);
        value = sst1init_hw_read32_guest(device + 0x210u);
        sst1init_hw_call_i2(0x800FC928u, device + 0x210u, value & ~2u);
        sst1init_hw_80113f54_flush(device);
    }
    gdl_guest_frame_release();
    return result;
}

/* Canonically integrated recovered Glide hardware helpers and initialization paths. */

/* 0x80111800: select a device register, flush the selection, and return its low byte. */
static uint32_t sst1init_hw_80111800_call_i1(gaddr target, uint32_t argument)
{
    gdl_guest_regs regs = { 0 };
    regs.a[0] = argument;
    gdl_guest_call(target, &regs);
    return regs.v0;
}

uint32_t sst1init_hw_80111800(gaddr device, uint32_t selector)
{
    GDL_SAVED_OWN(0x40000000u); /* raw SW/LW: fp (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(0x20u); /* 80111800 frame */
    uint32_t read_value;

    *GPTR(uint32_t, frame + 0x20u) = device;
    *GPTR(uint32_t, frame + 0x24u) = selector;
    *GPTR(uint32_t, frame + 0x10u) = *GPTR(uint32_t, frame + 0x20u);

    if (GVAR(uint32_t, 0x8021CB6Cu) == 0u) {
        GVAR(uint32_t, 0x8021CB6Cu) = 1u;
        GVAR(uint32_t, 0x8021CB70u) = 0u;
    }

    sst1init_hw_call_i2(0x800FC928u,
                        *GPTR(uint32_t, frame + 0x10u) + 0x22Cu,
                        (*GPTR(uint32_t, frame + 0x24u) << 8) | 0x800u);
    sst1init_hw_80111800_call_i1(0x80010F40u, 10u);
    sst1init_hw_80111800_call_i1(0x800FC008u, *GPTR(uint32_t, frame + 0x20u)); /* raw 0x80111870 reload */
    read_value = sst1init_hw_80111800_call_i1(0x800FCAC0u,
                                               *GPTR(uint32_t, frame + 0x10u) + 0x218u);
    *GPTR(uint32_t, frame + 0x14u) = read_value & 0xFFu;
    sst1init_hw_80111800_call_i1(0x80010F40u, 10u);
    (void)GVAR(uint32_t, 0x8021CB70u);

    read_value = *GPTR(uint32_t, frame + 0x14u);
    gdl_guest_frame_release();
    return read_value;
}

/* 0x801118EC: select and flush a device register using the low value byte. */
void sst1init_hw_801118ec(gaddr device, uint32_t selector, uint32_t value)
{
    GDL_SAVED_OWN(0x40000000u); /* raw SW/LW: fp (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(0x20u); /* 801118EC frame */

    *GPTR(uint32_t, frame + 0x20u) = device;
    *GPTR(uint32_t, frame + 0x24u) = selector;
    *GPTR(uint32_t, frame + 0x28u) = value;
    *GPTR(uint32_t, frame + 0x10u) = *GPTR(uint32_t, frame + 0x20u);

    if (GVAR(uint32_t, 0x8021CB74u) == 0u) {
        GVAR(uint32_t, 0x8021CB74u) = 1u;
        GVAR(uint32_t, 0x8021CB78u) = 0u;
    }

    sst1init_hw_call_i2(0x800FC928u,
                        *GPTR(uint32_t, frame + 0x10u) + 0x22Cu,
                        (*GPTR(uint32_t, frame + 0x28u) & 0xFFu) |
                            (*GPTR(uint32_t, frame + 0x24u) << 8));
    sst1init_hw_80111800_call_i1(0x80010F40u, 10u);
    sst1init_hw_80111800_call_i1(0x800FC008u, *GPTR(uint32_t, frame + 0x20u)); /* raw 0x8011196C reload */
    (void)GVAR(uint32_t, 0x8021CB78u);
    gdl_guest_frame_release();
}

static uint32_t sst1init_hw_801120c4_call(uint32_t target, uint32_t argc,
                                          uint32_t a0, uint32_t a1,
                                          uint32_t a2)
{
    gdl_guest_regs regs = { 0 };
    if (argc > 0u) {
        regs.a[0] = a0;
        regs.a64[0] = (uint64_t)(int64_t)(int32_t)a0;
        regs.a64_mask |= 1u;
    }
    if (argc > 1u) {
        regs.a[1] = a1;
        regs.a64[1] = (uint64_t)(int64_t)(int32_t)a1;
        regs.a64_mask |= 2u;
    }
    if (argc > 2u) {
        regs.a[2] = a2;
        regs.a64[2] = (uint64_t)(int64_t)(int32_t)a2;
        regs.a64_mask |= 4u;
    }
    gdl_guest_call(target, &regs);
    return regs.v0;
}

/* 0x801120C4: run the bounded register-status handshake until the board responds. */
uint32_t sst1init_hw_801120c4(gaddr device)
{
    GDL_SAVED_OWN(0x40000000u); /* raw SW/LW: fp (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(0x30u); /* raw 0x801120C4 frame */
    uint32_t result;

    *GPTR(uint32_t, frame + 0x30u) = device;
    *GPTR(uint32_t, frame + 0x20u) = 0u;
    *GPTR(uint32_t, frame + 0x10u) = 0u;

    /* The raw +0x20 local is zeroed and no helper receives its address. */
    if (*GPTR(uint32_t, frame + 0x20u) == 0u) {
        for (;;) {
            uint32_t attempt = *GPTR(uint32_t, frame + 0x10u) + 1u;
            *GPTR(uint32_t, frame + 0x10u) = attempt;
            if (attempt >= 0x65u)
                break;

            (void)sst1init_hw_801120c4_call(
                0x800FC008u, 1u, *GPTR(uint32_t, frame + 0x30u), 0u, 0u); /* raw 0x80112130 */
            (void)sst1init_hw_801120c4_call(
                0x801118ECu, 3u, *GPTR(uint32_t, frame + 0x30u), 0u, 0u); /* raw 0x8011213C */
            for (uint32_t i = 0u; i < 5u; ++i)
                (void)sst1init_hw_801120c4_call(
                    0x80111800u, 2u, *GPTR(uint32_t, frame + 0x30u), 2u, 0u); /* raw 0x80112150..190 */
            (void)sst1init_hw_801120c4_call(
                0x801118ECu, 3u, *GPTR(uint32_t, frame + 0x30u), 0u, 0u); /* raw 0x801121A0 */
            for (uint32_t i = 0u; i < 4u; ++i)
                (void)sst1init_hw_801120c4_call(
                    0x80111800u, 2u, *GPTR(uint32_t, frame + 0x30u), 2u, 0u); /* raw 0x801121B4..1E4 */
            (void)sst1init_hw_801120c4_call(
                0x801118ECu, 3u, *GPTR(uint32_t, frame + 0x30u), 2u, 3u); /* raw 0x801121F4 */

            *GPTR(uint32_t, frame + 0x14u) = 0u;
            (void)sst1init_hw_801120c4_call(
                0x801118ECu, 3u, *GPTR(uint32_t, frame + 0x30u), 0u, 2u); /* raw 0x8011220C */
            uint32_t first_status = sst1init_hw_801120c4_call(
                0x80111800u, 2u, *GPTR(uint32_t, frame + 0x30u), 2u, 0u); /* raw 0x80112220 */
            *GPTR(uint32_t, frame + 0x18u) = first_status;
            if (first_status != 0x84u)
                continue;

            *GPTR(uint32_t, frame + 0x14u) =
                *GPTR(uint32_t, frame + 0x14u) + 1u;
            (void)sst1init_hw_801120c4_call(
                0x801118ECu, 3u, *GPTR(uint32_t, frame + 0x30u), 0u, 3u); /* raw 0x80112260 */
            uint32_t second_status = sst1init_hw_801120c4_call(
                0x80111800u, 2u, *GPTR(uint32_t, frame + 0x30u), 2u, 0u); /* raw 0x80112274 */
            *GPTR(uint32_t, frame + 0x1Cu) = second_status;
            if (first_status == 0x84u && second_status == 9u)
                *GPTR(uint32_t, frame + 0x14u) =
                    *GPTR(uint32_t, frame + 0x14u) + 1u;
            if (*GPTR(uint32_t, frame + 0x14u) != 2u)
                continue;

            uint32_t info = GVAR(uint32_t, 0x8021D404u);
            *GPTR(uint32_t, info + 0x50u) = 0u;
            (void)sst1init_hw_801120c4_call(
                0x800FC008u, 1u, *GPTR(uint32_t, frame + 0x30u), 0u, 0u); /* raw 0x801122E0 */
            (void)sst1init_hw_801120c4_call(
                0x801118ECu, 3u, *GPTR(uint32_t, frame + 0x30u), 0u, 1u); /* raw 0x801122EC */
            uint32_t final_status = sst1init_hw_801120c4_call(
                0x80111800u, 2u, *GPTR(uint32_t, frame + 0x30u), 2u, 0u); /* raw 0x80112300 */
            (void)sst1init_hw_801120c4_call(
                0x801118ECu, 3u, *GPTR(uint32_t, frame + 0x30u), 2u,
                final_status & ~1u); /* raw 0x80112310 clears bit zero */
            result = 1u;
            goto done;
        }
    }

    result = *GPTR(uint32_t, frame + 0x20u);
done:
    gdl_guest_frame_release();
    return result;
}

static uint32_t sst1init_hw_8011239c_call(uint32_t target, uint32_t argc,
                                          uint32_t a0, uint32_t a1,
                                          uint32_t a2)
{
    gdl_guest_regs regs = { 0 };
    if (argc > 0u) {
        regs.a[0] = a0;
        regs.a64[0] = (uint64_t)(int64_t)(int32_t)a0;
        regs.a64_mask |= 1u;
    }
    if (argc > 1u) {
        regs.a[1] = a1;
        regs.a64[1] = (uint64_t)(int64_t)(int32_t)a1;
        regs.a64_mask |= 2u;
    }
    if (argc > 2u) {
        regs.a[2] = a2;
        regs.a64[2] = (uint64_t)(int64_t)(int32_t)a2;
        regs.a64_mask |= 4u;
    }
    gdl_guest_call(target, &regs);
    return regs.v0;
}

/* 0x8011239C: run the bounded register-status handshake until the board responds. */
uint32_t sst1init_hw_8011239c(gaddr device)
{
    GDL_SAVED_OWN(0x40000000u); /* raw SW/LW: fp (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(0x30u); /* raw 0x8011239C frame */
    uint32_t result;

    *GPTR(uint32_t, frame + 0x30u) = device;
    *GPTR(uint32_t, frame + 0x20u) = 0u;
    *GPTR(uint32_t, frame + 0x10u) = 0u;

    /* The raw +0x20 local is zeroed and no helper receives its address. */
    if (*GPTR(uint32_t, frame + 0x20u) == 0u) {
        for (;;) {
            uint32_t attempt = *GPTR(uint32_t, frame + 0x10u) + 1u;
            *GPTR(uint32_t, frame + 0x10u) = attempt;
            if (attempt >= 0x65u) /* raw 0x801123F4 */
                break;

            (void)sst1init_hw_8011239c_call(
                0x800FC008u, 1u, *GPTR(uint32_t, frame + 0x30u), 0u, 0u); /* raw 0x80112408 */
            (void)sst1init_hw_8011239c_call(
                0x801118ECu, 3u, *GPTR(uint32_t, frame + 0x30u), 0u, 0u); /* raw 0x80112414 */
            for (uint32_t i = 0u; i < 5u; ++i)
                (void)sst1init_hw_8011239c_call(
                    0x80111800u, 2u, *GPTR(uint32_t, frame + 0x30u), 2u, 0u); /* raw 0x80112428..190 */
            (void)sst1init_hw_8011239c_call(
                0x801118ECu, 3u, *GPTR(uint32_t, frame + 0x30u), 0u, 0u); /* raw 0x80112478 */
            for (uint32_t i = 0u; i < 4u; ++i)
                (void)sst1init_hw_8011239c_call(
                    0x80111800u, 2u, *GPTR(uint32_t, frame + 0x30u), 2u, 0u); /* raw 0x8011248C..1E4 */
            (void)sst1init_hw_8011239c_call(
                0x801118ECu, 3u, *GPTR(uint32_t, frame + 0x30u), 2u, 3u); /* raw 0x801124CC */

            *GPTR(uint32_t, frame + 0x14u) = 0u;
            (void)sst1init_hw_8011239c_call(
                0x801118ECu, 3u, *GPTR(uint32_t, frame + 0x30u), 0u, 2u); /* raw 0x801124E4 */
            uint32_t first_status = sst1init_hw_8011239c_call(
                0x80111800u, 2u, *GPTR(uint32_t, frame + 0x30u), 2u, 0u); /* raw 0x801124F8 */
            *GPTR(uint32_t, frame + 0x18u) = first_status;
            if (first_status != 0x97u)
                continue;

            *GPTR(uint32_t, frame + 0x14u) =
                *GPTR(uint32_t, frame + 0x14u) + 1u;
            (void)sst1init_hw_8011239c_call(
                0x801118ECu, 3u, *GPTR(uint32_t, frame + 0x30u), 0u, 3u); /* raw 0x80112538 */
            uint32_t second_status = sst1init_hw_8011239c_call(
                0x80111800u, 2u, *GPTR(uint32_t, frame + 0x30u), 2u, 0u); /* raw 0x8011254C */
            *GPTR(uint32_t, frame + 0x1Cu) = second_status;
            if (first_status == 0x97u && second_status == 9u)
                *GPTR(uint32_t, frame + 0x14u) =
                    *GPTR(uint32_t, frame + 0x14u) + 1u;
            if (*GPTR(uint32_t, frame + 0x14u) != 2u)
                continue;

            uint32_t info = GVAR(uint32_t, 0x8021D404u);
            *GPTR(uint32_t, info + 0x50u) = 2u;
            (void)sst1init_hw_8011239c_call(
                0x800FC008u, 1u, *GPTR(uint32_t, frame + 0x30u), 0u, 0u); /* raw 0x801125BC */
            (void)sst1init_hw_8011239c_call(
                0x801118ECu, 3u, *GPTR(uint32_t, frame + 0x30u), 0u, 1u); /* raw 0x801125C8 */
            uint32_t final_status = sst1init_hw_8011239c_call(
                0x80111800u, 2u, *GPTR(uint32_t, frame + 0x30u), 2u, 0u); /* raw 0x801125DC */
            (void)sst1init_hw_8011239c_call(
                0x801118ECu, 3u, *GPTR(uint32_t, frame + 0x30u), 2u,
                final_status & ~1u); /* raw 0x801125EC clears bit zero */
            result = 1u;
            goto done;
        }
    }

    result = *GPTR(uint32_t, frame + 0x20u);
done:
    gdl_guest_frame_release();
    return result;
}

/* 0x80112678: poll the sequencer until its three status words match. */
uint32_t sst1init_hw_80112678(gaddr device)
{
    GDL_SAVED_OWN(0x40000000u); /* raw SW/LW: fp (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(0x30u); /* raw 0x80112678 frame */
    uint32_t result;

    *GPTR(uint32_t, frame + 0x30u) = device;
    *GPTR(uint32_t, frame + 0x14u) = 0u;
    *GPTR(uint32_t, frame + 0x10u) = 0u;

    /* The raw result local remains zero; with a valid A8 device no child is
       given a pointer into this stack frame. */
    if (*GPTR(uint32_t, frame + 0x14u) == 0u) {
        for (;;) {
            uint32_t attempt = *GPTR(uint32_t, frame + 0x10u) + 1u;
            *GPTR(uint32_t, frame + 0x10u) = attempt;
            if (attempt >= 0x65u) /* raw 0x801126D0 */
                break;

            (void)sst1init_hw_8011239c_call(
                0x800FC008u, 1u, *GPTR(uint32_t, frame + 0x30u), 0u, 0u); /* raw 0x801126E8 */
            (void)sst1init_hw_8011239c_call(
                0x801118ECu, 3u, *GPTR(uint32_t, frame + 0x30u), 7u, 0x0Bu); /* raw 0x801126FC */
            *GPTR(uint32_t, frame + 0x18u) = sst1init_hw_8011239c_call(
                0x80111800u, 2u, *GPTR(uint32_t, frame + 0x30u), 5u, 0u); /* raw 0x8011270C */
            (void)sst1init_hw_8011239c_call(
                0x80111800u, 2u, *GPTR(uint32_t, frame + 0x30u), 5u, 0u); /* raw 0x80112720 */
            (void)sst1init_hw_8011239c_call(
                0x801118ECu, 3u, *GPTR(uint32_t, frame + 0x30u), 7u, 1u); /* raw 0x80112734 */
            *GPTR(uint32_t, frame + 0x1Cu) = sst1init_hw_8011239c_call(
                0x80111800u, 2u, *GPTR(uint32_t, frame + 0x30u), 5u, 0u); /* raw 0x80112744 */
            (void)sst1init_hw_8011239c_call(
                0x80111800u, 2u, *GPTR(uint32_t, frame + 0x30u), 5u, 0u); /* raw 0x80112758 */
            (void)sst1init_hw_8011239c_call(
                0x801118ECu, 3u, *GPTR(uint32_t, frame + 0x30u), 7u, 7u); /* raw 0x8011276C */
            *GPTR(uint32_t, frame + 0x20u) = sst1init_hw_8011239c_call(
                0x80111800u, 2u, *GPTR(uint32_t, frame + 0x30u), 5u, 0u); /* raw 0x8011277C */
            (void)sst1init_hw_8011239c_call(
                0x80111800u, 2u, *GPTR(uint32_t, frame + 0x30u), 5u, 0u); /* raw 0x80112790 */

            if (*GPTR(uint32_t, frame + 0x18u) != 0x79u) /* raw 0x801127A0 */
                continue;
            if (*GPTR(uint32_t, frame + 0x1Cu) != 0x55u) /* raw 0x801127B0 */
                continue;
            if (*GPTR(uint32_t, frame + 0x20u) != 0x71u) /* raw 0x801127C0 */
                continue;

            uint32_t info = GVAR(uint32_t, 0x8021D404u);
            *GPTR(uint32_t, info + 0x50u) = 1u; /* raw 0x801127D4 */
            result = 1u;
            goto done;
        }
    }

    result = *GPTR(uint32_t, frame + 0x14u); /* raw 0x80112824 */
done:
    gdl_guest_frame_release();
    return result;
}

/* 0x80112848: publish the selected board's effective register rate. */
uint32_t sst1init_hw_80112848(uint32_t device)
{
    GDL_SAVED_OWN(0x40000000u); /* raw SW/LW: fp (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(0x20u); /* raw 0x80112848 frame */
    uint32_t result;

    *GPTR(uint32_t, frame + 0x20u) = device; /* raw argument home */
    *GPTR(uint32_t, frame + 0x14u) =
        *GPTR(uint32_t, frame + 0x20u); /* raw local copy */

    uint32_t found = sst1init_hw_8010d18c(
        *GPTR(uint32_t, frame + 0x20u)); /* raw call 0x80112868 */
    if (found == 0u) { /* raw 0x80112870 */
        result = 0u;
        goto done;
    }

    uint32_t rate = GVAR(uint32_t, 0x8021D41Cu); /* raw 0x80112888 */
    if (rate == 0u) {
        rate = 0x5Au; /* raw 0x801128A4 default */
    } else {
        rate = GVAR(uint32_t, 0x8021D41Cu); /* raw 0x80112898 reload */
    }
    *GPTR(uint32_t, frame + 0x10u) = rate; /* raw 0x801128A8 */

    gaddr first_info = GVAR(uint32_t, 0x8021D404u); /* raw 0x801128B0 */
    *GPTR(uint32_t, first_info + 0x64u) =
        *GPTR(uint32_t, frame + 0x10u); /* raw 0x801128B8 */
    gaddr second_info = GVAR(uint32_t, 0x8021D404u); /* raw 0x801128C0 */
    *GPTR(uint32_t, second_info + 0x98u) =
        *GPTR(uint32_t, frame + 0x10u); /* raw 0x801128C8 */
    result = 1u;

done:
    gdl_guest_frame_release();
    return result;
}

/* 0x80112A3C: select the ratio helper and forward its complete return. */
uint64_t sst1init_hw_80112a3c(float scale, gaddr output)
{
    GDL_SAVED_OWN(0x40000000u); /* raw SW/LW: fp (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(0x18u); /* raw 0x80112A3C frame */
    uint64_t result;

    *GPTR(float, frame + 0x18u) = scale; /* raw SWC1 F12 home */
    *GPTR(uint32_t, frame + 0x1Cu) = output; /* raw A1 home */

    uint32_t info = GVAR(uint32_t, 0x8021D404u); /* raw 0x80112A58 */
    uint32_t selector = *GPTR(uint32_t, info + 0x50u); /* raw 0x80112A5C */
    if (selector == 2u) { /* raw 0x80112A64 */
        result = sst1init_hw_80112efc(
            0u, *GPTR(uint32_t, frame + 0x1Cu),
            *GPTR(float, frame + 0x18u)); /* raw call 0x80112A74 */
    } else {
        result = sst1init_hw_80112acc(
            0u, *GPTR(uint32_t, frame + 0x1Cu),
            *GPTR(float, frame + 0x18u)); /* raw call 0x80112A9C */
    }

    /* 0x80112AC4 is the shared raw return tail. */
    gdl_guest_frame_release();
    return result;
}

static uint64_t sst1init_hw_guest_call_f32_i1(gaddr target, float f12, gaddr a1)
{
    union { float f; uint32_t u; } argument;
    gdl_guest_regs regs = { 0 };
    argument.f = f12;
    regs.f12 = argument.u;
    regs.a[1] = a1;
    gdl_guest_call(target, &regs);
    return regs.v0_64;
}

/* 0x801128F0: initialize the selected board profile and pass its unsigned rate to the ratio helper. */
uint64_t sst1init_hw_801128f0(uint32_t device)
{
    GDL_SAVED_OWN(0x40000000u); /* raw SW/LW: fp (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(0x30u);
    uint64_t result = 0u;

    if (sst1init_hw_8010d18c(device) != 0u) {
        gaddr info = GVAR(gaddr, 0x8021D404u);

        if (GVAR(uint32_t, info + 0xC8u) != 0u) {
            result = 1u;
        } else {
            GVAR(volatile uint32_t, info + 0xC8u) = 1u;

            if (GVAR(uint32_t, info + 0xBCu) != 0u) {
                uint32_t scale_word = GVAR(volatile uint32_t, info + 0x64u);
                GVAR(volatile uint32_t, info + 0x64u) = scale_word - 5u;

                uint32_t second_word = GVAR(volatile uint32_t, info + 0x98u);
                GVAR(volatile uint32_t, info + 0x98u) = second_word - 5u;
            }

            int32_t signed_scale = (int32_t)GVAR(uint32_t, info + 0x64u);
            volatile double widened_scale = (double)signed_scale;
            if (signed_scale < 0)
                widened_scale = widened_scale + 4294967296.0;
            float scale = (float)widened_scale;

            result = sst1init_hw_guest_call_f32_i1(0x80112A3Cu,
                                                    scale, frame + 0x10u);
            if (result != 0u)
                result = sst1init_hw_8010fb28(device, frame + 0x10u);
        }
    }

    gdl_guest_frame_release();
    return result;
}

/* Preserve the MIPS64 callback registers at the raw Glide helper boundary. */
static uint32_t sst1init_hw_guest_call64_i1(gaddr target, uint64_t a0)
{
    gdl_guest_regs regs = { 0 };
    regs.a64[0] = a0;
    regs.a64_mask = 1u;
    gdl_guest_call(target, &regs);
    return regs.v0;
}

static uint64_t sst1init_hw_guest_call64_i2(gaddr target, uint64_t a0, uint64_t a1)
{
    gdl_guest_regs regs = { 0 };
    regs.a64[0] = a0;
    regs.a64[1] = a1;
    regs.a64_mask = 3u;
    gdl_guest_call(target, &regs);
    return regs.v0_64;
}

/* 0x80107A74: clear one mode register, then accumulate the 4x4 RGB565 sample. */
uint64_t sst1init_hw_80107a74(uint64_t device, uint64_t selector,
                              uint32_t row_base, gaddr red_output,
                              gaddr green_output, gaddr blue_output)
{
    GDL_SAVED_OWN(0x40FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 fp (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(0x38u);
    GVAR(uint32_t, frame + 0x40u) = row_base;

    (void)sst1init_hw_guest_call64_i2(0x800FC928u, device + 0x114u, 0u);
    (void)sst1init_hw_guest_call64_i1(0x800FB934u, device);

    uint64_t result = 0u;
    uint32_t selector_word = (uint32_t)selector;
    if ((selector_word & 1u) == 0u) {
        GVAR(volatile uint32_t, red_output) = 0u;
        GVAR(volatile uint32_t, green_output) = 0u;
        GVAR(volatile uint32_t, blue_output) = 0u;

        for (uint32_t row = 0u; row < 4u; ++row) {
            uint32_t sample_word = 0u;
            for (uint32_t column = 0u; column < 4u; ++column) {
                if ((column & 1u) == 0u) {
                    uint32_t row_index = row_base + row;
                    uint32_t column_index = selector_word + column;
                    uint32_t offset = (row_index << 11) + (column_index << 1);
                    offset += 0x00400000u;
                    offset &= 0xFFFFFFFCu;
                    uint32_t address_word = (uint32_t)device + offset;
                    uint64_t address = (uint64_t)(int64_t)(int32_t)address_word;
                    sample_word = sst1init_hw_guest_call64_i1(0x800FCAC0u, address);
                } else {
                    sample_word >>= 16;
                }

                uint32_t red = GVAR(volatile uint32_t, red_output);
                red += (sample_word >> 8) & 0xF8u;
                GVAR(volatile uint32_t, red_output) = red;

                uint32_t green = GVAR(volatile uint32_t, green_output);
                green += (sample_word >> 3) & 0xFCu;
                GVAR(volatile uint32_t, green_output) = green;

                uint32_t blue = GVAR(volatile uint32_t, blue_output);
                blue += (sample_word & 0x1Fu) << 3;
                GVAR(volatile uint32_t, blue_output) = blue;
            }
        }
        result = 1u;
    }

    gdl_guest_frame_release();
    return result;
}

/* 0x80107BB4: write both indexed register groups in their original order. */
void sst1init_hw_80107bb4(uint64_t register_base, uint64_t first_source,
                          uint64_t second_source, uint32_t index)
{
    GDL_SAVED_OWN(0x000F0000u); /* raw SW/LW: s0 s1 s2 s3 (saved_width_own.py) */
    (void)gdl_guest_frame(0x28u);

    uint32_t scaled_index = index << 4;
    uint64_t indexed_first = (uint64_t)(int64_t)(int32_t)
        ((uint32_t)first_source + scaled_index);
    uint64_t indexed_second = (uint64_t)(int64_t)(int32_t)
        ((uint32_t)second_source + scaled_index);

    (void)sst1init_hw_guest_call64_i2(0x800FC928u, register_base + 0x08u, first_source);
    (void)sst1init_hw_guest_call64_i2(0x800FC928u, register_base + 0x0Cu, second_source);
    (void)sst1init_hw_guest_call64_i2(0x800FC928u, register_base + 0x10u, indexed_first);
    (void)sst1init_hw_guest_call64_i2(0x800FC928u, register_base + 0x14u, second_source);
    (void)sst1init_hw_guest_call64_i2(0x800FC928u, register_base + 0x18u, first_source);
    (void)sst1init_hw_guest_call64_i2(0x800FC928u, register_base + 0x1Cu, indexed_second);
    (void)sst1init_hw_guest_call64_i2(0x800FC928u, register_base + 0x34u, 0u);
    (void)sst1init_hw_guest_call64_i2(0x800FC928u, register_base + 0x38u, 0u);
    (void)sst1init_hw_guest_call64_i2(0x800FC928u, register_base + 0x3Cu, 0u);
    (void)sst1init_hw_guest_call64_i2(0x800FC928u, register_base + 0x54u, 0x00040000u);
    (void)sst1init_hw_guest_call64_i2(0x800FC928u, register_base + 0x58u, 0u);
    (void)sst1init_hw_guest_call64_i2(0x800FC928u, register_base + 0x5Cu, 0u);
    (void)sst1init_hw_guest_call64_i2(0x800FC928u, register_base + 0x74u, 0u);
    (void)sst1init_hw_guest_call64_i2(0x800FC928u, register_base + 0x78u, 0x00040000u);
    (void)sst1init_hw_guest_call64_i2(0x800FC928u, register_base + 0x7Cu, 0u);
    (void)sst1init_hw_guest_call64_i2(0x800FC928u, register_base + 0x80u, 0u);

    gdl_guest_frame_release();
}

/* Keep each bridged call's raw return PC, caller SP, live r2, and full-width arguments. */
static uint64_t sst1init_hw_emit_call2_at(gaddr target, uint64_t a0, uint64_t a1,
                                          uint32_t return_pc, gaddr frame)
{
    gdl_guest_regs regs = { 0 };
    regs.a[0] = (uint32_t)a0;
    regs.a[1] = (uint32_t)a1;
    regs.a64[0] = a0;
    regs.a64[1] = a1;
    regs.a64_mask = 3u;
    gdl_guest_call_at(target, &regs, gdl_guest_gpr_read64(2u), return_pc, frame);
    return regs.v0_64;
}

static uint64_t sst1init_hw_emit_call4_at(gaddr target, const uint64_t args[4],
                                          uint32_t return_pc, gaddr frame)
{
    gdl_guest_regs regs = { 0 };
    for (uint32_t k = 0u; k < 4u; ++k) {
        regs.a[k] = (uint32_t)args[k];
        regs.a64[k] = args[k];
    }
    regs.a64_mask = 15u;
    gdl_guest_call_at(target, &regs, gdl_guest_gpr_read64(2u), return_pc, frame);
    return regs.v0_64;
}

static uint64_t sst1init_hw_emit_call6_at(gaddr target, const uint64_t args[4],
                                          uint32_t stack0, uint32_t stack1,
                                          uint32_t return_pc, gaddr frame)
{
    gdl_guest_regs regs = { 0 };
    for (uint32_t k = 0u; k < 4u; ++k) {
        regs.a[k] = (uint32_t)args[k];
        regs.a64[k] = args[k];
    }
    regs.a64_mask = 15u;
    regs.stack[0] = stack0;
    regs.stack[1] = stack1;
    regs.stack_words = 2u;
    gdl_guest_call_at(target, &regs, gdl_guest_gpr_read64(2u), return_pc, frame);
    return regs.v0_64;
}

static uint64_t sst1init_hw_sx32_call_at(uint32_t value)
{
    return (uint64_t)(int64_t)(int32_t)value;
}

/* ADDIU wraps as a word operation and sign-extends its result in MIPS64. */
static uint64_t sst1init_hw_addiu_addr_call_at(uint64_t base, uint32_t offset)
{
    return sst1init_hw_sx32_call_at((uint32_t)base + offset);
}

/* 0x80107CB8: rebuild both 4096-entry sample maps and fill the 256-color ramp. */
uint64_t sst1init_hw_80107cb8(uint64_t device)
{
    GDL_SAVED_OWN(0x40FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 fp (saved_width_own.py) */
    const uint32_t table_a = 0x80214B58u;
    const uint32_t table_b = 0x80218B58u;
    const gaddr frame = gdl_guest_frame(0x50u);
    uint64_t result = 0u;

    for (uint32_t index = 0u; index < 4096u; ++index) {
        const uint32_t offset = index << 2;
        GVAR(uint32_t, table_a + offset) = 0xFFFFFFFFu;
        GVAR(uint32_t, table_b + offset) = 0xFFFFFFFFu;
    }

    (void)sst1init_hw_emit_call2_at(0x800FC928u,
        sst1init_hw_addiu_addr_call_at(device, 0x104u), 2u, 0x80107D40u, frame);
    (void)sst1init_hw_emit_call2_at(0x800FC928u,
        sst1init_hw_addiu_addr_call_at(device, 0x110u), 0x300u, 0x80107D4Cu, frame);

    for (uint32_t index = 0u; index < 256u; ++index) {
        const uint32_t color = (index << 16) | (index << 8) | index;
        uint64_t args[4] = {
            device, 0u, 0u, sst1init_hw_sx32_call_at(frame + 0x18u)
        };
        (void)sst1init_hw_emit_call2_at(0x800FC928u,
            sst1init_hw_addiu_addr_call_at(device, 0x148u), color,
            0x80107D80u, frame);
        (void)sst1init_hw_emit_call6_at(0x80107A74u, args,
            frame + 0x1Cu, frame + 0x20u, 0x80107D9Cu, frame);

        args[0] = device;
        args[1] = 0u;
        args[2] = 0u;
        args[3] = 36u;
        (void)sst1init_hw_emit_call4_at(0x80107BB4u, args,
            0x80107DB0u, frame);

        args[3] = sst1init_hw_sx32_call_at(frame + 0x18u);
        if (sst1init_hw_emit_call6_at(0x80107A74u, args,
                frame + 0x1Cu, frame + 0x20u, 0x80107DCCu, frame) == 0u)
            goto done;

        const uint32_t first_index = GVAR(uint32_t, frame + 0x18u);
        const uint32_t second_index = GVAR(uint32_t, frame + 0x1Cu);
        const uint32_t third_index = GVAR(uint32_t, frame + 0x20u);
        if (first_index != third_index)
            goto done;

        const uint32_t first_address = table_a + (first_index << 2);
        const uint32_t previous_first = GVAR(uint32_t, first_address);
        if (previous_first != 0xFFFFFFFFu)
            goto done;
        GVAR(uint32_t, first_address) = index;

        const uint32_t second_address = table_b + (second_index << 2);
        const uint32_t previous_second = GVAR(uint32_t, second_address);
        if (previous_second != previous_first)
            goto done;
        GVAR(uint32_t, second_address) = index;
    }
    result = 1u;

done:
    gdl_guest_frame_release();
    return result;
}

/* 0x80107ECC: configure the board, validate both sample maps, then publish the derived mode. */
uint64_t sst1init_hw_80107ecc(uint64_t device, uint64_t descriptor)
{
    GDL_SAVED_OWN(0x40FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 fp (saved_width_own.py) */
    const gaddr frame = gdl_guest_frame(0x60u);
    const uint64_t reg_b20 = sst1init_hw_addiu_addr_call_at(device, 0xB20u);
    const uint64_t reg_1320 = sst1init_hw_addiu_addr_call_at(device, 0x1320u);
    const uint64_t reg_2320 = sst1init_hw_addiu_addr_call_at(device, 0x2320u);
    const uint64_t desc_94 = sst1init_hw_addiu_addr_call_at(descriptor, 0x94u);
    const uint64_t desc_ac = sst1init_hw_sx32_call_at((uint32_t)descriptor + 0xACu);
    const uint64_t desc_b0 = sst1init_hw_sx32_call_at((uint32_t)descriptor + 0xB0u);
    const uint64_t desc_b4 = sst1init_hw_sx32_call_at((uint32_t)descriptor + 0xB4u);
    uint64_t result = 0u;
    uint64_t args[4];

    (void)sst1init_hw_emit_call2_at(0x800FC928u, reg_b20,
        sst1init_hw_sx32_call_at(GVAR(uint32_t, (gaddr)desc_ac)) | 0x00040000u,
        0x80107F18u, frame);
    (void)sst1init_hw_emit_call2_at(0x800FC928u, reg_1320,
        sst1init_hw_sx32_call_at(GVAR(uint32_t, (gaddr)desc_b0)) | 0x00040000u,
        0x80107F2Cu, frame);
    (void)sst1init_hw_emit_call2_at(0x800FC928u, reg_2320,
        sst1init_hw_sx32_call_at(GVAR(uint32_t, (gaddr)desc_b4)) | 0x00040000u,
        0x80107F40u, frame);
    (void)sst1init_hw_emit_call2_at(0x800FC928u,
        sst1init_hw_addiu_addr_call_at(device, 0x104u), 0x08000001u,
        0x80107F58u, frame);
    (void)sst1init_hw_emit_call2_at(0x800FC928u,
        sst1init_hw_addiu_addr_call_at(device, 0x30Cu), 0u, 0x80107F6Cu, frame);
    (void)sst1init_hw_emit_call2_at(0x800FC928u,
        sst1init_hw_addiu_addr_call_at(device, 0x300u), 0xD00u,
        0x80107F80u, frame);
    (void)sst1init_hw_emit_call2_at(0x800FC928u,
        sst1init_hw_addiu_addr_call_at(device, 0x304u), 0u, 0x80107F94u, frame);

    args[0] = device; args[1] = 0u; args[2] = 0u; args[3] = 36u;
    (void)sst1init_hw_emit_call4_at(0x80107BB4u, args, 0x80107FA8u, frame);
    args[0] = device; args[1] = 0u; args[2] = 0u;
    args[3] = sst1init_hw_sx32_call_at(frame + 0x18u);
    (void)sst1init_hw_emit_call6_at(0x80107A74u, args,
        frame + 0x1Cu, frame + 0x20u, 0x80107FD0u, frame);
    args[0] = sst1init_hw_sx32_call_at(GVAR(uint32_t, frame + 0x18u));
    args[1] = sst1init_hw_sx32_call_at(GVAR(uint32_t, frame + 0x1Cu));
    args[2] = sst1init_hw_sx32_call_at(GVAR(uint32_t, frame + 0x20u));
    args[3] = desc_94;
    if (sst1init_hw_emit_call4_at(0x80107E64u, args, 0x80107FE4u, frame) == 0u)
        goto done;

    (void)sst1init_hw_emit_call2_at(0x800FC928u, reg_b20,
        sst1init_hw_sx32_call_at(GVAR(uint32_t, (gaddr)desc_ac)) | 0x02840000u,
        0x80107FFCu, frame);
    (void)sst1init_hw_emit_call2_at(0x800FC928u, reg_1320,
        sst1init_hw_sx32_call_at(GVAR(uint32_t, (gaddr)desc_b0)) | 0x00040000u,
        0x8010800Cu, frame);
    (void)sst1init_hw_emit_call2_at(0x800FC928u, reg_2320,
        sst1init_hw_sx32_call_at(GVAR(uint32_t, (gaddr)desc_b4)) | 0x00040000u,
        0x8010801Cu, frame);
    (void)sst1init_hw_emit_call2_at(0x800FC928u,
        sst1init_hw_addiu_addr_call_at(device, 0x104u), 0x08000001u,
        0x8010802Cu, frame);
    (void)sst1init_hw_emit_call2_at(0x800FC928u,
        sst1init_hw_addiu_addr_call_at(device, 0x30Cu), 0u, 0x80108038u, frame);
    (void)sst1init_hw_emit_call2_at(0x800FC928u,
        sst1init_hw_addiu_addr_call_at(device, 0x300u), 0xD00u,
        0x80108044u, frame);
    (void)sst1init_hw_emit_call2_at(0x800FC928u,
        sst1init_hw_addiu_addr_call_at(device, 0x304u), 0u, 0x80108050u, frame);

    args[0] = device; args[1] = 0u; args[2] = 0u; args[3] = 36u;
    (void)sst1init_hw_emit_call4_at(0x80107BB4u, args, 0x80108064u, frame);
    args[0] = device; args[1] = 0u; args[2] = 0u;
    args[3] = sst1init_hw_sx32_call_at(frame + 0x18u);
    (void)sst1init_hw_emit_call6_at(0x80107A74u, args,
        frame + 0x1Cu, frame + 0x20u, 0x80108080u, frame);
    args[0] = sst1init_hw_sx32_call_at(GVAR(uint32_t, frame + 0x18u));
    args[1] = sst1init_hw_sx32_call_at(GVAR(uint32_t, frame + 0x1Cu));
    args[2] = sst1init_hw_sx32_call_at(GVAR(uint32_t, frame + 0x20u));
    args[3] = sst1init_hw_sx32_call_at(frame + 0x24u);
    if (sst1init_hw_emit_call4_at(0x80107E64u, args, 0x80108094u, frame) == 0u)
        goto done;

    const uint32_t sample = GVAR(uint32_t, frame + 0x24u);
    GVAR(uint32_t, (gaddr)descriptor + 0x88u) = (sample >> 4) & 0xFu;
    GVAR(uint32_t, (gaddr)descriptor + 0x8Cu) = (sample >> 12) & 0xFu;
    GVAR(uint32_t, (gaddr)descriptor + 0x90u) = (sample >> 20) & 0xFu;
    uint32_t packed = (sample & 7u) + 3u;
    packed |= (((sample >> 8) & 7u) + 3u) << 7;
    packed |= (((sample >> 16) & 7u) + 3u) << 14;
    const uint64_t old_word = sst1init_hw_sx32_call_at(
        GVAR(uint32_t, (gaddr)descriptor + 0x94u));
    const uint64_t new_word = (old_word & 0xFFFFFFFFFFFE3C78ull) | packed;
    const uint64_t final_b20 = sst1init_hw_sx32_call_at(
        GVAR(uint32_t, (gaddr)desc_ac));
    GVAR(uint32_t, (gaddr)descriptor + 0x94u) = (uint32_t)new_word;

    (void)sst1init_hw_emit_call2_at(0x800FC928u, reg_b20,
        final_b20, 0x80108114u, frame);
    (void)sst1init_hw_emit_call2_at(0x800FC928u, reg_1320,
        sst1init_hw_sx32_call_at(GVAR(uint32_t, (gaddr)desc_b0)),
        0x80108120u, frame);
    (void)sst1init_hw_emit_call2_at(0x800FC928u, reg_2320,
        sst1init_hw_sx32_call_at(GVAR(uint32_t, (gaddr)desc_b4)),
        0x8010812Cu, frame);
    result = 1u;

done:
    gdl_guest_frame_release();
    return result;
}

static uint64_t sst1init_hw_glide_call_state_at(gaddr target,
    uint64_t args[4], uint32_t arg_mask, uint32_t stack0,
    uint32_t stack1, uint32_t stack_words, uint64_t entry_r2,
    uint64_t s0, uint64_t s1, uint32_t saved_mask,
    uint32_t return_pc, gaddr frame)
{
    gdl_guest_regs regs = { 0 };
    for (uint32_t k = 0u; k < 4u; ++k) {
        regs.a[k] = (uint32_t)args[k];
        regs.a64[k] = args[k];
    }
    regs.a64_mask = arg_mask;
    regs.capture_a64 = 1u;
    regs.stack[0] = stack0;
    regs.stack[1] = stack1;
    regs.stack_words = stack_words;
    if (saved_mask & 1u) {
        regs.s0_64 = s0;
        regs.use_s0_64 = 1u;
    }
    if (saved_mask & 2u) {
        regs.s1_64 = s1;
        regs.use_s1_64 = 1u;
    }
    gdl_guest_call_at(target, &regs, entry_r2, return_pc, frame);
    for (uint32_t k = 0u; k < 4u; ++k)
        args[k] = regs.a64[k];
    return regs.v0_64;
}




/* 0x80108168: write the indexed video timing selector, arm it, and read back its status. */
uint64_t sst1init_hw_80108168(uint64_t device, uint64_t descriptor,
                              uint64_t index, uint64_t selector,
                              uint32_t stack_flags)
{
    GDL_SAVED_OWN(0x007F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 (saved_width_own.py) */
    const gaddr frame = gdl_guest_frame(0x30u);
    const uint32_t index_word = (uint32_t)index;
    const uint32_t descriptor_element_word =
        (uint32_t)descriptor + (index_word << 2);
    const uint64_t descriptor_element =
        sst1init_hw_sx32_call_at(descriptor_element_word);
    const uint32_t stack_word = stack_flags;
    const uint64_t indexed_register = sst1init_hw_sx32_call_at(
        (uint32_t)device + 0x00800000u + (index_word << 21));
    const uint64_t configuration_register = sst1init_hw_sx32_call_at(
        (uint32_t)device + (0x800u << (index_word & 31u)) + 0x31Cu);
    const uint64_t status_register =
        sst1init_hw_addiu_addr_call_at(device, 0x30Cu);
    uint64_t result;
    uint64_t args[4];
    const uint64_t r2_mask = sst1init_hw_sx32_call_at(0xFFFF8FFFu);
    const uint64_t s0_index_quad = sst1init_hw_sx32_call_at(index_word << 2);

    /* The first helper inherits all four entry argument registers. */
    args[0] = device;
    args[1] = descriptor;
    args[2] = index;
    args[3] = selector;
    (void)sst1init_hw_glide_call_state_at(0x800FB934u, args, 15u,
        0u, 0u, 0u, 0x00800000u, index, indexed_register, 3u,
        0x801081B4u, frame);

    const uint32_t descriptor_register =
        GVAR(uint32_t, (gaddr)descriptor_element + 0xA4u);
    const uint32_t first_register_value =
        (descriptor_register & 0xFFFF8FFFu) | stack_word;
    const uint64_t first_register_value64 =
        sst1init_hw_sx32_call_at(first_register_value);
    args[0] = configuration_register; args[1] = first_register_value64;
    (void)sst1init_hw_glide_call_state_at(0x800FC928u, args, 15u,
        0u, 0u, 0u, r2_mask, s0_index_quad, indexed_register, 3u,
        0x801081E4u, frame);
    args[0] = device;
    const uint64_t after_device_status_r2 =
        sst1init_hw_glide_call_state_at(0x800FB934u, args, 15u,
        0u, 0u, 0u, r2_mask, s0_index_quad, indexed_register, 3u,
        0x801081ECu, frame);

    args[0] = status_register; args[1] = sst1init_hw_sx32_call_at(0x00040000u);
    (void)sst1init_hw_glide_call_state_at(0x800FC928u, args, 15u,
        0u, 0u, 0u, after_device_status_r2, status_register, indexed_register, 3u,
        0x801081FCu, frame);
    args[0] = indexed_register; args[1] = sst1init_hw_sx32_call_at(0x92F56EB0u);
    (void)sst1init_hw_glide_call_state_at(0x800FC928u, args, 15u,
        0u, 0u, 0u, after_device_status_r2, status_register, indexed_register, 3u,
        0x8010820Cu, frame);
    args[0] = status_register; args[1] = sst1init_hw_sx32_call_at(0x00020000u);
    (void)sst1init_hw_glide_call_state_at(0x800FC928u, args, 15u,
        0u, 0u, 0u, after_device_status_r2, status_register, indexed_register, 3u,
        0x80108218u, frame);
    args[0] = indexed_register; args[1] = sst1init_hw_sx32_call_at(0xF2A916B5u);
    (void)sst1init_hw_glide_call_state_at(0x800FC928u, args, 15u,
        0u, 0u, 0u, after_device_status_r2, status_register, indexed_register, 3u,
        0x80108228u, frame);
    args[0] = status_register; args[1] = 0u;
    (void)sst1init_hw_glide_call_state_at(0x800FC928u, args, 15u,
        0u, 0u, 0u, after_device_status_r2, status_register, indexed_register, 3u,
        0x80108234u, frame);
    args[0] = indexed_register; args[1] = sst1init_hw_sx32_call_at(0xBADBEEF1u);
    (void)sst1init_hw_glide_call_state_at(0x800FC928u, args, 15u,
        0u, 0u, 0u, after_device_status_r2, status_register, indexed_register, 3u,
        0x80108244u, frame);
    args[0] = status_register;
    args[1] = sst1init_hw_sx32_call_at((uint32_t)selector >> 3);
    (void)sst1init_hw_glide_call_state_at(0x800FC928u, args, 15u,
        0u, 0u, 0u, after_device_status_r2, status_register, indexed_register, 3u,
        0x80108250u, frame);

    args[0] = device; args[1] = 0u; args[2] = 0u; args[3] = 4u;
    const uint64_t post_mode_write_r2 =
        sst1init_hw_glide_call_state_at(0x80107BB4u, args, 15u,
        0u, 0u, 0u, after_device_status_r2, status_register, indexed_register, 3u,
        0x80108264u, frame);
    args[0] = sst1init_hw_addiu_addr_call_at(device, 0x400000u);
    result = sst1init_hw_glide_call_state_at(0x800FCAC0u, args, 15u,
        0u, 0u, 0u, post_mode_write_r2, status_register, indexed_register, 3u,
        0x80108278u, frame);

    args[0] = device;
    const uint64_t post_read_status_r2 =
        sst1init_hw_glide_call_state_at(0x800FB934u, args, 15u,
        0u, 0u, 0u, result, status_register, indexed_register, 3u,
        0x80108284u, frame);
    args[0] = configuration_register;
    args[1] = sst1init_hw_sx32_call_at(
        GVAR(uint32_t, (gaddr)descriptor_element + 0xA4u));
    (void)sst1init_hw_glide_call_state_at(0x800FC928u, args, 15u,
        0u, 0u, 0u, post_read_status_r2, status_register, indexed_register, 3u,
        0x80108290u, frame);
    args[0] = device;
    (void)sst1init_hw_glide_call_state_at(0x800FB934u, args, 15u,
        0u, 0u, 0u, post_read_status_r2, status_register, indexed_register, 3u,
        0x80108298u, frame);

    gdl_guest_frame_release();
    return result;
}

/* 0x801082C4: reset indexed timing registers, then select one recognized status response. */
uint64_t sst1init_hw_801082c4(uint64_t device, uint64_t descriptor,
                              uint64_t count, uint64_t output)
{
    GDL_SAVED_OWN(0x007F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 (saved_width_own.py) */
    const gaddr frame = gdl_guest_frame(0x38u);
    const uint64_t register_114 =
        sst1init_hw_addiu_addr_call_at(device, 0x114u);
    const uint64_t register_110 =
        sst1init_hw_addiu_addr_call_at(device, 0x110u);
    const uint64_t register_104 =
        sst1init_hw_addiu_addr_call_at(device, 0x104u);
    const uint64_t register_300 =
        sst1init_hw_addiu_addr_call_at(device, 0x300u);
    const uint64_t register_304 =
        sst1init_hw_addiu_addr_call_at(device, 0x304u);
    uint64_t result = 0u;
    uint64_t args[4];
    uint64_t call_r2 = gdl_guest_gpr_read64(2u);

    args[0] = device; args[1] = descriptor; args[2] = count; args[3] = output;

    args[0] = register_114; args[1] = 0u;
    (void)sst1init_hw_glide_call_state_at(0x800FC928u, args, 15u,
        0u, 0u, 0u, call_r2, 0u, 0u, 0u, 0x80108308u, frame);
    args[0] = register_110; args[1] = 0x200u;
    (void)sst1init_hw_glide_call_state_at(0x800FC928u, args, 15u,
        0u, 0u, 0u, call_r2, 0u, 0u, 0u, 0x80108314u, frame);
    args[0] = register_104; args[1] = 0x08000001u;
    (void)sst1init_hw_glide_call_state_at(0x800FC928u, args, 15u,
        0u, 0u, 0u, call_r2, 0u, 0u, 0u, 0x80108324u, frame);
    args[0] = register_300; args[1] = 0x08241A00u;
    (void)sst1init_hw_glide_call_state_at(0x800FC928u, args, 15u,
        0u, 0u, 0u, call_r2, 0u, 0u, 0u, 0x80108334u, frame);
    args[0] = register_304; args[1] = 0u;
    (void)sst1init_hw_glide_call_state_at(0x800FC928u, args, 15u,
        0u, 0u, 0u, call_r2, 0u, 0u, 0u, 0x80108340u, frame);

    /* s0 is a word register; each addiu result is sign-extended before sltu. */
    uint64_t index = 0u;
    if (count != 0u) {
        for (;;) {
            const uint32_t shift = (uint32_t)index & 31u;
            const uint64_t indexed_register = sst1init_hw_sx32_call_at(
                (uint32_t)device + (0x800u << shift) + 0x300u);
            args[0] = indexed_register; args[1] = 0u;
            (void)sst1init_hw_glide_call_state_at(0x800FC928u,
                args, 15u, 0u, 0u, 0u, call_r2, 0u, 0u, 0u,
                0x80108360u, frame);
            index = sst1init_hw_sx32_call_at((uint32_t)index + 1u);
            if (index < count)
                call_r2 = 1u; /* sltu v0,s0,s3 before the next iteration */
            else
                call_r2 = 0u;
            if (index >= count)
                break;
        }
    }

    args[0] = device; args[1] = descriptor; args[2] = count;
    args[3] = sst1init_hw_sx32_call_at(0x00200000u);
    uint64_t probe = sst1init_hw_glide_call_state_at(0x80108168u, args,
        15u, 0x5000u, 0u, 1u, 0x5000u, 0u, 0u, 0u,
        0x8010838Cu, frame);
    if (probe == sst1init_hw_sx32_call_at(0x92F56EB0u)) {
        GPTR(uint32_t, (gaddr)output)[0] = 4u;
        result = 1u;
        goto done;
    }

    args[0] = device; args[1] = descriptor; args[2] = count;
    args[3] = sst1init_hw_sx32_call_at(0x00100000u);
    probe = sst1init_hw_glide_call_state_at(0x80108168u, args,
        15u, 0x2000u, 0u, 1u, probe, 0u, 0u, 0u,
        0x801083BCu, frame);
    if (probe == sst1init_hw_sx32_call_at(0xF2A916B5u)) {
        GPTR(uint32_t, (gaddr)output)[0] = 2u;
        result = 1u;
        goto done;
    }

    args[0] = device; args[1] = descriptor; args[2] = count; args[3] = 0u;
    probe = sst1init_hw_glide_call_state_at(0x80108168u, args,
        15u, 0x2000u, 0u, 1u, probe, 0u, 0u, 0u,
        0x801083F0u, frame);
    if (probe == sst1init_hw_sx32_call_at(0xBADBEEF1u)) {
        GPTR(uint32_t, (gaddr)output)[0] = 1u;
        result = 1u;
    }

done:
    gdl_guest_frame_release();
    return result;
}


/* Pair-local context wrapper: preserve the existing full call-state helper. */
static uint64_t sst1init_hw_glide_call_full_at(gaddr target,
    uint64_t args[4], uint64_t entry_r2, uint64_t s0, uint64_t s1,
    uint32_t return_pc, gaddr frame)
{
    return sst1init_hw_glide_call_state_at(target, args, 15u,
        0u, 0u, 0u, entry_r2, s0, s1, 3u, return_pc, frame);
}

/* 0x80108430 and 0x8010851C: qualified pair. */
uint64_t sst1init_hw_80108430(uint64_t device, uint64_t descriptor)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    const gaddr frame = gdl_guest_frame(0x20u);
    const uint64_t entry_s0 = gdl_guest_gpr_read64(16u);
    const uint64_t entry_s1 = gdl_guest_gpr_read64(17u);
    const uint64_t entry_ra = gdl_guest_gpr_read64(31u);
    uint64_t args[4] = {
        device, gdl_guest_gpr_read64(5u),
        gdl_guest_gpr_read64(6u), gdl_guest_gpr_read64(7u)
    };
    uint64_t call_r2 = gdl_guest_entry_r2();

    GVAR(uint32_t, frame + 0x10u) = (uint32_t)entry_s0;
    GVAR(uint32_t, frame + 0x14u) = (uint32_t)entry_s1;
    GVAR(uint32_t, frame + 0x18u) = (uint32_t)entry_ra;

    /* JAL 80107CB8; its delay slot copies a1 to s0 before entry. */
    args[0] = device;
    args[1] = descriptor;
    call_r2 = sst1init_hw_glide_call_full_at(0x80107CB8u, args,
        call_r2, descriptor, device, 0x8010844Cu, frame);
    if (call_r2 == 0u)
        goto failed;

    /* The two delay slots leave a0=device and a1=descriptor for 80107ECC. */
    args[0] = device;
    args[1] = descriptor;
    call_r2 = sst1init_hw_glide_call_full_at(0x80107ECCu, args,
        call_r2, descriptor, device, 0x8010845Cu, frame);
    if (call_r2 == 0u)
        goto failed;

    args[0] = device;
    args[1] = descriptor;
    const uint64_t first_mode =
        GVAR(uint32_t, (gaddr)descriptor + 0x94u) & 7u;
    GVAR(uint32_t, (gaddr)descriptor + 0x84u) = (uint32_t)first_mode;
    GVAR(uint32_t, (gaddr)descriptor + 0x90u) = 1u;
    args[2] = 0u;
    args[3] = sst1init_hw_addiu_addr_call_at(descriptor, 0x9Cu);
    call_r2 = first_mode;
    call_r2 = sst1init_hw_glide_call_full_at(0x801082C4u, args,
        call_r2, descriptor, device, 0x80108488u, frame);
    if (call_r2 == 0u)
        goto failed;

    if ((GVAR(uint32_t, (gaddr)descriptor + 0x94u) & 0x40u) != 0u) {
        const uint32_t next = GVAR(uint32_t,
            (gaddr)descriptor + 0x90u) + 1u;
        GVAR(uint32_t, (gaddr)descriptor + 0x90u) = next;
        args[0] = device;
        args[1] = descriptor;
        args[2] = 1u;
        args[3] = sst1init_hw_addiu_addr_call_at(descriptor, 0xA0u);
        call_r2 = sst1init_hw_sx32_call_at(next);
        call_r2 = sst1init_hw_glide_call_full_at(0x801082C4u, args,
            call_r2, descriptor, device, 0x801084C4u, frame);
        if (call_r2 == 0u)
            goto failed;
    }

    if ((GVAR(uint32_t, (gaddr)descriptor + 0x94u) & 0x2000u) != 0u) {
        const uint32_t next = GVAR(uint32_t,
            (gaddr)descriptor + 0x90u) + 1u;
        GVAR(uint32_t, (gaddr)descriptor + 0x90u) = next;
        args[0] = device;
        args[1] = descriptor;
        args[2] = 2u;
        args[3] = sst1init_hw_addiu_addr_call_at(descriptor, 0xA4u);
        call_r2 = sst1init_hw_sx32_call_at(next);
        call_r2 = sst1init_hw_glide_call_full_at(0x801082C4u, args,
            call_r2, descriptor, device, 0x801084F8u, frame);
        if (call_r2 == 0u)
            goto failed;
    }

    gdl_guest_frame_release();
    return 1u;

failed:
    gdl_guest_frame_release();
    return 0u;
}

uint64_t sst1init_hw_8010851c(uint64_t device)
{
    GDL_SAVED_OWN(0x40FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 fp (saved_width_own.py) */
    /* FC928 writes leave live r2 unchanged; their modeled v0 is not a return. */
    const gaddr frame = gdl_guest_frame(0x40u);
    const uint64_t entry_s0 = gdl_guest_gpr_read64(16u);
    const uint64_t entry_s1 = gdl_guest_gpr_read64(17u);
    const uint64_t entry_s2 = gdl_guest_gpr_read64(18u);
    const uint64_t entry_s3 = gdl_guest_gpr_read64(19u);
    const uint64_t entry_s4 = gdl_guest_gpr_read64(20u);
    const uint64_t entry_s5 = gdl_guest_gpr_read64(21u);
    const uint64_t entry_s6 = gdl_guest_gpr_read64(22u);
    const uint64_t entry_s7 = gdl_guest_gpr_read64(23u);
    const uint64_t entry_fp = gdl_guest_gpr_read64(30u);
    const uint64_t entry_ra = gdl_guest_gpr_read64(31u);
    uint64_t args[4] = {
        device, gdl_guest_gpr_read64(5u),
        gdl_guest_gpr_read64(6u), gdl_guest_gpr_read64(7u)
    };
    uint64_t call_r2 = gdl_guest_entry_r2();
    uint64_t s0 = entry_s0;
    uint64_t s1 = sst1init_hw_addiu_addr_call_at(device, 0x210u);
    uint64_t s2 = device;
    uint64_t s3 = device;
    uint64_t s4 = entry_s4;
    uint64_t s5 = 0u;
    uint64_t s6 = device;
    uint64_t s7 = entry_s7;
    uint64_t fp = entry_fp;
    uint64_t result = 0u;

    /* Exact SW callee-save image; the first FCAC0 read is homed at sp+0x10. */
    GVAR(uint32_t, frame + 0x18u) = (uint32_t)entry_s0;
    GVAR(uint32_t, frame + 0x1Cu) = (uint32_t)entry_s1;
    GVAR(uint32_t, frame + 0x20u) = (uint32_t)entry_s2;
    GVAR(uint32_t, frame + 0x24u) = (uint32_t)entry_s3;
    GVAR(uint32_t, frame + 0x28u) = (uint32_t)entry_s4;
    GVAR(uint32_t, frame + 0x2Cu) = (uint32_t)entry_s5;
    GVAR(uint32_t, frame + 0x30u) = (uint32_t)entry_s6;
    GVAR(uint32_t, frame + 0x34u) = (uint32_t)entry_s7;
    GVAR(uint32_t, frame + 0x38u) = (uint32_t)entry_fp;
    GVAR(uint32_t, frame + 0x3Cu) = (uint32_t)entry_ra;

    /* 80108558: save FCAC0(device+0x210) in the caller frame's local word. */
    args[0] = s1;
    call_r2 = sst1init_hw_glide_call_full_at(0x800FCAC0u, args,
        call_r2, s0, s1, 0x80108560u, frame);
    GVAR(uint32_t, frame + 0x10u) = (uint32_t)call_r2;

    args[0] = sst1init_hw_addiu_addr_call_at(device, 0x214u);
    call_r2 = sst1init_hw_glide_call_full_at(0x800FCAC0u, args,
        call_r2, s0, s1, 0x8010856Cu, frame);
    s7 = call_r2;

    s0 = sst1init_hw_addiu_addr_call_at(device, 0x218u);
    args[0] = s0;
    call_r2 = sst1init_hw_glide_call_full_at(0x800FCAC0u, args,
        call_r2, s0, s1, 0x8010857Cu, frame);
    s5 = 0u;
    fp = call_r2;

    args[0] = s1;
    call_r2 = sst1init_hw_glide_call_full_at(0x800FCAC0u, args,
        call_r2, s0, s1, 0x8010858Cu, frame);
    args[1] = call_r2 & 0xFFFFFFFFFFFFDFFFull;
    (void)sst1init_hw_glide_call_full_at(0x800FC928u, args,
        call_r2, s0, s1, 0x8010859Cu, frame);

    args[0] = s0;
    call_r2 = sst1init_hw_glide_call_full_at(0x800FCAC0u, args,
        call_r2, s0, s1, 0x801085A4u, frame);
    args[0] = s0;
    s1 = 0x00400000u;
    args[1] = call_r2 | s1;
    (void)sst1init_hw_glide_call_full_at(0x800FC928u, args,
        call_r2, s0, s1, 0x801085B4u, frame);

    args[0] = s2;
    call_r2 = sst1init_hw_glide_call_full_at(0x800FBF34u, args,
        call_r2, s0, s1, 0x801085BCu, frame);
    args[0] = sst1init_hw_addiu_addr_call_at(device, 0x104u);
    args[1] = 0u;
    (void)sst1init_hw_glide_call_full_at(0x800FC928u, args,
        call_r2, s0, s1, 0x801085C8u, frame);
    args[0] = sst1init_hw_addiu_addr_call_at(device, 0x108u);
    (void)sst1init_hw_glide_call_full_at(0x800FC928u, args,
        call_r2, s0, s1, 0x801085D4u, frame);
    args[0] = sst1init_hw_addiu_addr_call_at(device, 0x110u);
    args[1] = 0x600u;
    (void)sst1init_hw_glide_call_full_at(0x800FC928u, args,
        call_r2, s0, s1, 0x801085E0u, frame);
    args[0] = s2;
    call_r2 = sst1init_hw_glide_call_full_at(0x800FBF34u, args,
        call_r2, s0, s1, 0x801085E8u, frame);

    args[0] = s2;
    args[1] = sst1init_hw_sx32_call_at(0x801595C0u);
    args[2] = 1u;
    call_r2 = sst1init_hw_glide_call_full_at(0x8010F830u, args,
        call_r2, s0, s1, 0x801085FCu, frame);
    args[0] = s2;
    call_r2 = sst1init_hw_glide_call_full_at(0x800FBF34u, args,
        call_r2, s0, s1, 0x80108604u, frame);

    s4 = sst1init_hw_addiu_addr_call_at(device, 0x114u);
    args[0] = s4;
    args[1] = 0x8Fu;
    (void)sst1init_hw_glide_call_full_at(0x800FC928u, args,
        call_r2, s0, s1, 0x80108614u, frame);
    args[0] = s2;
    call_r2 = sst1init_hw_glide_call_full_at(0x800FBF34u, args,
        call_r2, s0, s1, 0x8010861Cu, frame);

    s0 = sst1init_hw_sx32_call_at((uint32_t)device + 0x00432100u);
    args[0] = s0; args[1] = 0xDEADu;
    (void)sst1init_hw_glide_call_full_at(0x800FC928u, args,
        call_r2, s0, s1, 0x80108634u, frame);
    args[0] = sst1init_hw_sx32_call_at((uint32_t)device + 0x00400000u);
    args[1] = 0u;
    (void)sst1init_hw_glide_call_full_at(0x800FC928u, args,
        call_r2, s0, s1, 0x80108640u, frame);
    args[0] = sst1init_hw_sx32_call_at((uint32_t)device + 0x0052BE3Cu);
    args[1] = 0xFFFFu;
    (void)sst1init_hw_glide_call_full_at(0x800FC928u, args,
        call_r2, s0, s1, 0x80108654u, frame);
    s1 = sst1init_hw_sx32_call_at((uint32_t)device + 0x00464190u);
    call_r2 = sst1init_hw_sx32_call_at(0x00464190u);
    args[0] = s1; args[1] = 0x55AAu;
    (void)sst1init_hw_glide_call_full_at(0x800FC928u, args,
        call_r2, s0, s1, 0x8010866Cu, frame);
    args[0] = sst1init_hw_sx32_call_at((uint32_t)device + 0x0040A028u);
    args[1] = 0xFFFFu;
    (void)sst1init_hw_glide_call_full_at(0x800FC928u, args,
        call_r2, s0, s1, 0x80108680u, frame);
    args[0] = sst1init_hw_sx32_call_at((uint32_t)device + 0x004C8320u);
    args[1] = 0u;
    (void)sst1init_hw_glide_call_full_at(0x800FC928u, args,
        call_r2, s0, s1, 0x80108694u, frame);
    args[0] = s2;
    call_r2 = sst1init_hw_glide_call_full_at(0x800FBF34u, args,
        call_r2, s0, s1, 0x8010869Cu, frame);

    args[0] = s0;
    call_r2 = sst1init_hw_glide_call_full_at(0x800FCAC0u, args,
        call_r2, s0, s1, 0x801086A4u, frame);
    if (call_r2 == 0xDEADu) {
        args[0] = s1;
        call_r2 = sst1init_hw_glide_call_full_at(0x800FCAC0u, args,
            call_r2, s0, s1, 0x801086B8u, frame);
        if (call_r2 == 0x55AAu) {
            s5 = 4u;
            args[0] = s4; args[1] = 0x40u;
            (void)sst1init_hw_glide_call_full_at(0x800FC928u, args,
                call_r2, s0, s1, 0x801086D4u, frame);
            args[0] = s2;
            call_r2 = sst1init_hw_glide_call_full_at(0x800FBF34u, args,
                call_r2, s0, s1, 0x801086DCu, frame);
            goto restore_registers;
        }
    }

    args[0] = s2;
    args[1] = sst1init_hw_sx32_call_at(0x801594B0u);
    args[2] = 0u;
    call_r2 = sst1init_hw_glide_call_full_at(0x8010F830u, args,
        call_r2, s0, s1, 0x801086F4u, frame);
    s1 = sst1init_hw_addiu_addr_call_at(s6, 0x114u);
    args[0] = s1; args[1] = 0u;
    (void)sst1init_hw_glide_call_full_at(0x800FC928u, args,
        call_r2, s0, s1, 0x80108704u, frame);
    args[0] = s2;
    call_r2 = sst1init_hw_glide_call_full_at(0x800FBF34u, args,
        call_r2, s0, s1, 0x8010870Cu, frame);

    s0 = sst1init_hw_sx32_call_at((uint32_t)s3 + 0x00432064u);
    args[0] = s0; args[1] = 0xDEADu;
    (void)sst1init_hw_glide_call_full_at(0x800FC928u, args,
        call_r2, s0, s1, 0x80108724u, frame);
    args[0] = sst1init_hw_sx32_call_at((uint32_t)device + 0x00400000u);
    args[1] = 0u;
    (void)sst1init_hw_glide_call_full_at(0x800FC928u, args,
        call_r2, s0, s1, 0x80108734u, frame);
    args[0] = sst1init_hw_sx32_call_at((uint32_t)s3 + 0x004EFCFCu);
    args[1] = 0xFFFFu;
    (void)sst1init_hw_glide_call_full_at(0x800FC928u, args,
        call_r2, s0, s1, 0x80108748u, frame);
    args[0] = s1;
    args[1] = 0x10u;
    (void)sst1init_hw_glide_call_full_at(0x800FC928u, args,
        call_r2, s0, s1, 0x80108754u, frame);
    args[0] = s2;
    call_r2 = sst1init_hw_glide_call_full_at(0x800FBF34u, args,
        call_r2, s0, s1, 0x8010875Cu, frame);

    s4 = sst1init_hw_sx32_call_at((uint32_t)s3 + 0x004DA164u);
    call_r2 = sst1init_hw_sx32_call_at(0x004DA164u);
    args[0] = s4; args[1] = 0xAA55u;
    (void)sst1init_hw_glide_call_full_at(0x800FC928u, args,
        call_r2, s0, s1, 0x80108774u, frame);
    args[0] = sst1init_hw_sx32_call_at((uint32_t)device + 0x0040A028u);
    args[1] = 0u;
    (void)sst1init_hw_glide_call_full_at(0x800FC928u, args,
        call_r2, s0, s1, 0x80108788u, frame);
    args[0] = sst1init_hw_sx32_call_at((uint32_t)device + 0x004C8320u);
    args[1] = 0xFFFFu;
    (void)sst1init_hw_glide_call_full_at(0x800FC928u, args,
        call_r2, s0, s1, 0x8010879Cu, frame);
    args[0] = s2;
    call_r2 = sst1init_hw_glide_call_full_at(0x800FBF34u, args,
        call_r2, s0, s1, 0x801087A4u, frame);

    args[0] = s0;
    call_r2 = sst1init_hw_glide_call_full_at(0x800FCAC0u, args,
        call_r2, s0, s1, 0x801087ACu, frame);
    if (call_r2 == 0xDEADu) {
        args[0] = s1; args[1] = 0x40u;
        (void)sst1init_hw_glide_call_full_at(0x800FC928u, args,
            call_r2, s0, s1, 0x801087C4u, frame);
        args[0] = s2;
        call_r2 = sst1init_hw_glide_call_full_at(0x800FBF34u, args,
            call_r2, s0, s1, 0x801087CCu, frame);
        args[0] = s4;
        call_r2 = sst1init_hw_glide_call_full_at(0x800FCAC0u, args,
            call_r2, s0, s1, 0x801087D4u, frame);
        if (call_r2 == 0xAA55u) {
            s5 = 2u;
            goto restore_registers;
        }
    }

    args[0] = s1; args[1] = 0u;
    (void)sst1init_hw_glide_call_full_at(0x800FC928u, args,
        call_r2, s0, s1, 0x801087F0u, frame);
    args[0] = s2;
    call_r2 = sst1init_hw_glide_call_full_at(0x800FBF34u, args,
        call_r2, s0, s1, 0x801087F8u, frame);

    s0 = sst1init_hw_sx32_call_at((uint32_t)s3 + 0x00405014u);
    args[0] = s0; args[1] = 0xDEADu;
    (void)sst1init_hw_glide_call_full_at(0x800FC928u, args,
        call_r2, s0, s1, 0x80108810u, frame);
    args[0] = sst1init_hw_sx32_call_at((uint32_t)s3 + 0x00404010u);
    args[1] = 0u;
    (void)sst1init_hw_glide_call_full_at(0x800FC928u, args,
        call_r2, s0, s1, 0x80108824u, frame);
    args[0] = sst1init_hw_sx32_call_at((uint32_t)s3 + 0x004AA2A8u);
    args[1] = 0xFFFFu;
    (void)sst1init_hw_glide_call_full_at(0x800FC928u, args,
        call_r2, s0, s1, 0x80108838u, frame);
    s1 = sst1init_hw_sx32_call_at((uint32_t)s3 + 0x004640C8u);
    call_r2 = sst1init_hw_sx32_call_at(0x004640C8u);
    args[0] = s1; args[1] = 0x5A5Au;
    (void)sst1init_hw_glide_call_full_at(0x800FC928u, args,
        call_r2, s0, s1, 0x80108850u, frame);
    args[0] = sst1init_hw_sx32_call_at((uint32_t)s3 + 0x00400084u);
    args[1] = 0u;
    (void)sst1init_hw_glide_call_full_at(0x800FC928u, args,
        call_r2, s0, s1, 0x80108864u, frame);
    args[0] = sst1init_hw_sx32_call_at((uint32_t)s3 + 0x004B42D0u);
    args[1] = 0xFFFFu;
    (void)sst1init_hw_glide_call_full_at(0x800FC928u, args,
        call_r2, s0, s1, 0x80108878u, frame);
    args[0] = s2;
    call_r2 = sst1init_hw_glide_call_full_at(0x800FBF34u, args,
        call_r2, s0, s1, 0x80108880u, frame);

    args[0] = s0;
    call_r2 = sst1init_hw_glide_call_full_at(0x800FCAC0u, args,
        call_r2, s0, s1, 0x80108888u, frame);
    if (call_r2 == 0xDEADu) {
        args[0] = s1;
        call_r2 = sst1init_hw_glide_call_full_at(0x800FCAC0u, args,
            call_r2, s0, s1, 0x8010889Cu, frame);
        call_r2 ^= 0x5A5Aull;
        if (call_r2 == 0u)
            s5 = 1u;
    }

restore_registers:
    args[0] = sst1init_hw_addiu_addr_call_at(s6, 0x210u);
    args[1] = sst1init_hw_sx32_call_at(GVAR(uint32_t, frame + 0x10u));
    (void)sst1init_hw_glide_call_full_at(0x800FC928u, args,
        call_r2, s0, s1, 0x801088B4u, frame);
    args[0] = sst1init_hw_addiu_addr_call_at(s6, 0x214u);
    args[1] = s7;
    (void)sst1init_hw_glide_call_full_at(0x800FC928u, args,
        call_r2, s0, s1, 0x801088C0u, frame);
    args[0] = sst1init_hw_addiu_addr_call_at(s6, 0x218u);
    args[1] = fp;
    (void)sst1init_hw_glide_call_full_at(0x800FC928u, args,
        call_r2, s0, s1, 0x801088CCu, frame);
    args[0] = s2;
    call_r2 = sst1init_hw_glide_call_full_at(0x800FBF34u, args,
        call_r2, s0, s1, 0x801088D4u, frame);

    result = s5;
    gdl_guest_frame_release();
    return result;
}
/* Raw DD50 frame helpers preserve 64-bit O32 register arguments at the
 * FCAC0/FC928 boundary; the recovered higher-level callees stay in C. */
static uint64_t sst1init_hw_dd50_call1(gaddr target, uint64_t a0)
{
    gdl_guest_regs regs = { 0 };
    regs.a64[0] = a0;
    regs.a64_mask = 1u;
    gdl_guest_call(target, &regs);
    return regs.v0_64;
}

static uint64_t sst1init_hw_dd50_call2(gaddr target, uint64_t a0, uint64_t a1)
{
    gdl_guest_regs regs = { 0 };
    regs.a64[0] = a0;
    regs.a64[1] = a1;
    regs.a64_mask = 3u;
    gdl_guest_call(target, &regs);
    return regs.v0_64;
}

static uint64_t sst1init_hw_dd50_call4_u32(gaddr target, uint32_t a0,
                                           uint32_t a1, uint32_t a2,
                                           uint32_t a3)
{
    gdl_guest_regs regs = { 0 };
    regs.a[0] = a0;
    regs.a[1] = a1;
    regs.a[2] = a2;
    regs.a[3] = a3;
    gdl_guest_call(target, &regs);
    return regs.v0_64;
}

static uint64_t sst1init_hw_dd50_addr(gaddr device, uint32_t offset)
{
    return (uint64_t)(int64_t)(int32_t)(device + offset);
}

static uint64_t sst1init_hw_dd50_read(gaddr device, uint32_t offset)
{
    return sst1init_hw_dd50_call1(0x800FCAC0u,
                                  sst1init_hw_dd50_addr(device, offset));
}

static void sst1init_hw_dd50_write(gaddr device, uint32_t offset,
                                   uint64_t value)
{
    (void)sst1init_hw_dd50_call2(0x800FC928u,
                                 sst1init_hw_dd50_addr(device, offset), value);
}

static void sst1init_hw_dd50_flush(gaddr device)
{
    (void)sst1init_800fc008(sst1init_hw_dd50_addr(device, 0u));
}

/* 0x8010DD50: configure the selected SST-1 board and its display path. */
uint64_t sst1init_hw_8010dd50(gaddr device, uint32_t mode,
                              uint32_t device_code, uint32_t pipe_count,
                              uint32_t requested_extra,
                              gaddr profile_override,
                              uint32_t initialize_display)
{
    GDL_SAVED_OWN(0x40000000u); /* raw SW/LW: fp (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(0x78u);
    uint64_t result = 0u;
    gaddr profile = profile_override;
    uint32_t extra = requested_extra;
    uint32_t max_buffer;
    uint32_t profile_width;
    uint32_t total_width;
    uint32_t active_mode;
    uint32_t height;
    uint32_t option_bits;
    uint32_t filter_a;
    uint32_t filter_r;
    uint32_t filter_g;
    uint32_t filter_b;
    uint32_t shift_bits;
    int32_t shift;
    gaddr info;
    uint64_t value64;
    uint32_t value32;

    /* The -O0 prologue spills a0..a3 to the caller's home slots. */
    GVAR(uint32_t, frame + 0x78u) = device;
    GVAR(uint32_t, frame + 0x7Cu) = mode;
    GVAR(uint32_t, frame + 0x80u) = device_code;
    GVAR(uint32_t, frame + 0x84u) = pipe_count;

    if (device == 0u || sst1init_hw_8010d18c(device) == 0u)
        goto done;

    if (profile == 0u) {
        profile = sst1init_hw_8010fdc0(mode, device_code);
        if (profile == 0u)
            goto done;
    }

    info = GVAR(gaddr, 0x8021D404u);
    if (pipe_count < 2u || pipe_count > 3u || requested_extra > 1u)
        goto done;

    if (GVAR(uint32_t, info + 0x68u) == 1u)
        max_buffer = 0x100u;
    else if (GVAR(uint32_t, info + 0x68u) == 2u)
        max_buffer = 0x200u;
    else
        max_buffer = 0x400u;
    if (GVAR(uint32_t, info + 0xBCu) != 0u)
        max_buffer <<= 1;

    profile_width = GVAR(uint32_t, profile + 0x28u);
    if (pipe_count == 2u && extra == 0u && profile_width * 3u < max_buffer)
        extra = 1u;
    if ((pipe_count + extra) * profile_width > max_buffer)
        goto done;

    GVAR(uint32_t, info + 0x2Cu) = 0u;
    if (GVAR(uint32_t, info + 0x2Cu) != 0u &&
        GVAR(uint32_t, profile + 0x34u) == 0u)
        GVAR(uint32_t, info + 0x2Cu) = 0u;
    if (GVAR(uint32_t, info + 0x2Cu) == 0u &&
        GVAR(uint32_t, profile + 0x38u) == 0u)
        GVAR(uint32_t, info + 0x2Cu) = 1u;
    if (profile_override == 0u && GVAR(uint32_t, info + 0xBCu) != 0u &&
        GVAR(float, profile + 0x40u) > 90.0f)
        GVAR(uint32_t, info + 0x2Cu) = 1u;
    active_mode = GVAR(uint32_t, info + 0x2Cu);

    value64 = sst1init_hw_dd50_read(device, 0x214u);
    sst1init_hw_dd50_write(device, 0x214u, value64 | 0x100u);
    sst1init_hw_dd50_write(device, 0x220u,
        ((uint64_t)GVAR(uint32_t, profile + 4u) << 16) |
        GVAR(uint32_t, profile + 0u));
    sst1init_hw_dd50_write(device, 0x224u,
        ((uint64_t)GVAR(uint32_t, profile + 0xCu) << 16) |
        GVAR(uint32_t, profile + 8u));
    sst1init_hw_dd50_write(device, 0x208u,
        ((uint64_t)GVAR(uint32_t, profile + 0x14u) << 16) |
        GVAR(uint32_t, profile + 0x10u));
    sst1init_hw_dd50_write(device, 0x20Cu,
        ((uint64_t)GVAR(uint32_t, profile + 0x1Cu) << 16) |
        (GVAR(uint32_t, profile + 0x18u) - 1u));

    GVAR(uint32_t, info + 0x30u) = GVAR(uint32_t, profile + 0x18u);
    GVAR(uint32_t, info + 0x34u) = GVAR(uint32_t, profile + 0x1Cu);
    GVAR(uint32_t, info + 0x38u) = GVAR(uint32_t, profile + 0x20u);
    GVAR(uint32_t, info + 0x3Cu) = pipe_count;
    GVAR(uint32_t, info + 0x40u) = extra;
    GVAR(uint32_t, info + 0x44u) = profile_width;
    GVAR(uint32_t, info + 0x48u) = GVAR(uint32_t, profile + 0x2Cu);
    GVAR(gaddr, info + 0x4Cu) = profile;

    (void)sst1init_hw_8010f830(device, profile,
        GVAR(uint32_t, info + 0x68u) == 4u ? 1u : 0u);
    if (sst1init_hw_80112848(device) == 0u)
        goto done;

    height = GVAR(uint32_t, profile + 0x30u);
    if (GVAR(uint32_t, info + 0x64u) < 0x2Du)
        height -= 4u;
    value32 = (uint32_t)sst1init_hw_dd50_read(device, 0x21Cu);
    sst1init_hw_dd50_write(device, 0x21Cu,
                           (value32 & 0xFFFFFFC1u) | (height << 1));
    sst1init_hw_dd50_flush(device);
    value32 = (uint32_t)sst1init_hw_dd50_read(device, 0x21Cu);
    sst1init_hw_dd50_write(device, 0x21Cu,
        (value32 & 0x003FFFFFu) |
        ((GVAR(uint32_t, profile + 0x1Cu) - 1u) * 0x400000u));
    sst1init_hw_dd50_flush(device);
    sst1init_hw_dd50_flush(device);

    value64 = sst1init_hw_dd50_read(device, 0x200u);
    sst1init_hw_dd50_write(device, 0x200u,
                           value64 & UINT64_C(0xFFFFFFFFF0000003));
    sst1init_hw_dd50_flush(device);
    if (GVAR(uint32_t, info + 0x68u) == 1u)
        value64 = sst1init_hw_dd50_read(device, 0x200u) | 0x3FC0000u;
    else if (GVAR(uint32_t, info + 0x68u) == 2u)
        value64 = sst1init_hw_dd50_read(device, 0x200u) | 0x7FC0000u;
    else
        value64 = sst1init_hw_dd50_read(device, 0x200u) | 0xFFC0000u;
    sst1init_hw_dd50_write(device, 0x200u, value64);
    sst1init_hw_dd50_flush(device);

    if (sst1init_hw_8010f390(device, pipe_count, extra) == 0u)
        goto done;
    total_width = (pipe_count + extra) * profile_width;
    value32 = (uint32_t)sst1init_hw_dd50_read(device, 0x200u);
    sst1init_hw_dd50_write(device, 0x200u,
                           value32 | (total_width * 0x100u));
    sst1init_hw_dd50_flush(device);
    value64 = sst1init_hw_dd50_read(device, 0x200u);
    sst1init_hw_dd50_write(device, 0x200u, value64 | 0x5Cu);
    sst1init_hw_dd50_flush(device);
    value64 = sst1init_hw_dd50_read(device, 0x210u);
    sst1init_hw_dd50_write(device, 0x210u,
                           (value64 & UINT64_C(0xFFFFFFFFFFFFF83F)) | 0x340u);
    sst1init_hw_dd50_flush(device);

    GVAR(uint32_t, info + 0x54u) = 1u;
    shift_bits = (max_buffer - (total_width + 1u)) * 0xFFFFFE00u + 0x10000u;
    shift = (int32_t)shift_bits >> 5;
    if (shift < 0x101)
        shift = 0x100;
    else if (shift > 0x7FF)
        goto done;
    GVAR(uint32_t, info + 0xD4u) = ((uint32_t)shift << 5) | 0x1Fu;
    value32 = (uint32_t)sst1init_hw_dd50_read(device, 0x210u);
    sst1init_hw_dd50_write(device, 0x210u,
        (value32 & 0x8000183Fu) | ((uint32_t)shift << 14) | 0x6C002340u);

    option_bits = 0u;
    if ((GVAR(uint32_t, profile + 0x24u) & 1u) != 0u) option_bits |= 0x00100000u;
    if ((GVAR(uint32_t, profile + 0x24u) & 2u) != 0u) option_bits |= 0x00200000u;
    if ((GVAR(uint32_t, profile + 0x24u) & 4u) != 0u) option_bits |= 0x00800000u;
    if ((GVAR(uint32_t, profile + 0x24u) & 8u) != 0u) option_bits |= 0x01000000u;
    if (active_mode == 0u) {
        value64 = sst1init_hw_dd50_read(device, 0x214u);
        sst1init_hw_dd50_write(device, 0x214u,
            (value64 & UINT64_C(0xFFFFFFFF818001FF)) | 0x2041E000u);
        value32 = (uint32_t)sst1init_hw_dd50_read(device, 0x244u);
        sst1init_hw_dd50_write(device, 0x244u, value32 | option_bits | 0x3800u);
        sst1init_hw_dd50_flush(device);
        value64 = sst1init_hw_dd50_read(device, 0x214u);
        sst1init_hw_dd50_write(device, 0x214u, value64 | 0x2000000u);
        sst1init_hw_dd50_write(device, 0x230u, 0x80408u);
    } else {
        value64 = sst1init_hw_dd50_read(device, 0x214u);
        sst1init_hw_dd50_write(device, 0x214u,
            (value64 & UINT64_C(0xFFFFFFFF818001FF)) | 0x2031E000u);
        sst1init_hw_dd50_flush(device);
        value32 = (uint32_t)sst1init_hw_dd50_read(device, 0x244u);
        sst1init_hw_dd50_write(device, 0x244u, value32 | option_bits);
    }

    switch (GVAR(uint32_t, info + 0x28u)) {
    case 3u:
        if (GVAR(uint32_t, info + 0x64u) < 0x51u) {
            filter_a = 5u; filter_r = 7u; filter_g = 8u; filter_b = 8u;
        } else {
            filter_a = 4u; filter_r = 6u; filter_g = 7u; filter_b = 7u;
        }
        break;
    case 2u:
        filter_a = 4u; filter_r = 6u; filter_g = 6u; filter_b = 6u;
        break;
    case 0x13u:
        filter_a = 4u; filter_r = 5u; filter_g = 6u; filter_b = 7u;
        break;
    default:
        filter_a = 4u; filter_r = 6u; filter_g = 6u; filter_b = 6u;
        break;
    }
    value32 = (uint32_t)sst1init_hw_dd50_read(device, 0x21Cu);
    sst1init_hw_dd50_write(device, 0x21Cu,
                           (value32 & 0xFFFE1FFFu) | (filter_a << 13));
    sst1init_hw_dd50_flush(device);
    GVAR(uint32_t, info + 0xACu) =
        (GVAR(uint32_t, info + 0xACu) & 0xFFFF0FFFu) | (filter_r << 12);
    GVAR(uint32_t, info + 0xB0u) =
        (GVAR(uint32_t, info + 0xB0u) & 0xFFFF0FFFu) | (filter_g << 12);
    GVAR(uint32_t, info + 0xB4u) =
        (GVAR(uint32_t, info + 0xB4u) & 0xFFFF0FFFu) | (filter_b << 12);

    (void)sst1init_800fc438(device);
    uint64_t probe_128f0 = sst1init_hw_801128f0(device);
    if (probe_128f0 == 0u)
        goto done;
    gdl_guest_regs f6dc_regs = { 0 };
    f6dc_regs.a[0] = device;
    f6dc_regs.a[1] = active_mode;
    f6dc_regs.a64[0] = (uint64_t)(int64_t)(int32_t)device;
    f6dc_regs.a64[1] = active_mode;
    f6dc_regs.a64_mask = 3u;
    gdl_guest_call_at(0x8010F6DCu, &f6dc_regs, probe_128f0,
                      0x8010EE88u, frame);
    if (f6dc_regs.v0_64 == 0u)
        goto done;
    if (GVAR(uint32_t, 0x8021D418u) == 1u) {
        if (sst1init_hw_80113630(device,
            GVAR(uint32_t, info + 0x30u), GVAR(uint32_t, info + 0x34u),
            GVAR(uint32_t, info + 0x38u), active_mode) == 0u)
            goto done;
    } else {
        uint32_t scale = GVAR(uint32_t, profile +
                              (active_mode == 0u ? 0x40u : 0x3Cu));
        if (sst1init_hw_8010f9dc(device, scale) == 0u)
            goto done;
    }

    (void)sst1init_hw_dd50_call1(0x80010F40u, 1000u);
    value64 = sst1init_hw_dd50_read(device, 0x214u);
    sst1init_hw_dd50_write(device, 0x214u,
                           value64 & UINT64_C(0xFFFFFFFFFFFFFEFF));
    sst1init_hw_dd50_flush(device);
    value64 = sst1init_hw_dd50_read(device, 0x218u);
    sst1init_hw_dd50_write(device, 0x218u, value64 | 0x400000u);
    sst1init_hw_dd50_flush(device);
    if (sst1init_hw_dd50_call1(0x80110874u,
                               sst1init_hw_dd50_addr(device, 0u)) == 0u)
        goto done;

    if (GVAR(uint32_t, info + 0x68u) == 1u)
        max_buffer = 0x100u;
    else if (GVAR(uint32_t, info + 0x68u) == 2u)
        max_buffer = 0x200u;
    else
        max_buffer = 0x400u;
    sst1init_hw_dd50_write(device, 0x2F0u, 0u);
    sst1init_hw_dd50_write(device, 0x2E4u, 0u);
    sst1init_hw_dd50_write(device, 0x2E8u,
        ((uint64_t)(max_buffer - 1u) << 16) | 0x1FFu);
    sst1init_hw_dd50_write(device, 0x2F8u,
                           UINT64_C(0xFFFFFFFF80000003));
    (void)sst1init_800fb934(device);
    sst1init_hw_dd50_write(device, 0x120u, 3u);
    if (initialize_display == 1u) {
        (void)sst1init_800fc2d0(device, 0u);
        (void)sst1init_hw_80110504(device);
        if (GVAR(uint32_t, info + 0x6Cu) == 0u) {
            GVAR(uint32_t, info + 0x6Cu) = 1u;
            (void)sst1init_hw_dd50_call4_u32(0x80105F4Cu, device,
                0x3F800000u, 0x3F800000u, 0x3F800000u);
            GVAR(uint32_t, info + 0x6Cu) = 0u;
        } else {
            (void)sst1init_hw_dd50_call4_u32(0x80105F4Cu, device,
                GVAR(uint32_t, info + 0x70u), GVAR(uint32_t, info + 0x74u),
                GVAR(uint32_t, info + 0x78u));
        }
    }
    (void)sst1init_800fb934(device);
    value32 = (uint32_t)sst1init_hw_dd50_read(device, 0u);
    if ((value32 & 0x70000000u) != 0u)
        (void)sst1init_800fc114(device);

    info = GVAR(gaddr, 0x8021D404u);
    if (sst1init_800fb340(
        GVAR(uint32_t, 0x80150900u), GVAR(uint32_t, 0x80150904u),
        GVAR(uint32_t, 0x80150908u), GVAR(uint32_t, 0x8021D40Cu),
        info + 0xB8u) == 0u)
        goto done;
    if (GVAR(uint32_t, info + 0xBCu) != 0u)
        (void)sst1init_hw_8010f5b8(device, 0u);
    result = 1u;

done:
    gdl_guest_frame_release();
    return result;
}
