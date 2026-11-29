#include "calendar_guest.h"
#include "div_pair_guest.h"
/* 8011A1C8: preserve this binary's four-year calendar and backward-year order. */
gaddr gdl_calendar_guest(gaddr seconds)
{
    const gaddr out=0x8021CB88u;
    gaddr frame=gdl_guest_frame(0x20u);
    gdl_div_pair_guest(frame+0x10u,GVAR(uint32_t,seconds),86400u);
    int32_t day=GVAR(int32_t,frame+0x10u),time=GVAR(int32_t,frame+0x14u);
    if(time<0){time+=86400;day=(int32_t)((uint32_t)day-1u);}
    GVAR(int32_t,out)=time%60;
    int32_t weekday=(int32_t)((uint32_t)day+4u)%7;
    time/=60;
    GVAR(int32_t,out+4)=time%60;GVAR(int32_t,out+8)=time/60;
    GVAR(int32_t,out+0x18)=weekday<0?weekday+7:weekday;
    uint32_t year=70;
    if(day>=0) {
        while(day>=((year&3u)?365:366)) {day-=(year&3u)?365:366;year++;}
    } else {
        do {day+=(year&3u)?365:366;year--;} while(day<0);
    }
    GVAR(uint32_t,out+0x14)=year;GVAR(int32_t,out+0x1C)=day;
    int32_t february=(year&3u)?28:29;
    uint32_t month=0;
    if(day>=GVAR(int32_t,0x8015109Cu)) {
        do {
            day-=month==1?february:GVAR(int32_t,0x8015109Cu+month*4u);
            month++;
        } while(day>=GVAR(int32_t,0x8015109Cu+month*4u));
    }
    GVAR(uint32_t,out+0x10)=month;GVAR(int32_t,out+12)=day+1;GVAR(uint32_t,out+0x20)=UINT32_MAX;
    gdl_guest_frame_release();return out;
}
