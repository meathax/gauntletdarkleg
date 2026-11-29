#include "glide/glide_hw.h"
#include "gdl_guest.h"

#include <stdint.h>

static uint64_t hwacc_read_word(gaddr address)
{
    gdl_guest_regs regs = { 0 };
    regs.a[0] = address;
    gdl_guest_call(0x800FCAC0u, &regs);
    return regs.v0_64;
}

static uint64_t hwacc_write_word32(gaddr address, uint32_t value)
{
    gdl_guest_regs regs = { 0 };
    regs.a[0] = address;
    regs.a[1] = value;
    gdl_guest_call(0x800FC928u, &regs);
    return regs.v0_64;
}

static uint64_t hwacc_write_word64(gaddr address, uint64_t value)
{
    gdl_guest_regs regs = { 0 };
    regs.a[0] = address;
    regs.a64[1] = value;
    regs.a64_mask = 2u;
    gdl_guest_call(0x800FC928u, &regs);
    return regs.v0_64;
}

static void hwacc_flush(gaddr device)
{
    gdl_guest_regs regs = { 0 };
    regs.a[0] = device;
    gdl_guest_call(0x800FC008u, &regs);
}

static void hwacc_init_finish(gaddr device)
{
    gdl_guest_regs regs = { 0 };
    regs.a[0] = device;
    gdl_guest_call(0x800FB934u, &regs);
}

static uint64_t hwacc_poll(gaddr device)
{
    gdl_guest_regs regs = { 0 };
    regs.a[0] = device;
    gdl_guest_call(0x800FC0C4u, &regs);
    return regs.v0_64;
}

static uint64_t hwacc_lookup(uint32_t board_code)
{
    gdl_guest_regs regs = { 0 };
    regs.a[0] = board_code;
    gdl_guest_call(0x8010D18Cu, &regs);
    return regs.v0_64;
}

/* 0x800FB340 / 0x800FB3E4: PCI configuration read / write.  The fifth O32 argument (sp+0x10) points at the
 * configuration word: the read stores the value there, the write takes the value to write from there. */
static int64_t hwacc_probe(gaddr function, uint32_t a0, uint32_t a1,
                           uint32_t a2, uint32_t a3, gaddr config)
{
    gdl_guest_regs regs = { 0 };
    regs.a[0] = a0;
    regs.a[1] = a1;
    regs.a[2] = a2;
    regs.a[3] = a3;
    regs.stack[0] = config;
    regs.stack_words = 1u;
    gdl_guest_call(function, &regs);
    return (int64_t)regs.v0_64;
}

#define _DAT_8021d404 (GVAR(uint32_t, 0x8021D404u))
#define _DAT_8021d40c (GVAR(uint32_t, 0x8021D40Cu))
#define _DAT_8021d3ec (GVAR(uint32_t, 0x8021D3ECu))
#define DAT_80150900 (GVAR(uint32_t, 0x80150900u))
#define DAT_80150904 (GVAR(uint32_t, 0x80150904u))
#define DAT_80150908 (GVAR(uint32_t, 0x80150908u))
#define FUN_800fcac0(address) hwacc_read_word((gaddr)(address))
#define FUN_800fc928(address, value) \
    _Generic((value), uint64_t: hwacc_write_word64, \
             default: hwacc_write_word32)((gaddr)(address), (value))
#define FUN_800fc008(device) hwacc_flush((gaddr)(device))
#define FUN_800fb934(device) hwacc_init_finish((gaddr)(device))
#define FUN_800fc0c4(device) hwacc_poll((gaddr)(device))
#define FUN_8010d18c(code) hwacc_lookup((uint32_t)(code))
#define FUN_800fb340(a0, a1, a2, a3, config) \
    hwacc_probe(0x800FB340u, (uint32_t)(a0), (uint32_t)(a1), \
                (uint32_t)(a2), (uint32_t)(a3), (gaddr)(config))
#define FUN_800fb3e4(a0, a1, a2, a3, config) \
    hwacc_probe(0x800FB3E4u, (uint32_t)(a0), (uint32_t)(a1), \
                (uint32_t)(a2), (uint32_t)(a3), (gaddr)(config))

#define HWACC_RETURN(value) do { gdl_guest_frame_release(); return (value); } while (0)

uint64_t sst1init_hw_80108acc(gaddr arg0, gaddr arg1)
{
    GDL_SAVED_OWN(0x40000000u); /* raw SW/LW: fp (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(0x88u);
    GPTR(uint32_t, frame + 0x88u)[0] = arg0;
    GPTR(uint32_t, frame + 0x8Cu)[0] = arg1;
    GPTR(uint32_t, frame + 0x68u)[0] = 0x600u;
    GPTR(uint32_t, frame + 0x6Cu)[0] = 1u;
    GPTR(uint32_t, frame + 0x70u)[0] = 0xFu;

#define param_1 (GPTR(uint32_t, frame + 0x88u)[0])
#define param_2 (GPTR(uint32_t, frame + 0x8Cu)[0])
#define iVar1 (GPTR(int32_t, frame + 0x78u)[0])
#define uStack_70 (GPTR(uint32_t, frame + 0x18u)[0])
#define uStack_6c (GPTR(uint32_t, frame + 0x1Cu)[0])  /* PCI configuration word to write */
#define uStack_68 (GPTR(uint32_t, frame + 0x20u)[0])  /* board word +0xC, saved at 0x80109E84 */
#define uStack_64 (GPTR(uint32_t, frame + 0x24u)[0])
#define uStack_34 (GPTR(uint32_t, frame + 0x54u)[0])
#define iStack_30 (GPTR(int32_t, frame + 0x58u)[0])
#define iStack_2c (GPTR(int32_t, frame + 0x5Cu)[0])
#define iStack_28 (GPTR(int32_t, frame + 0x60u)[0])
    uint32_t uVar2 = 0u;
    int64_t lVar3 = 0;
    uint64_t uVar4 = 0u;

lVar3 = FUN_8010d18c(param_2);
  iVar1 = _DAT_8021d404;
  if (((((lVar3 != 0) && (GPTR(int32_t, (_DAT_8021d404 + 0xbc))[0] != 0)) &&
       (lVar3 = FUN_8010d18c(param_1), lVar3 != 0)) &&
      ((((GPTR(int32_t, (_DAT_8021d404 + 0xbc))[0] != 0 &&
         (GPTR(int32_t, (_DAT_8021d404 + 0x68))[0] == GPTR(int32_t, (iVar1 + 0x68))[0])) &&
        ((GPTR(int32_t, (_DAT_8021d404 + 0x9c))[0] == GPTR(int32_t, (iVar1 + 0x9c))[0] &&
         ((GPTR(int32_t, (_DAT_8021d404 + 0x90))[0] == GPTR(int32_t, (iVar1 + 0x90))[0] &&
          (GPTR(int32_t, (_DAT_8021d404 + 0x28))[0] == GPTR(int32_t, (iVar1 + 0x28))[0])))))) &&
       (GPTR(int32_t, (_DAT_8021d404 + 0x20))[0] == GPTR(int32_t, (iVar1 + 0x20))[0])))) &&
     (((GPTR(int32_t, (_DAT_8021d404 + 0x84))[0] == GPTR(int32_t, (iVar1 + 0x84))[0] &&
       (GPTR(int32_t, (_DAT_8021d404 + 0x4c))[0] == GPTR(int32_t, (iVar1 + 0x4c))[0])) &&
      ((GPTR(uint32_t, (GPTR(int32_t, (_DAT_8021d404 + 0x4c))[0] + 0x24))[0] & 2) == 0)))) {
    _DAT_8021d3ec = 0;
    FUN_800fcac0(param_1 + 0x218);
    uVar2 = FUN_800fcac0(param_1 + 0x214);
    uStack_34 = (uVar2 & 0xf0) >> 4;
    if ((GPTR(uint32_t, (param_1 + 0x214))[0] & 0x1000000) != 0) {
      uStack_34 = uStack_34 + 0x10;
    }
    if ((uStack_34 & 1) == 0) {
      uVar2 = GPTR(uint32_t, (_DAT_8021d404 + 0x34))[0];
    }
    else {
      uVar2 = GPTR(uint32_t, (_DAT_8021d404 + 0x34))[0];
    }
    iStack_30 = uStack_34 * ((uVar2 >> 1) + 0x20 >> 5);
    if (GPTR(int32_t, (_DAT_8021d404 + 0x68))[0] == 1) {
      iStack_28 = 0x100;
    }
    else if (GPTR(int32_t, (_DAT_8021d404 + 0x68))[0] == 2) {
      iStack_28 = 0x200;
    }
    else {
      iStack_28 = 0x400;
    }
    iVar1 = (GPTR(int32_t, (_DAT_8021d404 + 0x3c))[0] + GPTR(int32_t, (_DAT_8021d404 + 0x40))[0]) * iStack_30;
    iStack_2c = (iStack_28 - (iVar1 + 1)) * -0x200 + 0x10000 >> 5;
    if (iStack_2c < 0x101) {
      iStack_2c = 0x100;
    }
    else if (0x7ff < iStack_2c) {
      HWACC_RETURN(UINT64_C(0));
    }
    uStack_64 = 0;
    do {
      while( true ) {
        lVar3 = FUN_8010d18c(param_2);
        if (lVar3 == 0) {
          HWACC_RETURN(UINT64_C(0));
        }
        lVar3 = FUN_800fb340(DAT_80150900,DAT_80150904,DAT_80150908,_DAT_8021d40c,frame + 0x18u);
        if (lVar3 == 0) {
          HWACC_RETURN(UINT64_C(0));
        }
        uStack_6c = (uStack_70 & ~0x400u) | 0x800u;   /* ADDIU -0x401 = ~0x400 */
        lVar3 = FUN_800fb3e4(DAT_80150900,DAT_80150904,DAT_80150908,_DAT_8021d40c,frame + 0x1Cu);
        if (lVar3 == 0) {
          HWACC_RETURN(UINT64_C(0));
        }
        uVar4 = FUN_800fcac0(param_2 + 0x214);
        FUN_800fc928(param_2 + 0x214,uVar4 | 0x800100);
        FUN_800fc008(param_2);
        FUN_800fc928(param_2 + 0xb20,GPTR(uint32_t, (_DAT_8021d404 + 0xac))[0] | 3);
        FUN_800fb934(param_2);
        FUN_800fc928(param_2 + 0x1320,GPTR(uint32_t, (_DAT_8021d404 + 0xb0))[0] | 3);
        FUN_800fb934(param_2);
        FUN_800fc928(param_2 + 0x2320,GPTR(uint32_t, (_DAT_8021d404 + 0xb4))[0] | 3);
        FUN_800fb934(param_2);
        FUN_800fc008(param_2);
        uVar4 = FUN_800fcac0(param_2 + 0x218);
        FUN_800fc928(param_2 + 0x218,uVar4 & 0xfffffffffffff9ff | 0x600);
        FUN_800fc008(param_2);
        uVar2 = FUN_800fcac0(param_2 + 0x21c);
        FUN_800fc928(param_2 + 0x21c,uVar2 & 0x3fffff | GPTR(int32_t, (_DAT_8021d404 + 0x34))[0] << 0x16);
        FUN_800fc008(param_2);
        uVar2 = FUN_800fcac0(param_2 + 0x218);
        FUN_800fc928(param_2 + 0x218,uVar2 & 0xfff007ff | iStack_30 * 0x800);
        GPTR(int32_t, (_DAT_8021d404 + 0x44))[0] = iStack_30;
        FUN_800fc008(param_2);
        uVar2 = FUN_800fcac0(param_2 + 0x210);
        FUN_800fc928(param_2 + 0x210,uVar2 & 0xfe003fff | iStack_2c << 0xe);
        FUN_800fc008(param_2);
        uVar2 = FUN_800fcac0(param_2 + 0x200);
        FUN_800fc928(param_2 + 0x200,uVar2 & 0xfffc00ff | iVar1 * 0x100);
        FUN_800fc008(param_2);
        FUN_800fc928(param_2 + 0x20c,
                     (GPTR(int32_t, (_DAT_8021d404 + 0x34))[0] + 2) * 0x10000 |
                     GPTR(int32_t, (_DAT_8021d404 + 0x30))[0] - 1U);
        FUN_800fc008(param_2);
        uVar4 = FUN_800fcac0(param_2 + 0x244);
        FUN_800fc928(param_2 + 0x244,uVar4 & 0xffffffffffffe7ff | 0x2000);
        uVar4 = FUN_800fcac0(param_2 + 0x214);
        FUN_800fc928(param_2 + 0x214,uVar4 & 0xfffffffffffdffff);
        GPTR(uint32_t, (_DAT_8021d404 + 0xb4))[0] = GPTR(uint32_t, (_DAT_8021d404 + 0xb4))[0] & 0xfffffeff;
        GPTR(uint32_t, (_DAT_8021d404 + 0xb4))[0] = GPTR(uint32_t, (_DAT_8021d404 + 0xb4))[0] & 0xffffff00 | 0x79;
        FUN_800fc928(param_2 + 0x248,GPTR(uint32_t, (_DAT_8021d404 + 0xb4))[0]);
        if (GPTR(int32_t, (_DAT_8021d404 + 0x2c))[0] == 0) {
          uVar4 = FUN_800fcac0(param_2 + 0x214);
          FUN_800fc928(param_2 + 0x214,uVar4 & 0xffffffff87c3ffff | 0x800002);
        }
        else {
          uVar4 = FUN_800fcac0(param_2 + 0x214);
          FUN_800fc928(param_2 + 0x214,uVar4 & 0xffffffff87c3ffff | 0xb00002);
        }
        FUN_800fc008(param_2);
        uVar4 = FUN_800fcac0(param_2 + 0x214);
        FUN_800fc928(param_2 + 0x214,uVar4 & 0xfffffffffffe0fff);
        FUN_800fc008(param_2);
        uVar4 = FUN_800fcac0(param_2 + 0x210);
        FUN_800fc928(param_2 + 0x210,uVar4 & 0xfffffffffffff83f | 0x400);
        FUN_800fc008(param_2);
        uVar4 = FUN_800fcac0(param_2 + 0x200);
        FUN_800fc928(param_2 + 0x200,uVar4 & 0xffffffffffffff03 | 0x68);
        FUN_800fc008(param_2);
        FUN_800fc008(param_2);
        FUN_800fc008(param_2);
        uVar4 = FUN_800fcac0(param_2 + 0x214);
        FUN_800fc928(param_2 + 0x214,uVar4 | 0x800100);
        FUN_800fc008(param_2);
        FUN_800fc008(param_2);
        FUN_800fc008(param_2);
        uVar4 = FUN_800fcac0(param_2 + 0x214);
        FUN_800fc928(param_2 + 0x214,uVar4 & 0xfffffffffffffeff);
        FUN_800fc008(param_2);
        FUN_800fc008(param_2);
        uVar4 = FUN_800fcac0(param_2 + 0x214);
        if ((uVar4 & 0x100) == 0) break;
        uStack_64 = uStack_64 + 1;
        if (9 < uStack_64) {
          HWACC_RETURN(UINT64_C(0));
        }
      }
      uVar4 = FUN_800fcac0(param_2 + 0x214);
      if ((uVar4 & 0x800000) != 0) {
        lVar3 = FUN_8010d18c(param_1);
        if (lVar3 == 0) {
          HWACC_RETURN(UINT64_C(0));
        }
        uVar4 = FUN_800fcac0(param_1 + 0x214);
        FUN_800fc928(param_1 + 0x214,uVar4 | 0x100);
        FUN_800fc928(param_1 + 0xb20,GPTR(uint32_t, (_DAT_8021d404 + 0xac))[0] | 2);
        FUN_800fb934(param_1);
        FUN_800fc928(param_1 + 0x1320,GPTR(uint32_t, (_DAT_8021d404 + 0xb0))[0] | 2);
        FUN_800fb934(param_1);
        FUN_800fc928(param_1 + 0x2320,GPTR(uint32_t, (_DAT_8021d404 + 0xb4))[0] | 2);
        FUN_800fb934(param_1);
        FUN_800fc008(param_1);
        uVar4 = FUN_800fcac0(param_1 + 0x218);
        FUN_800fc928(param_1 + 0x218,uVar4 & 0xfffffffffffff9ff | 0x600);
        FUN_800fc008(param_1);
        uVar2 = FUN_800fcac0(param_1 + 0x21c);
        FUN_800fc928(param_1 + 0x21c,uVar2 & 0x3fffff | GPTR(int32_t, (_DAT_8021d404 + 0x34))[0] << 0x16);
        FUN_800fc008(param_1);
        if (GPTR(int32_t, (_DAT_8021d404 + 0x30))[0] == 0x3c0) {
          uVar4 = FUN_800fcac0(param_1 + 0x210);
          FUN_800fc928(param_1 + 0x210,uVar4 & 0xffffffffffffdfff);
        }
        uVar2 = FUN_800fcac0(param_1 + 0x218);
        FUN_800fc928(param_1 + 0x218,uVar2 & 0xfff007ff | iStack_30 * 0x800);
        GPTR(int32_t, (_DAT_8021d404 + 0x44))[0] = iStack_30;
        FUN_800fc008(param_1);
        uVar2 = FUN_800fcac0(param_1 + 0x210);
        FUN_800fc928(param_1 + 0x210,uVar2 & 0xfe003fff | iStack_2c << 0xe);
        FUN_800fc008(param_1);
        uVar2 = FUN_800fcac0(param_1 + 0x200);
        FUN_800fc928(param_1 + 0x200,uVar2 & 0xfffc00ff | iVar1 * 0x100);
        FUN_800fc008(param_1);
        FUN_800fc928(param_1 + 0x20c,
                     (GPTR(int32_t, (_DAT_8021d404 + 0x34))[0] + 2) * 0x10000 |
                     GPTR(int32_t, (_DAT_8021d404 + 0x30))[0] - 1U);
        FUN_800fc008(param_1);
        uVar4 = FUN_800fcac0(param_1 + 0x244);
        FUN_800fc928(param_1 + 0x244,uVar4 | 0x3800);
        uVar4 = FUN_800fcac0(param_1 + 0x214);
        FUN_800fc928(param_1 + 0x214,uVar4 & 0xfffffffffffdffff);
        GPTR(uint32_t, (_DAT_8021d404 + 0xb4))[0] = GPTR(uint32_t, (_DAT_8021d404 + 0xb4))[0] | 0x100;
        GPTR(uint32_t, (_DAT_8021d404 + 0xb4))[0] = GPTR(uint32_t, (_DAT_8021d404 + 0xb4))[0] & 0xffffff00 | 0x79;
        FUN_800fc928(param_1 + 0x248,GPTR(uint32_t, (_DAT_8021d404 + 0xb4))[0]);
        if (GPTR(int32_t, (_DAT_8021d404 + 0x2c))[0] == 0) {
          uVar4 = FUN_800fcac0(param_1 + 0x214);
          FUN_800fc928(param_1 + 0x214,uVar4 & 0xffffffff87c3efff | 0x7081a002);
          FUN_800fc0c4(param_1);
          uVar4 = FUN_800fcac0(param_1 + 0x244);
          FUN_800fc928(param_1 + 0x244,uVar4 | 0x1800);
        }
        else {
          uVar4 = FUN_800fcac0(param_1 + 0x214);
          FUN_800fc928(param_1 + 0x214,uVar4 & 0xffffffff87c3efff | 0x70b1a002);
        }
        FUN_800fc008(param_1);
        uVar4 = FUN_800fcac0(param_1 + 0x210);
        FUN_800fc928(param_1 + 0x210,uVar4 & 0xfffffffffffff83f | 0x400);
        FUN_800fc008(param_1);
        uVar4 = FUN_800fcac0(param_1 + 0x200);
        FUN_800fc928(param_1 + 0x200,uVar4 & 0xffffffffffffff03 | 0x68);
        FUN_800fc008(param_1);
        uVar4 = FUN_800fcac0(param_1 + 0x214);
        FUN_800fc928(param_1 + 0x214,uVar4 & 0xfffffffffffffeff);
        FUN_800fc008(param_1);
        lVar3 = FUN_8010d18c(param_1);
        if (lVar3 == 0) {
          HWACC_RETURN(UINT64_C(0));
        }
        lVar3 = FUN_800fb340(DAT_80150900,DAT_80150904,DAT_80150908,_DAT_8021d40c,frame + 0x18u);
        if (lVar3 == 0) {
          HWACC_RETURN(UINT64_C(0));
        }
        uStack_6c = uStack_70 & ~0xC00u;   /* ADDIU -0xC01 = ~0xC00 */
        lVar3 = FUN_800fb3e4(DAT_80150900,DAT_80150904,DAT_80150908,_DAT_8021d40c,frame + 0x1Cu);
        if (lVar3 == 0) {
          HWACC_RETURN(UINT64_C(0));
        }
        uStack_68 = GPTR(uint32_t, (_DAT_8021d404 + 0xc))[0];
        FUN_800fc0c4(param_1);
        FUN_800fc0c4(param_1);
        FUN_800fc0c4(param_1);
        lVar3 = FUN_8010d18c(param_2);
        if (lVar3 == 0) {
          HWACC_RETURN(UINT64_C(0));
        }
        lVar3 = FUN_800fb340(DAT_80150900,DAT_80150904,DAT_80150908,_DAT_8021d40c,frame + 0x18u);
        if (lVar3 == 0) {
          HWACC_RETURN(UINT64_C(0));
        }
        uStack_6c = (uStack_70 & ~0x400u) | 0x800u;   /* ADDIU -0x401 = ~0x400 */
        lVar3 = FUN_800fb3e4(DAT_80150900,DAT_80150904,DAT_80150908,_DAT_8021d40c,frame + 0x1Cu);
        if (lVar3 == 0) {
          HWACC_RETURN(UINT64_C(0));
        }
        lVar3 = FUN_800fb340(DAT_80150900,DAT_80150904,DAT_80150908,_DAT_8021d40c,frame + 0x18u);
        if (lVar3 == 0) {
          HWACC_RETURN(UINT64_C(0));
        }
        uStack_6c = (uStack_70 & 0x00FFFFFFu) | ((uStack_68 >> 24) << 24);
        lVar3 = FUN_800fb3e4(DAT_80150900,DAT_80150904,DAT_80150908,_DAT_8021d40c,frame + 0x1Cu);
        if (lVar3 == 0) {
          HWACC_RETURN(UINT64_C(0));
        }
        lVar3 = FUN_800fb340(DAT_80150900,DAT_80150904,DAT_80150908,_DAT_8021d40c,frame + 0x18u);
        if (lVar3 == 0) {
          HWACC_RETURN(UINT64_C(0));
        }
        uStack_6c = uStack_70 | 0x800000u;
        lVar3 = FUN_800fb3e4(DAT_80150900,DAT_80150904,DAT_80150908,_DAT_8021d40c,frame + 0x1Cu);
        if (lVar3 == 0) {
          HWACC_RETURN(UINT64_C(0));
        }
        FUN_800fc0c4(param_2);
        FUN_800fc0c4(param_2);
        FUN_800fc0c4(param_2);
        lVar3 = FUN_8010d18c(param_1);
        if (lVar3 == 0) {
          HWACC_RETURN(UINT64_C(0));
        }
        lVar3 = FUN_800fb340(DAT_80150900,DAT_80150904,DAT_80150908,_DAT_8021d40c,frame + 0x18u);
        if (lVar3 == 0) {
          HWACC_RETURN(UINT64_C(0));
        }
        uStack_6c = uStack_70 & ~2u;
        lVar3 = FUN_800fb3e4(DAT_80150900,DAT_80150904,DAT_80150908,_DAT_8021d40c,frame + 0x1Cu);
        if (lVar3 == 0) {
          HWACC_RETURN(UINT64_C(0));
        }
        lVar3 = FUN_8010d18c(param_2);
        if (lVar3 == 0) {
          HWACC_RETURN(UINT64_C(0));
        }
        lVar3 = FUN_800fb340(DAT_80150900,DAT_80150904,DAT_80150908,_DAT_8021d40c,frame + 0x18u);
        if (lVar3 == 0) {
          HWACC_RETURN(UINT64_C(0));
        }
        uStack_6c = uStack_70 & ~2u;
        lVar3 = FUN_800fb3e4(DAT_80150900,DAT_80150904,DAT_80150908,_DAT_8021d40c,frame + 0x1Cu);
        if (lVar3 == 0) {
          HWACC_RETURN(UINT64_C(0));
        }
        lVar3 = FUN_8010d18c(param_1);
        if (lVar3 == 0) {
          HWACC_RETURN(UINT64_C(0));
        }
        uVar4 = FUN_800fcac0(param_1 + 0x214);
        FUN_800fc928(param_1 + 0x214,uVar4 | 0x100);
        FUN_800fc0c4(param_1);
        uVar4 = FUN_800fcac0(param_2 + 0x214);
        FUN_800fc928(param_2 + 0x214,uVar4 | 0x100);
        FUN_800fc0c4(param_2);
        uVar4 = FUN_800fcac0(param_1 + 0x210);
        FUN_800fc928(param_1 + 0x210,uVar4 | 2);
        FUN_800fc0c4(param_1);
        uVar4 = FUN_800fcac0(param_2 + 0x210);
        FUN_800fc928(param_2 + 0x210,uVar4 | 2);
        FUN_800fc0c4(param_2);
        FUN_800fc0c4(param_1);
        FUN_800fc0c4(param_2);
        FUN_800fc0c4(param_1);
        FUN_800fc0c4(param_2);
        uVar4 = FUN_800fcac0(param_1 + 0x210);
        FUN_800fc928(param_1 + 0x210,uVar4 & 0xfffffffffffffffd);
        FUN_800fc0c4(param_1);
        uVar4 = FUN_800fcac0(param_2 + 0x210);
        FUN_800fc928(param_2 + 0x210,uVar4 & 0xfffffffffffffffd);
        FUN_800fc0c4(param_2);
        uVar4 = FUN_800fcac0(param_1 + 0x214);
        FUN_800fc928(param_1 + 0x214,uVar4 & 0xfffffffffffffeff);
        FUN_800fc0c4(param_1);
        uVar4 = FUN_800fcac0(param_2 + 0x214);
        FUN_800fc928(param_2 + 0x214,uVar4 & 0xfffffffffffffeff);
        FUN_800fc0c4(param_2);
        lVar3 = FUN_8010d18c(param_1);
        if (lVar3 == 0) {
          HWACC_RETURN(UINT64_C(0));
        }
        lVar3 = FUN_800fb340(DAT_80150900,DAT_80150904,DAT_80150908,_DAT_8021d40c,frame + 0x18u);
        if (lVar3 == 0) {
          HWACC_RETURN(UINT64_C(0));
        }
        uStack_6c = uStack_70 | 2u;
        lVar3 = FUN_800fb3e4(DAT_80150900,DAT_80150904,DAT_80150908,_DAT_8021d40c,frame + 0x1Cu);
        if (lVar3 == 0) {
          HWACC_RETURN(UINT64_C(0));
        }
        GPTR(uint32_t, (_DAT_8021d404 + 0xb8))[0] = uStack_70 | 2;
        lVar3 = FUN_8010d18c(param_2);
        if (lVar3 == 0) {
          HWACC_RETURN(UINT64_C(0));
        }
        lVar3 = FUN_800fb340(DAT_80150900,DAT_80150904,DAT_80150908,_DAT_8021d40c,frame + 0x18u);
        if (lVar3 == 0) {
          HWACC_RETURN(UINT64_C(0));
        }
        uStack_6c = uStack_70 | 2u;
        lVar3 = FUN_800fb3e4(DAT_80150900,DAT_80150904,DAT_80150908,_DAT_8021d40c,frame + 0x1Cu);
        if (lVar3 == 0) {
          HWACC_RETURN(UINT64_C(0));
        }
        GPTR(uint32_t, (_DAT_8021d404 + 0xb8))[0] = uStack_70 | 2;
        lVar3 = FUN_8010d18c(param_1);
        if (lVar3 == 0) {
          HWACC_RETURN(UINT64_C(0));
        }
        FUN_800fc928(param_1 + 0x120,1);
        GPTR(int32_t, (_DAT_8021d404 + 0xc4))[0] = param_2;
        FUN_800fb934(param_1);
        for (uStack_70 = 0; uStack_70 < 3; uStack_70 = uStack_70 + 1) {
          do {
            uVar4 = FUN_800fc0c4(param_1);
          } while ((uVar4 & 0x40) == 0);
          FUN_800fcac0(param_1);
          FUN_800fc928(param_1 + 0x128,0);
          FUN_800fcac0(param_1);
          FUN_800fb934(param_1);
        }
        do {
          uVar4 = FUN_800fc0c4(param_1);
        } while ((uVar4 & 0x40) == 0);
        FUN_800fcac0(param_1);
        FUN_800fc928(param_1 + 0x128,1);
        FUN_800fcac0(param_1);
        FUN_800fb934(param_1);
        HWACC_RETURN(UINT64_C(1));
      }
      uStack_64 = uStack_64 + 1;
    } while (uStack_64 < 10);
  }
  HWACC_RETURN(UINT64_C(0));
#undef iStack_28
#undef iStack_2c
#undef iStack_30
#undef uStack_34
#undef uStack_64
#undef uStack_68
#undef uStack_6c
#undef uStack_70
#undef iVar1
#undef param_2
#undef param_1
}

#undef HWACC_RETURN
#undef FUN_800fb3e4
#undef FUN_800fb340
#undef FUN_8010d18c
#undef FUN_800fc0c4
#undef FUN_800fb934
#undef FUN_800fc008
#undef FUN_800fc928
#undef FUN_800fcac0
#undef DAT_80150908
#undef DAT_80150904
#undef DAT_80150900
#undef _DAT_8021d3ec
#undef _DAT_8021d40c
#undef _DAT_8021d404
