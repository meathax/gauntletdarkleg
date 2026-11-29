#include <stdexcept>
// SPDX-License-Identifier: BSD-3-Clause
#pragma once
// Bounded Vegas SIO/CPU-I/O and M48T37 implementation; no IOASIC/PIC/DCS stub.
#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>

namespace gdl {
struct RtcDateTime {
    unsigned year, month, day, day_of_week, hour, minute, second;
    // day_of_week is the RTC's 1..7 (Sunday..Saturday), not a zero-based index.
};
enum class VegasResetLine { Ioasic, Audio, Ethernet, WatchdogSystem };

class VegasIo {
public:
    static constexpr size_t nvram_size = 0x8000;
    // Explicit date avoids an implicit host wall-clock dependency in replay.
    explicit VegasIo(RtcDateTime initial_time, uint64_t bus_clock_hz = 100000000);
    void reset(); // SIO and CPU-I/O reset; RTC/SRAM/watchdog storage persists.
    void advance(uint64_t bus_ticks);
    uint64_t quiet_bus_ticks() const noexcept;
    bool read_cs(unsigned cs, uint32_t offset, unsigned width, uint64_t& value);
    bool write_cs(unsigned cs, uint32_t offset, unsigned width, uint64_t value);
    const std::string& last_error() const noexcept { return error_; }

    // NVRAM load follows MAME: persistent SRAM is loaded, while the supplied
    // RTC time remains authoritative. Watchdog timers are not armed by loading.
    bool load_nvram(const uint8_t* bytes, size_t length);
    const std::array<uint8_t,nvram_size>& nvram() const noexcept { return nvram_; }
    // GDLRTC1 capture: full SRAM/read latch, independent raw RTC counters and
    // exact phase of the1Hz timer. Active/pending watchdog captures require
    // additional source timer/IRQ state and are explicitly rejected.
    static constexpr size_t rtc_state_size = 64 + nvram_size;
    bool load_rtc_state(const uint8_t* bytes, size_t length);
    std::array<uint8_t,9> rtc_counters() const noexcept;
    uint64_t rtc_next_second_attoseconds() const noexcept { return until_second_attoseconds_; }
    uint64_t rtc_bus_conversion_remainder() const noexcept { return bus_conversion_remainder_; }
    bool set_time(RtcDateTime time);
    bool irq() const noexcept { return irq_line_; }
    bool reset_level(VegasResetLine line) const noexcept;
    bool cmos_unlocked() const noexcept { return cmos_unlocked_; }

    void set_irq_callback(std::function<void(bool)> callback); // Route to Nile PCI C.
    void set_reset_callback(std::function<void(VegasResetLine,bool)> callback);
    // Original Vegas charges 30 CPU cycles per RTC register word read.
    // Parent runtime charges these cycles; callback must not alter render FPS.
    void set_cpu_wait_callback(std::function<void(uint32_t)> callback);
    void set_ioasic_irq(bool level);
    void set_ethernet_irq(bool level);
    void set_duart_irq(bool level);
    void vblank(bool level); // Driven by guest video timing, never host presents.
    void set_sio_8way_inputs(const std::array<uint16_t,4>& raw_active_high_ports);

    template<class Archive> void state(Archive& ar) {
        const uint64_t expected_clock=clock_hz_,expected_tick=bus_tick_attoseconds_,expected_fraction=bus_tick_fraction_;
        ar(nvram_,cpu_io_,sio_8way_,resets_,sio_reset_,sio_enable_,sio_state_,sio_led_,cmos_unlocked_,duart_irq_,irq_line_,clock_hz_,until_second_attoseconds_,bus_tick_attoseconds_,bus_tick_fraction_,bus_conversion_remainder_,watchdog_left_,watchdog_delay_,watchdog_armed_,rtc_control_,second_,minute_,hour_,weekday_,day_,month_,year_,century_);
        // clock_hz_ divides in advance(); the bus tick constants derive from it.
        if(clock_hz_!=expected_clock||bus_tick_attoseconds_!=expected_tick||bus_tick_fraction_!=expected_fraction||
           bus_conversion_remainder_>=clock_hz_)
            throw std::runtime_error("invalid Vegas I/O checkpoint");
    }
private:
    std::array<uint8_t,nvram_size> nvram_{};
    std::array<uint8_t,4> cpu_io_{};
    std::array<uint16_t,4> sio_8way_{};
    std::array<bool,4> resets_{};
    uint8_t sio_reset_=0, sio_enable_=0, sio_state_=0, sio_led_=0;
    bool cmos_unlocked_=false, duart_irq_=false, irq_line_=false;
    uint64_t clock_hz_, until_second_attoseconds_=1000000000000000000ULL;
    uint64_t bus_tick_attoseconds_=0,bus_tick_fraction_=0;
    uint64_t bus_conversion_remainder_=0, watchdog_left_=0, watchdog_delay_=0;
    bool watchdog_armed_=false;
    uint8_t rtc_control_=0, second_=0, minute_=0, hour_=0, weekday_=1;
    uint8_t day_=1, month_=1, year_=0, century_=20;
    std::function<void(bool)> irq_callback_;
    std::function<void(VegasResetLine,bool)> reset_callback_;
    std::function<void(uint32_t)> wait_callback_;
    std::string error_;
    bool reject(const char* reason);
    bool valid_access(uint32_t offset,unsigned width,uint32_t length);
    void update_irq();
    void set_source(uint8_t mask,bool state);
    void set_reset(VegasResetLine line,bool asserted,bool notify_always=false);
    void reset_sio();
    uint8_t sio_read(uint32_t offset);
    void sio_write(uint32_t offset,uint8_t value);
    void cpu_io_write(unsigned offset,uint8_t value);
    uint8_t timekeeper_read(unsigned offset);
    void timekeeper_write(unsigned offset,uint8_t value);
    void counters_to_ram();
    void counters_from_ram();
    void tick_second();
    void watchdog_expired();
    void watchdog_kick();
};
} // namespace gdl
