#include "gdl_runtime.h"
#include "analog_movement.h"
#include "first_person.h"
#include "player_contact.h"
#include "enemy_contact.h"
#include "splitscreen.h"
#include "cheats.h"
#include "code_characters.h"
#include "bestiary/enemy_forms.h"
#include "bestiary/abilities.h"
#include "bestiary/scripted_forms.h"
#include "console_play.h"
#include "profile_play.h"
#include "host_fp_environment.h"
#include "protected_outputs.h"
#include "mame_hotspots.h"
#include "guest_interp.h"
#include "cp0_derived.h"
#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <cstring>
#include <sstream>
#include <iomanip>
#include <fstream>
#include <limits>
#include <cmath>
#include <set>
#if defined(_WIN32) && defined(__x86_64__)
#include <setjmp.h>
#include <xmmintrin.h>
#endif
#if defined(__linux__)
#include <sys/mman.h>
#endif

#if defined(_WIN32) && defined(__x86_64__)
// Defined at the end of this file (it needs <windows.h>). True when every frame above the caller's caller,
// up to the gdl_dispatch frame whose locals start at `limit`, has no exception or termination handler.
bool gdl_transfer_frames_clean(uintptr_t limit) noexcept;
// GDL_CLOCK_STATS: the first handler-bearing frames that sent transfers back to the throw (function RVA, depth).
struct TransferBlocker { uint32_t rva=0,depth=0; uint64_t count=0; };
extern TransferBlocker gdl_transfer_blockers[8];
#endif
namespace {
thread_local recomp_context *active_context=nullptr;
struct GuestTransfer { uint32_t target; };
constexpr uint32_t SR_IE=1, SR_EXL=2, SR_ERL=4, SR_BEV=0x00400000, SR_FR=0x04000000;
std::string hex32(uint32_t value) { std::ostringstream s; s<<"0x"<<std::hex<<std::setw(8)<<std::setfill('0')<<value; return s.str(); }
[[noreturn]]
#if defined(__GNUC__) || defined(__clang__)
__attribute__((cold,noinline))
#endif
void unbound_context(recomp_context *ctx) {
    throw gdl::Stop("runtime","unbound guest context",ctx?ctx->pc:0,0);
}
// Keep error construction out of per-instruction and per-cycle hot paths.
// These helpers preserve the original failure point, trace and Stop payload.
[[noreturn]]
#if defined(__GNUC__) || defined(__clang__)
__attribute__((cold,noinline))
#endif
void execution_stop(const char *kind,const char *message,uint32_t pc,uint32_t address) {
    throw gdl::Stop(kind,message,pc,address);
}
[[noreturn]]
#if defined(__GNUC__) || defined(__clang__)
__attribute__((cold,noinline))
#endif
void modified_instruction_stop(gdl::Machine &m,uint32_t pc,uint32_t loaded,uint32_t raw) {
    m.trace_event("modified_instruction",pc,pc,loaded);
    // When gdl_dispatch will take this stop and interpret the live word (entry patches such as the widescreen
    // gameplay variants, hundreds of thousands per run), skip formatting the message (2026-11-18, perf_pacing:
    // the ostringstream work was part of the per-call cost). The text matters only when the stop is fatal.
    if(!m.ctx.in_delay_slot&&m.ctx.pc==pc&&gdl::guest_interp_eligible(m,pc))
        throw gdl::Stop("modified_instruction","modified code word",pc,pc);
    throw gdl::Stop("modified_instruction","RAM instruction "+hex32(loaded)+" differs from generated word "+hex32(raw)+"; a matching translation is required",pc,pc);
}
[[noreturn]]
#if defined(__GNUC__) || defined(__clang__)
__attribute__((cold,noinline))
#endif
void device_clock_stop(gdl::Machine &m,recomp_context *ctx,uint64_t ticks) {
    m.trace_event("device_failure",ctx->pc,0,ticks);
    throw gdl::Stop("device_failure",std::string("device clock advance failed: ")+gdl_hardware_last_error(),ctx->pc,0);
}
inline gdl::Machine &machine(recomp_context *ctx) {
    if(!ctx || !ctx->runtime) unbound_context(ctx);
    return *static_cast<gdl::Machine *>(ctx->runtime);
}
template<unsigned Width>
inline bool direct_ram_address(const gdl::Machine &m,uint32_t address,uint32_t &physical) {
    static_assert(Width==1||Width==2||Width==4||Width==8);
    // Keep the portable byte assembly and all exceptional accesses in the
    // general path. Reserved KSU values also retain that path's exact policy.
    if constexpr(std::endian::native!=std::endian::little)return false;
    if((address&0xc0000000u)!=0x80000000u || (address&(Width-1)))return false;
    const uint32_t status=(uint32_t)m.ctx.cp0[12];
    if(!(status&(SR_EXL|SR_ERL)) && (status&0x18))return false;
    physical=address&0x1fffffffu;
    return (uint64_t)physical+Width<=m.ram.size();
}
template<typename Word>
inline Word read_ram_word(const uint8_t *bytes) {
    Word value=0;
    if constexpr(std::endian::native==std::endian::little)std::memcpy(&value,bytes,sizeof(value));
    else for(unsigned i=0;i<sizeof(value);++i)value|=Word(bytes[i])<<(8*i);
    return value;
}
// A completed bus access leaves the quiet credit cleared and the hooks
// disarmed (the board observer flushed them). Defined below.
void rearm_after_bus_access(gdl::Machine &m,recomp_context *ctx);
template<typename Word>
inline Word load_fixed(recomp_context *ctx,uint64_t address) {
    auto &m=machine(ctx);uint32_t physical;
    if(direct_ram_address<sizeof(Word)>(m,(uint32_t)address,physical))
        return read_ram_word<Word>(m.ram.data()+physical);
    const Word value=Word(m.read(address,sizeof(Word)));
    rearm_after_bus_access(m,ctx);
    return value;
}
template<typename Word>
inline void store_fixed(recomp_context *ctx,uint64_t address,uint64_t value) {
    auto &m=machine(ctx);uint32_t physical;
    if(direct_ram_address<sizeof(Word)>(m,(uint32_t)address,physical) &&
       !(m.trace&&m.executing&&m.game_loaded)) {
        if(m.ctx.llbit && (physical>>5)==(m.ctx.ll_address>>5))m.ctx.llbit=0;
        const Word narrowed=Word(value);
        std::memcpy(m.ram.data()+physical,&narrowed,sizeof(narrowed));
        return;
    }
    m.write(address,sizeof(Word),value);
    rearm_after_bus_access(m,ctx);
}
void sync_status(recomp_context *ctx) {
    ctx->status_reg=(uint32_t)ctx->cp0[12];
    ctx->mips3_float_mode=(ctx->status_reg&SR_FR)!=0;
    ctx->f_odd=ctx->mips3_float_mode?&ctx->fregs[1].u32l:&ctx->fregs[0].u32h;
}
void advance_derived_cpu_registers(recomp_context *ctx,uint64_t delta) {
    const uint64_t half=ctx->count_remainder+delta;
    ctx->count_remainder=half%2;
    ctx->cp0[9]=(uint32_t)((uint32_t)ctx->cp0[9]+half/2);
    const unsigned wired=(unsigned)ctx->cp0[6]&63;
    if(wired<48)ctx->cp0[1]=gdl::cp0_random_after(ctx->cp0[1],wired,delta);
}
// Host C++ throws used for guest control transfers (GDL_CLOCK_STATS=1 prints them at exit). Each one
// unwinds the native stack of generated code back to gdl_dispatch.
uint64_t throw_counts[34]={}; // [0..31] guest exception code, [32] gdl_transfer, [33] interpreted modified word
// Entry words the guest (or a port patch such as the widescreen gameplay variants) rewrote: gdl_dispatch runs them on
// the interpreter. The first time, the chunk's own hook finds the difference and throws; the address and the live
// word are then remembered here, and while RAM still holds that word the dispatcher goes to the interpreter
// directly (benchmark1's crowd fight threw 2.9 million times in 175 s, about 16000 a second, before this).
struct ModifiedEntry { uint32_t pc, word; };
ModifiedEntry modified_entries[1024]={};
uint64_t modified_entry_shortcuts=0;
#if defined(_WIN32) && defined(__x86_64__)
// Fast guest exception transfer (2026-11-24, agent perf). A guest exception (almost always an interrupt,
// about 1,200 per game second) abandons every native frame between gdl_dispatch and the instruction hook.
// The C++ throw that does this costs about 30 us on Windows (two-phase SEH dispatch, a personality call per
// frame). When every abandoned frame has no exception or termination handler, unwinding runs no code at
// all, so jumping straight back to gdl_dispatch is the same operation: gdl_transfer_frames_clean() walks
// the frames with the system unwinder and proves exactly that before the jump is taken; any frame with a
// handler (or without unwind information) keeps the ordinary throw. GDL_FAST_TRANSFER=0 disables it.
// The jump is the CRT's _setjmp with a null frame (longjmp then restores registers without unwinding).
// __builtin_setjmp/__builtin_longjmp are not usable here: on this x86-64 Windows target they corrupt the
// caller even at -O0 (measured, 2026-11-24). longjmp also reloads MXCSR and the x87 control word saved by
// _setjmp, which the throw does not do; the values live at the jump are carried across and put back.
#define GDL_FAST_TRANSFER 1
struct FastTransfer { jmp_buf jump; uintptr_t limit; unsigned mxcsr; unsigned short x87; };
uint64_t modified_fast_transfers=0;    // rewritten entry words that reached gdl_dispatch by the jump instead of a throw
FastTransfer *armed_transfer=nullptr;  // innermost gdl_dispatch while it runs generated code, else null
uint64_t fast_transfer_counts[2]={};   // taken, fell back to the throw
uint64_t transfer_walk_counts[2]={};   // frame proofs answered from the per-address cache, done with the system unwinder
const bool fast_transfer_enabled=[]{const char *v=std::getenv("GDL_FAST_TRANSFER");return !(v&&*v=='0');}();
#endif
// The game measures from the point where a move hit a creature (CreatureSegmentBlock, 0x80032004), but a creature that
// already stands over the spot has no such point: it reads what older calls left on the stack. A hero who comes back
// beside another hero passes such a buffer. As a rule those bits are a number and change nothing, since only "somebody
// stands there" counts. When they are no number the FPU stops the game, and the watchdog restarts the board in the
// middle of a level. Only then: take the spot itself as the point and measure again.
__attribute__((noinline,cold)) bool measure_from_spot(recomp_context *ctx,uint32_t pc) {
    constexpr uint32_t measure=0x8003217cu,end=0x800321a8u,returns=0x800321b0u; // ApproxLength2D is 0x800c7e90
    auto &ram=machine(ctx).ram;
    const uint32_t at=pc&~0x20000000u,caller=uint32_t(ctx->r31)&~0x20000000u;
    const uint32_t point=uint32_t(ctx->r18)&0x1fffffffu,spot=uint32_t(ctx->r17)&0x1fffffffu;
    if(!(ctx->fcr31&0x10000u)||ram.size()<0x800000u||point>ram.size()-12||spot>ram.size()-12)return false;
    if(!(at>=measure&&at<end)&&!(at>=0x800c7e90u&&at<0x800c8044u&&caller==returns))return false;
    if(read_ram_word<uint32_t>(ram.data()+(measure&0x7fffffu))!=0xc64c0000u)return false;
    for(uint32_t i=0;i<12;i+=4) // a spot that is no number itself would fault again and again
        if((read_ram_word<uint32_t>(ram.data()+spot+i)&0x7f800000u)==0x7f800000u)return false;
    std::memmove(ram.data()+point,ram.data()+spot,12);
    ctx->fcr31&=~(0x3fu<<12);gdl::host_fp::clear();
    return true;
}
[[noreturn]] __attribute__((noinline)) void guest_exception(recomp_context *ctx,unsigned code,uint32_t pc,uint32_t address,bool refill=false) {
    if(code==15&&measure_from_spot(ctx,pc))gdl_transfer(ctx,0x8003217cu+ctx->pc_bias);
    ++throw_counts[code&31];
    machine(ctx).materialize_cpu_clock();
    if(code&&machine(ctx).stop_on_guest_fault) {
        auto &m=machine(ctx);
        ++m.fault_counts[code&31];
        if(!m.fault_deadline) {
            // Enough state to judge the fault without a rerun: FCSR and the
            // first FP registers for arithmetic faults, argument registers.
            std::ostringstream text;
            text<<"guest exception code "<<code<<" at cycle "<<ctx->cycles<<"; fcsr="<<std::hex<<ctx->fcr31;
            const fpr *first=&ctx->f0;
            for(unsigned n=0;n<8;++n)text<<" f"<<std::dec<<n<<"="<<std::hex<<first[n].u64;
            text<<" a0="<<ctx->r4<<" a1="<<ctx->r5<<" v0="<<ctx->r2<<" ra="<<ctx->r31;
            m.fault_text=text.str();m.fault_pc=pc;
            m.fault_epc=ctx->in_delay_slot?ctx->branch_pc:pc;
            m.fault_deadline=ctx->cycles+500000000u;
        }
    }
    uint32_t status=(uint32_t)ctx->cp0[12];
    uint32_t cause=(uint32_t)ctx->cp0[13];
    cause=(cause&~0x8000007cu)|(code<<2);
    if(!(status&SR_EXL)) {
        ctx->cp0[14]=ctx->in_delay_slot?ctx->branch_pc:pc;
        if(ctx->in_delay_slot) cause|=0x80000000;
    }
    ctx->cp0[13]=cause;
    ctx->cp0[12]=status|SR_EXL;
    sync_status(ctx);
    ctx->llbit=0;
    uint32_t offset=(refill && !(status&SR_EXL))?0:0x180;
    uint32_t vector=((status&SR_BEV)?0xbfc00200u:0x80000000u)+offset;
    machine(ctx).trace_event("exception",pc,address,code);
    if(machine(ctx).options.dispatch_guest_exceptions) {
        ctx->previous_was_branch=0;
        ctx->in_delay_slot=0;
        ctx->pc=vector;
#ifdef GDL_FAST_TRANSFER
        if(FastTransfer *t=armed_transfer) {
            if(gdl_transfer_frames_clean(t->limit)) {
                ++fast_transfer_counts[0];armed_transfer=nullptr;
                t->mxcsr=_mm_getcsr();
                __asm__ volatile("fnstcw %0":"=m"(t->x87));
                longjmp(t->jump,1);
            }
            ++fast_transfer_counts[1];
        }
#endif
        throw GuestTransfer{vector};
    }
    throw gdl::Stop("guest_exception","guest exception "+std::to_string(code)+"; vector "+hex32(vector),pc,address);
}
// A chained transfer (jal from translated code) reaches a rewritten entry word in the instruction hook on every
// call: the widescreen gameplay variant of EnemyIsOnScreen alone is entered about a million times in benchmark1,
// and the "modified_instruction" throw cost 8% of the simulation thread (2026-12-17 profile). When the frames up
// to gdl_dispatch are clean, jump there instead with value 2 (same proof and landing as the interrupt transfer);
// the dispatcher then runs the live word at ctx->pc on the interpreter, exactly what its catch of that stop does.
// Returns when the jump is not possible (the caller then throws as before). Called from the hook itself, like
// guest_exception, so that the proof starts at the same depth; not noexcept for the same reason (a call site
// without a table entry counts as unwind work).
__attribute__((noinline)) void modified_instruction_transfer(gdl::Machine &m,uint32_t pc,uint32_t loaded) {
#ifdef GDL_FAST_TRANSFER
    if(m.ctx.in_delay_slot||m.ctx.pc!=pc||!gdl::guest_interp_eligible(m,pc))return;
    if(FastTransfer *t=armed_transfer) {
        if(gdl_transfer_frames_clean(t->limit)) {
            m.trace_event("modified_instruction",pc,pc,loaded);
            ++modified_fast_transfers;armed_transfer=nullptr;
            t->mxcsr=_mm_getcsr();
            __asm__ volatile("fnstcw %0":"=m"(t->x87));
            longjmp(t->jump,2);
        }
    }
#else
    (void)m;(void)pc;(void)loaded;
#endif
}
// Out of line: a std::string temporary in a throw expression gives the instruction hook a cleanup
// handler, and a handler-bearing frame keeps every interrupt on the slow C++ throw (FastTransfer).
[[noreturn]] __attribute__((noinline,cold)) void guest_crash_stop(const gdl::Machine &m) {
    throw gdl::Stop("guest_crash",m.fault_text+"; the handler did not resume it within 2 s (crash screen)",m.fault_pc,0);
}
[[noreturn]] void tlb_exception(recomp_context *ctx,uint32_t address,bool write,bool refill,bool modified=false) {
    ctx->cp0[8]=address;
    ctx->cp0[10]=(ctx->cp0[10]&0xff)|(address&0xffffe000u);
    ctx->cp0[4]=(ctx->cp0[4]&UINT64_C(0xff800000))|((address>>9)&0x007ffff0);
    guest_exception(ctx,modified?1:(write?3:2),ctx->pc,address,refill);
}
void update_irqs(recomp_context *ctx) {
    uint32_t lines=((uint32_t)gdl_hardware_irq_lines()&63u)<<10;
    if(ctx->timer_irq) lines|=0x8000;
    ctx->cp0[13]=(ctx->cp0[13]&~UINT64_C(0xfc00))|lines;
}
bool enabled_irq_pending(const recomp_context *ctx) {
    const uint32_t status=uint32_t(ctx->cp0[12]);
    const uint32_t pending=uint32_t(ctx->cp0[13])|
        ((uint32_t(gdl_hardware_irq_lines())&63u)<<10)|(ctx->timer_irq?0x8000u:0u);
    return (status&SR_IE)&&!(status&(SR_EXL|SR_ERL))&&(pending&status&0xff00);
}
// CPU to board clock: a CPU cycle is 2/bus_divisor bus ticks (5: the arcade's 250 MHz CPU on its 100 MHz bus).
inline uint64_t bus_ticks_of(const gdl::Machine &m,uint64_t remainder,uint64_t cycles) {
    const uint64_t d=m.bus_divisor;return d==5?(remainder+cycles*2)/5:(remainder+cycles*2)/d;
}
// The most CPU cycles from `remainder` whose bus ticks stay within `quiet`.
inline uint64_t cycles_within_ticks(const gdl::Machine &m,uint64_t quiet,uint64_t remainder) {
    return ((quiet+1)*m.bus_divisor-1-remainder)/2;
}
// Bus ticks that `maximum` CPU cycles can reach, rounded up.
inline uint64_t ticks_cap(const gdl::Machine &m,uint64_t maximum) {
    // d==5 (the arcade's own clock) divides by a constant, as bus_ticks_of does; the value is the same expression.
    // It once called itself here instead (endless recursion, undefined behaviour the optimiser happened to fold away).
    const uint64_t d=m.bus_divisor;return d==5?(maximum*2+4)/5:(maximum*2+d-1)/d;
}
void advance_bus_cycles(gdl::Machine &m,recomp_context *ctx,uint64_t delta) {
    const uint64_t bus=ctx->bus_remainder+delta*2,d=m.bus_divisor;
    uint64_t ticks;
    if(bus<2*d) {
        // Ordinary one/two-cycle retirements need at most one bus tick.
        // Test the already wrapped unsigned value, retaining the original
        // arithmetic for every delta and imported remainder, including wrap.
        ticks=uint64_t(bus>=d);
        ctx->bus_remainder=bus-ticks*d;
    }else if(d==5) {
        ticks=bus/5;
        ctx->bus_remainder=bus%5;
    }else {
        ticks=bus/d;
        ctx->bus_remainder=bus%d;
    }
    if(ticks&&!gdl_hardware_advance_checked(ticks))device_clock_stop(m,ctx,ticks);
    update_irqs(ctx);
}
void flush_deferred_bus_cycles(gdl::Machine &m,recomp_context *ctx) {
    // Clear the cache before entering a board observer. Reentrant observers
    // can publish Count/Random, but cannot flush this same prefix twice.
    m.quiet_hooks_armed=false;
    m.bus_quiet_cycles=0;
    const uint64_t elapsed=m.deferred_bus_cycles;
    m.deferred_bus_cycles=0;
    if(elapsed)advance_bus_cycles(m,ctx,elapsed);
}

uint64_t synchronized_quiet_bus_ticks(gdl::Machine &m,recomp_context *ctx) {
    flush_deferred_bus_cycles(m,ctx);
    return gdl_hardware_quiet_bus_ticks();
}

#if defined(__GNUC__) || defined(__clang__)
__attribute__((noinline))
#endif
void advance_retired_bus_cycles(gdl::Machine &m,recomp_context *ctx,uint64_t delta) {
    // Preserve the original event-bearing retirement as its own board slice.
    // Only earlier retirements inside a proved quiet interval are combined.
    flush_deferred_bus_cycles(m,ctx);
    advance_bus_cycles(m,ctx,delta);
    if(!m.bus_clock_deferred||ctx->bus_remainder>=m.bus_divisor)return;
    constexpr uint64_t maximum=65536;
    const uint64_t quiet=std::min<uint64_t>(gdl_hardware_quiet_bus_ticks(),ticks_cap(m,maximum));
    m.bus_quiet_cycles=std::min<uint64_t>(maximum,cycles_within_ticks(m,quiet,ctx->bus_remainder));
}

// Keep the per-instruction quiet path in its caller; the board/event path
// above is outlined so its calls and saved registers do not burden that path.
#if defined(__GNUC__) || defined(__clang__)
__attribute__((always_inline))
#endif
inline void advance_retired_cycles(gdl::Machine &m,recomp_context *ctx,uint64_t delta) {
    if(!m.cp0_clock_deferred) {
        gdl_advance_cycles(ctx,delta);
        return;
    }
    // CPU cycles and Compare remain eager. Count/Random and the bus phase are
    // published before every architectural/hardware observer. The bus cache
    // excludes all DMA, IRQ, FIFO, audio and other board event boundaries.
    ctx->cycles+=delta;
    if(ctx->compare_scheduled&&ctx->cycles>=ctx->compare_deadline) {
        ctx->timer_irq=1;ctx->compare_scheduled=0;
    }
    if(m.bus_clock_deferred&&delta<=m.bus_quiet_cycles) {
        m.bus_quiet_cycles-=delta;m.deferred_bus_cycles+=delta;
        // Retain live hardware-line sampling, including the zero-bus-tick case.
        update_irqs(ctx);
        return;
    }
    advance_retired_bus_cycles(m,ctx,delta);
}
#if defined(__GNUC__) || defined(__clang__)
__attribute__((always_inline))
#endif
inline bool finish_previous_instruction(recomp_context *ctx) {
    uint64_t elapsed=ctx->pending_cycles;ctx->pending_cycles=0;
    if(elapsed){
        auto &m=machine(ctx);
        if(m.options.mame_drc_hotspots&&m.pending_hotspot_cycles){
            // gdl_advance_cycles applies ctx.cycles before advancing devices.
            // Keep accepted matches separate from charges actually handed to
            // that clock, including when a later device reports a failure.
            ++m.hotspot_charged_hits;m.hotspot_extra_cycles+=m.pending_hotspot_cycles;
            m.pending_hotspot_cycles=0;
        }
        advance_retired_cycles(m,ctx,elapsed);
        return true;
    }
    return false;
}
uint32_t fp_condition_bits(recomp_context *ctx) {
    uint32_t ret=(uint32_t)(ctx->fcc[0]&1)<<23;
    for(unsigned i=1;i<8;i++) ret|=(uint32_t)(ctx->fcc[i]&1)<<(24+i);
    return ret;
}
void fp_exception_flags(recomp_context *ctx,unsigned bits,uint32_t pc) {
    ctx->fcr31=(ctx->fcr31&~(0x3fu<<12))|(bits<<12);
    if(bits&((ctx->fcr31>>7)&31)) guest_exception(ctx,15,pc,0);
    ctx->fcr31|=bits<<2;
}

// The original startup installs these two words at the general exception vector.
// This variant translates only those eight verified bytes, never the following
// string data. Both instructions still pass the normal raw-word fetch check.
// Provenance: docs/installed_exception_vector.md and build/native/irq_vector_words.json.
void installed_irq_vector(uint8_t *,recomp_context *ctx) {
    const uint32_t base=0x80000180u+ctx->pc_bias;
    if(ctx->pc==base) {
        gdl_step(ctx,base,UINT32_C(0x080044a5)); // J: high four bits come from PC+4.
        const uint32_t target=((base+4)&0xf0000000u)|((UINT32_C(0x080044a5)&0x03ffffffu)<<2);
        ctx->in_delay_slot=1;ctx->branch_pc=base;
        gdl_step(ctx,base+4,UINT32_C(0x341a0003)); // ORI k0,zero,3.
        ctx->r26=3;
        ctx->in_delay_slot=0;
        ctx->pc=target;
        return;
    }
    if(ctx->pc!=base+4)gdl_invalid_entry(ctx,base,base+8);
    gdl_step(ctx,base+4,UINT32_C(0x341a0003));
    ctx->r26=3;
    ctx->pc=base+8;
}
const gdl_function_entry installed_irq_entry={0x80000180u,8,installed_irq_vector,"installed_general_exception_vector"};
}

namespace gdl {
void (*machine_created_hook)(Machine&)=nullptr;
Stop::Stop(std::string kind_,std::string text,uint32_t pc_,uint32_t address_):
    std::runtime_error(std::move(text)),kind(std::move(kind_)),pc(pc_),address(address_) {}

// Guest RAM with write watching (Windows): VirtualAlloc memory is page aligned and zero filled.
#ifdef _WIN32
extern "C" {
__declspec(dllimport) void *__stdcall VirtualAlloc(void *address,size_t size,unsigned long type,unsigned long protect);
__declspec(dllimport) int __stdcall VirtualFree(void *address,size_t size,unsigned long type);
__declspec(dllimport) unsigned __stdcall GetWriteWatch(unsigned long flags,void *base,size_t size,void **addresses,unsigned long long *count,unsigned long *granularity);
}
#endif
void *gdl_guest_ram_allocate(size_t bytes) {
#ifdef _WIN32
    // Guest RAM is followed by inaccessible reserved address space up to 512 MiB: runtime/decomp_link reaches
    // device windows through the RAM view (gdl_ram + physical) and handles the resulting access violations; an
    // access past guest RAM must fault, never touch another allocation (r1b_lockstep, 2026-11-18).
    constexpr size_t reserve=0x20000000u;
    const size_t span=bytes<=reserve?reserve:bytes;
    if(void *p=VirtualAlloc(nullptr,span,0x2000u|0x200000u/*MEM_RESERVE|MEM_WRITE_WATCH*/,0x01u/*PAGE_NOACCESS*/)) {
        if(VirtualAlloc(p,bytes?bytes:1,0x1000u/*MEM_COMMIT*/,0x04u/*PAGE_READWRITE*/))return p;
        VirtualFree(p,0,0x8000u/*MEM_RELEASE*/);
    }
    throw std::bad_alloc();
#elif defined(__linux__)
    // Same layout as Windows: guest RAM, then inaccessible address space up to 512 MiB. The RAM part asks for
    // transparent huge pages: recompiled code touches guest RAM all over, and 2 MiB pages cut TLB misses
    // (8 MiB of RAM is 4 entries instead of 2048). mmap memory is zero filled like VirtualAlloc.
    constexpr size_t reserve=0x20000000u;
    const size_t commit=bytes?bytes:1;
    const size_t span=commit<=reserve?reserve:commit;
    void *p=::mmap(nullptr,span,PROT_NONE,MAP_PRIVATE|MAP_ANONYMOUS|MAP_NORESERVE,-1,0);
    if(p==MAP_FAILED)throw std::bad_alloc();
    if(::mprotect(p,commit,PROT_READ|PROT_WRITE)!=0){::munmap(p,span);throw std::bad_alloc();}
#ifdef MADV_HUGEPAGE
    ::madvise(p,commit,MADV_HUGEPAGE);
#endif
    return p;
#else
    return ::operator new(bytes);
#endif
}
void gdl_guest_ram_release(void *memory,size_t bytes) noexcept {
#ifdef _WIN32
    (void)bytes;
    if(memory)VirtualFree(memory,0,0x8000u/*MEM_RELEASE*/);
#elif defined(__linux__)
    constexpr size_t reserve=0x20000000u;
    const size_t commit=bytes?bytes:1;
    if(memory)::munmap(memory,commit<=reserve?reserve:commit);
#else
    (void)bytes;
    ::operator delete(memory);
#endif
}
// Pages (4 KiB index from base) written since the previous call; resets the record. SIZE_MAX when not
// available (memory not write-watched, or more pages than `max`): the caller then copies everything.
extern "C" size_t gdl_guest_ram_written_pages(const void *base,size_t bytes,uint32_t *pages,size_t max) {
#ifdef _WIN32
    constexpr size_t kPageSize=4096;
    constexpr size_t kMaxGuestRamPages=(128u*1024u*1024u)/kPageSize;
    static thread_local std::array<void*,kMaxGuestRamPages> addresses;
    if(max>addresses.size())return SIZE_MAX;
    unsigned long long count=max;unsigned long granularity=0;
    if(GetWriteWatch(1u/*WRITE_WATCH_FLAG_RESET*/,const_cast<void*>(base),bytes,addresses.data(),&count,&granularity)!=0||granularity!=kPageSize)return SIZE_MAX;
    if(count>=max)return SIZE_MAX;
    for(unsigned long long i=0;i<count;++i)pages[i]=uint32_t((static_cast<const uint8_t*>(addresses[i])-static_cast<const uint8_t*>(base))/kPageSize);
    return size_t(count);
#else
    (void)base;(void)bytes;(void)pages;(void)max;return SIZE_MAX;
#endif
}

Machine::Machine(size_t ram_bytes):ram(ram_bytes,0) {
    if(ram_bytes<4*1024*1024 || ram_bytes>128u*1024u*1024u) throw std::invalid_argument("RAM must be between 4 and 128 MiB");
    ctx.runtime=this;
    ctx.quiet=&quiet_state;
    refusal_stats=std::getenv("GDL_CLOCK_STATS")!=nullptr;
    stop_on_guest_fault=std::getenv("GDL_STOP_ON_GUEST_FAULT")!=nullptr;
    if(const char *path=std::getenv("GDL_COVERAGE_OUT")){coverage_path=path;coverage.assign(ram_bytes/32+1,0);}
    output_paths=make_output_path_guard();
    ctx.cp0[12]=SR_BEV|SR_ERL;
    ctx.cp0[11]=0xffffffff;
    ctx.cp0[15]=0x2300; // R5000, MAME mips3com.cpp compute_prid_register.
    ctx.cp0[16]=0xb00264b0; // Vegas config: 16 KiB I/D, LE, 250 MHz CPU / 100 MHz bus.
    ctx.cp0[1]=47;
    ctx.fcr0=0x2300;
    for(auto &e:ctx.tlb) { e.entry_hi=0xffffffff; e.entry_lo[0]=e.entry_lo[1]=0xfffffff8; }
    sync_status(&ctx);
    fesetround(FE_TONEAREST);
    if(machine_created_hook)machine_created_hook(*this);
}
Machine::~Machine() {
    if(stop_on_guest_fault) {
        std::fprintf(stderr,"SOAK guest faults recovered=%llu by code:",(unsigned long long)faults_recovered);
        for(unsigned n=1;n<32;++n)if(fault_counts[n])std::fprintf(stderr," %u=%llu",n,(unsigned long long)fault_counts[n]);
        std::fprintf(stderr,"%c",10);
    }
    if(!coverage_path.empty()){
        std::ofstream out(coverage_path,std::ios::binary);
        out.write(reinterpret_cast<const char*>(coverage.data()),std::streamsize(coverage.size()));
    }
    if(refusal_stats){
        std::fprintf(stderr,"HOST THROWS transfer=%llu modified_word=%llu (%llu without a throw) guest exceptions by code:",(unsigned long long)throw_counts[32],(unsigned long long)throw_counts[33],(unsigned long long)(modified_entry_shortcuts+
#ifdef GDL_FAST_TRANSFER
            modified_fast_transfers
#else
            0
#endif
            ));
        for(unsigned n=0;n<32;++n)if(throw_counts[n])std::fprintf(stderr," %u=%llu",n,(unsigned long long)throw_counts[n]);
#ifdef GDL_FAST_TRANSFER
        std::fprintf(stderr,"; fast transfers %llu, thrown after a handler-bearing frame %llu",(unsigned long long)fast_transfer_counts[0],(unsigned long long)fast_transfer_counts[1]);
        std::fprintf(stderr,"; frame proofs cached %llu, unwound %llu",(unsigned long long)transfer_walk_counts[0],(unsigned long long)transfer_walk_counts[1]);
        for(const auto &b:gdl_transfer_blockers)if(b.count)std::fprintf(stderr," [rva 0x%x depth %u: %llu]",b.rva,b.depth,(unsigned long long)b.count);
#endif
        std::fprintf(stderr,"%c",10);
    }
    if(refusal_stats)std::fprintf(stderr,"BLOCK refusals not_armed=%llu credit=%llu code_changed=%llu after_branch=%llu "
        "llbit=%llu not_kernel=%llu irq_pending=%llu\n",(unsigned long long)refusal_reasons[0],
        (unsigned long long)refusal_reasons[1],(unsigned long long)refusal_reasons[2],(unsigned long long)refusal_reasons[3],
        (unsigned long long)refusal_reasons[4],(unsigned long long)refusal_reasons[5],(unsigned long long)refusal_reasons[6]);
    if(hardware_attached)gdl_hardware_set_cpu_observe_callback(nullptr,nullptr);
    if(dcs_attached) {
        gdl_hardware_set_dcs_pcm_callback(nullptr,nullptr);
        gdl_hardware_detach_dcs();
    }
    if(hardware_attached) {
        gdl_hardware_set_cpu_wait_callback(nullptr,nullptr);
        gdl_hardware_set_reset_callback(nullptr,nullptr);
        gdl_hardware_set_dma_write_callback(nullptr,nullptr);
        gdl_hardware_detach_disk();
    }
    if(trace)std::fclose(trace);
}

uint64_t Machine::time_cycles() const {
    if(ctx.cycles<time_cycle_base)return ctx.cycles;   // a state from before the last change was loaded
    return time_base+(ctx.cycles-time_cycle_base)*5/bus_divisor;
}

void Machine::materialize_cpu_clock() {
    flush_deferred_bus_cycles(*this,&ctx);
    if(!cp0_clock_deferred)return;
    const uint64_t elapsed=ctx.cycles-cp0_materialized_cycles;
    if(!elapsed)return;
    advance_derived_cpu_registers(&ctx,elapsed);
    cp0_materialized_cycles=ctx.cycles;
}

void Machine::attach_disk(const std::string &path) {
    if(executing)throw std::runtime_error("cannot attach a disk while guest executes");
    output_paths.add_input(path,"original disk image");
    if(!gdl_hardware_attach_disk(path.c_str(),ram.data(),ram.size()))
        throw std::runtime_error(std::string("IDE attach failed: ")+gdl_hardware_last_error());
    hardware_attached=true;
    disk_path=path;
    gdl_hardware_set_cpu_observe_callback([](void *opaque){
        static_cast<Machine*>(opaque)->materialize_cpu_clock();
    },this);
    gdl_hardware_set_dma_write_callback([](uint32_t physical,size_t length,void *opaque){
        auto &m=*static_cast<Machine*>(opaque);
        if(m.ctx.llbit) {
            uint64_t reservation=m.ctx.ll_address&~UINT64_C(31);
            if((uint64_t)physical<reservation+32&&(uint64_t)physical+length>reservation)m.ctx.llbit=0;
        }
        // IDE DMA now reports a run of words per call; keep the traced event
        // stream at its original granularity of one event per 16-bit word.
        if(!m.trace)return;
        if(length<=2)m.trace_event("dma_write",m.ctx.pc,physical,length);
        else for(size_t at=0;at<length;at+=2)m.trace_event("dma_write",m.ctx.pc,physical+uint32_t(at),2);
    },this);
    gdl_hardware_set_cpu_wait_callback([](uint32_t cycles,void *opaque){
        auto &m=*static_cast<Machine*>(opaque);
        if(!m.options.diagnostic_clock&&!m.options.mame_interpreter_costs)
            gdl_fail(&m.ctx,"device CPU wait requires an external scheduler or an explicit clock profile",m.ctx.pc,cycles);
        m.trace_event("device_cpu_wait",m.ctx.pc,0,cycles);
        gdl_advance_cycles(&m.ctx,cycles);
    },this);
    gdl_hardware_set_reset_callback([](unsigned line,bool asserted,void *opaque){
        auto &m=*static_cast<Machine*>(opaque);
        m.trace_event("device_reset_line",m.ctx.pc,line,asserted);
        if(line==3&&asserted)
            throw Stop("system_reset","RTC watchdog requested board reboot; persistent NVRAM and PIC state are retained",m.ctx.pc,line);
    },this);
}

void Machine::load_nile_state(const std::string &path) {
    if(executing||!hardware_attached)throw std::runtime_error("load Nile state after disk attachment and before guest execution");
    output_paths.add_input(path,"reference Nile state");
    std::ifstream in(path,std::ios::binary|std::ios::ate);
    if(!in||in.tellg()!=512)throw std::runtime_error("partial Nile register capture must be exactly 512 bytes");
    std::vector<uint8_t> data(512);in.seekg(0);in.read((char*)data.data(),512);
    if(!in)throw std::runtime_error("cannot read partial Nile register capture");
    if(!gdl_hardware_load_nile_registers(data.data(),data.size()))
        throw std::runtime_error(std::string("partial Nile state rejected: ")+gdl_hardware_last_error());
}

void Machine::load_disk_overlay(const std::string &path) {
    if(executing||!hardware_attached)throw std::runtime_error("load disk overlay after disk attachment and before guest execution");
    if(!gdl_hardware_load_disk_overlay(path.c_str()))
        throw std::runtime_error(std::string("disk overlay load rejected: ")+gdl_hardware_last_error());
    output_paths.add_input(path,"disk overlay",true);
}
void Machine::save_disk_overlay(const std::string &path) const {
    if(executing||!hardware_attached)throw std::runtime_error("save disk overlay only when the attached guest is stopped");
    output_paths.add_output(path,"disk overlay");output_paths.validate_output(path,"disk overlay");
    if(!gdl_hardware_save_disk_overlay(path.c_str()))
        throw std::runtime_error(std::string("disk overlay save failed: ")+gdl_hardware_last_error());
}

void Machine::load_ram_image(const std::string &path) {
    if(executing)throw std::runtime_error("cannot replace RAM while guest executes");
    output_paths.add_input(path,"reference RAM");
    std::ifstream in(path,std::ios::binary|std::ios::ate);
    if(!in||in.tellg()!=(std::streamoff)ram.size())throw std::runtime_error("reference RAM image must exactly match the configured RAM size");
    std::vector<uint8_t> image(ram.size());in.seekg(0);in.read((char*)image.data(),(std::streamsize)image.size());
    if(!in)throw std::runtime_error("reference RAM image read failed");
    std::copy(image.begin(),image.end(),ram.begin()); // Keep device DMA pointers stable.
    game_loaded=true;
}

size_t Machine::load_cpu_state(const std::string &path) {
    if(executing)throw std::runtime_error("cannot replace CPU state while guest executes");
    materialize_cpu_clock();
    output_paths.add_input(path,"reference CPU state");
    std::ifstream in(path);if(!in)throw std::runtime_error("cannot open CPU state file");
    recomp_context next=ctx;std::set<std::string> keys;std::string line;size_t fields=0;
    auto trim=[](std::string s){auto a=s.find_first_not_of(" \t\r\n");return a==std::string::npos?std::string{}:s.substr(a,s.find_last_not_of(" \t\r\n")-a+1);};
    auto index=[](const std::string&s)->unsigned{size_t n=0;unsigned long v=std::stoul(s,&n,10);if(n!=s.size()||v>=32)throw std::runtime_error("invalid CPU register index");return(unsigned)v;};
    while(std::getline(in,line)) {
        line=trim(line);if(line.empty()||line[0]=='#'||line[0]==';')continue;
        auto eq=line.find('=');if(eq==std::string::npos)throw std::runtime_error("CPU state line missing '='");
        std::string key=trim(line.substr(0,eq)),value=trim(line.substr(eq+1));
        if(!keys.insert(key).second)throw std::runtime_error("duplicate CPU state field: "+key);
        if(key=="format"){if(value!="GDL_CPU_STATE_V1")throw std::runtime_error("unsupported CPU state format");continue;}
        size_t used=0;uint64_t v=(!value.empty()&&value[0]=='-')?(uint64_t)std::stoll(value,&used,0):std::stoull(value,&used,0);
        if(used!=value.size())throw std::runtime_error("invalid CPU state value for "+key);
        if(key=="pc") {if((v>>32)!=0&&(v>>32)!=UINT32_MAX)throw std::runtime_error("invalid 32-bit guest PC");next.pc=(uint32_t)v;if(next.pc&3)throw std::runtime_error("unaligned initial PC");}
        else if(key=="hi")next.hi=v;
        else if(key=="lo")next.lo=v;
        else if(key=="count_phase"){if(v>1)throw std::runtime_error("Count phase must be 0 or 1 CPU cycles");next.count_remainder=v;}
        else if(key=="fcr0"){if(v>UINT32_MAX)throw std::runtime_error("FCR0 too wide");next.fcr0=(uint32_t)v;}
        else if(key=="fcr31"){if(v>UINT32_MAX)throw std::runtime_error("FCR31 too wide");next.fcr31=(uint32_t)v;}
        else if(key.rfind("cp0_",0)==0)next.cp0[index(key.substr(4))]=v;
        else if(key.size()>1&&key[0]=='r')next.regs[index(key.substr(1))]=v;
        else if(key.size()>1&&key[0]=='f')next.fregs[index(key.substr(1))].u64=v;
        else throw std::runtime_error("unknown CPU state field: "+key);
        fields++;
    }
    if(next.r0!=0)throw std::runtime_error("MIPS r0 must remain zero");
    if(!fields)throw std::runtime_error("CPU state contains no register fields");
    ctx=next;sync_status(&ctx);
    ctx.fcc[0]=(ctx.fcr31>>23)&1;for(unsigned i=1;i<8;i++)ctx.fcc[i]=(ctx.fcr31>>(24+i))&1;
    const int modes[]={FE_TONEAREST,FE_TOWARDZERO,FE_UPWARD,FE_DOWNWARD};fesetround(modes[ctx.fcr31&3]);
    return fields;
}

const gdl_function_entry *Machine::find_function(uint32_t address) const {
    // Generated code is linked at its KSEG0 address; KSEG1 is a physical alias.
    if(address>=0xa0000000 && address<0xc0000000) address-=0x20000000;
    if(address-installed_irq_entry.start<installed_irq_entry.size)return &installed_irq_entry;
    // One 16-bit chunk number per instruction word of the translated range,
    // built once. 0 means no chunk; otherwise index+1 into gdl_functions.
    static const std::vector<uint16_t> pc_chunk_index=[]{
        std::vector<uint16_t> table;
        if(!gdl_function_count||gdl_function_count>=0xffffu)return table;
        const uint32_t base=gdl_functions[0].start;
        // Size the table by the furthest end of any entry: an entry that starts
        // before the last one can still end after it, and an entry below the
        // first start would index before the table. Either keeps the search below.
        uint64_t end=base;
        for(size_t i=0;i<gdl_function_count;++i) {
            const auto &e=gdl_functions[i];
            if(e.start<base)return table;
            end=std::max<uint64_t>(end,uint64_t(e.start)+e.size);
        }
        table.assign(size_t((end-base+3)>>2),0);
        for(size_t i=0;i<gdl_function_count;++i) {
            const auto &e=gdl_functions[i];
            for(uint32_t offset=0;offset<e.size;offset+=4)table[(e.start-base+offset)>>2]=uint16_t(i+1);
        }
        return table;
    }();
    if(!pc_chunk_index.empty()) {
        const uint32_t offset=address-gdl_functions[0].start;
        if((offset>>2)>=pc_chunk_index.size())return nullptr;
        const uint16_t chunk=pc_chunk_index[offset>>2];
        return chunk?&gdl_functions[chunk-1]:nullptr;
    }
    auto it=std::upper_bound(gdl_functions,gdl_functions+gdl_function_count,address,
        [](uint32_t a,const gdl_function_entry &e){ return a<e.start; });
    if(it==gdl_functions) return nullptr;
    --it;
    return address-it->start<it->size?it:nullptr;
}

uint32_t Machine::translate(uint32_t address,unsigned width,bool write_access) {
    if(width!=1&&width!=2&&width!=4&&width!=8) gdl_fail(&ctx,"invalid memory width",ctx.pc,address);
    if(address&(width-1)) {
        ctx.cp0[8]=address;
        guest_exception(&ctx,write_access?5:4,ctx.pc,address);
    }
    uint32_t status=(uint32_t)ctx.cp0[12];
    unsigned mode=(status&(SR_EXL|SR_ERL))?0:((status>>3)&3);
    if((mode==2 && address>=0x80000000u) || (mode==1 && address>=0x80000000u && address<0xc0000000u)) {
        ctx.cp0[8]=address;
        guest_exception(&ctx,write_access?5:4,ctx.pc,address);
    }
    if(address>=0x80000000u && address<0xc0000000u) return address&0x1fffffff;
    if((status&SR_ERL) && address<0x80000000u) return address;
    for(const auto &e:ctx.tlb) {
        uint32_t mask=e.page_mask|0x1fffu;
        bool global=(e.entry_lo[0]&e.entry_lo[1]&1)!=0;
        if((address&~mask)!=(e.entry_hi&~mask) || (!global && (e.entry_hi&0xff)!=(ctx.cp0[10]&0xff))) continue;
        unsigned odd=(address&((mask+1)>>1))!=0;
        uint32_t lo=e.entry_lo[odd];
        if(!(lo&2)) tlb_exception(&ctx,address,write_access,false);
        if(write_access && !(lo&4)) tlb_exception(&ctx,address,true,false,true);
        uint32_t offset_mask=mask>>1;
        return (((lo>>6)<<12)&~offset_mask)|(address&offset_mask);
    }
    tlb_exception(&ctx,address,write_access,true);
}

namespace {
// Accesses to physical space that MAME 0.289 leaves unmapped (no VRC5074
// SDRAM/chip-select/PCI window decodes it, e.g. just past the 8 MiB of RAM):
// MAME reads the unmap value 0 and drops writes, without a bus error. The
// port does the same, logs each distinct address once and prints a total at
// exit. GDL_STOP_ON_UNMAPPED=1 restores the stop for debugging.
struct UnmappedAccesses {
    const bool stop=std::getenv("GDL_STOP_ON_UNMAPPED")!=nullptr;
    uint64_t reads=0,writes=0;
    std::set<uint32_t> distinct;
    void note(bool write,uint32_t physical,unsigned width,uint32_t pc,uint32_t va) {
        ++(write?writes:reads);
        if(distinct.insert(physical).second&&distinct.size()<=256)
            std::fprintf(stderr,"GDL unmapped %s physical 0x%08x width %u at PC 0x%08x (address 0x%08x): %s like MAME\n",
                write?"write to":"read from",physical,width,pc,va,write?"ignored":"returns 0");
    }
    ~UnmappedAccesses() {
        if(reads||writes)std::fprintf(stderr,"GDL unmapped accesses: %llu reads, %llu writes, %zu distinct addresses\n",
            (unsigned long long)reads,(unsigned long long)writes,distinct.size());
    }
} unmapped_accesses;
}

// The device half of Machine::read and Machine::write (`physical` is outside RAM) for the cold access path of the
// fast blocks (gdl_cold_*_w below), which reaches the device without the general translation. These repeat the
// last part of Machine::read/Machine::write below statement for statement: keep the two in step.
[[gnu::noinline,gnu::cold]] static uint64_t mmio_read_refused(Machine &m,uint32_t va,uint32_t physical,unsigned width) {
    if(gdl_hardware_last_access_unmapped()&&!unmapped_accesses.stop) {
        unmapped_accesses.note(false,physical,width,m.ctx.pc,va);
        m.trace_event("unmapped_read",m.ctx.pc,physical,width);
        return 0;
    }
    m.trace_event("unsupported_mmio_read",m.ctx.pc,physical,width);
    throw Stop("unsupported_mmio_read","unimplemented physical read "+hex32(physical)+" width "+std::to_string(width)+": "+gdl_hardware_last_error(),m.ctx.pc,va);
}
[[gnu::noinline,gnu::cold]] static void mmio_write_refused(Machine &m,uint32_t va,uint32_t physical,unsigned width,uint64_t value) {
    if(gdl_hardware_last_access_unmapped()&&!unmapped_accesses.stop) {
        unmapped_accesses.note(true,physical,width,m.ctx.pc,va);
        m.trace_event("unmapped_write",m.ctx.pc,physical,value);
        return;
    }
    m.trace_event("unsupported_mmio_write",m.ctx.pc,physical,value);
    throw Stop("unsupported_mmio_write","unimplemented physical write "+hex32(physical)+" width "+std::to_string(width)+": "+gdl_hardware_last_error(),m.ctx.pc,va);
}
static inline uint64_t mmio_read(Machine &m,uint32_t va,uint32_t physical,unsigned width) {
    uint64_t value=0;
    if(m.mmio_observer)m.mmio_observer(m,physical,width,false);
    if(!gdl_hardware_read(physical,width,&value)) [[unlikely]] return mmio_read_refused(m,va,physical,width);
    m.trace_event("mmio_read",m.ctx.pc,physical,value);
    return value;
}
static inline void mmio_write(Machine &m,uint32_t va,uint32_t physical,unsigned width,uint64_t value) {
    if(m.mmio_observer)m.mmio_observer(m,physical,width,true);
    if(!gdl_hardware_write(physical,width,value)) [[unlikely]] {mmio_write_refused(m,va,physical,width,value);return;}
    m.trace_event("mmio_write",m.ctx.pc,physical,value);
}

uint64_t Machine::read(uint64_t address,unsigned width) {
    uint32_t va=(uint32_t)address;
    uint32_t physical=translate(va,width,false);
    if((uint64_t)physical+width<=ram.size()) {
        uint64_t value=0;
        if constexpr(std::endian::native==std::endian::little){
            const uint8_t *src=ram.data()+physical;
            switch(width){
                case 1:value=*src;break;
                case 2:{uint16_t v;std::memcpy(&v,src,2);value=v;break;}
                case 4:{uint32_t v;std::memcpy(&v,src,4);value=v;break;}
                case 8:std::memcpy(&value,src,8);break;
                default:for(unsigned i=0;i<width;i++) value|=(uint64_t)src[i]<<(i*8);break;
            }
        }else for(unsigned i=0;i<width;i++) value|=(uint64_t)ram[physical+i]<<(i*8);
        return value;
    }
    uint64_t value=0;
    if(mmio_observer)mmio_observer(*this,physical,width,false);
    if(!gdl_hardware_read(physical,width,&value)) {
        if(gdl_hardware_last_access_unmapped()&&!unmapped_accesses.stop) {
            unmapped_accesses.note(false,physical,width,ctx.pc,va);
            trace_event("unmapped_read",ctx.pc,physical,width);
            return 0;
        }
        trace_event("unsupported_mmio_read",ctx.pc,physical,width);
        throw Stop("unsupported_mmio_read","unimplemented physical read "+hex32(physical)+" width "+std::to_string(width)+": "+gdl_hardware_last_error(),ctx.pc,va);
    }
    trace_event("mmio_read",ctx.pc,physical,value);
    return value;
}

void Machine::write(uint64_t address,unsigned width,uint64_t value) {
    uint32_t va=(uint32_t)address;
    uint32_t physical=translate(va,width,true);
    if(ctx.llbit && (physical>>5)==(ctx.ll_address>>5)) ctx.llbit=0;
    if((uint64_t)physical+width<=ram.size()) {
        // Classifying translated-code writes is trace-only diagnostic work.
        // Instruction fetch still checks the actual RAM word in gdl_step even
        // when tracing is disabled, so self-modifying code is not bypassed.
        if(trace && executing && game_loaded) {
            bool modified=false;
            for(unsigned i=0;i<width;i++) {
                if(ram[physical+i]!=(uint8_t)(value>>(i*8)) && find_function(0x80000000u+physical+i)) {
                    modified=true;break;
                }
            }
            if(modified)trace_event("translated_code_write",ctx.pc,physical,value);
        }
        if constexpr(std::endian::native==std::endian::little){
            uint8_t *dst=ram.data()+physical;
            switch(width){
                case 1:*dst=uint8_t(value);break;
                case 2:{const uint16_t v=uint16_t(value);std::memcpy(dst,&v,2);break;}
                case 4:{const uint32_t v=uint32_t(value);std::memcpy(dst,&v,4);break;}
                case 8:std::memcpy(dst,&value,8);break;
                default:for(unsigned i=0;i<width;i++) dst[i]=(uint8_t)(value>>(i*8));break;
            }
        }else for(unsigned i=0;i<width;i++) ram[physical+i]=(uint8_t)(value>>(i*8));
        return;
    }
    if(mmio_observer)mmio_observer(*this,physical,width,true);
    if(!gdl_hardware_write(physical,width,value)) {
        if(gdl_hardware_last_access_unmapped()&&!unmapped_accesses.stop) {
            unmapped_accesses.note(true,physical,width,ctx.pc,va);
            trace_event("unmapped_write",ctx.pc,physical,value);
            return;
        }
        trace_event("unsupported_mmio_write",ctx.pc,physical,value);
        throw Stop("unsupported_mmio_write","unimplemented physical write "+hex32(physical)+" width "+std::to_string(width)+": "+gdl_hardware_last_error(),ctx.pc,va);
    }
    trace_event("mmio_write",ctx.pc,physical,value);
}

void Machine::trace_step(uint32_t pc,uint32_t raw) {
    if(trace&&options.trace_registers)materialize_cpu_clock();
    if(trace&&options.trace_instructions) std::fprintf(trace,"I,%llu,%llu,%08x,%08x,%016llx,%016llx,%016llx,%08x,%08x\n",
        (unsigned long long)ctx.instructions,(unsigned long long)ctx.cycles,pc,raw,
        (unsigned long long)ctx.r2,(unsigned long long)ctx.r29,(unsigned long long)ctx.r31,
        (uint32_t)ctx.cp0[12],(uint32_t)ctx.cp0[13]);
    if(trace&&options.trace_registers) {
        std::fprintf(trace,"R,%llu,%08x",(unsigned long long)ctx.instructions,pc);
        for(auto reg:ctx.regs) std::fprintf(trace,",%016llx",(unsigned long long)reg);
        std::fprintf(trace,",%016llx,%016llx,%08x,%08x\n",
            (unsigned long long)ctx.hi,(unsigned long long)ctx.lo,gdl_fcr_read(&ctx,31),(uint32_t)ctx.cp0[9]);
    }
}
void Machine::trace_event(const char *event,uint32_t pc,uint32_t address,uint64_t value) {
    if(trace) std::fprintf(trace,"E,%llu,%s,%08x,%08x,%016llx\n",
        (unsigned long long)ctx.instructions,event,pc,address,(unsigned long long)value);
}

RunResult Machine::run(uint32_t entry,const RunOptions &run_options) {
    materialize_cpu_clock();
    cp0_clock_deferred=false;bus_clock_deferred=false;
    options=run_options;
    // Floating-point environment is thread-local. A windowed host executes this
    // context on its simulation worker after imports were performed on the UI.
    const int host_rounding[]={FE_TONEAREST,FE_TOWARDZERO,FE_UPWARD,FE_DOWNWARD};
#if GDL_NATIVE_X64_FP_ENVIRONMENT
    // Flush-to-zero / denormals-are-zero change results; a driver or library can leave them set on this thread.
    // Guest arithmetic is IEEE on every PC (lockstep parties compare bit for bit), all exceptions masked.
    _mm_setcsr((_mm_getcsr()&~0x8040u)|0x1F80u);
#endif
    fesetround(host_rounding[ctx.fcr31&3]);feclearexcept(FE_ALL_EXCEPT);
    if(!options.instruction_budget) throw std::invalid_argument("instruction budget must be nonzero");
    if(options.diagnostic_clock&&options.mame_interpreter_costs)throw std::invalid_argument("select only one clock profile");
    if(options.mame_drc_hotspots&&(!options.mame_interpreter_costs||options.diagnostic_clock))
        throw std::invalid_argument("MAME DRC hotspots require the explicit interpreter-cost profile and cannot use diagnostic/external clocks");
    if(options.trace_registers&&options.trace_path.empty())throw std::invalid_argument("register tracing requires a trace path");
    if(options.instruction_budget>UINT64_MAX-ctx.instructions||options.cycle_budget>UINT64_MAX-ctx.cycles)
        throw std::invalid_argument("execution budget would overflow the monotonic counters");
    budget_limit=ctx.instructions+options.instruction_budget;
    next_host_poll=ctx.instructions;
    cycle_limit=options.cycle_budget?ctx.cycles+options.cycle_budget:0;
    ctx.pending_cycles=0;
    pending_hotspot_cycles=0;
    if(trace) { std::fclose(trace); trace=nullptr; }
    if(!options.trace_path.empty()) {
        output_paths.add_output(options.trace_path,"trace");output_paths.validate_output(options.trace_path,"trace");
        trace=std::fopen(options.trace_path.c_str(),"wb");
        if(!trace) throw std::runtime_error("cannot open trace file "+options.trace_path);
        std::fprintf(trace,"# GDL instruction trace; clock=%s; CPU=250000000; system_bus=100000000\n",
            options.diagnostic_clock?"DIAGNOSTIC_ONE_CYCLE_PER_INSTRUCTION":options.mame_drc_hotspots?"MAME_0289_INTERPRETER_PLUS_DRC_HOTSPOTS_SCHEDULER_PARITY_UNVERIFIED":options.mame_interpreter_costs?"MAME_0289_INTERPRETER_INSTRUCTION_COSTS_SCHEDULER_PARITY_UNVERIFIED":"EXTERNAL_CYCLE_SOURCE_REQUIRED");
        std::fprintf(trace,"# I,instructions,cpu_cycles,pc,word,v0,sp,ra,status,cause\n");
        if(options.trace_registers)std::fprintf(trace,"# R,instruction,pc,r0,r1,r2,r3,r4,r5,r6,r7,r8,r9,r10,r11,r12,r13,r14,r15,r16,r17,r18,r19,r20,r21,r22,r23,r24,r25,r26,r27,r28,r29,r30,r31,hi,lo,fcr31,cp0Count\n");
    }
    recomp_context *old=active_context;
    cp0_materialized_cycles=ctx.cycles;
    cp0_clock_deferred=options.defer_cp0_clock&&hardware_attached&&options.mame_interpreter_costs&&
        !options.diagnostic_clock&&!options.mame_drc_hotspots&&!trace;
    bus_clock_deferred=options.defer_bus_clock&&cp0_clock_deferred;
    deferred_bus_cycles=0;bus_quiet_cycles=0;
    active_context=&ctx;
    // Generated code's inline RAM path (recomp.h GDL_INLINE_RAM) is the direct
    // path of store_fixed/load_fixed only while no trace is open.
    ctx.ram_direct=uint8_t(!trace&&ram.size()>=0x800000u);
    executing=true;
    RunResult result;
    try {
        gdl_dispatch(ram.data(),&ctx,entry);
        result.kind="returned";
        result.message="dispatcher returned";
    } catch(const Stop &s) {
        result.kind=s.kind; result.message=s.what(); result.pc=s.pc; result.address=s.address;
    } catch(...) {
        materialize_cpu_clock();cp0_clock_deferred=false;bus_clock_deferred=false;
        ctx.ram_direct=0;executing=false; active_context=old; if(trace) std::fflush(trace); throw;
    }
    materialize_cpu_clock();cp0_clock_deferred=false;bus_clock_deferred=false;
    ctx.ram_direct=0;executing=false;
    active_context=old;
    result.instructions=ctx.instructions;
    result.cycles=ctx.cycles;
    result.diagnostic_clock=options.diagnostic_clock;
    if(trace) {
        if(options.mame_drc_hotspots){
            trace_event("mame_hotspot_matches",result.pc,0,hotspot_matches);
            trace_event("mame_hotspot_charged_hits",result.pc,0,hotspot_charged_hits);
            trace_event("mame_hotspot_extra_cycles",result.pc,0,hotspot_extra_cycles);
            trace_event("mame_hotspot_pending_cycles",result.pc,0,pending_hotspot_cycles);
        }
        trace_event(result.kind.c_str(),result.pc,result.address,0);std::fflush(trace);
    }
    return result;
}

void Machine::save_snapshot(const std::string &path) const {
    const_cast<Machine*>(this)->materialize_cpu_clock();
    // Stable little-endian diagnostic format, independent of host pointer layout.
    output_paths.add_output(path,"snapshot");output_paths.validate_output(path,"snapshot");
    std::ofstream f(path,std::ios::binary);
    if(!f) throw std::runtime_error("cannot create snapshot");
    auto put=[&](uint64_t v,unsigned n) { for(unsigned i=0;i<n;i++) f.put((char)(v>>(i*8))); };
    f.write("GDLSNAP1",8); put(ctx.pc,4); put(ram.size(),4); put(ctx.instructions,8); put(ctx.cycles,8);
    for(auto r:ctx.regs) put(r,8);
    for(auto r:ctx.fregs) put(r.u64,8);
    put(ctx.hi,8); put(ctx.lo,8);
    for(auto r:ctx.cp0) put(r,8);
    put(ctx.fcr31,4); put(fp_condition_bits(const_cast<recomp_context*>(&ctx)),4);
    f.write((const char*)ram.data(),(std::streamsize)ram.size());
    if(!f) throw std::runtime_error("snapshot write failed");
}
}

extern "C" {
int32_t gdl_section_base=(int32_t)0x80000000u;
int32_t *section_addresses=&gdl_section_base;
recomp_context *gdl_active_context(void) {
    if(active_context)machine(active_context).materialize_cpu_clock();
    return active_context;
}

void gdl_fail(recomp_context *ctx,const char *reason,uint32_t pc,uint32_t address) {
    if(ctx&&ctx->runtime) machine(ctx).trace_event(reason,pc,address,0);
    throw gdl::Stop("unsupported",reason,pc,address);
}
void gdl_invalid_entry(recomp_context *ctx,uint32_t start,uint32_t end) {
    throw gdl::Stop("invalid_entry","PC outside chunk "+hex32(start)+".."+hex32(end),ctx->pc,ctx->pc);
}
void gdl_unsupported_instruction(recomp_context *ctx,uint32_t pc,uint32_t instruction) {
    throw gdl::Stop("unsupported_instruction","untranslated MIPS instruction "+hex32(instruction),pc,pc);
}
void gdl_halt(recomp_context *ctx,const char *reason) { throw gdl::Stop("halted",reason,ctx->pc,0); }
void gdl_overflow(recomp_context *ctx,uint32_t pc) { guest_exception(ctx,12,pc,0); }

void gdl_dispatch(uint8_t *rdram,recomp_context *ctx,uint32_t target) {
    auto &m=machine(ctx);
    // Untranslated RAM code (see guest_interp.h): a straight run of units stays in the interpreter until the PC
    // reaches translated code again. GDL_INTERP_RUN=0 goes back to one unit per dispatch (A/B only; same guest state).
    static const bool interp_run=[]{const char *v=std::getenv("GDL_INTERP_RUN");return !(v&&*v=='0');}();
    const auto interpret_from=[](uint8_t *r,recomp_context *c,uint32_t at){
        if(interp_run)gdl::guest_interpret_run(r,c,at);else gdl::guest_interpret(r,c,at);
    };
    ctx->pc=target;
#ifdef GDL_FAST_TRANSFER
    // Disarmed except around the generated-code call below; the outer value comes back however this returns.
    struct ArmedRestore {FastTransfer *outer=armed_transfer;ArmedRestore(){armed_transfer=nullptr;}~ArmedRestore(){armed_transfer=outer;}} armed_restore;
    FastTransfer jump{};
#endif
    while(true) {
        try {
        finish_previous_instruction(ctx);
        uint32_t pc=ctx->pc;
        ctx->pc_bias=(pc>=0xa0000000u&&pc<0xc0000000u)?0x20000000u:0;
        if(pc&3) { ctx->cp0[8]=pc; guest_exception(ctx,4,pc,pc); }
        if(m.pc_hook) {
            m.materialize_cpu_clock();
            if(m.pc_hook(m,pc)) {
                m.trace_event("hle_call",pc,ctx->pc,0);
                if(ctx->pc==pc) gdl_fail(ctx,"HLE hook did not set a continuation",pc,pc);
                continue;
            }
        }
        const auto *entry=m.find_function(pc);
        // The boot EPROM is not translated. The game enters its reset vector to
        // reboot (operator menu "EXIT TO GAME", after changed settings).
        if(!entry&&(pc&0x1fffffffu)>=0x1fc00000u&&(pc&0x1fffffffu)<0x1fc80000u)
            throw gdl::Stop("boot_rom_entry","the game jumped into the boot ROM at "+hex32(pc)+
                " (board reboot); restarting from the native boot state is not implemented",pc,pc);
        if(!entry) {
            // Code built at run time (the FP-trap emulator's branch thunk on
            // the stack) has no translation: run it with the exact fallback
            // interpreter, one unit per dispatch, until the PC reaches
            // translated code again. GDL_STOP_ON_UNTRANSLATED=1 restores the
            // stop. See runtime/guest_interp.h.
            if(gdl::guest_interp_eligible(m,pc)) { interpret_from(rdram,ctx,pc); continue; }
            throw gdl::Stop("missing_translation","no generated code chunk contains "+hex32(pc),pc,pc);
        }
        if(const ModifiedEntry &known=modified_entries[(pc>>2)&1023];known.pc==pc) [[unlikely]] {
            // Same decision the chunk's hook and the catch below reach: not a delay slot, the live word is still the
            // rewritten one (the generated word is fixed, so it still differs), and the interpreter takes this address.
            // guest_interpret() runs the identical per-instruction hook, with the live word, before it executes.
            uint32_t physical;
            if(!m.trace&&!(ctx->previous_was_branch&&pc==ctx->previous_pc+4)&&direct_ram_address<4>(m,pc,physical)&&
               read_ram_word<uint32_t>(m.ram.data()+physical)==known.word&&gdl::guest_interp_eligible(m,pc)) {
                ++throw_counts[33];++modified_entry_shortcuts;
                interpret_from(rdram,ctx,pc);continue;
            }
        }
        uint64_t before=ctx->instructions;
#ifdef GDL_FAST_TRANSFER
        if(fast_transfer_enabled) {
            jump.limit=reinterpret_cast<uintptr_t>(&jump);
            // Landing here is the catch(GuestTransfer) below: ctx->pc already holds the vector.
            if(const int landed=_setjmp(jump.jump,nullptr)) {
                _mm_setcsr(jump.mxcsr);
                __asm__ volatile("fldcw %0"::"m"(jump.x87));
                armed_transfer=nullptr;
                if(landed==2) {
                    // modified_instruction_transfer: the same steps as the catch of that stop below.
                    const uint32_t at=ctx->pc;
                    if(uint32_t physical;direct_ram_address<4>(m,at,physical))
                        modified_entries[(at>>2)&1023]={at,read_ram_word<uint32_t>(m.ram.data()+physical)};
                    ++throw_counts[33];interpret_from(rdram,ctx,at);
                }
                continue;
            }
            armed_transfer=&jump;
        }
#endif
        try { entry->function(rdram,ctx); }
        catch(const gdl::Stop &s) {
            // The guest rewrote the word at which this chunk is entered (the
            // game installs its own jump at the TLB refill vector 0x80000000,
            // like the one at 0x80000180). The hook rejected it before any
            // effect and outside a delay slot, so the state is exactly the
            // dispatcher's at that PC: run the live word on the interpreter.
            if(s.kind!="modified_instruction"||s.pc!=ctx->pc||ctx->in_delay_slot||!gdl::guest_interp_eligible(m,s.pc))throw;
#ifdef GDL_FAST_TRANSFER
            armed_transfer=nullptr;
#endif
            if(uint32_t physical;direct_ram_address<4>(m,s.pc,physical))
                modified_entries[(s.pc>>2)&1023]={s.pc,read_ram_word<uint32_t>(m.ram.data()+physical)};
            ++throw_counts[33];interpret_from(rdram,ctx,s.pc);continue;
        }
#ifdef GDL_FAST_TRANSFER
        armed_transfer=nullptr;
#endif
        if(ctx->instructions==before && ctx->pc==pc) gdl_fail(ctx,"generated chunk made no progress",pc,pc);
        } catch(const GuestTransfer &transfer) {
#ifdef GDL_FAST_TRANSFER
            armed_transfer=nullptr;
#endif
            ctx->pc=transfer.target;
        }
    }
}

} // extern "C"

namespace {
template<size_t N>
bool idle_code_matches(const gdl::Machine &m,uint32_t pc,const uint32_t (&words)[N]) {
    uint32_t physical;
    if(!direct_ram_address<4>(m,pc,physical)||uint64_t(physical)+sizeof(words)>m.ram.size())return false;
    // A fixed-size comparison becomes a few native word compares. The direct
    // RAM proof above establishes little-endian layout and KSEG permissions for
    // this small contiguous block; no per-word translation is necessary.
    if(std::memcmp(m.ram.data()+physical,words,sizeof(words)))return false;
    const uint64_t stop_offset=m.options.stop_before_pc-pc;
    return stop_offset>=sizeof(words)||(stop_offset&3)!=0;
}

constexpr uint32_t arithmetic_prefix_words[]={
    0x460c6002u,0x3c012744u,0x342107fbu,0x44810800u,0x3c01ab57u,0x34212107u,
    0x44811000u,0x4c410060u,0x3c012f30u,0x342191e3u,0x44811000u,0x3c01b2d7u,
    0x3421322au,0x44811800u,0x3c013638u,0x3421ef1du,0x44812000u,0x4c410060u,
    0x4c610060u,0x4c810060u,0x3c01b950u,0x34210d01u,0x44811000u,0x3c013c08u,
    0x34218889u,0x44811800u,0x3c01be2au,0x3421aaabu,0x44812000u,0x4c410060u,
    0x4c610060u,0x4c810060u,0x46010002u
};
constexpr unsigned arithmetic_prefix_length=sizeof(arithmetic_prefix_words)/sizeof(arithmetic_prefix_words[0]);
static_assert(arithmetic_prefix_length==33);

constexpr uint32_t matrix_fp_bases[]={0x800c69c4u,0x800c6a00u,0x800c6a3cu,0x800c6a78u};
constexpr uint32_t matrix_fp_row0[]={0x460c2102u,0x4c4918a0u,0x4c4508a0u,0x4c0a1820u,0x4c060820u,0x4c8d18e0u,0x4c6b0860u};
constexpr uint32_t matrix_fp_row1[]={0x460c2102u,0x4c091020u,0x4c051820u,0x4c2a1060u,0x4c261860u,0x4c8d10a0u,0x4c4b18e0u};
constexpr uint32_t matrix_fp_tail[]={0x460711c2u,0x4d091a60u,0x4d250160u,0x46012940u,0x460c1082u,0x4cea1aa0u};
constexpr unsigned matrix_fp_length(unsigned span){return span==3?6:7;}
const uint32_t *matrix_fp_words(unsigned span){return span==0?matrix_fp_row0:span==3?matrix_fp_tail:matrix_fp_row1;}

bool accept_matrix_fp_span(gdl::Machine &m,recomp_context *ctx,uint32_t pc,unsigned span,gdl_matrix_fp_checkpoint *saved) {
    ++m.matrix_fp_attempts;
    if(!m.options.native_matrix_fp_spans||span>=4||!m.executing||!m.game_loaded||m.trace||(m.pc_hook&&!m.pc_hook_dispatch_only)||
       !m.options.mame_interpreter_costs||m.options.diagnostic_clock||m.options.mame_drc_hotspots||
       m.pending_hotspot_cycles||ctx->pending_cycles!=1||ctx->in_delay_slot||ctx->previous_was_branch||
       ctx->bus_remainder>=m.bus_divisor||ctx->count_remainder>=2||(ctx->fcr31&(1u<<7)))return false;
    const uint32_t canonical=matrix_fp_bases[span];const auto *words=matrix_fp_words(span);
    if((pc&~0x20000000u)!=canonical||ctx->pc_bias!=pc-canonical||ctx->pc!=pc||ctx->previous_pc!=pc||
       ctx->previous_instruction!=words[0])return false;
    const bool code=span==0?idle_code_matches(m,pc,matrix_fp_row0):span==3?
        idle_code_matches(m,pc,matrix_fp_tail):idle_code_matches(m,pc,matrix_fp_row1);
    if(!code||enabled_irq_pending(ctx))return false;
    const uint64_t retired=matrix_fp_length(span)-1;
    if(ctx->instructions>m.budget_limit||m.budget_limit-ctx->instructions<retired||ctx->cycles>UINT64_MAX-retired)return false;
    if(m.host_poll&&(ctx->instructions>m.next_host_poll||m.next_host_poll-ctx->instructions<retired))return false;
    if(m.cycle_limit&&(ctx->cycles>=m.cycle_limit||m.cycle_limit-ctx->cycles<=retired))return false;
    if(ctx->compare_scheduled&&(ctx->cycles>=ctx->compare_deadline||ctx->compare_deadline-ctx->cycles<=retired))return false;
    // Reuse the same proved credit that ordinary quiet hooks consume. This
    // avoids flushing deferred clocks merely to admit a short arithmetic run.
    if(!m.bus_clock_deferred||retired>m.bus_quiet_cycles) {
        const uint64_t quiet=synchronized_quiet_bus_ticks(m,ctx);
        if(bus_ticks_of(m,ctx->bus_remainder,retired)>quiet)return false;
    }
#if GDL_NATIVE_X64_FP_ENVIRONMENT
    const auto host=gdl::host_fp::capture();uint16_t control;
    __asm__ __volatile__("fnstcw %0":"=m"(control)::"memory");
    // All admitted operations are single-precision SSE ADD/MUL/MADD. No
    // memory, FCR/CP0 write, conversion, helper exception or observer occurs.
    // With both host banks masked and x87 clean, speculation can only set SSE
    // flags and the generated checkpointed single-word FPR destinations.
    if((host.mxcsr&0x1f80u)!=0x1f80u||(control&0x3fu)!=0x3fu||(host.x87_status&0x80ffu))return false;
    saved->mxcsr=host.mxcsr;
#else
    return false;
#endif
    saved->fcsr=ctx->fcr31;gdl_fp_begin(ctx);++m.matrix_fp_speculations;
    return true;
}

void publish_matrix_fp_last(gdl::Machine &m,recomp_context *ctx,uint32_t pc,unsigned span) {
    const unsigned last=matrix_fp_length(span)-1;
    // The first N-1 bodies succeeded without an enabled exception. Publish
    // their retirement and accept the last instruction before its normal FP
    // begin/end. A last-op trap now uses the ordinary exact exception path.
    ctx->r0=0;ctx->instructions+=last;ctx->pc=pc+4*last;
    ctx->previous_pc=ctx->pc;ctx->previous_instruction=matrix_fp_words(span)[last];
    ctx->previous_was_branch=0;ctx->in_delay_slot=0;ctx->pending_cycles=1;
    m.cycle_source_active=true;++m.matrix_fp_spans;m.matrix_fp_instructions+=last+1;
    advance_retired_cycles(m,ctx,last);
}

bool accept_arithmetic_prefix(gdl::Machine &m,recomp_context *ctx,uint32_t pc) {
    ++m.arithmetic_prefix_attempts;
    constexpr uint32_t canonical=0x80116a7cu;
    constexpr uint64_t retired=arithmetic_prefix_length-1;
    if(!m.options.native_arithmetic_prefixes||!m.executing||!m.game_loaded||m.trace||(m.pc_hook&&!m.pc_hook_dispatch_only)||
       !m.options.mame_interpreter_costs||m.options.diagnostic_clock||m.options.mame_drc_hotspots||
       m.pending_hotspot_cycles||ctx->pending_cycles!=1||ctx->in_delay_slot||ctx->previous_was_branch||
       ctx->bus_remainder>=m.bus_divisor||ctx->count_remainder>=2)return false;
    if((pc&~0x20000000u)!=canonical||ctx->pc_bias!=pc-canonical||ctx->pc!=pc||ctx->previous_pc!=pc||
       ctx->previous_instruction!=arithmetic_prefix_words[0]||!idle_code_matches(m,pc,arithmetic_prefix_words))return false;
    // This exact span has only LUI/ORI/MTC1, MUL.S and separately rounded
    // COP1X arithmetic, with valid single/word FPR indices. There is no memory
    // operand, branch, CP0/FCR write, or unconditional guest exception. Initial
    // FCSR cause bit17 is permitted: the original first fp_begin clears it.
    // Enabled arithmetic traps publish their exact accepted prefix in the
    // prefix-specific FP end helper before taking the original exception path.
    if(enabled_irq_pending(ctx))return false;
#if GDL_NATIVE_X64_FP_ENVIRONMENT
    const auto host=gdl::host_fp::capture();
    uint16_t control;
    __asm__ __volatile__("fnstcw %0" : "=m"(control) : : "memory");
    // All body arithmetic uses SSE. A clean, fully masked x87 bank stays clean,
    // so neither a host trap nor the helper's opaque CRT fallback can intervene.
    if((host.mxcsr&0x1f80u)!=0x1f80u||(control&0x3fu)!=0x3fu||(host.x87_status&0x80ffu))return false;
#else
    return false;
#endif
    if(ctx->instructions>m.budget_limit||m.budget_limit-ctx->instructions<retired||
       ctx->cycles>UINT64_MAX-retired)return false;
    if(m.host_poll&&(ctx->instructions>m.next_host_poll||m.next_host_poll-ctx->instructions<retired))return false;
    if(m.cycle_limit&&(ctx->cycles>=m.cycle_limit||m.cycle_limit-ctx->cycles<=retired))return false;
    if(ctx->compare_scheduled&&(ctx->cycles>=ctx->compare_deadline||ctx->compare_deadline-ctx->cycles<=retired))return false;
    const uint64_t quiet=synchronized_quiet_bus_ticks(m,ctx);
    return bus_ticks_of(m,ctx->bus_remainder,retired)<=quiet;
}

void publish_arithmetic_prefix(gdl::Machine &m,recomp_context *ctx,uint32_t base,unsigned last_index) {
    // Every skipped earlier acceptance/retirement lies in the proved quiet
    // interval. The current FP operation remains accepted and pending even on
    // an enabled trap; the original FP end helper has not written its result.
    ctx->r0=0;ctx->instructions+=last_index;ctx->pc=base+last_index*4;
    ctx->previous_pc=ctx->pc;ctx->previous_instruction=arithmetic_prefix_words[last_index];
    ctx->previous_was_branch=0;ctx->in_delay_slot=0;ctx->pending_cycles=1;
    m.cycle_source_active=true;++m.arithmetic_prefixes;
    m.arithmetic_prefix_instructions+=last_index+1;
    if(last_index)advance_retired_cycles(m,ctx,last_index);
}

void fast_forward_count_iterations(gdl::Machine &m,recomp_context *ctx,uint32_t pc,uint32_t raw) {
    constexpr uint32_t words[]={0x00000000u,0x00621823u,0x0064082bu,0x5420fffcu,0x40034800u};
    if(raw||!idle_code_matches(m,pc,words))return;
    const uint64_t first_elapsed=uint64_t(int64_t(int32_t(uint32_t(ctx->r3)-uint32_t(ctx->r2))));
    if(first_elapsed>=ctx->r4)return;
    if(ctx->instructions>=m.budget_limit||ctx->cycles==UINT64_MAX)return;
    uint64_t iterations=(m.budget_limit-ctx->instructions-1)/5;
    uint64_t maximum=std::min<uint64_t>(65536,UINT64_MAX-ctx->cycles);
    if(m.cycle_limit){
        if(ctx->cycles>=m.cycle_limit)return;
        maximum=std::min(maximum,m.cycle_limit-ctx->cycles-1);
    }
    if(m.host_poll){
        if(ctx->instructions>=m.next_host_poll)return;
        iterations=std::min(iterations,(m.next_host_poll-ctx->instructions-1)/5);
    }
    if(ctx->compare_scheduled){
        if(ctx->cycles>=ctx->compare_deadline)return;
        maximum=std::min(maximum,ctx->compare_deadline-ctx->cycles-1);
    }
    iterations=std::min(iterations,maximum/6);
    if(!iterations)return;
    const uint64_t quiet=std::min<uint64_t>(synchronized_quiet_bus_ticks(m,ctx),ticks_cap(m,maximum));
    const uint64_t quiet_cycles=cycles_within_ticks(m,quiet,ctx->bus_remainder);
    iterations=std::min(iterations,quiet_cycles/6);
    if(!iterations)return;

    // MFC0 samples Count after its extra read cycle, one cycle before that
    // instruction's pending retirement. A continuing iteration therefore costs
    // six CPU cycles for five instructions and advances the sample by three.
    const uint64_t unmaterialized=m.cp0_clock_deferred?ctx->cycles-m.cp0_materialized_cycles:0;
    const uint64_t half=ctx->count_remainder+unmaterialized;
    const uint32_t count=uint32_t(uint32_t(ctx->cp0[9])+half/2);
    const unsigned phase=unsigned(half&1);
    if(iterations>1){
        // sign-extended SUBU followed by unsigned 64-bit SLTU accepts exactly
        // the contiguous unsigned32 interval [0,threshold). Stay before its
        // first crossing; a wrap that jumps over it is left to scalar code.
        const uint32_t threshold=ctx->r4<UINT64_C(0x80000000)?uint32_t(ctx->r4):
            ctx->r4<=UINT64_C(0xffffffff80000000)?0x80000000u:uint32_t(ctx->r4);
        const uint32_t next=uint32_t(count-uint32_t(ctx->r2)+(phase?3u:2u));
        const uint64_t following=next<threshold?(uint64_t(threshold-1-next)/3+1):0;
        iterations=std::min(iterations,following+1);
    }
    const uint64_t elapsed=iterations*6,instructions=iterations*5;
    ctx->r0=0;ctx->r1=1;
    ctx->r3=uint64_t(int64_t(int32_t(uint32_t(count+iterations*3-(phase?0:1)))));
    ctx->instructions+=instructions;m.cycle_source_active=true;
    advance_retired_cycles(m,ctx,elapsed);
    ctx->previous_pc=pc+16;ctx->previous_instruction=words[4];ctx->previous_was_branch=0;
    ctx->branch_pc=pc+12;ctx->in_delay_slot=0;
    ++m.idle_batches;m.idle_iterations+=iterations;m.idle_instructions+=instructions;
}

void fast_forward_idle_iterations(recomp_context *ctx,uint32_t pc,uint32_t raw) {
    auto &m=machine(ctx);
    // Only the normal interpreter-cost profile is proved here. Tracing and
    // diagnostic stops retain the original instruction-by-instruction path.
    if(!m.options.idle_fast_forward||!m.executing||!m.game_loaded||m.trace||(m.pc_hook&&!m.pc_hook_dispatch_only)||
       !m.options.mame_interpreter_costs||m.options.diagnostic_clock||m.options.mame_drc_hotspots||
       ctx->in_delay_slot||ctx->pending_cycles||m.pending_hotspot_cycles||ctx->bus_remainder>=m.bus_divisor)
        return;
    constexpr uint32_t flag_pc=0x800158b8u,tick_pc=0x800158ecu,count_pc=0x80010fa0u;
    constexpr uint32_t flag_words[]={0x8cc3cc40u,0x8c82cc80u,0x1462fffdu,0x3c02a420u};
    constexpr uint32_t tick_words[]={0x3c0c8022u,0x8d82cc94u,0x00441023u,0xaca2cc98u,
                                     0x0043102au,0x1440fffau,0x00000000u};
    const uint32_t canonical=pc&~0x20000000u;
    if(ctx->pc_bias!=pc-canonical)return;
    if(canonical==count_pc){fast_forward_count_iterations(m,ctx,pc,raw);return;}
    const bool tick=canonical==tick_pc;
    if(canonical!=flag_pc&&!tick)return;
    const uint32_t *words=tick?tick_words:flag_words;
    const unsigned length=tick?7:4;
    if(raw!=words[0])return;
    // A changed later word must fail at its original instruction boundary,
    // not at the beginning of this optimization. Reject to the scalar path.
    if(tick?!idle_code_matches(m,pc,tick_words):!idle_code_matches(m,pc,flag_words))return;

    uint32_t first,second,stored=0;
    uint64_t flag_value=0;
    if(tick){
        // The first LUI overwrites t4 before the load; do not use its incoming
        // value. The known elapsed store is separate from the tick and code.
        if(!direct_ram_address<4>(m,0x8021cc94u,first)||
           !direct_ram_address<4>(m,uint32_t(ctx->r5-0x3368u),second)||second!=0x21cc98u)return;
        stored=read_ram_word<uint32_t>(m.ram.data()+first)-uint32_t(ctx->r4);
        const int64_t elapsed=int64_t(int32_t(stored));
        if(!(elapsed<int64_t(ctx->r3)))return; // Signed 64-bit SLT after sign-extending SUBU.
    }else{
        if(!direct_ram_address<4>(m,uint32_t(ctx->r6-0x33c0u),first)||first!=0x21cc40u||
           !direct_ram_address<4>(m,uint32_t(ctx->r4-0x3380u),second)||second!=0x21cc80u)return;
        const uint32_t a=read_ram_word<uint32_t>(m.ram.data()+first);
        const uint32_t b=read_ram_word<uint32_t>(m.ram.data()+second);
        if(a==b)return;
        flag_value=uint64_t(int64_t(int32_t(a)));
    }

    // Leave at least one instruction/cycle before diagnostic limits and host
    // polls so the ordinary hook still observes the exact original boundary.
    // The fixed bound also limits host work between all ordinary checkpoints.
    if(ctx->instructions>=m.budget_limit||ctx->cycles==UINT64_MAX)return;
    uint64_t maximum=std::min<uint64_t>(65536,m.budget_limit-ctx->instructions-1);
    maximum=std::min(maximum,UINT64_MAX-ctx->cycles);
    if(m.cycle_limit){
        if(ctx->cycles>=m.cycle_limit)return;
        maximum=std::min(maximum,m.cycle_limit-ctx->cycles-1);
    }
    if(m.host_poll){
        if(ctx->instructions>=m.next_host_poll)return;
        maximum=std::min(maximum,m.next_host_poll-ctx->instructions-1);
    }
    if(ctx->compare_scheduled){
        if(ctx->cycles>=ctx->compare_deadline)return;
        maximum=std::min(maximum,ctx->compare_deadline-ctx->cycles-1);
    }
    if(maximum<length)return;
    const uint64_t quiet=std::min<uint64_t>(synchronized_quiet_bus_ticks(m,ctx),ticks_cap(m,maximum));
    // floor((bus_remainder + 2*cycles)/5) <= quiet, retaining the phase.
    const uint64_t quiet_cycles=cycles_within_ticks(m,quiet,ctx->bus_remainder);
    maximum=std::min(maximum,quiet_cycles);
    const uint64_t iterations=maximum/length;
    if(!iterations)return;
    const uint64_t elapsed=iterations*length;

    // No device callback, RAM/DMA access, IRQ or Compare edge can occur in
    // this interval. Therefore these repeated loop effects are invariant.
    // gdl_advance_cycles retains Count, Random/Wired and both clock phases.
    if(tick){
        if(ctx->llbit&&(second>>5)==(ctx->ll_address>>5))ctx->llbit=0;
        std::memcpy(m.ram.data()+second,&stored,sizeof(stored));
        ctx->r12=UINT64_C(0xffffffff80220000);
        ctx->r2=1;
    }else{
        ctx->r3=flag_value;
        ctx->r2=UINT64_C(0xffffffffa4200000); // Delay-slot LUI, not the compared value.
    }
    ctx->r0=0;
    ctx->instructions+=elapsed;
    m.cycle_source_active=true;
    advance_retired_cycles(m,ctx,elapsed);
    ctx->previous_pc=pc+4*(length-1);
    ctx->previous_instruction=words[length-1];
    ctx->previous_was_branch=0;
    ctx->branch_pc=pc+4*(length-2);
    ctx->in_delay_slot=0;
    // All skipped instructions, including the final delay slot, have retired.
    // The caller now accepts the original first instruction of the next loop.
    ++m.idle_batches;m.idle_iterations+=iterations;m.idle_instructions+=elapsed;
}

// Refill only on an ordinary hook after all callbacks and this acceptance.
// Positive retirement costs conservatively bound future acceptances as well as
// cycles, so the existing bus credit can also exclude every CPU/host boundary.
#if defined(__GNUC__) || defined(__clang__)
__attribute__((noinline))
#endif
void arm_quiet_instruction_hooks(gdl::Machine &m,recomp_context *ctx) {
    m.quiet_hooks_armed=false;
    if(!m.options.quiet_instruction_hooks||!m.executing||!m.game_loaded||m.trace||m.pc_hook||
       !m.cp0_clock_deferred||!m.bus_clock_deferred||!m.options.mame_interpreter_costs||
       m.options.diagnostic_clock||m.options.mame_drc_hotspots||m.pending_hotspot_cycles||
       m.options.stop_before_pc!=UINT64_MAX||!ctx->pending_cycles||ctx->bus_remainder>=m.bus_divisor||
       ctx->count_remainder>=2||!m.bus_quiet_cycles||enabled_irq_pending(ctx))return;
    if(ctx->instructions>=m.budget_limit||ctx->cycles==UINT64_MAX)return;
    uint64_t credit=std::min(m.bus_quiet_cycles,m.budget_limit-ctx->instructions);
    credit=std::min(credit,UINT64_MAX-ctx->cycles);
    if(m.host_poll){
        if(ctx->instructions>=m.next_host_poll)return;
        credit=std::min(credit,m.next_host_poll-ctx->instructions);
    }
    if(m.cycle_limit){
        if(ctx->cycles>=m.cycle_limit)return;
        credit=std::min(credit,m.cycle_limit-ctx->cycles-1);
    }
    if(ctx->compare_scheduled){
        if(ctx->cycles>=ctx->compare_deadline)return;
        credit=std::min(credit,ctx->compare_deadline-ctx->cycles-1);
    }
    if(!credit)return;
    m.bus_quiet_cycles=credit;m.quiet_hooks_armed=true;
}

// Re-establish the proved quiet credit right after a load/store that left
// RAM, instead of at the next fully hooked instruction. The credit is the
// same board proof advance_retired_bus_cycles takes after a retirement, read
// after the access has completed, and arming applies the same budget, poll,
// slice, Compare and live interrupt-line conditions as the ordinary hook.
// The access instruction is still pending; only its register write-back or
// nothing at all remains of its body.
void rearm_after_bus_access(gdl::Machine &m,recomp_context *ctx) {
    if(m.quiet_hooks_armed||m.deferred_bus_cycles||!m.executing||!m.bus_clock_deferred||
       !m.cp0_clock_deferred||ctx->bus_remainder>=m.bus_divisor)return;
    constexpr uint64_t maximum=65536;
    const uint64_t cap=ticks_cap(m,maximum);
    const uint64_t quiet=std::min<uint64_t>(gdl_hardware_quiet_bus_ticks(),cap);
    m.bus_quiet_cycles=std::min<uint64_t>(maximum,cycles_within_ticks(m,quiet,ctx->bus_remainder));
    arm_quiet_instruction_hooks(m,ctx);
}

#if defined(__GNUC__) || defined(__clang__)
__attribute__((always_inline))
#endif
inline bool try_quiet_instruction_hook(gdl::Machine &m,recomp_context *ctx,uint32_t pc,uint32_t raw,uint32_t metadata) {
    const uint64_t elapsed=ctx->pending_cycles;
    // Subtraction also rejects pending0, including a dispatcher-prepaid
    // retirement. No failure path below changes any architectural state.
    if(!m.quiet_hooks_armed||elapsed-1>=m.bus_quiet_cycles)return false;
    uint32_t physical;
    if(!direct_ram_address<4>(m,pc,physical)||read_ram_word<uint32_t>(m.ram.data()+physical)!=raw)return false;
    // The proved interval contains no device event, enabled IRQ, host poll,
    // Compare expiry, stop or slice boundary. Keep exact per-instruction state
    // and live code fetch; only the repeated invariant checks are omitted.
    ctx->cycles+=elapsed;m.bus_quiet_cycles-=elapsed;m.deferred_bus_cycles+=elapsed;
    ctx->in_delay_slot=ctx->previous_was_branch&&pc==ctx->previous_pc+4;
    if(ctx->in_delay_slot)ctx->branch_pc=ctx->previous_pc;
    ctx->pc=pc;ctx->r0=0;++ctx->instructions;
    ctx->pending_cycles=metadata&GDL_METADATA_COST_MASK;
    ctx->previous_pc=pc;ctx->previous_instruction=raw;
    ctx->previous_was_branch=(metadata&GDL_METADATA_BRANCH)!=0;
    ++m.quiet_hook_instructions;
    return true;
}

template<bool IdleLoop>
#if defined(__GNUC__) || defined(__clang__)
__attribute__((noinline))
#endif
void step_predecoded(recomp_context *ctx,uint32_t pc,uint32_t raw,uint32_t metadata) {
    auto &m=machine(ctx);
    m.quiet_hooks_armed=false;
    const bool irqs_refreshed=finish_previous_instruction(ctx);
    if(ctx->instructions>=m.budget_limit && m.executing)
        execution_stop("instruction_budget","bounded execution reached its instruction budget",pc,pc);
    ctx->in_delay_slot=ctx->previous_was_branch && pc==ctx->previous_pc+4;
    if(ctx->in_delay_slot) ctx->branch_pc=ctx->previous_pc;
    ctx->pc=pc;
    if(m.fault_deadline&&ctx->cycles>=m.fault_deadline)guest_crash_stop(m);
    if(!m.coverage.empty()){
        const uint32_t index=(pc&0x1fffffffu)>>2;
        if((index>>3)<m.coverage.size())m.coverage[index>>3]|=uint8_t(1u<<(index&7));
    }
    if(m.cycle_limit&&ctx->cycles>=m.cycle_limit&&!ctx->in_delay_slot)
        execution_stop("cycle_slice","CPU slice exhausted after completing any branch delay slot",pc,pc);
    if(m.game_loaded) {
        uint32_t physical;
        if(!direct_ram_address<4>(m,pc,physical)) {
            physical=m.translate(pc,4,false);
            if((uint64_t)physical+4>m.ram.size()) gdl_fail(ctx,"translated PC is outside loaded RAM",pc,physical);
        }
        const uint32_t loaded=read_ram_word<uint32_t>(m.ram.data()+physical);
        if(loaded!=raw){modified_instruction_transfer(m,pc,loaded);modified_instruction_stop(m,pc,loaded,raw);}
    }
    // Successful retirement already refreshed IRQs after all device callbacks.
    // The checks and RAM-only fetch above cannot change a hardware IRQ source.
    if(!irqs_refreshed)update_irqs(ctx);
    uint32_t sr=(uint32_t)ctx->cp0[12];
    if(!ctx->in_delay_slot && (sr&SR_IE) && !(sr&(SR_EXL|SR_ERL)) && (ctx->cp0[13]&sr&0xff00))
        guest_exception(ctx,0,pc,0);
    if(m.executing&&m.options.stop_before_pc==pc)
        execution_stop("breakpoint","stopped before the requested instruction",pc,pc);
    bool host_polled=false;
    if(m.host_poll&&!ctx->in_delay_slot&&ctx->instructions>=m.next_host_poll) {
        m.materialize_cpu_clock();
        m.next_host_poll=ctx->instructions+65536;
        host_polled=true;
        if(!m.host_poll())execution_stop("user_exit","host window closed",pc,0);
    }
    if constexpr(IdleLoop){
        // A poll may assert/enable an interrupt and may unregister itself.
        // Preserve this accepted instruction, then let the next ordinary hook
        // take the IRQ; do not skip iterations based on the pre-poll IRQ check.
        if(!host_polled||!enabled_irq_pending(ctx))fast_forward_idle_iterations(ctx,pc,raw);
    }
    ctx->r0=0;
    ctx->instructions++;
    if(m.options.diagnostic_clock) gdl_advance_cycles(ctx,1);
    if(m.options.mame_interpreter_costs) {
        m.cycle_source_active=true;
        ctx->pending_cycles=metadata&GDL_METADATA_COST_MASK;
        if(m.options.mame_drc_hotspots){
            const uint32_t extra=gdl::mame_gauntdl_hotspot_cycles(pc,raw);
            if(extra){
                ctx->pending_cycles+=extra;m.pending_hotspot_cycles=extra;++m.hotspot_matches;
            }
        }
    }
    ctx->previous_pc=pc;
    ctx->previous_instruction=raw;
    ctx->previous_was_branch=(metadata&GDL_METADATA_BRANCH)!=0;
    if(m.trace)m.trace_step(pc,raw);
    if constexpr(!IdleLoop)arm_quiet_instruction_hooks(m,ctx);
}

class AcceptedCountLoop {
    static constexpr uint32_t canonical=0x80010fa0u;
    static constexpr uint32_t words[]={0x00000000u,0x00621823u,0x0064082bu,0x5420fffcu,0x40034800u};
    gdl::Machine &m;
    recomp_context *ctx;
    uint32_t base=0;
    uint64_t quiet_left=0,accept_left=0,quiet_elapsed=0,quiet_instructions=0;

    void flush_quiet_cycles() {
        if(!quiet_elapsed)return;
        const uint64_t elapsed=quiet_elapsed;quiet_elapsed=0;
        m.idle_runner_instructions+=quiet_instructions;quiet_instructions=0;
        advance_retired_cycles(m,ctx,elapsed);
    }

    uint64_t count_half_cycles() const {
        const uint64_t unmaterialized=m.cp0_clock_deferred?ctx->cycles-m.cp0_materialized_cycles:0;
        return ctx->count_remainder+unmaterialized+quiet_elapsed;
    }

    bool refresh(unsigned index) {
        quiet_left=0;accept_left=0;
        if(!m.options.idle_fast_forward||!m.options.idle_loop_runner||!m.executing||!m.game_loaded||
           m.trace||(m.pc_hook&&!m.pc_hook_dispatch_only)||!m.options.mame_interpreter_costs||m.options.diagnostic_clock||
           m.options.mame_drc_hotspots||m.pending_hotspot_cycles||ctx->pending_cycles!=1||
           ctx->bus_remainder>=m.bus_divisor||ctx->count_remainder>=2)return false;
        base=canonical+ctx->pc_bias;
        if((base&~0x20000000u)!=canonical||ctx->pc!=base+4*index||
           ctx->previous_pc!=ctx->pc||ctx->previous_instruction!=words[index]||
           bool(ctx->in_delay_slot)!=(index==4)||!idle_code_matches(m,base,words))return false;
        if(enabled_irq_pending(ctx)||ctx->instructions>=m.budget_limit||ctx->cycles==UINT64_MAX)return true;
        accept_left=m.budget_limit-ctx->instructions;
        if(m.host_poll){
            if(ctx->instructions>=m.next_host_poll)return true;
            accept_left=std::min(accept_left,m.next_host_poll-ctx->instructions);
        }
        uint64_t maximum=std::min<uint64_t>(65536,UINT64_MAX-ctx->cycles);
        if(m.cycle_limit){
            if(ctx->cycles>=m.cycle_limit)return true;
            maximum=std::min(maximum,m.cycle_limit-ctx->cycles-1);
        }
        if(ctx->compare_scheduled){
            if(ctx->cycles>=ctx->compare_deadline)return true;
            maximum=std::min(maximum,ctx->compare_deadline-ctx->cycles-1);
        }
        if(!maximum)return true;
        const uint64_t quiet=std::min<uint64_t>(synchronized_quiet_bus_ticks(m,ctx),ticks_cap(m,maximum));
        quiet_left=std::min(maximum,cycles_within_ticks(m,quiet,ctx->bus_remainder));
        return true;
    }

    template<unsigned Index>
    bool next() {
        if(quiet_left&&accept_left){
            --quiet_left;--accept_left;++quiet_elapsed;++quiet_instructions;
            ctx->in_delay_slot=Index==4;
            if constexpr(Index==4)ctx->branch_pc=base+12;
            ctx->pc=base+4*Index;
            ctx->r0=0;++ctx->instructions;ctx->pending_cycles=1;
            ctx->previous_pc=ctx->pc;ctx->previous_instruction=words[Index];
            ctx->previous_was_branch=Index==3;
            return true;
        }
        flush_quiet_cycles();
        step_predecoded<false>(ctx,canonical+ctx->pc_bias+4*Index,words[Index],GDL_INSTRUCTION_METADATA(words[Index]));
        return refresh(Index);
    }

    uint32_t read_count() {
        if(quiet_left){
            // MFC0's extra read cycle is distinct from its still-pending
            // retirement. Sample after that cycle, including the local prefix.
            --quiet_left;++quiet_elapsed;
            return uint32_t(uint32_t(ctx->cp0[9])+count_half_cycles()/2);
        }
        flush_quiet_cycles();
        // The ordinary read applies the exact remaining-slice clamp and lets
        // callbacks observe the delay instruction before v1 receives Count.
        const uint32_t value=uint32_t(gdl_cp0_read(ctx,9,0));
        refresh(4);
        return value;
    }

    void batch_whole_iterations() {
        uint64_t iterations=std::min(quiet_left/6,accept_left/5);
        if(!iterations)return;
        const uint64_t first=uint64_t(int64_t(int32_t(uint32_t(ctx->r3)-uint32_t(ctx->r2))));
        if(first>=ctx->r4)return;
        const uint64_t half=count_half_cycles();
        const uint32_t count=uint32_t(uint32_t(ctx->cp0[9])+half/2);
        const unsigned phase=unsigned(half&1);
        if(iterations>1){
            // SUBU sign-extends before the unsigned 64-bit SLTU. Its accepted
            // unsigned32 values form [0,threshold). Leave the first crossing,
            // including any wrap that jumps over it, to the scalar sequence.
            const uint32_t threshold=ctx->r4<UINT64_C(0x80000000)?uint32_t(ctx->r4):
                ctx->r4<=UINT64_C(0xffffffff80000000)?0x80000000u:uint32_t(ctx->r4);
            const uint32_t next=uint32_t(count-uint32_t(ctx->r2)+(phase?3u:2u));
            const uint64_t following=next<threshold?(uint64_t(threshold-1-next)/3+1):0;
            iterations=std::min(iterations,following+1);
        }
        const uint64_t cycles=iterations*6,instructions=iterations*5;
        quiet_left-=cycles;accept_left-=instructions;
        quiet_elapsed+=cycles;quiet_instructions+=instructions;ctx->instructions+=instructions;
        ctx->r0=0;ctx->r1=1;
        ctx->r3=uint64_t(int64_t(int32_t(uint32_t(count+iterations*3-(phase?0:1)))));
        ctx->branch_pc=base+12;
        // The next NOP is accepted, with the original pending retirement and
        // PC metadata. BNEL's not-taken iteration is never included here.
    }

public:
    AcceptedCountLoop(gdl::Machine &machine_,recomp_context *context):m(machine_),ctx(context) {}
    bool run() {
        if(!refresh(0))return false;
        ++m.idle_runner_entries;
        for(;;){
            batch_whole_iterations();
            next<1>();ctx->r3=uint64_t(int64_t(int32_t(uint32_t(ctx->r3)-uint32_t(ctx->r2))));
            next<2>();ctx->r1=ctx->r3<ctx->r4;
            next<3>();const bool taken=ctx->r1!=0;
            if(!taken){
                // Branch likely annuls MFC0 on exit. Leave BNEL pending for
                // the generated fallthrough at 0x80010fb4, with no delay slot.
                flush_quiet_cycles();
                return true;
            }
            ctx->in_delay_slot=1;ctx->branch_pc=canonical+ctx->pc_bias+12;
            next<4>();ctx->r3=uint64_t(int64_t(int32_t(read_count())));
            ctx->in_delay_slot=0;
            if(!next<0>())return false;
        }
    }
};

template<bool Tick,bool Change=false>
class AcceptedIdleLoop {
    // Change is the original three-instruction wait for the interrupt-driven
    // frame tick to differ from s0. It has no stores or synthetic timing.
    static_assert(!(Tick&&Change));
    static constexpr uint32_t canonical=Change?0x800136d0u:Tick?0x800158ecu:0x800158b8u;
    static constexpr unsigned length=Change?3:Tick?7:4;
    static constexpr uint32_t words[7]=
        {Change?0x8c62cc94u:Tick?0x3c0c8022u:0x8cc3cc40u,
         Change?0x1202fffeu:Tick?0x8d82cc94u:0x8c82cc80u,
         Change?0x00000000u:Tick?0x00441023u:0x1462fffdu,
         Tick?0xaca2cc98u:0x3c02a420u,0x0043102au,0x1440fffau,0x00000000u};
    static constexpr uint32_t flag_words[4]={0x8cc3cc40u,0x8c82cc80u,0x1462fffdu,0x3c02a420u};
    static constexpr uint32_t change_words[3]={0x8c62cc94u,0x1202fffeu,0x00000000u};
    gdl::Machine &m;
    recomp_context *ctx;
    uint32_t base=0;
    uint64_t quiet_left=0,quiet_elapsed=0;
    bool proved=false;

    void flush_quiet_cycles() {
        if(!quiet_elapsed)return;
        const uint64_t elapsed=quiet_elapsed;quiet_elapsed=0;
        m.idle_runner_instructions+=elapsed;
        advance_retired_cycles(m,ctx,elapsed);
    }

    bool refresh(unsigned index) {
        quiet_left=0;proved=false;
        if(!m.options.idle_fast_forward||!m.options.idle_loop_runner||!m.executing||!m.game_loaded||
           m.trace||(m.pc_hook&&!m.pc_hook_dispatch_only)||!m.options.mame_interpreter_costs||m.options.diagnostic_clock||
           m.options.mame_drc_hotspots||m.pending_hotspot_cycles||ctx->pending_cycles!=1||ctx->bus_remainder>=m.bus_divisor)
            return false;
        base=canonical+ctx->pc_bias;
        if((base&~0x20000000u)!=canonical||ctx->pc!=base+index*4||
           ctx->previous_pc!=ctx->pc||ctx->previous_instruction!=words[index]||
           bool(ctx->in_delay_slot)!=(index==length-1))return false;
        if constexpr(Change){if(!idle_code_matches(m,base,change_words))return false;}
        else if constexpr(Tick){if(!idle_code_matches(m,base,words))return false;}
        else if(!idle_code_matches(m,base,flag_words))return false;
        uint32_t first,second;
        if constexpr(Change){
            if(!direct_ram_address<4>(m,uint32_t(ctx->r3-0x336cu),first)||first!=0x21cc94u)return false;
        }else if constexpr(Tick){
            if(!direct_ram_address<4>(m,0x8021cc94u,first)||
               !direct_ram_address<4>(m,uint32_t(ctx->r5-0x3368u),second)||second!=0x21cc98u)return false;
            // An event after LUI may have changed t4 before the current LW.
            if(index==1&&(!direct_ram_address<4>(m,uint32_t(ctx->r12-0x336cu),first)||first!=0x21cc94u))return false;
        }else{
            if(!direct_ram_address<4>(m,uint32_t(ctx->r6-0x33c0u),first)||first!=0x21cc40u||
               !direct_ram_address<4>(m,uint32_t(ctx->r4-0x3380u),second)||second!=0x21cc80u)return false;
        }
        proved=true;
        // A delay slot can be accepted with an enabled interrupt pending. Its
        // following instruction must still take the interrupt on the ordinary
        // path. A host poll may also have changed the board line after the
        // current hook's IRQ check, so inspect the cached hardware lines too.
        if(enabled_irq_pending(ctx))return true;
        if(ctx->instructions>=m.budget_limit||ctx->cycles==UINT64_MAX)return true;
        uint64_t maximum=std::min<uint64_t>(65536,m.budget_limit-ctx->instructions);
        maximum=std::min(maximum,UINT64_MAX-ctx->cycles);
        if(m.host_poll){
            if(ctx->instructions>=m.next_host_poll)return true;
            maximum=std::min(maximum,m.next_host_poll-ctx->instructions);
        }
        if(m.cycle_limit){
            if(ctx->cycles>=m.cycle_limit)return true;
            maximum=std::min(maximum,m.cycle_limit-ctx->cycles-1);
        }
        if(ctx->compare_scheduled){
            if(ctx->cycles>=ctx->compare_deadline)return true;
            maximum=std::min(maximum,ctx->compare_deadline-ctx->cycles-1);
        }
        if(!maximum)return true;
        const uint64_t quiet=std::min<uint64_t>(synchronized_quiet_bus_ticks(m,ctx),ticks_cap(m,maximum));
        quiet_left=std::min(maximum,cycles_within_ticks(m,quiet,ctx->bus_remainder));
        return true;
    }

    template<unsigned Index>
    bool next() {
        if(quiet_left){
            // No callback, DMA, interrupt, stop or host poll can occur before
            // this acceptance. Retire locally and publish the accumulated bus
            // time before returning to any path that can observe the machine.
            --quiet_left;++quiet_elapsed;
            ctx->pending_cycles=0;
            ctx->in_delay_slot=Index==length-1;
            if constexpr(Index==length-1)ctx->branch_pc=base+4*(length-2);
            ctx->pc=base+4*Index;
            ctx->r0=0;++ctx->instructions;ctx->pending_cycles=1;
            ctx->previous_pc=ctx->pc;ctx->previous_instruction=words[Index];
            ctx->previous_was_branch=Index==length-2;
            return true;
        }
        flush_quiet_cycles();
        step_predecoded<false>(ctx,canonical+ctx->pc_bias+4*Index,words[Index],GDL_INSTRUCTION_METADATA(words[Index]));
        // A scalar retirement may have invoked arbitrary board callbacks or a
        // host poll. Recheck code, operands and policy before caching a new
        // quiet interval. A mismatch is never diagnosed ahead of its fetch.
        return refresh(Index);
    }

    uint32_t load(uint32_t address,uint32_t physical) {
        return proved?read_ram_word<uint32_t>(m.ram.data()+physical):gdl_load32(ctx,m.ram.data(),address);
    }

    void batch_whole_iterations() {
        if(quiet_left<length)return;
        uint32_t elapsed=0;uint64_t flag_value=0;
        if constexpr(Change){
            flag_value=uint64_t(int64_t(int32_t(read_ram_word<uint32_t>(m.ram.data()+0x21cc94u))));
            if(ctx->r16!=flag_value)return;
        }else if constexpr(Tick){
            elapsed=read_ram_word<uint32_t>(m.ram.data()+0x21cc94u)-uint32_t(ctx->r4);
            if(int64_t(int32_t(elapsed))>=int64_t(ctx->r3))return;
        }else{
            const uint32_t first=read_ram_word<uint32_t>(m.ram.data()+0x21cc40u);
            if(first==read_ram_word<uint32_t>(m.ram.data()+0x21cc80u))return;
            flag_value=uint64_t(int64_t(int32_t(first)));
        }
        // Starting at an accepted first word, complete invariant iterations
        // and accept the next first word. All operand/code proofs and the
        // exclusive event/stop allowance remain valid throughout this span.
        const uint64_t retired=(quiet_left/length)*length;
        quiet_left-=retired;quiet_elapsed+=retired;ctx->instructions+=retired;
        if constexpr(Change){
            ctx->r2=flag_value;
        }else if constexpr(Tick){
            if(ctx->llbit&&(ctx->ll_address>>5)==(0x21cc98u>>5))ctx->llbit=0;
            std::memcpy(m.ram.data()+0x21cc98u,&elapsed,sizeof(elapsed));
            ctx->r12=UINT64_C(0xffffffff80220000);ctx->r2=1;
        }else{ctx->r3=flag_value;ctx->r2=UINT64_C(0xffffffffa4200000);}
        ctx->r0=0;ctx->branch_pc=base+4*(length-2);
        // PC, previous word, delay state and pending1 already describe the
        // accepted first instruction, whose effect is still performed below.
    }

public:
    AcceptedIdleLoop(gdl::Machine &machine_,recomp_context *context):m(machine_),ctx(context) {}
    bool run() {
        if(!refresh(0))return false;
        ++m.idle_runner_entries;
        for(;;){
            batch_whole_iterations();
            bool taken;
            if constexpr(Change){
                ctx->r2=uint64_t(int64_t(int32_t(load(uint32_t(ctx->r3-0x336cu),0x21cc94u))));
                next<1>();taken=ctx->r16==ctx->r2;
                ctx->in_delay_slot=1;ctx->branch_pc=canonical+ctx->pc_bias+4;
                next<2>();
            }else if constexpr(Tick){
                ctx->r12=UINT64_C(0xffffffff80220000);
                next<1>();
                ctx->r2=uint64_t(int64_t(int32_t(load(uint32_t(ctx->r12-0x336cu),0x21cc94u))));
                next<2>();
                ctx->r2=uint64_t(int64_t(int32_t(uint32_t(ctx->r2)-uint32_t(ctx->r4))));
                next<3>();
                if(proved){
                    if(ctx->llbit&&(ctx->ll_address>>5)==(0x21cc98u>>5))ctx->llbit=0;
                    const uint32_t value=uint32_t(ctx->r2);
                    std::memcpy(m.ram.data()+0x21cc98u,&value,sizeof(value));
                }else gdl_store32(ctx,m.ram.data(),uint32_t(ctx->r5-0x3368u),ctx->r2);
                next<4>();ctx->r2=int64_t(ctx->r2)<int64_t(ctx->r3);
                next<5>();taken=ctx->r2!=0;
                ctx->in_delay_slot=1;ctx->branch_pc=canonical+ctx->pc_bias+20;
                next<6>();
            }else{
                ctx->r3=uint64_t(int64_t(int32_t(load(uint32_t(ctx->r6-0x33c0u),0x21cc40u))));
                next<1>();
                ctx->r2=uint64_t(int64_t(int32_t(load(uint32_t(ctx->r4-0x3380u),0x21cc80u))));
                next<2>();taken=ctx->r3!=ctx->r2;
                ctx->in_delay_slot=1;ctx->branch_pc=canonical+ctx->pc_bias+8;
                next<3>();ctx->r2=UINT64_C(0xffffffffa4200000);
            }
            ctx->in_delay_slot=0;
            if(!taken){
                // The generated fallthrough hook must retire this final delay
                // instruction, with its original PC visible to any callback.
                flush_quiet_cycles();
                return true;
            }
            if(!next<0>())return false;
        }
    }
};
} // namespace

extern "C" {
uint8_t gdl_cheat_unlock_characters=0;
uint8_t gdl_code_characters=0;
uint8_t gdl_bestiary_active=0;
uint8_t gdl_enemy_contact=0;
}
static auto &g_cheat_turbo=gdl::cheats::turbo_latch; // simulation thread only
static gdl::enemy_contact::State g_enemy_contact_state; // simulation thread only
static int g_code_name_pending=-1;            // simulation thread: code character whose name the next TextDraw shows
namespace gdl::console { int code_name_pending(){return g_code_name_pending;} void set_code_name_pending(int k){g_code_name_pending=k;} }
// A player moved to another slot on the select screen (runtime/profile_play.h move_player): the per-slot host state
// of the select hooks goes with them (the Turbo twin latch, the code character the player is on).
static const bool g_slot_move_hooked=(gdl::profile_play::on_move=[](int from,int to){
    std::swap(g_cheat_turbo.twin[from],g_cheat_turbo.twin[to]);
    std::swap(g_cheat_turbo.held[from],g_cheat_turbo.held[to]);
    auto &code=gdl::code_characters::state().code;
    std::swap(code[size_t(from)],code[size_t(to)]);
},true);
// Code characters (runtime/code_characters.h). `clamp`: the cursor clamp (before the cheat's wrap); otherwise the
// Turbo tests (after the cheat's latch) and PlayerLoad's model load.
static void code_characters_name_step(gdl::Machine &m,recomp_context *ctx,uint32_t pc,uint32_t raw) {
    namespace C=gdl::code_characters;
    auto in_ram=[&](uint32_t a,uint32_t n){const size_t o=a&0x1FFFFFFFu;return o+n<=m.ram.size()?m.ram.data()+o:nullptr;};
    auto read32=[&](uint32_t a)->uint32_t{
        uint32_t v=0;if(const uint8_t *p=in_ram(a,4))std::memcpy(&v,p,4);return v;
    };
    if(raw==C::kJalDrawStringText&&C::same_site(pc,C::kStatsNameCall)) {
        // the select panel's class name: s0 = player, v0 = the record's character (also the line argument)
        g_code_name_pending=-1;
        const int p=int(uint32_t(ctx->r16));
        const int32_t ch=int32_t(uint32_t(ctx->r2));
        int k=-1;
        if(C::enabled(gdl_code_characters,p)) {
            std::array<int,C::kCount> b{};
            for(int i=0;i<C::kCount;++i)b[size_t(i)]=int32_t(read32(C::kPassportModels+uint32_t(i)*C::kModelStride+4u));
            k=C::name_code(C::state(),p,ch,b);
        }
        if(k<0)k=C::passport_code(p,ch,in_ram);
        if(k>=0)g_code_name_pending=k;
    }
    else if(raw==C::kLwRaStats&&C::same_site(pc,C::kStatsNameReturn))g_code_name_pending=-1;
    else if(raw==C::kJalTextDraw&&C::same_site(pc,C::kDrawStringTextDraw)&&g_code_name_pending>=0) {
        const int k=g_code_name_pending;
        g_code_name_pending=-1;
        char dir[17]={};
        if(const uint8_t *d=in_ram(C::kPassportModels+uint32_t(k)*C::kModelStride+0x10u,16))std::memcpy(dir,d,16);
        // widths as MBTextWidth measures them at scale 1 (glyph template width, the font's space for a blank glyph)
        const uint32_t font=read32(C::kFonts+C::kPanelFont*4u),glyphs=read32(font+4u);
        const int32_t count=int32_t(read32(font+8u)),space=int32_t(read32(C::kFontSpace+C::kPanelFont*4u));
        auto width=[&](const char *s){
            int w=0;
            for(;*s;++s){
                const int ch=uint8_t(*s);
                if(ch>=count)continue;
                const uint8_t *g=in_ram(glyphs+uint32_t(ch)*40u+0x0Cu,2);
                int16_t gw=0;if(g)std::memcpy(&gw,g,2);
                w+=gw?gw:(ch==0x20?space:0);
            }
            return w;
        };
        // the limit: the widest stock class name of message 4 (SORCERESS), which the panel was laid out for
        int limit=0;
        {
            const uint32_t msg=read32(C::kTextMessages)+C::kClassNameMessage*0x14u,offs=read32(C::kTextOffsets),text=read32(C::kTextData);
            const int32_t lines=int32_t(read32(msg)),first=int32_t(read32(msg+4u));
            for(int32_t i=0;i<lines&&i<16;++i){
                const uint8_t *s=in_ram(text+read32(offs+uint32_t(first+i)*4u),C::kTextPrintBufSize);
                if(!s)continue;
                char line[C::kTextPrintBufSize+1]={};
                std::memcpy(line,s,C::kTextPrintBufSize);
                limit=std::max(limit,width(line));
            }
        }
        const char *name=C::fit_hud_name(dir,width,limit>0?limit:INT32_MAX);
        uint8_t *buf=in_ram(C::kTextPrintBuf,C::kTextPrintBufSize);
        if(name&&buf){const size_t n=std::min<size_t>(std::strlen(name),C::kTextPrintBufSize-1);std::memcpy(buf,name,n);buf[n]=0;}
    }
}
static void code_characters_step(gdl::Machine &m,recomp_context *ctx,uint32_t pc,uint32_t raw,bool clamp) {
    namespace C=gdl::code_characters;
    auto read32=[&](uint32_t a)->uint32_t{
        const size_t o=a&0x1FFFFFFFu;uint32_t v=0;
        if(o+4<=m.ram.size())std::memcpy(&v,m.ram.data()+o,4);
        return v;
    };
    auto bases=[&]{
        std::array<int,C::kCount> b{};
        for(int k=0;k<C::kCount;++k)b[size_t(k)]=int32_t(read32(C::kPassportModels+uint32_t(k)*C::kModelStride+4u));
        return b;
    };
    auto &st=C::state();
    if(clamp) {
        if(raw!=C::kSltiV0S1Eight||!C::same_site(pc,C::kChoiceClamp))return;
        const int p=int(uint32_t(ctx->r19));                    // s3 = player index
        if(!C::enabled(gdl_code_characters,p))return;           // this player's switch is off: the arcade cursor
        const uint32_t latched=read32(uint32_t(ctx->r23));       // s7 = CS_SWITCHES_LATCHED + 4 * player
        bool *twin=gdl_cheat_unlock_characters?&g_cheat_turbo.twin[size_t(p)]:nullptr;
        ctx->r17=uint64_t(int64_t(C::step_choice(st,p,latched,int32_t(uint32_t(ctx->r17)),bases(),twin)));
        return;
    }
    if(raw==C::kLwV0Choice||raw==C::kSwV0Character) {
        const int p=int(uint32_t(ctx->r19));
        if(C::enabled(gdl_code_characters,p)&&(read32(C::kGameState)&0xF000u)!=0x8000u)
            C::companion_step(st,p,C::companion_choices[size_t(p)],pc,raw,ctx->r17,ctx->r5,ctx->r2);
    }
    else if(raw==C::kAndiV1Turbo&&C::same_site(pc,C::kTurboTestA)) {
        const int p=int(uint32_t(ctx->r19));                    // s3 = player index, s7 = its latched switches
        if(!C::enabled(gdl_code_characters,p))return;
        C::leave_vertical(st,p,read32(uint32_t(ctx->r23)));
        ctx->r3=C::turbo(st,p,ctx->r3);
    }
    else if(raw==C::kAndiV0Turbo&&C::same_site(pc,C::kTurboTestB))ctx->r2=C::turbo(st,int(uint32_t(ctx->r19)),ctx->r2);
    else if(raw==C::kLwA3RecD0&&C::same_site(pc,C::kPlayerLoadModel)) {
        const uint32_t rec=uint32_t(ctx->r18);                   // s2 = record, s6 = player index
        const int p=int(uint32_t(ctx->r22));
        if((read32(C::kGameState)&0xF000u)==0x8000u){st.reset();return;}   // attract demos keep the arcade's heroes
        if(!C::enabled(gdl_code_characters,p))return;
        const uint32_t entry=C::model_entry(st,p,int32_t(read32(rec+0x08u)),bases());
        const size_t o=(rec+0xD0u)&0x1FFFFFFFu;
        if(entry&&o+4<=m.ram.size())std::memcpy(m.ram.data()+o,&entry,4);
    }
    else if(raw==C::kJalSsSprintf&&C::same_site(pc,C::kHudBtmbkSprintf)) {
        const int p=int(uint32_t(ctx->r20));                     // s4 = player index, a2 = SS_COLOUR_NAMES[player]
        if(p<0||p>3)return;
        const uint32_t off=read32(C::kPlayers+uint32_t(p)*C::kPlayerStride+0xD0u)-(C::kPassportModels+0x10u);
        if(off%C::kModelStride||off/C::kModelStride>=uint32_t(C::kCount))return;
        const uint32_t model_slot=read32(C::kPassportModels+off);
        if(model_slot<4u&&int(model_slot)!=p)
            ctx->r6=uint64_t(int64_t(int32_t(read32(C::kColourNames+model_slot*4u))));
    }
}
// A refused translated block calls gdl_step_predecoded for every instruction.
// Filter ordinary play by exact PC. A low-12-bit match alone sent unrelated
// instructions to step_hooked on every page. Fold in page bits to separate
// the sites and ignore the cached/uncached alias bit in both the index and key.
static constexpr unsigned player_hook_index(uint32_t pc) { return (pc >> 2) & 1023u; }
static constexpr unsigned player_hook_slot(uint32_t pc) { return ((pc >> 2) ^ (pc >> 15)) & 1023u; }
static constexpr auto player_hook_sites=[] {
    namespace C=gdl::code_characters;
    namespace H=gdl::cheats;
    namespace P=gdl::profile_play;
    namespace G=gdl::console;
    namespace E=gdl::enemy_contact;
    struct Sites {
        std::array<uint32_t,1024> pc{};
        // Keep the original restart checks when camera hooks or diagnostics
        // force entry to step_hooked, including PCs sharing a page offset.
        std::array<bool,1024> before{};
    } sites;
    auto add=[&](uint32_t pc,bool before){
        auto &slot=sites.pc[player_hook_slot(pc)];
        const uint32_t key=pc|0x20000000u; // zero is reserved for empty slots
        if(slot&&slot!=key)throw "player_hook_slot collision: adjust the fold or table size";
        slot=key;
        if(before)sites.before[player_hook_index(pc)]=true;
    };
    for(uint32_t pc:{0x80019A74u,0x8006F820u})add(pc,false);   // step_hooked's analog movement
    for(uint32_t pc:{
        C::kChoiceClamp,C::kTurboTestA,C::kTurboTestB,C::kCompareChoice,C::kStoreCharacter,
        C::kPlayerLoadModel,C::kHudBtmbkSprintf,C::kStatsNameCall,C::kStatsNameReturn,C::kDrawStringTextDraw,
        H::kChoiceClamp,H::kTurboTestA,H::kTurboTestB,H::kSelectLevelReturnA,H::kSelectLevelReturnB,
        0x8001E9F0u,0x8001EBE4u,0x8001FEACu,0x800873BCu,0x800878F8u, // PassportMissing returns
        P::kNameEntry,P::kCodeEntry,P::kSoundName,P::kSoundCode,P::kSoundOk,P::kDrawName,P::kStatsName,
        P::kNameNumber,P::kCodeNumber,P::kJoinNumber,P::kSelectCountdown,P::kSelectPrint,
        P::kMapPrintA,P::kMapPrintB,P::kMapUpdate,
        G::kPlayerUpdate,G::kHelpTextTest,G::kHelpPauseStore,G::kBuyHealthReturn,G::kContinueReturn,
        0x8001E5D8u,0x800640F4u,0x80064194u,0x800642FCu,0x8006447Cu,0x800645C8u,0x800646C4u,
        0x800668C8u,0x8008C1A4u,0x8008D538u,0x80027220u,0x8008C2C0u,0x8008C738u,0x8008C754u,
        E::kCreatureRadiusMulPc,E::kCreatureInsideCmpPc,E::kCreatureStopBranchPc,
        E::kCreatureAfterStopPc,E::kCritterStopZeroPc,E::kCritterAfterStopPc,
        0x800312F0u,0x800352E0u,0x800340D4u,0x800323CCu,0x800324C4u, // gdl_step_predecoded's own (hook_restarts)
        0x800288D0u // splitscreen.cpp kFoeNear: run twice, it takes its own answer for the camera's
    })add(pc,true);
    return sites;
}();
// An interrupt taken at a hooked instruction restarts that instruction after the handler, and its hook with it: a
// purchase would be paid twice, a scaled radius scaled twice. Retire the previous instruction here, as step_predecoded
// is about to (same clocks, same device events), and leave the hooks to the restart when it will take an interrupt.
static bool hook_restarts(gdl::Machine &m,recomp_context *ctx,uint32_t pc) {
    if(m.quiet_hooks_armed&&ctx->pending_cycles-1<m.bus_quiet_cycles)return false; // proved: no interrupt here
    m.quiet_hooks_armed=false;
    finish_previous_instruction(ctx);
    update_irqs(ctx);
    return enabled_irq_pending(ctx)&&!(ctx->previous_was_branch&&pc==ctx->previous_pc+4);
}
// Tuning runs (runtime/bestiary/scripted_forms.h): put on the forms the script asked for.
static void scripted_forms_poll(gdl::Machine &m) {
    namespace B=gdl::bestiary;
    static std::array<int,4> worn{{-1,-1,-1,-1}};
    for(unsigned i=0;i<4;++i) {
        const int id=B::scripted.want[i];
        if(id==worn[i])continue;
        worn[i]=id;
        B::Body body;
        if(id>=0) {
            if(B::scripted.load)body=B::scripted.load(id);
            else {auto plain=std::make_shared<B::Model>();plain->id=id;body=std::move(plain);}
        }
        B::party.prepare(i,std::move(body));
    }
    B::party.poll(gdl::scene::GuestRam(m.ram.data()),false,B::scripted.seats);
    gdl_bestiary_active=B::party.any()||B::lab.on();
}
static void player_instruction_hooks(gdl::Machine &m,recomp_context *ctx,uint32_t pc,uint32_t raw) {
    if(__builtin_expect(gdl_bestiary_active!=0,0)) {
        namespace C=gdl::console;
        auto& party=gdl::bestiary::party;
        const C::Ram ram{m.ram.data(),m.ram.size()};
        const auto address=pc&~0x20000000u;
        if(address==C::kPlayerUpdate && raw==C::kPlayerUpdateFirst) {
            // Do not clobber ctx->r31 or double-tick Bestiary while console Save Now owns the PlayerUpdate return trampoline.
            if(!C::save_returning()) {
                auto call=party.update(ram,ctx->r31);
                const bool trace=gdl::bestiary::trace();
                if(trace) {
                    static std::array<unsigned,4> previous{};
                    for(unsigned i=0;i<4;++i) {
                        if(!party.current(i,true) && !party.current(i) && !(call.target && (call.a0==i || call.a0==C::record(i))))continue;
                        const unsigned p=C::record(i);
                        const unsigned action=ram.u32(p+0x228);
                        if(previous[i]==action && !call.target)continue;
                        previous[i]=action;
                        std::fprintf(stderr,"Bestiary P%u call=%08x hero=%u kind=%u action=%02x t=%.3f rage=%.1f hp=%.1f xyz=%.1f,%.1f,%.1f\n",
                            i+1,call.target,ram.u32(p+8),ram.u32(p+4),action,ram.f32(0x8021cf58),ram.f32(p+0x75c),
                            ram.f32(p+0x758),ram.f32(p+0x34),ram.f32(p+0x38),ram.f32(p+0x3c));
                    }
                }
                if(call.target) {
                    ctx->r4=uint64_t(int64_t(int32_t(call.a0)));
                    ctx->r5=uint64_t(int64_t(int32_t(call.a1)));
                    ctx->r31=uint64_t(int64_t(int32_t(pc)));
                    gdl_transfer(ctx,call.target);
                }
                gdl::bestiary::abilities.tick(ram);
                gdl::bestiary::lab.clock(double(ctx->cycles)/250000000.);
                gdl::bestiary::lab.frame(ram);
            }
        } else if(address==0x8008C1A4u && raw==0x27BDFF08u) {
            gdl::bestiary::abilities.shot(ram,uint32_t(ctx->r4),uint32_t(ctx->r29));
            gdl::bestiary::weapons.projectile(ram,uint32_t(ctx->r4),uint32_t(ctx->r29),ctx->r7);
            gdl::bestiary::lab.shot(ram,uint32_t(ctx->r4),uint32_t(ctx->r29));
        } else if((address==0x8008C2C0u && raw==0x8ec200fcu) ||
                  (address==0x8008C738u && raw==0xafbe0014u)) {
            gdl::bestiary::weapons.missile(ram,uint32_t(ctx->r22),uint32_t(ctx->r29),
                ctx->r30,address==0x8008C738u);
        } else if(address==0x8008C754u && raw==0x8FAB00A4u) {
            gdl::bestiary::weapons.launched(ram,uint32_t(ctx->r2));
        } else if(address==0x8008D538u && raw==0x27BDFFD8u && (ctx->r6==1 || ctx->r6==8)) {
            gdl::bestiary::abilities.hit(ram,uint32_t(ctx->r4),uint32_t(ctx->r5));
        } else if(address==0x80027220u && raw==0x27BDFF88u) {
            gdl::bestiary::abilities.damage(ram,uint32_t(ctx->r4),uint32_t(ctx->r6),ctx->r5);
            gdl::bestiary::lab.damage(ram,uint32_t(ctx->r4),uint32_t(ctx->r6),uint32_t(ctx->r5),uint32_t(ctx->r31));
        } else if(address==0x8001E5D8u && raw==0x27BDFFE0u) {
            party.unload(unsigned(ctx->r4),ram);
        } else if(raw==0x00021880u) {
            // Passport class store, load, play count and twin copy. At each
            // site v0 holds the player number and the class load just ran.
            if(address==0x800640F4u)party.passport(unsigned(ctx->r2),ctx->r6);
            if(address==0x80064194u || address==0x800642FCu || address==0x800645C8u)
                party.passport(unsigned(ctx->r2),ctx->r4);
        } else if(address==0x8006447Cu && raw==0x00023080u) {
            party.passport(unsigned(ctx->r2),ctx->r3); // PassportItemsAdd
        } else if(address==0x800646C4u && raw==0x0C018CB0u) {
            for(unsigned i=0;i<4;++i)if(uint32_t(ctx->r19)==C::record(i))
                party.passport(i,ctx->r5,true); // PassportPlayerSave, BE16 kind
        } else if(address==0x800668C8u && raw==0x8E6507BCu) {
            for(unsigned i=0;i<4;++i)if(uint32_t(ctx->r19)==C::record(i))
                party.passport(i,ctx->r2,true); // PassportNvStore, high-score and hero cards
        }
    }
    // Cheats "Code characters on the select screen" (runtime/code_characters.h): the cursor's clamp runs
    // before the cheat's twin wrap, which then sees a choice it leaves alone whenever the host handled the move.
    if(__builtin_expect(gdl_code_characters!=0,0))code_characters_step(m,ctx,pc,raw,true);
    // Cheats tab "Unlock all characters": the select screen's level-10 test sees
    // at least 10 (runtime/cheats.h). Off: no effect, the fast blocks run as before.
    if(__builtin_expect(gdl_cheat_unlock_characters!=0,0)) {
        ctx->r2=gdl::cheats::select_level(true,pc,raw,ctx->r2);
        if(raw==gdl::cheats::kAndiV1Turbo)ctx->r3=gdl::cheats::select_turbo(g_cheat_turbo,pc,raw,ctx->r22,ctx->r3);
        else if(raw==gdl::cheats::kAndiV0Turbo)ctx->r2=gdl::cheats::select_turbo(g_cheat_turbo,pc,raw,ctx->r22,ctx->r2);
        else if(raw==gdl::cheats::kSltiV0S1Eight)gdl::cheats::select_wrap(g_cheat_turbo,pc,raw,ctx->r22,ctx->r17);
    }
    if(__builtin_expect(gdl_code_characters!=0,0))code_characters_step(m,ctx,pc,raw,false);   // Turbo tests, after the cheat's latch
    // Select panel's character name: runs for both cursor-picked and passport-entered code characters.
    if(__builtin_expect(raw==gdl::code_characters::kJalDrawStringText||raw==gdl::code_characters::kLwRaStats||raw==gdl::code_characters::kJalTextDraw,0))
        code_characters_name_step(m,ctx,pc,raw);
    // Named heroes: entry fill, names, time limits (runtime/profile_play.h).
    if(__builtin_expect((gdl_profile_hooks|gdl_profile_no_timers)!=0,0))
        gdl::profile_play::step(ctx,{m.ram.data(),m.ram.size()},pc,raw);
    // Console play: save injection at PlayerUpdate's entry, gold-priced health, hidden help scrolls (runtime/console_play.h).
    if(__builtin_expect((gdl_console_save_armed|gdl_console_gold_health|gdl_console_hide_notifications)!=0,0)) {
        if(!gdl::bestiary::party.busy()||(pc&~0x20000000u)!=gdl::console::kPlayerUpdate)
            gdl::console::step(ctx,{m.ram.data(),m.ram.size()},pc,raw);
    }
    // Forgiving enemy/critter movement contact and tangential sliding (runtime/enemy_contact.h).
    if(__builtin_expect(gdl_enemy_contact!=0,0))
        gdl::enemy_contact::step(g_enemy_contact_state,ctx,m.ram.data(),m.ram.size(),pc,raw);
}
extern "C" {
void gdl_cheat_turbo_reset(void){g_cheat_turbo={};}
void gdl_enemy_contact_reset(void){g_enemy_contact_state.reset();}
void gdl_step(recomp_context *ctx,uint32_t pc,uint32_t raw) {
    gdl_step_predecoded(ctx,pc,raw,GDL_INSTRUCTION_METADATA(raw));
}
}
// The instructions something of ours is tied to (player_hook_sites), and every instruction
// while split screen or a companion's camera needs to see them all.
#if defined(__GNUC__) || defined(__clang__)
__attribute__((noinline))
#endif
static void step_hooked(recomp_context *ctx,uint32_t pc,uint32_t raw,uint32_t metadata) {
    auto &m=machine(ctx);
    if(m.refusal_stats&&m.quiet_state.fast_refusals!=m.refusals_seen) {
        // A refused block entry runs its hooked companion, whose first hook is
        // this one: the state is still what the admission test saw.
        m.refusals_seen=m.quiet_state.fast_refusals;
        const uint32_t status=uint32_t(ctx->cp0[12]);
        uint32_t physical;
        const bool changed=direct_ram_address<4>(m,pc,physical)&&read_ram_word<uint32_t>(m.ram.data()+physical)!=raw;
        const unsigned reason=!m.quiet_hooks_armed?0u:changed?2u:ctx->previous_was_branch?3u:ctx->llbit?4u:
            (status&0x18u)?5u:(!ctx->pending_cycles&&(status&7u)==1u&&(uint32_t(ctx->cp0[13])&status&0xff00u))?6u:1u;
        ++m.refusal_reasons[reason];
    }
    if(player_hook_sites.before[player_hook_index(pc)]) {
        if(hook_restarts(m,ctx,pc)) {step_predecoded<false>(ctx,pc,raw,metadata);return;} // takes the interrupt
        player_instruction_hooks(m,ctx,pc,raw);
    }
    // PlayerSegmentBlock saves its caller at sp+0x84. Only shrink the combined
    // radius for PlayerAction's push and block probes, never the effect probe.
    // Apply the same distance to the segment test and the push-out calculation.
    const uint32_t contact_pc=pc&~0x20000000u;
    // player_input_action uses s0 for the player, PlayerActionUpdate uses s2.
    const bool turbo_angle=contact_pc==0x800312F0u&&raw==0x3C014049u;
    const bool aim_result=contact_pc==0x800352E0u&&raw==0xC7AC0080u;
    if(turbo_angle||aim_result||(contact_pc==0x800340D4u&&raw==0x8E42087Cu)) {
        // Never read a local render camera to steer an online guest.
        const bool party=gdl::splitscreen::party();
        const unsigned mask=party ? gdl::fp::party_aim.mask :
            gdl::fp::active.load(std::memory_order_acquire)&gdl::fp::requested.load();
        const int p=gdl::fp::steering_player(uint32_t(turbo_angle?ctx->r16:ctx->r18),mask);
        if(p>=0&&
           m.ram.size()>=0x22c358&&read_ram_word<uint32_t>(m.ram.data()+0x21cc00)==0x400fu&&
           read_ram_word<uint32_t>(m.ram.data()+0x21cf04)==0&&read_ram_word<uint32_t>(m.ram.data()+0x22c34c)==3&&
           read_ram_word<uint32_t>(m.ram.data()+0x21ce70)!=2&&
           !(read_ram_word<uint16_t>(m.ram.data()+0x21e3f0+0x964*p+0x8fe)&gdl::fp::held_flags)) {
            const auto action=read_ram_word<uint32_t>(m.ram.data()+0x21e3f0+0x964*p+0x228);
            const bool steerable=action!=0x70 && action!=0x76; // preserve throws and carries
            if(aim_result){
                // PlayerTargetFront returned distance in f0 and direction at
                // sp+80. Keep boss, item and creature assistance intact.
                const auto sp=uint32_t(ctx->r29)&0x1fffffffu;
                if(steerable && sp+0x130<=m.ram.size()){
                    auto *frame=m.ram.data()+sp;
                    const bool assisted=read_ram_word<int32_t>(frame+0x128)>=0||
                        read_ram_word<uint32_t>(frame+0x12c)||read_ram_word<int32_t>(m.ram.data()+0x21d16c)>=0;
                    if(!assisted){
                        // The empty cone falls back to last tick's body yaw.
                        // Use this tick's forward vector, retaining the slope.
                        std::memcpy(frame+0x80,frame+0x70,4);
                        std::memcpy(frame+0x88,frame+0x78,4);
                    }
                }
            } else if(steerable && turbo_angle){
                // Replace only the relative angle in f1 after sub.s. The
                // guest still chooses the move, including its rage variant.
                float stick;
                std::memcpy(&stick,m.ram.data()+0x21d734+0x1c*p,sizeof stick);
                GDL_FPR_S(ctx,1)=gdl::fp::turbo_angle(stick);
            } else if(steerable){
                // Stationary attacks that step forward follow the aim.
                float camera, strength;
                std::memcpy(&camera,m.ram.data()+0x22c310,sizeof camera);
                std::memcpy(&strength,m.ram.data()+0x21d738+0x1c*p,sizeof strength);
                const float heading=party ? gdl::fp::party_aim.yaw[p] : gdl::fp::views[p].yaw.load();
                gdl::fp::steer(camera,heading,GDL_FPR_S(ctx,20),GDL_FPR_S(ctx,23),strength>0);
                // PlayerActionUpdate saved the previous body's facing in f27.
                // Target angles, attack events and the turn limiter all use it.
                GDL_FPR_S(ctx,27)=GDL_FPR_S(ctx,23);
                if(party){
                    static const bool trace=std::getenv("GDL_PARTY_TEST_AIM")!=nullptr;
                    static unsigned seen=0;
                    if(trace && !(seen&(1u<<p))){
                        seen|=1u<<p;
                        std::fprintf(stderr,"Party test: first-person steering P%d\n",p+1);
                    }
                }
            }
        }
    }
    if((contact_pc==0x800323CCu&&raw==0x27A70030u)||(contact_pc==0x800324C4u&&raw==0x46000841u)) {
        const uint32_t saved_ra=(uint32_t(ctx->r29)+0x84u)&0x7FFFFFu;
        if(saved_ra+4u<=m.ram.size()) {
            const auto caller=read_ram_word<uint32_t>(m.ram.data()+saved_ra)&~0x20000000u;
            if(caller==0x80034518u||caller==0x80034C70u)
                GDL_FPR_S(ctx,contact_pc==0x800323CCu?0:1)*=gdl::player_contact_scale;
        }
    }
    // Shared companion play uses camera hooks without enabling split presentation.
    if(__builtin_expect((gdl_splitscreen|gdl_companion_camera)!=0,0))gdl::splitscreen::pre(m.ram.data(),m.ram.size(),ctx,pc,raw);
    else if(__builtin_expect(gdl_companion_sight!=0,0))gdl::splitscreen::eye(m.ram.data(),m.ram.size(),ctx,pc,raw);
    if(!try_quiet_instruction_hook(m,ctx,pc,raw,metadata))
        step_predecoded<false>(ctx,pc,raw,metadata);
    if(__builtin_expect(gdl_splitscreen!=0,0))gdl::splitscreen::post(m.ram.data(),m.ram.size(),ctx,pc,raw);
    // InputDecodeMoves has completed all four records; preserve its combo and
    // button handling, replacing only live stick heading and strength.
    if(pc==0x80019a74u && raw==0x8fbf0030u) {
        gdl::splitscreen::latch_ai_players();
        gdl::apply_analog_movement(m.ram.data(),m.ram.size());
        if(__builtin_expect(gdl::bestiary::scripted.on.load(std::memory_order_relaxed),0))scripted_forms_poll(m);
        if(gdl_bestiary_active)gdl::bestiary::party.pace({m.ram.data(),m.ram.size()});
    }
    // PlayerActionAnimate entry: pace walk/run cycles to stick deflection.
    else if(pc==0x8006f820u && raw==0x27bdffa8u) {
        if(gdl_bestiary_active)
            gdl::bestiary::weapons.animate({m.ram.data(),m.ram.size()},uint32_t(ctx->r4));
        gdl::apply_analog_locomotion_anim(m.ram.data(),m.ram.size(),uint32_t(ctx->r4));
    }
}
extern "C" {
void gdl_step_predecoded(recomp_context *ctx,uint32_t pc,uint32_t raw,uint32_t metadata) {
    auto &m=machine(ctx);
    // One test for every feature that hooks instructions: nearly all have none.
    if(__builtin_expect(player_hook_sites.pc[player_hook_slot(pc)]==(pc|0x20000000u)||m.refusal_stats||
                        (gdl_splitscreen|gdl_companion_camera|gdl_companion_sight)!=0,0)) {step_hooked(ctx,pc,raw,metadata);return;}
    if(!try_quiet_instruction_hook(m,ctx,pc,raw,metadata))step_predecoded<false>(ctx,pc,raw,metadata);
}
void gdl_step_idle_loop(recomp_context *ctx,uint32_t pc,uint32_t raw,uint32_t metadata) {
    step_predecoded<true>(ctx,pc,raw,metadata);
}
int gdl_run_accepted_idle_loop(recomp_context *ctx,uint32_t pc) {
    auto &m=machine(ctx);
    if(ctx->pc!=pc)return 0;
    switch(pc&~0x20000000u){
        case 0x80010fa0u:return AcceptedCountLoop(m,ctx).run();
        case 0x800136d0u:return AcceptedIdleLoop<false,true>(m,ctx).run();
        case 0x800158b8u:return AcceptedIdleLoop<false>(m,ctx).run();
        case 0x800158ecu:return AcceptedIdleLoop<true>(m,ctx).run();
        default:return 0;
    }
}

int gdl_begin_accepted_arithmetic_prefix(recomp_context *ctx,uint32_t pc) {
    return accept_arithmetic_prefix(machine(ctx),ctx,pc);
}
int gdl_begin_accepted_arithmetic_fp_batch(recomp_context *ctx) {
    auto &m=machine(ctx);
    if(!m.options.native_arithmetic_fp_batch)return 0;
    const unsigned enabled=(ctx->fcr31>>7)&31u;
    if(enabled) {
        // For |input|=0 or 2^-30..2, the exact interval proof in
        // tests/arithmetic_fp_batch_range_proof.py covers every separately
        // rounded intermediate in all four rounding modes. Squared input is
        // 0 or 2^-60..4. Successive coefficient magnitudes grow by >19x, so
        // each add stays normal and dominated by its next coefficient;
        // nonzero products exceed 2^-111. The square is at most4;
        // the Horner intermediates and final product stay below2.
        // Only Inexact can occur. Other inputs retain precise per-op traps.
        const uint32_t magnitude=ctx->f12.u32l&0x7fffffffu;
        if((enabled&1u)||(magnitude!=0&&(magnitude<0x30800000u||magnitude>0x40000000u)))return 0;
    }
    // The enclosing prefix admission established full host exception masks,
    // clean x87 state, live code, and absence of any architectural observer.
    gdl_fp_begin(ctx);
    ++m.arithmetic_fp_batches;
    return 1;
}
void gdl_flush_accepted_arithmetic_fp_batch(recomp_context *ctx) {
    const auto flags=gdl::host_fp::capture();
    // The admitted first eight FP operations cannot take an enabled trap.
    // Their sticky flags commute. The following normal final MUL replaces
    // Cause and publishes its own flags, exactly as the original last op.
    ctx->fcr31|=flags.bits<<2;
    gdl::host_fp::clear(flags);
}
void gdl_commit_accepted_arithmetic_prefix(recomp_context *ctx,uint32_t pc) {
    // All original bodies completed. Leave the final MUL pending for JR.
    publish_arithmetic_prefix(machine(ctx),ctx,pc,arithmetic_prefix_length-1);
}

int gdl_begin_accepted_matrix_fp_span(recomp_context *ctx,uint32_t pc,unsigned span,gdl_matrix_fp_checkpoint *saved) {
    return accept_matrix_fp_span(machine(ctx),ctx,pc,span,saved);
}
int gdl_finish_accepted_matrix_fp_span(recomp_context *ctx,uint32_t pc,unsigned span,const gdl_matrix_fp_checkpoint *saved) {
    auto &m=machine(ctx);const auto flags=gdl::host_fp::capture();
    if(flags.bits&((ctx->fcr31>>7)&31u)) {
        // No instruction hook or guest observer has run since the checkpoint.
        // Restore every MXCSR bit, including DE raised after the earliest trap,
        // before the caller restores FPR words and executes the original body.
        ctx->fcr31=saved->fcsr;
#if GDL_NATIVE_X64_FP_ENVIRONMENT
        _mm_setcsr(saved->mxcsr);
#endif
        ++m.matrix_fp_replays;return 0;
    }
    ctx->fcr31|=flags.bits<<2;gdl::host_fp::clear(flags);
    publish_matrix_fp_last(m,ctx,pc,span);return 1;
}

namespace {
// Undo the part of a block prepayment that belongs to instructions after
// `pc`, so the device model sees exactly the per-instruction hook state.
inline void refund_fast_block(recomp_context *ctx,uint32_t pc,uint32_t raw,uint32_t refund,uint32_t back,int *bail) {
    auto &q=*ctx->quiet;++q.cold_accesses;
    if(!back)return;
    ctx->cycles-=refund;q.quiet+=refund;q.deferred-=refund;
    ctx->instructions-=back;q.fast_instructions-=back;
    ctx->pending_cycles=GDL_INSTRUCTION_COST(raw);
    ctx->pc=pc;ctx->previous_pc=pc;ctx->previous_instruction=raw;
    ctx->previous_was_branch=0;ctx->in_delay_slot=0;
    *bail=1;
}
}
uint64_t gdl_cold_load(recomp_context *c,uint8_t *,uint32_t a,unsigned width,uint32_t pc,uint32_t raw,uint32_t refund,uint32_t back,int *bail) {
    refund_fast_block(c,pc,raw,refund,back,bail);
    switch(width){
        case 1:return load_fixed<uint8_t>(c,a);
        case 2:return load_fixed<uint16_t>(c,a);
        case 4:return load_fixed<uint32_t>(c,a);
        default:return load_fixed<uint64_t>(c,a);
    }
}
void gdl_cold_store(recomp_context *c,uint8_t *,uint32_t a,unsigned width,uint64_t v,uint32_t pc,uint32_t raw,uint32_t refund,uint32_t back,int *bail) {
    refund_fast_block(c,pc,raw,refund,back,bail);
    switch(width){
        case 1:store_fixed<uint8_t>(c,a,v);break;
        case 2:store_fixed<uint16_t>(c,a,v);break;
        case 4:store_fixed<uint32_t>(c,a,v);break;
        default:store_fixed<uint64_t>(c,a,v);break;
    }
}
extern "C++" {
namespace {
// An aligned KSEG0/KSEG1 address in kernel mode (or EXL/ERL) that lies outside RAM: Machine::translate returns
// address&0x1fffffff for it without raising anything, direct_ram_address refuses it, and Machine::read/write go to
// the device. This is what nearly every cold access of a fast block is (the Voodoo command FIFO above all).
template<unsigned Width>
inline bool kernel_device_address(const gdl::Machine &m,uint32_t address,uint32_t &physical) {
    if((address&(0xc0000000u|(Width-1)))!=0x80000000u)return false;
    const uint32_t status=(uint32_t)m.ctx.cp0[12];
    if(!(status&(SR_EXL|SR_ERL))&&(status&0x18))return false;
    physical=address&0x1fffffffu;
    return (uint64_t)physical+Width>m.ram.size();
}
template<typename Word> [[gnu::noinline]] uint64_t cold_load_general(recomp_context *c,uint32_t a) {return load_fixed<Word>(c,a);}
template<typename Word> [[gnu::noinline]] void cold_store_general(recomp_context *c,uint32_t a,uint64_t v) {store_fixed<Word>(c,a,v);}
// The same operations as load_fixed/store_fixed, with the device case first and decided once. Every other case
// (RAM outside the inline window, TLB segments, user/supervisor mode, misalignment) takes the general path unchanged.
template<typename Word>
inline uint64_t cold_load(recomp_context *c,uint32_t a,uint64_t pc_raw,uint32_t refund,uint32_t back) {
    int bail;
    refund_fast_block(c,uint32_t(pc_raw)+c->pc_bias,uint32_t(pc_raw>>32),refund,back,&bail);
    auto &m=machine(c);uint32_t physical;
    if(kernel_device_address<sizeof(Word)>(m,a,physical)) [[likely]] {
        const Word value=Word(gdl::mmio_read(m,a,physical,sizeof(Word)));
        rearm_after_bus_access(m,c);
        return value;
    }
    return cold_load_general<Word>(c,a);
}
template<typename Word>
inline void cold_store(recomp_context *c,uint32_t a,uint64_t v,uint64_t pc_raw,uint32_t refund,uint32_t back) {
    int bail;
    refund_fast_block(c,uint32_t(pc_raw)+c->pc_bias,uint32_t(pc_raw>>32),refund,back,&bail);
    auto &m=machine(c);uint32_t physical;
    if(kernel_device_address<sizeof(Word)>(m,a,physical)) [[likely]] {
        if(m.ctx.llbit&&(physical>>5)==(m.ctx.ll_address>>5))m.ctx.llbit=0;
        gdl::mmio_write(m,a,physical,sizeof(Word),v);
        rearm_after_bus_access(m,c);
        return;
    }
    cold_store_general<Word>(c,a,v);
}
}
}
uint64_t gdl_cold_load_w1(recomp_context *c,uint8_t *,uint32_t a,uint64_t pc_raw,uint32_t refund,uint32_t back) {return cold_load<uint8_t>(c,a,pc_raw,refund,back);}
uint64_t gdl_cold_load_w2(recomp_context *c,uint8_t *,uint32_t a,uint64_t pc_raw,uint32_t refund,uint32_t back) {return cold_load<uint16_t>(c,a,pc_raw,refund,back);}
uint64_t gdl_cold_load_w4(recomp_context *c,uint8_t *,uint32_t a,uint64_t pc_raw,uint32_t refund,uint32_t back) {return cold_load<uint32_t>(c,a,pc_raw,refund,back);}
uint64_t gdl_cold_load_w8(recomp_context *c,uint8_t *,uint32_t a,uint64_t pc_raw,uint32_t refund,uint32_t back) {return cold_load<uint64_t>(c,a,pc_raw,refund,back);}
void gdl_cold_store_w1(recomp_context *c,uint8_t *,uint32_t a,uint64_t v,uint64_t pc_raw,uint32_t refund,uint32_t back) {cold_store<uint8_t>(c,a,v,pc_raw,refund,back);}
void gdl_cold_store_w2(recomp_context *c,uint8_t *,uint32_t a,uint64_t v,uint64_t pc_raw,uint32_t refund,uint32_t back) {cold_store<uint16_t>(c,a,v,pc_raw,refund,back);}
void gdl_cold_store_w4(recomp_context *c,uint8_t *,uint32_t a,uint64_t v,uint64_t pc_raw,uint32_t refund,uint32_t back) {cold_store<uint32_t>(c,a,v,pc_raw,refund,back);}
void gdl_cold_store_w8(recomp_context *c,uint8_t *,uint32_t a,uint64_t v,uint64_t pc_raw,uint32_t refund,uint32_t back) {cold_store<uint64_t>(c,a,v,pc_raw,refund,back);}
uint8_t gdl_load8(recomp_context *c,uint8_t *,uint64_t a) { return load_fixed<uint8_t>(c,a); }
uint16_t gdl_load16(recomp_context *c,uint8_t *,uint64_t a) { return load_fixed<uint16_t>(c,a); }
uint32_t gdl_load32(recomp_context *c,uint8_t *,uint64_t a) { return load_fixed<uint32_t>(c,a); }
uint64_t gdl_load64(recomp_context *c,uint8_t *,uint64_t a) { return load_fixed<uint64_t>(c,a); }
void gdl_store8(recomp_context *c,uint8_t *,uint64_t a,uint64_t v) { store_fixed<uint8_t>(c,a,v); }
void gdl_store16(recomp_context *c,uint8_t *,uint64_t a,uint64_t v) { store_fixed<uint16_t>(c,a,v); }
void gdl_store32(recomp_context *c,uint8_t *,uint64_t a,uint64_t v) { store_fixed<uint32_t>(c,a,v); }
void gdl_store64(recomp_context *c,uint8_t *,uint64_t a,uint64_t v) { store_fixed<uint64_t>(c,a,v); }
void gdl_swl(recomp_context *c,uint8_t *m,uint64_t a,uint64_t v) {gdl_do_swl(c,m,0,a,v);}
void gdl_swr(recomp_context *c,uint8_t *m,uint64_t a,uint64_t v) {gdl_do_swr(c,m,0,a,v);}
void gdl_sdl(recomp_context *c,uint8_t *m,uint64_t a,uint64_t v) {gdl_do_sdl(c,m,0,a,v);}
void gdl_sdr(recomp_context *c,uint8_t *m,uint64_t a,uint64_t v) {gdl_do_sdr(c,m,0,a,v);}
gpr gdl_ll32(recomp_context *c,uint8_t *m,uint64_t a) {
    gpr v=(gpr)(int64_t)(int32_t)gdl_load32(c,m,a); c->ll_address=machine(c).translate((uint32_t)a,4,false);
    c->cp0[17]=c->ll_address>>4; c->ll_size=4; c->llbit=1; return v;
}
gpr gdl_ll64(recomp_context *c,uint8_t *m,uint64_t a) {
    gpr v=gdl_load64(c,m,a); c->ll_address=machine(c).translate((uint32_t)a,8,false);
    c->cp0[17]=c->ll_address>>4; c->ll_size=8; c->llbit=1; return v;
}
gpr gdl_sc32(recomp_context *c,uint8_t *m,uint64_t a,uint64_t v) {
    uint32_t p=machine(c).translate((uint32_t)a,4,true);
    bool ok=c->llbit&&c->ll_address==p&&c->ll_size==4; c->llbit=0;
    if(ok) gdl_store32(c,m,a,v); return ok;
}
gpr gdl_sc64(recomp_context *c,uint8_t *m,uint64_t a,uint64_t v) {
    uint32_t p=machine(c).translate((uint32_t)a,8,true);
    bool ok=c->llbit&&c->ll_address==p&&c->ll_size==8; c->llbit=0;
    if(ok) gdl_store64(c,m,a,v); return ok;
}

uint64_t gdl_cp0_read(recomp_context *c,unsigned reg,unsigned sel) {
    if(sel||reg>=32) gdl_fail(c,"unsupported CP0 select/register",c->pc,reg);
    if(reg==7||reg==21||reg==22||reg==23||reg==24||reg==25||reg==31)
        gdl_fail(c,"reserved R5000 CP0 register read",c->pc,reg);
    auto &m=machine(c);
    if(reg==9&&m.quiet_hooks_armed&&m.bus_quiet_cycles&&m.cp0_clock_deferred&&m.bus_clock_deferred) {
        // Count read inside an armed quiet interval. Arming already proved
        // that the next bus_quiet_cycles CPU cycles contain no device event,
        // enabled interrupt, Compare expiry, host poll, stop or slice end, and
        // it requires the MAME interpreter cost profile. The read penalty
        // cycle is therefore an ordinary quiet retirement, and Count is the
        // lazily materialised register plus the cycles not yet folded into
        // it, exactly as AcceptedCountLoop::read_count samples it. Nothing is
        // published, so the credit and the armed state survive the read.
        c->cycles+=1;m.bus_quiet_cycles-=1;m.deferred_bus_cycles+=1;
        const uint64_t half=c->count_remainder+(c->cycles-m.cp0_materialized_cycles);
        const uint32_t value=uint32_t(uint32_t(c->cp0[9])+half/2);
        if(m.count_read_hook)return m.count_read_hook(m,value);
        return value;
    }
    m.materialize_cpu_clock();
    if(reg==9&&!m.cycle_source_active&&!m.options.diagnostic_clock&&!m.options.mame_interpreter_costs)
        gdl_fail(c,"CP0 Count requires an external cycle source; diagnostic clock is opt-in",c->pc,reg);
    if(m.options.mame_interpreter_costs&&(reg==9||reg==13)) {
        // mips3com.h defines both costs as 1. The nearby "250" comment is stale.
        // MAME clamps the read penalty to the remaining interpreter slice.
        if(!m.cycle_limit||c->cycles<m.cycle_limit)gdl_advance_cycles(c,1);
    }
    if(reg==13) update_irqs(c);
    if(reg==9&&m.count_read_hook)return m.count_read_hook(m,uint32_t(c->cp0[9]));
    return c->cp0[reg];
}
void gdl_cp0_write(recomp_context *c,unsigned reg,unsigned sel,uint64_t value) {
    machine(c).materialize_cpu_clock();
    if(sel||reg>=32) gdl_fail(c,"unsupported CP0 select/register",c->pc,reg);
    if(reg==7||reg==21||reg==22||reg==23||reg==24||reg==25||reg==31)
        gdl_fail(c,"reserved R5000 CP0 register write",c->pc,reg);
    if(reg==18&&(value&7))gdl_fail(c,"enabled CPU watchpoints are not yet implemented",c->pc,(uint32_t)value);
    machine(c).trace_event("cp0_write",c->pc,reg,value);
    switch(reg) {
        case 0:c->cp0[0]=value&0x8000003f;break;
        case 1:case 8:case 15:case 27:break; // Architectural read-only registers.
        case 5:c->cp0[5]=value&0x01ffe000;break;
        case 6:c->cp0[6]=value&63;c->cp0[1]=47;break;
        case 9:c->cp0[9]=(uint32_t)value;c->count_remainder=0;break;
        case 11:
            c->cp0[11]=(uint32_t)value;c->timer_irq=0;
            c->compare_deadline=c->cycles+(uint64_t)(uint32_t)((uint32_t)value-(uint32_t)c->cp0[9])*2;
            c->compare_scheduled=1;update_irqs(c);break;
        case 12:c->cp0[12]=(uint32_t)value;sync_status(c);break;
        case 13:c->cp0[13]=(c->cp0[13]&~UINT64_C(0x300))|(value&0x300);break;
        case 16:c->cp0[16]=(c->cp0[16]&~UINT64_C(7))|(value&7);break;
        default:c->cp0[reg]=value;break;
    }
}
void gdl_advance_cycles(recomp_context *c,uint64_t delta) {
    auto &m=machine(c); m.cycle_source_active=true;
    m.materialize_cpu_clock();
    c->cycles+=delta;
    const uint64_t ticks=(c->count_remainder+delta)/2;
    uint32_t old=(uint32_t)c->cp0[9], compare=(uint32_t)c->cp0[11];
    if(m.options.mame_interpreter_costs) {
        // MAME v0.289 arms a one-shot cycle deadline when Compare is written.
        // Its subsequent Count writes do not move that already armed deadline.
        // Equal Compare/Count therefore expires at the next scheduler handoff.
        if(c->compare_scheduled&&c->cycles>=c->compare_deadline) {c->timer_irq=1;c->compare_scheduled=0;}
    } else {
        uint64_t distance=(uint32_t)(compare-old); if(!distance) distance=UINT64_C(1)<<32;
        if(ticks>=distance) {c->timer_irq=1;c->compare_scheduled=0;}
    }
    advance_derived_cpu_registers(c,delta);
    m.cp0_materialized_cycles=c->cycles;
    advance_bus_cycles(m,c,delta);
}
void gdl_tlb(recomp_context *c,unsigned op,uint32_t pc) {
    machine(c).materialize_cpu_clock();
    unsigned index=(unsigned)c->cp0[0]&63;
    if(op==8) {
        c->cp0[0]=0x80000000;
        for(unsigned i=0;i<48;i++) {
            auto &e=c->tlb[i];uint32_t mask=e.page_mask|0x1fff;
            bool global=(e.entry_lo[0]&e.entry_lo[1]&1)!=0;
            if(((uint32_t)c->cp0[10]&~mask)==(e.entry_hi&~mask) && (global||((c->cp0[10]&0xff)==(e.entry_hi&0xff)))) {c->cp0[0]=i;break;}
        }
        return;
    }
    if(op==6) index=(unsigned)c->cp0[1]&63;
    if(index>=48) gdl_fail(c,"TLB index outside R5000 48-entry array",pc,index);
    auto &e=c->tlb[index];
    if(op==1) { c->cp0[5]=e.page_mask;c->cp0[10]=e.entry_hi;c->cp0[2]=e.entry_lo[0];c->cp0[3]=e.entry_lo[1]; }
    else if(op==2||op==6) {e.page_mask=(uint32_t)c->cp0[5];e.entry_hi=(uint32_t)c->cp0[10];e.entry_lo[0]=(uint32_t)c->cp0[2];e.entry_lo[1]=(uint32_t)c->cp0[3];}
    else gdl_fail(c,"unsupported TLB operation",pc,op);
}
void gdl_eret(uint8_t *,recomp_context *c,uint32_t) {
    // ERET changes interrupt masking without observing the clock itself.
    machine(c).quiet_hooks_armed=false;
    if(c->cp0[12]&SR_ERL) { c->pc=(uint32_t)c->cp0[30]; c->cp0[12]&=~UINT64_C(4); }
    else { c->pc=(uint32_t)c->cp0[14]; c->cp0[12]&=~UINT64_C(2); }
    if(auto &m=machine(c);m.fault_deadline&&uint32_t(c->pc-m.fault_epc)<=8) {
        m.fault_deadline=0;++m.faults_recovered; // the handler resumed the faulting code
    }
    c->llbit=0;c->previous_was_branch=0;c->in_delay_slot=0;sync_status(c);
}
void gdl_syscall(uint8_t *,recomp_context *c,uint32_t pc) { guest_exception(c,8,pc,0); }
void gdl_break(uint8_t *,recomp_context *c,uint32_t pc) { guest_exception(c,9,pc,0); }
void gdl_transfer(recomp_context *c,uint32_t target) {
    ++throw_counts[32];
    machine(c).trace_event("transfer",target,0,0);
    c->previous_was_branch=0; c->in_delay_slot=0; c->pc=target;
    throw GuestTransfer{target};
}
void gdl_trap(recomp_context *c,uint32_t pc,uint32_t) { guest_exception(c,13,pc,0); }
void gdl_cache(recomp_context *c,unsigned op,uint64_t a,uint32_t pc) {
    // Synchronous host memory has no dirty guest-cache copy. Self-modifying code is
    // rejected at the write boundary rather than executing stale compiled code.
    std::atomic_thread_fence(std::memory_order_seq_cst); machine(c).trace_event("cache",pc,(uint32_t)a,op);
}
void gdl_pref(recomp_context *,unsigned,uint64_t,uint32_t) { /* Architectural hint: no visible state. */ }
void gdl_sync(recomp_context *,uint32_t) { std::atomic_thread_fence(std::memory_order_seq_cst); }

uint32_t gdl_fcr_read(recomp_context *c,unsigned reg) {
    if(reg==0) return c->fcr0;
    if(reg==31) return (c->fcr31&~0xfe800000u)|fp_condition_bits(c);
    gdl_fail(c,"unsupported FCR register",c->pc,reg);
}
void gdl_fcr_write(recomp_context *c,unsigned reg,uint32_t value) {
    if(reg==0) return;
    if(reg!=31) gdl_fail(c,"unsupported FCR register",c->pc,reg);
    c->fcr31=value;
    c->fcc[0]=(value>>23)&1;for(unsigned i=1;i<8;i++) c->fcc[i]=(value>>(24+i))&1;
    const int modes[]={FE_TONEAREST,FE_TOWARDZERO,FE_UPWARD,FE_DOWNWARD};
    gdl::host_fp::set_rounding(modes[value&3]); // exact fesetround equivalent, without the CRT's generic path
    if(((value>>12)&((value>>7)&31)) || (value&(1u<<17))) guest_exception(c,15,c->pc,0);
}
void gdl_fp_begin(recomp_context *c) { c->fcr31&=~(0x3fu<<12);gdl::host_fp::clear(); }
void gdl_fp_end(recomp_context *c,uint32_t pc) {
    const auto flags=gdl::host_fp::capture();
    // Enabled guest traps must occur before sticky update and host-flag clear.
    fp_exception_flags(c,flags.bits,pc);
    gdl::host_fp::clear(flags);
}
void gdl_fp_raise(recomp_context *c,uint32_t causes,uint32_t pc) {
    fp_exception_flags(c,causes&31u,pc);
}
void gdl_fp_end_accepted_arithmetic_prefix(recomp_context *c,uint32_t pc) {
    const auto flags=gdl::host_fp::capture();
    if(flags.bits&((c->fcr31>>7)&31)) {
        // Only the existing FP end can fault inside this exact span. Publish
        // the current instruction's original acceptance and prior retirements
        // before Cause/EPC/BD/Random/Count/bus state becomes observable.
        const uint32_t base=GDL_PC(c,0x80116a7cu);
        publish_arithmetic_prefix(machine(c),c,base,(pc-base)/4);
    }
    // Keep Cause, enabled-trap, sticky-update and host-clear ordering identical.
    fp_exception_flags(c,flags.bits,pc);
    gdl::host_fp::clear(flags);
}
void gdl_fp_compare_s(recomp_context *c,float a,float b,unsigned condition,unsigned cc,uint32_t pc) {
    if(cc>=8||condition>=16) gdl_fail(c,"invalid FP compare encoding",pc,condition);
    uint32_t aa,bb;std::memcpy(&aa,&a,4);std::memcpy(&bb,&b,4);
    bool an=(aa&0x7fffffff)>0x7f800000,bn=(bb&0x7fffffff)>0x7f800000,un=an||bn;
    bool signaling=(an&&(aa&0x00400000))||(bn&&(bb&0x00400000)); // MIPS legacy NaN encoding.
    if(signaling||(un&&(condition&8))) feraiseexcept(FE_INVALID);
    fp_exception_flags(c,(signaling||(un&&(condition&8)))?16:0,pc);
    c->fcc[cc]=((condition&1)&&un)||(!un&&(((condition&2)&&a==b)||((condition&4)&&a<b)));
}
void gdl_fp_compare_d(recomp_context *c,double a,double b,unsigned condition,unsigned cc,uint32_t pc) {
    if(cc>=8||condition>=16) gdl_fail(c,"invalid FP compare encoding",pc,condition);
    uint64_t aa,bb;std::memcpy(&aa,&a,8);std::memcpy(&bb,&b,8);
    bool an=(aa&UINT64_C(0x7fffffffffffffff))>UINT64_C(0x7ff0000000000000);
    bool bn=(bb&UINT64_C(0x7fffffffffffffff))>UINT64_C(0x7ff0000000000000),un=an||bn;
    bool signaling=(an&&(aa&UINT64_C(0x0008000000000000)))||(bn&&(bb&UINT64_C(0x0008000000000000)));
    if(signaling||(un&&(condition&8))) feraiseexcept(FE_INVALID);
    fp_exception_flags(c,(signaling||(un&&(condition&8)))?16:0,pc);
    c->fcc[cc]=((condition&1)&&un)||(!un&&(((condition&2)&&a==b)||((condition&4)&&a<b)));
}
void gdl_check_fr(recomp_context *c,unsigned reg) {
    if(reg>=32 || (!c->mips3_float_mode && (reg&1))) gdl_fail(c,"invalid odd double FPR in FR=0",c->pc,reg);
}
float *gdl_fpr_s(recomp_context *c,unsigned reg) {
    if(reg>=32) gdl_fail(c,"invalid FPR",c->pc,reg);
    if(!c->mips3_float_mode && (reg&1)) return &c->fregs[reg-1].fh;
    return &c->fregs[reg].fl;
}
double *gdl_fpr_d(recomp_context *c,unsigned reg) {gdl_check_fr(c,reg);return &c->fregs[reg].d;}
uint32_t *gdl_fpr_u32(recomp_context *c,unsigned reg) {
    if(reg>=32) gdl_fail(c,"invalid FPR",c->pc,reg);
    if(!c->mips3_float_mode && (reg&1)) return &c->fregs[reg-1].u32h;
    return &c->fregs[reg].u32l;
}
uint64_t *gdl_fpr_u64(recomp_context *c,unsigned reg) {gdl_check_fr(c,reg);return &c->fregs[reg].u64;}
void cop0_status_write(recomp_context *c,gpr v) {gdl_cp0_write(c,12,0,v);}
gpr cop0_status_read(recomp_context *c) {return gdl_cp0_read(c,12,0);}
void switch_error(const char *func,uint32_t pc,uint32_t table) {gdl_fail(active_context,func,pc,table);}
void do_break(uint32_t pc) {gdl_break(nullptr,active_context,pc);}
recomp_func_t *get_function(int32_t pc) {
    const auto *f=machine(active_context).find_function((uint32_t)pc);
    if(!f) gdl_fail(active_context,"missing function lookup",(uint32_t)pc,(uint32_t)pc);
    return f->function;
}
void recomp_syscall_handler(uint8_t *m,recomp_context *c,int32_t pc) {gdl_syscall(m,c,(uint32_t)pc);}
void pause_self(uint8_t *) {gdl_fail(active_context,"guest pause has no registered event source",active_context?active_context->pc:0,0);}
}

#if defined(_WIN32) && defined(__x86_64__)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
// See FastTransfer. Frame 0 is this function, frame 1 its caller guest_exception (abandoned with no live
// object at that point); every later frame up to the armed gdl_dispatch frame must be handler-free.
TransferBlocker gdl_transfer_blockers[8];
extern "C" EXCEPTION_DISPOSITION __gxx_personality_seh0(PEXCEPTION_RECORD,void*,PCONTEXT,PDISPATCHER_CONTEXT);
namespace {
const auto cxx_personality=reinterpret_cast<PEXCEPTION_ROUTINE>(&__gxx_personality_seh0);
uint64_t read_uleb(const uint8_t *&p) {
    uint64_t value=0;unsigned shift=0;uint8_t byte;
    do{byte=*p++;if(shift<64)value|=uint64_t(byte&0x7f)<<shift;shift+=7;}while(byte&0x80);
    return value;
}
// A frame whose function has a C++ personality is still free of work for an unwind that passes through
// `offset` (return address - 1 - function start) when its call-site table (LLVM layout: LPStart omitted,
// uleb128 call sites) has an entry covering it with no landing pad. No entry would mean std::terminate
// for a real unwind; that and every other layout keep the ordinary throw.
bool no_landing_pad(const uint8_t *lsda,uint64_t offset) {
    if(!lsda||*lsda++!=0xff)return false;
    if(*lsda++!=0xff)read_uleb(lsda);   // TType encoding and base offset
    if(*lsda++!=0x01)return false;      // call-site encoding: uleb128
    const uint64_t length=read_uleb(lsda);
    const uint8_t *const end=lsda+length;
    while(lsda<end) {
        const uint64_t start=read_uleb(lsda),size=read_uleb(lsda),pad=read_uleb(lsda);read_uleb(lsda);
        if(offset<start)return false;  // entries are sorted; a gap is not covered
        if(offset<start+size)return pad==0;
    }
    return false;
}
}
// What the system unwinder reports for one return address is a fixed property of that address when its function
// keeps no frame register and has no chained unwind information: the distance from the stack pointer to the
// caller's (always the same number of pushes and the same allocation at that instruction), and whether an
// unwind passing through has work to do there. The walk below therefore remembers both per address and
// repeats the proof with one table probe and one stack read per frame; any address it has not seen, and any
// frame the rule does not cover, sends the whole walk back to the unwinder, which also fills the table.
// GDL_TRANSFER_WALK_CHECK=1 runs both walks every time and stops the process if they ever disagree.
namespace {
struct WalkEntry { DWORD64 rip; uint32_t delta, rva; uint8_t state; };   // state: 0 empty, 1 clean, 2 has unwind work, 3 not cacheable
// Power of two. A guest interrupt can arrive under any chain of recompiled functions, so the distinct return
// addresses run into the thousands, not "a few dozen": the earlier 1,024-slot table (filled to half) was full
// early in play and 61% of the proofs fell back to the system unwinder (2026-12-17, four-player Ice replay:
// 136,883 unwound against 87,950 cached). Allocated on first use, so only the simulation thread pays for it.
constexpr unsigned kWalkBits=15,kWalkSlots=1u<<kWalkBits;
thread_local WalkEntry *walk_table=nullptr;
thread_local unsigned walk_used=0;
inline WalkEntry *walk_find(DWORD64 rip) {
    if(!walk_table) [[unlikely]] {
        walk_table=static_cast<WalkEntry*>(std::calloc(kWalkSlots,sizeof(WalkEntry)));
        if(!walk_table)return nullptr;
    }
    for(unsigned i=unsigned((rip*0x9E3779B97F4A7C15ull)>>(64-kWalkBits)),n=0;n<kWalkSlots;++n,i=(i+1)&(kWalkSlots-1)) {
        WalkEntry &e=walk_table[i];
        if(e.rip==rip||!e.state)return &e;
    }
    return nullptr;
}
const std::pair<DWORD64,DWORD64> &dispatch_range() {
    static const auto dispatch=[]{
        DWORD64 base=0;
        const auto *f=RtlLookupFunctionEntry(reinterpret_cast<DWORD64>(&gdl_dispatch),&base,nullptr);
        return f?std::pair<DWORD64,DWORD64>{base+f->BeginAddress,base+f->EndAddress}:std::pair<DWORD64,DWORD64>{0,0};
    }();
    return dispatch;
}
void note_blocker(uint32_t rva,unsigned depth) {
    for(auto &b:gdl_transfer_blockers)if(!b.count||(b.rva==rva&&b.depth==depth)){b.rva=rva;b.depth=depth;++b.count;break;}
}
// The proof by the system unwinder (the reference). Fills the per-address table as it goes.
bool frames_clean_unwound(CONTEXT c,uintptr_t limit) noexcept {
    const auto &dispatch=dispatch_range();
    for(unsigned depth=0;depth<4096;++depth) {
        DWORD64 base=0;
        auto *f=RtlLookupFunctionEntry(c.Rip,&base,nullptr);
        if(!f)return false;
        void *data=nullptr;DWORD64 frame=0;
        const DWORD64 c_ip_before=c.Rip,rsp_before=c.Rsp;
        const auto handler=RtlVirtualUnwind(UNW_FLAG_EHANDLER|UNW_FLAG_UHANDLER,base,c.Rip,f,&c,&data,&frame,nullptr);
        const bool work=handler&&!(handler==cxx_personality&&no_landing_pad(static_cast<const uint8_t*>(data),c_ip_before-1-(base+f->BeginAddress)));
        if(walk_used<kWalkSlots/2)if(WalkEntry *e=walk_find(c_ip_before);e&&!e->state) {
            // UNWIND_INFO: byte 0 = version | flags << 3, byte 3 = frame register | frame offset << 4.
            const auto *info=reinterpret_cast<const uint8_t*>(base+(f->UnwindData&~DWORD(1)));
            const bool fixed=!(f->UnwindData&1)&&(info[0]&7)<=2&&!((info[0]>>3)&UNW_FLAG_CHAININFO)&&!(info[3]&15)&&
                             c.Rsp>rsp_before&&c.Rsp-rsp_before<(1u<<30);
            e->rip=c_ip_before;e->delta=uint32_t(c.Rsp-rsp_before);e->rva=uint32_t(f->BeginAddress);
            e->state=!fixed?3:work?2:1;++walk_used;
        }
        if(work&&depth>=2){note_blocker(uint32_t(f->BeginAddress),depth);return false;}
        if(c.Rip>=dispatch.first&&c.Rip<dispatch.second)return c.Rsp<limit;
        if(c.Rsp>=limit||!c.Rip)return false;
    }
    return false;
}
// The same proof from the table: 1 clean, 0 not clean, -1 not answerable (an address not seen, or not cacheable).
int frames_clean_cached(DWORD64 rip,DWORD64 rsp,uintptr_t limit,bool record) noexcept {
    const auto &dispatch=dispatch_range();
    for(unsigned depth=0;depth<4096;++depth) {
        const WalkEntry *e=walk_find(rip);
        if(!e||e->state==0||e->state==3)return -1;
        if(e->state==2&&depth>=2){if(record)note_blocker(e->rva,depth);return 0;}
        rsp+=e->delta;
        if(rsp>limit)return 0;                                   // the return address would lie beyond the dispatcher
        rip=*reinterpret_cast<const DWORD64*>(rsp-8);
        if(rip>=dispatch.first&&rip<dispatch.second)return rsp<limit;
        if(rsp>=limit||!rip)return 0;
    }
    return 0;
}
const bool walk_check=[]{const char *v=std::getenv("GDL_TRANSFER_WALK_CHECK");return v&&*v=='1';}();
}
__attribute__((noinline)) bool gdl_transfer_frames_clean(uintptr_t limit) noexcept {
    if(!dispatch_range().first)return false;
    CONTEXT c;RtlCaptureContext(&c);
    if(walk_check) [[unlikely]] {
        const int cached=frames_clean_cached(c.Rip,c.Rsp,limit,false);
        const bool unwound=frames_clean_unwound(c,limit);
        if(cached>=0&&bool(cached)!=unwound) {
            std::fprintf(stderr,"GDL_TRANSFER_WALK_CHECK: cached proof %d, unwinder %d\n",cached,int(unwound));
            std::abort();
        }
        ++transfer_walk_counts[cached>=0?0:1];
        return unwound;
    }
    if(const int cached=frames_clean_cached(c.Rip,c.Rsp,limit,true);cached>=0){++transfer_walk_counts[0];return cached!=0;}
    ++transfer_walk_counts[1];
    return frames_clean_unwound(c,limit);
}
#endif
#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <vector>
namespace gdl {
// The simulation thread decides the game speed and never waits, so on a hybrid CPU (Intel 12th gen and later: P- and
// E-cores) it must run on a performance core. Windows normally places an above-normal, high-QoS thread there, but a
// hidden or covered window, or a burst of normal-priority render and driver threads, can leave it on an efficiency core
// for whole scheduler quanta (an E-core runs this code ~40% slower). This (1) opts the thread out of EcoQoS
// (ThreadPowerThrottling EXECUTION_SPEED off: always high QoS) and (2) selects the CPU sets of the highest efficiency
// class for it. A selected CPU set is a preference the scheduler honours while those cores exist, not a hard
// affinity. CPUs with one efficiency class (every non-hybrid CPU) are left alone. GDL_SIM_PCORES=0 turns (2) off.
// Resolved at run time: the toolchain's _WIN32_WINNT hides these Windows 10 functions, and Windows 7/8 lack them.
namespace cpu_sets {
using SetInformation=BOOL(WINAPI*)(HANDLE,int,LPVOID,DWORD);
using GetInformation=BOOL(WINAPI*)(void*,ULONG,PULONG,HANDLE,ULONG);
using SelectSets=BOOL(WINAPI*)(HANDLE,const ULONG*,ULONG);
inline FARPROC kernel32(const char *name){HMODULE k=GetModuleHandleW(L"kernel32.dll");return k?GetProcAddress(k,name):nullptr;}
inline void set_throttling(HANDLE thread,unsigned long control,unsigned long state) {
    struct {unsigned long version,control_mask,state_mask;} throttling{1u,control,state};
    if(auto f=reinterpret_cast<SetInformation>(reinterpret_cast<void*>(kernel32("SetThreadInformation"))))
        f(thread,3/*ThreadPowerThrottling*/,&throttling,sizeof throttling);
}
}
void prefer_performance_cores_for_current_thread() {
    cpu_sets::set_throttling(GetCurrentThread(),0x1u,0u);   // THREAD_POWER_THROTTLING_EXECUTION_SPEED off
    if(const char *v=std::getenv("GDL_SIM_PCORES");v&&*v=='0')return;
    const auto get=reinterpret_cast<cpu_sets::GetInformation>(reinterpret_cast<void*>(cpu_sets::kernel32("GetSystemCpuSetInformation")));
    const auto select=reinterpret_cast<cpu_sets::SelectSets>(reinterpret_cast<void*>(cpu_sets::kernel32("SetThreadSelectedCpuSets")));
    if(!get||!select)return;
    ULONG length=0;
    get(nullptr,0,&length,GetCurrentProcess(),0);
    if(!length)return;
    std::vector<uint8_t> buffer(length);
    if(!get(buffer.data(),length,&length,GetCurrentProcess(),0))return;
    BYTE lowest=0xff,highest=0;
    auto each=[&](auto &&visit){
        for(ULONG at=0;at+sizeof(DWORD)*2<=length;) {
            const auto *e=reinterpret_cast<const SYSTEM_CPU_SET_INFORMATION*>(buffer.data()+at);
            if(!e->Size)break;
            if(e->Type==CpuSetInformation)visit(e->CpuSet);
            at+=e->Size;
        }
    };
    each([&](const auto &s){lowest=std::min(lowest,s.EfficiencyClass);highest=std::max(highest,s.EfficiencyClass);});
    if(lowest>=highest)return;
    std::vector<ULONG> ids;
    each([&](const auto &s){if(s.EfficiencyClass==highest)ids.push_back(s.Id);});
    if(!ids.empty())select(GetCurrentThread(),ids.data(),ULONG(ids.size()));
}
// Undoes the above for a thread that becomes background work (main.cpp enter_background_preparation): the process
// EcoQoS and default core choice apply to it again.
void release_performance_cores(unsigned long thread_id) {
    if(HANDLE thread=OpenThread(THREAD_SET_INFORMATION|THREAD_SET_LIMITED_INFORMATION,FALSE,thread_id)) {
        cpu_sets::set_throttling(thread,0u,0u);   // the system decides again
        if(auto select=reinterpret_cast<cpu_sets::SelectSets>(reinterpret_cast<void*>(cpu_sets::kernel32("SetThreadSelectedCpuSets"))))select(thread,nullptr,0);
        CloseHandle(thread);
    }
}
}
#else
namespace gdl { void prefer_performance_cores_for_current_thread() {} void release_performance_cores(unsigned long) {} }
#endif
