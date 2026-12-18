#include <stdexcept>
// SPDX-License-Identifier: BSD-3-Clause
// Adapted from MAME ins8250/diserial: smf, Carl, Miodrag Milanovic, Vas Crabb.
#ifndef GDL_UART16550_H
#define GDL_UART16550_H
#include <array>
#include <cstdint>
#include <cstddef>
#include <functional>
#include <limits>
#include <map>
#include <stdexcept>
#include <string>
#include <utility>

namespace gdl {
class Uart16550 {
public:
    explicit Uart16550(uint32_t clock_hz=8333333,uint64_t bus_hz=100000000);
    Uart16550(const Uart16550&)=delete;
    Uart16550& operator=(const Uart16550&)=delete;
    void reset();
    uint8_t read(unsigned offset,bool side_effects=true);
    void write(unsigned offset,uint8_t data);
    void advance(uint64_t bus_ticks);
    uint64_t quiet_bus_ticks() const noexcept;
    void advance_attoseconds(uint64_t elapsed);
    void load_idle_state(const uint8_t* bytes,size_t length);
    bool irq() const{return irq_level_;}
    bool clock_running() const{return !tx_timer_.remaining.is_never()||!rx_timer_.remaining.is_never()||!timeout_timer_.remaining.is_never();}
    void set_tx_byte_callback(std::function<void(uint8_t)> callback){tx_byte_=std::move(callback);}
    void rx_w(int state);
    void dcd_w(int state);
    void dsr_w(int state);
    void ri_w(int state);
    void cts_w(int state);
    std::map<std::string,uint64_t> diagnostic_state() const;

    template<class Archive> void state(Archive& ar) {
        const uint32_t expected_clock=clock_hz_;const uint64_t expected_bus_hz=bus_hz_,expected_bus_tick=bus_tick_;
        ar(m_regs,m_int_pending,irq_level_,clock_hz_,bus_hz_,bus_tick_,m_txd,m_rxd,m_dcd,m_dsr,m_ri,m_cts,m_rintlvl,m_rhead,m_rtail,m_rnum,m_thead,m_ttail,m_rfifo,m_efifo,m_tfifo,rx_timer_,tx_timer_,timeout_timer_,m_rcv_rate,m_tra_rate,m_start_bit_hack_for_external_clocks,m_df_start_bit_count,m_df_word_length,m_df_parity,m_df_stop_bit_count,m_df_min_rx_stop_bit_count,m_rcv_register_data,m_rcv_flags,m_rcv_bit_count_received,m_rcv_bit_count,m_rcv_byte_received,m_rcv_framing_error,m_rcv_parity_error,m_tra_register_data,m_tra_flags,m_tra_bit_count_transmitted,m_tra_bit_count,m_rcv_line,m_tra_clock_state,m_rcv_clock_state,active_tx_byte_);
        if(m_rhead<0||m_rhead>=16||m_rtail<0||m_rtail>=16||m_thead<0||m_thead>=16||m_ttail<0||m_ttail>=16||m_rnum<0||m_rnum>16||
           clock_hz_!=expected_clock||bus_hz_!=expected_bus_hz||bus_tick_!=expected_bus_tick|| // fixed board clocks; bus_tick_ is a divisor
           // advance_attoseconds() re-arms a fired serial timer with its period: a zero (or sub-bus-tick) period never
           // lets elapsed time drain. A running UART's half-bit period is at least 8 UART clocks (divisor 1); a one-shot
           // timer's period is "never" (UINT64_MAX). clock_hz_ equals the constructor's nonzero value at this point.
           rx_timer_.period.value<(1000000000000000000ull/clock_hz_)*8||tx_timer_.period.value<(1000000000000000000ull/clock_hz_)*8||
           // Shift counts in the serial frame code: word length <=8, receive frame <=16 bits, transmit position inside its frame.
           m_df_word_length>8||m_rcv_bit_count>16||m_tra_bit_count>16||m_tra_bit_count_transmitted>m_tra_bit_count)
            throw std::runtime_error("invalid UART checkpoint");
    }
private:
    using u8=uint8_t;using u16=uint16_t;using u32=uint32_t;using offs_t=unsigned;
    struct Duration {
        uint64_t value=UINT64_MAX;
        bool is_never()const{return value==UINT64_MAX;}
        static const Duration never;
        static Duration from_hz(uint64_t hz);
        friend Duration operator*(Duration value,uint64_t factor){
            if(value.is_never())return value;
            if(factor&&value.value>=UINT64_MAX/factor)throw std::overflow_error("UART duration overflow");
            return {value.value*factor};
        }
        friend Duration operator/(Duration value,uint64_t divisor){
            if(!divisor)throw std::invalid_argument("UART duration divisor is zero");
            return value.is_never()?value:Duration{value.value/divisor};
        }
    };
    using attotime=Duration;
    struct Timer {
        Duration remaining{},period{};
        void adjust(Duration delay,int=0,Duration repeat=Duration::never){remaining=delay;period=repeat;}
    };
    enum class dev_type{INS8250,INS8250A,NS16450,NS16550,NS16550A};
    static constexpr dev_type m_device_type=dev_type::NS16550;
    enum parity_t{PARITY_NONE,PARITY_ODD,PARITY_EVEN,PARITY_MARK,PARITY_SPACE};
    enum stop_bits_t{STOP_BITS_0,STOP_BITS_1,STOP_BITS_1_5,STOP_BITS_2};
    static constexpr unsigned RECEIVE_REGISTER_WAITING_FOR_START_BIT=1,RECEIVE_REGISTER_SYNCHRONISED=2,RECEIVE_REGISTER_FULL=4,TRANSMIT_REGISTER_EMPTY=1;
    struct Registers {
        u8 thr=0,rbr=0,ier=0;u16 dl=0;
        u8 iir=0,fcr=0,lcr=0,mcr=0,lsr=0,msr=0,scr=0;
        // Field by field with zero bytes where the struct has padding: the same 14 bytes as the old raw copy, but
        // never stale memory (state_archive.h CheckpointRawBytes).
        template<class Archive> void state(Archive& ar){u8 pad=0,tail=0;ar(thr,rbr,ier,pad,dl,iir,fcr,lcr,mcr,lsr,msr,scr,tail);}
    } m_regs;
    u8 m_int_pending=0;
    bool irq_level_=false;
    uint32_t clock_hz_;
    uint64_t bus_hz_,bus_tick_;
    std::function<void(uint8_t)> tx_byte_;
    std::function<void(int)> m_out_int_cb,m_out_tx_cb,m_out_dtr_cb,m_out_rts_cb,m_out_out1_cb,m_out_out2_cb;
    int m_txd=1,m_rxd=1,m_dcd=1,m_dsr=1,m_ri=1,m_cts=1;
    int m_rintlvl=0,m_rhead=0,m_rtail=0,m_rnum=0,m_thead=0,m_ttail=0;
    u8 m_rfifo[16]{},m_efifo[16]{},m_tfifo[16]{};
    Timer rx_timer_,tx_timer_,timeout_timer_;
    Timer *m_rcv_clock=&rx_timer_,*m_tra_clock=&tx_timer_,*m_timeout=&timeout_timer_;
    Duration m_rcv_rate{},m_tra_rate{};
    bool m_start_bit_hack_for_external_clocks=false;
    int m_df_start_bit_count=0;
    u8 m_df_word_length=0,m_df_parity=PARITY_NONE,m_df_stop_bit_count=0,m_df_min_rx_stop_bit_count=0;
    u16 m_rcv_register_data=0x8000;
    u8 m_rcv_flags=0,m_rcv_bit_count_received=0,m_rcv_bit_count=0,m_rcv_byte_received=0;
    bool m_rcv_framing_error=false,m_rcv_parity_error=false;
    u16 m_tra_register_data=0;
    u8 m_tra_flags=TRANSMIT_REGISTER_EMPTY,m_tra_bit_count_transmitted=0,m_tra_bit_count=0,m_rcv_line=0;
    int m_tra_clock_state=0,m_rcv_clock_state=0;
    u8 active_tx_byte_=0;

    uint32_t clock()const{return clock_hz_;}
    void update_interrupt();void trigger_int(int);void clear_int(int);void update_msr();
    void update_baud_rate();void set_fcr(u8);void push_tx(u8);u8 pop_rx();void set_timer();
    void base_reset();void rcv_complete();void tra_complete();void tra_callback();
    void unbuffered_rcv_complete();void unbuffered_tra_complete();
    void set_rcv_rate(const Duration&);void set_tra_rate(const Duration&);
    void set_rate(u32 frequency,int divisor){auto value=(frequency&&divisor)?Duration::from_hz(frequency)*uint64_t(divisor):Duration::never;set_rcv_rate(value);set_tra_rate(value);}
    void set_data_frame(int,int,parity_t,stop_bits_t);
    void receive_register_reset();void receive_register_update_bit(int);void receive_register_extract();
    void serial_rx_w(int);void transmit_register_reset();void transmit_register_add_bit(int);
    void transmit_register_setup(u8);u8 transmit_register_get_data_bit();
    void tra_edge();void rcv_edge();void tx_clock_w(int);void rx_clock_w(int);
    bool is_receive_register_full()const{return m_rcv_flags&RECEIVE_REGISTER_FULL;}
    bool is_transmit_register_empty()const{return m_tra_flags&TRANSMIT_REGISTER_EMPTY;}
    bool is_receive_framing_error()const{return m_rcv_framing_error;}
    bool is_receive_parity_error()const{return m_rcv_parity_error;}
    u8 get_received_char()const{return m_rcv_byte_received;}
    void rcv_callback(){receive_register_update_bit(m_rcv_line);}
};
}
#endif
