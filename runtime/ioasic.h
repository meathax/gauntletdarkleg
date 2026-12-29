#include <stdexcept>
// SPDX-License-Identifier: BSD-3-Clause
#pragma once
// Midway PIC2 / Gauntlet Dark Legacy IOASIC protocol.
// Derived from MAME midwayic.cpp, copyright Aaron Giles, BSD-3-Clause.
#include <array>
#include <vector>
#include "analog_movement.h"
#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <string_view>

namespace gdl {
struct PicClock {
    unsigned year, month, day, day_of_week, hour, minute, second;
};
struct PicIdentity {
    unsigned upper, low_digit, game_year;
    uint8_t random12, random13;
};
struct Pic2Seed {
    std::array<uint8_t,16> serial;
    PicClock base_time;
    unsigned year_offset;
    std::array<uint8_t,256> nvram;
};

// Vegas gauntleg/GDL input definitions, including the active-low CUSTOM port
// inversion applied by MAME ioport.cpp after gauntleg_p12_r/gauntleg_p34_r.
struct GauntdlInputs {
    std::array<AnalogMovement,4> analog{}; // host-only, never changes cabinet port encoding
    bool unlock_characters=false;          // host-only: the Cheats tab's unlock (runtime/cheats.h), never a port bit
    uint8_t code_characters=0;             // host-only: bit per player who may pick code characters (runtime/code_characters.h)
    std::array<uint8_t,4> companion_choices{}; // one-based character_choices by game seat
    // Host-only play style (runtime/console_play.h), never port bits.
    bool free_play=false,continue_countdown=true,console_saves=false,ingame_notifications=true;
    float health_gold=0.0f;
    uint8_t boss_pace=0;                   // host-only (runtime/boss_pace.h): 0 arcade, 1 balanced, 2 fast
    uint32_t arcade_mask=0,arcade_bits=0;  // host-only Game Options from the same local input snapshot
    uint16_t dips=0x7fff, system=0xffff;
    // Per-player active-high bits: up/down/left/right, fight, magic, turbo.
    std::array<uint8_t,4> pressed{};
    // Already calibrated/reversed values in the reference's 0..0x6f range.
    std::array<uint8_t,4> axis_x{{0x38,0x38,0x38,0x38}};
    std::array<uint8_t,4> axis_y{{0x38,0x38,0x38,0x38}};
    uint32_t port(unsigned index)const;
    std::array<uint16_t,4> sio_ports()const;
};

class Pic2 {
public:
    // All identity/date/NVRAM inputs are explicit; no host RNG or wall clock.
    explicit Pic2(const Pic2Seed& seed, uint64_t bus_clock_hz=100000000);
    static std::array<uint8_t,16> encode_serial(PicIdentity identity);
    void advance(uint64_t bus_ticks);
    uint8_t read() const;
    uint8_t status();
    void write(uint8_t data);
    bool set_base_time(PicClock time);
    bool load_nvram(const uint8_t* bytes,size_t length);
    const std::array<uint8_t,256>& nvram()const noexcept{return nvram_;}
    const std::array<uint8_t,16>& serial()const noexcept{return serial_;}
    const std::string& last_error()const noexcept{return error_;}
    template<class Archive> void state(Archive& ar) {
        ar(serial_,buffer_,nvram_,time_buffer_,base_time_,year_offset_,latch_ticks_,half_second_ticks_,latch_age_,recent_time_left_,latch_,state_,index_,total_,nvram_address_,time_index_);
        // time_buffer_ has 8 entries and write() stores to time_buffer_[time_index_]
        // while a time command is in progress; a running PIC never exceeds 7.
        if(index_>16||total_>16||time_index_>7)throw std::runtime_error("invalid PIC checkpoint");
    }
private:
    std::array<uint8_t,16> serial_{},buffer_{};
    std::array<uint8_t,256> nvram_{};
    std::array<uint8_t,8> time_buffer_{};
    PicClock base_time_{};
    unsigned year_offset_;
    uint64_t latch_ticks_,half_second_ticks_,latch_age_=0,recent_time_left_=0;
    uint16_t latch_=0;
    uint8_t state_=0,index_=0,total_=0,nvram_address_=0,time_index_=0;
    std::string error_;
};

// Host-to-DSP operations. A production implementation must execute the DCS2
// board and DSP. No implementation is supplied by this protocol component.
class DcsAudioInterface {
public:
    virtual ~DcsAudioInterface()=default;
    virtual bool control_read(uint16_t& value)=0;
    virtual bool data_read(uint16_t& value)=0;
    virtual bool data2_read(uint16_t& value)=0;
    virtual bool data_write(uint16_t value)=0;
    virtual bool acknowledge()=0;
    virtual bool reset_line(bool asserted)=0;
    virtual bool fifo_notify(unsigned count,unsigned capacity)=0;
    // Host sound FIFO events with their data (0 = word pushed, 1 = forced full, 2 = reset, data = asserted), for the
    // stem shadow boards (dcs2.h). Called before the matching fifo_notify; no effect on the board itself.
    virtual void fifo_event(unsigned kind,uint16_t data){(void)kind;(void)data;}
    virtual std::string_view last_error()const noexcept=0;
};

class Ioasic {
public:
    static constexpr unsigned fifo_capacity=512;
    explicit Ioasic(const Pic2Seed& seed,uint64_t bus_clock_hz=100000000);
    // Matches ioasic_reset/SIO reset: PIC2 command state and SRAM persist.
    void reset();
    void advance(uint64_t bus_ticks){pic_.advance(bus_ticks);}
    bool read_packed(uint32_t byte_offset,unsigned width,uint64_t& value);
    bool write_packed(uint32_t byte_offset,unsigned width,uint64_t value);
    const std::string& last_error()const noexcept{return error_;}
    Pic2& pic()noexcept{return pic_;}
    const Pic2& pic()const noexcept{return pic_;}
    bool shuffle_active()const noexcept{return shuffled_;}
    bool irq()const noexcept{return irq_;}
    void set_dcs(DcsAudioInterface* dcs)noexcept{dcs_=dcs;} // Borrowed lifetime.
    void set_input_callback(unsigned port,std::function<uint32_t()> callback);
    void set_irq_callback(std::function<void(bool)> callback);
    void set_serial_tx_callback(std::function<void(uint8_t)> callback);
    void set_aux_output_callback(std::function<void(uint32_t)> callback);
    void serial_receive(uint8_t data);
    void sound_input_empty(bool state);
    void sound_output_full(bool state);

    bool fifo_write(uint16_t data);
    bool fifo_full_write();
    bool input_port(unsigned port,uint32_t& value);
    void fifo_reset(bool asserted);
    // DSP callbacks: pass the actual DSP PC for the reference's empty-window
    // behavior. CPU-side status reads do not use that DSP-specific condition.
    uint16_t fifo_read(uint32_t dcs_pc);
    // The FIFO's current contents (oldest first), forced-full flag and forced-empty program counter.
    void export_fifo(std::vector<uint16_t>& words,bool& full,uint32_t& force_empty_pc)const;
    uint16_t fifo_status_for_dsp(uint32_t dcs_pc);
    uint16_t fifo_status()const noexcept;
    unsigned fifo_count()const noexcept{return fifo_count_;}
    size_t fifo_space()const noexcept{return fifo_capacity-fifo_count_;}
    template<class Archive> void state(Archive& ar) {
        ar(pic_,regs_,fifo_,shuffled_,irq_,force_full_,sound_irq_,fifo_in_,fifo_out_,fifo_count_,force_empty_pc_);
        if(fifo_in_>=fifo_capacity||fifo_out_>=fifo_capacity||fifo_count_>fifo_capacity)throw std::runtime_error("invalid IOASIC checkpoint");
    }
private:
    Pic2 pic_;
    DcsAudioInterface* dcs_=nullptr;
    std::array<uint32_t,16> regs_{};
    std::array<uint16_t,fifo_capacity> fifo_{};
    std::array<std::function<uint32_t()>,4> inputs_;
    std::function<void(bool)> irq_callback_;
    std::function<void(uint8_t)> serial_tx_callback_;
    std::function<void(uint32_t)> aux_callback_;
    bool shuffled_=false,irq_=false,force_full_=false;
    uint16_t sound_irq_=0x80;
    unsigned fifo_in_=0,fifo_out_=0,fifo_count_=0;
    uint32_t force_empty_pc_=0;
    std::string error_;
    bool reject(const std::string& reason);
    bool require_dcs(const char* operation);
    bool dcs_result(bool ok,const char* operation);
    bool valid_packed(uint32_t offset,unsigned width);
    bool logical_register(unsigned raw,unsigned& logical);
    bool read_register(unsigned raw,uint32_t& value);
    bool write_register(unsigned raw,uint32_t data);
    void update_irq();
};
} // namespace gdl
