#include <stdint.h>

#include "engine/gdl_engine.h"
#include "gdl_guest.h"

/* 0x800DD828: default frame-delay callback (installed by DD944 when no
 * callback is registered at 0x8021D32C).
 *
 * It waits until the Glide swap queue is empty, then, while the frame counter
 * at 0x8021D294 has not advanced, polls the video interrupt test; when that
 * reports no interrupt it runs the deferred EEPROM update and the memory-test
 * refresh itself and counts the missed interrupt.  Finally, when the screen
 * count at 0x80210080 is not negative, it selects each screen in turn, draws
 * the diagnostic overlay layers selected by the flags at 0x802100D4 and
 * reselects screen 0.
 *
 * Callees run as guest code at the original frame with the live argument and
 * callee-saved registers the raw body leaves in place. */

#define TK_DD828_FRAME_COUNTER 0x8021D294u /* incremented by the vertical-blank handler */
#define TK_DD828_MISSED_IRQS   0x802100D8u
#define TK_DD828_SCREEN_COUNT  0x80210080u /* 0x80210068 + 0x18 */
#define TK_DD828_OVERLAY_FLAGS 0x802100D4u
#define TK_DD828_CLEAR_COLOUR  0x802100DCu

#define FN_GR_BUFFER_PENDING   0x80102440u /* FUN_80102440, src/glide/gsst.c */
#define FN_VIDEO_IRQ_TEST      0x800DF110u /* video_800df110 */
#define FN_EEPROM_SCHEDULE     0x800CAB08u /* eeprom_schedule_update */
#define FN_MEMTEST_REFRESH     0x800E75A8u /* memory_tests_800e75a8 */
#define FN_GR_SST_SELECT       0x80105510u /* grSstSelect */
#define FN_DIAG_LFB_TEXT       0x800E031Cu /* DiagLfbText */
#define FN_TK_GLIDE_OVERLAY    0x800DD224u /* timekeeper_800dd224 */
#define FN_GR_BUFFER_CLEAR     0x800FEB7Cu /* grBufferClear */

typedef struct timekeeper_dd828_live {
    uint64_t a[4];
    uint64_t s[3];
} timekeeper_dd828_live;

static uint64_t timekeeper_dd828_sx32(uint32_t x)
{
    return (uint64_t)(int64_t)(int32_t)x;
}

/* JAL from the raw body: return PC is the JAL address + 8. */
static uint64_t timekeeper_dd828_call(gaddr target, gaddr retpc, gaddr frame,
                                      uint64_t r2, timekeeper_dd828_live *live)
{
    gdl_guest_regs regs = {0};
    for (unsigned i = 0u; i < 4u; ++i)
        regs.a64[i] = live->a[i];
    regs.a64_mask = 15u;
    regs.capture_a64 = 1u;
    regs.use_s0_64 = 1u;
    regs.s0_64 = live->s[0];
    regs.use_s1_64 = 1u;
    regs.s1_64 = live->s[1];
    regs.use_s2_64 = 1u;
    regs.s2_64 = live->s[2];
    gdl_guest_call_at(target, &regs, r2, retpc, frame);
    for (unsigned i = 0u; i < 4u; ++i)
        live->a[i] = regs.a64[i];
    live->s[0] = regs.s0_64;
    live->s[1] = regs.s1_64;
    live->s[2] = regs.s2_64;
    return regs.v0_64;
}

uint64_t timekeeper_800dd828(void)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    const gaddr frame = gdl_guest_frame(0x20u);
    const uint64_t entry_s0 = gdl_guest_gpr_read64(16u);
    const uint64_t entry_s1 = gdl_guest_gpr_read64(17u);
    const uint64_t entry_s2 = gdl_guest_gpr_read64(18u);
    const uint64_t entry_ra = gdl_guest_gpr_read64(31u);
    timekeeper_dd828_live live = {
        { gdl_guest_gpr_read64(4u), gdl_guest_gpr_read64(5u),
          gdl_guest_gpr_read64(6u), gdl_guest_gpr_read64(7u) },
        { entry_s0, entry_s1, entry_s2 }
    };
    GVAR(uint32_t, frame + 0x10u) = (uint32_t)entry_s0;
    GVAR(uint32_t, frame + 0x14u) = (uint32_t)entry_s1;
    GVAR(uint32_t, frame + 0x18u) = (uint32_t)entry_s2;
    GVAR(uint32_t, frame + 0x1Cu) = (uint32_t)entry_ra;

    /* S0: frame count when the wait started. */
    live.s[0] = timekeeper_dd828_sx32(GVAR(uint32_t, TK_DD828_FRAME_COUNTER));

    /* Wait for the Glide swap queue to drain. */
    uint64_t r2 = timekeeper_dd828_sx32(0x80220000u);
    do {
        r2 = timekeeper_dd828_call(FN_GR_BUFFER_PENDING, 0x800DD84Cu, frame, r2, &live);
    } while (r2 != 0u);

    if (live.s[0] == timekeeper_dd828_sx32(GVAR(uint32_t, TK_DD828_FRAME_COUNTER))) {
        live.s[1] = timekeeper_dd828_sx32(0x80210000u);
        live.s[2] = timekeeper_dd828_sx32(0x80220000u);
        r2 = timekeeper_dd828_sx32(0x80210000u);
        for (;;) {
            /* No vertical blank yet: ask the video code whether one is pending. */
            live.a[0] = 1u;
            r2 = timekeeper_dd828_call(FN_VIDEO_IRQ_TEST, 0x800DD870u, frame, r2, &live);
            if (r2 == 0u) {
                /* No interrupt is coming: do the per-frame work here. */
                r2 = timekeeper_dd828_call(FN_EEPROM_SCHEDULE, 0x800DD880u, frame, r2, &live);
                (void)timekeeper_dd828_call(FN_MEMTEST_REFRESH, 0x800DD888u, frame, r2, &live);
                GVAR(uint32_t, TK_DD828_MISSED_IRQS) += 1u;
                break;
            }
            r2 = timekeeper_dd828_sx32(GVAR(uint32_t, TK_DD828_FRAME_COUNTER));
            if (live.s[0] != r2)
                break;
        }
    }

    r2 = timekeeper_dd828_sx32(GVAR(uint32_t, TK_DD828_SCREEN_COUNT));
    if ((int64_t)r2 < 0) {
        live.s[0] = 0u;
    } else {
        live.s[1] = timekeeper_dd828_sx32(0x80210000u);
        live.s[2] = timekeeper_dd828_sx32(0x80210000u);
        /* One pass per screen; this build has a single screen (index 0). */
        for (live.s[0] = 0u; (int64_t)live.s[0] <= 0; ) {
            live.a[0] = live.s[0];
            (void)timekeeper_dd828_call(FN_GR_SST_SELECT, 0x800DD8C8u, frame, r2, &live);
            r2 = GVAR(uint32_t, TK_DD828_OVERLAY_FLAGS) & 1u;
            if (r2 != 0u) {
                live.a[0] = 0u;
                (void)timekeeper_dd828_call(FN_DIAG_LFB_TEXT, 0x800DD8E0u, frame, r2, &live);
            }
            r2 = GVAR(uint32_t, TK_DD828_OVERLAY_FLAGS) & 2u;
            if (r2 != 0u)
                (void)timekeeper_dd828_call(FN_TK_GLIDE_OVERLAY, 0x800DD8F8u, frame, r2, &live);
            r2 = GVAR(uint32_t, TK_DD828_OVERLAY_FLAGS) & 4u;
            if (r2 != 0u) {
                live.a[0] = timekeeper_dd828_sx32(GVAR(uint32_t, TK_DD828_CLEAR_COLOUR));
                live.a[1] = 0u;
                live.a[2] = 0xFFFFu;
                r2 = timekeeper_dd828_call(FN_GR_BUFFER_CLEAR, 0x800DD918u, frame, r2, &live);
            }
            live.s[0] = timekeeper_dd828_sx32((uint32_t)live.s[0] + 1u);
        }
        live.a[0] = 0u;
        r2 = timekeeper_dd828_call(FN_GR_SST_SELECT, 0x800DD92Cu, frame, r2, &live);
    }

    gdl_guest_gpr_out_set(16u, timekeeper_dd828_sx32((uint32_t)entry_s0));
    gdl_guest_gpr_out_set(17u, timekeeper_dd828_sx32((uint32_t)entry_s1));
    gdl_guest_gpr_out_set(18u, timekeeper_dd828_sx32((uint32_t)entry_s2));
    gdl_guest_gpr_out_set(31u, timekeeper_dd828_sx32((uint32_t)entry_ra));
    gdl_guest_frame_release();
    return r2;
}
