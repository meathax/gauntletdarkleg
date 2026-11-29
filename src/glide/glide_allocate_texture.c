#include "glide_allocate_texture.h"

static uint64_t sx(uint32_t word) { return (uint64_t)(int64_t)(int32_t)word; }

/* 0x80104A8C. Reserve texture memory in one TMU and initialize the indexed
   texture record. Later loads of caller stack arguments follow helper calls. */
uint64_t GlideAllocateTexture(uint64_t unit, uint64_t levels, uint32_t width, uint32_t height)
{
    GDL_SAVED_OWN(0x40FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 fp (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(0x58);
    gaddr gc = GVAR(gaddr, 0x8025821cu);
    gaddr args = frame + 0x68;
    uint32_t parity = (uint32_t)levels & 255;
    uint32_t format = GVAR(uint32_t,args);
    uint32_t large = GVAR(uint32_t,args+12);
    GVAR(uint32_t,frame+0x18) = GVAR(uint32_t,args+8);
    GVAR(uint32_t,frame+0x1c) = large;
    GVAR(uint32_t,frame+0x20) = GVAR(uint32_t,args+16);
    GVAR(uint32_t,frame+0x24) = format;
    GVAR(uint32_t,frame+0x60) = width;
    GVAR(uint32_t,frame+0x64) = height;
    gdl_guest_regs required = {0};
    required.a[0] = parity;
    required.a[1] = frame + 0x18;
    gdl_guest_call(0x801059f0u,&required);
    gaddr cursor = gc + 0x3a4u + (uint32_t)unit*0x1cu;
    uint32_t start = GVAR(uint32_t,cursor);
    if (sx(start) <= 0x1fffffu && sx(start + (uint32_t)required.v0_64) > 0x200000u)
        GVAR(uint32_t,cursor) = 0x200000u;
    gdl_guest_regs available = {0};
    available.a64_mask = 1;
    available.a64[0] = unit;
    gdl_guest_call(0x801052b0u,&available);
    uint64_t result = UINT64_MAX;
    if (available.v0_64 >= required.v0_64) {
        uint32_t id = GVAR(uint32_t,gc+0x313fc);
        if (id < 1024) {
            GVAR(uint32_t,gc+0x313fc) = id+1;
            gdl_guest_regs base = {0};
            base.a[0] = GVAR(uint32_t,cursor);
            base.a[1] = large;
            base.a[2] = GVAR(uint32_t,args+16);
            base.a[3] = format;
            base.stack_words = 1;
            base.stack[0] = parity;
            gdl_guest_call(0x80105890u,&base);
            GVAR(uint32_t,cursor) += (uint32_t)required.v0_64;
            gdl_guest_regs bias = {0};
            bias.f12 = GVAR(uint32_t,args+36);
            gdl_guest_call(0x80105868u,&bias);
            uint32_t fixed = (uint32_t)bias.v0_64 & 0xffffu;
            uint32_t mip = GVAR(uint32_t,args+4);
            uint32_t mode = 9u | (format<<8);
            if (GVAR(uint32_t,args+28)==1) mode |= 2;
            if (GVAR(uint32_t,args+32)==1) mode |= 4;
            if (GVAR(uint32_t,args+20)==1) mode |= 0x40;
            if (GVAR(uint32_t,args+24)==1) mode |= 0x80;
            if (mip==2) mode |= 0x10;
            uint32_t aspect = GVAR(uint32_t,args+16);
            uint32_t lod = (large<<2) | ((mip ? GVAR(uint32_t,args+8) : large)<<8) |
                GVAR(uint32_t,0x801507b4u+4*parity) | GVAR(uint32_t,0x80150798u+4*aspect) | (fixed<<12);
            if (GVAR(uint32_t,args+40)) {
                mode |= 0x40000000u;
                if (levels & 2) lod |= 0x40000u;
                if (parity != 3) lod |= 0x80000u;
            }
            gaddr r = gc+0x3fc+id*0xc4;
            GVAR(uint32_t,r+0x18)=format;
            GVAR(uint32_t,r+0x1c)=GVAR(uint32_t,args+4);
            GVAR(uint32_t,r+0x20)=GVAR(uint32_t,args+32);
            GVAR(uint32_t,r+0x24)=GVAR(uint32_t,args+28);
            GVAR(uint32_t,r+0x28)=GVAR(uint32_t,args+20);
            GVAR(uint32_t,r+0x2c)=GVAR(uint32_t,args+24);
            GVAR(uint32_t,r+0x30)=lod;
            GVAR(uint32_t,r+0x34)=mode;
            GVAR(uint32_t,r+0x38)=fixed;
            GVAR(uint32_t,r+0x3c)=GVAR(uint32_t,args+8);
            GVAR(uint32_t,r+0x40)=large;
            GVAR(uint32_t,r+0x44)=(uint32_t)unit;
            GVAR(uint32_t,r+0x48)=parity;
            GVAR(uint32_t,r+0x4c)=(uint32_t)base.v0_64;
            GVAR(uint32_t,r+0x50)=GVAR(uint32_t,args+40);
            GVAR(uint32_t,r+0x10)=GVAR(uint32_t,args+16);
            GVAR(uint32_t,r+0x14)=0;
            uint32_t board=GVAR(uint32_t,0x80258214u);
            GVAR(uint32_t,r+4)=1;
            GVAR(uint32_t,r+8)=GVAR(uint32_t,frame+0x60);
            GVAR(uint32_t,r+12)=GVAR(uint32_t,frame+0x64);
            GVAR(uint32_t,r)=board;
            result=id;
        }
    }
    gdl_guest_frame_release();
    return result;
}
