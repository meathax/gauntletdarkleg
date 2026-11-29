#include <stdint.h>
#include "gdl_guest.h"

#define TIMEKEEPER_STATE_BASE 0x80210068u
#define TIMEKEEPER_BUFFER_SWAP 0x800FEF34u

#define TIMEKEEPER_SWAP_CALLBACK 0x8021D3C8u
#define TIMEKEEPER_BUFFER_PENDING 0x800FF04Cu

extern int64_t timekeeper_800dd200(void);

static int64_t timekeeper_sign_extend_word(uint32_t value)
{
    return (int64_t)(int32_t)value;
}

/* 0x800DD224: advance the pending-swap counter and dispatch one swap unless
 * the signed state word is negative. Keep the original 0x18 frame live across
 * the guest call so the helper runs at the same stack pointer. */
void timekeeper_800dd224(void)
{
    (void)gdl_guest_frame(0x18u);

    uint32_t state = GVAR(uint32_t, TIMEKEEPER_STATE_BASE + 0x18u);
    if ((int32_t)state >= 0) {
        GVAR(uint32_t, TIMEKEEPER_STATE_BASE + 0x20u) += 1u;
        gdl_guest_regs regs = {0};
        regs.a[0] = state;
        gdl_guest_call(TIMEKEEPER_BUFFER_SWAP, &regs);
    }

    gdl_guest_frame_release();
}

/* 0x800DD2B8: update one pending swap while the interval is positive, or
 * advance the current frame immediately when the interval is nonpositive.
 * A nonzero dynamic callback runs in the original 0x20 guest frame. */
int64_t timekeeper_800dd2b8(uint64_t a0)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    (void)gdl_guest_frame(0x20u);
    gaddr state = (gaddr)timekeeper_800dd200();
    int32_t interval = (int32_t)GVAR(uint32_t, state + 0x18u);
    int update = interval <= 0;
    uint32_t pending_delta = 0u;
    int callback_uses_incoming_a0 = 0;
    int64_t result = 0;

    if (interval > 0) {
        pending_delta = GVAR(uint32_t, state + 0x20u) -
                        GVAR(uint32_t, state + 0x24u);
        if (pending_delta != 0u) {
            gdl_guest_regs pending = {0};
            gdl_guest_call(TIMEKEEPER_BUFFER_PENDING, &pending);
            if ((int32_t)pending.v0 < (int32_t)pending_delta) {
                GVAR(uint32_t, state + 0x24u) += 1u;
                update = 1;
                callback_uses_incoming_a0 = 1;
            }
        } else {
            uint32_t elapsed = GVAR(uint32_t, state + 0x10u) -
                               GVAR(uint32_t, state + 0x14u);
            uint32_t half_plus_one = ((uint32_t)interval +
                                      ((uint32_t)interval >> 31)) >> 1;
            half_plus_one += 1u;
            uint32_t elapsed_threshold = (uint32_t)interval + half_plus_one;
            if ((int32_t)elapsed < (int32_t)elapsed_threshold) {
                result = (int64_t)half_plus_one;
            } else {
                GVAR(uint32_t, state + 0x1Cu) += 1u;
                update = 1;
            }
        }
    }

    if (update) {
        GVAR(uint32_t, state + 0x0Cu) += 1u;
        if ((int32_t)GVAR(uint32_t, state + 0x18u) > 0) {
            gaddr callback = GVAR(gaddr, TIMEKEEPER_SWAP_CALLBACK);
            if (callback != 0u) {
                gdl_guest_regs regs = {0};
                if (callback_uses_incoming_a0) {
                    regs.a[0] = (uint32_t)a0;
                    regs.a64[0] = a0;
                    regs.a64_mask = 1u;
                } else {
                    regs.a[0] = GVAR(uint32_t, state + 0x10u);
                }
                gdl_guest_call(callback, &regs);
            }
        }
        uint32_t current = GVAR(uint32_t, state + 0x10u);
        GVAR(uint32_t, state + 0x14u) = current;
        result = timekeeper_sign_extend_word(current);
    }

    gdl_guest_frame_release();
    return result;
}
