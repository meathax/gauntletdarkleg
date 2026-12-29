#include "dcs_command_filter.h"
#include "dcs_stems.h"
#include <stdexcept>
#include <memory>
// SPDX-License-Identifier: BSD-3-Clause
// Vegas DCS2 board; adapted from MAME dcs.cpp, copyright Aaron Giles.
#pragma once
#include "adsp2104.h"
#include "ioasic.h"
#include <array>
#include <cstdint>
#include <cstddef>
#include <deque>
#include <functional>
#include <string>
#include <vector>

namespace gdl {
// Genuine ADSP-2104 execution plus the 4 MiB RAM-based Vegas DCS2 board.
// All timing is integer DSP cycles or rational conversions from 100 MHz ticks.
// Device interleave is bounded by calls to advance_bus_ticks; see the validation
// limits in docs/dcs_backend.md before using this as a lockstep timing oracle.
class Dcs2 final:public DcsAudioInterface,public Adsp2104Bus {
public:
    static constexpr uint32_t dsp_clock_hz=16000000;
    static constexpr size_t boot_rom_bytes=32768,dram_words=0x200000;
    explicit Dcs2(const uint8_t* boot_rom,size_t length);
    ~Dcs2();
    Dcs2(const Dcs2&)=delete;
    Dcs2(Dcs2&&)=delete; // fetch_view_ points into this object's own members
    Dcs2& operator=(Dcs2&&)=delete;
    Dcs2& operator=(const Dcs2&)=delete;
    bool advance_bus_ticks(uint64_t ticks);
    // Exclusive horizon: no observable DSP operation, timer or synchronization
    // callback can run during this many additional 100 MHz ticks. A proved
    // stable self-jump/polling loop or private prefix may retire internally.
    // Prefixes use the original executor; folded loops retain their exact
    // register/counter effects, with scalar execution at observable boundaries.
    // With run-ahead enabled the DSP may already have executed private
    // instructions past bus time (docs/dcs_decoupling.md); the horizon is then
    // the distance to the first instruction that was not executed.
    uint64_t quiet_bus_ticks()noexcept;
    // Run-ahead: execute instructions that touch only DSP registers, program
    // reads and private RAM before bus time reaches them, stopping before any
    // host-coupled access, timer deadline or eligible interrupt. Host actions
    // the DSP can observe first roll back to the exact bus-time state.
    // Off by default, so direct users of this class see lock-step state.
    void set_run_ahead(bool enabled);
    bool run_ahead()const noexcept{return run_ahead_;}
    // Make registers and memory equal to their bus-time values (rollback).
    void settle();
    uint64_t cycles_ahead()const noexcept{return ahead_;}
    struct Stats {
        // Host actions (IOASIC side).
        uint64_t host_data_writes=0,host_data_writes_hle=0,host_data_reads=0,host_empty_reads=0;
        uint64_t host_acks=0,host_status_reads=0,host_reset_asserts=0,host_reset_releases=0;
        uint64_t host_fifo_notifies=0,host_fifo_words=0;
        // DSP actions the host or board can observe.
        uint64_t dsp_output_writes=0,dsp_input_reads=0,dsp_input_acks=0,dsp_control_writes=0,dsp_control_reads=0;
        uint64_t dsp_status_reads=0,dsp_fifo_reads=0,dsp_sdrc_reads=0,dsp_sdrc_writes=0;
        uint64_t dsp_register_reads=0,dsp_register_writes=0,dsp_poll_reads=0,dsp_poll_writes=0;
        uint64_t dsp_program_writes=0,dsp_sport_transmits=0,dsp_timer_enables=0;
        uint64_t flag_callbacks=0,pcm_blocks=0,pcm_frames=0;
        std::array<uint64_t,8> timers{};
        // Execution paths, in DSP instructions unless noted.
        uint64_t scalar_steps=0,prefix_instructions=0,polling_folds=0,self_jump_folds=0;
        uint64_t ahead_sessions=0,ahead_instructions=0,ahead_cycles=0,ahead_commits=0;
        uint64_t rollbacks=0,rollback_discarded=0,rollback_reexecuted=0;
        uint64_t stop_unsafe=0,stop_irq=0,stop_deadline=0,stop_cap=0;
        std::array<uint64_t,5> stop_address{}; // mailbox/FIFO, SDRC, poll word, control registers, unmapped
        std::array<uint64_t,256> unsafe_opcode{};
    };
    const Stats& stats()const noexcept{return stats_;}
    bool advance_dsp_cycles(uint64_t cycles);
    // ---- Stem shadows (host sound overhaul, dcs_stems.h; docs/audio/STEMS.md) ----
    // One shadow board per role. Each is a second Dcs2 that re-executes the primary's exact call sequence (the
    // "journal": every host call and every host-callback result, with nested calls in their frames) and differs only in
    // the command words its stem filter rewrites. The shadow's PCM is the stem. Roles apply at the next outermost call
    // (the shadows are cloned from the primary's state then); an empty list removes the shadows. With no shadows
    // nothing is journaled and the board behaves exactly as before.
    // Delivered instead of the plain PCM callback while shadows exist: mix, one block per stem, same frame count.
    using StemPcmCallback=std::function<void(const int16_t* mix,const int16_t* const* stems,unsigned count,size_t frames,
                                             uint32_t numerator,uint32_t denominator)>;
    void set_stem_roles(std::vector<StemRole> roles);
    void set_stem_pcm_callback(StemPcmCallback callback){stem_pcm_=std::move(callback);}
    unsigned stem_shadow_count()const noexcept{return unsigned(shadow_workers_.empty()?shadows_.size():shadow_workers_.size());}
    // replay_seconds: wall time the shadows used, estimated from every 64th call.
    struct StemStats {uint64_t blocks=0,journal_entries=0,journal_peak=0,desyncs=0,created=0,fifo_overflow=0;double replay_seconds=0;};
    const StemStats& stem_stats()const noexcept{return stem_stats_;}
    // Debug/reference harness: execute one original instruction, processing its
    // real bus effects. This is separate from the main-CPU interleave schedule.
    bool step_instruction();
    Adsp2104& cpu()noexcept{return cpu_;}
    const Adsp2104& cpu()const noexcept{return cpu_;}
    uint64_t cycles()const noexcept{return cycles_;}
    unsigned bus_phase()const noexcept{return bus_phase_;}
    unsigned cycle_debt()const noexcept{return cycle_debt_;}
    bool reset_asserted()const noexcept{return reset_asserted_;}
    bool input_empty()const noexcept{return input_empty_;}
    uint64_t pcm_frames()const noexcept{return pcm_frames_;}
    std::string_view last_error()const noexcept override{return error_;}
    void set_input_empty_callback(std::function<void(bool)> callback);
    void set_output_full_callback(std::function<void(bool)> callback);
    void set_output_event_callback(std::function<void()> callback){output_event_=std::move(callback);}
    void set_fifo_callbacks(std::function<uint16_t(uint32_t)> read,
        std::function<uint16_t(uint32_t)> status);
    void set_host_wait_callback(std::function<void(uint32_t)> callback){host_wait_=std::move(callback);}
    // Interleaved signed 16-bit channel0/channel1; frequency is numerator /
    // denominator Hz. Vegas routes DCS channel0 to right, channel1 to left.
    void set_pcm_callback(std::function<void(const int16_t*,size_t,uint32_t,uint32_t)> callback){pcm_=std::move(callback);}
    bool control_read(uint16_t& value)override;
    bool peek_output(uint16_t& value)const noexcept;
    bool data_read(uint16_t& value)override;
    bool data2_read(uint16_t& value)override;
    bool data_write(uint16_t value)override;
    bool acknowledge()override;
    bool reset_line(bool asserted)override;
    bool fifo_notify(unsigned count,unsigned capacity)override;
    void fifo_event(unsigned kind,uint16_t data)override;
    // Fills the host's IOASIC FIFO contents when shadows are cloned from a running board (hardware.cpp).
    void set_fifo_snapshot_callback(std::function<void(std::vector<uint16_t>&,bool&,uint32_t&)> callback){fifo_snapshot_=std::move(callback);}

    uint32_t read_program(uint16_t address)override;
    void write_program(uint16_t address,uint32_t value)override;
    uint16_t read_data(uint16_t address)override;
    void write_data(uint16_t address,uint16_t value)override;
    uint16_t sport_receive(unsigned port)override;
    void sport_transmit(unsigned port,uint16_t value)override;
    void timer_enable(bool enabled)override;
    // Read-only diagnostics; never dereference user-controlled host pointers.
    uint32_t polling_count()const noexcept{return polling_count_;}
    uint16_t polling_value()const noexcept{return polling_value_;}
    const std::array<uint16_t,4>& sdrc_registers()const noexcept{return sdrc_;}
    const std::array<uint16_t,32>& control_registers()const noexcept{return control_;}
    const std::array<uint16_t,512>& internal_data()const noexcept{return iram_;}
    const std::array<uint32_t,512>& internal_program()const noexcept{return program_;}
    const std::array<uint16_t,65536>& external_sram()const noexcept{return sram_;}
    const std::vector<uint16_t>& dram()const noexcept{return dram_;}
    uint16_t dram_word(size_t address)const;
    template<class Archive> void state(Archive& ar) {
        settle();
        uint64_t identity=14695981039346656037ull;
        for(auto byte:boot_rom_){identity^=byte;identity*=1099511628211ull;}
        const auto expected=identity;ar(identity);
        if(identity!=expected)throw std::runtime_error("checkpoint sound ROM mismatch");
        ar(transfer_,program_,iram_,sram_,dram_,sdrc_,control_,rom_page_,dram_page_,sdrc_seed_,sram_enabled_,latch_,input_,output_,pre_output_,output_control_,progflags_,input_empty_,output_full_,reset_asserted_,polling_value_,polling_count_,cycles_,output_control_cycles_,sequence_,pcm_frames_,bus_phase_,cycle_debt_,timer_enabled_,timer_ignore_,timer_start_cycles_,timer_start_count_,timer_scale_,timer_period_,timers_fired_,audio_ireg_,audio_size_,audio_increment_,sample_period_,audio_floor_,audio_whole_,audio_remainder_,audio_denominator_,audio_fraction_,timers_,timer_check_deadline_,sync_);
        if(dram_.size()!=dram_words||audio_ireg_>=8||!audio_denominator_||!timer_scale_||bus_phase_>=25)throw std::runtime_error("invalid DCS checkpoint");
        Adsp2104::Snapshot cpu{};if(!ar.reading())cpu_.save(cpu);ar(cpu);
        if(ar.reading()){after_restore();cpu_.restore(cpu);remap();invalidate_quiet_prefixes();spec_undo_.clear();ahead_=0;spec_holdoff_=0;error_.clear();}
    }
private:
    enum class Mapping:uint8_t {Unmapped,Sram,Rom,Dram};
    struct Map {Mapping kind=Mapping::Unmapped;uint16_t offset=0;};
    enum TimerId:unsigned {Sport0,Internal,Audio,Ack1,Ack2,AckStage2,HleWatchdog,Irq1Clear,TimerCount};
    // Checkpoints write these field by field with zero bytes where the structs have padding (the same bytes as the
    // old raw copies, never stale memory; state_archive.h CheckpointRawBytes).
    struct Timer {
        uint64_t due=UINT64_MAX,sequence=0;uint32_t parameter=0;
        template<class Archive> void state(Archive& ar){uint32_t tail=0;ar(due,sequence,parameter,tail);}
    };
    enum class Deferred:uint8_t {Output,OutputControl,Acknowledge,CoreReset};
    struct Sync {
        Deferred kind;uint16_t data;
        template<class Archive> void state(Archive& ar) {
            uint8_t k=uint8_t(kind),pad=0;ar(k,pad,data);
            if(k>uint8_t(Deferred::CoreReset))throw std::runtime_error("invalid DCS checkpoint");
            kind=Deferred(k);
        }
    };
    struct Transfer {
        unsigned dcs_state=0,state=0,type=0,fifo_entries=0;
        uint32_t start=0,stop=0,writes_left=0;
        uint16_t sum=0,temp=0;
    } transfer_;
    std::array<uint8_t,boot_rom_bytes> boot_rom_{};
    std::array<uint32_t,512> program_{};
    Adsp2104FetchView fetch_view_{};
    std::array<uint16_t,512> iram_{};
    std::array<uint16_t,65536> sram_{};
    std::vector<uint16_t> dram_;
    std::array<Map,0x4000> read_map_{},write_map_{};
    std::array<uint16_t,4> sdrc_{};
    std::array<uint16_t,32> control_{};
    uint32_t rom_page_=0,dram_page_=0;
    uint8_t sdrc_seed_=0;
    bool sram_enabled_=false;
    uint16_t latch_=0xc00,input_=0,output_=0,pre_output_=0,output_control_=0,progflags_=0;
    bool input_empty_=true,output_full_=false,reset_asserted_=false;
    uint16_t polling_value_=0;
    uint32_t polling_count_=0;
    uint64_t cycles_=0,output_control_cycles_=0,sequence_=0,pcm_frames_=0;
    unsigned bus_phase_=0,cycle_debt_=0;
    bool timer_enabled_=false,timer_ignore_=false;
    uint64_t timer_start_cycles_=0;
    uint32_t timer_start_count_=0,timer_scale_=1,timer_period_=0,timers_fired_=0;
    unsigned audio_ireg_=0,audio_size_=0,audio_increment_=0;
    uint32_t sample_period_=512;
    uint64_t audio_floor_=0,audio_whole_=0;
    uint32_t audio_remainder_=0,audio_denominator_=1,audio_fraction_=0;
    std::array<Timer,TimerCount> timers_{};
    // A conservative lower bound, not a second timer queue. Scheduling can
    // only lower it; cancellation may leave it early until dispatch_due
    // rescans the authoritative timers. Thus a fast-path check cannot skip
    // a due event, including while the DSP is held in reset.
    uint64_t timer_check_deadline_=UINT64_MAX;
    std::deque<Sync> sync_;
    std::function<void(bool)> input_empty_callback_,output_full_callback_;
    std::function<void()> output_event_;
    std::function<uint16_t(uint32_t)> fifo_read_,fifo_status_;
    std::function<void(uint32_t)> host_wait_;
    std::function<void(const int16_t*,size_t,uint32_t,uint32_t)> pcm_;
    std::string error_;
    // ---- stem journal / shadows (see set_stem_roles) ----
    // The shadows' host: an independent copy of the IOASIC sound FIFO, a queue of command words written as the board
    // takes them, and eager reading of the board's replies. The primary's journal supplies only the host's actions in
    // order (command words, FIFO pushes with data, resets, time); nothing else is replayed, so a shadow whose code runs
    // a few cycles differently (it plays other volumes) stays valid.
    // Every entry carries the primary's DSP cycle count (bus time) at which the host acted; a shadow runs to that cycle
    // and then applies the action. JSync (last entry of a call) brings the shadow to the primary's final cycle.
    enum JKind:uint8_t {JDataWrite,JReset,JRunAhead,JFifoPush,JFifoFull,JFifoReset,JSync,JDataRead};
    struct JEntry {uint8_t kind;uint32_t a;uint64_t stamp;};
    struct PcmBlock {std::vector<int16_t> samples;uint32_t numerator=0,denominator=0;};
    // The shadow's copy of the host FIFO. Unlike the real 512-word FIFO it never drops a push: the real host pushes when
    // the primary's board has made room, and a shadow whose board reads a little later must still receive every word.
    // `overflow` counts the pushes that went beyond the real capacity.
    struct SoundFifo {
        static constexpr unsigned capacity=Ioasic::fifo_capacity;
        std::deque<uint16_t> data;
        unsigned count=0;bool full=false;uint32_t force_empty_pc=0;uint64_t overflow=0;
        void reset(){data.clear();count=0;full=false;}
        void write(uint16_t word){data.push_back(word);++count;if(count>capacity)++overflow;}
        uint16_t read(uint32_t pc){
            if(!count)return 0;
            const uint16_t word=data.front();data.pop_front();--count;
            if(!count)force_empty_pc=pc;
            return word;
        }
        unsigned notified()const{return count<capacity?count:capacity;}
        uint16_t status()const{return uint16_t((count==0&&!full?8:0)|(count>=capacity/2?0x10:0)|(count>=capacity||full?0x20:0));}
        uint16_t status_for_dsp(uint32_t pc){
            uint16_t result=status();
            if(force_empty_pc&&pc>=force_empty_pc&&uint64_t(pc)<uint64_t(force_empty_pc)+0x10){force_empty_pc=0;result|=8;}
            return result;
        }
    };
    bool is_shadow_=false,journaling_=false,roles_pending_=false;
    unsigned sample_counter_=0,verify_calls_=0;
    unsigned depth_=0;
    struct ShadowWorker;
    std::vector<JEntry> journal_;
    std::vector<std::unique_ptr<Dcs2>> shadows_;
    std::vector<std::unique_ptr<ShadowWorker>> shadow_workers_;
    uint64_t last_shadow_sync_=0;
    bool block_unsynced_=false;   // a primary PCM block was produced after the last journal hand-over
    std::vector<StemRole> pending_roles_;
    std::deque<PcmBlock> primary_blocks_,shadow_blocks_;
    StemPcmCallback stem_pcm_;
    StemStats stem_stats_;
    std::unique_ptr<DcsStemFilter> stem_filter_;   // shadows only
    SoundFifo fifo_;std::deque<uint16_t> pending_words_;bool pumping_=false;unsigned read_credits_=0;
    std::function<void(std::vector<uint16_t>&,bool&,uint32_t&)> fifo_snapshot_;
    bool reset_line_impl(bool asserted);
    bool data_read_impl(uint16_t& value);
    bool acknowledge_impl();
    bool data_write_impl(uint16_t value);
    bool fifo_notify_impl(unsigned count,unsigned capacity);
    bool advance_bus_ticks_impl(uint64_t ticks);
    template<class F> bool mirrored(uint8_t kind,uint32_t a,uint64_t b,F&& body);
    void shadow_pump();
    void shadow_event(const JEntry& entry);
    void shadow_run_to(uint64_t cycle);
    void shadow_drain_outputs();
    void apply_roles();
    bool outer_exit();
    void stop_shadow_workers(bool drain);
    bool flush_shadow_journal(bool force);
    bool drain_shadow_blocks(bool wait_for_all);
    void drop_shadows(const char* reason);
    void after_restore(){if(!is_shadow_&&(journaling_||!shadows_.empty()||!shadow_workers_.empty())){drop_shadows(nullptr);roles_pending_=!pending_roles_.empty();}stem_tracker_.reset();host_filter_.reset();}
    bool stem_clone_point()const noexcept;
    // Follows the host's commands on the primary (which sound class holds which voice), so shadows can start at any time.
    // Not board state, never archived: after a restore the owners are unknown until the next plays.
    DcsStemFilter stem_tracker_=DcsStemFilter::tracker();
    DcsCommandFilter host_filter_;  // host sound overhaul only; not board state, never archived
    // Cached static proof only: the core still checks IRQ/trace/loop state,
    // and the board still bounds every interval before timer/mailbox events.
    // Data mappings cannot alias program SRAM (DM ends below PM's 0x4800).
    uint32_t quiet_program_generation_=1;
    mutable std::array<uint32_t,0x4000> quiet_prefix_generation_{};
    mutable std::array<uint8_t,0x4000> quiet_prefix_count_{};
    // Run-ahead state. ahead_ counts DSP cycles of already executed work
    // that bus time has not reached; cycles_ always remains bus time.
    using Undo=Adsp2104UndoWord;
    bool run_ahead_=false,spec_guard_=false,spec_log_=false,spec_blocked_=false;
    // Shadows only: the run in progress read the shadow's FIFO copy; the cycle of the next journal entry.
    bool spec_fifo_reads_=false;
    uint64_t spec_limit_=UINT64_MAX;
    uint64_t ahead_=0,spec_consumed_=0,spec_holdoff_=0;
    unsigned spec_cap_=64;
    uint32_t spec_polling_count_=0;
    Adsp2104::Snapshot spec_snapshot_{};
    std::vector<Undo> spec_undo_;
    Stats stats_{};
    // Derived only (never archived): direct pointers for the plain-RAM data
    // addresses that read_data/write_data would serve without any side effect
    // (SRAM/DRAM maps and unmapped IRAM; never ROM, the polling word or
    // registers). Rebuilt by remap; DRAM entries follow dram_page_.
    std::array<uint16_t*,0x4000> fast_read_{},fast_write_{};
    struct DramRun {uint16_t start,offset,count;uint8_t table;};
    std::vector<DramRun> dram_runs_;
    Adsp2104DataView data_view_{};
    // Must follow board fields: the CPU's reset callback may inspect them.
    Adsp2104 cpu_;
    bool fail(const std::string& message);
    void boot();
    void board_reset();
    void set_input_empty(bool state);
    void set_output_full(bool state);
    void remap();
    void update_bank_pointers();
    uint16_t* fast_pointer(const Map& map,unsigned address)noexcept;
    void rebuild_data_view()noexcept;
    void refresh_dram_view()noexcept;
    uint16_t mapped_read(const Map& map)const;
    void mapped_write(const Map& map,uint16_t value);
    uint32_t peek_program(uint16_t address)const noexcept;
    void invalidate_quiet_prefixes()noexcept;
    bool private_data(uint16_t address,bool write)const noexcept;
    void speculate();
    void commit_speculation()noexcept;
    void require_bus_time(const char* operation)const;
    bool is_quiet_prefix_opcode(uint32_t opcode)const noexcept;
    unsigned quiet_prefix_count(uint16_t pc)const noexcept;
    uint64_t polling_loop_limit(unsigned& threshold,unsigned& condition,unsigned& period,
        bool ignore_debt=false)const noexcept;
    uint16_t sdrc_read(unsigned offset)const;
    void sdrc_write(unsigned offset,uint16_t value);
    uint16_t control_read_register(unsigned offset);
    void control_write(unsigned offset,uint16_t value);
    void schedule(TimerId timer,uint64_t delay,uint32_t parameter=0);
    void schedule_at(TimerId timer,uint64_t deadline,uint32_t parameter=0);
    void cancel(TimerId timer){timers_[timer].due=UINT64_MAX;}
    void dispatch_due();
    void fire(TimerId timer,uint32_t parameter);
    void flush_sync();
    bool no_events_due()const noexcept{return sync_.empty()&&cycles_<timer_check_deadline_;}
    void process_events(){
        if(!sync_.empty())flush_sync();
        if(cycles_>=timer_check_deadline_)dispatch_due();
    }
    void pulse(unsigned line);
    void update_timer_count();
    void reset_timer();
    void schedule_audio();
    void transfer_audio();
    void queue_output(uint16_t value);
    bool preprocess(uint16_t value);
    bool preprocess_stage1(uint16_t value);
    bool preprocess_stage2(uint16_t value);
    void consume_fifo();
};
} // namespace gdl
