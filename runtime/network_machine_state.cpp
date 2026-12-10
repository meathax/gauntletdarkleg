#include <cstdlib>
#include "gdl_runtime.h"
#include "state_archive.h"
#include "code_characters.h"
namespace gdl {
void hardware_network_state(StateArchive& ar);
void hardware_checkpoint_barrier();
namespace {
void machine_network_state(Machine& m,StateArchive& ar) {
    uint64_t signature=0x3154454e4c4447ull;ar(signature);
    if(signature!=0x3154454e4c4447ull)throw std::runtime_error("unsupported network checkpoint");
    const uint32_t profile=uint32_t(m.options.diagnostic_clock)|(uint32_t(m.options.mame_interpreter_costs)<<1)|
        (uint32_t(m.options.mame_drc_hotspots)<<2)|(uint32_t(m.options.dispatch_guest_exceptions)<<3)|
        (uint32_t(std::getenv("GDL_VOODOO_STATS_ZERO")!=nullptr)<<4);   // diagnostic that changes what the game reads
    auto received_profile=profile;ar(received_profile);
    if(received_profile!=profile)throw std::runtime_error("checkpoint CPU execution profile mismatch");
    auto& c=m.ctx;
    uint64_t size=m.ram.size();ar(size);
    if(size!=m.ram.size())throw std::runtime_error("checkpoint RAM profile mismatch");
    ar(c.regs,c.fregs,c.hi,c.lo,c.status_reg,c.mips3_float_mode,c.fcc,c.fcr31,c.fcr0,c.cp0,c.tlb,
       c.pc,c.previous_pc,c.previous_instruction,c.branch_pc,c.pc_bias,c.in_delay_slot,
       c.previous_was_branch,c.llbit,c.timer_irq,c.compare_scheduled,c.ll_address,c.ll_size,
       c.instructions,c.cycles,c.pending_cycles,c.compare_deadline,c.count_remainder,c.bus_remainder);
    ar.bytes(m.ram.data(),m.ram.size());
    hardware_network_state(ar);
    {   // the players' code-character choices (host state the select hooks keep; runtime/code_characters.h)
        auto& code=code_characters::state().code;
        for(auto& k:code){int32_t v=k;ar(v);if(ar.reading()&&(v<-1||v>=code_characters::kCount))throw std::runtime_error("checkpoint code character out of range");k=v;}
    }
    if(ar.reading()) {
        // Peer data: accept only CPU states a save can produce (unwound boundary,
        // Status mirrors as kept by sync_status, a KSEG0/KSEG1 execution bias).
        // The caller restores the previous state when this throws.
        if(c.in_delay_slot||c.status_reg!=uint32_t(c.cp0[12])||c.mips3_float_mode!=uint8_t((c.status_reg&0x04000000u)!=0)||
           (c.pc_bias!=0&&c.pc_bias!=0x20000000u))
            throw std::runtime_error("checkpoint CPU state is inconsistent");
        c.runtime=&m;c.quiet=&m.quiet_state;
        c.f_odd=c.mips3_float_mode?&c.fregs[1].u32l:&c.fregs[0].u32h;
        m.game_loaded=true;
        m.cp0_materialized_cycles=c.cycles;m.pending_hotspot_cycles=0;
        m.deferred_bus_cycles=m.bus_quiet_cycles=0;m.quiet_hooks_armed=false;
        m.fault_deadline=0;m.next_host_poll=c.instructions;
        // Board time continues from the loaded counter at the current clock ratio. A base left over from this PC's
        // own earlier game (a 60 Hz session moved it) made time_cycles() jump on this PC alone once the loaded
        // counter passed it: the network tick (and so every pad) then landed at a different game time than on the
        // other PCs of a party.
        m.time_base=m.time_cycle_base=c.cycles;
    }
}
}
std::vector<uint8_t> Machine::save_network_state() {
    if(executing||ctx.in_delay_slot)throw std::runtime_error("checkpoint requires an unwound instruction boundary");
    materialize_cpu_clock();hardware_checkpoint_barrier();std::vector<uint8_t> bytes;StateArchive ar(bytes);
    machine_network_state(*this,ar);return bytes;
}
void Machine::load_network_state(const std::vector<uint8_t>& bytes,bool preserve_on_error) {
    if(executing)throw std::runtime_error("checkpoint restore during execution");
    if(!preserve_on_error) {
        StateArchive ar{bytes};machine_network_state(*this,ar);ar.finish();
        return;
    }
    const auto backup=save_network_state();
    try {StateArchive ar{bytes};machine_network_state(*this,ar);ar.finish();}
    catch(...) {StateArchive ar{backup};machine_network_state(*this,ar);throw;}
}
}
