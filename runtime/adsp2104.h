// SPDX-License-Identifier: BSD-3-Clause
// Adapted from MAME ADSP-21xx core; copyright Aaron Giles.
// Opcode/arithmetic bodies retain the pinned source semantics.
#pragma once
#include <cstdint>
#include <cstddef>
#include <functional>
#include <string_view>
#include <map>
#include <memory>
#include <string>
#include <vector>
namespace gdl {
// ADSP-2100 IRQs
const int ADSP2100_IRQ0         = 0;        // IRQ0
const int ADSP2100_SPORT1_RX    = 0;        // SPORT1 receive IRQ
const int ADSP2100_IRQ1         = 1;        // IRQ1
const int ADSP2100_SPORT1_TX    = 1;        // SPORT1 transmit IRQ
const int ADSP2100_IRQ2         = 2;        // IRQ2
const int ADSP2100_IRQ3         = 3;        // IRQ3

// ADSP-2101 IRQs
const int ADSP2101_IRQ0         = 0;        // IRQ0
const int ADSP2101_SPORT1_RX    = 0;        // SPORT1 receive IRQ
const int ADSP2101_IRQ1         = 1;        // IRQ1
const int ADSP2101_SPORT1_TX    = 1;        // SPORT1 transmit IRQ
const int ADSP2101_IRQ2         = 2;        // IRQ2
const int ADSP2101_SPORT0_RX    = 3;        // SPORT0 receive IRQ
const int ADSP2101_SPORT0_TX    = 4;        // SPORT0 transmit IRQ
const int ADSP2101_TIMER        = 5;        // internal timer IRQ

// ADSP-2104 IRQs
const int ADSP2104_IRQ0         = 0;        // IRQ0
const int ADSP2104_SPORT1_RX    = 0;        // SPORT1 receive IRQ
const int ADSP2104_IRQ1         = 1;        // IRQ1
const int ADSP2104_SPORT1_TX    = 1;        // SPORT1 transmit IRQ
const int ADSP2104_IRQ2         = 2;        // IRQ2
const int ADSP2104_SPORT0_RX    = 3;        // SPORT0 receive IRQ
const int ADSP2104_SPORT0_TX    = 4;        // SPORT0 transmit IRQ
const int ADSP2104_TIMER        = 5;        // internal timer IRQ

// ADSP-2105 IRQs
const int ADSP2105_IRQ0         = 0;        // IRQ0
const int ADSP2105_SPORT1_RX    = 0;        // SPORT1 receive IRQ
const int ADSP2105_IRQ1         = 1;        // IRQ1
const int ADSP2105_SPORT1_TX    = 1;        // SPORT1 transmit IRQ
const int ADSP2105_IRQ2         = 2;        // IRQ2
const int ADSP2105_TIMER        = 5;        // internal timer IRQ

// ADSP-2115 IRQs
const int ADSP2115_IRQ0         = 0;        // IRQ0
const int ADSP2115_SPORT1_RX    = 0;        // SPORT1 receive IRQ
const int ADSP2115_IRQ1         = 1;        // IRQ1
const int ADSP2115_SPORT1_TX    = 1;        // SPORT1 transmit IRQ
const int ADSP2115_IRQ2         = 2;        // IRQ2
const int ADSP2115_SPORT0_RX    = 3;        // SPORT0 receive IRQ
const int ADSP2115_SPORT0_TX    = 4;        // SPORT0 transmit IRQ
const int ADSP2115_TIMER        = 5;        // internal timer IRQ

// ADSP-2181 IRQs
const int ADSP2181_IRQ0         = 0;        // IRQ0
const int ADSP2181_SPORT1_RX    = 0;        // SPORT1 receive IRQ
const int ADSP2181_IRQ1         = 1;        // IRQ1
const int ADSP2181_SPORT1_TX    = 1;        // SPORT1 transmit IRQ
const int ADSP2181_IRQ2         = 2;        // IRQ2
const int ADSP2181_SPORT0_RX    = 3;        // SPORT0 receive IRQ
const int ADSP2181_SPORT0_TX    = 4;        // SPORT0 transmit IRQ
const int ADSP2181_TIMER        = 5;        // internal timer IRQ
const int ADSP2181_IRQE         = 6;        // IRQE
const int ADSP2181_BDMA         = 7;        // BDMA
const int ADSP2181_IRQL1        = 8;        // IRQL1
const int ADSP2181_IRQL0        = 9;        // IRQL0


// Optional read-only view of a bus's program memory so the interpreter can fetch
// opcodes without a virtual call. Semantics must equal read_program exactly:
// words below program_words come from program[]; addresses >=0x800 read the
// two external 16-bit words at sram[0x4800+2*(a-0x800)] (low word first) while
// *sram_enabled is true; every other address reads 0xffffffff.
struct Adsp2104FetchView {
 const uint32_t* program=nullptr;uint32_t program_words=0;
 const uint16_t* sram=nullptr;uint32_t sram_words=0;const bool* sram_enabled=nullptr;
};
// Optional direct view of plain data RAM so DAG/immediate data accesses avoid
// the virtual bus. A non-null read[a]/write[a] (a = 14-bit address) promises that
// read_data(a)/write_data(a,v) would do nothing but return *read[a] / store v to
// *write[a]: no callback, statistic, cycle charge or other side effect, and the
// pointer stays valid until the bus rebuilds the tables. While *log is true a
// direct write first appends {word, previous value} to *undo, exactly as the
// bus's own write path would. Null entries keep the virtual call.
struct Adsp2104UndoWord {uint16_t* word;uint16_t old;};
struct Adsp2104DataView {
 uint16_t* const* read=nullptr;uint16_t* const* write=nullptr;
 const bool* log=nullptr;std::vector<Adsp2104UndoWord>* undo=nullptr;
};
class Adsp2104Bus {
public:
 virtual ~Adsp2104Bus()=default;
 virtual uint32_t read_program(uint16_t address)=0;
 virtual void write_program(uint16_t address,uint32_t value)=0;
 virtual uint16_t read_data(uint16_t address)=0;
 virtual void write_data(uint16_t address,uint16_t value)=0;
 virtual uint16_t sport_receive(unsigned port)=0;
 virtual void sport_transmit(unsigned port,uint16_t value)=0;
 virtual void timer_enable(bool enabled)=0;
};
// Out-of-line ALU/MAC/shift helper for the interpreter plus an always-inlined
// body that translated handlers (constant opcode) fold completely.
#if defined(__GNUC__) || defined(__clang__)
#define GDL_ADSP_HELPER_INLINE __attribute__((always_inline)) inline
#else
#define GDL_ADSP_HELPER_INLINE inline
#endif
#define GDL_ADSP_HELPER(name) void name(uint32_t op); inline void name##_inl(uint32_t op); \
 template<bool Fixed> GDL_ADSP_HELPER_INLINE void name##_t(uint32_t op){if constexpr(Fixed)name##_inl(op);else name(op);}
class Adsp2104 {
public:
 explicit Adsp2104(Adsp2104Bus& bus);
 Adsp2104(const Adsp2104&)=delete;
 Adsp2104& operator=(const Adsp2104&)=delete;
 void reset();
 // Installs the bus's fetch view (pointers must outlive this object); null restores virtual fetches.
 void set_fetch_view(const Adsp2104FetchView* view)noexcept{fetch_view_=view;}
 // Installs the bus's data view (see Adsp2104DataView); null restores virtual accesses.
 void set_data_view(const Adsp2104DataView* view)noexcept{data_view_=view;}
 // Retains MAME execution-budget behavior, including IDLE yielding a slice.
 unsigned execute(unsigned cycles);
 // Exact shortcut for repeated execute(1) calls on a taken direct self-jump.
 // The caller supplies a side-effect-free program-memory peek and must bound
 // repetitions before any external event or program-memory change. Each
 // interpreted self-jump consumes two reported cycles (one instruction plus
 // the interpreter's yield debt). Tracing and eligible interrupts forbid it.
 bool can_repeat_self_jump(uint32_t opcode)const noexcept;
 bool repeat_self_jump(uint32_t opcode,uint64_t iterations)noexcept;
 // Exact register effect of the seven-instruction DCS polling loop.
 // Caller proves the live program: AR=DM(poll), AR=AR+0, IF NE CALL,
 // AY0=threshold, AR=I7, AF=AR-AY0, IF LT/GE JUMP to the first word.
 // The poll value must be zero; caller maintains its read counter and each
 // scalar slice's yield debt, and bounds repeats before any external event.
 bool can_repeat_polling_loop(unsigned threshold,unsigned condition)const noexcept;
 bool repeat_polling_loop(unsigned threshold,unsigned condition,uint64_t iterations)noexcept;
 // Conservative dynamic bound for caller-proved straight-line instructions.
 // Each selected opcode must take one cycle without callbacks or control
 // effects. The register whitelist is sufficient; DCS also proves private
 // immediate-address memory transfers against its current maps. Stop before
 // external events or program-memory writes. This query retires no work.
 unsigned quiet_prefix_limit(unsigned maximum)const noexcept;
 static bool is_quiet_register_opcode(uint32_t opcode)noexcept;
 // Run-ahead support (docs/dcs_decoupling.md). speculation_plan classifies the
 // one instruction execute(1) would run next. Anything but Unsafe proves: no
 // interrupt is taken first, exactly one cycle is charged, and the only bus
 // callbacks are read_program plus at most one read_data/write_data or one
 // write_program at the returned address. SPORT/timer callbacks, IDLE, busy
 // self-jumps, invalid registers and traced execution are Unsafe.
 // ProgramWrite: one write_program at the returned address (DAG2), no data access.
 enum class Plan:uint8_t {Unsafe,Private,DataRead,DataWrite,ProgramWrite};
 Plan speculation_plan(uint32_t opcode,uint16_t& address)const noexcept;
 // Exactly execute(1) for an instruction whose speculation_plan was not Unsafe
 // and whose opcode (equal to the word at pc()) is supplied by the caller: the
 // plan already proved that no interrupt is taken first and tracing is off, so
 // the interrupt check and the second fetch are skipped. Returns cycles used.
 unsigned execute_planned(uint32_t opcode);
 // Run-ahead batch: repeats {fetch the word at pc(), speculation_plan, admit,
 // execute_planned} up to budget times inside this translation unit, so the
 // plan is inlined and the bus sees one call per batch. Admission (in order):
 // Unsafe -> stop Unsafe; DataRead at poll_address -> stop Poll (not executed);
 // ProgramWrite below program_guard -> stop Unsafe; DataRead/DataWrite whose
 // address has no fast[] entry and is not slow_private(context,address,write)
 // -> stop Data. A planned instruction charging other than one cycle stops
 // with Cycles after it ran (done excludes it). done counts executed
 // instructions and is current even if an instruction throws.
 enum class SpecStop:uint8_t {Budget,Unsafe,Poll,Data,Cycles};
 struct SpecGate {
  uint16_t* const* fast_read=nullptr;uint16_t* const* fast_write=nullptr;
  bool (*slow_private)(void*,uint16_t,bool)=nullptr;void* context=nullptr;
  uint32_t poll_address=0x10000,program_guard=0;
 };
 SpecStop run_planned(uint64_t budget,const SpecGate& gate,uint64_t& done,uint32_t& opcode,uint16_t& address);
 // What run_planned would do with the instruction at pc() under the same gate,
 // without executing anything: Budget when it would be admitted and run, else
 // the stop (and opcode/address) run_planned reports before its first execution.
 SpecStop peek_planned(const SpecGate& gate,uint32_t& opcode,uint16_t& address);
 // Ahead-of-time translated execution (docs/dcs_decoupling.md). Every
 // distinct instruction word of the known DCS2 program images
 // (runtime/adsp2104_fixed.inc, tools/dcs_translate/gen_adsp_fixed.py) is
 // compiled into its own handler: execute_op with that constant opcode, so
 // the dispatch switch and every decode field fold at compile time. Each
 // program address caches {word, handler, run-ahead class}; the word is
 // re-fetched and compared before every execution, so program writes,
 // overlays, SRAM aliasing and rollback need no invalidation, and any word
 // outside the set runs through the interpreter. Behaviour is identical with
 // translation off; the default comes from GDL_DCS_INTERPRETER (nonzero =
 // interpreter only), read once per process.
 static bool translation_default()noexcept;
 void set_translation(bool enabled);
 bool translation()const noexcept{return bool(decoded_);}
 static size_t translated_opcodes()noexcept;
 // Translated blocks (runtime/adsp2104_blocks.inc, tools/dcs_translate/
 // gen_adsp_blocks.py): straight-line runs of the DCS2 OS program compiled
 // into one function each for run_planned. A block performs, in front of
 // every one of its instructions, the same admission the per-instruction loop
 // performs (the word at that address still equals the opcode it was compiled
 // for, pc is that address, the static class and live data address pass the
 // gate) and otherwise stops in front of it, so the batch executes exactly the
 // same instructions with the same stops; only the dispatch between them is
 // gone. Needs translation; the default comes from GDL_DCS_BLOCKS (0 = off),
 // read once per process.
 static bool blocks_default()noexcept;
 void set_blocks(bool enabled);
 bool blocks()const noexcept{return bool(block_at_);}
 static size_t translated_blocks()noexcept;
 // Architectural register snapshot for rollback into this same object.
 struct Snapshot {unsigned char core[1024];unsigned char alt[96];uint64_t instructions=0;};
 void save(Snapshot& snapshot)const;
 void restore(const Snapshot& snapshot);
 // MAME device_execute_interface::eat_cycles clamps to the current slice.
 void eat_cycles(unsigned cycles)noexcept;
 void set_irq(unsigned line,bool asserted);
 uint16_t pc()const noexcept{return uint16_t(m_pc);}
 uint32_t ibase(unsigned index)const;
 uint32_t ireg(unsigned index)const;
 int32_t mreg(unsigned index)const;
 uint32_t lreg(unsigned index)const;
 void set_ireg(unsigned index,uint32_t value);
 uint64_t instructions()const noexcept{return instructions_;}
 // Pinned MAME debugger-export widths: M=14, MR2/SE=8, SB=5, CNTR=14.
 // Signed storage is not changed; this serializes architectural bit fields.
 std::map<std::string,uint32_t> state()const;
 std::function<void(const Adsp2104&,uint32_t)> trace;
 static size_t load_boot_data(const uint8_t* source,size_t source_bytes,uint32_t* target,size_t target_words);
private:
 enum {CHIP_TYPE_ADSP2100,CHIP_TYPE_ADSP2101,CHIP_TYPE_ADSP2104,CHIP_TYPE_ADSP2105,CHIP_TYPE_ADSP2115,CHIP_TYPE_ADSP2181};
 Adsp2104Bus& bus_;
 uint64_t instructions_=0;
 // Translation cache (derived, never part of the snapshot). kind classifies
 // the run-ahead plan statically; see decode_entry.
 using FixedFn=void(*)(Adsp2104&);
 // block: instructions in the translated block that starts here (0 = none).
 struct Decoded {uint32_t op=0xffffffffu;uint8_t kind=0;uint8_t block=0;uint16_t address=0;FixedFn fn=nullptr;};
 std::unique_ptr<Decoded[]> decoded_;
 template<uint32_t OP> static void fixed_op(Adsp2104& cpu);
 static FixedFn fixed_lookup(uint32_t op)noexcept;
 // Runs whole passes of one block while budget-done covers a pass; returns
 // false when an executed instruction charged other than one cycle (done
 // excludes it), true otherwise (done advanced by what ran, possibly nothing).
 using BlockFn=bool(*)(Adsp2104&,const SpecGate&,uint64_t budget,uint64_t& done);
 std::unique_ptr<BlockFn[]> block_at_;
 template<uint32_t PC,uint32_t OP> inline int block_step(const SpecGate& gate,uint64_t& done);
 template<uint32_t PC,uint32_t OP,uint32_t... REST> inline int block_steps(const SpecGate& gate,uint64_t& done);
 template<uint32_t PC,uint32_t... OPS> static bool fixed_block(Adsp2104& cpu,const SpecGate& gate,uint64_t budget,uint64_t& done);
 static BlockFn block_lookup(uint32_t pc,uint32_t op,unsigned& length)noexcept;
 void decode_entry(Decoded& entry,uint32_t address,uint32_t op)noexcept;
 inline bool planned_globals_safe()const noexcept;
 SpecStop run_planned_translated(uint64_t budget,const SpecGate& gate,uint64_t& done,uint32_t& opcode,uint16_t& address);
 const Adsp2104FetchView* fetch_view_=nullptr;
 const Adsp2104DataView* data_view_=nullptr;
 // Derived state only. Architectural IRQ mutations invalidate this cache;
 // the original priority/dispatch logic still services at most one source.
 mutable uint8_t eligible_irq_mask_=0;
 mutable bool irq_eligibility_valid_=false;
 void refresh_irq_eligibility()const noexcept;
 uint8_t eligible_irq_mask()const noexcept {
  if(!irq_eligibility_valid_)refresh_irq_eligibility();
  return eligible_irq_mask_;
 }
 bool enabled_irq_pending()const noexcept;
 void execute_run();
 // Fixed: translated handler for the constant opcode OPC (== op).
 template<bool Fixed=false,uint32_t OPC=0> inline void execute_op(uint32_t op);
 inline uint32_t fetch_word(uint32_t address);
 [[noreturn]] void logerror(const char* format,...);
	// helpers
	void create_tables();
	inline void update_mstat();
	inline uint32_t pc_stack_top();
	inline void set_pc_stack_top(uint32_t top);
	inline void pc_stack_push();
	inline void pc_stack_push_val(uint32_t val);
	inline void pc_stack_pop();
	inline uint32_t pc_stack_pop_val();
	inline uint32_t cntr_stack_top();
	inline void cntr_stack_push();
	inline void cntr_stack_pop();
	inline uint32_t loop_stack_top();
	inline void loop_stack_push(uint32_t value);
	inline void loop_stack_pop();
	inline void stat_stack_push();
	inline void stat_stack_pop();
//  inline int condition(int c);
	int slow_condition();
	inline void modify_address(uint32_t ireg, uint32_t mreg);
	inline void data_write_dag1(uint32_t op, int32_t val);
	inline uint32_t data_read_dag1(uint32_t op);
	inline void data_write_dag2(uint32_t op, int32_t val);
	inline uint32_t data_read_dag2(uint32_t op);
	inline void pgm_write_dag2(uint32_t op, int32_t val);
	inline uint32_t pgm_read_dag2(uint32_t op);
	GDL_ADSP_HELPER(alu_op_ar)
	GDL_ADSP_HELPER(alu_op_ar_const)
	GDL_ADSP_HELPER(alu_op_af)
	GDL_ADSP_HELPER(alu_op_af_const)
	GDL_ADSP_HELPER(alu_op_none)
	GDL_ADSP_HELPER(mac_op_mr)
	GDL_ADSP_HELPER(mac_op_mr_xop)
	GDL_ADSP_HELPER(mac_op_mf)
	GDL_ADSP_HELPER(mac_op_mf_xop)
	GDL_ADSP_HELPER(shift_op)
	GDL_ADSP_HELPER(shift_op_imm)

	// memory access
	inline uint16_t data_read(uint32_t addr);
	inline void data_write(uint32_t addr, uint16_t data);
	inline uint16_t io_read(uint32_t addr);
	inline void io_write(uint32_t addr, uint16_t data);
	inline uint32_t program_read(uint32_t addr);
	inline void program_write(uint32_t addr, uint32_t data);
	inline uint32_t opcode_read();

	// register read/write
	inline void update_i(int which);
	inline void update_l(int which);
	inline void update_dmovlay();
	inline void write_reg0(int regnum, int32_t val);
	inline void write_reg1(int regnum, int32_t val);
	inline void write_reg2(int regnum, int32_t val);
	inline void write_reg3(int regnum, int32_t val);
	inline int32_t read_reg0(int regnum);
	inline int32_t read_reg1(int regnum);
	inline int32_t read_reg2(int regnum);
	inline int32_t read_reg3(int regnum);

	// interrupts
	bool generate_irq(int which, int indx = 0);
	void check_irqs();

	// internal state
	static const int PC_STACK_DEPTH     = 16;
	static const int CNTR_STACK_DEPTH   = 4;
	static const int STAT_STACK_DEPTH   = 4;
	static const int LOOP_STACK_DEPTH   = 4;

	// 16-bit registers that can be loaded signed or unsigned
	union adsp_reg16
	{
		uint16_t  u;
		int16_t   s;
	};

	// the SHIFT result register is 32 bits
	union adsp_shift
	{
#if !defined(__BYTE_ORDER__) || __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
		struct { adsp_reg16 sr0, sr1; } srx;
#else
		struct { adsp_reg16 sr1, sr0; } srx;
#endif
		uint32_t sr;
	};

	// the MAC result register is 40 bits
	union adsp_mac
	{
#if !defined(__BYTE_ORDER__) || __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
		struct { adsp_reg16 mr0, mr1, mr2, mrzero; } mrx;
		struct { uint32_t mr0, mr1; } mry;
#else
		struct { adsp_reg16 mrzero, mr2, mr1, mr0; } mrx;
		struct { uint32_t mr1, mr0; } mry;
#endif
		uint64_t mr;
	};

	// core registers which are replicated
	struct adsp_core
	{
		// ALU registers
		adsp_reg16  ax0, ax1;
		adsp_reg16  ay0, ay1;
		adsp_reg16  ar;
		adsp_reg16  af;

		// MAC registers
		adsp_reg16  mx0, mx1;
		adsp_reg16  my0, my1;
		adsp_mac    mr;
		adsp_reg16  mf;

		// SHIFT registers
		adsp_reg16  si;
		adsp_reg16  se;
		adsp_reg16  sb;
		adsp_shift  sr;

		// dummy registers
		adsp_reg16  zero;
	};


	// configuration
	uint32_t                        m_chip_type;

	// other CPU registers
	uint32_t            m_pc;
	uint32_t            m_ppc;
	uint32_t            m_loop;
	uint32_t            m_loop_condition;
	uint32_t            m_cntr;

	// status registers
	uint32_t            m_astat;
	uint32_t            m_sstat;
	uint32_t            m_mstat;
	uint32_t            m_mstat_prev;
	uint32_t            m_astat_clear;
	uint32_t            m_idle;

	// live set of core registers
	adsp_core           m_core;

	// memory addressing registers
	uint32_t            m_i[8];
	int32_t             m_m[8];
	uint32_t            m_l[8];
	uint32_t            m_lmask[8];
	uint32_t            m_base[8];
	uint8_t             m_px;
	uint32_t            m_pmovlay; // External Program Space overlay
	uint32_t            m_dmovlay; // External Data Space overlay

	// stacks
	uint32_t            m_loop_stack[LOOP_STACK_DEPTH];
	uint32_t            m_cntr_stack[CNTR_STACK_DEPTH];
	uint32_t            m_pc_stack[PC_STACK_DEPTH];
	uint16_t            m_stat_stack[STAT_STACK_DEPTH][3];
	int32_t             m_pc_sp;
	int32_t             m_cntr_sp;
	int32_t             m_stat_sp;
	int32_t             m_loop_sp;

	// external I/O
	uint8_t             m_flagout;
	uint8_t             m_flagin;
	uint8_t             m_fl0;
	uint8_t             m_fl1;
	uint8_t             m_fl2;
	uint16_t            m_idma_addr;
	uint16_t            m_idma_cache;
	uint8_t             m_idma_offs;

	// interrupt handling
	uint16_t            m_imask;
	uint8_t             m_icntl;
	uint16_t            m_ifc;
	uint8_t             m_irq_state[10];
	uint8_t             m_irq_latch[10];

	// other internal states
	int                 m_icount;
	int                 m_mstat_mask;
	int                 m_imask_mask;

	// register maps
	int16_t *           m_read0_ptr[16];
	uint32_t *          m_read1_ptr[16];
	uint32_t *          m_read2_ptr[16];
	void *              m_alu_xregs[8];
	void *              m_alu_yregs[4];
	void *              m_mac_xregs[8];
	void *              m_mac_yregs[4];
	void *              m_shift_xregs[8];

	// alternate core registers (at end for performance)
	adsp_core           m_alt;


	// tables
	uint8_t               m_condition_table[0x1000];
	uint16_t              m_mask_table[0x4000];
	uint16_t              m_reverse_table[0x4000];


 std::function<uint32_t(unsigned)> m_sport_rx_cb;
 std::function<void(unsigned,uint32_t,uint32_t)> m_sport_tx_cb;
 std::function<void(bool)> m_timer_fired_cb;
 std::function<void(uint32_t)> m_dmovlay_cb;
	// flag definitions
	static const int SSFLAG     = 0x80;
	static const int MVFLAG     = 0x40;
	static const int QFLAG      = 0x20;
	static const int SFLAG      = 0x10;
	static const int CFLAG      = 0x08;
	static const int VFLAG      = 0x04;
	static const int NFLAG      = 0x02;
	static const int ZFLAG      = 0x01;
};
} // namespace gdl
