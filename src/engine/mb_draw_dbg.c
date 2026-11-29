/* MB renderer, mesh drawing: the debug pages.  MBDebugPageControl is the controller state machine of the
 * renderer debug pages (the page number is G_MB_DEBUG_PAGE, a button chord steps it); MBMeshInspect walks a model
 * stream for the debug menu. */
#include "gdl_fp.h"
#include "mb_draw.h"

#define U32(a) GVAR(uint32_t, (a))

#define G_PAD_BITS 0x8015742Cu   /* u32: buttons of the debug controller (bit 8 = one trigger, 0x800/0x1000/0x20000000 = chord keys) */
#define G_PAD_ENABLE 0x80157430u /* u32: non-zero while the debug controller is read */
#define FN_MB_DRAW_MODE_C 0x800B00ACu /* installs the C walkers and clipper (0x800B6998, 0x800B6BFC, 0x800BA818) */
#define FN_MB_DRAW_MODE_ASM 0x800B00FCu /* installs the assembly walkers (0x800C3718, 0x800C2A08, 0x800C1AC0) */

/* 0x800B3680
 * Step the debug page.  The chord 0xF0 returns to page 1.  Page 0 (off): chord 0x10C0 switches the mesh
 * walkers (C walkers when key 0x800 is held, assembly walkers otherwise).  Pages -1/2/3/6 (waiting): key 0x800
 * goes back to page (trigger - 1), key 0x1000 to page trigger + 6, key 0x20000000 to page trigger + 3, otherwise
 * page 2 with the trigger up and page 0 with it down.  Pages 1/4/7 advance when all buttons are up; pages 5/8 go
 * back to page 1 on a button.  G_DEBUG_STEP_LOCK is cleared by the pages that are not stepping. */
void MBDebugPageControl(void)
{
    uint32_t pad = U32(G_PAD_BITS), trig = (pad >> 8) & 1;

    if (U32(G_PAD_ENABLE) == 0)
        return;
    if ((pad & 0xF0u) == 0xF0u)
        U32(G_MB_DEBUG_PAGE) = 1;
    switch (U32(G_MB_DEBUG_PAGE)) {
    case 0:
        pad = U32(G_PAD_BITS);
        if ((pad & 0x10C0u) == 0x10C0u) {
            if (pad & 0x800u)
                gdl_call_i4(FN_MB_DRAW_MODE_C, 0, 0, 0, 0);
            else
                gdl_call_i4(FN_MB_DRAW_MODE_ASM, 0, 0, 0, 0);
        }
        U32(G_DEBUG_STEP_LOCK) = 0;
        break;
    case 1:
    case 4:
    case 7:
        if ((U32(G_PAD_BITS) & 0x200019F0u) == 0)
            U32(G_MB_DEBUG_PAGE) = U32(G_MB_DEBUG_PAGE) + 1;
        U32(G_DEBUG_STEP_LOCK) = 1;
        break;
    case 5:
    case 8:
        if (U32(G_PAD_BITS) & 0x20001900u)
            U32(G_MB_DEBUG_PAGE) = 1;
        U32(G_DEBUG_STEP_LOCK) = 1;
        break;
    case -1:
    case 2:
    case 3:
    case 6:
        pad = U32(G_PAD_BITS);
        if (pad & 0x800u) {
            U32(G_MB_DEBUG_PAGE) = trig - 1;
            U32(G_DEBUG_STEP_LOCK) = 0;
        } else if (pad & 0x1000u) {
            U32(G_MB_DEBUG_PAGE) = trig + 6;
            U32(G_DEBUG_STEP_LOCK) = 1;
        } else if (pad & 0x20000000u) {
            U32(G_MB_DEBUG_PAGE) = trig + 3;
            U32(G_DEBUG_STEP_LOCK) = 1;
        } else if (trig == 0) {
            U32(G_MB_DEBUG_PAGE) = 2;
            U32(G_DEBUG_STEP_LOCK) = 1;
        } else {
            U32(G_MB_DEBUG_PAGE) = 0;
            U32(G_DEBUG_STEP_LOCK) = 0;
        }
        break;
    default:
        U32(G_MB_DEBUG_PAGE) = 0;
        U32(G_DEBUG_STEP_LOCK) = 0;
        break;
    }
}
