// SPDX-License-Identifier: BSD-3-Clause
#include "native_save_kernel.h"
#include "hardware.h"
#include <atomic>
#include <cstring>
#include <limits>

extern "C" uint32_t gdl_native_guest_cp0_read32(uint32_t);
extern "C" void gdl_native_guest_cp0_write32(uint32_t,uint32_t);
extern "C" uint32_t gdl_native_guest_read32(uint32_t);
extern "C" void gdl_native_guest_write32(uint32_t,uint32_t);
extern "C" uint64_t gdl_native_guest_dispatch(uint32_t,uint32_t,uint32_t,uint32_t,uint32_t);

namespace {
std::atomic<bool> native_services{false};
constexpr uint32_t timer_head=0x80257ff0u,timer_last_count=0x80258000u;
constexpr uint32_t ast_default=0x80258070u,ast_hook=0x8021d2d4u;

uint32_t read32(uint32_t address) {
    return gdl_native_guest_read32(address);
}
void write32(uint32_t address,uint32_t value) {
    gdl_native_guest_write32(address,value);
}
uint64_t sx32(uint32_t value) {
    return static_cast<uint64_t>(static_cast<int64_t>(static_cast<int32_t>(value)));
}
uint64_t dispatch(uint32_t target,uint32_t a0=0,uint32_t a1=0,uint32_t a2=0,uint32_t a3=0) {
    return gdl_native_guest_dispatch(target,a0,a1,a2,a3);
}
// The guest routine these replace (0x800111E4: ori t0,zero,0xFF07; Status=(Status&~t0)|(a0&t0)) swaps the whole
// interrupt mask together with IE, EXL and ERL. Called with 0x7F00 it therefore clears IE: that, not the mask
// bits (which it sets), is what keeps interrupts out. Swapping only 0x7F00 left IE on and opened IM0-IM6.
constexpr uint32_t status_swap_bits=0xff07u;
struct StatusGuard {
    uint32_t old;
    explicit StatusGuard():old(gdl_native_guest_cp0_read32(12)) {
        gdl_native_guest_cp0_write32(12,(old&~status_swap_bits)|0x7f00u);
    }
    void restore() {
        gdl_native_guest_cp0_write32(12,(gdl_native_guest_cp0_read32(12)&~status_swap_bits)|(old&status_swap_bits));
    }
};

uint64_t event_enqueue_impl(uint32_t list,uint32_t node) {
    if(!list||!node)return 0;
    StatusGuard guard;
    const uint32_t queued=read32(node+4);
    uint64_t result=0;
    if(queued) {
        if(queued!=list)result=sx32(queued);
    } else {
        uint32_t tail=list;
        for(;;) {
            const uint32_t next=read32(tail);
            if(next==node) {
                write32(node+4,list);result=sx32(list);break;
            }
            if(!next) {
                write32(node,0);write32(node+4,list);write32(tail,node);break;
            }
            tail=next;
        }
    }
    guard.restore();
    return result;
}
} // namespace

extern "C" {
void gdl_native_services_set_enabled(int enabled) { native_services.store(enabled!=0); }
int gdl_native_services_enabled(void) { return native_services.load(); }

uint64_t gdl_native_interrupt_mask_swap(uint64_t value) {
    const uint32_t old=gdl_native_guest_cp0_read32(12);
    gdl_native_guest_cp0_write32(12,(old&~status_swap_bits)|(uint32_t(value)&status_swap_bits));
    return sx32(old);
}
int gdl_native_bus_read(uint32_t address,unsigned width,uint64_t *value) {
    return value&&gdl_hardware_read(address&0x1fffffffu,width,value);
}
int gdl_native_bus_write(uint32_t address,unsigned width,uint64_t value) {
    return gdl_hardware_write(address&0x1fffffffu,width,value);
}

uint64_t gdl_native_timer_start(uint32_t timer) {
    StatusGuard guard;
    const uint32_t now=gdl_native_guest_cp0_read32(9);
    uint32_t distance=read32(timer+0x10)+((now-read32(timer_last_count))/0x4b);
    write32(timer+0x10,distance);
    if(read32(timer+4)) {
        guard.restore();
        return std::numeric_limits<uint64_t>::max();
    }
    uint32_t previous=timer_head,next=read32(previous);
    while(next) {
        const uint32_t remaining=read32(next+0x10);
        if(distance<remaining) { write32(next+0x10,remaining-distance);break; }
        distance-=remaining;previous=next;next=read32(next);
    }
    write32(timer+0x10,distance);write32(timer,next);write32(timer+4,timer_head);
    write32(previous,timer);guard.restore();
    return 0;
}
uint64_t gdl_native_timer_cancel(uint32_t timer) {
    StatusGuard guard;
    if(read32(timer+4)!=timer_head) {
        guard.restore();return std::numeric_limits<uint64_t>::max();
    }
    uint32_t previous=timer_head,current=read32(previous);
    while(current&&current!=timer) { previous=current;current=read32(current); }
    if(!current) {
        guard.restore();return std::numeric_limits<uint64_t>::max();
    }
    const uint32_t next=read32(timer);
    write32(previous,next);
    if(next)write32(next+0x10,read32(next+0x10)+read32(timer+0x10));
    write32(timer+4,0);guard.restore();
    return 0;
}
uint64_t gdl_native_timer_advance(uint32_t elapsed) {
    StatusGuard guard;
    const uint32_t now=gdl_native_guest_cp0_read32(9);
    write32(timer_last_count,now);
    uint32_t timer=read32(timer_head),remaining_budget=0;
    while(timer) {
        const uint32_t remaining=read32(timer+0x10);
        if(elapsed<remaining) {
            write32(timer+0x10,remaining-elapsed);break;
        }
        if(elapsed)remaining_budget=elapsed-remaining;
        const uint32_t next=read32(timer);
        write32(timer+0x10,remaining_budget);
        write32(timer_head,next);write32(timer+4,0);
        (void)dispatch(0x800da7fcu,timer);
        timer=next;elapsed=remaining_budget;
    }
    guard.restore();
    return sx32(gdl_native_guest_cp0_read32(12));
}
uint64_t gdl_native_event_enqueue(uint32_t list,uint32_t node) {
    return event_enqueue_impl(list,node);
}
uint64_t gdl_native_event_post(int64_t state,int64_t argument) {
    const uint32_t callback=read32(ast_hook);
    uint64_t result;
    if(callback) {
        result=dispatch(callback,(uint32_t)state,(uint32_t)argument);
    } else if(state<0) {
        result=1;
    } else if(state>0) {
        result=2;
    } else {
        result=event_enqueue_impl(ast_default,(uint32_t)argument)?3:0;
    }
    if(!result&&read32(0x8021d2d0u)==0&&static_cast<int32_t>(read32(0x8021d2e0u))<0) {
        const uint32_t cause=gdl_native_guest_cp0_read32(13);
        gdl_native_guest_cp0_write32(13,cause|0x200u);
    }
    return result;
}
uint32_t gdl_native_pending_interrupts(void) {
    uint64_t pending=0;
    return gdl_native_bus_read(0xbfa00090u,4,&pending)?uint32_t(pending):0;
}
int gdl_native_pic_serial_copy(uint8_t *bytes,size_t length) {
    return gdl_hardware_copy_pic_serial(bytes,length);
}
int gdl_native_pic_nvram_load(const uint8_t *bytes,size_t length) {
    return gdl_hardware_load_pic_nvram(bytes,length);
}
int gdl_native_pic_nvram_copy(uint8_t *bytes,size_t length) {
    return gdl_hardware_copy_pic_nvram(bytes,length);
}
int gdl_native_nvram_load(const uint8_t *bytes,size_t length) {
    return gdl_hardware_load_nvram(bytes,length);
}
int gdl_native_nvram_copy(uint8_t *bytes,size_t length) {
    return gdl_hardware_copy_nvram(bytes,length);
}
}
