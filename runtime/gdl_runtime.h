#ifndef GDL_RUNTIME_H
#define GDL_RUNTIME_H
#include "recomp.h"
#ifdef __cplusplus
extern "C" {
#endif
typedef struct {
    uint32_t start, size;
    recomp_func_t *function;
    const char *name;
} gdl_function_entry;
extern const gdl_function_entry gdl_functions[];
extern const size_t gdl_function_count;
recomp_context *gdl_active_context(void);
bool gdl_hardware_read(uint32_t physical, unsigned width, uint64_t *value);
bool gdl_hardware_write(uint32_t physical, unsigned width, uint64_t value);
void gdl_hardware_reset(void);
void gdl_hardware_advance(uint64_t bus_ticks);
bool gdl_hardware_advance_checked(uint64_t bus_ticks);
/* Maximum additional bus ticks strictly before a possible observable event.
 * Zero is the conservative answer whenever no safe interval is established. */
uint64_t gdl_hardware_quiet_bus_ticks(void);
uint8_t gdl_hardware_irq_lines(void);
bool gdl_hardware_attach_disk(const char *path,uint8_t *ram,size_t ram_bytes);
void gdl_hardware_detach_disk(void);
void gdl_hardware_finish_video(void);
void gdl_hardware_set_party_video(int on);
void gdl_hardware_set_dma_write_callback(void (*callback)(uint32_t,size_t,void*),void *opaque);
void gdl_hardware_set_cpu_wait_callback(void (*callback)(uint32_t,void*),void *opaque);
void gdl_hardware_set_cpu_observe_callback(void (*callback)(void*),void *opaque);
void gdl_hardware_set_reset_callback(void (*callback)(unsigned,bool,void*),void *opaque);
const char *gdl_hardware_last_error(void);
/* Last failed read/write hit physical space MAME leaves unmapped (reads 0, writes dropped). */
bool gdl_hardware_last_access_unmapped(void);
bool gdl_hardware_load_nile_registers(const uint8_t *bytes,size_t length);
bool gdl_hardware_load_uart_state(const uint8_t *bytes,size_t length);
bool gdl_hardware_load_disk_overlay(const char *path);
bool gdl_hardware_discard_disk_overlay(void); /* New Game: the disk as shipped (no saved heroes or high scores) */
bool gdl_hardware_save_disk_overlay(const char *path);
bool gdl_hardware_set_rtc(unsigned year,unsigned month,unsigned day,unsigned weekday,unsigned hour,unsigned minute,unsigned second);
bool gdl_hardware_load_rtc_state(const uint8_t *bytes,size_t length);
bool gdl_hardware_load_nvram(const uint8_t *bytes,size_t length);
bool gdl_hardware_copy_nvram(uint8_t *bytes,size_t length);
void gdl_hardware_set_ioasic_input_callback(uint32_t (*callback)(unsigned,void*),void *opaque);
bool gdl_hardware_set_sio_8way_inputs(const uint16_t *ports,size_t count);
bool gdl_hardware_load_pic_seed(const uint8_t *serial,size_t serial_length,const uint8_t *nvram,size_t nvram_length);
bool gdl_hardware_load_pic_nvram(const uint8_t *bytes,size_t length);
bool gdl_hardware_copy_pic_nvram(uint8_t *bytes,size_t length);
bool gdl_hardware_attach_dcs_rom(const uint8_t *bytes,size_t length);
void gdl_hardware_detach_dcs(void);
void gdl_hardware_set_dcs_pcm_callback(void (*callback)(const int16_t*,size_t,uint32_t,uint32_t,void*),void *opaque);
#ifdef __cplusplus
}
#include <vector>
#include <string>
#include <cstdio>
#include <stdexcept>
#include <functional>
#include "output_paths.h"

namespace gdl {
struct Stop : std::runtime_error {
    std::string kind;
    uint32_t pc, address;
    Stop(std::string kind_,std::string text,uint32_t pc_,uint32_t address_);
};
struct RunOptions {
    uint64_t instruction_budget=100000;
    bool diagnostic_clock=false;
    bool dispatch_guest_exceptions=false;
    std::string trace_path;
    bool mame_interpreter_costs=false;
    bool mame_drc_hotspots=false; // Explicit hybrid profile; never enabled by ordinary interpreter costs.
    bool idle_fast_forward=true; // Exact prefixes of the verified RAM and Count wait loops; no timing charges added.
    bool idle_loop_runner=true; // Keep verified RAM wait loops in a guarded runner across hardware event boundaries.
    bool native_arithmetic_fp_batch=true; // Fold only exception-safe FP environment work inside an admitted arithmetic prefix.
    bool native_matrix_fp_spans=true; // Speculate only original register FP spans; replay precisely on an enabled exception.
    bool native_arithmetic_prefixes=true; // Exact original arithmetic spans with precise FP traps in a proved quiet interval.
    bool defer_cp0_clock=true; // Materialize derived Count/Random at architectural and hardware observation boundaries.
    bool defer_bus_clock=true; // Batch only board-proved quiet CPU retirements; observers publish the exact bus phase.
    bool quiet_instruction_hooks=true; // Cache only observer-free hook checks; every instruction still validates its live RAM word.
    uint64_t cycle_budget=0; // Optional scheduler slice; a branch delay slot may finish past it.
    bool trace_instructions=true;
    bool trace_registers=false; // Independent R rows; direct snapshots never read Count through the guest API.
    bool interpret_untranslated=true; // Run code built at run time (no chunk, KSEG0/1 RAM) on the exact fallback interpreter (runtime/guest_interp.h); false keeps the missing_translation stop.
    uint64_t stop_before_pc=UINT64_MAX; // Optional exact architectural32-bit PC; diagnostic stop, not a resumable save state.
};
struct RunResult {
    std::string kind, message;
    uint32_t pc=0,address=0;
    uint64_t instructions=0,cycles=0;
    bool diagnostic_clock=false;
};
class Machine;
// Guest RAM storage (2026-11-18, perf_pacing): page-aligned, on Windows allocated with write watching so that
// the scene capture can copy only the pages written since its previous snapshot (gdl_guest_ram_written_pages).
void *gdl_guest_ram_allocate(size_t bytes);
void gdl_guest_ram_release(void *memory,size_t bytes) noexcept;
template<class T> struct GuestRamAllocator {
    using value_type=T;
    GuestRamAllocator()=default;
    template<class U> GuestRamAllocator(const GuestRamAllocator<U>&) noexcept {}
    T *allocate(size_t n){return static_cast<T*>(gdl_guest_ram_allocate(n*sizeof(T)));}
    void deallocate(T *p,size_t n) noexcept {gdl_guest_ram_release(p,n*sizeof(T));}
    template<class U> bool operator==(const GuestRamAllocator<U>&) const noexcept {return true;}
    template<class U> bool operator!=(const GuestRamAllocator<U>&) const noexcept {return false;}
};
using GuestRamBytes=std::vector<uint8_t,GuestRamAllocator<uint8_t>>;
// Called at the end of every Machine constructor when set (decomp-link pilot build only; null otherwise).
extern void (*machine_created_hook)(Machine&);
class Machine {
public:
    explicit Machine(size_t ram_bytes=8u*1024u*1024u);
    ~Machine();
    Machine(const Machine&)=delete;
    Machine &operator=(const Machine&)=delete;
    recomp_context ctx{};
    GuestRamBytes ram;
    RunOptions options;
    mutable OutputPathGuard output_paths;
    std::function<bool(Machine&,uint32_t)> pc_hook;
    // Decomp-link pilot (runtime/decomp_link): the hook only needs dispatcher arrivals, so the exact
    // intra-chunk shortcuts (idle loops, FP spans) stay on; quiet hooks and chaining stay off.
    bool pc_hook_dispatch_only=false;
    // Decomp-link pilot: observes (and may replace) the value of every CP0 Count read that goes through gdl_cp0_read.
    uint32_t (*count_read_hook)(Machine&,uint32_t)=nullptr;
    // Decomp-link lockstep: observes every CPU load/store that reaches the board (before the access).
    void (*mmio_observer)(Machine&,uint32_t physical,unsigned width,bool write)=nullptr;
    std::function<bool()> host_poll; // Optional window/event service; absent in deterministic headless runs.
    uint32_t load_elf(const std::string &path);
    void load_ram_image(const std::string &path);
    size_t load_cpu_state(const std::string &path);
    void attach_disk(const std::string &path);
    void attach_dcs_rom(const std::string &path);
    void load_nile_state(const std::string &path);
    void load_uart_state(const std::string &path);
    void load_disk_overlay(const std::string &path);
    void save_disk_overlay(const std::string &path) const;
    void set_rtc(const std::string &iso_time);
    void load_rtc_state(const std::string &path);
    void load_nvram_image(const std::string &path);
    void save_nvram_image(const std::string &path);
    void load_pic_serial_image(const std::string &path);
    void load_pic_nvram_image(const std::string &path);
    void save_pic_nvram_image(const std::string &path);
    RunResult run(uint32_t entry,const RunOptions &run_options);
    uint32_t translate(uint32_t address,unsigned width,bool write);
    uint64_t read(uint64_t address,unsigned width);
    void write(uint64_t address,unsigned width,uint64_t value);
    const gdl_function_entry *find_function(uint32_t address) const;
    void trace_step(uint32_t pc,uint32_t raw);
    void trace_event(const char *event,uint32_t pc,uint32_t address,uint64_t value);
    void save_snapshot(const std::string &path) const;
    // Guest-thread only, after Machine::run has unwound at a safe instruction.
    std::vector<uint8_t> save_network_state();
    void load_network_state(const std::vector<uint8_t>& bytes,bool preserve_on_error=true);
    // Emulated CPU clock multiplier (1 = the arcade's 250 MHz). The board (bus devices, video, sound, disk) keeps its
    // real time; the CPU gets `multiplier` times the cycles per board second. Host poll only (runtime/game_rate.h).
    void set_cpu_clock_multiplier(unsigned multiplier);
    unsigned cpu_clock_multiplier() const {return unsigned(bus_divisor/5);}
    // Guest time in 250 MHz cycles (equals ctx.cycles until a multiplier other than 1 has been used): host pacing.
    uint64_t time_cycles() const;
    uint64_t bus_divisor=5,time_base=0,time_cycle_base=0;
    void materialize_cpu_clock(); // Publishes only retired Count/Random/bus time; quiet prefixes contain no device event.
    FILE *trace=nullptr;
    bool cycle_source_active=false;
    bool game_loaded=false;
    bool executing=false;
    bool hardware_attached=false;
    bool dcs_attached=false;
    bool cp0_clock_deferred=false;
    bool bus_clock_deferred=false;
    // Shared with block-mode generated code through ctx.quiet.
    gdl_quiet_state quiet_state{};
    bool &quiet_hooks_armed=quiet_state.armed;
    uint64_t &deferred_bus_cycles=quiet_state.deferred,&bus_quiet_cycles=quiet_state.quiet;
    // GDL_CLOCK_STATS diagnostics: why block entries were refused, classified at
    // the hooked companion's first instruction. Index: 0 not armed, 1 quiet
    // credit too small, 2 code word changed, 3 previous instruction was a
    // branch, 4 LL bit, 5 not plain kernel mode, 6 interrupt pending.
    bool refusal_stats=false;
    // Soak diagnostics. GDL_COVERAGE_OUT=FILE: one bit per RAM word, set when
    // a fully hooked instruction at that address executes (run with
    // --no-quiet-instruction-hooks so every block takes its hooked companion).
    // GDL_STOP_ON_GUEST_FAULT: watch guest exceptions other than interrupts.
    // The game recovers from some (it enables FP underflow traps and its
    // handler returns); one that has not returned with ERET to the faulting
    // instruction within two modeled seconds is its crash screen: stop.
    std::vector<uint8_t> coverage;
    std::string coverage_path;
    bool stop_on_guest_fault=false;
    uint64_t fault_deadline=0,faults_recovered=0,fault_counts[32]={};
    uint32_t fault_epc=0,fault_pc=0;
    std::string fault_text;
    uint64_t refusals_seen=0,refusal_reasons[7]={};
    uint64_t cp0_materialized_cycles=0;
    uint64_t budget_limit=0;
    uint64_t cycle_limit=0;
    uint64_t next_host_poll=0;
    uint64_t hotspot_matches=0,hotspot_charged_hits=0,hotspot_extra_cycles=0;
    uint64_t idle_batches=0,idle_iterations=0,idle_instructions=0;
    uint64_t idle_cycles[3]={},device_wait_cycles=0,timer_expiries=0;   // diagnostic (GDL_GAME_RATE_LOG): fast-forwarded Count delay, swap wait, field wait; device CPU waits
    uint64_t idle_runner_entries=0,idle_runner_instructions=0;
    uint64_t arithmetic_prefix_attempts=0,arithmetic_prefixes=0,arithmetic_prefix_instructions=0;
    uint64_t arithmetic_fp_batches=0;
    uint64_t matrix_fp_attempts=0,matrix_fp_speculations=0,matrix_fp_spans=0,matrix_fp_replays=0,matrix_fp_instructions=0;
    uint64_t quiet_hook_instructions=0;
    uint32_t pending_hotspot_cycles=0; // Accepted instruction's deferred charge, not yet in ctx.cycles.
    uint32_t elf_entry=0;
    std::string elf_path;
    std::string disk_path,nvram_path;
    std::vector<uint8_t> nvram_file_bytes;
    std::string pic_nvram_path;
    std::vector<uint8_t> pic_nvram_file_bytes;
};
}
#endif
#endif
