// SPDX-License-Identifier: BSD-3-Clause
#include "vegas_io.h"
#include <algorithm>
#include <stdexcept>

// Independent state machine based on MAME's williams/vegas.cpp (Aaron Giles)
// and devices/machine/timekpr.cpp (Aaron Giles, smf), BSD-3-Clause.
// The IOASIC, security PIC, DCS DSP/audio, ADC, and Ethernet register protocols
// are deliberately not represented by success-valued placeholders here.
namespace gdl {
namespace {
constexpr unsigned flags=0x7ff0, century=0x7ff1, watchdog=0x7ff7, control=0x7ff8;
constexpr unsigned seconds=0x7ff9, minutes=0x7ffa, hours=0x7ffb, weekday=0x7ffc;
constexpr unsigned date=0x7ffd, month=0x7ffe, year=0x7fff;
constexpr uint64_t attoseconds_per_second=1000000000000000000ULL;
uint32_t little32(const uint8_t* p){return uint32_t(p[0])|(uint32_t(p[1])<<8)|(uint32_t(p[2])<<16)|(uint32_t(p[3])<<24);}
uint64_t little64(const uint8_t* p){return uint64_t(little32(p))|(uint64_t(little32(p+4))<<32);}
uint8_t bcd(unsigned n){return uint8_t((n/10)*16+n%10);}
unsigned decimal(uint8_t n){return (n>>4)*10+(n&15);}
bool increment(uint8_t& value,uint8_t mask,uint8_t minimum,uint8_t maximum){
    unsigned next=(value&mask)+1;
    if((next&15)>9)next+=6;
    const bool carry=next>maximum;
    value=uint8_t((value&~mask)|(carry?minimum:next));
    return carry;
}
}
VegasIo::VegasIo(RtcDateTime initial_time,uint64_t bus_clock_hz)
    :clock_hz_(bus_clock_hz){
    if(!clock_hz_||clock_hz_>1000000000)throw std::invalid_argument("Vegas bus clock must be 1..1000000000 Hz");
    bus_tick_attoseconds_=attoseconds_per_second/clock_hz_;bus_tick_fraction_=attoseconds_per_second%clock_hz_;
    nvram_.fill(0xff);nvram_[flags]=0;
    if(!set_time(initial_time))throw std::invalid_argument(error_);
    reset();
}
bool VegasIo::reject(const char* reason){error_=reason;return false;}
bool VegasIo::valid_access(uint32_t offset,unsigned width,uint32_t length){
    if(width!=1&&width!=2&&width!=4&&width!=8)return reject("unsupported Vegas I/O access width");
    if(offset&(width-1))return reject("unaligned Vegas I/O access");
    if(uint64_t(offset)+width>length)return reject("Vegas I/O access outside mapped range");
    return true;
}
bool VegasIo::set_time(RtcDateTime t){
    static constexpr unsigned days[]={31,28,31,30,31,30,31,31,30,31,30,31};
    if(t.year>9999||!t.month||t.month>12||!t.day||t.day>31||
       !t.day_of_week||t.day_of_week>7||t.hour>23||t.minute>59||t.second>59)
        return reject("invalid explicit RTC date/time");
    const unsigned last=days[t.month-1]+(t.month==2&&t.year%4==0);
    if(t.day>last)return reject("invalid explicit RTC day for month");
    second_=bcd(t.second);minute_=bcd(t.minute);hour_=bcd(t.hour);
    weekday_=bcd(t.day_of_week);day_=bcd(t.day);month_=bcd(t.month);
    year_=bcd(t.year%100);century_=bcd(t.year/100);
    counters_to_ram();error_.clear();return true;
}
bool VegasIo::load_nvram(const uint8_t* bytes,size_t length){
    if(!bytes||length!=nvram_.size())return reject("M48T37 NVRAM seed must be exactly 32768 bytes");
    std::copy(bytes,bytes+length,nvram_.begin());
    counters_to_ram();error_.clear();return true;
}
std::array<uint8_t,9> VegasIo::rtc_counters()const noexcept{
    return {rtc_control_,second_,minute_,hour_,weekday_,day_,month_,year_,century_};
}
bool VegasIo::load_rtc_state(const uint8_t* bytes,size_t length){
    if(!bytes||length!=rtc_state_size)return reject("GDLRTC1 state must be exactly32832 bytes");
    constexpr std::array<uint8_t,8> magic{'G','D','L','R','T','C','1',0};
    if(!std::equal(magic.begin(),magic.end(),bytes)||little32(bytes+8)!=1||little32(bytes+12)!=nvram_size)
        return reject("invalid GDLRTC1 magic/version/payload length");
    const uint64_t next=little64(bytes+16),remainder=little64(bytes+56);
    if(!next||next>attoseconds_per_second)return reject("RTC next1Hz deadline must be within(0,1] seconds");
    if(bytes[49]||bytes[50]||bytes[51])return reject("GDLRTC1 reserved header bytes must be zero");
    if(little32(bytes+52)!=clock_hz_||remainder>=clock_hz_||(!bus_tick_fraction_&&remainder))
        return reject("RTC capture bus clock/conversion phase does not match the device");
    const auto* ram=bytes+64;
    if(little64(bytes+24)||little64(bytes+32)||(ram[watchdog]&0x7f)||(ram[flags]&0x80))
        return reject("RTC capture has active/pending watchdog state without its timer/IRQ snapshot");
    // All validation precedes mutation. Do not call counters_to_ram: the
    // visible SRAM can intentionally differ from running counters under R/W.
    const std::array<uint8_t,9> counters{bytes[40],bytes[41],bytes[42],bytes[43],bytes[44],bytes[45],bytes[46],bytes[47],bytes[48]};
    std::copy_n(ram,nvram_.size(),nvram_.begin());
    rtc_control_=counters[0];second_=counters[1];minute_=counters[2];hour_=counters[3];weekday_=counters[4];
    day_=counters[5];month_=counters[6];year_=counters[7];century_=counters[8];
    until_second_attoseconds_=next;bus_conversion_remainder_=remainder;
    watchdog_armed_=false;watchdog_left_=watchdog_delay_=0;
    set_source(1,false);set_reset(VegasResetLine::WatchdogSystem,false);
    error_.clear();return true;
}
void VegasIo::set_irq_callback(std::function<void(bool)> callback){
    irq_callback_=std::move(callback);if(irq_callback_)irq_callback_(irq_line_);
}
void VegasIo::set_reset_callback(std::function<void(VegasResetLine,bool)> callback){
    reset_callback_=std::move(callback);
    if(reset_callback_)for(unsigned i=0;i<resets_.size();++i)reset_callback_(VegasResetLine(i),resets_[i]);
}
void VegasIo::set_cpu_wait_callback(std::function<void(uint32_t)> callback){wait_callback_=std::move(callback);}
bool VegasIo::reset_level(VegasResetLine line)const noexcept{return resets_[unsigned(line)];}
void VegasIo::set_reset(VegasResetLine line,bool asserted,bool notify_always){
    const unsigned index=unsigned(line);const bool changed=resets_[index]!=asserted;
    resets_[index]=asserted;
    if(reset_callback_&&(changed||notify_always))reset_callback_(line,asserted);
}
void VegasIo::update_irq(){
    const bool next=(sio_state_&sio_enable_)||duart_irq_;
    if(next!=irq_line_){irq_line_=next;if(irq_callback_)irq_callback_(next);}
}
void VegasIo::set_source(uint8_t mask,bool state){
    if(state)sio_state_|=mask;else sio_state_&=uint8_t(~mask);update_irq();
}
void VegasIo::set_ioasic_irq(bool state){set_source(4,state);}
void VegasIo::set_ethernet_irq(bool state){set_source(0x10,state);}
void VegasIo::set_duart_irq(bool state){duart_irq_=state;update_irq();}
void VegasIo::set_sio_8way_inputs(const std::array<uint16_t,4>& ports){sio_8way_=ports;}
void VegasIo::reset_sio(){sio_reset_=sio_enable_=sio_state_=sio_led_=0;update_irq();}
void VegasIo::reset(){
    // machine_reset pulses DCS reset, then clears the driver-owned I/O latches.
    set_reset(VegasResetLine::Audio,true,true);set_reset(VegasResetLine::Audio,false,true);
    // A board reset releases the watchdog system line. The latched NVRAM
    // watchdog flag and RTC state persist until the boot code reads them.
    set_reset(VegasResetLine::WatchdogSystem,false);
    cpu_io_.fill(0);duart_irq_=false;reset_sio();error_.clear();
}
void VegasIo::vblank(bool state){
    if((sio_enable_&0x20)&&((state&&!(sio_reset_&0x10))||(!state&&(sio_reset_&0x10))))
        set_source(0x20,true);
}
uint8_t VegasIo::sio_read(uint32_t offset){
    switch(offset>>12){
    case 0:
        // Reference Vegas FPGA configuration-complete handshake.
        cpu_io_[3]|=1;return sio_reset_;
    case 1:return sio_enable_;
    case 2:return sio_state_&sio_enable_;
    case 3:return sio_state_;
    case 4:return sio_led_;
    case 5:
        switch(offset&7){
        case 1:return uint8_t(~sio_8way_[0]&0x30);
        case 3:return uint8_t(((sio_8way_[0]&0x40)>>3)|((sio_8way_[1]&0x7000)>>8));
        case 5:return uint8_t(~sio_8way_[2]&0x30);
        case 7:return uint8_t(((sio_8way_[2]&0x40)>>3)|((sio_8way_[3]&0x7000)>>8));
        default:return 0;
        }
    default:return 0;
    }
}
void VegasIo::sio_write(uint32_t offset,uint8_t value){
    if(!(cpu_io_[3]&1))return; // FPGA programming mode ignores runtime registers.
    switch(offset>>12){
    case 0:
        set_reset(VegasResetLine::Ioasic,!(value&1),!(value&1));
        set_reset(VegasResetLine::Audio,!(value&1),true);
        if((value&4)&&!(sio_reset_&4)){
            set_reset(VegasResetLine::Ethernet,true,true);set_reset(VegasResetLine::Ethernet,false,true);
        }
        if(!(value&8))set_source(0x20,false);
        sio_reset_=value;break;
    case 1:sio_enable_=value;update_irq();break;
    case 4:sio_led_=value;break;
    case 6:cmos_unlocked_=true;break;
    case 7:watchdog_kick();break;
    default:break;
    }
}
void VegasIo::cpu_io_write(unsigned offset,uint8_t value){
    cpu_io_[offset]=value;
    if(offset==1){
        cpu_io_[2]=uint8_t((cpu_io_[2]&~2u)|((value&1)<<1)|(value&1));
        if(!(value&1)){cpu_io_[3]&=uint8_t(~1u);reset_sio();}
    }
}
void VegasIo::counters_to_ram(){
    nvram_[control]=rtc_control_;nvram_[seconds]=second_;nvram_[minutes]=minute_;
    nvram_[hours]=hour_;nvram_[weekday]=weekday_;nvram_[date]=day_;
    nvram_[month]=month_;nvram_[year]=year_;nvram_[century]=century_;
}
void VegasIo::counters_from_ram(){
    rtc_control_=nvram_[control];second_=nvram_[seconds];minute_=nvram_[minutes];
    hour_=nvram_[hours];weekday_=nvram_[weekday];day_=nvram_[date];
    month_=nvram_[month];year_=nvram_[year];century_=nvram_[century];
}
void VegasIo::tick_second(){
    if((second_&0x80)||(rtc_control_&0x80))return;
    bool carry=increment(second_,0x7f,0,0x59);
    if(carry)carry=increment(minute_,0x7f,0,0x59);
    if(carry)carry=increment(hour_,0x3f,0,0x23);
    if(carry){
        increment(weekday_,7,1,7);
        static constexpr uint8_t days[]={0x31,0x28,0x31,0x30,0x31,0x30,0x31,0x31,0x30,0x31,0x30,0x31};
        const auto m=decimal(month_),y=decimal(year_);
        const uint8_t last=m==2&&y%4==0?0x29:m>=1&&m<=12?days[m-1]:0x31;
        carry=increment(day_,0x3f,1,last);
    }
    if(carry)carry=increment(month_,0x1f,1,0x12);
    if(carry)carry=increment(year_,0xff,0,0x99);
    if(carry)increment(century_,0xff,0,0x99);
    if(!(rtc_control_&0x40))counters_to_ram();
}
void VegasIo::watchdog_expired(){
    watchdog_armed_=false;nvram_[flags]|=0x80;
    if(nvram_[watchdog]&0x80){nvram_[watchdog]=0;set_reset(VegasResetLine::WatchdogSystem,true,true);}
    else set_source(1,true);
}
void VegasIo::watchdog_kick(){
    if(nvram_[watchdog]&0x7f){watchdog_armed_=true;watchdog_left_=watchdog_delay_;}
}
uint64_t VegasIo::quiet_bus_ticks()const noexcept{
    // Rounding a fractional bus period up is conservative. The production
    // 100 MHz clock divides one second exactly, so its bound loses no ticks.
    const uint64_t period=bus_tick_attoseconds_+(bus_tick_fraction_!=0);
    uint64_t quiet=until_second_attoseconds_?(until_second_attoseconds_-1)/period:0;
    if(watchdog_armed_)quiet=std::min(quiet,watchdog_left_?watchdog_left_-1:0);
    return quiet;
}
void VegasIo::advance(uint64_t ticks){
    while(true){
        if(watchdog_armed_&&!watchdog_left_)watchdog_expired();
        if(!ticks)return;
        // The RTC tick has no external callback; split at watchdog deadlines
        // so every observable watchdog event sees all preceding RTC ticks.
        // Limiting a piece to one second also bounds all products below2e18.
        uint64_t piece=std::min(ticks,clock_hz_);
        if(watchdog_armed_)piece=std::min(piece,watchdog_left_);
        uint64_t elapsed=piece*bus_tick_attoseconds_;
        if(bus_tick_fraction_){
            const uint64_t fraction=piece*bus_tick_fraction_+bus_conversion_remainder_;
            elapsed+=fraction/clock_hz_;bus_conversion_remainder_=fraction%clock_hz_;
        }
        ticks-=piece;if(watchdog_armed_)watchdog_left_-=piece;
        while(elapsed>=until_second_attoseconds_){
            elapsed-=until_second_attoseconds_;tick_second();until_second_attoseconds_=attoseconds_per_second;
        }
        until_second_attoseconds_-=elapsed;
    }
}
uint8_t VegasIo::timekeeper_read(unsigned offset){
    const uint8_t value=nvram_[offset];
    if(offset==flags){
        nvram_[flags]&=0x7f;set_reset(VegasResetLine::WatchdogSystem,false);
        set_source(1,false);
    }
    return value;
}
void VegasIo::timekeeper_write(unsigned offset,uint8_t value){
    if(offset==control){
        if((rtc_control_&0x80)&&!(value&0x80))counters_from_ram();
        if((rtc_control_&0x40)&&!(value&0x80))counters_to_ram();
        rtc_control_=value;
    }else if(offset==watchdog){
        if(!(value&0x7f))watchdog_armed_=false;
        else{
            const uint64_t microseconds=(62500ULL<<(2*(value&3)))*((value>>2)&31);
            watchdog_delay_=(clock_hz_*microseconds+999999)/1000000;
            watchdog_left_=watchdog_delay_;watchdog_armed_=true;
        }
    }
    nvram_[offset]=value;
}
bool VegasIo::read_cs(unsigned cs,uint32_t offset,unsigned width,uint64_t& value){
    if(cs==6)return reject("unimplemented IOASIC/PIC/DCS register read");
    if(cs==7)return reject("unimplemented Ethernet/DCS register read");
    if(cs!=2&&cs!=4&&cs!=5)return reject("unimplemented Vegas chip-select read");
    if(!valid_access(offset,width,cs==2?0x7004:cs==4?nvram_size:4))return false;
    uint64_t result=0;
    for(unsigned i=0;i<width;++i){
        const unsigned at=offset+i;
        const uint8_t byte=cs==2?sio_read(at):cs==4?timekeeper_read(at):cpu_io_[at];
        result|=uint64_t(byte)<<(8*i);
    }
    if(cs==4&&offset+width>0x7ff0&&wait_callback_){
        const unsigned first=std::max(offset,0x7ff0u)&~3u,last=(offset+width-1)&~3u;
        wait_callback_(30*((last-first)/4+1));
    }
    value=result;error_.clear();return true;
}
bool VegasIo::write_cs(unsigned cs,uint32_t offset,unsigned width,uint64_t value){
    if(cs==6)return reject("unimplemented IOASIC/PIC/DCS register write");
    if(cs==7)return reject("unimplemented Ethernet/DCS register write");
    if(cs!=2&&cs!=4&&cs!=5)return reject("unimplemented Vegas chip-select write");
    if(!valid_access(offset,width,cs==2?0x7004:cs==4?nvram_size:4))return false;
    if(cs==4){
        // One unlock authorizes one 32-bit bus transaction, including all its
        // selected byte lanes. An SD is two transactions, not one 64-bit unlock.
        for(unsigned start=0;start<width;){
            const unsigned n=std::min(width-start,4-((offset+start)&3));
            if(cmos_unlocked_){
                for(unsigned j=0;j<n;++j)timekeeper_write(offset+start+j,uint8_t(value>>(8*(start+j))));
                cmos_unlocked_=false;
            }
            start+=n;
        }
    }else for(unsigned i=0;i<width;++i){
        const uint8_t byte=uint8_t(value>>(8*i));
        if(cs==2)sio_write(offset+i,byte);else cpu_io_write(offset+i,byte);
    }
    error_.clear();return true;
}
} // namespace gdl
