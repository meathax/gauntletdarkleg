/* Variable time step. */
#include "gdl_fp.h"
#include "gdl_game.h"
#include <string.h>
#include "engine/guest_fp_ops.h"   /* FP instructions reported at their raw PCs (precise FP traps) */

/* 0x8006720C
 * Compute the time step of this logic frame from the game clock.  A step
 * longer than 0.2 s (a load, a stall) is replaced by 1/30 s.  A zero or
 * negative step keeps a rate of 1. */
void FrameTimeUpdate(void)
{
    float dt = gfp_sub(GVAR(float, G_GAME_TIME), GVAR(float, G_GAME_TIME_PREV), 0x8006721Cu);
    const int short_step = gfp_le(dt, 0.2f, 0x80067230u);   /* compared before the store (its delay slot) */

    GVAR(float, G_DT) = dt;
    if (short_step) {
        float rate = 1.0f;
        if (gfp_lt(0.0f, dt, 0x80067248u))
            rate = gfp_div(1.0f, dt, 0x80067250u);
        GVAR(float, G_INV_DT) = rate;
    } else {
        uint32_t thirtieth = 0x3D088889u; /* 0.033333335 */
        memcpy(GPTR(float, G_DT), &thirtieth, 4);
        GVAR(float, G_INV_DT) = 30.0f;
    }
    GVAR(float, G_GAME_TIME_PREV) = GVAR(float, G_GAME_TIME);
}
