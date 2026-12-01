// M0 pilot: run verified readable C (src/) in place of recompiled game functions,
// and record/compare game state at game-frame boundaries (lockstep tool).
// Built only into gdl_port_decomp.exe (CMake option GDL_DECOMP_LINK); the normal
// gdl_port.exe does not contain this file. See docs/decomp_link.md.
//
// Mechanism: Machine::pc_hook with pc_hook_dispatch_only. With a pc hook the
// runtime never arms its quiet interval, so every transfer between translated
// chunks (calls, returns, interrupts) comes back to gdl_dispatch, which asks the
// hook first. The hook replaces calls of linked functions by the C version,
// marks game-frame boundaries and counts interrupt deliveries.
//
// Environment (all optional):
//   GDL_DECOMP_LINK_SET=FILE      addresses (hex, one per line, '#' comments) to run as C
//   GDL_NATIVE_C=1                link every registered readable-C function and reject C->guest
//                                 fallback. Native services may call another C function or a
//                                 declared native provider, but never silently enter generated code.
//   GDL_DECOMP_HOOK=1             install the hook even with no link set (oracle recording)
//   GDL_LOCKSTEP_OUT=FILE         per-frame trace (binary, tools/lockstep/lockstep.py reads it)
//   GDL_LOCKSTEP_ALIGN=FILE       oracle trace: hold each frame start until the oracle's cycle (experiment B)
//   GDL_LOCKSTEP_DUMP=N[,M..]     write guest RAM at these frame boundaries (GDL_LOCKSTEP_DUMP_DIR)
//   GDL_LOCKSTEP_STOP_AFTER=N     stop the run at frame boundary N (after recording it)
//   GDL_DECOMP_PROFILE_SET=FILE   oracle: measure per-call cycle cost of these functions
//   GDL_DECOMP_PROFILE_OUT=FILE   ... written here (csv)
//   GDL_DECOMP_CHARGE=FILE        experiment A: charge each intercepted call the profile's mean cost
//   GDL_DECOMP_STATS=FILE         per-function intercept counts and wall time
//   GDL_LOCKSTEP_COUNT_OUT/_REPLAY=FILE  CP0 Count reads by (frame, caller ra) (diagnostic)
//   GDL_LOCKSTEP_TAP_OUT/_REPLAY=FILE    G_GAME_TIME at FrameTimeUpdate entry (diagnostic)
//   GDL_LOCKSTEP_DEAD_STACK_LO=HEX       lowest dead-stack address hashed as zero (default 807F6000)
// M0b (clock service, service-RAM mask, interface traces):
//   GDL_CLOCK_SITES=FILE          clock call sites: "LO HI CLASS STREAM [name]" (hex LO/HI = caller ra range,
//                                 CLASS R = game stream served from the trace, L = live, O = live + offset of
//                                 stream STREAM's last replayed read). Callers are identified by ra; a read
//                                 bridged from C (ra = sentinel) is identified by the running C function's address.
//   GDL_CLOCK_DEFAULT=R|L         class of call sites the file does not list (default L)
//   GDL_CLOCK_REC=FILE            oracle: record every class-R read (frame, stream, value)
//   GDL_CLOCK_REPLAY=FILE         hybrid: serve class-R reads from the oracle record, per (frame, stream) in order
//   GDL_CLOCK_CENSUS=FILE         csv of every Count read site: pc, caller, bridged, exl, reads, frames
//   GDL_LOCKSTEP_MASK=FILE        "LO HI [# why]" guest ranges hashed as zero (service-owned RAM); trace v2 header
//                                 carries the mask's checksum so oracle and hybrid must use the same file
//   GDL_LOCKSTEP_CHECK=FILE       oracle trace: compare page hashes live, dump RAM at the first differing frame
//   GDL_IFACE_SET=FILE            interface taps "ADDR name SPEC" (SPEC per argument: i int, p pointer, s string,
//                                 f f12, F f14, x skip); per frame count + hash of the arguments at each arrival
//   GDL_IFACE_OUT=FILE            per-frame interface records (tools/lockstep/lockstep.py iface)
//   GDL_IFACE_LOG=FILE GDL_IFACE_LOG_FRAMES=A-B   text log of every tapped call in frames A..B
//   GDL_EXACT_REC=FILE            oracle (with GDL_DECOMP_LINK_SET naming the hybrid's set, nothing linked here
//                                 because GDL_EXACT_REC turns linking off): absolute CPU cycle at every point
//                                 where the hybrid leaves C (entry of an intercepted call, start of each guest
//                                 call bridged from C, return)
//   GDL_LINK_FROM_FRAME=N         intercept linked functions only from frame boundary N on (boot and start-up stay guest code:
//                                 frame 0 is the OS/driver/disk bring-up, owned by services); set it identically for the
//                                 oracle recording (GDL_EXACT_REC) and the hybrid
//   GDL_BRIDGE_OUT=FILE           hybrid: write "owner callee" pairs: the outermost linked function running and the guest
//                                 address the C code bridged to (gdl_guest_call)
//   GDL_BRIDGE_IN=FILE            oracle (GDL_EXACT_REC): a call from the C tree to one of these addresses is a bridged
//                                 guest call (event B); every other call from the C tree is C to C (no event)
//   GDL_EXACT_REPLAY=FILE         hybrid: burn to those cycles, so every instruction outside C runs at the
//                                 oracle's cycle (interrupts, timer callbacks and Count reads land at the same
//                                 code points); C itself still costs nothing
#include "gdl_runtime.h"
#include "native_save_kernel.h"
#include "guest_interp.h"
#include "gdl_fp.h"
#include <thread>
#include <atomic>
#include <immintrin.h>
#include <setjmp.h>
#include <windows.h>
#include <chrono>
#include <cfenv>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <map>
#include <new>
#include <set>
#include <sstream>
#include <string>
#include <unordered_map>
#include <vector>

extern "C" {
#include "dv.h"
uint8_t *gdl_ram;
}

extern "C" void dev_observer(gdl::Machine &m, uint32_t phys, unsigned width, bool write);
namespace {

constexpr uint32_t kSentinel = 0x80000FF0u;      // bridged guest calls return here (never executed)
constexpr uint32_t kFrameFn = 0x800B3914u;       // GameMainLoop_helper_3914(1, 1): first call of every loop iteration
constexpr uint32_t kMainLoop = 0x80014B70u, kMainLoopSize = 3660u;
constexpr uint32_t kVector = 0x80000180u;
constexpr uint32_t kVblCount = 0x8021CC94u, kFieldsThisFrame = 0x8021CC98u;
constexpr uint32_t kRamBytes = 8u * 1024u * 1024u, kPage = 4096u, kPages = kRamBytes / kPage;

struct NestedReturn {};
// Nested-dispatch return without unwinding (see dispatch_nested).
struct NretSite { jmp_buf jb; uintptr_t frame; };
std::vector<NretSite *> g_nret_sites;
uint64_t g_nret_fast = 0, g_nret_slow = 0;
constexpr uintptr_t kNretMaxSpan = 0x10000;
[[noreturn]] __attribute__((noinline)) void nested_return() {
    volatile char here = 0;
    if (!g_nret_sites.empty()) {
        NretSite *site = g_nret_sites.back();
        const uintptr_t h = (uintptr_t)&here;
        if (site->frame > h && site->frame - h <= kNretMaxSpan) { ++g_nret_fast; longjmp(site->jb, 1); }
    }
    ++g_nret_slow;
    throw NestedReturn{};
}
struct TailStop { uint32_t pc, sp; };
std::vector<TailStop> g_tail_stops;

gdl::Machine *g_machine = nullptr;
extern std::set<void *> *g_big_blocks;

// ---- registered C functions (the harness thunks of tools/decomp_verify/tests) ----
std::unordered_map<uint32_t, dv_test *> g_tests;
std::vector<uint8_t> g_linked_bits;   // one bit per word of 0x80000000..0x80800000
std::unordered_map<uint32_t, dv_test *> g_linked;
inline bool is_linked(uint32_t cpc) {
    const uint32_t w = (cpc - 0x80000000u) >> 2;
    return w < (kRamBytes >> 2) && (g_linked_bits[w >> 3] >> (w & 7) & 1);
}
struct FnStats { uint64_t calls = 0, charged = 0; double host_ns = 0;
                 uint64_t saved_exits = 0, saved_changed = 0; uint32_t saved_mask = 0; };   // save-width set at run_c exit
std::unordered_map<uint32_t, FnStats> g_fnstats;
const char *g_current_fn = nullptr;
uint64_t g_mmio_reads = 0, g_mmio_writes = 0;
// host-time sampler (GDL_LINK_SAMPLE=1): phase 0 guest/hook, 1 C, 2 MMIO trap, 3 idle/poll burn, 4 boundary/alignment burn
volatile int g_phase = 0;
std::map<std::string, uint64_t> g_samples;
// ---- shadow Glide command FIFO window (r1_lockstep) ----
// Readable C writes Glide packets with GVAR at the FIFO pointer (GC +0x374) into the Voodoo2 command FIFO
// window (guest physical 0x08200000..0x083FFFFF). Trapping every store (MMIO through the RAM view) costs a
// vectored exception per word: 12.5 M per 1,330 frames. Instead the window is committed host memory and
// the words the C wrote between the pointer at its last synchronisation and the pointer now are written to
// the bus in address order at every point where the order could be observed: before a bridged guest call,
// a device access, an interrupt wait and at the return of the outermost C call. C runs in zero guest time,
// so the device sees the same words in the same order at the same cycle. A word rewritten behind the
// pointer after it was forwarded, or a pointer that moved backwards inside C, stops the run.
constexpr uint32_t kFifoLo = 0x08200000u, kFifoHi = 0x08400000u, kGrCurGc = 0x8025821Cu;
bool g_fifo_shadow = false, g_fifo_valid = false;
bool g_native_c = false;
uint32_t g_fifo_flushed = 0, g_fifo_last_lo = 0;
std::vector<uint32_t> g_fifo_last;    // words forwarded by the last flush (rewrite check)
uint64_t g_fifo_words = 0, g_fifo_flushes = 0;
std::map<std::string, uint64_t> g_mmio_fn;
uint32_t g_current_addr = 0;   // guest address of the outermost C function running (0: none)
uint32_t g_ioasic18_diagnostic_calls = 0;
uint32_t g_ioasic28_dcs_send_calls = 0;
constexpr uint32_t kIoasic28DcsSendCount = 0x400u;
constexpr uint64_t kIoasic28RawPollBudget = 10000000ull;
static dv_case *g_gpr_output_capture;
static dv_test *g_active_fp_test;
struct Ioasic24NativeFrame {
    bool active = false, tail_returned = false;
    uint32_t frame = 0, entry_sp = 0, saved[4] = {};
    unsigned delay_calls = 0;
} g_ioasic24_native_frame;

// ---- bridge state (same rules as tools/decomp_verify/dv_main.c) ----
struct Bridge {
    uint32_t bridge_sp = 0, guest_sp = 0, floor = 0;
    struct F { uint32_t guest_sp, bridge_sp; } frames[64];
    int frame_n = 0, frame_floor = 0;
} g_br;
int g_depth = 0;              // nesting of bridged guest calls
uint32_t g_c_mxcsr = 0;       // MXCSR the C code runs with
uint32_t g_c_flags = 0;       // host flags accumulated by the C code of the invocation in progress
uint32_t g_c_accrued = 0;     // guest FCR31 flag bits (V=16 Z=8 O=4 U=2 I=1) accrued without an event (gdl_guest_fp_accrue)
uint32_t g_host_csr = 0;      // host MXCSR of the translated code around the invocation in progress
uint64_t g_enabled_fp_events = 0;
std::map<std::string, uint64_t> g_enabled_fp_fn;

// A host stop may unwind through translated code and multiple readable-C calls.
// Restore only host bridge bookkeeping here: the guest CPU's fault/stop state
// must remain available to the dispatcher and diagnostics.
struct BridgeUnwindGuard {
    Bridge bridge = g_br;
    int depth = g_depth;
    uint32_t flags = g_c_flags, mx = g_c_mxcsr, host = g_host_csr;
    uint32_t addr = g_current_addr, actual_mx = _mm_getcsr();
    const char *fn = g_current_fn;
    bool active = true;
    void commit() noexcept { active = false; }
    ~BridgeUnwindGuard() noexcept {
        if (!active) return;
        g_br = bridge; g_depth = depth;
        g_c_flags = flags; g_c_mxcsr = mx; g_host_csr = host;
        g_current_addr = addr; g_current_fn = fn;
        _mm_setcsr(actual_mx);
    }
};

struct TailStopGuard {
    size_t size = g_tail_stops.size();
    TailStopGuard(uint32_t pc, uint32_t sp) { g_tail_stops.push_back({pc, sp}); }
    ~TailStopGuard() { g_tail_stops.resize(size); }
};
struct OptionalTailStopGuard {
    size_t size = g_tail_stops.size();
    OptionalTailStopGuard(bool enable, uint32_t pc, uint32_t sp) {
        if (enable) g_tail_stops.push_back({pc, sp});
    }
    ~OptionalTailStopGuard() { g_tail_stops.resize(size); }
};

uint32_t mxcsr_for(uint32_t fcr31) {
    static const unsigned rc[4] = {0x0000u, 0x6000u, 0x4000u, 0x2000u};
    // The port's FP environment: rounding from FCR31, all exceptions masked, no FTZ and no DAZ
    // (runtime.cpp gdl_fcr_write sets only the rounding mode). The harness model (dv_main.c) differs.
    return 0x1F80u | rc[fcr31 & 3];
}
inline uint32_t rd32(uint32_t ga) { uint32_t v; std::memcpy(&v, gdl_ram + (ga & 0x1FFFFFFFu), 4); return v; }
inline void wr32(uint32_t ga, uint32_t v) { std::memcpy(gdl_ram + (ga & 0x1FFFFFFFu), &v, 4); }
inline uint32_t canon(uint32_t pc) { return (pc >= 0xa0000000u && pc < 0xc0000000u) ? pc - 0x20000000u : pc; }
inline uint64_t sx(uint32_t v) { return (uint64_t)(int64_t)(int32_t)v; }

uint32_t current_frame();
[[noreturn]] void die(const std::string &text) {
    char who[96];
    std::snprintf(who, sizeof who, " [C %s %08x frame %u]", g_current_fn ? g_current_fn : "-", g_current_addr, current_frame());
    std::fprintf(stderr, "decomp_link: STOP %s%s\n", text.c_str(), who);
    throw gdl::Stop("decomp_link", text + who, g_machine ? g_machine->ctx.pc : 0, 0);
}
inline uint32_t fifo_ptr() {
    const uint32_t gc = rd32(kGrCurGc);
    if (!gc || (gc & 0x1FFFFFFFu) >= kRamBytes) return 0;
    return rd32(gc + 0x374u) & 0x1FFFFFFFu;
}
inline bool in_fifo(uint32_t a) { return a >= kFifoLo && a <= kFifoHi; }
bool g_fifo_marked_invalid = false;
void fifo_mark() {
    if (!g_fifo_shadow) return;
    const uint32_t p = fifo_ptr();
    g_fifo_valid = in_fifo(p);
    g_fifo_marked_invalid = !g_fifo_valid;
    g_fifo_flushed = p;
    g_fifo_last.clear();
}
void fifo_flush() {
    if (g_fifo_shadow && !g_fifo_valid && g_fifo_marked_invalid && g_machine && in_fifo(fifo_ptr()))
        die("shadow FIFO: the FIFO pointer entered the window inside C (start of the written words unknown)");
    if (!g_fifo_shadow || !g_fifo_valid || !g_machine) return;
    const uint32_t p = fifo_ptr();
    if (!in_fifo(p)) { g_fifo_valid = false; return; }
    if (p == g_fifo_flushed) return;
    if (p < g_fifo_flushed) die("shadow FIFO: the pointer moved backwards inside C");
    // rewrite check of the previous chunk (only when it was small: a packet, not a bulk upload)
    for (size_t k = 0; k < g_fifo_last.size(); ++k)
        if (rd32(0x80000000u | (g_fifo_last_lo + 4u * (uint32_t)k)) != g_fifo_last[k])
            die("shadow FIFO: a word was rewritten after it was forwarded");
    g_fifo_last.clear();
    g_fifo_last_lo = g_fifo_flushed;
    ++g_fifo_flushes;
    { static long tl = std::getenv("GDL_FIFO_TRACE") ? std::atol(std::getenv("GDL_FIFO_TRACE")) : 0;
      if (tl > 0) { --tl; std::fprintf(stderr, "FIFO-FLUSH %08x..%08x (%u words) fn %s frame %u\n", g_fifo_flushed, p, (p - g_fifo_flushed) / 4, g_current_fn ? g_current_fn : "?", current_frame()); } }
    const bool keep = p - g_fifo_flushed <= 4096u;
    for (uint32_t a = g_fifo_flushed; a < p; a += 4) {
        uint32_t v; std::memcpy(&v, gdl_ram + a, 4);
        if (keep) g_fifo_last.push_back(v);
        g_machine->write(0xA0000000u | a, 4, v);
        ++g_fifo_words;
    }
    g_fifo_flushed = p;
}

// ---- cycle burning: the runtime's own per-instruction hook at a fixed PC ----
// Each step accepts the instruction word at pc (its normal cost) without
// executing it. An interrupt taken during the burn leaves through the hook
// (GuestTransfer) with EPC = pc; the ISR returns there and the burn resumes.
struct Burn { uint32_t pc, sp; uint64_t remaining; };
std::vector<Burn> g_burns;
// Burn until cycles reach `target` (absolute). Returns normally when done.
// GDL_BURN_CHUNK=N (default 1: every cycle stepped, as M0b proved for exact alignment): pass N-1 cycles in
// bulk (devices and the Compare timer advance) before each stepped word; interrupts are then accepted up
// to N cycles late. For plain (frame-start aligned) diagnostic runs only.
uint64_t g_burn_chunk = 1;
void burn_until(recomp_context *ctx, uint32_t pc, uint64_t target, uint64_t *burned) {
    struct PhaseGuard { int s; PhaseGuard() : s(g_phase) { g_phase = 4; } ~PhaseGuard() { g_phase = s; } } phase_guard;
    uint32_t word = rd32(pc);
    while (ctx->cycles + ctx->pending_cycles < target) {
        uint64_t before = ctx->cycles + ctx->pending_cycles;
        if (g_burn_chunk > 1 && target - before > 2 * g_burn_chunk) gdl_advance_cycles(ctx, g_burn_chunk - 1);
        gdl_step(ctx, pc, word);
        if (burned) *burned += ctx->cycles + ctx->pending_cycles - before;
    }
    ctx->previous_was_branch = 0;
}
// Burn `amount` own cycles at pc; resumable across interrupts (keyed by pc and sp).
void burn_own(recomp_context *ctx, uint32_t pc, uint64_t amount) {
    const uint32_t sp = (uint32_t)ctx->r29;
    size_t i = 0;
    for (; i < g_burns.size(); ++i) if (g_burns[i].pc == pc && g_burns[i].sp == sp) break;
    if (i == g_burns.size()) g_burns.push_back({pc, sp, amount});
    uint32_t word = rd32(pc);
    while (g_burns[i].remaining) {
        const uint64_t before = ctx->cycles + ctx->pending_cycles;
        gdl_step(ctx, pc, word); // may throw GuestTransfer (interrupt): the record keeps the rest
        const uint64_t used = ctx->cycles + ctx->pending_cycles - before;
        // find again: the vector may have grown during a nested burn
        for (i = 0; i < g_burns.size(); ++i) if (g_burns[i].pc == pc && g_burns[i].sp == sp) break;
        g_burns[i].remaining = used >= g_burns[i].remaining ? 0 : g_burns[i].remaining - used;
    }
    g_burns.erase(g_burns.begin() + (long)i);
    ctx->previous_was_branch = 0;
}

// ---- Experiment A: per-function cost table ----
std::unordered_map<uint32_t, uint64_t> g_charge;  // mean cost in CPU cycles

// ---- oracle profiling (shadow stack) ----
std::vector<uint8_t> g_prof_bits;
bool g_profiling = false;
inline bool is_prof(uint32_t cpc) {
    const uint32_t w = (cpc - 0x80000000u) >> 2;
    return w < (kRamBytes >> 2) && (g_prof_bits[w >> 3] >> (w & 7) & 1);
}
struct SFrame { char kind; uint32_t fn, ret, sp; uint64_t self; };
std::vector<SFrame> g_stack;
uint64_t g_last_cycles = 0;
int g_lcount = 0;
struct Prof { uint64_t calls = 0, total = 0, min = UINT64_MAX, max = 0; };
std::unordered_map<uint32_t, Prof> g_prof;
uint64_t g_stack_resets = 0;

void profile_arrival(recomp_context *ctx, uint32_t pc, uint32_t cpc) {
    const uint64_t now = ctx->cycles;
    const uint64_t delta = now - g_last_cycles;
    g_last_cycles = now;
    if (!g_stack.empty() && g_stack.back().kind == 'L') g_stack.back().self += delta;
    const uint32_t sp = (uint32_t)ctx->r29;
    while (!g_stack.empty() && g_stack.back().ret == pc && g_stack.back().sp == sp) {
        SFrame f = g_stack.back();
        g_stack.pop_back();
        if (f.kind == 'L') {
            --g_lcount;
            if (!g_stack.empty() && g_stack.back().kind == 'L') g_stack.back().self += f.self;
            else { auto &p = g_prof[f.fn]; ++p.calls; p.total += f.self; if (f.self < p.min) p.min = f.self; if (f.self > p.max) p.max = f.self; }
        }
    }
    if (cpc == kVector) {
        const uint32_t cause = (uint32_t)ctx->cp0[13];
        if (((cause >> 2) & 31) == 0 && (g_lcount > 0)) g_stack.push_back({'I', 0, (uint32_t)ctx->cp0[14], sp, 0});
        return;
    }
    const bool call = (uint32_t)ctx->r31 == ctx->previous_pc + 4;
    if (!call) return;
    if (is_prof(cpc)) { g_stack.push_back({'L', cpc, (uint32_t)ctx->r31, sp, 0}); ++g_lcount; }
    else if (g_lcount > 0) g_stack.push_back({'G', cpc, (uint32_t)ctx->r31, sp, 0});
    if (g_stack.size() > 512) { g_stack.clear(); g_lcount = 0; ++g_stack_resets; }
}

// ---- lockstep trace ----
#pragma pack(push, 1)
struct FrameRec {
    uint32_t frame, sp;
    uint64_t cycles, instructions;
    uint32_t vbl, fields;
    uint32_t irq[8];        // interrupt deliveries since the previous boundary, by highest pending IP line
    uint32_t other_exc;     // other exceptions (FP traps, syscalls) since the previous boundary
    uint32_t c_calls;       // intercepted C calls since the previous boundary
    uint64_t burned;        // cycles burned (alignment / charges) since the previous boundary
    int64_t align_delta;    // oracle cycles - own cycles at arrival (0 when not aligning)
    uint64_t hash;
};
#pragma pack(pop)
FILE *g_trace = nullptr;
std::vector<FrameRec> g_align;  // oracle records (GDL_LOCKSTEP_ALIGN)
std::set<uint32_t> g_dump_frames;
std::string g_dump_dir = ".";
uint32_t g_stop_after = UINT32_MAX;
uint32_t g_frame = 0, g_link_from = 0;
uint32_t current_frame() { return g_frame; }
bool g_in_boundary = false;
FrameRec g_acc{};
int64_t g_pending_delta = 0;
uint32_t g_dead_lo = 0x807F6000u;

// ---- CP0 Count reads: record (oracle) / replay (hybrid), per frame, in two streams:
// stream 1 = inside an exception handler (Status.EXL), stream 0 = everything else.
// The delay loop at 0x80010FA0..0x80010FB3 is left alone (its reads pace a busy wait).
#pragma pack(push, 1)
struct CountRec { uint32_t frame; uint32_t pc; uint32_t value; uint8_t stream; uint32_t ra; };
#pragma pack(pop)
FILE *g_count_out = nullptr;
std::unordered_map<uint64_t, std::vector<CountRec>> g_count_ref; // key (frame, caller ra)
std::unordered_map<uint64_t, uint32_t> g_count_cur;
uint32_t g_count_cursor[2] = {0, 0};
uint64_t g_count_replayed = 0, g_count_mismatch = 0, g_count_missing = 0, g_count_live = 0;
uint32_t g_count_first_mismatch_frame = UINT32_MAX, g_count_first_mismatch_pc = 0, g_count_first_mismatch_ref_pc = 0;
// ---- Clock service (M0b): game-visible time as trace streams keyed by call site ----
// Every time read of the program goes through ReadCp0Count (0x80010FBC, a leaf, so ra names
// the call site) or the delay routine (0x80010F90..0x80010FB3, service: never a stream).
struct ClockSite { uint32_t lo, hi; char cls; uint16_t stream; std::string name; };
std::vector<ClockSite> g_sites;         // sorted by lo; the first containing range wins (list narrow first)
char g_clock_default = 'L';
bool g_clock_on = false;
FILE *g_clock_rec = nullptr;
#pragma pack(push, 1)
struct ClockRec { uint32_t frame; uint16_t stream; uint16_t cls; uint32_t value; };
#pragma pack(pop)
std::unordered_map<uint64_t, std::vector<uint32_t>> g_clock_ref;   // (frame << 16 | stream) -> values in order
std::unordered_map<uint32_t, std::vector<uint16_t>> g_clock_ref_frames; // frame -> streams with oracle reads
std::unordered_map<uint64_t, uint32_t> g_clock_cur;
std::unordered_map<uint16_t, uint32_t> g_clock_offset;              // stream -> replayed - live at its last read
struct ClockStat { uint64_t reads = 0, replayed = 0, changed = 0, extra = 0, missing = 0; uint32_t first_extra = UINT32_MAX, first_missing = UINT32_MAX; };
std::map<uint16_t, ClockStat> g_clock_stats;
uint64_t g_clock_live = 0, g_clock_offset_reads = 0;
struct CensusKey { uint32_t pc, caller; uint8_t bridged, exl; bool operator==(const CensusKey &o) const { return pc == o.pc && caller == o.caller && bridged == o.bridged && exl == o.exl; } };
struct CensusHash { size_t operator()(const CensusKey &k) const { return (size_t)k.pc * 0x9E3779B1u ^ k.caller ^ ((size_t)k.bridged << 40) ^ ((size_t)k.exl << 41); } };
struct CensusVal { uint64_t reads = 0; uint32_t frames = 0, first = 0, last = UINT32_MAX; uint16_t stream = 0; char cls = 'L'; };
std::unordered_map<CensusKey, CensusVal, CensusHash> g_census;
bool g_census_on = false;

const ClockSite *find_site(uint32_t caller) {
    for (const ClockSite &s : g_sites) if (caller >= s.lo && caller < s.hi) return &s;
    return nullptr;
}
// small cache: call sites are few and hot
std::unordered_map<uint32_t, const ClockSite *> g_site_cache;
const ClockSite *site_for(uint32_t caller) {
    auto it = g_site_cache.find(caller);
    if (it != g_site_cache.end()) return it->second;
    const ClockSite *s = find_site(caller);
    g_site_cache[caller] = s;
    return s;
}

uint32_t clock_read(gdl::Machine &m, uint32_t pc, uint32_t live) {
    const uint32_t ra = (uint32_t)m.ctx.r31;
    const bool bridged = ra == kSentinel;
    const uint32_t caller = bridged ? g_current_addr : ra;
    const uint8_t exl = (m.ctx.cp0[12] & 2) ? 1 : 0;
    const ClockSite *s = (pc == 0x80010FBCu) ? site_for(caller) : nullptr;
    const char cls = s ? s->cls : (pc == 0x80010FBCu ? g_clock_default : 'L');
    const uint16_t stream = s ? s->stream : (uint16_t)0xFFFF;
    if (g_census_on) {
        CensusVal &v = g_census[CensusKey{pc, caller, (uint8_t)bridged, exl}];
        if (v.last != g_frame) { ++v.frames; if (v.last == UINT32_MAX) v.first = g_frame; v.last = g_frame; }
        ++v.reads; v.stream = stream; v.cls = cls;
    }
    if (cls == 'L') { ++g_clock_live; return live; }
    if (cls == 'O') {
        ++g_clock_offset_reads;
        auto it = g_clock_offset.find(stream);
        return it == g_clock_offset.end() ? live : live + it->second;
    }
    // class R: a game stream
    ClockStat &st = g_clock_stats[stream];
    ++st.reads;
    if (g_clock_rec) { ClockRec r{g_frame, stream, (uint16_t)cls, live}; std::fwrite(&r, sizeof r, 1, g_clock_rec); }
    if (g_clock_ref.empty()) return live;
    const uint64_t key = ((uint64_t)g_frame << 16) | stream;
    auto it = g_clock_ref.find(key);
    uint32_t &cur = g_clock_cur[key];
    if (it == g_clock_ref.end() || cur >= it->second.size()) {
        // more reads than the oracle made in this frame: continue the stream's clock (live time
        // plus the stream's last replay offset) so that differences of its values stay sane
        ++st.extra;
        if (st.first_extra == UINT32_MAX) st.first_extra = g_frame;
        auto o = g_clock_offset.find(stream);
        return o == g_clock_offset.end() ? live : live + o->second;
    }
    const uint32_t v = it->second[cur++];
    ++st.replayed;
    if (v != live) ++st.changed;
    g_clock_offset[stream] = v - live;
    return v;
}
// at a frame boundary: oracle reads of this frame the hybrid did not make
void clock_frame_end() {
    if (g_clock_ref.empty()) { return; }
    auto f = g_clock_ref_frames.find(g_frame);
    if (f != g_clock_ref_frames.end()) {
        for (uint16_t s : f->second) {
            const uint64_t key = ((uint64_t)g_frame << 16) | s;
            const size_t want = g_clock_ref[key].size();
            auto c = g_clock_cur.find(key);
            const size_t got = c == g_clock_cur.end() ? 0 : c->second;
            if (got < want) {
                ClockStat &st = g_clock_stats[s];
                st.missing += want - got;
                if (st.first_missing == UINT32_MAX) st.first_missing = g_frame;
            }
        }
    }
    g_clock_cur.clear();
}

uint32_t count_hook(gdl::Machine &m, uint32_t value) {
    const uint32_t pc = canon(m.ctx.pc);
    if (pc - 0x80010FA0u < 0x14u) return value; // the busy-wait loop 0x80010FA0..0x80010FB3 only
    if (g_clock_on) return clock_read(m, pc, value);
    const uint8_t stream = (m.ctx.cp0[12] & 2) ? 1 : 0;
    // The getter at 0x80010FBC is a leaf: ra names its caller. Reads are keyed by (frame, caller).
    const uint32_t ra = (uint32_t)m.ctx.r31;
    if (g_count_out) { CountRec r{g_frame, pc, value, stream, ra}; std::fwrite(&r, sizeof r, 1, g_count_out); }
    if (g_count_ref.empty()) return value;
    const uint64_t key = ((uint64_t)g_frame << 32) | ra;
    auto it = g_count_ref.find(key);
    uint32_t &cur = g_count_cur[key];
    if (it == g_count_ref.end() || cur >= it->second.size()) { ++g_count_missing; ++g_count_live; return value; }
    const CountRec &r = it->second[cur];
    if (r.pc != pc) {
        ++g_count_mismatch; ++g_count_live;
        if (g_count_first_mismatch_frame == UINT32_MAX) { g_count_first_mismatch_frame = g_frame; g_count_first_mismatch_pc = pc; g_count_first_mismatch_ref_pc = r.pc; }
        return value;
    }
    ++cur; ++g_count_replayed;
    return r.value;
}

inline uint32_t page_hash(const uint8_t *p) {
    const uint64_t *w = (const uint64_t *)p;
    uint64_t h = 0x9E3779B97F4A7C15ull;
    for (unsigned i = 0; i < kPage / 8; i += 4) {
        h = (h ^ w[i]) * 0x100000001B3ull;
        h = (h ^ w[i + 1]) * 0xC2B2AE3D27D4EB4Full;
        h = (h ^ w[i + 2]) * 0x165667B19E3779F9ull;
        h = (h ^ w[i + 3]) * 0x27D4EB2F165667C5ull;
        h ^= h >> 31;
    }
    return (uint32_t)(h ^ (h >> 32));
}

// ---- service-RAM mask (M0b): ranges hashed as zero, physical [lo, hi) ----
std::vector<std::pair<uint32_t, uint32_t>> g_mask;
uint32_t g_mask_crc = 0;
// ---- live check against an oracle trace (GDL_LOCKSTEP_CHECK) ----
std::vector<uint32_t> g_check_pages;   // frames * kPages
uint32_t g_check_frames = 0, g_check_first = UINT32_MAX, g_check_diff_frames = 0;
std::vector<uint32_t> g_check_first_pages;
bool g_check_stop = false;
std::vector<uint8_t> g_check_seen(kPages, 0);
uint32_t g_check_dumps = 0, g_check_max_dumps = 1;
std::vector<uint32_t> g_check_dump_list;

// ---- interface taps (M0b): count + argument hash per frame at service entry points ----
struct Iface { uint32_t addr; std::string name, spec; };
std::vector<Iface> g_ifaces;
std::unordered_map<uint32_t, uint32_t> g_iface_idx;
std::vector<uint8_t> g_iface_bits;
struct IfAcc { uint32_t count, hash; };
std::vector<IfAcc> g_ifacc;
FILE *g_iface_out = nullptr, *g_iface_log = nullptr;
uint32_t g_iface_log_lo = 0, g_iface_log_hi = 0;
inline bool is_iface(uint32_t cpc) {
    const uint32_t w = (cpc - 0x80000000u) >> 2;
    return w < (kRamBytes >> 2) && (g_iface_bits[w >> 3] >> (w & 7) & 1);
}
inline uint32_t mix(uint32_t h, uint32_t v) { h ^= v; h *= 0x01000193u; h ^= h >> 15; return h; }
inline bool is_stack_addr(uint32_t v) { const uint32_t p = v & 0x1FFFFFFFu; return (v >> 29) >= 4 && (v >> 29) <= 5 && p >= 0x007F0000u && p < 0x00800000u; }
void iface_tap(recomp_context *ctx, uint32_t idx) {
    const Iface &f = g_ifaces[idx];
    IfAcc &acc = g_ifacc[idx];
    uint32_t h = 0x811C9DC5u;
    const uint32_t sp = (uint32_t)ctx->r29;
    const bool log = g_iface_log && g_frame >= g_iface_log_lo && g_frame <= g_iface_log_hi;
    if (log) std::fprintf(g_iface_log, "%u %s", g_frame, f.name.c_str());
    for (size_t k = 0; k < f.spec.size(); ++k) {
        const char c = f.spec[k];
        const uint32_t v = k < 4 ? (uint32_t)ctx->regs[4 + k] : rd32(sp + 4u * (uint32_t)k);
        uint32_t hv = 0;
        switch (c) {
        case 'i': hv = v; break;
        case 'p': hv = is_stack_addr(v) ? 0x5157AC4Bu : v; break;   // stack pointers differ legitimately (C frames)
        case 's': {
            hv = 0x51u;
            if ((v >> 29) == 4 || (v >> 29) == 5) for (uint32_t n = 0; n < 128; ++n) { const uint8_t b = gdl_ram[(v + n) & 0x7FFFFFu]; if (!b) break; hv = mix(hv, b); }
            break;
        }
        case 'f': hv = ctx->fregs[12].u32l; break;
        case 'F': hv = ctx->fregs[14].u32l; break;
        default: continue;
        }
        h = mix(h, hv);
        if (log) {
            if (c == 's' && ((v >> 29) == 4 || (v >> 29) == 5)) {
                char buf[129]; uint32_t n = 0;
                for (; n < 128; ++n) { const uint8_t b = gdl_ram[(v + n) & 0x7FFFFFu]; if (!b) break; buf[n] = (char)(b >= 32 && b < 127 ? b : '.'); }
                buf[n] = 0;
                std::fprintf(g_iface_log, " \"%s\"", buf);
            } else std::fprintf(g_iface_log, " %08x", hv);
        }
    }
    if (log) std::fprintf(g_iface_log, "  ra=%08x\n", (uint32_t)ctx->r31);
    ++acc.count;
    acc.hash = mix(acc.hash * 31u + 7u, h);
}
struct LastTap { uint32_t pc, sp, ra; uint64_t exc; } g_last_tap{0, 0, 0, 0};
uint64_t g_exc_seq = 0;
void iface_frame_end() {
    if (!g_iface_out) { for (auto &a : g_ifacc) a = IfAcc{0, 0}; return; }
    std::fwrite(&g_frame, 4, 1, g_iface_out);
    std::fwrite(g_ifacc.data(), sizeof(IfAcc), g_ifacc.size(), g_iface_out);
    for (auto &a : g_ifacc) a = IfAcc{0, 0};
}

void record_boundary(recomp_context *ctx) {
    FrameRec r = g_acc;
    r.frame = g_frame;
    r.sp = (uint32_t)ctx->r29;
    r.cycles = ctx->cycles + ctx->pending_cycles;
    r.instructions = ctx->instructions;
    r.vbl = rd32(kVblCount);
    r.fields = rd32(kFieldsThisFrame);
    r.align_delta = g_pending_delta;
    static uint32_t pages[kPages];
    static uint8_t tmp[kPage];
    // The main stack below the stack pointer of this boundary is dead (no live frame
    // uses it); its bytes are hashed as zero. The stack never goes below 0x807F6000
    // in the oracle replay (pages 0x807F6000..0x807FDFFF never change).
    const uint32_t dead_lo = g_dead_lo & 0x1FFFFFFFu, dead_hi = r.sp & 0x1FFFFFFFu;
    uint64_t all = 0;
    for (uint32_t p = 0; p < kPages; ++p) {
        const uint32_t lo = p * kPage, hi = lo + kPage;
        bool copied = false;
        auto zero = [&](uint32_t zlo, uint32_t zhi) {
            if (!(zhi > zlo && hi > zlo && lo < zhi)) return;
            if (!copied) { std::memcpy(tmp, gdl_ram + lo, kPage); copied = true; }
            const uint32_t a = lo > zlo ? lo : zlo, b = hi < zhi ? hi : zhi;
            std::memset(tmp + (a - lo), 0, b - a);
        };
        zero(dead_lo, dead_hi);
        for (const auto &mk : g_mask) zero(mk.first, mk.second);
        pages[p] = page_hash(copied ? tmp : gdl_ram + lo);
        all = all * 31 + pages[p];
    }
    r.hash = all;
    if (g_trace) { std::fwrite(&r, sizeof r, 1, g_trace); std::fwrite(pages, sizeof pages, 1, g_trace); }
    if (g_check_frames && g_frame < g_check_frames) {
        const uint32_t *ref = &g_check_pages[(size_t)g_frame * kPages];
        if (std::memcmp(ref, pages, sizeof pages) != 0) {
            ++g_check_diff_frames;
            // dump at the first differing frame and at every later frame where a page differs for the
            // first time (GDL_LOCKSTEP_CHECK_DUMPS, default 1): one oracle run with those dumps then
            // explains several divergences at once
            std::vector<uint32_t> fresh;
            for (uint32_t p = 0; p < kPages; ++p) if (ref[p] != pages[p] && !g_check_seen[p]) { g_check_seen[p] = 1; fresh.push_back(p); }
            if (g_check_first == UINT32_MAX) { g_check_first = g_frame; g_check_first_pages = fresh; }
            if (!fresh.empty() && g_check_dumps < g_check_max_dumps) {
                ++g_check_dumps;
                g_check_dump_list.push_back(g_frame);
                std::fprintf(stderr, "LOCKSTEP CHECK: frame %u first difference in %zu pages (first 0x%08x)\n", g_frame,
                             fresh.size(), 0x80000000u + fresh[0] * kPage);
                char name[64];
                std::snprintf(name, sizeof name, "/ram_frame_%06u.bin", g_frame);
                if (!g_dump_frames.count(g_frame)) {
                    FILE *f = std::fopen((g_dump_dir + name).c_str(), "wb");
                    if (f) { std::fwrite(gdl_ram, 1, kRamBytes, f); std::fclose(f); }
                }
                if (g_check_stop) g_stop_after = g_frame;
            }
        }
    }
    clock_frame_end();
    iface_frame_end();
    if (g_dump_frames.count(g_frame)) {
        char name[64];
        std::snprintf(name, sizeof name, "/ram_frame_%06u.bin", g_frame);
        FILE *f = std::fopen((g_dump_dir + name).c_str(), "wb");
        if (f) { std::fwrite(gdl_ram, 1, kRamBytes, f); std::fclose(f); }
        std::fprintf(stderr, "LOCKSTEP dumped frame %u (cycles %llu)\n", g_frame, (unsigned long long)r.cycles);
    }
    g_acc = FrameRec{};
    g_count_cur.clear();
    if (g_frame == g_stop_after) {
        if (g_trace) std::fflush(g_trace);
        throw gdl::Stop("lockstep_stop", "GDL_LOCKSTEP_STOP_AFTER reached", ctx->pc, 0);
    }
    ++g_frame;
}

// ---- running one C function in place of the guest one ----
void read_case(recomp_context *ctx, dv_case *c) {
    std::memset(c, 0, sizeof *c);
    c->use_a64 = 1; /* Live guest registers supply all four full-width arguments. */
    c->entry_v0_64 = ctx->r2;
    c->entry_gpr_mask = UINT32_MAX;
    for (int k = 0; k < 32; ++k) c->entry_gpr[k] = ctx->regs[k];
    for (int k = 0; k < 4; ++k) { c->a[k] = (uint32_t)ctx->regs[4 + k]; c->a64[k] = ctx->regs[4 + k]; }
    c->f12 = ctx->fregs[12].u32l; c->f14 = ctx->fregs[14].u32l;
    c->d12 = ctx->fregs[12].u64; c->d14 = ctx->fregs[14].u64;
    for (unsigned k=0;k<32;++k) c->fpr[k]=ctx->fregs[k].u32l;
    for (unsigned k=0;k<8;++k) c->fcc|=(ctx->fcc[k]&1u)<<k;
    const uint32_t sp = (uint32_t)ctx->r29;
    // A register-only call can enter with sp at the top of RAM. Its thunk
    // never touches the outgoing argument area, just like the original.
    c->stack = reinterpret_cast<uint32_t *>(gdl_ram + ((sp + 16u) & 0x1fffffffu));
}
static uint32_t guest_fp_flags(uint32_t causes) {
    uint32_t flags=0;
    if(causes&GDL_FP_INVALID) flags|=16u;
    if(causes&GDL_FP_DIVZERO) flags|=8u;
    if(causes&GDL_FP_OVERFLOW) flags|=4u;
    if(causes&GDL_FP_UNDERFLOW) flags|=2u;
    if(causes&GDL_FP_INEXACT) flags|=1u;
    return flags;
}
static void publish_fp_trap_outputs(recomp_context *ctx,uint32_t guest_pc) {
    if(!g_active_fp_test || !g_gpr_output_capture) return;
    const uint32_t gpr_mask=g_active_fp_test->fp_trap_gpr_mask;
    const unsigned ret_mask=g_active_fp_test->fp_trap_ret;
    constexpr unsigned supported_ret=DV_RET_F0|DV_RET_F1|DV_RET_F2|DV_RET_D0;
    if((ret_mask&~supported_ret)||(gpr_mask&1u))
        throw gdl::Stop("guest_fp","invalid FP trap output contract",guest_pc,
                        (uint64_t(ret_mask)<<32)|gpr_mask);
    if((g_gpr_output_capture->gpr_out_mask&gpr_mask)!=gpr_mask)
        throw gdl::Stop("guest_fp","missing declared FP trap GPR output",guest_pc,
                        (uint64_t(gpr_mask)<<32)|g_gpr_output_capture->gpr_out_mask);
    const uint32_t fpr_mask=g_active_fp_test->fp_trap_fpr_mask;
    if((g_gpr_output_capture->fpr_out_mask&fpr_mask)!=fpr_mask)
        throw gdl::Stop("guest_fp","missing declared FP trap FPR output",guest_pc,
                        (uint64_t(fpr_mask)<<32)|g_gpr_output_capture->fpr_out_mask);
    for(unsigned k=1;k<32;++k)
        if(gpr_mask&(UINT32_C(1)<<k)) ctx->regs[k]=g_gpr_output_capture->gpr_out[k];
    for(unsigned k=0;k<32;++k)
        if(fpr_mask&(UINT32_C(1)<<k)) *gdl_fpr_u64(ctx,k)=g_gpr_output_capture->fpr_out[k];
    if(ret_mask&DV_RET_F0) ctx->fregs[0].u32l=g_gpr_output_capture->f0;
    if(ret_mask&DV_RET_F2) ctx->fregs[2].u32l=g_gpr_output_capture->f2;
    if(ret_mask&DV_RET_F1) *gdl_fpr_u32(ctx,1u)=g_gpr_output_capture->f1;
    if(ret_mask&DV_RET_D0) ctx->fregs[0].u64=g_gpr_output_capture->d0;
}
static void guest_fp_event(uint32_t causes,uint32_t guest_pc,bool instruction) {
    constexpr uint32_t all_causes=GDL_FP_INVALID|GDL_FP_DIVZERO|GDL_FP_OVERFLOW|GDL_FP_UNDERFLOW|GDL_FP_INEXACT;
    constexpr uint32_t legacy_causes=GDL_FP_INVALID|GDL_FP_DIVZERO|GDL_FP_OVERFLOW;
    const uint32_t allowed=instruction?all_causes:legacy_causes;
    if(causes&~allowed)
        throw gdl::Stop("guest_fp","unsupported explicit FP cause mask",guest_pc,causes);
    if(!causes&&!instruction) return;
    recomp_context *ctx=gdl_active_context();
    if(!ctx) throw gdl::Stop("guest_fp","FP event without an active guest context",guest_pc,causes);
    if(!causes) {
        ctx->fcr31&=~(0x3fu<<12);
        return;
    }
    const uint32_t flags=guest_fp_flags(causes);
    if(flags&((ctx->fcr31>>7)&31u)) {
        publish_fp_trap_outputs(ctx,guest_pc);
        // Raw execution has already reached this instruction when it faults.
        // Preserve that live PC as well as the EPC supplied to the exception.
        ctx->pc=guest_pc;
    }
    gdl_fp_raise(ctx,flags,guest_pc);
}
extern "C" void gdl_guest_fp_raise(uint32_t causes,uint32_t guest_pc) {
    guest_fp_event(causes,guest_pc,false);
}
extern "C" void gdl_guest_fp_instruction(uint32_t causes,uint32_t guest_pc) {
    guest_fp_event(causes,guest_pc,true);
}
extern "C" void gdl_guest_fp_accrue(uint32_t causes) {
    constexpr uint32_t all_causes=GDL_FP_INVALID|GDL_FP_DIVZERO|GDL_FP_OVERFLOW|GDL_FP_UNDERFLOW|GDL_FP_INEXACT;
    if(causes&~all_causes)
        throw gdl::Stop("guest_fp","unsupported accrued FP cause mask",g_machine?g_machine->ctx.pc:0,causes);
    g_c_accrued|=guest_fp_flags(causes);
}
static uint64_t *g_gpr_read_view;
extern "C" uint64_t gdl_guest_gpr_read64(uint32_t reg) {
    if (reg >= 32u) die("invalid guest GPR read");
    if (g_gpr_read_view) return g_gpr_read_view[reg];
    if (!g_machine) die("guest GPR read without a native context");
    return g_machine->ctx.regs[reg];
}
extern "C" void gdl_guest_break(gaddr guest_pc, uint32_t instruction_word,
                                uint32_t gpr_mask, const uint64_t gpr[32]) {
    if (!g_machine || !gdl_ram || !gpr)
        die("guest BREAK without an active native machine/state");
    const uint32_t pc = (uint32_t)guest_pc;
    if ((pc & 3u) || (pc & 0xC0000000u) != 0x80000000u ||
        (instruction_word & 0xFC00003Fu) != 0x0000000Du ||
        rd32(pc) != instruction_word)
        die("guest BREAK PC/word does not match a live BREAK instruction");
    constexpr uint32_t required = (UINT32_C(1) << 29) | (UINT32_C(1) << 31);
    if ((gpr_mask & 1u) || (gpr_mask & required) != required)
        die("guest BREAK must declare nonzero GPRs and live SP/RA");
    recomp_context *ctx = &g_machine->ctx;
    for (unsigned reg = 1; reg < 32; ++reg)
        if (gpr_mask & (UINT32_C(1) << reg)) ctx->regs[reg] = gpr[reg];
    ctx->pc = pc;
    gdl_break(gdl_ram, ctx, pc);
    die("guest BREAK unexpectedly returned");
}
extern "C" void gdl_guest_terminal_transfer(gaddr guest_pc, uint32_t gpr_mask, const uint64_t gpr[32]) {
    if (!g_machine || !gdl_ram || !gpr)
        die("guest terminal transfer without an active native machine/state");
    const uint32_t pc = (uint32_t)guest_pc;
    constexpr uint32_t required = (UINT32_C(1) << 29) | (UINT32_C(1) << 31);
    if ((pc & 3u) || (gpr_mask & 1u) || (gpr_mask & required) != required)
        die("guest terminal transfer needs an aligned PC and live SP/RA");
    recomp_context *ctx = &g_machine->ctx;
    for (unsigned reg = 1; reg < 32; ++reg)
        if (gpr_mask & (UINT32_C(1) << reg)) ctx->regs[reg] = gpr[reg];
    gdl_transfer(ctx, pc);
}
extern "C" void gdl_guest_loop_head(gaddr, uint32_t, const uint64_t *, uint32_t, const uint64_t *) {
    /* non-termination marker for the verifier; the native machine simply keeps running the loop */
}
extern "C" void gdl_guest_fpr_write_u32(uint32_t reg, uint32_t value) {
    if (!g_machine || reg >= 32u) die("guest FPR write without a valid native register");
    *gdl_fpr_u32(&g_machine->ctx, reg) = value;
}
extern "C" uint32_t gdl_guest_fcr31_read32(void) {
    if (!g_machine) die("guest FCR31 read without an active native context");
    return gdl_fcr_read(&g_machine->ctx, 31u);
}
extern "C" void gdl_guest_fcr31_write32(uint32_t value, uint32_t guest_pc) {
    if (!g_machine || (guest_pc & 3u)) die("guest FCR31 write without a valid native context/PC");
    if ((((value >> 12) & 31u) & ((value >> 7) & 31u)) || (value & (1u << 17)))
        die("trapping guest CTC1 write has no qualified bridge contract");
    recomp_context *ctx = &g_machine->ctx;
    const uint32_t saved_pc = ctx->pc;
    ctx->pc = guest_pc;
    gdl_fcr_write(ctx, 31u, value);
    ctx->pc = saved_pc;
    g_c_flags = 0u;
    g_c_mxcsr = mxcsr_for(value);
    // A subsequent C -> raw call must enter the mode just written by CTC1.
    // The outer run_c guard restores the caller's independent host state.
    g_host_csr = g_c_mxcsr;
    _mm_setcsr(g_c_mxcsr);
}
extern "C" void gdl_guest_fcc_write(uint32_t cc, uint32_t value) {
    if (!g_machine || cc > 7u || value > 1u) die("guest FCC write without a native context or with a bad cc/value");
    g_machine->ctx.fcc[cc] = static_cast<uint8_t>(value);
}
extern "C" void gdl_guest_fcr31_write_precise(uint32_t value, uint32_t guest_pc) {
    if (!(((value >> 12) & (value >> 7) & 31u) || (value & (1u << 17)))) {
        gdl_guest_fcr31_write32(value, guest_pc);
        return;
    }
    if (!g_machine || !g_active_fp_test || !g_active_fp_test->precise_fp_events)
        die("trapping CTC1 requires a precise native FP context");
    auto *ctx = &g_machine->ctx;
    publish_fp_trap_outputs(ctx, guest_pc);
    ctx->pc = guest_pc;
    gdl_fcr_write(ctx, 31u, value);
    die("trapping CTC1 unexpectedly returned");
}
static recomp_context *prepare_bus_access(gaddr pc, unsigned delay_slot, unsigned width)
{
    fifo_flush();
    if (!g_machine || !g_gpr_output_capture || (width != 4 && width != 8) ||
        (pc & 3u) || delay_slot > 1u) die("invalid guest bus access");
    auto *ctx = &g_machine->ctx;
    const dv_case &live = *g_gpr_output_capture;
    for (unsigned reg = 1; reg < 32; ++reg)
        if (live.gpr_out_mask & (UINT32_C(1) << reg)) ctx->regs[reg] = live.gpr_out[reg];
    ctx->pc = pc;
    ctx->in_delay_slot = delay_slot;
    if (delay_slot) ctx->branch_pc = pc - 4u;
    return ctx;
}

extern "C" uint64_t gdl_guest_bus_read_at(gaddr pc, unsigned delay_slot, gaddr address, unsigned width)
{
    auto *ctx = prepare_bus_access(pc, delay_slot, width);
    uint64_t value = width == 8 ? gdl_load64(ctx, gdl_ram, address) : gdl_load32(ctx, gdl_ram, address);
    ctx->in_delay_slot = 0;
    return value;
}

extern "C" void gdl_guest_bus_write_at(gaddr pc, unsigned delay_slot, gaddr address,
                                       unsigned width, uint64_t value)
{
    auto *ctx = prepare_bus_access(pc, delay_slot, width);
    if (width == 8) gdl_store64(ctx, gdl_ram, address, value);
    else gdl_store32(ctx, gdl_ram, address, value);
    ctx->in_delay_slot = 0;
}
extern "C" void gdl_guest_store8_checked(gaddr pc, uint64_t address, uint8_t value) {
    if (!g_machine) die("checked SB requires an active guest machine");
    g_machine->ctx.pc = pc;
    gdl_store8(&g_machine->ctx, g_machine->ram.data(), address, value);
}
extern "C" void gdl_guest_store32_checked(gaddr pc, uint64_t address, uint32_t value) {
    if (!g_machine) die("checked SW requires an active guest machine");
    g_machine->ctx.pc = pc;
    gdl_store32(&g_machine->ctx, g_machine->ram.data(), address, value);
}
static void gdl_install_checked_fault_state(
    recomp_context *ctx, const gdl_guest_fault_state *state,
    uint64_t saved_gpr[32], uint64_t saved_fpr[32]) {
    if (!state) return;
    for (unsigned reg = 1u; reg < 32u; ++reg) {
        if (!(state->gpr_mask & (UINT32_C(1) << reg))) continue;
        saved_gpr[reg] = ctx->regs[reg];
        ctx->regs[reg] = state->gpr[reg];
    }
    for (unsigned reg = 0u; reg < 32u; ++reg) {
        if (!(state->fpr_mask & (UINT32_C(1) << reg))) continue;
        saved_fpr[reg] = *gdl_fpr_u64(ctx, reg);
        *gdl_fpr_u64(ctx, reg) = state->fpr[reg];
    }
}

static void gdl_restore_checked_fault_state(
    recomp_context *ctx, const gdl_guest_fault_state *state,
    const uint64_t saved_gpr[32], const uint64_t saved_fpr[32]) {
    if (!state) return;
    for (unsigned reg = 1u; reg < 32u; ++reg)
        if (state->gpr_mask & (UINT32_C(1) << reg))
            ctx->regs[reg] = saved_gpr[reg];
    for (unsigned reg = 0u; reg < 32u; ++reg)
        if (state->fpr_mask & (UINT32_C(1) << reg))
            *gdl_fpr_u64(ctx, reg) = saved_fpr[reg];
}

static void gdl_publish_checked_fault_state(
    const gdl_guest_fault_state *state) {
    if (!state) return;
    for (unsigned reg = 1u; reg < 32u; ++reg)
        if (state->gpr_mask & (UINT32_C(1) << reg))
            gdl_guest_gpr_out_set(reg, state->gpr[reg]);
    if (g_gpr_output_capture)
        for (unsigned reg = 0u; reg < 32u; ++reg)
            if (state->fpr_mask & (UINT32_C(1) << reg))
                gdl_guest_fpr_out_set(reg, state->fpr[reg]);
}

extern "C" uint32_t gdl_guest_load32_checked_with_state(
    gaddr pc, uint64_t address, const gdl_guest_fault_state *fault_state) {
    if (!g_machine) die("checked LW requires an active guest machine");
    auto &ctx = g_machine->ctx;
    uint64_t saved_gpr[32]{};
    uint64_t saved_fpr[32]{};
    ctx.pc = pc;
    gdl_install_checked_fault_state(&ctx, fault_state, saved_gpr, saved_fpr);
    try {
        const uint32_t value = gdl_load32(&ctx, g_machine->ram.data(), address);
        gdl_restore_checked_fault_state(&ctx, fault_state, saved_gpr, saved_fpr);
        return value;
    } catch (...) {
        gdl_publish_checked_fault_state(fault_state);
        throw;
    }
}

extern "C" uint32_t gdl_guest_load32_checked(gaddr pc, uint64_t address) {
    return gdl_guest_load32_checked_with_state(pc, address, nullptr);
}

extern "C" uint8_t gdl_guest_load8_checked_with_state(
    gaddr pc, uint64_t address, const gdl_guest_fault_state *fault_state) {
    if (!g_machine) die("checked LBU requires an active guest machine");
    auto &ctx = g_machine->ctx;
    uint64_t saved_gpr[32]{};
    uint64_t saved_fpr[32]{};
    ctx.pc = pc;
    gdl_install_checked_fault_state(&ctx, fault_state, saved_gpr, saved_fpr);
    try {
        const uint8_t value = gdl_load8(&ctx, g_machine->ram.data(), address);
        gdl_restore_checked_fault_state(&ctx, fault_state, saved_gpr, saved_fpr);
        return value;
    } catch (...) {
        gdl_publish_checked_fault_state(fault_state);
        throw;
    }
}

extern "C" uint8_t gdl_guest_load8_checked(gaddr pc, uint64_t address) {
    return gdl_guest_load8_checked_with_state(pc, address, nullptr);
}
extern "C" uint32_t gdl_guest_load32_after_call(gaddr pc, uint64_t address, const gdl_guest_call_state *state) {
    if (!state || state->return_pc != pc) die("LW continuation requires matching callback return PC");
    auto &ctx = g_machine->ctx;
    try {
        return gdl_guest_load32_checked(pc, address);
    } catch (...) {
        // The memory operation already installed CP0 and the exception vector.
        // Restore the pre-LW data registers without overwriting that exception.
        for (unsigned k = 0; k < 32; ++k) {
            ctx.regs[k] = state->gpr[k];
            ctx.fregs[k].u64 = state->fpr[k];
        }
        ctx.hi = state->hi; ctx.lo = state->lo;
        throw;
    }
}
extern "C" uint64_t gdl_guest_fpr_read64(uint32_t reg) {
    if (!g_machine || reg >= 32u) die("guest FPR read without a valid native context/register");
    return *gdl_fpr_u64(&g_machine->ctx, reg);
}
extern "C" void gdl_guest_fpr_write32(uint32_t reg, uint32_t value) {
    gdl_guest_fpr_write_u32(reg, value);
}
extern "C" void gdl_guest_fpr_out_set(uint32_t reg, uint64_t value) {
    if (!g_machine || !g_gpr_output_capture || reg >= 32u)
        die("guest FPR output without an active native capture/register");
    *gdl_fpr_u64(&g_machine->ctx, reg) = value;
    g_gpr_output_capture->fpr_out[reg] = value;
    g_gpr_output_capture->fpr_out_mask |= UINT32_C(1) << reg;
}
// Save-width accumulator (gdl_guest.h, h_savewidth 2026-11-18): callee-saved registers that a routine completed since
// run_c entered the outermost C function word-restored (SW/LW).  run_c returns them sign-extended, as the original.
extern "C" { uint32_t gdl_guest_saved_word = 0; }
// registers a translated routine returned as the sign extension of the value it received (its path ran SW/LW)
static uint32_t saved_word_detect(const uint64_t *before, const recomp_context *ctx) {
    uint32_t mask = 0u;
    for (unsigned k = 16u; k <= 30u; ++k)
        if ((GDL_SAVED_REGS >> k & 1u) && (uint64_t)ctx->regs[k] != before[k] &&
            (uint64_t)ctx->regs[k] == sx((uint32_t)before[k]))
            mask |= UINT32_C(1) << k;
    return mask;
}
struct SavedWordScope {   // run_c: the C tree starts with an empty set; the caller's set is restored on any exit
    uint32_t outer;
    SavedWordScope() : outer(gdl_guest_saved_word) { gdl_guest_saved_word = 0u; }
    ~SavedWordScope() { gdl_guest_saved_word = outer; }
};
extern "C" void gdl_guest_gpr_out_set(uint32_t reg, uint64_t value) {
    if (!g_gpr_output_capture || reg == 0u || reg >= 32u) return;
    g_gpr_output_capture->gpr_out[reg] = value;
    g_gpr_output_capture->gpr_out_mask |= UINT32_C(1) << reg;
}
extern "C" uint64_t gdl_guest_entry_r2(void) {
    return g_gpr_output_capture ? g_gpr_output_capture->entry_v0_64 :
           (g_machine ? (uint64_t)g_machine->ctx.r2 : 0u);
}
struct GprOutputCaptureGuard {
    dv_case *saved;
    dv_test *saved_fp_test;
    uint64_t *saved_read_view;
    uint64_t read_view[32];
    GprOutputCaptureGuard(dv_case *p,dv_test *t)
        : saved(g_gpr_output_capture), saved_fp_test(g_active_fp_test), saved_read_view(g_gpr_read_view) {
        g_gpr_output_capture = p;
        g_active_fp_test = t;
        if (p) std::copy(std::begin(p->entry_gpr),std::end(p->entry_gpr),read_view);
        g_gpr_read_view = p ? read_view : nullptr;
    }
    ~GprOutputCaptureGuard() {
        g_gpr_output_capture = saved;
        g_active_fp_test = saved_fp_test;
        g_gpr_read_view = saved_read_view;
    }
};
void write_case(recomp_context *ctx, const dv_test *t, const dv_case *d) {
    if ((d->gpr_out_mask & t->gpr_out_mask) != t->gpr_out_mask)
        die(std::string(t->name) + " omitted declared volatile GPR outputs");
    for (unsigned k = 1; k < 32; ++k)
        if (t->gpr_out_mask & (UINT32_C(1) << k)) ctx->regs[k] = d->gpr_out[k];
    for (unsigned k = 1; k < 32; ++k)
        if (t->gpr_word_restore & (UINT32_C(1) << k)) ctx->regs[k] = sx((uint32_t)ctx->regs[k]);
    if (t->ret & DV_RET_V0) ctx->r2 = sx(d->v0);
    if (t->ret & DV_RET_V0_64) ctx->r2 = d->v0_64;
    if (t->ret & DV_RET_V1) ctx->r3 = sx(d->v1);
    if (t->ret & DV_RET_F0) ctx->fregs[0].u32l = d->f0;
    if (t->ret & DV_RET_F2) ctx->fregs[2].u32l = d->f2;
    if (t->ret & DV_RET_F1) *gdl_fpr_u32(ctx,1u) = d->f1;
    if (t->ret & DV_RET_D0) ctx->fregs[0].u64 = d->d0;
}
// host MXCSR flags (IE ZE OE UE PE) -> guest FCR31 flag bits (V Z O U I at bits 6..2)
uint32_t guest_flags(uint32_t host) {
    return ((host & 0x01u) << 4) | ((host & 0x04u) << 1) | ((host & 0x08u) >> 1) | ((host & 0x10u) >> 3) | ((host & 0x20u) >> 5);
}

void run_c(gdl::Machine &m, dv_test *t) {
    BridgeUnwindGuard unwind;
    std::fenv_t saved_fenv{};
    if (std::fegetenv(&saved_fenv) != 0)
        die("run_c could not snapshot the caller's floating-point environment");
    const uint32_t caller_mxcsr = _mm_getcsr();
    struct CallerFpRestore {
        std::fenv_t environment;
        uint32_t mxcsr;
        bool active = true;
        ~CallerFpRestore() noexcept {
            if (!active) return;
            if (std::fesetenv(&environment) != 0) std::abort();
            _mm_setcsr(mxcsr);
        }
    } caller_fp{saved_fenv, caller_mxcsr};
    recomp_context *ctx = &m.ctx;
    dv_case c;
    const uint32_t sp = (uint32_t)ctx->r29;
    Bridge saved = g_br;
    const uint32_t saved_flags = g_c_flags, saved_mx = g_c_mxcsr, saved_accrued = g_c_accrued;
    g_c_accrued = 0;
    const char *saved_fn = g_current_fn;
    const uint32_t saved_addr = g_current_addr;
    g_current_addr = t->addr;
    if (t->addr == 0x800D39A4u) {
        if (g_ioasic24_native_frame.active) die("D39A4 entered with a leaked native frame");
        g_ioasic24_native_frame = {};
    }
    if (t->addr == 0x800D3DF0u) g_ioasic18_diagnostic_calls = 0;
    if (t->addr == 0x800D3EE8u) g_ioasic28_dcs_send_calls = 0;
    g_br.frame_floor = g_br.frame_n;
    g_br.guest_sp = sp;
    g_br.bridge_sp = (sp - 0x800u) & ~7u;
    g_br.floor = sp - 0x10000u;
    g_current_fn = t->name;
    read_case(ctx, &c);
    const uint32_t saved_host = g_host_csr;
    g_host_csr = _mm_getcsr();
    g_c_mxcsr = mxcsr_for(ctx->fcr31);
    g_c_flags = 0;
    _mm_setcsr(g_c_mxcsr);
    const auto t0 = std::chrono::steady_clock::now();
    static const char *const ioasic28_trace_path = std::getenv("GDL_IOASIC28_WAIT_TRACE");
    if (t->addr == 0x800D3EE8u && ioasic28_trace_path && *ioasic28_trace_path) {
        FILE *f = std::fopen(ioasic28_trace_path, "ab");
        if (f) {
            std::fprintf(f, "function-enter addr=%08x owner=%08x name=%s depth=%d pc=%08x ra=%08x sp=%08x bridge_sp=%08x frame_n=%u floor=%u\n",
                         t->addr, saved_addr, t->name, g_depth, (uint32_t)ctx->pc,
                         (uint32_t)ctx->r31, (uint32_t)ctx->r29, g_br.bridge_sp,
                         g_br.frame_n, g_br.frame_floor);
            std::fclose(f);
        }
    }
    fifo_mark();
    const int saved_phase = g_phase; g_phase = 1;
    SavedWordScope saved_word_scope;
    { GprOutputCaptureGuard output_capture(&c,t); t->call(&c); }
    const uint32_t saved_word_inner = gdl_guest_saved_word;
    g_phase = saved_phase;
    fifo_flush();
    g_fifo_valid = false;
    if (t->addr == 0x800D3EE8u && ioasic28_trace_path && *ioasic28_trace_path) {
        FILE *f = std::fopen(ioasic28_trace_path, "ab");
        if (f) {
            std::fprintf(f, "function-return addr=%08x owner=%08x name=%s depth=%d pc=%08x ra=%08x sp=%08x bridge_sp=%08x frame_n=%u floor=%u result=%08x calls=%u\n",
                         t->addr, g_current_addr, t->name, g_depth, (uint32_t)ctx->pc,
                         (uint32_t)ctx->r31, (uint32_t)ctx->r29, g_br.bridge_sp,
                         g_br.frame_n, g_br.frame_floor, c.v0, g_ioasic28_dcs_send_calls);
            std::fclose(f);
        }
    }
    const auto t1 = std::chrono::steady_clock::now();
    g_c_flags |= _mm_getcsr() & 0x3du;
    if (std::fesetenv(&saved_fenv) != 0)
        die("run_c could not restore the caller's floating-point environment");
    _mm_setcsr(caller_mxcsr);
    caller_fp.active = false;
    g_host_csr = saved_host;
    if (g_br.frame_n != g_br.frame_floor) die(std::string(t->name) + " returned without gdl_guest_frame_release");
    const uint32_t gf = guest_flags(g_c_flags);
    const uint32_t enables = (ctx->fcr31 >> 7) & 31u;
    if (gf & enables & ~1u) { ++g_enabled_fp_events; ++g_enabled_fp_fn[t->name]; } // the original would have trapped (Inexact excluded)
    ctx->fcr31 |= (gf | g_c_accrued) << 2;   // accrued-only flags join the Flag field, never an event or trap
    g_c_accrued = saved_accrued;
    write_case(ctx, t, &c);
    auto &st = g_fnstats[t->addr];
    const uint32_t saved_applied = saved_word_inner & GDL_SAVED_REGS & ~t->gpr_out_mask;
    for (unsigned k = 16u; k <= 30u; ++k)   // registers the C tree's routines word-restored (gdl_guest.h)
        if (saved_applied >> k & 1u) {
            const uint64_t v = sx((uint32_t)ctx->regs[k]);
            if ((uint64_t)ctx->regs[k] != v) ++st.saved_changed;
            ctx->regs[k] = v;
        }
    if (saved_applied) { ++st.saved_exits; st.saved_mask |= saved_applied; }
    ++st.calls;
    st.host_ns += std::chrono::duration<double, std::nano>(t1 - t0).count();
    g_br = saved;
    g_c_flags = saved_flags; g_c_mxcsr = saved_mx;
    g_current_fn = saved_fn;
    g_current_addr = saved_addr;
    const uint32_t return_reg = t->return_pc_gpr ? t->return_pc_gpr : 31u;
    if (return_reg >= 32u || (t->return_pc_gpr &&
        !(t->gpr_out_mask & (UINT32_C(1) << return_reg))))
        die(std::string(t->name) + " has no declared nonstandard return-register output");
    ctx->pc = (uint32_t)ctx->regs[return_reg];
    unwind.commit();
}

uint64_t g_frame_charge_debt = 0;

// ---- frame-time input tap: G_GAME_TIME as FrameTimeUpdate (0x8006720C) reads it, once per frame.
// Oracle: GDL_LOCKSTEP_TAP_OUT records it; hybrid: GDL_LOCKSTEP_TAP_REPLAY writes the oracle's value
// before FrameTimeUpdate runs (the time input of the frame comes from the event trace).
constexpr uint32_t kFrameTimeUpdate = 0x8006720Cu, kGameTime = 0x8021CF58u;
FILE *g_tap_out = nullptr;
std::vector<uint32_t> g_tap_ref;
size_t g_tap_cursor = 0;
uint64_t g_tap_injected = 0, g_tap_changed = 0;


// ---- exact per-call alignment (M0b) ----
// Event stream in time order. Oracle: E = entry of an intercepted (linked) call, B = start of a guest
// call made from inside the C tree (bridge), R = return of the intercepted call. Each carries the
// absolute cycle count. Folding: a callee entered from inside the C tree that has C (any registered
// thunk) runs as C in the hybrid (direct C call); anything else runs as guest (bridged).
#pragma pack(push, 1)
struct ExactEv { uint8_t kind; uint32_t addr; uint64_t cycles; };
#pragma pack(pop)
FILE *g_exact_rec = nullptr;
bool g_exact_recording = false;
struct XFrame { char kind; uint32_t ret, sp, fn; };
std::vector<XFrame> g_xstack;
std::vector<ExactEv> g_exact_ev;
std::set<uint64_t> g_bridge_seen, g_bridge_in;   // key: (outermost linked caller << 32) | callee
std::set<uint64_t> g_c_direct;                    // (decompiled caller << 32) | callee its C calls by name (GDL_C_DIRECT)
bool g_bridge_loaded = false;
size_t g_exact_cur = 0;
bool g_exact_on = false, g_exact_desync = false;
uint64_t g_exact_burned = 0, g_exact_events = 0, g_exact_mismatch = 0, g_exact_late = 0;
uint32_t g_exact_desync_frame = UINT32_MAX;
std::string g_exact_desync_what;
struct PendingBurn { bool on; uint32_t pc, sp; uint64_t target; } g_entry{false, 0, 0, 0};
// Waiting for the end of a C span (R) or the start of a bridged guest call (B): the oracle's stream may hold
// the work of interrupt handlers that ran inside the span; the hybrid burns to each next event, the interrupt
// fires there, its handler consumes its own events, and the wait resumes at the same pc/sp after the return.
struct PendWait { char kind; uint32_t addr, pc, sp; bool committed; uint64_t target; uint32_t owner; };
struct SkipEntry { bool on; uint32_t pc, sp; uint64_t seq; };   // seq: g_exc_seq when the B was committed
// One entry per bridged callee that is still to be entered: an interrupt taken in the burn before the callee's
// first instruction runs a handler whose own bridged calls add (and consume) entries; a single slot was
// overwritten there and the callee then ran as C (exact alignment lost at frame 66, grConstantColorValue).
std::vector<SkipEntry> g_skipE;
// recently skipped callee entries: an ERET back to one (interrupt taken at its first instruction) skips again; the
// handler's own skipped callees are recorded too, so keep several
struct LastSkip { uint32_t pc, sp; };
LastSkip g_last_skip[32] = {};
unsigned g_last_skip_n = 0;
// Bridge pass (GDL_BRIDGE_OUT): a linked function entered through a guest call made by C runs as guest code, as
// it does in the oracle and in the exact replay (g_skipE). Otherwise the bridge pass runs it as C and records its
// callees' bridges under the wrong owner (the C caller), and the oracle classifies them as C-to-C.
bool g_bridge_guest = false;
struct BridgeTarget { bool on; uint32_t pc, sp; } g_bridge_target{false, 0, 0};   // a bridged callee that is itself linked: B only, no E/R
std::vector<PendWait> g_pends;   // innermost last: an interrupt handler's own spans nest inside the outer wait
inline uint64_t now_cycles(recomp_context *ctx) { return ctx->cycles + ctx->pending_cycles; }
uint64_t g_exact_dbg = 0, g_exact_dbg_from = 0, g_exact_emitted = 0;
std::string xstack_str() {
    std::string r;
    for (auto &f : g_xstack) { char b[40]; std::snprintf(b, sizeof b, " %c%08x/%08x", f.kind, f.ret, f.sp); r += b; }
    return r;
}
void exact_emit(char kind, uint32_t addr, uint64_t cycles) {
    if (g_exact_emitted++ < g_exact_dbg && g_exact_emitted - 1 >= g_exact_dbg_from) std::fprintf(stderr, "XEV %llu %c %08x cyc %llu pc %08x ra %08x depth %zu:%s\n", (unsigned long long)g_exact_emitted - 1, kind, addr,
        (unsigned long long)cycles, g_machine ? (unsigned)g_machine->ctx.pc : 0u, g_machine ? (unsigned)g_machine->ctx.r31 : 0u, g_xstack.size(), xstack_str().c_str());
    ExactEv e{(uint8_t)kind, addr, cycles};
    std::fwrite(&e, sizeof e, 1, g_exact_rec);
}
void exact_record_arrival(recomp_context *ctx, uint32_t pc, uint32_t cpc) {
    const uint32_t sp = (uint32_t)ctx->r29;
    const uint64_t now = now_cycles(ctx);
    bool popped_i = false;
    while (!g_xstack.empty() && g_xstack.back().ret == pc && g_xstack.back().sp == sp) {
        const XFrame f = g_xstack.back();
        g_xstack.pop_back();
        if (f.kind == 'L') exact_emit('R', 0, now);
        if (f.kind == 'I') popped_i = true;
    }
    if (cpc == kVector) {
        if (!g_xstack.empty()) g_xstack.push_back({'I', (uint32_t)ctx->cp0[14], sp, 0});
        return;
    }
    const char top = g_xstack.empty() ? 0 : g_xstack.back().kind;
    const bool call = (uint32_t)ctx->r31 == ctx->previous_pc + 4;
    // an interrupt taken before the first instruction of a call returns to its entry: not a second call
    // (also for a bridged callee, frame G: its re-arrival after the handler is the same guest call, not an entry)
    if (popped_i && (top == 'L' || top == 'G') && g_xstack.back().fn == cpc && g_xstack.back().sp == sp) return;
    if (is_linked(cpc) && g_frame >= g_link_from && (top == 0 || top == 'G' || top == 'I')) {
        g_xstack.push_back({'L', (uint32_t)ctx->r31, sp, cpc});
        exact_emit('E', cpc, now);
    } else if ((top == 'L' || top == 'F') && call) {
        uint32_t owner = 0;
        for (size_t k = g_xstack.size(); k-- > 0;) if (g_xstack[k].kind == 'L') { owner = g_xstack[k].fn; break; }
        bool bridged = g_bridge_loaded ? g_bridge_in.count(((uint64_t)owner << 32) | cpc) != 0 : !g_tests.count(cpc);
        // the innermost C-equivalent frame's C calls this callee by name: direct, not bridged
        if (bridged && g_tests.count(cpc) && g_c_direct.count(((uint64_t)g_xstack.back().fn << 32) | cpc)) bridged = false;
        if (!bridged) g_xstack.push_back({'F', (uint32_t)ctx->r31, sp, cpc});
        else { g_xstack.push_back({'G', (uint32_t)ctx->r31, sp, cpc}); exact_emit('B', cpc, now); }
    }
    if (g_xstack.size() > 4096) { g_xstack.clear(); exact_emit('X', 0, now); }
}
uint32_t g_exact_culprit = 0;
void exact_desync(const char *what, uint32_t addr, uint32_t culprit = 0) {
    if (g_exact_desync) return;
    g_exact_culprit = culprit;
    g_exact_desync = true;
    g_exact_desync_frame = g_frame;
    char b[160];
    std::snprintf(b, sizeof b, "%s at %08x (event %zu of %zu, frame %u)", what, addr, g_exact_cur, g_exact_ev.size(), g_frame);
    g_exact_desync_what = b;
    std::fprintf(stderr, "decomp_link: exact alignment lost: %s culprit=%08x\n", b, culprit);
    if (std::getenv("GDL_EXACT_STOP")) throw gdl::Stop("exact_desync", b, g_machine ? g_machine->ctx.pc : 0, 0);
}
// next event of the expected kind; nullptr (and desync) if the stream disagrees
const ExactEv *exact_next(char kind, uint32_t addr) {
    if (!g_exact_on || g_exact_desync) return nullptr;
    if (g_exact_cur >= g_exact_ev.size()) { exact_desync("stream exhausted", addr); return nullptr; }
    const ExactEv &e = g_exact_ev[g_exact_cur];
    if (e.kind != (uint8_t)kind || (kind != 'R' && e.addr != canon(addr))) {
        ++g_exact_mismatch;
        char w[64];
        std::snprintf(w, sizeof w, "expected %c %08x, hybrid %c", (char)e.kind, e.addr, kind);
        exact_desync(w, addr, canon(addr));
        return nullptr;
    }
    ++g_exact_cur; ++g_exact_events;
    return &e;
}
uint64_t g_xdiag_lo = 0, g_xdiag_hi = 0;   // GDL_XDIAG=LO-HI: diagnostic lines for arrivals/late burns in that cycle window
inline bool xdiag_on(uint64_t c) { return g_xdiag_hi && c >= g_xdiag_lo && c <= g_xdiag_hi; }
void xdiag_line(const char *what, recomp_context *ctx, uint32_t pc, uint64_t extra) {
    std::fprintf(stderr, "XD %s pc %08x cyc %llu x %llu cnt %08x cmp %08x sr %08x cause %08x tirq %d hw %02x ev %zu sp %08x ra %08x\n", what, pc,
                 (unsigned long long)(ctx->cycles + ctx->pending_cycles), (unsigned long long)extra, (unsigned)ctx->cp0[9], (unsigned)ctx->cp0[11],
                 (unsigned)ctx->cp0[12], (unsigned)ctx->cp0[13], (int)ctx->timer_irq, (unsigned)gdl_hardware_irq_lines(), g_exact_cur,
                 (unsigned)ctx->r29, (unsigned)ctx->r31);
}
void exact_burn(recomp_context *ctx, uint32_t pc, uint64_t target) {
    const uint64_t before = now_cycles(ctx);
    if (xdiag_on(before)) xdiag_line(before > target ? "late" : "burn", ctx, pc, target);
    if (before > target) { ++g_exact_late; return; }
    burn_until(ctx, pc, target, nullptr);
    g_exact_burned += now_cycles(ctx) - before;
    g_acc.burned += now_cycles(ctx) - before;
}

void exact_wait(recomp_context *ctx, uint32_t pc) {
    const size_t idx = g_pends.size() - 1;
    while (g_pends.size() == idx + 1) {
        if (g_exact_desync) { g_pends.clear(); return; }
        if (g_pends[idx].committed) {   // resumed after an interrupt inside the final burn
            exact_burn(ctx, pc, g_pends[idx].target);
            g_pends.pop_back();
            return;
        }
        if (g_exact_cur >= g_exact_ev.size()) {
            g_pends.clear();
            const uint64_t now = now_cycles(ctx);
            // A bounded replay may end while its final linked C call is still open.
            // No R event exists for that span; retire only the short tail to the
            // configured cycle stop instead of reporting a false desync.
            if (g_machine && g_machine->cycle_limit &&
                now < g_machine->cycle_limit &&
                g_machine->cycle_limit - now <= 65536u) {
                exact_burn(ctx, pc, g_machine->cycle_limit);
                return;
            }
            exact_desync("stream exhausted while waiting", pc);
            return;
        }
        const ExactEv e = g_exact_ev[g_exact_cur];
        const PendWait w = g_pends[idx];
        const bool mine = (w.kind == 'R' && e.kind == 'R') || (w.kind == 'B' && e.kind == 'B' && e.addr == canon(w.addr));
        if (mine) {
            if (w.kind == 'B') g_skipE.push_back({true, w.pc, w.sp, g_exc_seq});
            g_pends[idx].committed = true;
            g_pends[idx].target = e.cycles;
            ++g_exact_cur; ++g_exact_events;
            exact_burn(ctx, pc, e.cycles);
            g_pends.pop_back();
            return;
        }
        // other events before ours: work of interrupt handlers; burn to the first one, the interrupt fires on the way
        const size_t before = g_exact_cur;
        exact_burn(ctx, pc, e.cycles);
        if (g_exact_cur == before) {
            char b[96];
            std::snprintf(b, sizeof b, "event %c %08x not reached (waiting for %c)", (char)e.kind, e.addr, w.kind);
            const uint32_t culprit = w.kind == 'R' ? w.owner : w.owner;
            g_pends.clear();
            exact_desync(b, pc, culprit);
            return;
        }
    }
}

static unsigned g_ioasic24_raw_depth;
static unsigned g_ioasic24_return_sp_adjust;
struct Ioasic24RawDepth {
    Ioasic24RawDepth() { ++g_ioasic24_raw_depth; ++g_ioasic24_return_sp_adjust; }
    ~Ioasic24RawDepth() { --g_ioasic24_raw_depth; --g_ioasic24_return_sp_adjust; }
};

static unsigned g_ioasic18_poll_depth;
static uint32_t g_ioasic18_poll_head, g_ioasic18_poll_stop;
struct Ioasic18WaitTrace {
    bool active = false;
    uint32_t call = 0, head = 0, stop = 0, frame = 0;
    uint64_t cycles = 0, instructions = 0, count = 0, irq_count = 0, exceptions = 0;
    uint64_t last_resume_exception = 0;
    uint32_t ticks = 0, status = 0;
} g_ioasic18_wait_trace;

struct Ioasic18PollScope {
    uint32_t old_head, old_stop;
    Ioasic18PollScope(uint32_t head, uint32_t stop)
        : old_head(g_ioasic18_poll_head), old_stop(g_ioasic18_poll_stop) {
        if (g_ioasic18_poll_depth) die("nested IOASIC D3DF0 poll scope");
        g_ioasic18_poll_head = head;
        g_ioasic18_poll_stop = stop;
        ++g_ioasic18_poll_depth;
    }
    ~Ioasic18PollScope() {
        --g_ioasic18_poll_depth;
        g_ioasic18_poll_head = old_head;
        g_ioasic18_poll_stop = old_stop;
    }
};

struct Ioasic28RawWait {
    bool active = false;
    uint32_t call = 0, phase = 0, head = 0, stop = 0, frame = 0, status_off = 0, steps = 0;
    uint64_t last_exception = 0;
} g_ioasic28_raw_wait;

struct Ioasic28RawWaitScope {
    Ioasic28RawWaitScope(uint32_t call, uint32_t phase, uint32_t head,
                         uint32_t stop, uint32_t frame, uint32_t status_off) {
        auto &w = g_ioasic28_raw_wait;
        if (w.active) die("nested IOASIC D3EE8 raw poll");
        w = { true, call, phase, head, stop, frame, status_off, 0u, g_exc_seq };
    }
    ~Ioasic28RawWaitScope() { g_ioasic28_raw_wait.active = false; }
};

void ioasic24_frame_trace(const char *event, uint32_t callee) {
    static const char *const path = std::getenv("GDL_IOASIC24_FRAME_TRACE");
    if (!path || !*path || !g_machine) return;
    FILE *f = std::fopen(path, "ab");
    if (!f) return;
    const recomp_context *ctx = &g_machine->ctx;
    const auto &st = g_ioasic24_native_frame;
    std::fprintf(f,
        "%s callee=%08x active=%u entry_sp=%08x frame=%08x bridge_sp=%08x ctx_sp=%08x words=%08x,%08x,%08x,%08x delay_calls=%u tail_returned=%u\n",
        event, callee, st.active ? 1u : 0u, st.entry_sp, st.frame,
        g_br.bridge_sp, (uint32_t)ctx->r29,
        st.active ? rd32(st.frame + 0x10u) : 0u,
        st.active ? rd32(st.frame + 0x14u) : 0u,
        st.active ? rd32(st.frame + 0x18u) : 0u,
        st.active ? rd32(st.frame + 0x1Cu) : 0u,
        st.delay_calls, st.tail_returned ? 1u : 0u);
    std::fflush(f);
    std::fclose(f);
}

uint64_t ioasic18_irq_total() {
    uint64_t total = 0;
    for (uint32_t n : g_acc.irq) total += n;
    return total;
}

void ioasic18_trace(const char *event, uint32_t pc) {
    static const char *const path = std::getenv("GDL_IOASIC18_WAIT_TRACE");
    if (!path || !*path || !g_machine || !g_ioasic18_wait_trace.active) return;
    FILE *f = std::fopen(path, "ab");
    if (!f) return;
    const recomp_context *ctx = &g_machine->ctx;
    const uint32_t ticks = rd32(0x8021D294u);
    const uint32_t status = rd32(g_ioasic18_wait_trace.frame + 0x2Cu);
    const uint64_t irq_count = ioasic18_irq_total();
    std::fprintf(f,
        "%s call=%u pc=%08x head=%08x stop=%08x cycles=%llu dcycles=%llu instructions=%llu dinstructions=%llu count=%llu dcount=%llu ticks=%08x dticks=%u frame_status=%u epc=%08x cause=%08x cp0_status=%08x irq_total=%llu dirq=%llu exceptions=%llu dexceptions=%llu\n",
        event, g_ioasic18_wait_trace.call, pc, g_ioasic18_wait_trace.head, g_ioasic18_wait_trace.stop,
        (unsigned long long)ctx->cycles, (unsigned long long)(ctx->cycles - g_ioasic18_wait_trace.cycles),
        (unsigned long long)ctx->instructions, (unsigned long long)(ctx->instructions - g_ioasic18_wait_trace.instructions),
        (unsigned long long)ctx->cp0[9], (unsigned long long)(ctx->cp0[9] - g_ioasic18_wait_trace.count),
        ticks, (uint32_t)(ticks - g_ioasic18_wait_trace.ticks), status,
        (uint32_t)ctx->cp0[14], (uint32_t)ctx->cp0[13], (uint32_t)ctx->cp0[12],
        (unsigned long long)irq_count,
        (unsigned long long)(irq_count - g_ioasic18_wait_trace.irq_count),
        (unsigned long long)g_exc_seq,
        (unsigned long long)(g_exc_seq - g_ioasic18_wait_trace.exceptions));
    std::fflush(f);
    std::fclose(f);
}

void ioasic28_wait_trace(const char *event, uint32_t call, uint32_t phase,
                         uint32_t pc, uint32_t head, uint32_t stop,
                         uint32_t frame, uint32_t status) {
    static const char *const path = std::getenv("GDL_IOASIC28_WAIT_TRACE");
    if (!path || !*path || !g_machine) return;
    FILE *f = std::fopen(path, "ab");
    if (!f) return;
    const recomp_context *ctx = &g_machine->ctx;
    const uint64_t irq_count = ioasic18_irq_total();
    std::fprintf(f,
        "%s call=%u phase=%u pc=%08x head=%08x stop=%08x frame=%08x status=%08x words24=%08x words2c=%08x words4c=%08x words54=%08x data50=%08x sp=%08x s0=%016llx s1=%016llx s2=%016llx s3=%016llx cycles=%llu instructions=%llu count=%llu epc=%08x cause=%08x cp0_status=%08x irq_total=%llu exceptions=%llu frame_n=%u frame_floor=%u\n",
        event, call, phase, pc, head, stop, frame, status, rd32(frame + 0x24u),
        rd32(frame + 0x2Cu), rd32(frame + 0x4Cu), rd32(frame + 0x54u),
        rd32(frame + 0x50u), (uint32_t)ctx->r29,
        (unsigned long long)ctx->r16, (unsigned long long)ctx->r17,
        (unsigned long long)ctx->r18, (unsigned long long)ctx->r19,
        (unsigned long long)ctx->cycles, (unsigned long long)ctx->instructions,
        (unsigned long long)ctx->cp0[9], (uint32_t)ctx->cp0[14],
        (uint32_t)ctx->cp0[13], (uint32_t)ctx->cp0[12],
        (unsigned long long)irq_count, (unsigned long long)g_exc_seq,
        g_br.frame_n, g_br.frame_floor);
    std::fflush(f);
    std::fclose(f);
}

// ---- generic interrupt wait (r1_lockstep): gdl_guest_idle in any C function ----
// A C wait loop that the original runs as a guest spin (poll a flag that an interrupt handler sets)
// yields here. Guest time passes in a nested dispatch at the pseudo-PC kIdlePc (never executed):
// each arrival charges one NOP and advances devices; an interrupt taken there runs its handler
// with EPC = kIdlePc and returns to it, which ends the wait. The C loop then re-reads its flag.
constexpr uint32_t kIdlePc = 0x80000FE0u;
struct IdleWait { uint64_t seq, start, until; uint32_t sp; };
std::vector<IdleWait> g_idles;
// device accesses as exact events (see dev_observer)
bool g_dev_align = false;      // exact replay with 'D' events in the stream (GDL_EXACT_NO_DEV=1: off)
bool g_idle_exact = false;     // idle_wait_one steps every cycle (device-access alignment burns)
uint64_t g_dev_events = 0, g_dev_late = 0, g_dev_addr_mismatch = 0, g_dev_burned = 0, g_dev_recorded = 0;
uint64_t g_idle_waits = 0, g_idle_cycles = 0;
std::map<std::string, uint64_t> g_idle_fn;
// A C loop that polls a device register passes no guest time, so a register that only changes with
// time (or a timer tick set by an interrupt) never changes. After kHwPollFree device reads without a
// dispatcher arrival, every further read first passes kHwPollCycles of guest time (interrupts may be
// taken there). The original spends that time in its poll loop.
constexpr uint32_t kHwPollFree = 16, kHwPollCycles = 16;
uint64_t g_hwpoll_burns = 0, g_hwpoll_mark = 0; uint32_t g_hwpoll_run = 0;
void idle_wait_one(uint64_t cycles = 0);

constexpr uint64_t kIdleBudget = 2500000000ull;   // 10 s of guest time without an interrupt: stop
constexpr uint64_t kIdleChunk = 32;
// ---- host watchdog (r1_lockstep): a C loop that never yields stops guest time and output ----
// GDL_LINK_WATCHDOG=SECONDS (default 180, 0 = off): when no dispatcher arrival happens for that many
// host seconds, print the running C function and the guest state, then end the process (exit 4).
std::atomic<uint64_t> g_hook_arrivals{0};
volatile uint64_t g_hw_reads = 0; volatile uint32_t g_hw_last = 0;
void write_reports();
uint64_t g_frame_budget = 5000000000ull, g_last_boundary_cycles = 0;
void frame_watchdog(recomp_context *ctx) {
    std::vector<std::pair<uint64_t, uint32_t>> top;
    for (auto &[a, st] : g_fnstats) top.push_back({st.calls, a});
    std::sort(top.rbegin(), top.rend());
    std::string t;
    for (size_t k = 0; k < top.size() && k < 8; ++k) {
        auto it = g_tests.find(top[k].second);
        char b[96]; std::snprintf(b, sizeof b, " %s=%llu", it != g_tests.end() ? it->second->name : "?", (unsigned long long)top[k].first);
        t += b;
    }
    std::fprintf(stderr, "decomp_link: FRAME WATCHDOG no frame boundary for %llu cycles after frame %u (pc %08x ra %08x); most called C:%s\n",
                 (unsigned long long)g_frame_budget, g_frame, (unsigned)ctx->pc, (unsigned)ctx->r31, t.c_str());
    std::fflush(stderr);
    if (const char *d = std::getenv("GDL_LOCKSTEP_DUMP_DIR")) {
        FILE *f = std::fopen((std::string(d) + "/ram_watchdog.bin").c_str(), "wb");
        if (f) { std::fwrite(gdl_ram, 1, kRamBytes, f); std::fclose(f); }
    }
    write_reports();
    std::_Exit(5);
}
void start_sampler() {
    std::thread([] {
        for (;;) {
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
            const int ph = g_phase;
            static const char *names[] = {"guest", "C", "mmio-trap", "idle/poll-burn", "align-burn"};
            std::string k = names[ph < 0 || ph > 4 ? 0 : ph];
            if (ph == 1 || ph == 2 || ph == 3) { k += " "; k += g_current_fn ? g_current_fn : "?"; }
            ++g_samples[k];   // racy map insert from one thread only; read at exit
        }
    }).detach();
}
void start_watchdog() {
    if (const char *w = std::getenv("GDL_LINK_FRAME_BUDGET")) g_frame_budget = std::stoull(w);
    unsigned secs = 180;
    if (const char *w = std::getenv("GDL_LINK_WATCHDOG")) secs = (unsigned)std::stoul(w);
    if (!secs) return;
    std::thread([secs] {
        uint64_t last = g_hook_arrivals.load();
        unsigned still = 0;
        for (;;) {
            std::this_thread::sleep_for(std::chrono::seconds(1));
            const uint64_t now = g_hook_arrivals.load();
            if (now != last) { last = now; still = 0; continue; }
            if (++still < secs) continue;
            recomp_context *ctx = g_machine ? &g_machine->ctx : nullptr;
            std::fprintf(stderr, "decomp_link: WATCHDOG no dispatcher arrival for %u s: C function %s (%08x), frame %u, pc %08x ra %08x sp %08x cycles %llu, idle depth %zu, bridge depth %d, hw reads %llu last %08x\n",
                         secs, g_current_fn ? g_current_fn : "-", g_current_addr, g_frame,
                         ctx ? (unsigned)ctx->pc : 0u, ctx ? (unsigned)ctx->r31 : 0u, ctx ? (unsigned)ctx->r29 : 0u,
                         ctx ? (unsigned long long)(ctx->cycles + ctx->pending_cycles) : 0ull, g_idles.size(), g_depth, (unsigned long long)g_hw_reads, (unsigned)g_hw_last);
            std::fflush(stderr);
            std::_Exit(4);
        }
    }).detach();
}
bool hook(gdl::Machine &m, uint32_t pc) {
    recomp_context *ctx = &m.ctx;
    ++g_hook_arrivals;
    if (xdiag_on(ctx->cycles + ctx->pending_cycles)) xdiag_line("arr", ctx, pc, g_xstack.size());
    if (g_frame_budget && ((g_hook_arrivals.load(std::memory_order_relaxed) & 0xFFFu) == 0) &&
        ctx->cycles + ctx->pending_cycles > g_last_boundary_cycles + g_frame_budget) frame_watchdog(ctx);
    if (!g_tail_stops.empty() && pc == g_tail_stops.back().pc) {
        if ((uint32_t)ctx->r29 != g_tail_stops.back().sp)
            die("tail-called guest target reached caller PC with a different SP");
        nested_return();
    }
    if (pc == kSentinel) nested_return();
    if (pc == kIdlePc && !g_idles.empty()) {
        const IdleWait w = g_idles.back();
        // one NOP of guest time per step; an interrupt leaves through GuestTransfer and its
        // handler returns here (EPC = kIdlePc), which ends the wait
        while (g_exc_seq == w.seq && ctx->cycles + ctx->pending_cycles < w.until) {
            if (ctx->cycles + ctx->pending_cycles - w.start > kIdleBudget)
                die(std::string("gdl_guest_idle: no interrupt within the budget in ") + (g_current_fn ? g_current_fn : "?"));
            gdl_step(ctx, pc, 0u);
            ctx->previous_was_branch = 0;
        }
        nested_return();
    }
    while (!g_pends.empty() && pc == g_pends.back().pc && (uint32_t)ctx->r29 == g_pends.back().sp) exact_wait(ctx, pc);
    const uint32_t cpc = canon(pc);
    if (g_profiling) profile_arrival(ctx, pc, cpc);
    if (g_exact_recording) exact_record_arrival(ctx, pc, cpc);
    /* The C D39A4 setup enters only the raw wait tail here. Interpret that
       interior range one real guest unit at a time so gdl_dispatch can take
       IRQs at the exact PC/EPC and resume the same loop after ERET. */
    if (g_ioasic24_raw_depth && cpc >= 0x800D3A70u && cpc < 0x800D3B08u) {
        gdl::guest_interpret(m.ram.data(), ctx, pc);
        return true;
    }
    if (g_ioasic18_poll_depth && cpc == g_ioasic18_poll_stop) {
        ioasic18_trace("poll-stop", pc);
        nested_return();
    }
    if (g_ioasic18_poll_depth && cpc >= g_ioasic18_poll_head && cpc < g_ioasic18_poll_stop) {
        if (g_ioasic18_wait_trace.active &&
            g_ioasic18_wait_trace.last_resume_exception != g_exc_seq) {
            g_ioasic18_wait_trace.last_resume_exception = g_exc_seq;
            ioasic18_trace("resume", pc);
        }
        gdl::guest_interpret(m.ram.data(), ctx, pc);
        return true;
    }
    if (g_ioasic28_raw_wait.active && cpc == g_ioasic28_raw_wait.stop) {
        const auto &w = g_ioasic28_raw_wait;
        const uint32_t status = rd32(w.frame + w.status_off);
        if (status == 0u) die("D3EE8 raw poll fell through with reply pending");
        ioasic28_wait_trace("ready", w.call, w.phase, pc, w.head, w.stop, w.frame, status);
        nested_return();
    }
    if (g_ioasic28_raw_wait.active && cpc >= g_ioasic28_raw_wait.head &&
        cpc < g_ioasic28_raw_wait.stop) {
        auto &w = g_ioasic28_raw_wait;
        if (g_exc_seq != w.last_exception) {
            w.last_exception = g_exc_seq;
            ioasic28_wait_trace("resume", w.call, w.phase, pc, w.head, w.stop,
                                w.frame, rd32(w.frame + w.status_off));
        }
        if (++w.steps > kIoasic28RawPollBudget) {
            ioasic28_wait_trace("budget", w.call, w.phase, pc, w.head, w.stop,
                                w.frame, rd32(w.frame + w.status_off));
            die("D3EE8 raw poll budget exhausted with reply pending");
        }
        gdl::guest_interpret(m.ram.data(), ctx, pc);
        return true;
    }
    if (cpc == kVector) {
        if (g_ioasic28_raw_wait.active) {
            const auto &w = g_ioasic28_raw_wait;
            ioasic28_wait_trace("vector", w.call, w.phase, pc, w.head, w.stop,
                                w.frame, rd32(w.frame + w.status_off));
        }
        ioasic18_trace("vector", pc);
        ++g_exc_seq;
        const uint32_t cause = (uint32_t)ctx->cp0[13];
        if (((cause >> 2) & 31) == 0) {
            const uint32_t ip = (cause & (uint32_t)ctx->cp0[12] & 0xff00u) >> 8;
            unsigned line = 0;
            for (unsigned b = 7; b > 0; --b) if (ip >> b & 1) { line = b; break; }
            ++g_acc.irq[line];
        } else ++g_acc.other_exc;
        return false;
    }
    if (cpc == kFrameFn && (uint32_t)ctx->r31 - kMainLoop < kMainLoopSize && (uint32_t)ctx->r4 == 1) {
        if (!g_in_boundary) {
            g_in_boundary = true;
            g_pending_delta = 0;
            if (!g_align.empty()) {
                if (g_frame < g_align.size()) g_pending_delta = (int64_t)g_align[g_frame].cycles - (int64_t)(ctx->cycles + ctx->pending_cycles);
                else g_pending_delta = 0;
            }
        }
        if (!g_align.empty() && g_frame < g_align.size()) burn_until(ctx, pc, g_align[g_frame].cycles, &g_acc.burned);
        record_boundary(ctx);
        g_last_boundary_cycles = ctx->cycles + ctx->pending_cycles;
        g_in_boundary = false;
        return false;
    }
    if (cpc == kFrameTimeUpdate && (g_tap_out || !g_tap_ref.empty())) {
        if (g_tap_out) { const uint32_t v = rd32(kGameTime); std::fwrite(&v, 4, 1, g_tap_out); }
        if (g_tap_cursor < g_tap_ref.size()) {
            const uint32_t v = g_tap_ref[g_tap_cursor++];
            if (rd32(kGameTime) != v) ++g_tap_changed;
            wr32(kGameTime, v); ++g_tap_injected;
        }
    }
    if (!g_ifaces.empty() && is_iface(cpc)) {
        // an interrupt taken before the entry's first instruction returns to the entry: one call, not two
        const uint32_t sp = (uint32_t)ctx->r29, ra = (uint32_t)ctx->r31;
        if (!(g_last_tap.pc == cpc && g_last_tap.sp == sp && g_last_tap.ra == ra && g_last_tap.exc != g_exc_seq)) iface_tap(ctx, g_iface_idx[cpc]);
        g_last_tap = {cpc, sp, ra, g_exc_seq};
    }
    // a bridged callee that is itself linked runs as guest code, as in the oracle (its own intercepts nest inside)
    bool skip_e = false;
    for (size_t k = g_skipE.size(); k-- > 0;) {
        if (g_skipE[k].pc == pc && g_skipE[k].sp == (uint32_t)ctx->r29) { skip_e = true; g_skipE.erase(g_skipE.begin() + (long)k); break; }
        // the callee's entry is the next arrival unless an interrupt intervened: an entry left behind without an
        // interrupt since its B is stale (the callee was entered another way) and must not skip a later real E
        if (g_skipE[k].seq == g_exc_seq) g_skipE.erase(g_skipE.begin() + (long)k);
    }
    if (!skip_e && (uint32_t)ctx->previous_instruction == 0x42000018u /* ERET */) {
        for (const LastSkip &l : g_last_skip)
            if (l.pc == pc && l.sp == (uint32_t)ctx->r29) { skip_e = true; break; }
    }
    if (skip_e) g_last_skip[g_last_skip_n++ & 31u] = {pc, (uint32_t)ctx->r29};
    const bool skip_bridge = g_bridge_target.on && pc == g_bridge_target.pc && (uint32_t)ctx->r29 == g_bridge_target.sp;
    if (skip_bridge) { g_bridge_target.on = false; return false; }
    // C wait loops (IDE 0x800F2DDC included) pass guest time through gdl_guest_idle (idle_wait_one); no
    // per-instruction stepper (DECISIONS.md 2026-11-17).
    if (!skip_e && !g_linked.empty() && g_frame >= g_link_from && is_linked(cpc)) {
        dv_test *t = g_linked.at(cpc);
        if (!g_charge.empty()) {
            auto it = g_charge.find(cpc);
            if (it != g_charge.end() && it->second) {
                const uint64_t before = ctx->cycles + ctx->pending_cycles;
                burn_own(ctx, pc, it->second);
                g_acc.burned += ctx->cycles + ctx->pending_cycles - before;
                g_fnstats[cpc].charged += it->second;
            }
        }
        if (g_exact_on && !g_exact_desync) {
            const uint32_t sp = (uint32_t)ctx->r29;
            if (!(g_entry.on && g_entry.pc == pc && g_entry.sp == sp)) {   // not a re-arrival after an interrupt
                const ExactEv *e = exact_next('E', cpc);
                g_entry = {e != nullptr, pc, sp, e ? e->cycles : 0};
            }
            if (g_entry.on) exact_burn(ctx, pc, g_entry.target);
            g_entry.on = false;
        }
        ++g_acc.c_calls;
        const uint32_t ret_sp = (uint32_t)ctx->r29;
        run_c(m, t);
        if (g_exact_on && !g_exact_desync && !skip_e) g_pends.push_back({'R', 0, (uint32_t)ctx->pc, ret_sp, false, 0, t->addr});
        return true;
    }
    return false;
}

std::vector<uint32_t> read_addr_file(const char *path) {
    std::vector<uint32_t> out;
    std::ifstream f(path);
    if (!f) { std::fprintf(stderr, "decomp_link: cannot read %s\n", path); std::exit(3); }
    std::string line;
    while (std::getline(f, line)) {
        auto h = line.find('#');
        if (h != std::string::npos) line.resize(h);
        std::istringstream s(line);
        std::string tok;
        if (!(s >> tok)) continue;
        out.push_back((uint32_t)std::stoul(tok, nullptr, 16));
    }
    return out;
}
void set_bit(std::vector<uint8_t> &bits, uint32_t a) {
    const uint32_t w = (a - 0x80000000u) >> 2;
    bits[w >> 3] |= uint8_t(1u << (w & 7));
}

void write_reports() {
    if (const char *p = std::getenv("GDL_DECOMP_PROFILE_OUT"); p && g_profiling) {
        FILE *f = std::fopen(p, "w");
        if (f) {
            std::fprintf(f, "address,name,calls,total_cycles,mean_cycles,min_cycles,max_cycles\n");
            for (auto &[a, pr] : g_prof) {
                auto it = g_tests.find(a);
                std::fprintf(f, "%08x,%s,%llu,%llu,%.1f,%llu,%llu\n", a, it != g_tests.end() ? it->second->name : "?",
                             (unsigned long long)pr.calls, (unsigned long long)pr.total, pr.calls ? (double)pr.total / pr.calls : 0.0,
                             (unsigned long long)pr.min, (unsigned long long)pr.max);
            }
            std::fprintf(f, "# shadow stack resets %llu\n", (unsigned long long)g_stack_resets);
            std::fclose(f);
        }
    }
    if (const char *p = std::getenv("GDL_DECOMP_STATS")) {
        FILE *f = std::fopen(p, "w");
        if (f) {
            std::fprintf(f, "address,name,calls,charged_cycles,host_ms,saved_word_exits,saved_word_changed,saved_word_mask\n");
            for (auto &[a, s] : g_fnstats) {
                auto it = g_tests.find(a);
                std::fprintf(f, "%08x,%s,%llu,%llu,%.3f,%llu,%llu,%08x\n", a, it != g_tests.end() ? it->second->name : "?", (unsigned long long)s.calls,
                             (unsigned long long)s.charged, s.host_ns / 1e6, (unsigned long long)s.saved_exits,
                             (unsigned long long)s.saved_changed, (unsigned)s.saved_mask);
            }
            std::fprintf(f, "# count reads replayed %llu, pc mismatch %llu, beyond oracle %llu; first mismatch frame %u pc %08x (oracle pc %08x)\n",
                         (unsigned long long)g_count_replayed, (unsigned long long)g_count_mismatch, (unsigned long long)g_count_missing,
                         g_count_first_mismatch_frame, g_count_first_mismatch_pc, g_count_first_mismatch_ref_pc);
            std::fprintf(f, "# frame-time tap: injected %llu, changed %llu\n", (unsigned long long)g_tap_injected, (unsigned long long)g_tap_changed);
            std::fprintf(f, "# frames %u; C calls that raised a guest-enabled FP exception: %llu\n", g_frame, (unsigned long long)g_enabled_fp_events);
            for (auto &[n, k] : g_enabled_fp_fn) std::fprintf(f, "# enabled-fp %s %llu\n", n.c_str(), (unsigned long long)k);
            { std::vector<std::pair<uint64_t, std::string>> v; for (auto &[k, n] : g_samples) v.push_back({n, k}); std::sort(v.rbegin(), v.rend());
              for (size_t i = 0; i < v.size() && i < 25; ++i) std::fprintf(f, "# sample %llu %s\n", (unsigned long long)v[i].first, v[i].second.c_str()); }
            std::fprintf(f, "# shadow FIFO: words %llu flushes %llu\n", (unsigned long long)g_fifo_words, (unsigned long long)g_fifo_flushes);
            std::fprintf(f, "# MMIO through the RAM view: reads %llu writes %llu\n", (unsigned long long)g_mmio_reads, (unsigned long long)g_mmio_writes);
            for (auto &[n, k] : g_mmio_fn) std::fprintf(f, "# mmio %s %llu\n", n.c_str(), (unsigned long long)k);
            std::fprintf(f, "# generic idle waits %llu, cycles %llu; device poll burns %llu\n", (unsigned long long)g_idle_waits, (unsigned long long)g_idle_cycles, (unsigned long long)g_hwpoll_burns);
            for (auto &[n, k] : g_idle_fn) std::fprintf(f, "# idle %s %llu\n", n.c_str(), (unsigned long long)k);
            std::fclose(f);
        }
    }
    if (const char *p = std::getenv("GDL_CLOCK_CENSUS"); p && g_census_on) {
        FILE *f = std::fopen(p, "w");
        if (f) {
            std::fprintf(f, "pc,caller,bridged,exl,class,stream,reads,frames,first_frame,last_frame\n");
            for (auto &[k, v] : g_census)
                std::fprintf(f, "%08x,%08x,%u,%u,%c,%u,%llu,%u,%u,%u\n", k.pc, k.caller, k.bridged, k.exl, v.cls, v.stream, (unsigned long long)v.reads, v.frames, v.first, v.last);
            std::fclose(f);
        }
    }
    if (g_clock_on || g_check_frames) {
        FILE *f = stderr;
        if (const char *p = std::getenv("GDL_CLOCK_REPORT")) if (FILE *g = std::fopen(p, "w")) f = g;
        std::fprintf(f, "CLOCK live reads %llu, offset reads %llu\n", (unsigned long long)g_clock_live, (unsigned long long)g_clock_offset_reads);
        for (auto &[s, st] : g_clock_stats)
            std::fprintf(f, "CLOCK stream %u reads %llu replayed %llu changed %llu extra %llu (first frame %d) missing %llu (first frame %d)\n", s,
                         (unsigned long long)st.reads, (unsigned long long)st.replayed, (unsigned long long)st.changed, (unsigned long long)st.extra,
                         (int)st.first_extra, (unsigned long long)st.missing, (int)st.first_missing);
        if (g_check_frames)
        {
            std::fprintf(f, "LOCKSTEP CHECK frames %u (oracle %u): differing %u, first %d; dumped frames", g_frame, g_check_frames, g_check_diff_frames, (int)g_check_first);
            for (uint32_t d : g_check_dump_list) std::fprintf(f, " %u", d);
            std::fprintf(f, "\n");
        }
        if (f != stderr) std::fclose(f);
    }
    if (g_exact_on) {
        FILE *f = stderr;
        if (const char *p = std::getenv("GDL_CLOCK_REPORT")) if (FILE *g = std::fopen(p, "a")) f = g;
        std::fprintf(f, "NESTED returns by longjmp %llu, by exception %llu\n", (unsigned long long)g_nret_fast, (unsigned long long)g_nret_slow);
        std::fprintf(f, "EXACT device accesses aligned %llu (late %llu, address differs %llu, cycles passed %llu)\n", (unsigned long long)g_dev_events,
                     (unsigned long long)g_dev_late, (unsigned long long)g_dev_addr_mismatch, (unsigned long long)g_dev_burned);
        std::fprintf(f, "EXACT events consumed %llu of %zu, burned %llu cycles, late arrivals %llu, mismatches %llu, desync %s\n",
                     (unsigned long long)g_exact_events, g_exact_ev.size(), (unsigned long long)g_exact_burned,
                     (unsigned long long)g_exact_late, (unsigned long long)g_exact_mismatch,
                     g_exact_desync ? g_exact_desync_what.c_str() : "no");
        if (f != stderr) std::fclose(f);
    }
    if (const char *p = std::getenv("GDL_BRIDGE_OUT"); p && *p) {
        if (FILE *f = std::fopen(p, "w")) {
            for (uint64_t a : g_bridge_seen) std::fprintf(f, "%08x %08x\n", (uint32_t)(a >> 32), (uint32_t)a);
            std::fclose(f);
        }
    }
    if (g_exact_rec) { std::fclose(g_exact_rec); g_exact_rec = nullptr; }
    if (g_clock_rec) { std::fclose(g_clock_rec); g_clock_rec = nullptr; }
    if (g_iface_out) { std::fclose(g_iface_out); g_iface_out = nullptr; }
    if (g_iface_log) { std::fclose(g_iface_log); g_iface_log = nullptr; }
    if (g_trace) { std::fclose(g_trace); g_trace = nullptr; }
    if (g_count_out) { std::fclose(g_count_out); g_count_out = nullptr; }
    if (g_tap_out) { std::fclose(g_tap_out); g_tap_out = nullptr; }
}

// Guest RAM with 512 MiB of reserved (inaccessible) address space behind it: a C
// function that dereferences a hardware address (the Voodoo FIFO window, I/O)
// through GPTR faults here instead of writing into host memory.
// ---- MMIO through the RAM view (r1_lockstep) ----
// Readable C reaches guest memory through GVAR/GPTR (host gdl_ram + physical address). In the
// original the same load or store to a device window (Voodoo registers, the Glide command FIFO
// aperture, I/O ASIC) is an uncached MMIO access. gdl_ram reserves 512 MiB with only RAM committed,
// so such an access faults here; the handler decodes the faulting x86 move, performs it on the
// machine's bus at the same guest address (KSEG1 view), and resumes after the instruction. Only plain
// moves are emulated; anything else stops with the instruction bytes printed.
struct X86Mov { int len; bool store; int size; int kind; int reg; bool imm; uint64_t immv; bool sx; int dst; };
// kind: 0 GPR, 1 XMM low lanes
bool decode_mov(const uint8_t *ip, X86Mov &m) {
    const uint8_t *p = ip;
    bool opsz = false, rep3 = false, rep2 = false; uint8_t rex = 0;
    for (int k = 0; k < 4; ++k) {
        if (*p == 0x66) { opsz = true; ++p; } else if (*p == 0xF3) { rep3 = true; ++p; } else if (*p == 0xF2) { rep2 = true; ++p; }
        else if (*p == 0x2E || *p == 0x3E) { ++p; } else break;
    }
    if ((*p & 0xF0) == 0x40) rex = *p++;
    const bool W = rex & 8, R = rex & 4;
    uint8_t op = *p++;
    bool twobyte = false;
    if (op == 0x0F) { twobyte = true; op = *p++; }
    m = X86Mov{}; m.kind = 0;
    int gsize = W ? 8 : (opsz ? 2 : 4);
    if (!twobyte) {
        switch (op) {
        case 0x8B: m.store = false; m.size = gsize; m.dst = gsize == 2 ? 16 : gsize * 8; break;
        case 0x89: m.store = true; m.size = gsize; break;
        case 0x8A: m.store = false; m.size = 1; m.dst = 8; break;
        case 0x88: m.store = true; m.size = 1; break;
        case 0xC7: m.store = true; m.size = gsize; m.imm = true; break;
        case 0xC6: m.store = true; m.size = 1; m.imm = true; break;
        case 0x63: if (!W) return false; m.store = false; m.size = 4; m.sx = true; m.dst = 64; break;
        default: return false;
        }
    } else {
        switch (op) {
        case 0xB6: m.dst = W ? 64 : 32; m.store = false; m.size = 1; break;
        case 0xB7: m.dst = W ? 64 : 32; m.store = false; m.size = 2; break;
        case 0xBE: m.dst = W ? 64 : 32; m.store = false; m.size = 1; m.sx = true; break;
        case 0xBF: m.dst = W ? 64 : 32; m.store = false; m.size = 2; m.sx = true; break;
        case 0x6E: if (!opsz) return false; m.kind = 1; m.store = false; m.size = W ? 8 : 4; break;
        case 0x7E: if (opsz) { m.kind = 1; m.store = true; m.size = W ? 8 : 4; break; }
                   if (rep3) { m.kind = 1; m.store = false; m.size = 8; break; } return false;
        case 0xD6: if (!opsz) return false; m.kind = 1; m.store = true; m.size = 8; break;
        case 0x10: if (rep3) { m.kind = 1; m.store = false; m.size = 4; break; } if (rep2) { m.kind = 1; m.store = false; m.size = 8; break; } return false;
        case 0x11: if (rep3) { m.kind = 1; m.store = true; m.size = 4; break; } if (rep2) { m.kind = 1; m.store = true; m.size = 8; break; } return false;
        default: return false;
        }
    }
    const uint8_t modrm = *p++;
    const int mod = modrm >> 6, rm = modrm & 7;
    m.reg = ((modrm >> 3) & 7) | (R ? 8 : 0);
    if (m.kind == 0 && m.size == 1 && !rex && m.reg >= 4 && m.reg < 8 && !twobyte) m.reg += 16;   // AH..BH
    if (mod == 3) return false;
    if (rm == 4) { const uint8_t sib = *p++; if (mod == 0 && (sib & 7) == 5) p += 4; }
    else if (mod == 0 && rm == 5) p += 4;   // RIP-relative: never a guest window
    if (mod == 1) p += 1; else if (mod == 2) p += 4;
    if (m.imm) {
        if (m.size == 1) { m.immv = *p; p += 1; }
        else if (m.size == 2) { uint16_t v; std::memcpy(&v, p, 2); m.immv = v; p += 2; }
        else { int32_t v; std::memcpy(&v, p, 4); m.immv = (uint64_t)(int64_t)v; p += 4; }
    }
    m.len = (int)(p - ip);
    return true;
}
DWORD64 *gpr_slot(CONTEXT *c, int r) { return &c->Rax + (r & 15); }
LONG mmio_emulate(EXCEPTION_POINTERS *e, uint32_t phys) {
    struct PhaseGuard { int s; PhaseGuard() : s(g_phase) { g_phase = 2; } ~PhaseGuard() { g_phase = s; } } phase_guard;
    CONTEXT *c = e->ContextRecord;
    const uint8_t *ip = (const uint8_t *)c->Rip;
    X86Mov m;
    if (!decode_mov(ip, m) || !g_machine) return EXCEPTION_CONTINUE_SEARCH;
    const uint32_t ga = 0xA0000000u | phys;
    try {
        fifo_flush();
        if (m.store) {
            uint64_t v;
            if (m.imm) v = m.immv;
            else if (m.kind == 1) { std::memcpy(&v, &c->Xmm0 + m.reg, 8); }
            else if (m.reg >= 16) v = (*gpr_slot(c, m.reg - 16) >> 8) & 0xFF;
            else v = *gpr_slot(c, m.reg);
            if (m.size < 8) v &= (1ull << (8 * m.size)) - 1;
            g_machine->write(ga, (unsigned)m.size, v);
            ++g_mmio_writes;
            static long trace_left = std::getenv("GDL_MMIO_TRACE") ? std::atol(std::getenv("GDL_MMIO_TRACE")) : 0;
            if (trace_left > 0) {
                const uint32_t fp = fifo_ptr();
                const int64_t d = (int64_t)phys - (int64_t)fp;
                if (d < 0 || d > 0x400) {   // not within a packet ahead of the FIFO pointer
                    --trace_left;
                    std::fprintf(stderr, "MMIO-TRACE w phys %08x size %d value %08llx fifo_ptr %08x delta %lld fn %s frame %u\n", phys, m.size,
                                 (unsigned long long)v, fp, (long long)d, g_current_fn ? g_current_fn : "?", g_frame);
                }
            }
        } else {
            uint64_t v = g_machine->read(ga, (unsigned)m.size);
            if (m.size < 8) v &= (1ull << (8 * m.size)) - 1;
            if (m.kind == 1) {
                M128A x{}; std::memcpy(&x, &v, 8);
                std::memcpy(&c->Xmm0 + m.reg, &x, 16);   // movd/movq/movss/movsd loads clear the rest
            } else {
                if (m.sx) { if (m.size == 1) v = (uint64_t)(int64_t)(int8_t)v; else if (m.size == 2) v = (uint64_t)(int64_t)(int16_t)v; else v = (uint64_t)(int64_t)(int32_t)v; }
                DWORD64 *d = gpr_slot(c, m.reg >= 16 ? m.reg - 16 : m.reg);
                if (m.reg >= 16) *d = (*d & ~0xFF00ull) | ((v & 0xFF) << 8);
                else if (m.dst == 8) *d = (*d & ~0xFFull) | (v & 0xFF);
                else if (m.dst == 16) *d = (*d & ~0xFFFFull) | (v & 0xFFFF);
                else if (m.dst == 32) *d = v & 0xFFFFFFFFull;
                else *d = v;
            }
            ++g_mmio_reads;
        }
    } catch (...) {
        std::fprintf(stderr, "decomp_link: MMIO emulation at guest 0x%08x stopped the machine in C function %s\n", ga, g_current_fn ? g_current_fn : "?");
        std::fflush(stderr); write_reports(); TerminateProcess(GetCurrentProcess(), 4);
    }
    ++g_mmio_fn[g_current_fn ? g_current_fn : "?"];
    c->Rip += (DWORD64)m.len;
    return EXCEPTION_CONTINUE_EXECUTION;
}
LONG CALLBACK guard_handler(EXCEPTION_POINTERS *e) {
    if (e->ExceptionRecord->ExceptionCode == EXCEPTION_ACCESS_VIOLATION && gdl_ram && e->ExceptionRecord->NumberParameters >= 2) {
        const uint8_t *a = (const uint8_t *)e->ExceptionRecord->ExceptionInformation[1];
        if (a >= gdl_ram + kRamBytes && a < gdl_ram + 0x20000000u) {
            static const bool strict = std::getenv("GDL_MMIO_STRICT") != nullptr;   // launch switch: once, not per MMIO fault
            if (!strict) {
                const LONG r = mmio_emulate(e, (uint32_t)(a - gdl_ram));
                if (r == EXCEPTION_CONTINUE_EXECUTION) return r;
                const uint8_t *ip = (const uint8_t *)e->ContextRecord->Rip;
                std::fprintf(stderr, "decomp_link: MMIO access not emulated, x86 bytes %02x %02x %02x %02x %02x %02x %02x %02x\n",
                             ip[0], ip[1], ip[2], ip[3], ip[4], ip[5], ip[6], ip[7]);
            }
            std::fprintf(stderr, "decomp_link: C function %s accessed guest physical 0x%08llx outside RAM (hardware window); exclude it\n",
                         g_current_fn ? g_current_fn : "?", (unsigned long long)(a - gdl_ram));
            std::fflush(stderr);
            write_reports();
            TerminateProcess(GetCurrentProcess(), 4);
        }
    }
    return EXCEPTION_CONTINUE_SEARCH;
}

// MMIO through the RAM view (guard_handler) needs guest RAM followed by an inaccessible 512 MiB region. The
// operator new override below provides it when RAM comes from operator new; the runtime's guest-RAM allocator
// (VirtualAlloc of exactly the RAM size) does not, so reserve whatever part of the tail is free, and refuse to
// link C when another allocation lives there (its memory would be read/written instead of the device).
bool ensure_ram_tail_reserved() {
    uint8_t *p = gdl_ram + kRamBytes, *const end = gdl_ram + 0x20000000u;
    while (p < end) {
        MEMORY_BASIC_INFORMATION mi;
        if (!VirtualQuery(p, &mi, sizeof mi)) return false;
        uint8_t *rend = (uint8_t *)mi.BaseAddress + mi.RegionSize;
        if (rend > end) rend = end;
        if (mi.State == MEM_FREE) {
            if (VirtualAlloc(p, (SIZE_T)(rend - p), MEM_RESERVE, PAGE_NOACCESS) != p) return false;
        } else if (!(mi.State == MEM_RESERVE && mi.AllocationBase == (void *)gdl_ram)) {
            std::fprintf(stderr, "decomp_link: guest physical 0x%08llx (behind RAM) is used by another allocation\n",
                         (unsigned long long)(p - gdl_ram));
            return false;
        }
        p = rend;
    }
    return true;
}

void attach(gdl::Machine &m) {
    g_machine = &m;
    gdl_ram = m.ram.data();
    g_native_c = std::getenv("GDL_NATIVE_C") && std::string(std::getenv("GDL_NATIVE_C")) == "1";
    gdl_native_services_set_enabled(g_native_c);
    const char *set = std::getenv("GDL_DECOMP_LINK_SET");
    const char *prof = std::getenv("GDL_DECOMP_PROFILE_SET");
    const char *out = std::getenv("GDL_LOCKSTEP_OUT");
    const bool want = g_native_c || (set && *set) || (prof && *prof) || (out && *out) || std::getenv("GDL_DECOMP_HOOK") || std::getenv("GDL_LOCKSTEP_COUNT_OUT")
                      || std::getenv("GDL_CLOCK_CENSUS") || std::getenv("GDL_CLOCK_REC") || std::getenv("GDL_IFACE_SET");
    if (!want) return;
    if (!ensure_ram_tail_reserved()) {
        std::fprintf(stderr, "decomp_link: cannot reserve the 512 MiB region behind guest RAM (MMIO through the RAM view)\n");
        std::exit(3);
    }
    g_linked_bits.assign(kRamBytes / 32, 0);
    g_prof_bits.assign(kRamBytes / 32, 0);
    if (set && *set) {
        for (uint32_t a : read_addr_file(set)) {
            auto it = g_tests.find(a);
            if (it == g_tests.end()) { std::fprintf(stderr, "decomp_link: %08x has no C thunk; skipped\n", a); continue; }
            g_linked[a] = it->second;
            set_bit(g_linked_bits, a);
        }
    }
    if (g_native_c) {
        for (const auto &[address, test] : g_tests) {
            g_linked[address] = test;
            set_bit(g_linked_bits, address);
        }
        if (g_tests.empty())
            die("native C mode has no registered readable functions");
    }
    if (prof && *prof) {
        for (uint32_t a : read_addr_file(prof)) set_bit(g_prof_bits, a);
        g_profiling = true;
    }
    if (const char *mk = std::getenv("GDL_LOCKSTEP_MASK"); mk && *mk) {
        std::ifstream f(mk);
        if (!f) { std::fprintf(stderr, "decomp_link: cannot read %s\n", mk); std::exit(3); }
        std::string line;
        uint32_t crc = 0x12345678u;
        while (std::getline(f, line)) {
            auto h = line.find('#');
            if (h != std::string::npos) line.resize(h);
            std::istringstream ls(line);
            std::string a, b;
            if (!(ls >> a >> b)) continue;
            const uint32_t lo = (uint32_t)std::stoul(a, nullptr, 16) & 0x1FFFFFFFu, hi = (uint32_t)std::stoul(b, nullptr, 16) & 0x1FFFFFFFu;
            g_mask.push_back({lo, hi});
            crc = mix(mix(crc, lo), hi);
        }
        g_mask_crc = crc;
    }
    if (out && *out) {
        g_trace = std::fopen(out, "wb");
        if (!g_trace) { std::fprintf(stderr, "decomp_link: cannot write %s\n", out); std::exit(3); }
        const char magic[8] = {'G', 'D', 'L', 'L', 'O', 'C', 'K', '2'};
        std::fwrite(magic, 1, 8, g_trace);
        const uint32_t hdr[3] = {(uint32_t)sizeof(FrameRec), kPages, g_mask_crc};
        std::fwrite(hdr, sizeof hdr, 1, g_trace);
    }
    auto load_trace = [](const char *a, std::vector<FrameRec> *recs, std::vector<uint32_t> *pg, uint32_t *crc) {
        FILE *f = std::fopen(a, "rb");
        if (!f) { std::fprintf(stderr, "decomp_link: cannot read %s\n", a); std::exit(3); }
        char magic[8]; uint32_t hdr[3] = {0, 0, 0};
        if (std::fread(magic, 1, 8, f) != 8 || std::memcmp(magic, "GDLLOCK", 7) != 0) { std::fprintf(stderr, "decomp_link: bad trace %s\n", a); std::exit(3); }
        const unsigned nh = magic[7] == '2' ? 3 : 2;
        if (std::fread(hdr, 4, nh, f) != nh || hdr[0] != sizeof(FrameRec) || hdr[1] != kPages) { std::fprintf(stderr, "decomp_link: bad trace %s\n", a); std::exit(3); }
        if (crc) *crc = hdr[2];
        FrameRec r;
        static uint32_t pages[kPages];
        while (std::fread(&r, sizeof r, 1, f) == 1 && std::fread(pages, sizeof pages, 1, f) == 1) {
            if (recs) recs->push_back(r);
            if (pg) pg->insert(pg->end(), pages, pages + kPages);
        }
        std::fclose(f);
    };
    if (const char *a = std::getenv("GDL_LOCKSTEP_ALIGN"); a && *a) load_trace(a, &g_align, nullptr, nullptr);
    if (const char *a = std::getenv("GDL_LOCKSTEP_CHECK"); a && *a) {
        uint32_t crc = 0;
        load_trace(a, nullptr, &g_check_pages, &crc);
        if (crc != g_mask_crc) { std::fprintf(stderr, "decomp_link: %s was recorded with a different GDL_LOCKSTEP_MASK\n", a); std::exit(3); }
        g_check_frames = (uint32_t)(g_check_pages.size() / kPages);
        g_check_stop = std::getenv("GDL_LOCKSTEP_CHECK_STOP") != nullptr;
        if (const char *d = std::getenv("GDL_LOCKSTEP_CHECK_DUMPS")) g_check_max_dumps = (uint32_t)std::stoul(d);
    }
    // clock service
    if (const char *c = std::getenv("GDL_CLOCK_SITES"); c && *c) {
        std::ifstream f(c);
        if (!f) { std::fprintf(stderr, "decomp_link: cannot read %s\n", c); std::exit(3); }
        std::string line;
        while (std::getline(f, line)) {
            auto h = line.find('#');
            if (h != std::string::npos) line.resize(h);
            std::istringstream ls(line);
            std::string lo, hi, cls, stream, name;
            if (!(ls >> lo >> hi >> cls >> stream)) continue;
            ls >> name;
            g_sites.push_back({(uint32_t)std::stoul(lo, nullptr, 16), (uint32_t)std::stoul(hi, nullptr, 16), cls[0], (uint16_t)std::stoul(stream), name});
        }
        g_clock_on = true;
    }
    if (const char *c = std::getenv("GDL_CLOCK_DEFAULT"); c && *c) { g_clock_default = c[0]; g_clock_on = true; }
    if (const char *c = std::getenv("GDL_CLOCK_REC"); c && *c) { g_clock_rec = std::fopen(c, "wb"); g_clock_on = true; }
    if (const char *c = std::getenv("GDL_CLOCK_CENSUS"); c && *c) { g_census_on = true; g_clock_on = true; }
    if (const char *c = std::getenv("GDL_CLOCK_REPLAY"); c && *c) {
        FILE *f = std::fopen(c, "rb");
        if (!f) { std::fprintf(stderr, "decomp_link: cannot read %s\n", c); std::exit(3); }
        ClockRec r;
        while (std::fread(&r, sizeof r, 1, f) == 1) {
            auto &v = g_clock_ref[((uint64_t)r.frame << 16) | r.stream];
            if (v.empty()) g_clock_ref_frames[r.frame].push_back(r.stream);
            v.push_back(r.value);
        }
        std::fclose(f);
        g_clock_on = true;
    }
    // interface taps
    if (const char *c = std::getenv("GDL_IFACE_SET"); c && *c) {
        std::ifstream f(c);
        if (!f) { std::fprintf(stderr, "decomp_link: cannot read %s\n", c); std::exit(3); }
        g_iface_bits.assign(kRamBytes / 32, 0);
        std::string line;
        while (std::getline(f, line)) {
            auto h = line.find('#');
            if (h != std::string::npos) line.resize(h);
            std::istringstream ls(line);
            std::string a, name, spec;
            if (!(ls >> a >> name)) continue;
            ls >> spec;
            const uint32_t addr = (uint32_t)std::stoul(a, nullptr, 16);
            if (g_iface_idx.count(addr)) continue;
            g_iface_idx[addr] = (uint32_t)g_ifaces.size();
            g_ifaces.push_back({addr, name, spec});
            set_bit(g_iface_bits, addr);
        }
        g_ifacc.assign(g_ifaces.size(), IfAcc{0, 0});
        if (const char *o = std::getenv("GDL_IFACE_OUT"); o && *o) {
            g_iface_out = std::fopen(o, "wb");
            const char magic[8] = {'G', 'D', 'L', 'I', 'F', 'A', 'C', '1'};
            std::fwrite(magic, 1, 8, g_iface_out);
            const uint32_t n = (uint32_t)g_ifaces.size();
            std::fwrite(&n, 4, 1, g_iface_out);
            for (auto &i : g_ifaces) { std::fwrite(&i.addr, 4, 1, g_iface_out); char nm[48] = {}; std::strncpy(nm, i.name.c_str(), 47); std::fwrite(nm, 1, 48, g_iface_out); }
        }
        if (const char *o = std::getenv("GDL_IFACE_LOG"); o && *o) {
            g_iface_log = std::fopen(o, "w");
            if (const char *r = std::getenv("GDL_IFACE_LOG_FRAMES")) { std::sscanf(r, "%u-%u", &g_iface_log_lo, &g_iface_log_hi); }
            else g_iface_log_hi = UINT32_MAX;
        }
    }
    if (const char *c = std::getenv("GDL_DECOMP_CHARGE"); c && *c) {
        std::ifstream f(c);
        std::string line;
        std::getline(f, line);
        while (std::getline(f, line)) {
            if (line.empty() || line[0] == '#') continue;
            std::istringstream s(line);
            std::string addr, name, calls, total, mean;
            std::getline(s, addr, ','); std::getline(s, name, ','); std::getline(s, calls, ','); std::getline(s, total, ','); std::getline(s, mean, ',');
            const double mv = std::stod(mean);
            g_charge[(uint32_t)std::stoul(addr, nullptr, 16)] = (uint64_t)(mv + 0.5);
        }
    }
    if (const char *d = std::getenv("GDL_LOCKSTEP_DUMP")) {
        std::stringstream s(d); std::string tok;
        while (std::getline(s, tok, ',')) if (!tok.empty()) g_dump_frames.insert((uint32_t)std::stoul(tok));
    }
    if (const char *d = std::getenv("GDL_LOCKSTEP_DUMP_DIR")) g_dump_dir = d;
    if (const char *d = std::getenv("GDL_LOCKSTEP_DEAD_STACK_LO")) g_dead_lo = (uint32_t)std::stoul(d, nullptr, 16);
    if (const char *d = std::getenv("GDL_LOCKSTEP_STOP_AFTER")) g_stop_after = (uint32_t)std::stoul(d);
    if (const char *c = std::getenv("GDL_LOCKSTEP_COUNT_OUT"); c && *c) g_count_out = std::fopen(c, "wb");
    if (const char *c = std::getenv("GDL_LOCKSTEP_COUNT_REPLAY"); c && *c) {
        FILE *f = std::fopen(c, "rb");
        if (!f) { std::fprintf(stderr, "decomp_link: cannot read %s\n", c); std::exit(3); }
        CountRec r;
        while (std::fread(&r, sizeof r, 1, f) == 1) g_count_ref[((uint64_t)r.frame << 32) | r.ra].push_back(r);
        std::fclose(f);
    }
    if (g_count_out || !g_count_ref.empty() || g_clock_on) m.count_read_hook = count_hook;
    if (const char *c = std::getenv("GDL_EXACT_REC"); c && *c) {
        g_exact_rec = std::fopen(c, "wb");
        g_exact_recording = g_exact_rec != nullptr;
        if (const char *d = std::getenv("GDL_EXACT_DEBUG")) g_exact_dbg = std::stoull(d);
        if (const char *d = std::getenv("GDL_EXACT_DEBUG_FROM")) g_exact_dbg_from = std::stoull(d);
        g_linked.clear();   // the set names the hybrid's intercepts; the oracle runs everything recompiled
    }
    if (const char *c = std::getenv("GDL_LINK_FROM_FRAME"); c && *c) g_link_from = (uint32_t)std::stoul(c);
    if (const char *c = std::getenv("GDL_C_DIRECT"); c && *c) {
        if (FILE *f = std::fopen(c, "r")) {
            char line[256];
            while (std::fgets(line, sizeof line, f)) {
                unsigned a = 0, b = 0;
                if (line[0] != '#' && std::sscanf(line, "%x %x", &a, &b) == 2) g_c_direct.insert(((uint64_t)a << 32) | b);
            }
            std::fclose(f);
        } else die(std::string("cannot read GDL_C_DIRECT ") + c);
    }
    if (const char *c = std::getenv("GDL_XDIAG"); c && *c) std::sscanf(c, "%llu-%llu", (unsigned long long *)&g_xdiag_lo, (unsigned long long *)&g_xdiag_hi);
    if (const char *c = std::getenv("GDL_BRIDGE_IN"); c && *c) {
        std::ifstream f(c);
        std::string line;
        while (std::getline(f, line)) {
            std::istringstream ls(line);
            std::string a, b;
            if (!(ls >> a >> b)) continue;
            g_bridge_in.insert(((uint64_t)std::stoul(a, nullptr, 16) << 32) | (uint32_t)std::stoul(b, nullptr, 16));
        }
        g_bridge_loaded = true;
    }
    if (const char *c = std::getenv("GDL_EXACT_REPLAY"); c && *c) {
        FILE *f = std::fopen(c, "rb");
        if (!f) { std::fprintf(stderr, "decomp_link: cannot read %s\n", c); std::exit(3); }
        ExactEv e;
        while (std::fread(&e, sizeof e, 1, f) == 1) g_exact_ev.push_back(e);
        std::fclose(f);
        g_exact_on = true;
    }
    if (const char *c = std::getenv("GDL_LOCKSTEP_TAP_OUT"); c && *c) g_tap_out = std::fopen(c, "wb");
    if (const char *c = std::getenv("GDL_LOCKSTEP_TAP_REPLAY"); c && *c) {
        FILE *f = std::fopen(c, "rb");
        uint32_t v;
        while (f && std::fread(&v, 4, 1, f) == 1) g_tap_ref.push_back(v);
        if (f) std::fclose(f);
    }
    if (std::getenv("GDL_FIFO_SHADOW") && std::string(std::getenv("GDL_FIFO_SHADOW")) == "1" && g_big_blocks && g_big_blocks->count(gdl_ram)) {   // opt-in: unqualified, see NOTES
        g_fifo_shadow = VirtualAlloc(gdl_ram + kFifoLo, kFifoHi - kFifoLo, MEM_COMMIT, PAGE_READWRITE) != nullptr;
        std::fprintf(stderr, "decomp_link: shadow Glide FIFO window %s\n", g_fifo_shadow ? "on" : "FAILED");
    }
    m.pc_hook = hook;
    m.pc_hook_dispatch_only = true;
    if (g_exact_recording || g_exact_on) {
        g_dev_align = g_exact_on && !std::getenv("GDL_EXACT_NO_DEV");
        if (g_exact_recording || g_dev_align) m.mmio_observer = dev_observer;
    }
    start_watchdog();
    if (const char *b = std::getenv("GDL_BRIDGE_OUT"); b && *b) g_bridge_guest = !std::getenv("GDL_BRIDGE_AS_C");
    if (std::getenv("GDL_LINK_SAMPLE")) start_sampler();
    if (const char *c = std::getenv("GDL_BURN_CHUNK"); c && *c) g_burn_chunk = std::max<uint64_t>(1, std::stoull(c));
    std::fprintf(stderr, "decomp_link: options link_from_frame=%u burn_chunk=%llu fifo_shadow=%d watchdog=%s frame_budget=%llu exact_replay=%d clock=%d%s\n", g_link_from,
                 (unsigned long long)g_burn_chunk, (int)g_fifo_shadow, std::getenv("GDL_LINK_WATCHDOG") ? std::getenv("GDL_LINK_WATCHDOG") : "180",
                 (unsigned long long)g_frame_budget, (int)g_exact_on, (int)g_clock_on, "");
    AddVectoredExceptionHandler(1, guard_handler);
    std::atexit(write_reports);
    std::fprintf(stderr, "decomp_link: hook installed; %zu C functions linked of %zu available; native_c=%d profiling %s; align frames %zu; charges %zu\n",
                 g_linked.size(), g_tests.size(), (int)g_native_c, g_profiling ? "on" : "off", g_align.size(), g_charge.size());
}

struct Installer { Installer() { gdl::machine_created_hook = attach; } } g_installer;

// RAM blocks of exactly 8 MiB (the guest RAM vector) come from a 512 MiB
// reservation of which only the first 8 MiB are committed.
std::set<void *> *g_big_blocks = nullptr;
} // namespace

void *operator new(std::size_t n) {
    if (n == kRamBytes) {
        void *p = VirtualAlloc(nullptr, 0x20000000u, MEM_RESERVE, PAGE_NOACCESS);
        if (p && VirtualAlloc(p, kRamBytes, MEM_COMMIT, PAGE_READWRITE)) {
            if (!g_big_blocks) g_big_blocks = new std::set<void *>;
            g_big_blocks->insert(p);
            return p;
        }
    }
    if (void *p = std::malloc(n ? n : 1)) return p;
    throw std::bad_alloc();
}
void operator delete(void *p) noexcept {
    if (!p) return;
    if (g_big_blocks && g_big_blocks->erase(p)) { VirtualFree(p, 0, MEM_RELEASE); return; }
    std::free(p);
}
void operator delete(void *p, std::size_t) noexcept { operator delete(p); }

// ---- the guest interface of src/include/gdl_guest.h, on the port's live machine ----
extern "C" {

void dv_register(dv_test *t) { g_tests[t->addr] = t; }
void dv_register_stub(dv_stub *) {}
void dv_waive(uint32_t, uint32_t, uint32_t, const char *) {}
void dv_cover(uint32_t, uint32_t, uint32_t) {}
void dv_idle_pc(uint32_t) {}
// Interpreter instruction budgets apply only to standalone differential runs.
void dv_step_limit(uint32_t, uint64_t) {}
// Standalone model traces are not part of native guest dispatch.
void dv_debug_trace_emit(uint32_t, const uint32_t *) {}
int dv_model_current_side(void) { return 0; }
void dv_end_case(void) {
    static const char *const path = std::getenv("GDL_IOASIC28_WAIT_TRACE");
    if (path && *path && g_machine) {
        FILE *f = std::fopen(path, "ab");
        if (f) {
            const recomp_context *ctx = &g_machine->ctx;
            std::fprintf(f, "dv-end owner=%08x name=%s depth=%d pc=%08x ra=%08x sp=%08x bridge_sp=%08x frame_n=%u floor=%u epc=%08x cause=%08x status=%08x\n",
                         g_current_addr, g_current_fn ? g_current_fn : "?", g_depth,
                         (uint32_t)ctx->pc, (uint32_t)ctx->r31, (uint32_t)ctx->r29,
                         g_br.bridge_sp, g_br.frame_n, g_br.frame_floor,
                         (uint32_t)ctx->cp0[14], (uint32_t)ctx->cp0[13], (uint32_t)ctx->cp0[12]);
            std::fclose(f);
        }
    }
    die("dv_end_case reached in the port");
}
uint32_t dv_case_test_addr(void) { return 0; }
unsigned dv_case_calls(unsigned) { return 1; }
int dv_fixture_case(void) { return 0; }
int dv_disk_file(uint32_t, uint32_t, const uint8_t **, uint32_t *) { return 0; }
// Test generators and scoped models are linked with the call thunks but never
// executed by the production dispatcher. Fail explicitly if that boundary leaks.
int dv_disk_exists(uint32_t, uint32_t) { die("dv_disk_exists called in the port"); }
void dv_log32(uint32_t, uint32_t) { die("dv_log32 called in the port"); }
uint32_t dv_log_get32(uint32_t) { die("dv_log_get32 called in the port"); }
uint32_t *dv_log_entry(uint32_t, uint32_t, uint32_t) { die("dv_log_entry called in the port"); }
uint32_t dv_model_call(uint32_t, uint32_t, uint32_t, uint32_t, uint32_t) { die("dv_model_call called in the port"); }
int dv_case_over(void) { die("dv_case_over called in the port"); }
uint32_t dv_stack_word(unsigned) { die("dv_stack_word called in the port"); }
uint32_t dv_rand(void) { die("dv_rand called by a C thunk in the port"); }
uint32_t dv_rand_range(uint32_t, uint32_t) { die("dv_rand_range called in the port"); }
uint32_t dv_rand_fbits(int) { die("dv_rand_fbits called in the port"); }
uint64_t dv_rand_dbits(int) { die("dv_rand_dbits called in the port"); }
uint32_t dv_alloc(uint32_t, uint32_t) { die("dv_alloc called in the port"); }
// Runs a nested gdl_dispatch that hook() ends with nested_return(): returns false then. Returns true only if the
// dispatcher came back by itself (callers treat that as fatal). A NestedReturn exception (fallback) propagates to
// the caller's catch as before; any other exception pops the site and propagates.
__attribute__((noinline)) bool dispatch_nested(gdl::Machine &m, recomp_context *ctx, uint32_t target) {
    NretSite site;
    volatile char frame_mark = 0;
    site.frame = (uintptr_t)&frame_mark;
    const size_t depth = g_nret_sites.size();
    if (_setjmp(site.jb, nullptr)) { g_nret_sites.resize(depth); return false; }
    g_nret_sites.push_back(&site);
    try { gdl_dispatch(m.ram.data(), ctx, target); }
    catch (...) { g_nret_sites.resize(depth); throw; }
    g_nret_sites.resize(depth);
    return true;
}
void dv_w8(uint32_t ga, uint8_t v) { gdl_ram[ga & 0x1FFFFFFFu] = v; }
void dv_w16(uint32_t ga, uint16_t v) { std::memcpy(gdl_ram + (ga & 0x1FFFFFFFu), &v, 2); }
void dv_w32(uint32_t ga, uint32_t v) { wr32(ga, v); }
void dv_wbytes(uint32_t ga, const void *src, uint32_t n) { std::memcpy(gdl_ram + (ga & 0x1FFFFFFFu), src, n); }
void dv_fill_floats(uint32_t, uint32_t, int) { die("dv_fill_floats called in the port"); }
uint32_t dv_r32(uint32_t ga) { return rd32(ga); }
uint8_t dv_r8(uint32_t ga) { return gdl_ram[ga & 0x1FFFFFFFu]; }
void dv_wstring(uint32_t, uint32_t, int) { die("dv_wstring called in the port"); }

// progress = guest instructions retired; dispatcher arrivals that only enter more C do not count
static void hw_poll_yield() {
    if (!g_machine) return;
    if (g_dev_align && g_exact_on) return;
    const uint64_t a = g_machine->ctx.instructions;
    if (a != g_hwpoll_mark) { g_hwpoll_mark = a; g_hwpoll_run = 0; }
    if (g_current_addr && ++g_hwpoll_run > kHwPollFree) {
        // back off while the device keeps the C waiting: 16, 32, ... up to 256 cycles per read
        const uint32_t k = g_hwpoll_run - kHwPollFree;
        const uint64_t burn = k < 8 ? kHwPollCycles : k < 32 ? 4 * kHwPollCycles : 16 * kHwPollCycles;
        idle_wait_one(burn);
        g_hwpoll_mark = g_machine->ctx.instructions;   // instructions of handlers taken in the burn do not reset the run
    }
}
void gdl_hw_write8(gaddr addr, uint8_t value) { fifo_flush(); g_machine->write(addr, 1, value); }
uint8_t gdl_hw_read8(gaddr addr) { fifo_flush(); ++g_hw_reads; g_hw_last = addr; hw_poll_yield(); return (uint8_t)g_machine->read(addr, 1); }   // NVRAM window reads (passport)
void gdl_hw_write16(gaddr addr, uint16_t value) { fifo_flush(); g_machine->write(addr, 2, value); }
void gdl_hw_write32(gaddr addr, uint32_t value) { fifo_flush(); g_machine->write(addr, 4, value); }
void gdl_hw_write64(gaddr addr, uint64_t value) { fifo_flush(); g_machine->write(addr, 8, value); }
uint16_t gdl_hw_read16(gaddr addr) { fifo_flush(); hw_poll_yield(); return (uint16_t)g_machine->read(addr, 2); }
uint32_t gdl_hw_read32(gaddr addr) { fifo_flush(); hw_poll_yield(); return (uint32_t)g_machine->read(addr, 4); }

// one interrupt's worth of guest time for a C wait loop (see kIdlePc)
namespace { void idle_wait_one(uint64_t cycles) {
    BridgeUnwindGuard unwind;
    gdl::Machine &m = *g_machine;
    recomp_context *ctx = &m.ctx;
    g_c_flags |= _mm_getcsr() & 0x3du;
    recomp_context saved = *ctx;
    const uint32_t sp = g_br.bridge_sp ? g_br.bridge_sp : (((uint32_t)ctx->r29 - 0x800u) & ~7u);
    ctx->r29 = sx(sp);
    ctx->r31 = sx(kSentinel);
    const uint64_t start = ctx->cycles + ctx->pending_cycles;
    g_idles.push_back({g_exc_seq, start, cycles ? start + cycles : UINT64_MAX, sp});
    if (g_idle_exact) { /* counted by the caller (g_dev_burned) */ }
    else if (cycles) ++g_hwpoll_burns; else { ++g_idle_waits; ++g_idle_fn[g_current_fn ? g_current_fn : "?"]; }
    Bridge br = g_br;
    const char *cur = g_current_fn;
    const uint32_t c_flags = g_c_flags;
    _mm_setcsr(g_host_csr);
    fifo_flush();
    g_fifo_valid = false;
    const int idle_saved_phase = g_phase; g_phase = 3;
    ++g_depth;
    try {
        // Burn inline (cheap); only an interrupt taken during the burn needs a nested dispatch: the
        // runtime has already moved the CPU to the vector (ctx->pc) with EPC = kIdlePc, the handler
        // runs and returns to kIdlePc, where the hook ends the wait.
        bool transferred = false;
        const IdleWait w = g_idles.back();
        ctx->pc = kIdlePc;
        while (g_exc_seq == w.seq && ctx->cycles + ctx->pending_cycles < w.until) {
            if (ctx->cycles + ctx->pending_cycles - w.start > kIdleBudget)
                die(std::string("gdl_guest_idle: no interrupt within the budget in ") + (cur ? cur : "?"));
            // Pass time in chunks of kIdleChunk cycles (devices advance, the Compare timer is checked);
            // the step after each chunk samples the interrupt lines. An interrupt is therefore taken at
            // most kIdleChunk cycles after it is raised: the original's poll loop iteration is of that order.
            const uint64_t now = ctx->cycles + ctx->pending_cycles;
            if (!g_idle_exact && w.until - now > 2 * kIdleChunk) gdl_advance_cycles(ctx, kIdleChunk);
            try { gdl_step(ctx, kIdlePc, 0u); }
            catch (const gdl::Stop &) { throw; }
            catch (const NestedReturn &) { throw; }
            catch (...) { transferred = true; break; }   // the runtime's GuestTransfer: ctx->pc is the vector
            ctx->previous_was_branch = 0;
        }
        if (transferred) {
            if (dispatch_nested(m, ctx, (uint32_t)ctx->pc)) die("nested dispatcher returned (idle)");
        }
    } catch (const NestedReturn &) {
    } catch (...) { g_idles.pop_back(); --g_depth; throw; }
    --g_depth;
    g_idles.pop_back();
    fifo_mark();
    g_phase = idle_saved_phase;
    g_idle_cycles += ctx->cycles + ctx->pending_cycles - start;
    ctx->pc = saved.pc;
    std::memcpy(ctx->regs, saved.regs, sizeof saved.regs);
    std::memcpy(ctx->fregs, saved.fregs, sizeof saved.fregs);
    ctx->hi = saved.hi; ctx->lo = saved.lo;
    g_br = br; g_current_fn = cur;
    g_host_csr = _mm_getcsr();
    g_c_flags = c_flags;
    g_c_mxcsr = mxcsr_for(ctx->fcr31);
    _mm_setcsr(g_c_mxcsr);
    unwind.commit();
}

// Pass guest time up to `target` (retired cycles) from inside C; an interrupt that becomes due runs its handler in a
// nested dispatch (idle_wait_one), after which the burn continues.
void dev_burn_to(uint64_t target) {
    recomp_context *ctx = &g_machine->ctx;
    const uint64_t start = ctx->cycles + ctx->pending_cycles;
    while (!g_exact_desync && ctx->cycles + ctx->pending_cycles < target) {
        g_idle_exact = true;
        struct Reset { ~Reset() { g_idle_exact = false; } } reset;
        idle_wait_one(target - (ctx->cycles + ctx->pending_cycles));
    }
    if (ctx->pending_cycles) {   // the access sees the retired clock, as a guest load/store does at its own start
        const uint64_t p = ctx->pending_cycles;
        ctx->pending_cycles = 0;
        gdl_advance_cycles(ctx, p);
    }
    g_dev_burned += ctx->cycles - start;
}
} // namespace

// Machine::mmio_observer: every CPU access that reaches the board, before it is made.
// Event address: bits 0..28 physical address, 29..30 log2(width), 31 write.
inline uint32_t dev_key(uint32_t phys, unsigned width, bool write) {
    const uint32_t lw = width >= 8 ? 3u : width >= 4 ? 2u : width >= 2 ? 1u : 0u;
    return (phys & 0x1FFFFFFFu) | (lw << 29) | (write ? 0x80000000u : 0u);
}
// part of an original access still to be covered by further C accesses (same direction, ascending, contiguous)
struct DevPartial { bool on; uint32_t next, end; bool write; } g_dev_partial{false, 0, 0, false};
void dev_observer(gdl::Machine &m, uint32_t phys, unsigned width, bool write) {
    const uint32_t key = dev_key(phys, width, write);
    if (g_exact_recording) {
        if (g_frame < g_link_from || g_xstack.empty()) return;
        const char top = g_xstack.back().kind;
        if (top == 'L' || top == 'F') { exact_emit('D', key, m.ctx.cycles); ++g_dev_recorded; }
        return;
    }
    if (!g_dev_align || !g_exact_on || g_exact_desync || (g_phase != 1 && g_phase != 2)) return;
    if (g_dev_partial.on) {
        if (g_dev_partial.write == write && phys == g_dev_partial.next && phys + width <= g_dev_partial.end) {
            g_dev_partial.next += width;
            if (g_dev_partial.next == g_dev_partial.end) g_dev_partial.on = false;
            return;   // covered by the original access already aligned
        }
        g_dev_partial.on = false;
    }
    for (;;) {
        if (g_exact_desync) return;
        if (g_exact_cur >= g_exact_ev.size()) { exact_desync("stream exhausted at a C device access", phys); return; }
        const ExactEv e = g_exact_ev[g_exact_cur];
        if (e.kind == 'D') {
            ++g_exact_cur; ++g_exact_events; ++g_dev_events;
            const uint32_t ophys = e.addr & 0x1FFFFFFFu, owidth = 1u << ((e.addr >> 29) & 3u);
            const bool owrite = (e.addr >> 31) != 0;
            if (owrite == write && ophys == phys && owidth > width) {
                g_dev_partial = {true, phys + width, phys + owidth, write};   // C splits the original access
            } else if (owrite == write && ophys == phys && owidth < width) {
                // one C access covers several original accesses: consume them (aligned at the first)
                uint32_t covered = phys + owidth;
                while (covered < phys + width && g_exact_cur < g_exact_ev.size() && g_exact_ev[g_exact_cur].kind == 'D') {
                    const ExactEv &n = g_exact_ev[g_exact_cur];
                    if ((n.addr & 0x1FFFFFFFu) != covered || ((n.addr >> 31) != 0) != write) break;
                    covered += 1u << ((n.addr >> 29) & 3u);
                    ++g_exact_cur; ++g_exact_events; ++g_dev_events;
                }
            } else if (e.addr != key && g_dev_addr_mismatch++ < 20)
                std::fprintf(stderr, "decomp_link: C device access %08x where the original accessed %08x (frame %u, %s)\n", key, e.addr,
                             g_frame, g_current_fn ? g_current_fn : "?");
            if (m.ctx.cycles + m.ctx.pending_cycles > e.cycles) ++g_dev_late;
            dev_burn_to(e.cycles);
            return;
        }
        if (e.kind != 'E') {   // the original made no further device access in this C span
            char b[96];
            std::snprintf(b, sizeof b, "C device access %c%08x the original did not make (next event %c %08x)", write ? 'w' : 'r', phys, (char)e.kind, e.addr);
            exact_desync(b, phys, g_current_addr);
            return;
        }
        // an interrupt the original took before this access: pass time towards its handler's entry; the interrupt
        // fires in the burn and the handler consumes its events
        const size_t before = g_exact_cur;
        dev_burn_to(e.cycles);
        if (g_exact_cur == before) {
            char b[96];
            std::snprintf(b, sizeof b, "interrupt (E %08x) before a C device access not taken", e.addr);
            exact_desync(b, phys, g_current_addr);
            return;
        }
    }
}

void gdl_guest_idle(void) {
    if (g_current_addr == 0x800D3EE8u && g_machine) {
        const uint32_t call = g_ioasic28_dcs_send_calls;
        if (call < 1u || call > kIoasic28DcsSendCount)
            die("IOASIC D3EE8 idle without a matching D4168 request");
        if (g_br.frame_n <= g_br.frame_floor)
            die("IOASIC D3EE8 idle without its original guest frame");
        const uint32_t phase = call <= 0x200u ? 0u : 1u;
        const uint32_t frame = g_br.bridge_sp;
        const uint32_t status_off = phase == 0u ? 0x24u : 0x4Cu;
        const uint32_t head = phase == 0u ? 0x800D4038u : 0x800D40C0u;
        const uint32_t stop = phase == 0u ? 0x800D4044u : 0x800D40CCu;
        recomp_context *ctx = &g_machine->ctx;
        const uint32_t saved_sp = (uint32_t)ctx->r29;
        const uint64_t saved_s0 = ctx->r16, saved_s1 = ctx->r17;
        const uint64_t saved_s2 = ctx->r18, saved_s3 = ctx->r19;
        ioasic28_wait_trace("enter", call, phase, head, head, stop, frame, rd32(frame + status_off));
        try {
            gdl_guest_regs regs = {};
            Ioasic28RawWaitScope poll(call, phase, head, stop, frame, status_off);
            gdl_guest_call(head, &regs);
        } catch (...) {
            ioasic28_wait_trace("throw", call, phase, head, head, stop, frame, rd32(frame + status_off));
            throw;
        }
        if ((uint32_t)ctx->r29 != saved_sp || frame != g_br.bridge_sp)
            die("IOASIC D3EE8 raw poll changed caller frame/SP");
        if (ctx->r16 != saved_s0 || ctx->r17 != saved_s1 ||
            ctx->r18 != saved_s2 || ctx->r19 != saved_s3)
            die("IOASIC D3EE8 raw poll changed saved s0-s3");
        const uint32_t status = rd32(frame + status_off);
        if (status == 0u) die("D3EE8 raw poll returned without a completed reply");
        ioasic28_wait_trace("return", call, phase, stop, head, stop, frame, status);
        return;
    }
    if (g_current_addr != 0x800D3DF0u || !g_machine) {
        if (!g_machine) die("gdl_guest_idle without a machine");
        idle_wait_one();
        return;
    }
    if (g_ioasic18_diagnostic_calls < 1u || g_ioasic18_diagnostic_calls > 32u)
        die("IOASIC D3DF0 idle without a matching D4168 request");
    if (g_br.frame_n <= g_br.frame_floor)
        die("IOASIC D3DF0 idle without its original guest frame");

    const uint32_t head = g_ioasic18_diagnostic_calls <= 16u ? 0x800D3E2Cu : 0x800D3E8Cu;
    const uint32_t stop = head + 0x0Cu; /* branch and delay slot complete here */
    auto &trace = g_ioasic18_wait_trace;
    if (trace.active) die("reentrant IOASIC D3DF0 idle");
    recomp_context *ctx = &g_machine->ctx;
    trace.active = true;
    trace.call = g_ioasic18_diagnostic_calls;
    trace.head = head;
    trace.stop = stop;
    trace.frame = g_br.bridge_sp;
    trace.cycles = ctx->cycles;
    trace.instructions = ctx->instructions;
    trace.count = ctx->cp0[9];
    trace.irq_count = ioasic18_irq_total();
    trace.exceptions = g_exc_seq;
    trace.last_resume_exception = g_exc_seq;
    trace.ticks = rd32(0x8021D294u);
    trace.status = rd32(trace.frame + 0x2Cu);
    ioasic18_trace("enter", head);

    try {
        gdl_guest_regs regs = {};
        Ioasic18PollScope poll(head, stop);
        gdl_guest_call(head, &regs);
        ioasic18_trace("exit", stop);
        trace.active = false;
    } catch (...) {
        ioasic18_trace("throw", head);
        trace.active = false;
        throw;
    }
}

void gdl_guest_call(gaddr fn, gdl_guest_regs *r) {
    BridgeUnwindGuard unwind;
    gdl::Machine &m = *g_machine;
    recomp_context *ctx = &m.ctx;
    const bool use_callsite = r && r->use_callsite != 0u;
    if (!r) die("guest call without argument state");
    if (g_native_c && !g_tests.count(canon(fn)))
        die(std::string("native C fallback refused for unregistered guest address ") +
            [&] { char b[9]; std::snprintf(b, sizeof b, "%08x", canon(fn)); return std::string(b); }());
    if (use_callsite && (!r->callsite_pc || (r->callsite_pc & 3u) || !r->callsite_sp ||
                         r->callsite_sp != g_br.guest_sp))
        die("guest call-at has invalid raw PC/SP");
    if (g_current_addr == 0x800D3DF0u && canon(fn) == 0x800D4168u)
        ++g_ioasic18_diagnostic_calls;
    if (g_current_addr == 0x800D3EE8u && canon(fn) == 0x800D4168u) {
        const uint32_t call = ++g_ioasic28_dcs_send_calls;
        const uint32_t frame = g_br.bridge_sp;
        const bool second = call > 0x200u;
        const uint32_t expected_a0 = frame + (second ? 0x62u : 0x60u);
        const uint32_t expected_a2 = frame + (second ? 0x38u : 0x10u);
        if (call > kIoasic28DcsSendCount || r->a[0] != expected_a0 ||
            r->a[1] != 1u || r->a[2] != expected_a2 || r->a[3] != 0u)
            die("D3EE8 DcsMonSend argument/frame ABI mismatch");
    }

    const uint32_t sp = use_callsite ? r->callsite_sp : g_br.bridge_sp;
    if (g_current_addr == 0x800D39A4u &&
        (canon(fn) == 0x80010F40u || canon(fn) == 0x800D3A70u || canon(fn) == 0x800D3AD8u)) {
        const auto &st = g_ioasic24_native_frame;
        if (!st.active || sp != st.frame || sp != st.entry_sp - 0x20u ||
            (uint32_t)ctx->r29 != st.entry_sp || g_br.frame_n <= g_br.frame_floor)
            die("D39A4 helper call has wrong entry-frame SP");
        for (unsigned k = 0; k < 4; ++k)
            if (rd32(st.frame + 0x10u + 4u * k) != st.saved[k])
                die("D39A4 saved frame word changed before helper call");
        if (canon(fn) == 0x80010F40u) ++g_ioasic24_native_frame.delay_calls;
        ioasic24_frame_trace(canon(fn) == 0x80010F40u ? "delay-entry" : "tail-entry", canon(fn));
    }
    g_bridge_seen.insert(((uint64_t)g_current_addr << 32) | canon(fn));
    // the C code's own FP flags so far, then the host environment the translated code expects
    g_c_flags |= _mm_getcsr() & 0x3du;
    recomp_context saved = *ctx;
    if (g_br.frame_n > g_br.frame_floor && r->stack_words == 0) {
        for (unsigned k = 0; k < 12; ++k) if (r->stack[k]) die(std::string("bridged call passes stack words but declares none, in C function ") + (g_current_fn ? g_current_fn : "?"));
    }
    uint32_t nw = r->stack_words < 12 ? r->stack_words : 12;
    if (!(g_br.frame_n > g_br.frame_floor) && nw < 6) nw = 6;
    for (uint32_t k = 0; k < nw; ++k) wr32(sp + 16 + 4 * k, r->stack[k]);
    for (int k = 0; k < 4; ++k) ctx->regs[4 + k] = (r->a64_mask & (1u << k)) ? r->a64[k] : sx(r->a[k]);
    if (r->use_s0_64) ctx->r16 = r->s0_64;
    if (r->use_s1_64) ctx->r17 = r->s1_64;
    if (r->use_s2_64) ctx->r18 = r->s2_64;
    if (r->use_s3_64) ctx->r19 = r->s3_64;
    if (r->use_s4_64) ctx->r20 = r->s4_64;
    if (r->use_s5_64) ctx->r21 = r->s5_64;
    if (r->use_entry_v1) ctx->r3 = r->entry_v1_64;
    {
        uint32_t reserved = (1u << 0) | (1u << 2) | (0xFu << 4) | (1u << 29) | (1u << 31);
        if (r->use_s0_64) reserved |= 1u << 16;
        if (r->use_s1_64) reserved |= 1u << 17;
        if (r->use_s2_64) reserved |= 1u << 18;
        if (r->use_s3_64) reserved |= 1u << 19;
        if (r->use_s4_64) reserved |= 1u << 20;
        if (r->use_s5_64) reserved |= 1u << 21;
        if (r->use_entry_v1) reserved |= 1u << 3;
        if (r->live_gpr_mask & reserved) die("guest call selects a reserved live GPR lane");
        for (unsigned k = 1u; k < 32u; ++k)
            if (r->live_gpr_mask & (1u << k)) ctx->regs[k] = r->live_gpr[k];
    }
    if (r->preserve_fp_args) { /* Integer-only callback inherits live FP lanes. */ }
    else if (r->use_double) { ctx->fregs[12].u64 = r->d12; ctx->fregs[14].u64 = r->d14; }
    else { ctx->fregs[12].u64 = 0xFFFFFFFF00000000ull | r->f12; ctx->fregs[14].u64 = 0xFFFFFFFF00000000ull | r->f14; }
    ctx->r29 = sx(sp);
    if (use_callsite) {
        ctx->r2 = r->entry_r2;
        ctx->r31 = sx(r->callsite_pc);
    } else {
        ctx->r31 = sx(kSentinel);
    }
    OptionalTailStopGuard callsite_stop(use_callsite, use_callsite ? r->callsite_pc : 0u,
                                        use_callsite ? r->callsite_sp : 0u);
    if (g_exact_on && !g_exact_desync) {
        // the pending return burn of an inner call (if any) must not leak into this callee
        g_pends.push_back({'B', fn, fn, sp, false, 0, g_current_addr});
    }
    Bridge br = g_br;
    const char *cur = g_current_fn;
    const uint32_t c_flags = g_c_flags, c_mx = g_c_mxcsr;
    // translated code runs with the host MXCSR it had when the hook was entered (rounding follows fcr31)
    _mm_setcsr(g_host_csr);
    if (g_bridge_guest) g_bridge_target = {true, (uint32_t)fn, sp};
    fifo_flush();
    g_fifo_valid = false; g_fifo_marked_invalid = false;
    struct PhaseGuard { int s; PhaseGuard() : s(g_phase) { g_phase = 0; } ~PhaseGuard() { g_phase = s; } } phase_guard;
    uint64_t saved_word_before[32];
    for (unsigned k = 0; k < 32u; ++k) saved_word_before[k] = (uint64_t)ctx->regs[k];
    ++g_depth;
    try {
        if (dispatch_nested(m, ctx, fn)) die("nested dispatcher returned");
    } catch (const NestedReturn &) {
    }
    --g_depth;
    gdl_guest_saved_word |= saved_word_detect(saved_word_before, ctx);
    fifo_mark();
    const uint32_t return_sp_delta = g_ioasic24_return_sp_adjust &&
        (canon(fn) == 0x800D3A70u || canon(fn) == 0x800D3AD8u) ? 0x20u : 0u;
    if (use_callsite) {
        /* The callee may legitimately leave RA different from the call site (a leaf that saves RA in a
         * temporary and returns with JR $a3, e.g. 0x800107F4); the raw stop is PC+SP at the call site, and the
         * live RA is the callee's own, as in the verifier's keep_ra stop. */
        if ((uint32_t)ctx->pc != r->callsite_pc || (uint32_t)ctx->r29 != r->callsite_sp)
            die("guest call-at returned with a different PC/SP context");
    } else if ((uint32_t)ctx->r29 != sp + return_sp_delta) {
        die("bridged guest call returned with a different stack pointer");
    }
    if (g_current_addr == 0x800D39A4u && canon(fn) == 0x80010F40u) {
        const auto &st = g_ioasic24_native_frame;
        for (unsigned k = 0; k < 4; ++k)
            if (rd32(st.frame + 0x10u + 4u * k) != st.saved[k])
                die("D39A4 delay call changed its caller save frame");
        ioasic24_frame_trace("delay-return", canon(fn));
    }
    if (g_current_addr == 0x800D39A4u &&
        (canon(fn) == 0x800D3A70u || canon(fn) == 0x800D3AD8u)) {
        g_ioasic24_native_frame.tail_returned = true;
        ioasic24_frame_trace("tail-return", canon(fn));
    }
    if (r->capture_a64) {
        for (unsigned k = 0; k < 4; ++k) r->a64[k] = ctx->regs[4 + k];
        r->a64_mask = 15u;
    }
    r->v0 = (uint32_t)ctx->r2; r->v0_64 = (uint64_t)ctx->r2; r->v1 = (uint32_t)ctx->r3;
    r->f0 = ctx->fregs[0].u32l; r->f1 = *gdl_fpr_u32(ctx,1u); r->f2 = ctx->fregs[2].u32l; r->d0 = ctx->fregs[0].u64;
    if (r->use_s0_64) r->s0_64 = ctx->r16;
    if (r->use_s1_64) r->s1_64 = ctx->r17;
    if (r->use_s2_64) r->s2_64 = ctx->r18;
    if (r->use_s3_64) r->s3_64 = ctx->r19;
    if (r->use_s4_64) r->s4_64 = ctx->r20;
    if (r->use_s5_64) r->s5_64 = ctx->r21;
    for (unsigned k = 1u; k < 32u; ++k)
        if (r->live_gpr_mask & (1u << k)) r->live_gpr[k] = ctx->regs[k];
    if (r->return_state) {
        auto &state = *r->return_state;
        for (unsigned k = 0; k < 32; ++k) {
            state.gpr[k] = ctx->regs[k];
            state.fpr[k] = ctx->fregs[k].u64;
        }
        state.hi = ctx->hi; state.lo = ctx->lo;
        state.return_pc = (uint32_t)ctx->pc;
    }
    // restore the C caller's view of the registers; keep everything the guest legitimately changed
    std::memcpy(ctx->regs, saved.regs, sizeof saved.regs);
    std::memcpy(ctx->fregs, saved.fregs, sizeof saved.fregs);
    ctx->hi = saved.hi; ctx->lo = saved.lo;
    g_br = br; g_current_fn = cur;
    g_host_csr = _mm_getcsr(); // the guest may have changed rounding or flags
    g_c_flags = c_flags;
    g_c_mxcsr = mxcsr_for(ctx->fcr31);
    (void)c_mx;
    _mm_setcsr(g_c_mxcsr);
    unwind.commit();
}

extern "C" uint32_t gdl_native_guest_cp0_read32(uint32_t reg) {
    return gdl_guest_cp0_read32(reg);
}
extern "C" void gdl_native_guest_cp0_write32(uint32_t reg,uint32_t value) {
    gdl_guest_cp0_write32(reg,value);
}
extern "C" uint32_t gdl_native_guest_read32(uint32_t address) {
    return rd32(address);
}
extern "C" void gdl_native_guest_write32(uint32_t address,uint32_t value) {
    wr32(address,value);
}
extern "C" uint64_t gdl_native_guest_dispatch(uint32_t target,uint32_t a0,
                                             uint32_t a1,uint32_t a2,uint32_t a3) {
    gdl_guest_regs regs={{a0,a1,a2,a3}};
    gdl_guest_call(target,&regs);
    return regs.v0_64;
}

void gdl_guest_call_at(gaddr fn, gdl_guest_regs *r, uint64_t entry_r2,
                       gaddr callsite_pc, gaddr callsite_sp) {
    if (!r || !g_machine) die("guest call-at without active machine/arguments");
    const uint32_t saved_use = r->use_callsite, saved_pc = r->callsite_pc, saved_sp = r->callsite_sp;
    const uint64_t saved_r2 = r->entry_r2;
    struct RestoreCallsiteArgs {
        gdl_guest_regs *regs; uint32_t use, pc, sp; uint64_t r2;
        ~RestoreCallsiteArgs() {
            regs->use_callsite = use; regs->callsite_pc = pc; regs->callsite_sp = sp; regs->entry_r2 = r2;
        }
    } restore{r, saved_use, saved_pc, saved_sp, saved_r2};
    r->use_callsite = 1u; r->entry_r2 = entry_r2; r->callsite_pc = callsite_pc; r->callsite_sp = callsite_sp;
    gdl_guest_call(fn, r);
}

void gdl_guest_tailcall(gaddr fn, gdl_guest_regs *r) {
    BridgeUnwindGuard unwind;
    if (!g_machine || !r) die("tail guest call without an active machine/arguments");
    if (g_native_c && !g_tests.count(canon(fn)))
        die("tail call refused a generated-code fallback in native C mode");
    gdl::Machine &m = *g_machine;
    recomp_context *ctx = &m.ctx;
    const uint32_t sp = g_br.guest_sp ? g_br.guest_sp : (uint32_t)ctx->r29;
    const uint64_t saved_ra = ctx->r31;
    const uint32_t ra = (uint32_t)saved_ra;
    if (!sp || !ra || (ra & 3u)) die("tail guest call has invalid live SP/RA");
    if (r->stack_words) die("tail guest call cannot replace the caller's stack argument area");
    if (r->live_gpr_mask) die("tail guest call cannot seed live GPR lanes");
    for (unsigned k = 0; k < 12; ++k)
        if (r->stack[k]) die("tail guest call cannot replace the caller's stack argument area");

    g_c_flags |= _mm_getcsr() & 0x3du;
    const uint32_t c_flags = g_c_flags;
    TailStopGuard tail_stop(ra, sp);
    for (unsigned k = 0; k < 4; ++k)
        ctx->regs[4 + k] = (r->a64_mask & (1u << k)) ? r->a64[k] : sx(r->a[k]);
    // Integer tail dispatch retains all live FPR inputs; it has no FP overrides.
    ctx->r29 = sx(sp);
    g_bridge_seen.insert(((uint64_t)g_current_addr << 32) | canon(fn));
    if (g_exact_on && !g_exact_desync)
        g_pends.push_back({'B', fn, fn, sp, false, 0, g_current_addr});

    const char *cur = g_current_fn;
    _mm_setcsr(g_host_csr);
    uint64_t saved_word_before[32];
    for (unsigned k = 0; k < 32u; ++k) saved_word_before[k] = (uint64_t)ctx->regs[k];
    ++g_depth;
    try {
        if (dispatch_nested(m, ctx, fn)) die("tail guest dispatcher returned without caller continuation");
    } catch (const NestedReturn &) {
    }
    --g_depth;
    gdl_guest_saved_word |= saved_word_detect(saved_word_before, ctx);
    if ((uint32_t)ctx->pc != ra || (uint32_t)ctx->r29 != sp || ctx->r31 != saved_ra)
        die("tail guest call returned with a different PC/SP/RA context");

    // A completed tail replaces the live C-side register view, as in dv_main.
    // Keep the original dv_case entry metadata intact for entry-only queries.
    if (g_gpr_read_view)
        for (unsigned k=0;k<32;++k) g_gpr_read_view[k]=ctx->regs[k];

    if (r->capture_a64) {
        for (unsigned k = 0; k < 4; ++k) r->a64[k] = ctx->regs[4 + k];
        r->a64_mask = 15u;
    }
    r->v0 = (uint32_t)ctx->r2; r->v0_64 = (uint64_t)ctx->r2; r->v1 = (uint32_t)ctx->r3;
    if (r->use_s3_64) r->s3_64 = ctx->r19;
    if (r->use_s4_64) r->s4_64 = ctx->r20;
    if (r->use_s5_64) r->s5_64 = ctx->r21;
    r->f0 = ctx->fregs[0].u32l; r->f1 = *gdl_fpr_u32(ctx,1u); r->f2 = ctx->fregs[2].u32l; r->d0 = ctx->fregs[0].u64;
    g_host_csr = _mm_getcsr();
    g_c_flags = c_flags;
    g_c_mxcsr = mxcsr_for(ctx->fcr31);
    g_current_fn = cur;
    _mm_setcsr(g_c_mxcsr);
    unwind.commit();
}

void gdl_guest_ioasic24_begin_frame(void) {
    if (g_current_addr != 0x800D39A4u || !g_machine)
        die("D39A4 begin-frame called outside native owner");
    auto &st = g_ioasic24_native_frame;
    if (st.active) die("D39A4 begin-frame called twice");
    recomp_context *ctx = &g_machine->ctx;
    st.entry_sp = (uint32_t)ctx->r29;
    st.frame = gdl_guest_frame(0x20u);
    if (st.frame != st.entry_sp - 0x20u)
        die("D39A4 begin-frame has wrong original SP delta");
    st.saved[0] = (uint32_t)ctx->r16;
    st.saved[1] = (uint32_t)ctx->r17;
    st.saved[2] = (uint32_t)ctx->r18;
    st.saved[3] = (uint32_t)ctx->r31;
    for (unsigned k = 0; k < 4; ++k) wr32(st.frame + 0x10u + 4u * k, st.saved[k]);
    st.active = true;
    ioasic24_frame_trace("entry-frame", 0x800D39A4u);
}

uint64_t gdl_guest_ioasic24_wait(uint32_t start_tick, uint32_t poll_enabled) {
    recomp_context *ctx = &g_machine->ctx;
    const auto &st = g_ioasic24_native_frame;
    if (!st.active || g_br.bridge_sp != st.frame ||
        st.frame != (uint32_t)ctx->r29 - 0x20u || (uint32_t)ctx->r29 != st.entry_sp)
        die("D39A4 wait helper entered with wrong frame/SP");
    for (unsigned k = 0; k < 4; ++k)
        if (rd32(st.frame + 0x10u + 4u * k) != st.saved[k])
            die("D39A4 wait helper sees changed original save words");
    ioasic24_frame_trace("wait-helper-entry", poll_enabled ? 0x800D3A70u : 0x800D3AD8u);
    const uint64_t saved_s0 = ctx->r16, saved_s1 = ctx->r17, saved_s2 = ctx->r18;

    gdl_guest_regs regs = {};
    regs.a[0] = start_tick;
    regs.stack_words = 4u;
    regs.stack[0] = (uint32_t)saved_s0;
    regs.stack[1] = (uint32_t)saved_s1;
    regs.stack[2] = (uint32_t)saved_s2;
    regs.stack[3] = kSentinel;

    /* 0x3A70 is after the original initial-age branch/delay.  The timeout
       edge enters at 0x3AD8 and shares the raw enable/return tail. */
    ctx->r16 = UINT64_MAX;
    ctx->r17 = sx(0x80210000u);
    ctx->r18 = sx(0x80210000u);
    ctx->r3 = sx(0x80220000u); /* 0x3A4C's live base for timer loads in the wait loop. */
    try {
        Ioasic24RawDepth raw_scope;
        gdl_guest_call(poll_enabled ? 0x800D3A70u : 0x800D3AD8u, &regs);
    } catch (...) {
        ctx->r16 = saved_s0; ctx->r17 = saved_s1; ctx->r18 = saved_s2;
        throw;
    }
    if (!g_ioasic24_native_frame.tail_returned)
        die("D39A4 raw tail returned without its frame proof");
    wr32(st.frame + 0x1Cu, st.saved[3]);
    for (unsigned k = 0; k < 4; ++k)
        if (rd32(st.frame + 0x10u + 4u * k) != st.saved[k])
            die("D39A4 raw tail frame restore mismatch");
    ioasic24_frame_trace("restore-return-ra", poll_enabled ? 0x800D3A70u : 0x800D3AD8u);

    /* The original epilogue uses LW after SW for s0-s2, so its observable
       return state is sign-extended from the saved low words. */
    ctx->r16 = sx((uint32_t)saved_s0);
    ctx->r17 = sx((uint32_t)saved_s1);
    ctx->r18 = sx((uint32_t)saved_s2);
    ctx->r2 = regs.v0_64;
    ctx->r3 = sx(0xA4A00006u);
    ctx->r4 = sx(start_tick);
    if (poll_enabled) {
        ctx->r5 = sx(0x80210000u);
        ctx->r6 = sx(0xA4207000u);
        ctx->r7 = sx(0xA4A00016u);
        ctx->r8 = 1u;
        ctx->r9 = 10u;
        ctx->r10 = sx(0x80210000u);
    }
    return regs.v0_64;
}

gaddr gdl_guest_alloca(uint32_t size) {
    const uint32_t n = (size + 15u) & ~15u;
    if (n < size || g_br.bridge_sp - g_br.floor < n + 0x30u) die(std::string("gdl_guest_alloca: request too large in ") + (g_current_fn ? g_current_fn : "?"));
    g_br.bridge_sp -= n + 0x30u;
    return g_br.bridge_sp + 0x30u;
}
gaddr gdl_guest_stack_save(void) { return g_br.bridge_sp; }
void gdl_guest_stack_restore(gaddr mark) { if (mark >= g_br.bridge_sp) g_br.bridge_sp = mark; }
gaddr gdl_guest_frame(uint32_t size) {
    if (g_br.frame_n >= 64 || (size & 7) || g_br.guest_sp - g_br.floor < size) die("gdl_guest_frame: bad request");
    g_br.frames[g_br.frame_n].guest_sp = g_br.guest_sp;
    g_br.frames[g_br.frame_n++].bridge_sp = g_br.bridge_sp;
    g_br.guest_sp -= size;
    g_br.bridge_sp = g_br.guest_sp;
    return g_br.guest_sp;
}
void gdl_guest_frame_release(void) {
    if (g_br.frame_n <= g_br.frame_floor) die("gdl_guest_frame_release without a frame");
    if (g_current_addr == 0x800D39A4u && g_ioasic24_native_frame.active &&
        g_br.bridge_sp == g_ioasic24_native_frame.frame) {
        if (!g_ioasic24_native_frame.tail_returned)
            die("D39A4 released its frame before the raw tail returned");
        for (unsigned k = 0; k < 4; ++k)
            if (rd32(g_ioasic24_native_frame.frame + 0x10u + 4u * k) != g_ioasic24_native_frame.saved[k])
                die("D39A4 release frame bytes differ from original prologue saves");
        ioasic24_frame_trace("frame-release", 0x800D39A4u);
        g_ioasic24_native_frame.active = false;
    }
    --g_br.frame_n;
    g_br.guest_sp = g_br.frames[g_br.frame_n].guest_sp;
    g_br.bridge_sp = g_br.frames[g_br.frame_n].bridge_sp;
}

void dv_staudio_idle_schedule(uint32_t limit) { (void)limit; std::abort(); }

} // extern "C"
