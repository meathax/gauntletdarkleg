/* MB renderer, frame level: reset between scenes, the loop over the four
 * views, the heading of the view, and the wait for room in the Voodoo FIFO. */
#include "gdl_fp.h"
#include "mb_core.h"
#include "mb_draw.h"
#include "mb_tree.h"
#include "libm/gdl_libm.h"
#include "math/gdl_math.h"

#define FN_STATUS_LED_CALL 0x800B382Cu /* StatusLed(code, mask): the C version is StatusLed in mb_draw_led.c; the harness models the routine */

/* 0x800A1614
 * Remember the heading of the view: the yaw of direction vector v plus pi,
 * as sine and cosine (used to turn billboards and particles to the view). */
void MBViewHeadingSinCos(const float *v)
{
    float yaw, pitch;
    const float pi = gdl_bits_float(0x40490FDBu);
    float s, c;

    VecToYawPitch(v, &yaw, &pitch);
    s = gdl_sinf(yaw + pi);
    GVAR(float, G_MB_HEADING_SIN) = s;
    c = gdl_cosf(yaw + pi);
    GVAR(float, G_MB_HEADING_COS) = c;
}

/* 0x800A2604
 * Remove a node and everything below it from the scene tree. */
void MBRemoveNodeWithChildren(gaddr node)
{
    MBRemoveNode(node, 1);
}

/* 0x800A493C
 * Wait until the Voodoo FIFO has room (more than 0x8004 free entries in the
 * status word, bits 12..27) and add the CP0 Count ticks spent waiting to the
 * frame statistics.  Returns 0. */
int32_t MBFifoThrottleWait(void)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    uint32_t start = gdl_call_i4(FN_READ_CP0_COUNT, 0, 0, 0, 0);
    uint32_t status;
    uint32_t end;

    do {
        gdl_call_i4(FN_GR_SST_STATUS, 0, 0, 0, 0);
        status = gdl_call_i4(FN_GR_SST_STATUS, 0, 0, 0, 0);
    } while (!(0x8004u < ((status >> 12) & 0xFFFFu)));
    end = gdl_call_i4(FN_READ_CP0_COUNT, 0, 0, 0, 0);
    GVAR(uint32_t, MBC_STAT_FIFO_WAIT_TICKS) = GVAR(uint32_t, MBC_STAT_FIFO_WAIT_TICKS) + (end - start);
    return 0;
}

/* 0x800A61FC
 * Draw the four views in turn (only those with their active word set).  The
 * lights and the heading are set up for each view first.  Stops and returns
 * 1 as soon as MBDrawView reports an abort; returns 0 when all four were
 * drawn.  The current-view pointer is left on the first view. */
int32_t MBDrawAllViews(void)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    int32_t i;

    gdl_guest_frame(0x20); /* the original's frame: the drawing routines below store pointers into the stack */
    MBBindDefaultTexture();
    GVAR(gaddr, G_MB_CUR_VIEW) = G_MB_VIEWS;
    for (i = 0; i < MB_VIEW_COUNT; i++) {
        gaddr view = G_MB_VIEWS + (uint32_t)i * sizeof(MBView);
        MBView *v = GPTR(MBView, view);

        GVAR(gaddr, G_MB_CUR_VIEW) = view;
        if (v->active != 0) {
            MBLightsToView(v->cam_matrix);
            MBViewHeadingSinCos(&v->cam_matrix[6]); /* the third column of the camera matrix */
            if (MBDrawView() != 0) {
                gdl_guest_frame_release();
                return 1;
            }
        }
    }
    GVAR(gaddr, G_MB_CUR_VIEW) = G_MB_VIEWS;
    gdl_guest_frame_release();
    return 0;
}

/* 0x800A6388
 * Re-initialise after the video window was re-opened (after an abort): open
 * the Glide window again and restore the default render state. */
void MBReinitAfterAbort(void)
{
    gdl_call_i4(FN_GLIDE_OPEN_WINDOW, 0, 0, 0, 0);
    MBDefaultRenderState();
}

/* 0x800A63AC
 * Reset the renderer for a new scene: status LED, statistics, the 1/sqrt
 * table, the scene tree, screen size, views, lights, depth function, clear
 * colour, the assembly-path context and the render state; restart the frame
 * counters. */
void MBRendererReset(void)
{
    GVAR(uint32_t, MBC_FLAG_D1FC) = 0;
    gdl_call_i4(FN_STATUS_LED_CALL, 0xBD, 1, 0, 0);
    GVAR(uint32_t, G_MB_FRAMES_DRAWN_C) = 0;
    MBResetStats();
    InvSqrtTableInit();
    MBInitTree(-1, -1);
    MBSetScreenSize(GVAR(int32_t, MBC_SCREEN_WIDTH), GVAR(int32_t, MBC_SCREEN_HEIGHT));
    MBInitViews();
    MBLightsInit();
    MBSetDepthFunc(3);
    MBSetClearColor(0, 0, 0);
    MBAsmCtxInit();
    MBDefaultRenderState();
    GVAR(uint32_t, MBC_FRAME_END) = gdl_call_i4(FN_READ_CP0_COUNT, 0, 0, 0, 0);
    GVAR(uint32_t, MBC_FRAME_COUNT) = 0;
    gdl_call_i4(FN_STATUS_LED_CALL, 0x8C, 1, 0, 0);
    MBSetClearColor(0, 0, 0);
}
