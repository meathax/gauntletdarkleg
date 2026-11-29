/* Raw DCS operator-menu wrapper at 0x800D7854. */
#include "audio/dcs_run_menu_setup_7854.h"

#include "gdl_guest.h"
#include "os/os_b.h"

enum {
    DCS7854_MENU = 0x800C9A10u,
    DCS7854_MENU_TITLE = 0x8013F428u,
    DCS7854_FRAME_SIZE = 0x18u
};

static uint64_t dcs7854_run_menu(void)
{
    gdl_guest_regs regs = { 0 };
    regs.a[0] = DCS7854_MENU_TITLE;
    regs.a[1] = 8u;
    regs.a[2] = 0u;
    regs.a[3] = 0u;
    regs.a64[0] = (uint64_t)(int64_t)(int32_t)DCS7854_MENU_TITLE;
    regs.a64[1] = 8u;
    regs.a64[2] = 0u;
    regs.a64[3] = 0u;
    regs.a64_mask = 0xFu;
    gdl_guest_call(DCS7854_MENU, &regs);
    return regs.v0_64;
}

uint64_t DcsRunMenuSetup7854(void)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    (void)gdl_guest_frame(DCS7854_FRAME_SIZE);
    kernel_sync_800e7ce0(0xF0Fu, 0x1Eu, 0xFu);
    const uint64_t menu_result = dcs7854_run_menu();
    kernel_sync_800e7ce0(0u, 0u, 0u);
    gdl_guest_frame_release();
    return menu_result;
}
