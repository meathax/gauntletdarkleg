// SPDX-License-Identifier: BSD-3-Clause
// Adapted from MAME adsp2100.cpp / 2100ops.hxx, copyright Aaron Giles.
// Callback bus, reset/IRQ/execution API, tracing and exact self-jump acceleration.
// Exact source SHA256 and modification scope are recorded in docs/dcs_backend.md.
#include "adsp2104.h"
#include <algorithm>
#include <cstring>
#include <stdexcept>
#include <limits>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ != __ORDER_LITTLE_ENDIAN__
#error "ADSP register unions currently require a little-endian host"
#endif
#define LSB_FIRST 1
#if defined(__GNUC__) || defined(__clang__)
#define GDL_ADSP_ALWAYS_INLINE __attribute__((always_inline))
#else
#define GDL_ADSP_ALWAYS_INLINE
#endif
namespace gdl {
namespace {
constexpr int CLEAR_LINE=0;
using u32=uint32_t;
constexpr uint64_t BIT(uint64_t value,unsigned shift,unsigned bits=1){return (value>>shift)&((uint64_t(1)<<bits)-1);}
#if defined(__GNUC__) || defined(__clang__)
inline unsigned gdl_countl_zero(uint32_t value){return value?unsigned(__builtin_clz(value)):32u;}
#else
unsigned gdl_countl_zero(uint32_t value){unsigned n=0;while(n<32&&!(value&0x80000000u)){++n;value<<=1;}return n;}
#endif
unsigned gdl_countl_one(uint32_t value){return gdl_countl_zero(~value);}
namespace util { int32_t sext(uint32_t value,unsigned bits){const uint32_t sign=1u<<(bits-1);return int32_t((value&((1u<<bits)-1))^sign)-int32_t(sign);} }
}
Adsp2104::Adsp2104(Adsp2104Bus& bus):bus_(bus),
	m_chip_type(CHIP_TYPE_ADSP2104),
	m_pc(0),
	m_ppc(0),
	m_loop(0),
	m_loop_condition(0),
	m_cntr(0),
	m_astat(0),
	m_sstat(0),
	m_mstat(0),
	m_mstat_prev(0),
	m_astat_clear(0),
	m_idle(0),
	m_px(0),
	m_pmovlay(0),
	m_dmovlay(0),
	m_pc_sp(0),
	m_cntr_sp(0),
	m_stat_sp(0),
	m_loop_sp(0),
	m_flagout(0),
	m_flagin(0),
	m_fl0(0),
	m_fl1(0),
	m_fl2(0),
	m_idma_addr(0),
	m_idma_cache(0),
	m_idma_offs(0),
	m_imask(0),
	m_icntl(0),
	m_ifc(0),
	m_icount(0),
	m_mstat_mask((m_chip_type >= CHIP_TYPE_ADSP2101) ? 0x7f : 0x0f),
	m_imask_mask((m_chip_type >= CHIP_TYPE_ADSP2181) ? 0x3ff :
				(m_chip_type >= CHIP_TYPE_ADSP2101) ? 0x3f : 0x0f),

 m_sport_rx_cb([this](unsigned port){return bus_.sport_receive(port);}),
 m_sport_tx_cb([this](unsigned port,uint32_t value,uint32_t){bus_.sport_transmit(port,uint16_t(value));}),
 m_timer_fired_cb([this](bool enabled){bus_.timer_enable(enabled);}),
 m_dmovlay_cb([](uint32_t){throw std::runtime_error("ADSP-2104 has no DMOVLAY");})
{
	// initialize remaining state
	memset(&m_core, 0, sizeof(m_core));
	memset(&m_alt, 0, sizeof(m_alt));
	memset(&m_i, 0, sizeof(m_i));
	memset(&m_m, 0, sizeof(m_m));
	memset(&m_l, 0, sizeof(m_l));
	memset(&m_lmask, 0, sizeof(m_lmask));
	memset(&m_base, 0, sizeof(m_base));
	memset(&m_loop_stack, 0, sizeof(m_loop_stack));
	memset(&m_cntr_stack, 0, sizeof(m_cntr_stack));
	memset(&m_pc_stack, 0, sizeof(m_pc_stack));
	memset(&m_stat_stack, 0, sizeof(m_stat_stack));
	memset(&m_irq_state, 0, sizeof(m_irq_state));
	memset(&m_irq_latch, 0, sizeof(m_irq_latch));

	// create the tables
	create_tables();

	// set up read register group 0 pointers
	m_read0_ptr[0x00] = &m_core.ax0.s;
	m_read0_ptr[0x01] = &m_core.ax1.s;
	m_read0_ptr[0x02] = &m_core.mx0.s;
	m_read0_ptr[0x03] = &m_core.mx1.s;
	m_read0_ptr[0x04] = &m_core.ay0.s;
	m_read0_ptr[0x05] = &m_core.ay1.s;
	m_read0_ptr[0x06] = &m_core.my0.s;
	m_read0_ptr[0x07] = &m_core.my1.s;
	m_read0_ptr[0x08] = &m_core.si.s;
	m_read0_ptr[0x09] = &m_core.se.s;
	m_read0_ptr[0x0a] = &m_core.ar.s;
	m_read0_ptr[0x0b] = &m_core.mr.mrx.mr0.s;
	m_read0_ptr[0x0c] = &m_core.mr.mrx.mr1.s;
	m_read0_ptr[0x0d] = &m_core.mr.mrx.mr2.s;
	m_read0_ptr[0x0e] = &m_core.sr.srx.sr0.s;
	m_read0_ptr[0x0f] = &m_core.sr.srx.sr1.s;

	// set up read register group 1 + 2 pointers
	for (int index = 0; index < 4; index++)
	{
		m_read1_ptr[0x00 + index] = &m_i[0 + index];
		m_read1_ptr[0x04 + index] = (uint32_t *)&m_m[0 + index];
		m_read1_ptr[0x08 + index] = &m_l[0 + index];
		m_read1_ptr[0x0c + index] = &m_l[0 + index];
		m_read2_ptr[0x00 + index] = &m_i[4 + index];
		m_read2_ptr[0x04 + index] = (uint32_t *)&m_m[4 + index];
		m_read2_ptr[0x08 + index] = &m_l[4 + index];
		m_read2_ptr[0x0c + index] = &m_l[4 + index];
	}

	// set up ALU register pointers
	m_alu_xregs[0] = &m_core.ax0;
	m_alu_xregs[1] = &m_core.ax1;
	m_alu_xregs[2] = &m_core.ar;
	m_alu_xregs[3] = &m_core.mr.mrx.mr0;
	m_alu_xregs[4] = &m_core.mr.mrx.mr1;
	m_alu_xregs[5] = &m_core.mr.mrx.mr2;
	m_alu_xregs[6] = &m_core.sr.srx.sr0;
	m_alu_xregs[7] = &m_core.sr.srx.sr1;
	m_alu_yregs[0] = &m_core.ay0;
	m_alu_yregs[1] = &m_core.ay1;
	m_alu_yregs[2] = &m_core.af;
	m_alu_yregs[3] = &m_core.zero;

	// set up MAC register pointers
	m_mac_xregs[0] = &m_core.mx0;
	m_mac_xregs[1] = &m_core.mx1;
	m_mac_xregs[2] = &m_core.ar;
	m_mac_xregs[3] = &m_core.mr.mrx.mr0;
	m_mac_xregs[4] = &m_core.mr.mrx.mr1;
	m_mac_xregs[5] = &m_core.mr.mrx.mr2;
	m_mac_xregs[6] = &m_core.sr.srx.sr0;
	m_mac_xregs[7] = &m_core.sr.srx.sr1;
	m_mac_yregs[0] = &m_core.my0;
	m_mac_yregs[1] = &m_core.my1;
	m_mac_yregs[2] = &m_core.mf;
	m_mac_yregs[3] = &m_core.zero;

	// set up shift register pointers
	m_shift_xregs[0] = &m_core.si;
	m_shift_xregs[1] = &m_core.si;
	m_shift_xregs[2] = &m_core.ar;
	m_shift_xregs[3] = &m_core.mr.mrx.mr0;
	m_shift_xregs[4] = &m_core.mr.mrx.mr1;
	m_shift_xregs[5] = &m_core.mr.mrx.mr2;
	m_shift_xregs[6] = &m_core.sr.srx.sr0;
	m_shift_xregs[7] = &m_core.sr.srx.sr1;

 reset();
 set_translation(translation_default());
 set_blocks(blocks_default());
}
inline uint16_t Adsp2104::data_read(uint32_t address){
	const uint32_t a=address&0x3fff;
	// Plain RAM published by the bus: identical value, no side effects.
	if(const Adsp2104DataView* v=data_view_)if(const uint16_t* word=v->read[a])return *word;
	return bus_.read_data(uint16_t(a));
}
inline void Adsp2104::data_write(uint32_t address,uint16_t data){
	const uint32_t a=address&0x3fff;
	if(const Adsp2104DataView* v=data_view_)if(uint16_t* word=v->write[a]){
		if(*v->log)v->undo->push_back({word,*word});
		*word=data;return;
	}
	bus_.write_data(uint16_t(a),data);
}
// Same contract as opcode fetches: the fetch view equals read_program exactly.
inline uint32_t Adsp2104::fetch_word(uint32_t a){
	if(const Adsp2104FetchView* v=fetch_view_){
		if(a<v->program_words)return v->program[a];
		if(a<0x800)return 0xffffffffu;
		if(!*v->sram_enabled)return 0xffffffffu;
		const uint32_t o=0x4800+2*(a-0x800);
		if(o+1<v->sram_words)return uint32_t(v->sram[o])|(uint32_t(v->sram[o+1])<<16);
	}
	return bus_.read_program(uint16_t(a));
}
inline uint32_t Adsp2104::program_read(uint32_t address){return fetch_word(address&0x3fff);}
inline void Adsp2104::program_write(uint32_t address,uint32_t data){bus_.write_program(uint16_t(address&0x3fff),data&0xffffff);}
inline uint32_t Adsp2104::opcode_read(){return fetch_word(m_pc&0x3fff);}
inline uint16_t Adsp2104::io_read(uint32_t){throw std::runtime_error("ADSP-2104 has no ADSP2181 I/O space");}
inline void Adsp2104::io_write(uint32_t,uint16_t){throw std::runtime_error("ADSP-2104 has no ADSP2181 I/O space");}
#include "adsp2104_ops.inc"
void Adsp2104::reset()
{
	// ensure that zero is zero
	m_core.zero.u = m_alt.zero.u = 0;

	// recompute the memory registers with their current values
	write_reg1(0x08, m_l[0]);   write_reg1(0x00, m_i[0]);
	write_reg1(0x09, m_l[1]);   write_reg1(0x01, m_i[1]);
	write_reg1(0x0a, m_l[2]);   write_reg1(0x02, m_i[2]);
	write_reg1(0x0b, m_l[3]);   write_reg1(0x03, m_i[3]);
	write_reg2(0x08, m_l[4]);   write_reg2(0x00, m_i[4]);
	write_reg2(0x09, m_l[5]);   write_reg2(0x01, m_i[5]);
	write_reg2(0x0a, m_l[6]);   write_reg2(0x02, m_i[6]);
	write_reg2(0x0b, m_l[7]);   write_reg2(0x03, m_i[7]);

	// reset overlays
	if (m_chip_type == CHIP_TYPE_ADSP2181)
	{
		m_pmovlay = m_dmovlay = 0;
		// PMOVLAY
		update_dmovlay();
	}

	// reset PC and loops
	m_pc = (m_chip_type >= CHIP_TYPE_ADSP2101) ? 0 : 4;
	m_ppc = m_pc;
	m_loop = 0xffff;
	m_loop_condition = 0;

	// reset status registers
	m_astat_clear = ~(CFLAG | VFLAG | NFLAG | ZFLAG);
	m_mstat = 0;
	m_sstat = 0x55;
	m_idle = 0;
	update_mstat();

	// reset stacks
	m_pc_sp = 0;
	m_cntr_sp = 0;
	m_stat_sp = 0;
	m_loop_sp = 0;

	// reset external I/O
	m_flagout = 0;
	m_flagin = 0;
	m_fl0 = 0;
	m_fl1 = 0;
	m_fl2 = 0;

	// reset interrupts
	m_imask = 0;
	for (int irq = 0; irq < 10; irq++)
		m_irq_state[irq] = m_irq_latch[irq] = CLEAR_LINE;
	irq_eligibility_valid_ = false;
}
bool Adsp2104::generate_irq(int which, int indx)
{
	// skip if masked
	if (!(m_imask & (0x20 >> indx)))
		return false;

	// clear the latch
	m_irq_latch[which] = 0;

	// push the PC and the status
	pc_stack_push();
	stat_stack_push();

	// vector to location & stop idling
	m_pc = 0x04 + indx * 4;
	m_idle = 0;

	// mask other interrupts based on the nesting bit
	if (m_icntl & 0x10) m_imask &= ~(0x3f >> indx);
	else m_imask &= ~0x3f;
	irq_eligibility_valid_ = false;

	return true;
}
void Adsp2104::refresh_irq_eligibility()const noexcept
{
 uint8_t pending=0;
 if((m_icntl&4)?m_irq_latch[ADSP2101_IRQ2]:m_irq_state[ADSP2101_IRQ2])pending|=0x20;
 if(m_irq_latch[ADSP2101_SPORT0_TX])pending|=0x10;
 if(m_irq_latch[ADSP2101_SPORT0_RX])pending|=0x08;
 if((m_icntl&2)?m_irq_latch[ADSP2101_IRQ1]:m_irq_state[ADSP2101_IRQ1])pending|=0x04;
 if((m_icntl&1)?m_irq_latch[ADSP2101_IRQ0]:m_irq_state[ADSP2101_IRQ0])pending|=0x02;
 if(m_irq_latch[ADSP2101_TIMER])pending|=0x01;
 eligible_irq_mask_=pending&m_imask;
 irq_eligibility_valid_=true;
}
void Adsp2104::check_irqs()
{
	if (!eligible_irq_mask())
		return;
	uint8_t check;

	// check IRQ2
	check = (m_icntl & 4) ? m_irq_latch[ADSP2101_IRQ2] : m_irq_state[ADSP2101_IRQ2];
	if (check && generate_irq(ADSP2101_IRQ2, 0))
		return;

	// check SPORT0 transmit
	check = m_irq_latch[ADSP2101_SPORT0_TX];
	if (check && generate_irq(ADSP2101_SPORT0_TX, 1))
		return;

	// check SPORT0 receive
	check = m_irq_latch[ADSP2101_SPORT0_RX];
	if (check && generate_irq(ADSP2101_SPORT0_RX, 2))
		return;

	// check IRQ1/SPORT1 transmit
	check = (m_icntl & 2) ? m_irq_latch[ADSP2101_IRQ1] : m_irq_state[ADSP2101_IRQ1];
	if (check && generate_irq(ADSP2101_IRQ1, 3))
		return;

	// check IRQ0/SPORT1 receive
	check = (m_icntl & 1) ? m_irq_latch[ADSP2101_IRQ0] : m_irq_state[ADSP2101_IRQ0];
	if (check && generate_irq(ADSP2101_IRQ0, 4))
		return;

	// check timer
	check = m_irq_latch[ADSP2101_TIMER];
	if (check && generate_irq(ADSP2101_TIMER, 5))
		return;
}
void Adsp2104::create_tables()
{
	// initialize the bit reversing table
	for (int i = 0; i < 0x4000; i++)
	{
		uint16_t data = 0;

		data |= (i >> 13) & 0x0001;
		data |= (i >> 11) & 0x0002;
		data |= (i >> 9)  & 0x0004;
		data |= (i >> 7)  & 0x0008;
		data |= (i >> 5)  & 0x0010;
		data |= (i >> 3)  & 0x0020;
		data |= (i >> 1)  & 0x0040;
		data |= (i << 1)  & 0x0080;
		data |= (i << 3)  & 0x0100;
		data |= (i << 5)  & 0x0200;
		data |= (i << 7)  & 0x0400;
		data |= (i << 9)  & 0x0800;
		data |= (i << 11) & 0x1000;
		data |= (i << 13) & 0x2000;

		m_reverse_table[i] = data;
	}

	// initialize the mask table
	for (int i = 0; i < 0x4000; i++)
	{
		if (i > 0x2000)      m_mask_table[i] = 0x0000;
		else if (i > 0x1000) m_mask_table[i] = 0x2000;
		else if (i > 0x0800) m_mask_table[i] = 0x3000;
		else if (i > 0x0400) m_mask_table[i] = 0x3800;
		else if (i > 0x0200) m_mask_table[i] = 0x3c00;
		else if (i > 0x0100) m_mask_table[i] = 0x3e00;
		else if (i > 0x0080) m_mask_table[i] = 0x3f00;
		else if (i > 0x0040) m_mask_table[i] = 0x3f80;
		else if (i > 0x0020) m_mask_table[i] = 0x3fc0;
		else if (i > 0x0010) m_mask_table[i] = 0x3fe0;
		else if (i > 0x0008) m_mask_table[i] = 0x3ff0;
		else if (i > 0x0004) m_mask_table[i] = 0x3ff8;
		else if (i > 0x0002) m_mask_table[i] = 0x3ffc;
		else if (i > 0x0001) m_mask_table[i] = 0x3ffe;
		else                 m_mask_table[i] = 0x3fff;
	}

	// initialize the condition table
	for (int i = 0; i < 0x100; i++)
	{
		int az = ((i & ZFLAG) != 0);
		int an = ((i & NFLAG) != 0);
		int av = ((i & VFLAG) != 0);
		int ac = ((i & CFLAG) != 0);
		int mv = ((i & MVFLAG) != 0);
		int as = ((i & SFLAG) != 0);

		m_condition_table[i | 0x000] = az;
		m_condition_table[i | 0x100] = !az;
		m_condition_table[i | 0x200] = !((an ^ av) | az);
		m_condition_table[i | 0x300] = (an ^ av) | az;
		m_condition_table[i | 0x400] = an ^ av;
		m_condition_table[i | 0x500] = !(an ^ av);
		m_condition_table[i | 0x600] = av;
		m_condition_table[i | 0x700] = !av;
		m_condition_table[i | 0x800] = ac;
		m_condition_table[i | 0x900] = !ac;
		m_condition_table[i | 0xa00] = as;
		m_condition_table[i | 0xb00] = !as;
		m_condition_table[i | 0xc00] = mv;
		m_condition_table[i | 0xd00] = !mv;
		m_condition_table[i | 0xf00] = 1;
	}
}
// One instruction after its fetch: the original loop body, shared by
// execute_run and execute_planned so both run identical code.
template<bool Fixed,uint32_t OPC>
GDL_ADSP_ALWAYS_INLINE inline void Adsp2104::execute_op(uint32_t op)
{
		// advance to the next instruction
		if (m_pc != m_loop)
			m_pc++;

		// handle looping
		else
		{
			// condition not met, keep looping
			if (condition(m_loop_condition))
				m_pc = pc_stack_top();

			// condition met; pop the PC and loop stacks and fall through
			else
			{
				loop_stack_pop();
				pc_stack_pop_val();
				m_pc++;
			}
		}

		// parse the instruction
		uint32_t temp;
		// A translated handler switches on a constant expression, so the
		// front end emits only the live case (and its always-inlined helper).
		switch (Fixed ? uint32_t(BIT(OPC, 16, 8)) : uint32_t(BIT(op, 16, 8)))
		{
			case 0x00:
				// 00000000 00000000 00000000  NOP
				break;
			case 0x01:
				// 00000001 0xxxxxxx xxxxxxxx  dst = IO(x)
				// 00000001 1xxxxxxx xxxxxxxx  IO(x) = dst
				// ADSP-218x only
				if (m_chip_type >= CHIP_TYPE_ADSP2181)
				{
					if (!BIT(op, 15))
						write_reg0(BIT(op, 0, 4), io_read(BIT(op, 4, 11)));
					else
						io_write(BIT(op, 4, 11), read_reg0(BIT(op, 0, 4)));
				}
				break;
			case 0x02:
				// 00000010 0000xxxx xxxxxxxx  modify flag out
				// 00000010 10000000 00000000  idle
				// 00000010 10000000 0000xxxx  idle (n)
				if (BIT(op, 15))
				{
					m_idle = 1;
					m_icount = 0;
				}
				else
				{
					if (condition(BIT(op, 0, 4)))
					{
						if (BIT(op, 5)) m_flagout = 0;
						if (BIT(op, 4)) m_flagout ^= 1;
						if (m_chip_type >= CHIP_TYPE_ADSP2101)
						{
							if (BIT(op, 7)) m_fl0 = 0;
							if (BIT(op, 6)) m_fl0 ^= 1;
							if (BIT(op, 9)) m_fl1 = 0;
							if (BIT(op, 8)) m_fl1 ^= 1;
							if (BIT(op, 11)) m_fl2 = 0;
							if (BIT(op, 10)) m_fl2 ^= 1;
						}
					}
				}
				break;
			case 0x03:
				// 00000011 xxxxxxxx xxxxxxxx  call or jump on flag in
				if (BIT(op, 1) ? m_flagin : !m_flagin)
				{
					if (BIT(op, 0))
						pc_stack_push();
					m_pc = BIT(op, 4, 12) | BIT(op, 2, 2) << 12;
				}
				break;
			case 0x04:
				// 00000100 00000000 000xxxxx  stack control
				if (BIT(op, 4)) pc_stack_pop_val();
				if (BIT(op, 3)) loop_stack_pop();
				if (BIT(op, 2)) cntr_stack_pop();
				if (BIT(op, 1))
				{
					if (BIT(op, 0)) stat_stack_pop();
					else stat_stack_push();
				}
				break;
			case 0x05:
				// 00000101 00000000 00000000  saturate MR
				if (GET_MV)
				{
					if (m_core.mr.mrx.mr2.u & 0x80)
						m_core.mr.mrx.mr2.u = 0xffff, m_core.mr.mrx.mr1.u = 0x8000, m_core.mr.mrx.mr0.u = 0x0000;
					else
						m_core.mr.mrx.mr2.u = 0x0000, m_core.mr.mrx.mr1.u = 0x7fff, m_core.mr.mrx.mr0.u = 0xffff;
				}
				break;
			case 0x06:
				// 00000110 000xxxxx 00000000  DIVS
				{
					int xop = BIT(op, 8, 3);
					int yop = BIT(op, 11, 2);

					xop = ALU_GETXREG_UNSIGNED(xop);
					yop = ALU_GETYREG_UNSIGNED(yop);

					temp = xop ^ yop;
					m_astat = (m_astat & ~QFLAG) | ((temp >> 10) & QFLAG);
					m_core.af.u = (yop << 1) | (m_core.ay0.u >> 15);
					m_core.ay0.u = (m_core.ay0.u << 1) | (temp >> 15);
				}
				break;
			case 0x07:
				// 00000111 00010xxx 00000000  DIVQ
				{
					int xop = BIT(op, 8, 3);
					int res;

					xop = ALU_GETXREG_UNSIGNED(xop);

					if (GET_Q)
						res = m_core.af.u + xop;
					else
						res = m_core.af.u - xop;

					temp = res ^ xop;
					m_astat = (m_astat & ~QFLAG) | ((temp >> 10) & QFLAG);
					m_core.af.u = (res << 1) | (m_core.ay0.u >> 15);
					m_core.ay0.u = (m_core.ay0.u << 1) | ((~temp >> 15) & 0x0001);
				}
				break;
			case 0x08:
				// 00001000 00000000 0000xxxx  reserved
				break;
			case 0x09:
				// 00001001 00000000 000xxxxx  modify address register
				temp = BIT(op, 2, 3);
				modify_address(temp, (temp & 4) | (op & 3));
				break;
			case 0x0a:
				// 00001010 00000000 000xxxxx  conditional return
				if (condition(BIT(op, 0, 4)))
				{
					pc_stack_pop();

					// RTI case
					if (BIT(op, 4))
						stat_stack_pop();
				}
				break;
			case 0x0b:
				// 00001011 00000000 xxxxxxxx  conditional jump (indirect address)
				if (condition(BIT(op, 0, 4)))
				{
					if (BIT(op, 4))
						pc_stack_push();
					m_pc = m_i[4 + BIT(op, 6, 2)] & 0x3fff;
				}
				break;
			case 0x0c:
				// 00001100 xxxxxxxx xxxxxxxx  mode control
				if (m_chip_type >= CHIP_TYPE_ADSP2101)
				{
					if (BIT(op, 3)) m_mstat = BIT(op, 2) ? (m_mstat | MSTAT_GOMODE) : (m_mstat & ~MSTAT_GOMODE);
					if (BIT(op, 13)) m_mstat = BIT(op, 12) ? (m_mstat | MSTAT_INTEGER) : (m_mstat & ~MSTAT_INTEGER);
					if (BIT(op, 15)) m_mstat = BIT(op, 14) ? (m_mstat | MSTAT_TIMER) : (m_mstat & ~MSTAT_TIMER);
				}
				if (BIT(op, 5)) m_mstat = BIT(op, 4) ? (m_mstat | MSTAT_BANK) : (m_mstat & ~MSTAT_BANK);
				if (BIT(op, 7)) m_mstat = BIT(op, 6) ? (m_mstat | MSTAT_REVERSE) : (m_mstat & ~MSTAT_REVERSE);
				if (BIT(op, 9)) m_mstat = BIT(op, 8) ? (m_mstat | MSTAT_STICKYV) : (m_mstat & ~MSTAT_STICKYV);
				if (BIT(op, 11)) m_mstat = BIT(op, 10) ? (m_mstat | MSTAT_SATURATE) : (m_mstat & ~MSTAT_SATURATE);
				update_mstat();
				break;
			case 0x0d:
				// 00001101 0000xxxx xxxxxxxx  internal data move
				switch (BIT(op, 8, 4))
				{
					case 0x00:  write_reg0(BIT(op, 4, 4), read_reg0(BIT(op, 0, 4))); break;
					case 0x01:  write_reg0(BIT(op, 4, 4), read_reg1(BIT(op, 0, 4))); break;
					case 0x02:  write_reg0(BIT(op, 4, 4), read_reg2(BIT(op, 0, 4))); break;
					case 0x03:  write_reg0(BIT(op, 4, 4), read_reg3(BIT(op, 0, 4))); break;
					case 0x04:  write_reg1(BIT(op, 4, 4), read_reg0(BIT(op, 0, 4))); break;
					case 0x05:  write_reg1(BIT(op, 4, 4), read_reg1(BIT(op, 0, 4))); break;
					case 0x06:  write_reg1(BIT(op, 4, 4), read_reg2(BIT(op, 0, 4))); break;
					case 0x07:  write_reg1(BIT(op, 4, 4), read_reg3(BIT(op, 0, 4))); break;
					case 0x08:  write_reg2(BIT(op, 4, 4), read_reg0(BIT(op, 0, 4))); break;
					case 0x09:  write_reg2(BIT(op, 4, 4), read_reg1(BIT(op, 0, 4))); break;
					case 0x0a:  write_reg2(BIT(op, 4, 4), read_reg2(BIT(op, 0, 4))); break;
					case 0x0b:  write_reg2(BIT(op, 4, 4), read_reg3(BIT(op, 0, 4))); break;
					case 0x0c:  write_reg3(BIT(op, 4, 4), read_reg0(BIT(op, 0, 4))); break;
					case 0x0d:  write_reg3(BIT(op, 4, 4), read_reg1(BIT(op, 0, 4))); break;
					case 0x0e:  write_reg3(BIT(op, 4, 4), read_reg2(BIT(op, 0, 4))); break;
					case 0x0f:  write_reg3(BIT(op, 4, 4), read_reg3(BIT(op, 0, 4))); break;
				}
				break;
			case 0x0e:
				// 00001110 0xxxxxxx xxxxxxxx  conditional shift
				if (condition(BIT(op, 0, 4))) shift_op_t<Fixed>(op);
				break;
			case 0x0f:
				// 00001111 0xxxxxxx xxxxxxxx  shift immediate
				shift_op_imm_t<Fixed>(op);
				break;
			case 0x10:
				// 00010000 0xxxxxxx xxxxxxxx  shift with internal data register move
				shift_op_t<Fixed>(op);
				temp = read_reg0(BIT(op, 0, 4));
				write_reg0(BIT(op, 4, 4), temp);
				break;
			case 0x11:
				// 00010001 xxxxxxxx xxxxxxxx  shift with pgm memory read/write
				if (BIT(op, 15))
				{
					pgm_write_dag2(op, read_reg0(BIT(op, 4, 4)));
					shift_op_t<Fixed>(op);
				}
				else
				{
					shift_op_t<Fixed>(op);
					write_reg0(BIT(op, 4, 4), pgm_read_dag2(op));
				}
				break;
			case 0x12:
				// 00010010 xxxxxxxx xxxxxxxx  shift with data memory read/write DAG1
				if (BIT(op, 15))
				{
					data_write_dag1(op, read_reg0(BIT(op, 4, 4)));
					shift_op_t<Fixed>(op);
				}
				else
				{
					shift_op_t<Fixed>(op);
					write_reg0(BIT(op, 4, 4), data_read_dag1(op));
				}
				break;
			case 0x13:
				// 00010011 xxxxxxxx xxxxxxxx  shift with data memory read/write DAG2
				if (BIT(op, 15))
				{
					data_write_dag2(op, read_reg0(BIT(op, 4, 4)));
					shift_op_t<Fixed>(op);
				}
				else
				{
					shift_op_t<Fixed>(op);
					write_reg0(BIT(op, 4, 4), data_read_dag2(op));
				}
				break;
			case 0x14: case 0x15: case 0x16: case 0x17:
				// 000101xx xxxxxxxx xxxxxxxx  do until
				loop_stack_push(op & 0x3ffff);
				pc_stack_push();
				break;
			case 0x18: case 0x19: case 0x1a: case 0x1b:
				// 000110xx xxxxxxxx xxxxxxxx  conditional jump (immediate addr)
				if (condition(BIT(op, 0, 4)))
				{
					m_pc = BIT(op, 4, 14);
					// check for a busy loop
					if (m_pc == m_ppc)
						m_icount = 0;
				}
				break;
			case 0x1c: case 0x1d: case 0x1e: case 0x1f:
				// 000111xx xxxxxxxx xxxxxxxx  conditional call (immediate addr)
				if (condition(BIT(op, 0, 4)))
				{
					pc_stack_push();
					m_pc = BIT(op, 4, 14);
				}
				break;
			case 0x20: case 0x21:
				// 0010000x xxxxxxxx xxxxxxxx  conditional MAC to MR
				if (condition(BIT(op, 0, 4)))
				{
					if (m_chip_type >= CHIP_TYPE_ADSP2181 && (op & 0x0018f0) == 0x000010)
						mac_op_mr_xop_t<Fixed>(op);
					else
						mac_op_mr_t<Fixed>(op);
				}
				break;
			case 0x22: case 0x23:
				// 0010001x xxxxxxxx xxxxxxxx  conditional ALU to AR
				if (condition(BIT(op, 0, 4)))
				{
					if (m_chip_type >= CHIP_TYPE_ADSP2181 && BIT(op, 4))
						alu_op_ar_const_t<Fixed>(op);
					else
						alu_op_ar_t<Fixed>(op);
				}
				break;
			case 0x24: case 0x25:
				// 0010010x xxxxxxxx xxxxxxxx  conditional MAC to MF
				if (condition(BIT(op, 0, 4)))
				{
					if (m_chip_type >= CHIP_TYPE_ADSP2181 && (op & 0x0018f0) == 0x000010)
						mac_op_mf_xop_t<Fixed>(op);
					else
						mac_op_mf_t<Fixed>(op);
				}
				break;
			case 0x26: case 0x27:
				// 0010011x xxxxxxxx xxxxxxxx  conditional ALU to AF
				if (condition(BIT(op, 0, 4)))
				{
					if (m_chip_type >= CHIP_TYPE_ADSP2181 && BIT(op, 4))
						alu_op_af_const_t<Fixed>(op);
					else
						alu_op_af_t<Fixed>(op);
				}
				break;
			case 0x28: case 0x29:
				// 0010100x xxxxxxxx xxxxxxxx  MAC to MR with internal data register move
				temp = read_reg0(BIT(op, 0, 4));
				mac_op_mr_t<Fixed>(op);
				write_reg0(BIT(op, 4, 4), temp);
				break;
			case 0x2a: case 0x2b:
				// 0010101x xxxxxxxx xxxxxxxx  ALU to AR with internal data register move
				if (m_chip_type >= CHIP_TYPE_ADSP2181 && BIT(op, 0, 8) == 0xaa)
					alu_op_none_t<Fixed>(op);
				else
				{
					temp = read_reg0(BIT(op, 0, 4));
					alu_op_ar_t<Fixed>(op);
					write_reg0(BIT(op, 4, 4), temp);
				}
				break;
			case 0x2c: case 0x2d:
				// 0010110x xxxxxxxx xxxxxxxx  MAC to MF with internal data register move
				temp = read_reg0(BIT(op, 0, 4));
				mac_op_mf_t<Fixed>(op);
				write_reg0(BIT(op, 4, 4), temp);
				break;
			case 0x2e: case 0x2f:
				// 0010111x xxxxxxxx xxxxxxxx  ALU to AF with internal data register move
				temp = read_reg0(BIT(op, 0, 4));
				alu_op_af_t<Fixed>(op);
				write_reg0(BIT(op, 4, 4), temp);
				break;
			case 0x30: case 0x31: case 0x32: case 0x33:
				// 001100xx xxxxxxxx xxxxxxxx  load non-data register immediate (group 0)
				write_reg0(BIT(op, 0, 4), util::sext(op >> 4, 14));
				break;
			case 0x34: case 0x35: case 0x36: case 0x37:
				// 001101xx xxxxxxxx xxxxxxxx  load non-data register immediate (group 1)
				write_reg1(BIT(op, 0, 4), util::sext(op >> 4, 14));
				break;
			case 0x38: case 0x39: case 0x3a: case 0x3b:
				// 001110xx xxxxxxxx xxxxxxxx  load non-data register immediate (group 2)
				write_reg2(BIT(op, 0, 4), util::sext(op >> 4, 14));
				break;
			case 0x3c: case 0x3d: case 0x3e: case 0x3f:
				// 001111xx xxxxxxxx xxxxxxxx  load non-data register immediate (group 3)
				write_reg3(BIT(op, 0, 4), util::sext(op >> 4, 14));
				break;
			case 0x40: case 0x41: case 0x42: case 0x43: case 0x44: case 0x45: case 0x46: case 0x47:
			case 0x48: case 0x49: case 0x4a: case 0x4b: case 0x4c: case 0x4d: case 0x4e: case 0x4f:
				// 0100xxxx xxxxxxxx xxxxxxxx  load data register immediate
				write_reg0(BIT(op, 0, 4), BIT(op, 4, 16));
				break;
			case 0x50: case 0x51:
				// 0101000x xxxxxxxx xxxxxxxx  MAC to MR with pgm memory read
				mac_op_mr_t<Fixed>(op);
				write_reg0(BIT(op, 4, 4), pgm_read_dag2(op));
				break;
			case 0x52: case 0x53:
				// 0101001x xxxxxxxx xxxxxxxx  ALU to AR with pgm memory read
				alu_op_ar_t<Fixed>(op);
				write_reg0(BIT(op, 4, 4), pgm_read_dag2(op));
				break;
			case 0x54: case 0x55:
				// 0101010x xxxxxxxx xxxxxxxx  MAC to MF with pgm memory read
				mac_op_mf_t<Fixed>(op);
				write_reg0(BIT(op, 4, 4), pgm_read_dag2(op));
				break;
			case 0x56: case 0x57:
				// 0101011x xxxxxxxx xxxxxxxx  ALU to AF with pgm memory read
				alu_op_af_t<Fixed>(op);
				write_reg0(BIT(op, 4, 4), pgm_read_dag2(op));
				break;
			case 0x58: case 0x59:
				// 0101100x xxxxxxxx xxxxxxxx  MAC to MR with pgm memory write
				pgm_write_dag2(op, read_reg0(BIT(op, 4, 4)));
				mac_op_mr_t<Fixed>(op);
				break;
			case 0x5a: case 0x5b:
				// 0101101x xxxxxxxx xxxxxxxx  ALU to AR with pgm memory write
				pgm_write_dag2(op, read_reg0(BIT(op, 4, 4)));
				alu_op_ar_t<Fixed>(op);
				break;
			case 0x5c: case 0x5d:
				// 0101110x xxxxxxxx xxxxxxxx  ALU to MR with pgm memory write
				pgm_write_dag2(op, read_reg0(BIT(op, 4, 4)));
				mac_op_mf_t<Fixed>(op);
				break;
			case 0x5e: case 0x5f:
				// 0101111x xxxxxxxx xxxxxxxx  ALU to MF with pgm memory write
				pgm_write_dag2(op, read_reg0(BIT(op, 4, 4)));
				alu_op_af_t<Fixed>(op);
				break;
			case 0x60: case 0x61:
				// 0110000x xxxxxxxx xxxxxxxx  MAC to MR with data memory read DAG1
				mac_op_mr_t<Fixed>(op);
				write_reg0(BIT(op, 4, 4), data_read_dag1(op));
				break;
			case 0x62: case 0x63:
				// 0110001x xxxxxxxx xxxxxxxx  ALU to AR with data memory read DAG1
				alu_op_ar_t<Fixed>(op);
				write_reg0(BIT(op, 4, 4), data_read_dag1(op));
				break;
			case 0x64: case 0x65:
				// 0110010x xxxxxxxx xxxxxxxx  MAC to MF with data memory read DAG1
				mac_op_mf_t<Fixed>(op);
				write_reg0(BIT(op, 4, 4), data_read_dag1(op));
				break;
			case 0x66: case 0x67:
				// 0110011x xxxxxxxx xxxxxxxx  ALU to AF with data memory read DAG1
				alu_op_af_t<Fixed>(op);
				write_reg0(BIT(op, 4, 4), data_read_dag1(op));
				break;
			case 0x68: case 0x69:
				// 0110100x xxxxxxxx xxxxxxxx  MAC to MR with data memory write DAG1
				data_write_dag1(op, read_reg0(BIT(op, 4, 4)));
				mac_op_mr_t<Fixed>(op);
				break;
			case 0x6a: case 0x6b:
				// 0110101x xxxxxxxx xxxxxxxx  ALU to AR with data memory write DAG1
				data_write_dag1(op, read_reg0(BIT(op, 4, 4)));
				alu_op_ar_t<Fixed>(op);
				break;
			case 0x6c: case 0x6d:
				// 0111110x xxxxxxxx xxxxxxxx  MAC to MF with data memory write DAG1
				data_write_dag1(op, read_reg0(BIT(op, 4, 4)));
				mac_op_mf_t<Fixed>(op);
				break;
			case 0x6e: case 0x6f:
				// 0111111x xxxxxxxx xxxxxxxx  ALU to AF with data memory write DAG1
				data_write_dag1(op, read_reg0(BIT(op, 4, 4)));
				alu_op_af_t<Fixed>(op);
				break;
			case 0x70: case 0x71:
				// 0111000x xxxxxxxx xxxxxxxx  MAC to MR with data memory read DAG2
				mac_op_mr_t<Fixed>(op);
				write_reg0(BIT(op, 4, 4), data_read_dag2(op));
				break;
			case 0x72: case 0x73:
				// 0111001x xxxxxxxx xxxxxxxx  ALU to AR with data memory read DAG2
				alu_op_ar_t<Fixed>(op);
				write_reg0(BIT(op, 4, 4), data_read_dag2(op));
				break;
			case 0x74: case 0x75:
				// 0111010x xxxxxxxx xxxxxxxx  MAC to MF with data memory read DAG2
				mac_op_mf_t<Fixed>(op);
				write_reg0(BIT(op, 4, 4), data_read_dag2(op));
				break;
			case 0x76: case 0x77:
				// 0111011x xxxxxxxx xxxxxxxx  ALU to AF with data memory read DAG2
				alu_op_af_t<Fixed>(op);
				write_reg0(BIT(op, 4, 4), data_read_dag2(op));
				break;
			case 0x78: case 0x79:
				// 0111100x xxxxxxxx xxxxxxxx  MAC to MR with data memory write DAG2
				data_write_dag2(op, read_reg0(BIT(op, 4, 4)));
				mac_op_mr_t<Fixed>(op);
				break;
			case 0x7a: case 0x7b:
				// 0111101x xxxxxxxx xxxxxxxx  ALU to AR with data memory write DAG2
				data_write_dag2(op, read_reg0(BIT(op, 4, 4)));
				alu_op_ar_t<Fixed>(op);
				break;
			case 0x7c: case 0x7d:
				// 0111110x xxxxxxxx xxxxxxxx  MAC to MF with data memory write DAG2
				data_write_dag2(op, read_reg0(BIT(op, 4, 4)));
				mac_op_mf_t<Fixed>(op);
				break;
			case 0x7e: case 0x7f:
				// 0111111x xxxxxxxx xxxxxxxx  ALU to AF with data memory write DAG2
				data_write_dag2(op, read_reg0(BIT(op, 4, 4)));
				alu_op_af_t<Fixed>(op);
				break;
			case 0x80: case 0x81: case 0x82: case 0x83:
				// 100000xx xxxxxxxx xxxxxxxx  read data memory (immediate addr) to reg group 0
				write_reg0(BIT(op, 0, 4), data_read(BIT(op, 4, 14)));
				break;
			case 0x84: case 0x85: case 0x86: case 0x87:
				// 100001xx xxxxxxxx xxxxxxxx  read data memory (immediate addr) to reg group 1
				write_reg1(BIT(op, 0, 4), data_read(BIT(op, 4, 14)));
				break;
			case 0x88: case 0x89: case 0x8a: case 0x8b:
				// 100010xx xxxxxxxx xxxxxxxx  read data memory (immediate addr) to reg group 2
				write_reg2(BIT(op, 0, 4), data_read(BIT(op, 4, 14)));
				break;
			case 0x8c: case 0x8d: case 0x8e: case 0x8f:
				// 100011xx xxxxxxxx xxxxxxxx  read data memory (immediate addr) to reg group 3
				write_reg3(BIT(op, 0, 4), data_read(BIT(op, 4, 14)));
				break;
			case 0x90: case 0x91: case 0x92: case 0x93:
				// 1001xxxx xxxxxxxx xxxxxxxx  write data memory (immediate addr) from reg group 0
				data_write(BIT(op, 4, 14), read_reg0(BIT(op, 0, 4)));
				break;
			case 0x94: case 0x95: case 0x96: case 0x97:
				// 1001xxxx xxxxxxxx xxxxxxxx  write data memory (immediate addr) from reg group 1
				data_write(BIT(op, 4, 14), read_reg1(BIT(op, 0, 4)));
				break;
			case 0x98: case 0x99: case 0x9a: case 0x9b:
				// 1001xxxx xxxxxxxx xxxxxxxx  write data memory (immediate addr) from reg group 2
				data_write(BIT(op, 4, 14), read_reg2(BIT(op, 0, 4)));
				break;
			case 0x9c: case 0x9d: case 0x9e: case 0x9f:
				// 1001xxxx xxxxxxxx xxxxxxxx  write data memory (immediate addr) from reg group 3
				data_write(BIT(op, 4, 14), read_reg3(BIT(op, 0, 4)));
				break;
			case 0xa0: case 0xa1: case 0xa2: case 0xa3: case 0xa4: case 0xa5: case 0xa6: case 0xa7:
			case 0xa8: case 0xa9: case 0xaa: case 0xab: case 0xac: case 0xad: case 0xae: case 0xaf:
				// 1010xxxx xxxxxxxx xxxxxxxx  data memory write (immediate) DAG1
				data_write_dag1(op, BIT(op, 4, 16));
				break;
			case 0xb0: case 0xb1: case 0xb2: case 0xb3: case 0xb4: case 0xb5: case 0xb6: case 0xb7:
			case 0xb8: case 0xb9: case 0xba: case 0xbb: case 0xbc: case 0xbd: case 0xbe: case 0xbf:
				// 1011xxxx xxxxxxxx xxxxxxxx  data memory write (immediate) DAG2
				data_write_dag2(op, BIT(op, 4, 16));
				break;
			case 0xc0: case 0xc1:
				// 1100000x xxxxxxxx xxxxxxxx  MAC to MR with data read to AX0 & pgm read to AY0
				mac_op_mr_t<Fixed>(op);
				m_core.ax0.u = data_read_dag1(op);
				m_core.ay0.u = pgm_read_dag2(op >> 4);
				break;
			case 0xc2: case 0xc3:
				// 1100001x xxxxxxxx xxxxxxxx  ALU to AR with data read to AX0 & pgm read to AY0
				alu_op_ar_t<Fixed>(op);
				m_core.ax0.u = data_read_dag1(op);
				m_core.ay0.u = pgm_read_dag2(op >> 4);
				break;
			case 0xc4: case 0xc5:
				// 1100010x xxxxxxxx xxxxxxxx  MAC to MR with data read to AX1 & pgm read to AY0
				mac_op_mr_t<Fixed>(op);
				m_core.ax1.u = data_read_dag1(op);
				m_core.ay0.u = pgm_read_dag2(op >> 4);
				break;
			case 0xc6: case 0xc7:
				// 1100011x xxxxxxxx xxxxxxxx  ALU to AR with data read to AX1 & pgm read to AY0
				alu_op_ar_t<Fixed>(op);
				m_core.ax1.u = data_read_dag1(op);
				m_core.ay0.u = pgm_read_dag2(op >> 4);
				break;
			case 0xc8: case 0xc9:
				// 1100100x xxxxxxxx xxxxxxxx  MAC to MR with data read to MX0 & pgm read to AY0
				mac_op_mr_t<Fixed>(op);
				m_core.mx0.u = data_read_dag1(op);
				m_core.ay0.u = pgm_read_dag2(op >> 4);
				break;
			case 0xca: case 0xcb:
				// 1100101x xxxxxxxx xxxxxxxx  ALU to AR with data read to MX0 & pgm read to AY0
				alu_op_ar_t<Fixed>(op);
				m_core.mx0.u = data_read_dag1(op);
				m_core.ay0.u = pgm_read_dag2(op >> 4);
				break;
			case 0xcc: case 0xcd:
				// 1100110x xxxxxxxx xxxxxxxx  MAC to MR with data read to MX1 & pgm read to AY0
				mac_op_mr_t<Fixed>(op);
				m_core.mx1.u = data_read_dag1(op);
				m_core.ay0.u = pgm_read_dag2(op >> 4);
				break;
			case 0xce: case 0xcf:
				// 1100111x xxxxxxxx xxxxxxxx  ALU to AR with data read to MX1 & pgm read to AY0
				alu_op_ar_t<Fixed>(op);
				m_core.mx1.u = data_read_dag1(op);
				m_core.ay0.u = pgm_read_dag2(op >> 4);
				break;
			case 0xd0: case 0xd1:
				// 1101000x xxxxxxxx xxxxxxxx  MAC to MR with data read to AX0 & pgm read to AY1
				mac_op_mr_t<Fixed>(op);
				m_core.ax0.u = data_read_dag1(op);
				m_core.ay1.u = pgm_read_dag2(op >> 4);
				break;
			case 0xd2: case 0xd3:
				// 1101001x xxxxxxxx xxxxxxxx  ALU to AR with data read to AX0 & pgm read to AY1
				alu_op_ar_t<Fixed>(op);
				m_core.ax0.u = data_read_dag1(op);
				m_core.ay1.u = pgm_read_dag2(op >> 4);
				break;
			case 0xd4: case 0xd5:
				// 1101010x xxxxxxxx xxxxxxxx  MAC to MR with data read to AX1 & pgm read to AY1
				mac_op_mr_t<Fixed>(op);
				m_core.ax1.u = data_read_dag1(op);
				m_core.ay1.u = pgm_read_dag2(op >> 4);
				break;
			case 0xd6: case 0xd7:
				// 1101011x xxxxxxxx xxxxxxxx  ALU to AR with data read to AX1 & pgm read to AY1
				alu_op_ar_t<Fixed>(op);
				m_core.ax1.u = data_read_dag1(op);
				m_core.ay1.u = pgm_read_dag2(op >> 4);
				break;
			case 0xd8: case 0xd9:
				// 1101100x xxxxxxxx xxxxxxxx  MAC to MR with data read to MX0 & pgm read to AY1
				mac_op_mr_t<Fixed>(op);
				m_core.mx0.u = data_read_dag1(op);
				m_core.ay1.u = pgm_read_dag2(op >> 4);
				break;
			case 0xda: case 0xdb:
				// 1101101x xxxxxxxx xxxxxxxx  ALU to AR with data read to MX0 & pgm read to AY1
				alu_op_ar_t<Fixed>(op);
				m_core.mx0.u = data_read_dag1(op);
				m_core.ay1.u = pgm_read_dag2(op >> 4);
				break;
			case 0xdc: case 0xdd:
				// 1101110x xxxxxxxx xxxxxxxx  MAC to MR with data read to MX1 & pgm read to AY1
				mac_op_mr_t<Fixed>(op);
				m_core.mx1.u = data_read_dag1(op);
				m_core.ay1.u = pgm_read_dag2(op >> 4);
				break;
			case 0xde: case 0xdf:
				// 1101111x xxxxxxxx xxxxxxxx  ALU to AR with data read to MX1 & pgm read to AY1
				alu_op_ar_t<Fixed>(op);
				m_core.mx1.u = data_read_dag1(op);
				m_core.ay1.u = pgm_read_dag2(op >> 4);
				break;
			case 0xe0: case 0xe1:
				// 1110000x xxxxxxxx xxxxxxxx  MAC to MR with data read to AX0 & pgm read to MY0
				mac_op_mr_t<Fixed>(op);
				m_core.ax0.u = data_read_dag1(op);
				m_core.my0.u = pgm_read_dag2(op >> 4);
				break;
			case 0xe2: case 0xe3:
				// 1110001x xxxxxxxx xxxxxxxx  ALU to AR with data read to AX0 & pgm read to MY0
				alu_op_ar_t<Fixed>(op);
				m_core.ax0.u = data_read_dag1(op);
				m_core.my0.u = pgm_read_dag2(op >> 4);
				break;
			case 0xe4: case 0xe5:
				// 1110010x xxxxxxxx xxxxxxxx  MAC to MR with data read to AX1 & pgm read to MY0
				mac_op_mr_t<Fixed>(op);
				m_core.ax1.u = data_read_dag1(op);
				m_core.my0.u = pgm_read_dag2(op >> 4);
				break;
			case 0xe6: case 0xe7:
				// 1110011x xxxxxxxx xxxxxxxx  ALU to AR with data read to AX1 & pgm read to MY0
				alu_op_ar_t<Fixed>(op);
				m_core.ax1.u = data_read_dag1(op);
				m_core.my0.u = pgm_read_dag2(op >> 4);
				break;
			case 0xe8: case 0xe9:
				// 1110100x xxxxxxxx xxxxxxxx  MAC to MR with data read to MX0 & pgm read to MY0
				mac_op_mr_t<Fixed>(op);
				m_core.mx0.u = data_read_dag1(op);
				m_core.my0.u = pgm_read_dag2(op >> 4);
				break;
			case 0xea: case 0xeb:
				// 1110101x xxxxxxxx xxxxxxxx  ALU to AR with data read to MX0 & pgm read to MY0
				alu_op_ar_t<Fixed>(op);
				m_core.mx0.u = data_read_dag1(op);
				m_core.my0.u = pgm_read_dag2(op >> 4);
				break;
			case 0xec: case 0xed:
				// 1110110x xxxxxxxx xxxxxxxx  MAC to MR with data read to MX1 & pgm read to MY0
				mac_op_mr_t<Fixed>(op);
				m_core.mx1.u = data_read_dag1(op);
				m_core.my0.u = pgm_read_dag2(op >> 4);
				break;
			case 0xee: case 0xef:
				// 1110111x xxxxxxxx xxxxxxxx  ALU to AR with data read to MX1 & pgm read to MY0
				alu_op_ar_t<Fixed>(op);
				m_core.mx1.u = data_read_dag1(op);
				m_core.my0.u = pgm_read_dag2(op >> 4);
				break;
			case 0xf0: case 0xf1:
				// 1111000x xxxxxxxx xxxxxxxx  MAC to MR with data read to AX0 & pgm read to MY1
				mac_op_mr_t<Fixed>(op);
				m_core.ax0.u = data_read_dag1(op);
				m_core.my1.u = pgm_read_dag2(op >> 4);
				break;
			case 0xf2: case 0xf3:
				// 1111001x xxxxxxxx xxxxxxxx  ALU to AR with data read to AX0 & pgm read to MY1
				alu_op_ar_t<Fixed>(op);
				m_core.ax0.u = data_read_dag1(op);
				m_core.my1.u = pgm_read_dag2(op >> 4);
				break;
			case 0xf4: case 0xf5:
				// 1111010x xxxxxxxx xxxxxxxx  MAC to MR with data read to AX1 & pgm read to MY1
				mac_op_mr_t<Fixed>(op);
				m_core.ax1.u = data_read_dag1(op);
				m_core.my1.u = pgm_read_dag2(op >> 4);
				break;
			case 0xf6: case 0xf7:
				// 1111011x xxxxxxxx xxxxxxxx  ALU to AR with data read to AX1 & pgm read to MY1
				alu_op_ar_t<Fixed>(op);
				m_core.ax1.u = data_read_dag1(op);
				m_core.my1.u = pgm_read_dag2(op >> 4);
				break;
			case 0xf8: case 0xf9:
				// 1111100x xxxxxxxx xxxxxxxx  MAC to MR with data read to MX0 & pgm read to MY1
				mac_op_mr_t<Fixed>(op);
				m_core.mx0.u = data_read_dag1(op);
				m_core.my1.u = pgm_read_dag2(op >> 4);
				break;
			case 0xfa: case 0xfb:
				// 1111101x xxxxxxxx xxxxxxxx  ALU to AR with data read to MX0 & pgm read to MY1
				alu_op_ar_t<Fixed>(op);
				m_core.mx0.u = data_read_dag1(op);
				m_core.my1.u = pgm_read_dag2(op >> 4);
				break;
			case 0xfc: case 0xfd:
				// 1111110x xxxxxxxx xxxxxxxx  MAC to MR with data read to MX1 & pgm read to MY1
				mac_op_mr_t<Fixed>(op);
				m_core.mx1.u = data_read_dag1(op);
				m_core.my1.u = pgm_read_dag2(op >> 4);
				break;
			case 0xfe: case 0xff:
				// 1111111x xxxxxxxx xxxxxxxx  ALU to AR with data read to MX1 & pgm read to MY1
				alu_op_ar_t<Fixed>(op);
				m_core.mx1.u = data_read_dag1(op);
				m_core.my1.u = pgm_read_dag2(op >> 4);
				break;
		}

		++instructions_;
		m_icount--;
}
// Ahead-of-time translated handlers: execute_op with a constant opcode.
template<uint32_t OP> void Adsp2104::fixed_op(Adsp2104& cpu){cpu.execute_op<true,OP>(OP);}
Adsp2104::FixedFn Adsp2104::fixed_lookup(uint32_t op)noexcept{
 struct Entry {uint32_t op;FixedFn fn;};
 static constexpr Entry table[]={
#define GDL_ADSP_FIXED(o) {o,&Adsp2104::fixed_op<o>},
#include "adsp2104_fixed.inc"
#undef GDL_ADSP_FIXED
 };
 const Entry* end=table+sizeof(table)/sizeof(table[0]);
 const Entry* it=std::lower_bound(table,end,op,[](const Entry& e,uint32_t v){return e.op<v;});
 return it!=end&&it->op==op?it->fn:nullptr;
}
size_t Adsp2104::translated_opcodes()noexcept{
 return 0
#define GDL_ADSP_FIXED(o) +1
#include "adsp2104_fixed.inc"
#undef GDL_ADSP_FIXED
 ;
}
bool Adsp2104::translation_default()noexcept{
 // Read once per process: GDL_DCS_INTERPRETER=1 selects the plain interpreter.
 static const bool enabled=[]{const char* v=std::getenv("GDL_DCS_INTERPRETER");return !(v&&*v&&*v!='0');}();
 return enabled;
}
void Adsp2104::set_translation(bool enabled){
 if(!enabled){decoded_.reset();return;}
 if(!decoded_)decoded_.reset(new Decoded[0x4000]);
}
bool Adsp2104::blocks_default()noexcept{
 // Read once per process: GDL_DCS_BLOCKS=0 keeps the per-instruction run-ahead loop.
 static const bool enabled=[]{const char* v=std::getenv("GDL_DCS_BLOCKS");return !(v&&*v=='0');}();
 return enabled;
}
void Adsp2104::set_blocks(bool enabled){
 if(enabled==bool(block_at_))return;
 if(enabled)block_at_.reset(new BlockFn[0x4000]());else block_at_.reset();
 // Cached entries carry the block length of the previous setting: decode again.
 if(decoded_)decoded_.reset(new Decoded[0x4000]);
}
namespace {
// Static run-ahead classes (classify). KUnsafe must be zero: a fresh
// entry {0xffffffff, KUnsafe, address 0, interpreter} is already correct.
enum : uint8_t {KUnsafe,KPrivate,KSlow,KDag1Read,KDag1Write,KDag2Read,KDag2Write,KProgramWrite,KImmRead,KImmWrite};
struct StaticClass {uint8_t kind;uint16_t address;};
// Mirrors speculation_plan for an instruction at pc (<0x4000) once the
// per-state conditions it tests first (trace, chip, ASTAT range, pending
// MSTAT timer edge, eligible IRQ) are known to hold. Every opcode whose plan
// reads any other state (popped/written MSTAT, group3 registers) or that can
// change those conditions (MSTAT, IMASK, ICNTL, IFC, ASTAT writes, status
// pops) is KSlow: it is planned by speculation_plan itself and the
// conditions are re-evaluated after it runs. One definition serves the
// per-address cache (decode_entry) and the translated blocks (block_step).
constexpr StaticClass classify(uint32_t pc,uint32_t op)noexcept{
 const unsigned high=(op>>16)&0xff;
 if(op&0xff000000u)return {KUnsafe,0};
 switch(high){
 case 0x00:case 0x03:case 0x05:case 0x06:case 0x07:case 0x08:case 0x09:case 0x0b:
 case 0x0e:case 0x0f:case 0x10:
 case 0x14:case 0x15:case 0x16:case 0x17:
 case 0x1c:case 0x1d:case 0x1e:case 0x1f:
  return {KPrivate,0};
 case 0x02:return {uint8_t((op&0x8000)?KUnsafe:KPrivate),0};
 case 0x04:case 0x0a:case 0x0c:return {KSlow,0};
 case 0x0d:{
  const unsigned sg=(op>>8)&3,dg=(op>>10)&3;
  if(sg==3||dg==3)return {KSlow,0};
  return {uint8_t((dg==0||((op>>4)&15)<12)?KPrivate:KUnsafe),0};
 }
 case 0x11:return {uint8_t((op&0x8000)?KProgramWrite:KPrivate),0};
 case 0x12:return {uint8_t((op&0x8000)?KDag1Write:KDag1Read),0};
 case 0x13:return {uint8_t((op&0x8000)?KDag2Write:KDag2Read),0};
 case 0x18:case 0x19:case 0x1a:case 0x1b:return {uint8_t(((op>>4)&0x3fff)==pc?KUnsafe:KPrivate),0};
 default:break;
 }
 if(high<0x20)return {KUnsafe,0};
 if(high<=0x33)return {KPrivate,0};
 if(high<=0x3b)return {uint8_t((op&15)<12?KPrivate:KUnsafe),0};
 if(high<=0x3f)return {KSlow,0};
 if(high<=0x57)return {KPrivate,0};
 if(high<=0x5f)return {KProgramWrite,0};
 if(high<=0x67)return {KDag1Read,0};
 if(high<=0x6f)return {KDag1Write,0};
 if(high<=0x77)return {KDag2Read,0};
 if(high<=0x7f)return {KDag2Write,0};
 if(high<=0x9f){
  const unsigned group=(high>>2)&3;
  if(group==3)return {KSlow,0};
  const uint16_t address=uint16_t((op>>4)&0x3fff);
  if(high<=0x8f)return {uint8_t((group==0||(op&15)<12)?KImmRead:KUnsafe),address};
  return {KImmWrite,address};
 }
 if(high<=0xaf)return {KDag1Write,0};
 if(high<=0xbf)return {KDag2Write,0};
 return {KDag1Read,0};
}
}
void Adsp2104::decode_entry(Decoded& d,uint32_t pc,uint32_t op)noexcept{
 d.op=op;d.fn=(op&0xff000000u)?nullptr:fixed_lookup(op);
 const StaticClass c=classify(pc,op);
 d.kind=c.kind;d.address=c.address;d.block=0;
 if(BlockFn* const blocks=block_at_.get()){
  unsigned length=0;
  if(const BlockFn fn=block_lookup(pc,op,length)){blocks[pc]=fn;d.block=uint8_t(length);}
 }
}
// Translated blocks. block_step is one iteration of run_planned_translated for
// the instruction OP at address PC, with everything that depends only on
// (PC, OP) resolved at compile time: 1 = admitted and executed, 0 = not
// admitted here (nothing done; the per-instruction loop decides and reports),
// -1 = executed but charged other than one cycle.
template<uint32_t PC,uint32_t OP>
GDL_ADSP_ALWAYS_INLINE inline int Adsp2104::block_step(const SpecGate& gate,uint64_t& done){
 constexpr StaticClass c=classify(PC,OP);
 // The loop fetches the word at pc and looks its class up; here both are
 // known as long as pc and the program word are the ones compiled for.
 if(m_pc!=PC||fetch_word(PC)!=OP)return 0;
 switch(c.kind){
 case KPrivate:break;
 case KDag1Read:case KDag1Write:{
  const uint32_t i=m_i[(OP>>2)&3];
  const uint32_t a=((m_mstat&MSTAT_REVERSE)?m_reverse_table[i&0x3fff]:i)&0x3fff;
  if(c.kind==KDag1Read){if(a==gate.poll_address||!gate.fast_read[a])return 0;}
  else if(!gate.fast_write[a])return 0;
  break;
 }
 case KDag2Read:case KDag2Write:{
  const uint32_t a=m_i[4+((OP>>2)&3)]&0x3fff;
  if(c.kind==KDag2Read){if(a==gate.poll_address||!gate.fast_read[a])return 0;}
  else if(!gate.fast_write[a])return 0;
  break;
 }
 case KImmRead:if(c.address==gate.poll_address||!gate.fast_read[c.address&0x3fff])return 0;break;
 case KImmWrite:if(!gate.fast_write[c.address&0x3fff])return 0;break;
 // Unsafe, slow-planned and program-store instructions, and data without a
 // direct pointer, stay with the per-instruction loop.
 default:return 0;
 }
 m_icount=1;m_ppc=PC;
 execute_op<true,OP>(OP);
 if(m_icount!=0)return -1;
 ++done;
 return 1;
}
template<uint32_t PC,uint32_t OP,uint32_t... REST>
GDL_ADSP_ALWAYS_INLINE inline int Adsp2104::block_steps(const SpecGate& gate,uint64_t& done){
 const int result=block_step<PC,OP>(gate,done);
 if constexpr(sizeof...(REST)==0)return result;
 else{
  if(result<=0)return result;
  return block_steps<PC+1,REST...>(gate,done);
 }
}
template<uint32_t PC,uint32_t... OPS>
bool Adsp2104::fixed_block(Adsp2104& cpu,const SpecGate& gate,uint64_t budget,uint64_t& done){
 for(;;){
  const uint64_t before=done;
  if(cpu.block_steps<PC,OPS...>(gate,done)<0)return false;
  // A loop body returns to its first word: take the next pass here while the
  // budget still covers a whole pass and the last one made progress.
  if(done==before||cpu.m_pc!=PC||budget-done<sizeof...(OPS))return true;
 }
}
namespace {
template<class... T> constexpr uint32_t block_first(uint32_t first,T...)noexcept{return first;}
template<class... T> constexpr uint8_t block_count(T...)noexcept{return uint8_t(sizeof...(T));}
}
Adsp2104::BlockFn Adsp2104::block_lookup(uint32_t pc,uint32_t op,unsigned& length)noexcept{
 struct Entry {uint16_t pc;uint8_t length;uint32_t first;BlockFn fn;};
 static constexpr Entry table[]={
#define GDL_ADSP_BLOCK(start,...) {start,block_count(__VA_ARGS__),block_first(__VA_ARGS__),&Adsp2104::fixed_block<start,__VA_ARGS__>},
#include "adsp2104_blocks.inc"
#undef GDL_ADSP_BLOCK
 };
 const Entry* end=table+sizeof(table)/sizeof(table[0]);
 const Entry* it=std::lower_bound(table,end,pc,[](const Entry& e,uint32_t v){return e.pc<v;});
 if(it==end||it->pc!=pc||it->first!=op)return nullptr;
 length=it->length;return it->fn;
}
size_t Adsp2104::translated_blocks()noexcept{
 return 0
#define GDL_ADSP_BLOCK(start,...) +1
#include "adsp2104_blocks.inc"
#undef GDL_ADSP_BLOCK
 ;
}
inline bool Adsp2104::planned_globals_safe()const noexcept{
 return !(trace||m_chip_type!=CHIP_TYPE_ADSP2104||m_astat>0xff||
          ((m_mstat^m_mstat_prev)&MSTAT_TIMER)||enabled_irq_pending());
}
void Adsp2104::execute_run()
{
	check_irqs();

	do
	{
		// debugging
		m_ppc = m_pc;   // copy PC to previous PC

		// instruction fetch
		uint32_t op = opcode_read();
        if(trace)trace(*this,op);
		if(Decoded* table=decoded_.get()){
			// The cached handler is execute_op(op) itself, compiled for this word.
			Decoded& d=table[m_pc&0x3fff];
			if(d.op!=op)decode_entry(d,m_pc&0x3fff,op);
			if(const FixedFn fn=d.fn){fn(*this);continue;}
		}
		execute_op(op);
	} while (m_icount > 0);
}
unsigned Adsp2104::execute_planned(uint32_t op){
 // speculation_plan proved: no trace hook and no eligible interrupt, so
 // execute_run's check_irqs() would return at once; op is the word at pc.
 m_icount=1;m_ppc=m_pc;execute_op(op);
 return unsigned(1-m_icount);
}
unsigned Adsp2104::execute(unsigned cycles){
 if(!cycles)return 0;
 if(cycles>unsigned(std::numeric_limits<int>::max()))throw std::invalid_argument("ADSP cycle budget too large");
 m_icount=int(cycles);execute_run();return unsigned(int64_t(cycles)-m_icount);
}
bool Adsp2104::can_repeat_self_jump(uint32_t opcode)const noexcept{
 // Hardware-loop endpoints run stack/counter logic before executing the
 // opcode. Condition 14 also decrements CNTR, so neither can be folded.
 if(trace || (opcode&0xfffc0000u)!=0x00180000u || m_pc>0x3fff ||
    ((opcode>>4)&0x3fff)!=m_pc || m_pc==m_loop || m_astat>0xff)
  return false;
 const unsigned cond=opcode&15;
 if(cond==14 || !m_condition_table[(cond<<8)|m_astat])return false;
 return !enabled_irq_pending();
}
bool Adsp2104::can_repeat_polling_loop(unsigned threshold,unsigned branch_condition)const noexcept{
 // Neither arithmetic result overflows signed16 bits: I7 and threshold are
 // nonnegative14-bit values. Sticky overflow still affects the signed branch,
 // so include its retained flag instead of assuming a cleared arithmetic mode.
 if(trace||m_chip_type!=CHIP_TYPE_ADSP2104||m_pc>0x3ff9||m_astat>0xff||
    threshold>0x3fff||m_i[7]>0x3fff||m_core.zero.u!=0||
    (branch_condition!=4&&branch_condition!=5)||
    (m_loop>=m_pc&&m_loop<=m_pc+6)||enabled_irq_pending())return false;
 const bool overflow=(m_mstat&MSTAT_STICKYV)&&(m_astat&VFLAG);
 const bool less=(m_i[7]<threshold)^overflow;
 return branch_condition==4?less:!less;
}
bool Adsp2104::repeat_polling_loop(unsigned threshold,unsigned branch_condition,uint64_t iterations)noexcept{
 if(!can_repeat_polling_loop(threshold,branch_condition))return false;
 if(iterations){
  // Apply one iteration's idempotent register result with the original ALU
  // helpers, preserving sticky/saturation modes and every untouched flag.
  // AR=0 makes the conditional call not taken even in saturation mode, since
  // its Z flag is computed before saturation. I7 is then copied over AR.
  m_core.ar.u=0;
  alu_op_ar(0x227a0f);
  m_core.ay0.u=uint16_t(threshold);
  m_core.ar.u=uint16_t(m_i[7]);
  alu_op_af(0x26e20f);
  m_ppc=m_pc+6;m_icount=0;
  instructions_+=iterations*7;
 }
 return true;
}
bool Adsp2104::enabled_irq_pending()const noexcept{
 return eligible_irq_mask()!=0;
}
unsigned Adsp2104::quiet_prefix_limit(unsigned maximum)const noexcept{
 if(trace||m_chip_type!=CHIP_TYPE_ADSP2104||m_pc>0x3fff||m_astat>0xff||enabled_irq_pending())return 0;
 unsigned limit=std::min(maximum,0x4000u-m_pc);
 // The core processes a DO endpoint before its opcode: a harmless NOP there
 // may still jump, change CNTR or pop stacks. Never include that instruction.
 if(m_loop>=m_pc)limit=std::min(limit,m_loop-m_pc);
 return limit;
}
bool Adsp2104::is_quiet_register_opcode(uint32_t opcode)noexcept{
 if(opcode&0xff000000u)return false;
 const unsigned high=opcode>>16;
 switch(high){
 case 0x00: // NOP
 case 0x05: case 0x06: case 0x07: // Saturation, DIVS, DIVQ.
 case 0x09: // Address arithmetic only; no memory access.
 case 0x0f: case 0x10: // Immediate shift / shift with a group0 move.
  return true;
 case 0x0d:{ // Internal move; group3 includes SPORT, IRQ and timer state.
  const unsigned source_group=(opcode>>8)&3,destination_group=(opcode>>10)&3;
  const unsigned source=opcode&15,destination=(opcode>>4)&15;
  return source_group<3&&destination_group<3&&
         (!source_group||source<12)&&(!destination_group||destination<12);
 }
 case 0x0e: // Conditional shift. Condition14 has counter-stack side effects.
  return (opcode&15)!=14;
 default:
  if(high>=0x20&&high<=0x27)return (opcode&15)!=14; // Conditional ALU/MAC.
  if((high>=0x28&&high<=0x33)||(high>=0x40&&high<=0x4f))return true;
  if(high>=0x34&&high<=0x3b)return (opcode&15)<12; // Valid group1/2 registers only.
  return false; // Memory, control flow, loops, flags/mode/stack and group3.
 }
}
bool Adsp2104::repeat_self_jump(uint32_t opcode,uint64_t iterations)noexcept{
 if(!can_repeat_self_jump(opcode))return false;
 if(iterations){
  m_ppc=m_pc;
  m_icount=-1;
  instructions_+=iterations;
 }
 return true;
}
Adsp2104::Plan Adsp2104::speculation_plan(uint32_t op,uint16_t& address)const noexcept{
 // Mirrors execute_run for exactly the next execute(1). An eligible IRQ would
 // redirect the fetch, so it is left to the scalar board path.
 if(trace||m_chip_type!=CHIP_TYPE_ADSP2104||m_pc>0x3fff||m_astat>0xff||(op&0xff000000u)||
    ((m_mstat^m_mstat_prev)&MSTAT_TIMER)||enabled_irq_pending())return Plan::Unsafe;
 const auto dag1=[&](uint32_t o){
  const uint32_t i=m_i[(o>>2)&3];
  return uint16_t(((m_mstat&MSTAT_REVERSE)?m_reverse_table[i&0x3fff]:i)&0x3fff);
 };
 const auto dag2=[&](uint32_t o){return uint16_t(m_i[4+((o>>2)&3)]&0x3fff);};
 // update_mstat raises the board timer callback only when this bit changes.
 const auto timer_same=[&](uint32_t mstat){return !((mstat^m_mstat_prev)&MSTAT_TIMER);};
 const auto popped_mstat=[&]{return uint32_t(m_stat_stack[m_stat_sp>0?m_stat_sp-1:0][0]);};
 // Group3 sources 8/10 are SPORT receive callbacks; 9,11..14 are invalid.
 const auto source_ok=[](unsigned group,unsigned reg){return group<3||reg<8||reg==15;};
 const auto peek=[&](unsigned group,unsigned reg,int32_t& value){
  switch(group){
  case 0:value=*m_read0_ptr[reg];return true;
  case 1:value=int32_t(*m_read1_ptr[reg]);return true;
  case 2:value=int32_t(*m_read2_ptr[reg]);return true;
  default:
   switch(reg){
   case 0:value=int32_t(m_astat);return true;
   case 1:value=int32_t(m_mstat);return true;
   case 2:value=int32_t(m_sstat);return true;
   case 3:value=m_imask;return true;
   case 4:value=m_icntl;return true;
   case 5:value=int32_t(m_cntr);return true;
   case 6:value=m_core.sb.s;return true;
   case 7:value=m_px;return true;
   default:return false;
   }
  }
 };
 // Group1/2 registers 12..15 and the unlisted group3 registers are invalid;
 // group3 9/11 transmit on a SPORT; MSTAT may toggle the board timer.
 const auto dest_ok=[&](unsigned group,unsigned reg,bool known,int32_t value){
  if(group==0)return true;
  if(group<3)return reg<12;
  switch(reg){
  case 0:case 3:case 4:case 5:case 6:case 7:case 12:case 13:case 15:return true;
  case 1:return known&&timer_same(uint32_t(value)&uint32_t(m_mstat_mask));
  default:return false;
  }
 };
 const unsigned high=(op>>16)&0xff;
 switch(high){
 case 0x00:case 0x03:case 0x05:case 0x06:case 0x07:case 0x08:case 0x09:case 0x0b:
 case 0x0e:case 0x0f:case 0x10:
 case 0x14:case 0x15:case 0x16:case 0x17:
 case 0x1c:case 0x1d:case 0x1e:case 0x1f:
  return Plan::Private;
 case 0x02:return (op&0x8000)?Plan::Unsafe:Plan::Private; // IDLE yields its slice
 case 0x04:return ((op&3)==3&&!timer_same(popped_mstat()))?Plan::Unsafe:Plan::Private;
 case 0x0a:return ((op&0x10)&&!timer_same(popped_mstat()))?Plan::Unsafe:Plan::Private;
 case 0x0c:
  return ((op&0x8000)&&bool(op&0x4000)!=bool(m_mstat_prev&MSTAT_TIMER))?Plan::Unsafe:Plan::Private;
 case 0x0d:{
  const unsigned source_group=(op>>8)&3,destination_group=(op>>10)&3;
  const unsigned source=op&15,destination=(op>>4)&15;
  if(!source_ok(source_group,source))return Plan::Unsafe;
  int32_t value=0;const bool known=peek(source_group,source,value);
  return dest_ok(destination_group,destination,known,value)?Plan::Private:Plan::Unsafe;
 }
 case 0x11:if(op&0x8000){address=dag2(op);return Plan::ProgramWrite;}return Plan::Private;
 case 0x12:address=dag1(op);return (op&0x8000)?Plan::DataWrite:Plan::DataRead;
 case 0x13:address=dag2(op);return (op&0x8000)?Plan::DataWrite:Plan::DataRead;
 case 0x18:case 0x19:case 0x1a:case 0x1b:
  // A taken jump to itself is the busy-loop yield (two reported cycles).
  return ((op>>4)&0x3fff)==m_pc?Plan::Unsafe:Plan::Private;
 default:break;
 }
 if(high<0x20)return Plan::Unsafe; // 0x01 and anything not listed above
 if(high<=0x33)return Plan::Private;
 if(high<=0x3b)return (op&15)<12?Plan::Private:Plan::Unsafe;
 if(high<=0x3f)return dest_ok(3,op&15,true,util::sext(op>>4,14))?Plan::Private:Plan::Unsafe;
 if(high<=0x57)return Plan::Private; // immediates and program reads
 if(high<=0x5f){address=dag2(op);return Plan::ProgramWrite;}
 if(high<=0x67){address=dag1(op);return Plan::DataRead;}
 if(high<=0x6f){address=dag1(op);return Plan::DataWrite;}
 if(high<=0x77){address=dag2(op);return Plan::DataRead;}
 if(high<=0x7f){address=dag2(op);return Plan::DataWrite;}
 if(high<=0x8f){
  address=uint16_t((op>>4)&0x3fff);
  return dest_ok((high>>2)&3,op&15,false,0)?Plan::DataRead:Plan::Unsafe;
 }
 if(high<=0x9f){
  address=uint16_t((op>>4)&0x3fff);
  return source_ok((high>>2)&3,op&15)?Plan::DataWrite:Plan::Unsafe;
 }
 if(high<=0xaf){address=dag1(op);return Plan::DataWrite;}
 if(high<=0xbf){address=dag2(op);return Plan::DataWrite;}
 address=dag1(op);return Plan::DataRead; // 0xc0..0xff: DAG1 data + DAG2 program read
}
Adsp2104::SpecStop Adsp2104::run_planned_translated(uint64_t budget,const SpecGate& gate,uint64_t& done,uint32_t& op,uint16_t& address){
 // Exactly run_planned below with speculation_plan's state conditions hoisted:
 // only KSlow instructions can change them (decode_entry), so they are
 // re-evaluated after each of those. Everything else in the plan depends on
 // the opcode and pc alone (cached per address) or on I registers and the
 // MSTAT bit-reverse mode (evaluated here, as the plan does).
 bool safe=planned_globals_safe();
 Decoded* const table=decoded_.get();
 while(done<budget){
  const uint32_t pc=m_pc;
  op=fetch_word(pc&0x3fff);
  address=0;
  if(!safe||pc>0x3fff)return SpecStop::Unsafe;
  Decoded& d=table[pc];
  if(d.op!=op)decode_entry(d,pc,op);
  if(const unsigned length=d.block){
   // A translated block starts here: it makes this loop's decisions for its
   // own instructions and stops in front of the first one it cannot admit.
   if(budget-done>=length){
    const uint64_t before=done;
    if(!block_at_[pc](*this,gate,budget,done))return SpecStop::Cycles;
    if(done!=before)continue;
   }
  }
  const uint8_t kind=d.kind;const FixedFn fn=d.fn;
  bool write=false;
  switch(kind){
  case KPrivate:goto run;
  case KUnsafe:address=d.address;return SpecStop::Unsafe;
  case KDag1Write:write=true;[[fallthrough]];
  case KDag1Read:{
   const uint32_t i=m_i[(op>>2)&3];
   address=uint16_t(((m_mstat&MSTAT_REVERSE)?m_reverse_table[i&0x3fff]:i)&0x3fff);
   break;
  }
  case KDag2Write:write=true;[[fallthrough]];
  case KDag2Read:address=uint16_t(m_i[4+((op>>2)&3)]&0x3fff);break;
  case KImmWrite:write=true;[[fallthrough]];
  case KImmRead:address=d.address;break;
  case KProgramWrite:
   address=uint16_t(m_i[4+((op>>2)&3)]&0x3fff);
   if(address<gate.program_guard)return SpecStop::Unsafe;
   goto run;
  default:{ // KSlow: the full plan, then the same admission as run_planned.
   const Plan plan=speculation_plan(op,address);
   if(plan==Plan::Unsafe)return SpecStop::Unsafe;
   if(plan==Plan::DataRead&&address==gate.poll_address)return SpecStop::Poll;
   if(plan==Plan::ProgramWrite){
    if(address<gate.program_guard)return SpecStop::Unsafe;
   }else if(plan!=Plan::Private){
    const bool w=plan==Plan::DataWrite;
    if(!(w?gate.fast_write:gate.fast_read)[address&0x3fff]&&!gate.slow_private(gate.context,address,w))
     return SpecStop::Data;
   }
   m_icount=1;m_ppc=m_pc;
   if(fn)fn(*this);else execute_op(op);
   if(m_icount!=0)return SpecStop::Cycles;
   ++done;
   safe=planned_globals_safe();
   continue;
  }
  }
  if(!write&&address==gate.poll_address)return SpecStop::Poll;
  if(!(write?gate.fast_write:gate.fast_read)[address&0x3fff]&&!gate.slow_private(gate.context,address,write))
   return SpecStop::Data;
 run:
  // execute_planned(op), with the cached compiled handler when there is one.
  m_icount=1;m_ppc=m_pc;
  if(fn)fn(*this);else execute_op(op);
  if(m_icount!=0)return SpecStop::Cycles;
  ++done;
 }
 return SpecStop::Budget;
}
Adsp2104::SpecStop Adsp2104::run_planned(uint64_t budget,const SpecGate& gate,uint64_t& done,uint32_t& op,uint16_t& address){
 if(decoded_)return run_planned_translated(budget,gate,done,op,address);
 // Same order of checks as the board's former per-instruction loop.
 while(done<budget){
  op=fetch_word(m_pc&0x3fff);
  address=0;
  const Plan plan=speculation_plan(op,address);
  if(plan==Plan::Unsafe)return SpecStop::Unsafe;
  if(plan==Plan::DataRead&&address==gate.poll_address)return SpecStop::Poll;
  if(plan==Plan::ProgramWrite){
   if(address<gate.program_guard)return SpecStop::Unsafe;
  }else if(plan!=Plan::Private){
   const bool write=plan==Plan::DataWrite;
   if(!(write?gate.fast_write:gate.fast_read)[address&0x3fff]&&!gate.slow_private(gate.context,address,write))
    return SpecStop::Data;
  }
  if(execute_planned(op)!=1)return SpecStop::Cycles;
  ++done;
 }
 return SpecStop::Budget;
}
Adsp2104::SpecStop Adsp2104::peek_planned(const SpecGate& gate,uint32_t& op,uint16_t& address){
 // The admission of run_planned's first iteration (the translated loop makes
 // the same decisions from its cached classes), with nothing executed.
 op=fetch_word(m_pc&0x3fff);
 address=0;
 const Plan plan=speculation_plan(op,address);
 if(plan==Plan::Unsafe)return SpecStop::Unsafe;
 if(plan==Plan::DataRead&&address==gate.poll_address)return SpecStop::Poll;
 if(plan==Plan::ProgramWrite){
  if(address<gate.program_guard)return SpecStop::Unsafe;
 }else if(plan!=Plan::Private){
  const bool write=plan==Plan::DataWrite;
  if(!(write?gate.fast_write:gate.fast_read)[address&0x3fff]&&!gate.slow_private(gate.context,address,write))
   return SpecStop::Data;
 }
 return SpecStop::Budget;
}
void Adsp2104::save(Snapshot& snapshot)const{
 const auto* first=reinterpret_cast<const unsigned char*>(&m_chip_type);
 const auto* last=reinterpret_cast<const unsigned char*>(&m_read0_ptr);
 const size_t length=size_t(last-first);
 if(last<first||length>sizeof(snapshot.core)||sizeof(m_alt)>sizeof(snapshot.alt))
  throw std::logic_error("ADSP snapshot buffer does not cover the register state");
 std::memcpy(snapshot.core,first,length);
 std::memcpy(snapshot.alt,&m_alt,sizeof(m_alt));
 snapshot.instructions=instructions_;
}
void Adsp2104::restore(const Snapshot& snapshot){
 auto* first=reinterpret_cast<unsigned char*>(&m_chip_type);
 const auto* last=reinterpret_cast<const unsigned char*>(&m_read0_ptr);
 // A snapshot can come from a checkpoint file or a network peer. The stack pointers index fixed arrays and ASTAT
 // indexes the condition table, so reject values no running core holds (each pointer is 0..depth inclusive, ASTAT
 // and every saved ASTAT fit in 8 bits) before anything is overwritten.
 const auto field=[&](const void* member,void* out,size_t bytes){
  std::memcpy(out,snapshot.core+(static_cast<const unsigned char*>(member)-first),bytes);};
 int32_t pc_sp,cntr_sp,stat_sp,loop_sp;uint32_t astat;uint16_t stat_stack[STAT_STACK_DEPTH][3];
 field(&m_pc_sp,&pc_sp,sizeof(pc_sp));field(&m_cntr_sp,&cntr_sp,sizeof(cntr_sp));
 field(&m_stat_sp,&stat_sp,sizeof(stat_sp));field(&m_loop_sp,&loop_sp,sizeof(loop_sp));
 field(&m_astat,&astat,sizeof(astat));field(&m_stat_stack,&stat_stack,sizeof(stat_stack));
 bool valid=pc_sp>=0&&pc_sp<=PC_STACK_DEPTH&&cntr_sp>=0&&cntr_sp<=CNTR_STACK_DEPTH&&
  stat_sp>=0&&stat_sp<=STAT_STACK_DEPTH&&loop_sp>=0&&loop_sp<=LOOP_STACK_DEPTH&&astat<=0xff;
 for(const auto& entry:stat_stack)valid=valid&&entry[2]<=0xff;
 if(!valid)throw std::runtime_error("invalid ADSP snapshot");
 std::memcpy(first,snapshot.core,size_t(last-first));
 std::memcpy(&m_alt,snapshot.alt,sizeof(m_alt));
 instructions_=snapshot.instructions;
 irq_eligibility_valid_=false;
}
void Adsp2104::eat_cycles(unsigned cycles)noexcept{
 if(m_icount>0)m_icount=cycles>unsigned(m_icount)?0:m_icount-int(cycles);
}
void Adsp2104::set_irq(unsigned line,bool asserted){
 if(line>=10)throw std::out_of_range("ADSP IRQ line");
 if(asserted&&!m_irq_state[line])m_irq_latch[line]=1;
 m_irq_state[line]=asserted;
 irq_eligibility_valid_=false;
}
size_t Adsp2104::load_boot_data(const uint8_t* source,size_t bytes,uint32_t* target,size_t capacity){
 if(!source||bytes<4||!target)throw std::invalid_argument("invalid ADSP boot buffer");
 const size_t words=(size_t(source[3])+1)*8;
 if(words>capacity||words>bytes/4)throw std::out_of_range("ADSP boot page exceeds source or internal program RAM");
 for(size_t n=0;n<words;++n)target[n]=(uint32_t(source[n*4])<<16)|(uint32_t(source[n*4+1])<<8)|source[n*4+2];
 return words;
}
uint32_t Adsp2104::ibase(unsigned n)const{if(n>=8)throw std::out_of_range("ADSP I base");return m_base[n];}
uint32_t Adsp2104::ireg(unsigned n)const{if(n>=8)throw std::out_of_range("ADSP I register");return m_i[n];}
int32_t Adsp2104::mreg(unsigned n)const{if(n>=8)throw std::out_of_range("ADSP M register");return m_m[n];}
uint32_t Adsp2104::lreg(unsigned n)const{if(n>=8)throw std::out_of_range("ADSP L register");return m_l[n];}
void Adsp2104::set_ireg(unsigned n,uint32_t value){if(n>=8)throw std::out_of_range("ADSP I register");if(n<4)write_reg1(n,value);else write_reg2(n-4,value);}
void Adsp2104::logerror(const char* format,...){
 char text[256];va_list args;va_start(args,format);vsnprintf(text,sizeof(text),format,args);va_end(args);
 throw std::runtime_error(text);
}
std::map<std::string,uint32_t> Adsp2104::state()const{
 std::map<std::string,uint32_t> values;
 values["PC"]=uint32_t(m_pc);
 values["AX0"]=uint32_t(m_core.ax0.u);
 values["AX1"]=uint32_t(m_core.ax1.u);
 values["AY0"]=uint32_t(m_core.ay0.u);
 values["AY1"]=uint32_t(m_core.ay1.u);
 values["AR"]=uint32_t(m_core.ar.u);
 values["AF"]=uint32_t(m_core.af.u);
 values["MX0"]=uint32_t(m_core.mx0.u);
 values["MX1"]=uint32_t(m_core.mx1.u);
 values["MY0"]=uint32_t(m_core.my0.u);
 values["MY1"]=uint32_t(m_core.my1.u);
 values["MR0"]=uint32_t(m_core.mr.mrx.mr0.u);
 values["MR1"]=uint32_t(m_core.mr.mrx.mr1.u);
 values["MR2"]=uint32_t(m_core.mr.mrx.mr2.u)&0xff;
 values["MF"]=uint32_t(m_core.mf.u);
 values["SI"]=uint32_t(m_core.si.u);
 values["SE"]=uint32_t(m_core.se.u)&0xff;
 values["SB"]=uint32_t(m_core.sb.u)&0x1f;
 values["SR0"]=uint32_t(m_core.sr.srx.sr0.u);
 values["SR1"]=uint32_t(m_core.sr.srx.sr1.u);
 values["AX0_SEC"]=uint32_t(m_alt.ax0.u);
 values["AX1_SEC"]=uint32_t(m_alt.ax1.u);
 values["AY0_SEC"]=uint32_t(m_alt.ay0.u);
 values["AY1_SEC"]=uint32_t(m_alt.ay1.u);
 values["AR_SEC"]=uint32_t(m_alt.ar.u);
 values["AF_SEC"]=uint32_t(m_alt.af.u);
 values["MX0_SEC"]=uint32_t(m_alt.mx0.u);
 values["MX1_SEC"]=uint32_t(m_alt.mx1.u);
 values["MY0_SEC"]=uint32_t(m_alt.my0.u);
 values["MY1_SEC"]=uint32_t(m_alt.my1.u);
 values["MR0_SEC"]=uint32_t(m_alt.mr.mrx.mr0.u);
 values["MR1_SEC"]=uint32_t(m_alt.mr.mrx.mr1.u);
 values["MR2_SEC"]=uint32_t(m_alt.mr.mrx.mr2.u)&0xff;
 values["MF_SEC"]=uint32_t(m_alt.mf.u);
 values["SI_SEC"]=uint32_t(m_alt.si.u);
 values["SE_SEC"]=uint32_t(m_alt.se.u)&0xff;
 values["SB_SEC"]=uint32_t(m_alt.sb.u)&0x1f;
 values["SR0_SEC"]=uint32_t(m_alt.sr.srx.sr0.u);
 values["SR1_SEC"]=uint32_t(m_alt.sr.srx.sr1.u);
 values["PX"]=uint32_t(m_px);
 values["CNTR"]=uint32_t(m_cntr)&0x3fff;
 values["ASTAT"]=uint32_t(m_astat);
 values["SSTAT"]=uint32_t(m_sstat);
 values["MSTAT"]=uint32_t(m_mstat);
 values["PCSP"]=uint32_t(m_pc_sp);
 values["CNTRSP"]=uint32_t(m_cntr_sp);
 values["STATSP"]=uint32_t(m_stat_sp);
 values["LOOPSP"]=uint32_t(m_loop_sp);
 values["IMASK"]=uint32_t(m_imask);
 values["ICNTL"]=uint32_t(m_icntl);
 values["FLAGIN"]=uint32_t(m_flagin);
 values["FLAGOUT"]=uint32_t(m_flagout);
 values["FL0"]=uint32_t(m_fl0);
 values["FL1"]=uint32_t(m_fl1);
 values["FL2"]=uint32_t(m_fl2);
 values["PMOVLAY"]=uint32_t(m_pmovlay);
 values["DMOVLAY"]=uint32_t(m_dmovlay);
 for(unsigned n=0;n<8;++n){values["I"+std::to_string(n)]=m_i[n];values["M"+std::to_string(n)]=uint32_t(m_m[n])&0x3fff;values["L"+std::to_string(n)]=m_l[n];}
 for(unsigned n=0;n<4;++n)values["IRQ"+std::to_string(n)]=m_irq_state[n];
 return values;
}

} // namespace gdl
#undef LSB_FIRST
