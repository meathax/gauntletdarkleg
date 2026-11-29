// SPDX-License-Identifier: BSD-3-Clause
// Adapted protocol behavior: MAME mame/williams/midwayic.cpp, Aaron Giles.
// See docs/ioasic_backend.md and THIRD_PARTY_NOTICES.md for pinned provenance.
#include "ioasic.h"
#include <algorithm>
#include <limits>
#include <stdexcept>
#include <utility>

namespace gdl {
namespace {
uint8_t bcd(unsigned value){return uint8_t(((value/10)<<4)|(value%10));}
enum Register : unsigned {Port0,Port1,Port2,Port3,UartControl,UartOut,UartIn,Coin,
    SoundControl,SoundOut,SoundStatus,SoundIn,PicOut,PicIn,InterruptStatus,InterruptControl};
constexpr std::array<unsigned,16> GauntdlShuffle{{12,13,14,15,0,1,2,3,7,8,9,11,10,5,6,4}};
bool valid_clock(PicClock t,unsigned year_offset){
    if(year_offset>255||t.year<1900+year_offset||t.year>1999+year_offset||
       !t.month||t.month>12||!t.day||!t.day_of_week||t.day_of_week>7||
       t.hour>23||t.minute>59||t.second>59)return false;
    static constexpr unsigned days[]={31,28,31,30,31,30,31,31,30,31,30,31};
    const bool leap=(t.year%4==0)&&((t.year%100!=0)||(t.year%400==0));
    return t.day<=days[t.month-1]+(t.month==2&&leap);
}
}

std::array<uint16_t,4> GauntdlInputs::sio_ports()const{
    return {{uint16_t(pressed[0]&0x7f),uint16_t((pressed[1]&0x7f)<<8),
        uint16_t(pressed[2]&0x7f),uint16_t((pressed[3]&0x7f)<<8)}};
}
uint32_t GauntdlInputs::port(unsigned index)const{
    if(index==0)return dips;
    if(index==1)return system;
    if(index>3)throw std::out_of_range("GDL input port must be 0..3");
    const unsigned first=(index-2)*2;
    uint16_t custom=0;
    if(dips&0x2000)custom=uint16_t((pressed[first]&0x7f)|((pressed[first+1]&0x7f)<<8));
    else{
        static constexpr uint8_t translate[]={8,12,14,15,3,1,0};
        for(unsigned p=first;p<first+2;++p){
            if(axis_x[p]>0x6f||axis_y[p]>0x6f)
                throw std::out_of_range("GDL 49-way axis must be 0..0x6f");
            custom|=uint16_t(((translate[axis_x[p]>>4]<<4)|translate[axis_y[p]>>4])<<(8*(p-first)));
        }
    }
    return uint16_t(~custom);
}

std::array<uint8_t,16> Pic2::encode_serial(PicIdentity id){
    if(id.upper>999||id.low_digit>9||id.game_year<1980||id.game_year>2155)
        throw std::invalid_argument("PIC identity requires upper 0..999, digit 0..9, game year 1980..2155");
    std::array<uint8_t,16> result{};
    uint32_t number=id.upper*1000000+123450+id.low_digit;
    std::array<uint8_t,9> digit{};
    for(unsigned i=9;i>0;--i){digit[i-1]=number%10;number/=10;}
    result[12]=id.random12;result[13]=id.random13;
    uint32_t temp=0x174*(id.game_year-1980)+0x1f*11+11;
    result[10]=uint8_t(temp>>8);result[11]=uint8_t(temp);
    temp=(digit[4]+digit[7]*10+digit[1]*100+5*result[13])*0x1bcd+0x1f3f0;
    for(unsigned i=0;i<3;++i)result[7+i]=uint8_t(temp>>(8*i));
    temp=(digit[6]+digit[8]*10+digit[0]*100+digit[2]*10000+2*result[13]+result[12])*0x107f+0x71e259;
    for(unsigned i=0;i<4;++i)result[3+i]=uint8_t(temp>>(8*i));
    temp=(digit[5]*10+digit[3]*100+result[12])*0x245+0x3d74;
    for(unsigned i=0;i<3;++i)result[i]=uint8_t(temp>>(8*i));
    return result;
}
Pic2::Pic2(const Pic2Seed& seed,uint64_t clock):serial_(seed.serial),nvram_(seed.nvram),
    year_offset_(seed.year_offset),latch_ticks_(clock/1000),half_second_ticks_(clock/2){
    if(!clock||clock>1000000000||clock%1000)
        throw std::invalid_argument("PIC2 bus clock must be 1000..1000000000 Hz and divisible by 1000");
    if(!set_base_time(seed.base_time))throw std::invalid_argument(error_);
}
bool Pic2::set_base_time(PicClock time){
    if(!valid_clock(time,year_offset_)){error_="invalid PIC2 explicit base date or year offset";return false;}
    base_time_=time;error_.clear();return true;
}
bool Pic2::load_nvram(const uint8_t* bytes,size_t length){
    if(!bytes||length!=nvram_.size()){error_="PIC2 NVRAM seed must be exactly 256 bytes";return false;}
    std::copy(bytes,bytes+length,nvram_.begin());error_.clear();return true;
}
void Pic2::advance(uint64_t ticks){
    latch_age_=ticks>std::numeric_limits<uint64_t>::max()-latch_age_?
        std::numeric_limits<uint64_t>::max():latch_age_+ticks;
    recent_time_left_=ticks>=recent_time_left_?0:recent_time_left_-ticks;
}
uint8_t Pic2::read()const{
    if(latch_&0xf00)return uint8_t(latch_);
    return index_<total_?0xff:0;
}
uint8_t Pic2::status(){
    if(!(latch_&0xf00))return 0;
    // Reference expiry is strictly greater-than, and this read still reports 1.
    if(latch_age_>latch_ticks_)latch_&=0xff;else latch_-=0x100;
    return 1;
}
void Pic2::write(uint8_t data){
    latch_=uint16_t((data&15)|0x480);latch_age_=0;
    if(!(data&0x10))return;
    const unsigned command=state_?(state_&15):(latch_&15);
    switch(command){
    case 0:
        if(index_<total_)latch_=uint16_t(0x400|buffer_[index_++]);
        break;
    case 1:
        if(index_<total_)latch_=uint16_t(0x400|buffer_[index_++]);
        else{buffer_=serial_;total_=16;index_=0;}
        break;
    case 3:
        index_=0;total_=7;
        if(recent_time_left_)std::copy_n(time_buffer_.begin(),7,buffer_.begin());
        else{
            // MAME deliberately uses base_datetime(), not current_datetime().
            const auto& t=base_time_;
            buffer_[0]=bcd(t.second);buffer_[1]=bcd(t.minute);buffer_[2]=bcd(t.hour);
            buffer_[3]=bcd(t.day_of_week);buffer_[4]=bcd(t.day);buffer_[5]=bcd(t.month);
            buffer_[6]=bcd(t.year-1900-year_offset_);
        }
        break;
    case 4:
        if(state_==0){state_=0x14;time_index_=0;}
        else if(state_==0x14){time_buffer_[time_index_]=uint8_t(latch_&15);state_=0x24;}
        else if(state_==0x24){
            time_buffer_[time_index_++]|=uint8_t(latch_<<4);
            if(time_index_<7)state_=0x14;
            else{recent_time_left_=half_second_ticks_;state_=0;}
        }
        break;
    case 5:
        if(state_==0)state_=0x15;
        else if(state_==0x15){nvram_address_=uint8_t(latch_&15);state_=0x25;}
        else if(state_==0x25){nvram_address_|=uint8_t(latch_<<4);state_=0x35;}
        else if(state_==0x35){nvram_[nvram_address_]=uint8_t(latch_&15);state_=0x45;}
        else if(state_==0x45){nvram_[nvram_address_]|=uint8_t(latch_<<4);state_=0;}
        break;
    case 6:
        if(state_==0)state_=0x16;
        else if(state_==0x16){nvram_address_=uint8_t(latch_&15);state_=0x26;}
        else if(state_==0x26){
            nvram_address_|=uint8_t(latch_<<4);state_=0;index_=0;total_=1;
            buffer_[0]=nvram_[nvram_address_];
        }
        break;
    case 8:latch_=uint16_t(0x400|(~command&0xff));break;
    default:break; // The reference leaves only the ready latch for other commands.
    }
}

Ioasic::Ioasic(const Pic2Seed& seed,uint64_t clock):pic_(seed,clock){
    reset();regs_[SoundControl]=1;
}
bool Ioasic::reject(const std::string& reason){error_=reason;return false;}
bool Ioasic::require_dcs(const char* operation){
    if(dcs_)return true;
    return reject(std::string("DCS2/ADSP-2104 backend required for IOASIC ")+operation);
}
bool Ioasic::dcs_result(bool ok,const char* operation){
    if(ok)return true;
    return reject(std::string("DCS2 ")+operation+" failed: "+std::string(dcs_->last_error()));
}
void Ioasic::reset(){
    shuffled_=false;sound_irq_=0x80;regs_[InterruptControl]=0;
    fifo_reset(true);update_irq();
    // ioasic_reset calls the first-generation PIC's reset_w, not a PIC2 reset.
    // Those first-generation latches are unused by this PIC2 interface.
}
void Ioasic::set_input_callback(unsigned port,std::function<uint32_t()> callback){
    if(port>=inputs_.size())throw std::out_of_range("IOASIC input port must be 0..3");
    inputs_[port]=std::move(callback);
}
void Ioasic::set_irq_callback(std::function<void(bool)> callback){
    irq_callback_=std::move(callback);if(irq_callback_)irq_callback_(irq_);
}
void Ioasic::set_serial_tx_callback(std::function<void(uint8_t)> callback){serial_tx_callback_=std::move(callback);}
void Ioasic::set_aux_output_callback(std::function<void(uint32_t)> callback){aux_callback_=std::move(callback);}
void Ioasic::update_irq(){
    uint16_t bits=uint16_t(0x2001|(sound_irq_&0xff)|(regs_[UartIn]&0x3f00));
    if(fifo_status()&8)bits|=8;
    regs_[InterruptStatus]=bits;
    const bool next=(regs_[InterruptControl]&1)&&(bits&regs_[InterruptControl]&0x3ffe);
    if(next!=irq_){irq_=next;if(irq_callback_)irq_callback_(next);}
}
void Ioasic::sound_input_empty(bool state){
    sound_irq_=state?uint16_t(sound_irq_|0x80):uint16_t(sound_irq_&~0x80u);update_irq();
}
void Ioasic::sound_output_full(bool state){
    sound_irq_=state?uint16_t(sound_irq_|0x40):uint16_t(sound_irq_&~0x40u);update_irq();
}
void Ioasic::serial_receive(uint8_t data){
    if(regs_[UartControl]&0x200){regs_[UartIn]=data|0x3000;update_irq();}
}
uint16_t Ioasic::fifo_status()const noexcept{
    return uint16_t((fifo_count_==0&&!force_full_?8:0)|
        (fifo_count_>=fifo_capacity/2?0x10:0)|(fifo_count_>=fifo_capacity||force_full_?0x20:0));
}
void Ioasic::export_fifo(std::vector<uint16_t>& words,bool& full,uint32_t& force_empty_pc)const{
    words.clear();
    for(unsigned i=0;i<fifo_count_;++i)words.push_back(fifo_[(fifo_out_+i)%fifo_capacity]);
    full=force_full_;force_empty_pc=force_empty_pc_;
}
void Ioasic::fifo_reset(bool asserted){
    if(dcs_)dcs_->fifo_event(2,asserted);
    if(asserted){fifo_in_=fifo_out_=fifo_count_=0;force_full_=false;update_irq();}
}
uint16_t Ioasic::fifo_read(uint32_t pc){
    if(!fifo_count_)return 0;
    const uint16_t data=fifo_[fifo_out_];fifo_out_=(fifo_out_+1)%fifo_capacity;
    --fifo_count_;update_irq();
    if(!fifo_count_&&dcs_)force_empty_pc_=pc;
    return data;
}
uint16_t Ioasic::fifo_status_for_dsp(uint32_t pc){
    uint16_t result=fifo_status();
    if(force_empty_pc_&&pc>=force_empty_pc_&&uint64_t(pc)<uint64_t(force_empty_pc_)+0x10){
        force_empty_pc_=0;result|=8;
    }
    return result;
}
bool Ioasic::fifo_write(uint16_t data){
    if(!require_dcs("FIFO write notification"))return false;
    if(fifo_count_<fifo_capacity){
        fifo_[fifo_in_]=data;fifo_in_=(fifo_in_+1)%fifo_capacity;++fifo_count_;update_irq();
        dcs_->fifo_event(0,data);
    }
    if(!dcs_result(dcs_->fifo_notify(fifo_count_,fifo_capacity),"FIFO write notification"))return false;
    error_.clear();return true;
}
bool Ioasic::fifo_full_write(){
    if(!require_dcs("FIFO full notification"))return false;
    force_full_=true;update_irq();dcs_->fifo_event(1,0);
    if(!dcs_result(dcs_->fifo_notify(fifo_count_,fifo_capacity),"FIFO full notification"))return false;
    error_.clear();return true;
}
bool Ioasic::input_port(unsigned port,uint32_t& value){
    if(port>=inputs_.size())return reject("IOASIC input port must be 0..3");
    if(!inputs_[port])return reject("IOASIC input port "+std::to_string(port)+" has no explicit input source");
    value=inputs_[port]();error_.clear();return true;
}
bool Ioasic::valid_packed(uint32_t offset,unsigned width){
    if(width!=1&&width!=2&&width!=4&&width!=8)return reject("invalid IOASIC packed width");
    if(offset&(width-1))return reject("unaligned IOASIC packed access");
    if(uint64_t(offset)+width>0x40)return reject("IOASIC packed offset outside CS6 register map");
    return true;
}
bool Ioasic::logical_register(unsigned raw,unsigned& logical){
    if(shuffled_){logical=GauntdlShuffle[raw&15];return true;}
    if(raw>=regs_.size())return reject("unverified IOASIC unshuffled register alias beyond 15");
    logical=raw;return true;
}
bool Ioasic::read_register(unsigned raw,uint32_t& value){
    unsigned reg;if(!logical_register(raw,reg))return false;
    uint32_t result=regs_[reg];
    if(reg<=Port3){
        if(reg==Port0&&!shuffled_)result=0x2001;
        else{
            if(!inputs_[reg])return reject("IOASIC input port "+std::to_string(reg)+" has no explicit input source");
            result=inputs_[reg]();
        }
    }else switch(reg){
    case UartIn:
        regs_[reg]&=~0x1000u;
        if((result&0xff)==0x0d)regs_[reg]=0x300a;
        update_irq();break;
    case SoundStatus:{
        if(!require_dcs("sound status read"))return false;
        uint16_t control=0,data2=0;
        if(!dcs_result(dcs_->control_read(control),"control read")||
           !dcs_result(dcs_->data2_read(data2),"data2 read"))return false;
        result=(((control>>4)^0x40)&0xc0)|(fifo_status()&0x38)|(data2&0xff00);break;
    }
    case SoundIn:{
        if(!require_dcs("sound data read/acknowledgment"))return false;
        uint16_t data=0;
        if(!dcs_result(dcs_->data_read(data),"data read")||
           !dcs_result(dcs_->acknowledge(),"automatic acknowledgment"))return false;
        result=data;break;
    }
    case PicIn:{const uint8_t data=pic_.read();result=data|(uint32_t(pic_.status())<<8);break;}
    default:break;
    }
    value=result;return true;
}
bool Ioasic::write_register(unsigned raw,uint32_t data){
    unsigned reg;if(!logical_register(raw,reg))return false;
    if((reg==SoundControl||reg==SoundOut||reg==SoundIn)&&!require_dcs("sound register write"))return false;
    // packed_w selects a complete 16-bit register even for a byte write.
    if(shuffled_)regs_[reg]=(regs_[reg]&0xffff0000u)|(data&0xffff);
    const uint32_t value=regs_[reg];
    switch(reg){
    case Port0:
        if(data==0xe2){shuffled_=true;regs_[InterruptControl]=0;regs_[UartControl]=0;}
        break;
    case UartOut:
        if(regs_[UartControl]&0x800)regs_[UartIn]=(value&0xff)|0x3000;
        else{if(serial_tx_callback_)serial_tx_callback_(uint8_t(data));regs_[UartIn]|=0x2000;}
        update_irq();break;
    case SoundControl:
        if(!dcs_result(dcs_->reset_line(!(value&1)),"reset line"))return false;
        fifo_reset((~value&4)!=0);break;
    case SoundOut:
        if(!dcs_result(dcs_->data_write(uint16_t(value)),"data write"))return false;
        break;
    case SoundIn:
        if(!dcs_result(dcs_->acknowledge(),"explicit acknowledgment"))return false;
        break;
    case PicOut:pic_.write(uint8_t(value));break;
    case PicIn:if(aux_callback_)aux_callback_(data);break;
    case InterruptControl:update_irq();break;
    default:break;
    }
    return true;
}
bool Ioasic::read_packed(uint32_t offset,unsigned width,uint64_t& value){
    if(!valid_packed(offset,width))return false;
    uint64_t result=0;
    for(unsigned done=0;done<width;){
        const unsigned at=offset+done,within=at&1,n=std::min(width-done,2-within);
        uint32_t data=0;if(!read_register(at/2,data))return false;
        const uint32_t mask=n==2?0xffff:0xff;
        result|=uint64_t((data>>(8*within))&mask)<<(8*done);done+=n;
    }
    value=result;error_.clear();return true;
}
bool Ioasic::write_packed(uint32_t offset,unsigned width,uint64_t value){
    if(!valid_packed(offset,width))return false;
    for(unsigned done=0;done<width;){
        const unsigned at=offset+done,within=at&1,n=std::min(width-done,2-within);
        const uint32_t mask=n==2?0xffff:0xff;
        const uint32_t data=uint32_t((value>>(8*done))&mask)<<(8*within);
        if(!write_register(at/2,data))return false;
        done+=n;
    }
    error_.clear();return true;
}
} // namespace gdl
