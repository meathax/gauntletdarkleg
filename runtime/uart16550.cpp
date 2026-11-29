// SPDX-License-Identifier: BSD-3-Clause
// Register/FIFO and serial shift semantics adapted from pinned MAME0.289:
// ins8250.cpp (smf, Carl), diserial.cpp (Carl, Miodrag Milanovic).
// See docs/uart16550.md and THIRD_PARTY_NOTICES.md for scope and source pins.
#include "uart16550.h"
#include <algorithm>
#include <bit>
#include <cassert>
#include <iterator>
#include <charconv>
#include <sstream>
#include <set>
#define LOG(...) do {} while(0)
#define LOGMASKED(...) do {} while(0)
namespace gdl {
using u8=uint8_t;using u16=uint16_t;using u32=uint32_t;
template<class T> static constexpr auto BIT(T x,unsigned n){return (x>>n)&1;}
static constexpr uint64_t second=1000000000000000000ull;
#define COM_INT_PENDING_RECEIVED_DATA_AVAILABLE 0x0001
#define COM_INT_PENDING_TRANSMITTER_HOLDING_REGISTER_EMPTY 0x0002
#define COM_INT_PENDING_RECEIVER_LINE_STATUS 0x0004
#define COM_INT_PENDING_MODEM_STATUS_REGISTER 0x0008
#define COM_INT_PENDING_CHAR_TIMEOUT 0x0011
static constexpr u8 INS8250_LSR_TSRE=0x40,INS8250_LSR_THRE=0x20,INS8250_LSR_BI=0x10,INS8250_LSR_FE=8,INS8250_LSR_PE=4,INS8250_LSR_OE=2,INS8250_LSR_DR=1;
static constexpr u8 INS8250_MCR_DTR=1,INS8250_MCR_RTS=2,INS8250_MCR_OUT1=4,INS8250_MCR_OUT2=8,INS8250_MCR_LOOPBACK=0x10;
static constexpr u8 INS8250_LCR_BITCOUNT_MASK=3,INS8250_LCR_2STOP_BITS=4,INS8250_LCR_BREAK=0x40,INS8250_LCR_DLAB=0x80;
const Uart16550::Duration Uart16550::Duration::never{};
Uart16550::Duration Uart16550::Duration::from_hz(uint64_t frequency){return frequency?Duration{second/frequency}:never;}

Uart16550::Uart16550(uint32_t clock_hz,uint64_t bus_hz):clock_hz_(clock_hz),bus_hz_(bus_hz),bus_tick_(bus_hz?second/bus_hz:0){
    if(!clock_hz||!bus_hz||second%bus_hz)throw std::invalid_argument("UART requires nonzero clocks and an integral attosecond bus tick");
    m_out_int_cb=[this](int level){irq_level_=bool(level);};
    m_out_tx_cb=m_out_dtr_cb=m_out_rts_cb=m_out_out1_cb=m_out_out2_cb=[](int){};
    reset();rx_w(1);
}
void Uart16550::set_timer(){
    if(!m_regs.dl)throw std::runtime_error("UART received a timed frame with a disabled baud clock");
    // Preserve the pinned source's integer timeout frequency expression.
    const uint64_t hz=(uint64_t(clock())*4*8)/(uint64_t(m_regs.dl)*16);
    m_timeout->adjust(Duration::from_hz(hz));
}
void Uart16550::tra_edge(){
    if(!is_transmit_register_empty()){
        if(!m_tra_bit_count)throw std::runtime_error("UART transmission has no programmed data frame");
        tra_callback();
        if(is_transmit_register_empty()){
            if(tx_byte_ && !(m_regs.lcr&INS8250_LCR_BREAK))tx_byte_(active_tx_byte_);
            tra_complete();
        }
    }
    if(is_transmit_register_empty()&&!m_tra_rate.is_never())m_tra_clock->adjust(Duration::never);
}
uint64_t Uart16550::quiet_bus_ticks()const noexcept{
    const uint64_t next=std::min({tx_timer_.remaining.value,rx_timer_.remaining.value,timeout_timer_.remaining.value});
    return next==UINT64_MAX?UINT64_MAX:(next?(next-1)/bus_tick_:0);
}
void Uart16550::advance(uint64_t ticks){
    if(!clock_running())return;
    const uint64_t maximum=UINT64_MAX/bus_tick_;
    while(ticks){const uint64_t part=std::min(ticks,maximum);advance_attoseconds(part*bus_tick_);ticks-=part;}
}
void Uart16550::advance_attoseconds(uint64_t elapsed){
    auto subtract=[](Timer& t,uint64_t delta){if(!t.remaining.is_never())t.remaining.value-=delta;};
    for(;;){
        const uint64_t deadline=std::min({tx_timer_.remaining.value,rx_timer_.remaining.value,timeout_timer_.remaining.value});
        const uint64_t delta=std::min(elapsed,deadline);
        subtract(tx_timer_,delta);subtract(rx_timer_,delta);subtract(timeout_timer_,delta);elapsed-=delta;
        if(deadline==UINT64_MAX||delta<deadline)return;
        // Serial timers retain their edge polarity across restarts. Their
        // callbacks can cancel or re-arm the already advanced periodic timer.
        if(tx_timer_.remaining.value==0){tx_timer_.remaining=tx_timer_.period;tx_clock_w(!m_tra_clock_state);}
        if(rx_timer_.remaining.value==0){rx_timer_.remaining=rx_timer_.period;rx_clock_w(!m_rcv_clock_state);}
        if(timeout_timer_.remaining.value==0){timeout_timer_.remaining=Duration::never;trigger_int(COM_INT_PENDING_CHAR_TIMEOUT);}
        if(!elapsed)return;
    }
}
void Uart16550::update_interrupt()
{
	int state;

	/* if any bits are set and are enabled */
	if (((m_int_pending & m_regs.ier) & 0x0f) != 0)
	{
		/* trigger next highest priority int */

		/* set int */
		state = 1;
		m_regs.iir &= ~(0x08|0x04|0x02);

		/* highest to lowest */
		if (m_regs.ier & m_int_pending & COM_INT_PENDING_RECEIVER_LINE_STATUS)
			m_regs.iir |=0x04|0x02;
		else if (m_regs.ier & m_int_pending & COM_INT_PENDING_RECEIVED_DATA_AVAILABLE)
		{
			m_regs.iir |=0x04;
			if ((m_int_pending & COM_INT_PENDING_CHAR_TIMEOUT) == 0x11)
				m_regs.iir |= 0x08;
		}
		else if (m_regs.ier & m_int_pending & COM_INT_PENDING_TRANSMITTER_HOLDING_REGISTER_EMPTY)
			m_regs.iir |=0x02;

		/* int pending */
		m_regs.iir &= ~0x01;
	}
	else
	{
		/* clear int */
		state = 0;

		/* no ints pending */
		m_regs.iir |= 0x01;
		/* priority level */
		m_regs.iir &= ~(0x08|0x04|0x02);
	}

	/* set or clear the int */
	m_out_int_cb(state);
}

void Uart16550::trigger_int(int flag)
{
	m_int_pending |= flag;
	update_interrupt();
}

void Uart16550::clear_int(int flag)
{
	m_int_pending &= ~flag;
	update_interrupt();
}

void Uart16550::update_baud_rate()
{
	LOG("%.1f baud selected (divisor = %d)\n", double(clock()) / (m_regs.dl * 16), m_regs.dl);
	set_rate(clock(), m_regs.dl * 16);

	// FIXME: Baud rate generator should not affect transmitter or receiver, but device_serial_interface resets them regardless.
	// If the transmitter is still running at this time and we don't flush it, the shift register will never be emptied!
	if (!(m_regs.lsr & INS8250_LSR_TSRE))
		tra_complete();
}

void Uart16550::write(offs_t offset, u8 data)
{
	int tmp;

	switch (offset)
	{
		case 0:
			if (m_regs.lcr & INS8250_LCR_DLAB)
			{
				m_regs.dl = (m_regs.dl & 0xff00) | data;
				update_baud_rate();
			}
			else
			{
				m_regs.thr = data;
				m_regs.lsr &= ~INS8250_LSR_THRE;
				if((m_device_type >= dev_type::NS16550) && (m_regs.fcr & 1))
					push_tx(data);
				clear_int(COM_INT_PENDING_TRANSMITTER_HOLDING_REGISTER_EMPTY);
				if(m_regs.lsr & INS8250_LSR_TSRE)
					tra_complete();
			}
			break;
		case 1:
			if (m_regs.lcr & INS8250_LCR_DLAB)
			{
				m_regs.dl = (m_regs.dl & 0xff) | (data << 8);
				update_baud_rate();
			}
			else
			{
				if ((m_regs.lsr & INS8250_LSR_THRE) && (data & COM_INT_PENDING_TRANSMITTER_HOLDING_REGISTER_EMPTY))
					trigger_int(COM_INT_PENDING_TRANSMITTER_HOLDING_REGISTER_EMPTY);
				m_regs.ier = data;
				update_interrupt();
			}
			break;
		case 2:
			set_fcr(data);
			break;
		case 3:
			{
			bool break_state_changed = bool((m_regs.lcr ^ data) & INS8250_LCR_BREAK);
			bool data_frame_changed = bool((m_regs.lcr ^ data) & 0x3f);

			m_regs.lcr = data;

			int data_bit_count = (m_regs.lcr & INS8250_LCR_BITCOUNT_MASK) + 5;
			parity_t parity;
			stop_bits_t stop_bits;

			switch ((m_regs.lcr>>3) & 7)
			{
			case 1:
				parity = PARITY_ODD;
				break;

			case 3:
				parity = PARITY_EVEN;
				break;

			case 5:
				parity = PARITY_MARK;
				break;

			case 7:
				parity = PARITY_SPACE;
				break;

			default:
				parity = PARITY_NONE;
				break;
			}

			if (!(m_regs.lcr & INS8250_LCR_2STOP_BITS))
				stop_bits = STOP_BITS_1;
			else if (data_bit_count == 5)
				stop_bits = STOP_BITS_1_5;
			else
				stop_bits = STOP_BITS_2;

			if (break_state_changed)
			{
				int new_out_val = (m_regs.lcr & INS8250_LCR_BREAK) ? 0 : m_txd;

				if (m_regs.mcr & INS8250_MCR_LOOPBACK)
				{
					serial_rx_w(new_out_val);
				}
				else
				{
					m_out_tx_cb(new_out_val);
				}
			}
			if (data_frame_changed)
			{
				set_data_frame(1, data_bit_count, parity, stop_bits);
			}
			}
			break;
		case 4:
			if ( ( m_regs.mcr & 0x1f ) != ( data & 0x1f ) )
			{
				m_regs.mcr = data & 0x1f;

				update_msr();

				if (m_regs.mcr & INS8250_MCR_LOOPBACK)
				{
					m_out_tx_cb(1);
					if ((m_regs.lcr & INS8250_LCR_BREAK) == 0)
					{
						serial_rx_w(m_txd);
					}
					m_out_dtr_cb(1);
					m_out_rts_cb(1);
					m_out_out1_cb(1);
					m_out_out2_cb(1);
				}
				else
				{
					if ((m_regs.lcr & INS8250_LCR_BREAK) == 0)
					{
						m_out_tx_cb(m_txd);
					}
					serial_rx_w(m_rxd);
					m_out_dtr_cb((m_regs.mcr & INS8250_MCR_DTR) ? 0 : 1);
					m_out_rts_cb((m_regs.mcr & INS8250_MCR_RTS) ? 0 : 1);
					m_out_out1_cb((m_regs.mcr & INS8250_MCR_OUT1) ? 0 : 1);
					m_out_out2_cb((m_regs.mcr & INS8250_MCR_OUT2) ? 0 : 1);
				}
			}
			break;
		case 5:
			/*
			  This register can be written, but if you write a 1 bit into any of
			  bits 5 - 0, you could cause an interrupt if the appropriate IER bit
			  is set.
			*/
			m_regs.lsr = (m_regs.lsr & (INS8250_LSR_TSRE|INS8250_LSR_THRE)) | (data & ~(INS8250_LSR_TSRE|INS8250_LSR_THRE));

			tmp = 0;
			tmp |= ( m_regs.lsr & INS8250_LSR_DR ) ? COM_INT_PENDING_RECEIVED_DATA_AVAILABLE : 0;
			tmp |= ( m_regs.lsr & 0x1e ) ? COM_INT_PENDING_RECEIVER_LINE_STATUS : 0;
			tmp |= ( m_regs.lsr & INS8250_LSR_THRE ) ? COM_INT_PENDING_TRANSMITTER_HOLDING_REGISTER_EMPTY : 0;
			trigger_int(tmp);

			break;
		case 6:
			/*
			  This register can be written, but if you write a 1 bit into any of
			  bits 3 - 0, you could cause an interrupt if the appropriate IER bit
			  is set.
			  Bits 7 - 4 are read-only.
			 */
			m_regs.msr = (m_regs.msr & 0xf0) | (data & 0x0f);

			if (m_regs.msr & 0x0f)
				trigger_int(COM_INT_PENDING_MODEM_STATUS_REGISTER);
			else
				clear_int(COM_INT_PENDING_MODEM_STATUS_REGISTER);
			break;
		case 7:
			if (m_device_type >= dev_type::INS8250A)
			{
				m_regs.scr = data;
			}
			break;
	}
}

u8 Uart16550::read(offs_t offset, bool side_effects)
{
	int data = 0x0ff;

	switch (offset)
	{
		case 0:
			if (m_regs.lcr & INS8250_LCR_DLAB)
				data = (m_regs.dl & 0xff);
			else
			{
				if (side_effects)
				{
					if ((m_device_type >= dev_type::NS16550) && (m_regs.fcr & 1))
						m_regs.rbr = pop_rx();
					else
					{
						clear_int(COM_INT_PENDING_RECEIVED_DATA_AVAILABLE);
						if (m_regs.lsr & INS8250_LSR_DR)
							m_regs.lsr &= ~INS8250_LSR_DR;
					}
				}
				data = m_regs.rbr;
			}
			break;
		case 1:
			if (m_regs.lcr & INS8250_LCR_DLAB)
				data = (m_regs.dl >> 8);
			else
				data = m_regs.ier & 0x0f;
			break;
		case 2:
			data = m_regs.iir;
			/* The documentation says that reading this register will
			clear the int if this is the source of the int */
			if (side_effects)
			{
				if ((m_regs.iir & 0x0f) == 0x02)
					clear_int(COM_INT_PENDING_TRANSMITTER_HOLDING_REGISTER_EMPTY);
			}
			break;
		case 3:
			data = m_regs.lcr;
			break;
		case 4:
			data = m_regs.mcr;
			break;
		case 5:
			data = m_regs.lsr;
			if (side_effects && (m_regs.lsr & (INS8250_LSR_BI | INS8250_LSR_FE | INS8250_LSR_PE | INS8250_LSR_OE)) != 0)
			{
				m_regs.lsr &= 0xe1; /* clear FE, PE and OE and BREAK bits */

				/* reading line status register clears int */
				clear_int(COM_INT_PENDING_RECEIVER_LINE_STATUS);
			}
			break;
		case 6:
			data = m_regs.msr;
			if (side_effects)
			{
				m_regs.msr &= 0xf0; /* reset delta values */

				/* reading msr clears int */
				clear_int(COM_INT_PENDING_MODEM_STATUS_REGISTER);
			}
			break;
		case 7:
			if (m_device_type >= dev_type::INS8250A)
			{
				data = m_regs.scr;
			}
			break;
	}
	return data;
}

void Uart16550::rcv_complete()
{
	if(!(m_regs.fcr & 1))
		return unbuffered_rcv_complete();

	receive_register_extract();

	if(m_rnum == 16)
	{
		m_regs.lsr |= INS8250_LSR_OE; //overrun
		trigger_int(COM_INT_PENDING_RECEIVER_LINE_STATUS);
		return;
	}

	u8 errors = 0;
	if (is_receive_framing_error())
		errors |= INS8250_LSR_FE;
	if (is_receive_parity_error())
		errors |= INS8250_LSR_PE;
	if (m_rnum == 0 && errors != 0)
	{
		m_regs.lsr |= errors;
		trigger_int(COM_INT_PENDING_RECEIVER_LINE_STATUS);
	}

	m_regs.lsr |= INS8250_LSR_DR;
	m_rfifo[m_rhead] = get_received_char();
	m_efifo[m_rhead] = errors;
	++m_rhead &= 0x0f;
	m_rnum++;
	if(m_rnum >= m_rintlvl)
		trigger_int(COM_INT_PENDING_RECEIVED_DATA_AVAILABLE);
	set_timer();
}

void Uart16550::tra_complete()
{
	if(!(m_regs.fcr & 1))
		return unbuffered_tra_complete();

	if(m_ttail != m_thead)
	{
		transmit_register_setup(m_tfifo[m_ttail]);
		++m_ttail &= 0x0f;
		m_regs.lsr &= ~INS8250_LSR_TSRE;
		if(m_ttail == m_thead)
		{
			m_regs.lsr |= INS8250_LSR_THRE;
			trigger_int(COM_INT_PENDING_TRANSMITTER_HOLDING_REGISTER_EMPTY);
		}
	}
	else
		m_regs.lsr |= 0x40;
}

void Uart16550::unbuffered_rcv_complete()
{
	// According to datasheet (and HP82939 self-test) the received character is always
	// extracted and stored in RBR even in case of overrun
	receive_register_extract();
	if(m_regs.lsr & INS8250_LSR_DR)
	{
		m_regs.lsr |= INS8250_LSR_OE; //overrun
	}
	m_regs.lsr |= INS8250_LSR_DR;

	if (is_receive_framing_error())
		m_regs.lsr |= INS8250_LSR_FE;
	if (is_receive_parity_error())
		m_regs.lsr |= INS8250_LSR_PE;
	if ((m_regs.lsr & (INS8250_LSR_BI | INS8250_LSR_PE | INS8250_LSR_FE | INS8250_LSR_OE)) != 0)
		trigger_int(COM_INT_PENDING_RECEIVER_LINE_STATUS);

	m_regs.rbr = get_received_char();
	trigger_int(COM_INT_PENDING_RECEIVED_DATA_AVAILABLE);
}

void Uart16550::unbuffered_tra_complete()
{
	if(!(m_regs.lsr & INS8250_LSR_THRE))
	{
		transmit_register_setup(m_regs.thr);
		m_regs.lsr &= ~INS8250_LSR_TSRE;
		m_regs.lsr |= INS8250_LSR_THRE;
		trigger_int(COM_INT_PENDING_TRANSMITTER_HOLDING_REGISTER_EMPTY);
	}
	else
		m_regs.lsr |= INS8250_LSR_TSRE;
}

void Uart16550::tra_callback()
{
	m_txd = transmit_register_get_data_bit();

	if (m_regs.lcr & INS8250_LCR_BREAK)
	{
		// in break mode, don't change transmitted bit
		return;
	}

	if (m_regs.mcr & INS8250_MCR_LOOPBACK)
	{
		serial_rx_w(m_txd);
	}
	else
	{
		m_out_tx_cb(m_txd);
	}
}

void Uart16550::update_msr()
{
	u8 data;
	int change;

	if (m_regs.mcr & INS8250_MCR_LOOPBACK)
	{
		data = (((m_regs.mcr & (INS8250_MCR_OUT1|INS8250_MCR_OUT2)) << 4) |
			((m_regs.mcr & INS8250_MCR_DTR) << 5) | ((m_regs.mcr & INS8250_MCR_RTS) << 3));
		change = (m_regs.msr ^ data) >> 4;
		if(!(m_regs.msr & 0x40) && (data & 0x40))
			change &= ~4;
	}
	else
	{
		data = (!m_dcd << 7) | (!m_ri << 6) | (!m_dsr << 5) | (!m_cts << 4);
		change = (m_regs.msr ^ data) >> 4;
	}

	m_regs.msr = data | change;

	if(change)
		trigger_int(COM_INT_PENDING_MODEM_STATUS_REGISTER);
}

void Uart16550::dcd_w(int state)
{
	m_dcd = state;
	update_msr();
}

void Uart16550::dsr_w(int state)
{
	m_dsr = state;
	update_msr();
}

void Uart16550::ri_w(int state)
{
	m_ri = state;
	update_msr();
}

void Uart16550::cts_w(int state)
{
	m_cts = state;
	update_msr();
}

void Uart16550::rx_w(int state)
{
	m_rxd = state;

	if (!(m_regs.mcr & INS8250_MCR_LOOPBACK))
		serial_rx_w(m_rxd);
}

void Uart16550::base_reset()
{
	m_regs.ier = 0;
	m_regs.iir = 1;
	m_regs.lcr = 0;
	m_regs.mcr = 0;
	m_regs.lsr = INS8250_LSR_THRE | INS8250_LSR_TSRE;
	update_msr();
	m_regs.msr &= 0xf0;
	m_int_pending = 0;
	update_interrupt();
	receive_register_reset();
	transmit_register_reset();
	m_txd = 1;
	m_out_tx_cb(1);
	m_out_rts_cb(1);
	m_out_dtr_cb(1);
	m_out_out1_cb(1);
	m_out_out2_cb(1);
}

void Uart16550::reset()
{
	std::fill(std::begin(m_rfifo), std::end(m_rfifo), 0);
	std::fill(std::begin(m_efifo), std::end(m_efifo), 0);
	std::fill(std::begin(m_tfifo), std::end(m_tfifo), 0);
	m_rhead = m_rtail = m_rnum = 0;
	m_thead = m_ttail = 0;
	m_timeout->adjust(attotime::never);
	base_reset();
}

void Uart16550::push_tx(u8 data)
{
	m_tfifo[m_thead] = data;
	++m_thead &= 0x0f;
}

u8 Uart16550::pop_rx()
{
	u8 data = m_rfifo[m_rtail];
	clear_int(COM_INT_PENDING_CHAR_TIMEOUT & ~1); // don't clear bit 1 yet

	if(m_rnum)
	{
		++m_rtail &= 0x0f;
		m_rnum--;
		if (m_rnum > 0 && m_efifo[m_rtail] != 0)
		{
			m_regs.lsr |= m_efifo[m_rtail];
			trigger_int(COM_INT_PENDING_RECEIVER_LINE_STATUS);
		}
	}
	else
		data = 0;

	if(m_rnum < m_rintlvl)
		clear_int(COM_INT_PENDING_RECEIVED_DATA_AVAILABLE);

	if(m_rnum)
		set_timer();
	else
	{
		m_timeout->adjust(attotime::never);
		m_regs.lsr &= ~INS8250_LSR_DR;
	}

	return data;
}

void Uart16550::set_fcr(u8 data)
{
	const int bytes_per_int[] = {1, 4, 8, 14};
	if(!(data & 1))
	{
		m_regs.fcr = 0;
		m_regs.iir &= ~0xc8;
		return;
	}
	if(!(m_regs.fcr & 1) && (data & 1))
		data |= 0x06;
	if(data & 2)
	{
		std::fill(std::begin(m_rfifo), std::end(m_rfifo), 0);
		std::fill(std::begin(m_efifo), std::end(m_efifo), 0);
		m_rhead = m_rtail = m_rnum = 0;
		clear_int(COM_INT_PENDING_CHAR_TIMEOUT | COM_INT_PENDING_RECEIVED_DATA_AVAILABLE);
		m_timeout->adjust(attotime::never);
	}
	if(data & 4)
	{
		std::fill(std::begin(m_tfifo), std::end(m_tfifo), 0);
		m_thead = m_ttail = 0;
		m_regs.lsr |= INS8250_LSR_THRE;
		trigger_int(COM_INT_PENDING_TRANSMITTER_HOLDING_REGISTER_EMPTY);
	}
	m_rintlvl = bytes_per_int[(data>>6)&3];
	m_regs.iir |= 0xc0;
	m_regs.fcr = data & 0xc9;
}

void Uart16550::set_rcv_rate(const attotime &rate)
{
	m_rcv_rate = rate / 2;
	receive_register_reset();
	m_rcv_clock->adjust(attotime::never);
}

void Uart16550::set_tra_rate(const attotime &rate)
{
	m_tra_rate = rate / 2;
	transmit_register_reset();
	m_tra_clock->adjust(attotime::never);
}

void Uart16550::rcv_edge()
{
	rcv_callback();
	if (is_receive_register_full())
	{
		m_rcv_clock->adjust(attotime::never);
		rcv_complete();
	}
}

void Uart16550::tx_clock_w(int state)
{
	if (state != m_tra_clock_state)
	{
		m_tra_clock_state = state;
		if (m_tra_clock_state)
			tra_edge();
	}
}

void Uart16550::rx_clock_w(int state)
{
	if (state != m_rcv_clock_state)
	{
		m_rcv_clock_state = state;
		if (!m_rcv_clock_state)
			rcv_edge();
	}
}

void Uart16550::set_data_frame(int start_bit_count, int data_bit_count, parity_t parity, stop_bits_t stop_bits)
{
	LOGMASKED(LOG_SETUP, "Start bits: %d; Data bits: %d; Parity: %s; Stop bits: %s\n", start_bit_count, data_bit_count, parity_tostring(parity), stop_bits_tostring(stop_bits));

	bool df_changed = (start_bit_count != m_df_start_bit_count) || (data_bit_count != m_df_word_length) || (parity != m_df_parity);
	u8 orig_stop_bit_count = m_df_stop_bit_count;
	u8 orig_min_rx_stop_bit_count = m_df_min_rx_stop_bit_count;

	m_df_word_length = data_bit_count;

	switch (stop_bits)
	{
	case STOP_BITS_0:
	default:
		m_df_stop_bit_count = 0;
		m_df_min_rx_stop_bit_count = 0;
		break;

	case STOP_BITS_1:
		m_df_stop_bit_count = 1;
		m_df_min_rx_stop_bit_count = 1;
		break;

	case STOP_BITS_1_5:
		m_df_stop_bit_count = 2; // TODO: support 1.5 stop bits
		m_df_min_rx_stop_bit_count = 1;
		break;

	case STOP_BITS_2:
		m_df_stop_bit_count = 2;
		m_df_min_rx_stop_bit_count = 1;
		break;
	}

	df_changed = df_changed || (m_df_stop_bit_count != orig_stop_bit_count) || (m_df_min_rx_stop_bit_count != orig_min_rx_stop_bit_count);

	if (!df_changed)
	{
		LOGMASKED(LOG_SETUP, "No change to data frame, skipping\n");
		return;
	}

	m_df_parity = parity;
	m_df_start_bit_count = start_bit_count;

	/* Require at least one stop bit in async RX mode, none in sync RX mode. */
	m_rcv_bit_count = m_df_word_length + m_df_min_rx_stop_bit_count;

	if (m_df_parity != PARITY_NONE)
	{
		m_rcv_bit_count++;
	}

	receive_register_reset();
}

void Uart16550::receive_register_reset()
{
	m_rcv_bit_count_received = 0;
	m_rcv_flags &= ~RECEIVE_REGISTER_FULL;
	if (m_df_start_bit_count == 0)
	{
		m_rcv_flags |= RECEIVE_REGISTER_SYNCHRONISED;
		m_rcv_flags &= ~RECEIVE_REGISTER_WAITING_FOR_START_BIT;
	}
	else
	{
		m_rcv_flags &= ~RECEIVE_REGISTER_SYNCHRONISED;
		m_rcv_flags |= RECEIVE_REGISTER_WAITING_FOR_START_BIT;
	}
}

void Uart16550::receive_register_update_bit(int bit)
{
	int previous_bit = BIT(m_rcv_register_data, 15);

	/* shift previous bit 7 out */
	m_rcv_register_data = m_rcv_register_data >> 1;
	/* shift new bit in */
	m_rcv_register_data = (m_rcv_register_data & 0x7fff) | (bit << 15);
	/* update bit count received */

	/* asynchronous mode */
	if (m_rcv_flags & RECEIVE_REGISTER_WAITING_FOR_START_BIT)
	{
		/* the previous bit is stored in uart.receive char bit 0 */
		/* has the bit state changed? */
		if ((previous_bit ^ bit) & 0x01)
		{
			/* yes */
			if (bit == 0)
			{
				LOGMASKED(LOG_RX, "Receiver saw start bit (%s)\n", device().machine().time().to_string());

				/* seen start bit! */
				/* not waiting for start bit now! */
				m_rcv_flags &= ~RECEIVE_REGISTER_WAITING_FOR_START_BIT;
				m_rcv_flags |= RECEIVE_REGISTER_SYNCHRONISED;
				/* reset bit count received */
				m_rcv_bit_count_received = 0;
				m_rcv_framing_error = false;
				m_rcv_parity_error = false;
			}
			else
			{
				LOGMASKED(LOG_RX, "Receiver saw stop bit (%s)\n", device().machine().time().to_string());
			}
		}
	}
	else if (m_rcv_flags & RECEIVE_REGISTER_SYNCHRONISED)
	{
		LOGMASKED(LOG_RX, "Received bit %d as %d (%s)\n", m_rcv_bit_count_received, bit, device().machine().time().to_string());
		m_rcv_bit_count_received++;

		if (!bit && (m_rcv_bit_count_received > (m_rcv_bit_count - m_df_min_rx_stop_bit_count)))
		{
			LOGMASKED(LOG_RX, "Framing error\n");
			m_rcv_framing_error = true;
		}

		/* received all bits? */
		if (m_rcv_bit_count_received == m_rcv_bit_count)
		{
			m_rcv_bit_count_received = 0;
			m_rcv_flags &= ~RECEIVE_REGISTER_SYNCHRONISED;
			m_rcv_flags |= RECEIVE_REGISTER_WAITING_FOR_START_BIT;
			LOGMASKED(LOG_RX, "Receive register full\n");
			m_rcv_flags |= RECEIVE_REGISTER_FULL;
		}
	}
}

void Uart16550::receive_register_extract()
{
	u8 data;

	receive_register_reset();

	/* strip off stop bits and parity */
	assert(m_rcv_bit_count > 0 && m_rcv_bit_count <= 16);
	data = m_rcv_register_data >> (16 - m_rcv_bit_count);

	/* mask off other bits so data byte has 0's in unused bits */
	data &= ~(0xff << m_df_word_length);

	m_rcv_byte_received = data;
	LOGMASKED(LOG_RX, "Receive data 0x%02x\n", m_rcv_byte_received);

	if (m_df_parity == PARITY_NONE)
		return;

	/* get state of parity bit received */
	u8 parity_received = (m_rcv_register_data >> (16 - m_rcv_bit_count + m_df_word_length)) & 0x01;

	/* parity enable? */
	switch (m_df_parity)
	{
	case PARITY_ODD:
		if (parity_received == BIT(std::popcount(data), 0))
			m_rcv_parity_error = true;
		break;

	case PARITY_EVEN:
		if (parity_received != BIT(std::popcount(data), 0))
			m_rcv_parity_error = true;
		break;

	case PARITY_MARK:
		if (!parity_received)
			m_rcv_parity_error = true;
		break;

	case PARITY_SPACE:
		if (parity_received)
			m_rcv_parity_error = true;
		break;
	}
}

void Uart16550::transmit_register_reset()
{
	m_tra_flags |=TRANSMIT_REGISTER_EMPTY;
}

void Uart16550::transmit_register_add_bit(int bit)
{
	/* combine bit */
	m_tra_register_data = m_tra_register_data << 1;
	m_tra_register_data |= (bit & 0x01);
	m_tra_bit_count++;
}

u8 Uart16550::transmit_register_get_data_bit()
{
	int bit = (m_tra_register_data >> (m_tra_bit_count - 1 - m_tra_bit_count_transmitted)) & 1;

	if (m_tra_bit_count_transmitted < m_df_start_bit_count)
		LOGMASKED(LOG_TX, "Transmitting start bit %d as %d (%s)\n", m_tra_bit_count_transmitted, bit, device().machine().time().to_string());
	else
		LOGMASKED(LOG_TX, "Transmitting bit %d as %d (%s)\n", m_tra_bit_count_transmitted - m_df_start_bit_count, bit, device().machine().time().to_string());
	m_tra_bit_count_transmitted++;

	/* have all bits of this stream formatted byte been sent? */
	if (m_tra_bit_count_transmitted==m_tra_bit_count)
	{
		/* yes - generate a new byte to send */
		LOGMASKED(LOG_TX, "Transmit register empty\n");
		m_tra_flags |= TRANSMIT_REGISTER_EMPTY;
	}

	return bit;
}

void Uart16550::serial_rx_w(int state)
{
	m_rcv_line = state;
	if (m_rcv_flags & RECEIVE_REGISTER_SYNCHRONISED)
		return;
	receive_register_update_bit(state);
	if (m_rcv_flags & RECEIVE_REGISTER_SYNCHRONISED)
	{
		LOGMASKED(LOG_RX, "Receiver is synchronized\n");
		if (m_rcv_clock && !(m_rcv_rate.is_never()))
		{
			// make start delay half a cycle longer to make sure we are called after the sender
			m_rcv_clock->adjust(m_rcv_rate * 2, 0, m_rcv_rate);
		}
		else if (m_start_bit_hack_for_external_clocks)
			m_rcv_bit_count_received--;
	}
	return;
}

void Uart16550::transmit_register_setup(u8 data_byte)
{
	active_tx_byte_ = data_byte & uint8_t((1u << m_df_word_length) - 1);
	u8 transmit_data;

	if (m_tra_clock && !m_tra_rate.is_never())
		m_tra_clock->adjust(m_tra_rate, 0, m_tra_rate);

	m_tra_bit_count_transmitted = 0;
	m_tra_bit_count = 0;
	m_tra_flags &= ~TRANSMIT_REGISTER_EMPTY;

	/* start bit */
	for (int i = 0; i < m_df_start_bit_count; i++)
	{
		transmit_register_add_bit(0);
	}

	/* data bits */
	transmit_data = data_byte;
	for (int i = 0; i < m_df_word_length; i++)
	{
		/* add bit to formatted byte */
		transmit_register_add_bit(BIT(transmit_data, 0));
		transmit_data >>= 1;
	}

	/* parity */
	if (m_df_parity != PARITY_NONE)
	{
		/* odd or even parity */
		u8 parity = 0;
		switch (m_df_parity)
		{
		case PARITY_ODD:
			// get parity
			// if parity[0] = 0, data has even parity - i.e. there is an even number of one bits in the data
			// if parity[0] = 1, data has odd parity - i.e. there is an odd number of one bits in the data
			parity = BIT(std::popcount(data_byte), 0) ^ 1;
			break;
		case PARITY_EVEN:
			parity = BIT(std::popcount(data_byte), 0);
			break;
		case PARITY_MARK:
			parity = 1;
			break;
		case PARITY_SPACE:
			parity = 0;
			break;
		}
		transmit_register_add_bit(parity);
	}

	/* TX stop bit(s) */
	for (int i = 0; i < m_df_stop_bit_count; i++)
		transmit_register_add_bit(1);
}

void Uart16550::load_idle_state(const uint8_t* bytes,size_t length){
 if(!bytes||!length||length>16384)throw std::invalid_argument("UART idle state size is invalid");
 std::map<std::string,uint64_t> values;
 std::set<std::string> allowed;
 allowed.insert("m_regs.thr");
 allowed.insert("m_regs.rbr");
 allowed.insert("m_regs.ier");
 allowed.insert("m_regs.dl");
 allowed.insert("m_regs.iir");
 allowed.insert("m_regs.fcr");
 allowed.insert("m_regs.lcr");
 allowed.insert("m_regs.mcr");
 allowed.insert("m_regs.lsr");
 allowed.insert("m_regs.msr");
 allowed.insert("m_regs.scr");
 allowed.insert("m_int_pending");
 allowed.insert("m_txd");
 allowed.insert("m_rxd");
 allowed.insert("m_dcd");
 allowed.insert("m_dsr");
 allowed.insert("m_ri");
 allowed.insert("m_cts");
 allowed.insert("m_rintlvl");
 allowed.insert("m_rhead");
 allowed.insert("m_rtail");
 allowed.insert("m_rnum");
 allowed.insert("m_thead");
 allowed.insert("m_ttail");
 allowed.insert("m_df_start_bit_count");
 allowed.insert("m_df_word_length");
 allowed.insert("m_df_parity");
 allowed.insert("m_df_stop_bit_count");
 allowed.insert("m_df_min_rx_stop_bit_count");
 allowed.insert("m_rcv_register_data");
 allowed.insert("m_rcv_flags");
 allowed.insert("m_rcv_bit_count_received");
 allowed.insert("m_rcv_bit_count");
 allowed.insert("m_rcv_byte_received");
 allowed.insert("m_rcv_framing_error");
 allowed.insert("m_rcv_parity_error");
 allowed.insert("m_tra_register_data");
 allowed.insert("m_tra_flags");
 allowed.insert("m_tra_bit_count_transmitted");
 allowed.insert("m_tra_bit_count");
 allowed.insert("m_rcv_line");
 allowed.insert("m_tra_clock_state");
 allowed.insert("m_rcv_clock_state");

 for(auto name:{"m_rfifo","m_efifo","m_tfifo"})for(unsigned i=0;i<16;++i)allowed.insert(std::string(name)+"["+std::to_string(i)+"]");
 for(auto name:{"clock_hz","m_rcv_rate.seconds","m_rcv_rate.attoseconds","m_tra_rate.seconds","m_tra_rate.attoseconds"})allowed.insert(name);
 std::istringstream input(std::string(reinterpret_cast<const char*>(bytes),length));std::string line;bool format=false;
 while(std::getline(input,line)){
  if(!line.empty()&&line.back()=='\r')line.pop_back();
  if(line.empty()||line.front()=='#')continue;
  auto split=line.find('=');if(split==std::string::npos)throw std::invalid_argument("UART idle state line lacks '='");
  auto name=line.substr(0,split),value=line.substr(split+1);
  if(name=="format"){
   if(format||value!="GDL_UART_IDLE_STATE_V1")throw std::invalid_argument("unsupported/duplicate UART idle state format");
   format=true;continue;
  }
  if(!allowed.contains(name)||values.contains(name))throw std::invalid_argument("unknown/duplicate UART state field: "+name);
  uint64_t number=0;const char* first=value.data();const char* last=first+value.size();int base=10;
  if(value.size()>2&&value[0]=='0'&&(value[1]=='x'||value[1]=='X')){first+=2;base=16;}
  auto result=std::from_chars(first,last,number,base);
  if(result.ec!=std::errc{}||result.ptr!=last)throw std::invalid_argument("invalid UART state integer: "+name);
  values.emplace(name,number);
 }
 if(!format||values.size()!=allowed.size())throw std::invalid_argument("UART idle state must contain every captured field");
 for(const auto& [name,value]:values){
  if(name=="clock_hz"||name.find("_rate.")!=std::string::npos)continue;
  const bool wide=name=="m_regs.dl"||name=="m_rcv_register_data"||name=="m_tra_register_data";
  if(value>(wide?65535u:255u))throw std::invalid_argument("UART field exceeds original width: "+name);
 }
 const auto get=[&](const char* name){return values.at(name);};
 if(get("clock_hz")!=clock_hz_)throw std::invalid_argument("UART capture clock differs from configured clock");
 for(auto name:{"m_txd","m_rxd","m_dcd","m_dsr","m_ri","m_cts","m_rcv_clock_state","m_tra_clock_state","m_rcv_framing_error","m_rcv_parity_error","m_rcv_line"})
  if(get(name)>1)throw std::invalid_argument("UART capture has invalid logic level");
 for(auto name:{"m_rhead","m_rtail","m_thead","m_ttail"})if(get(name)>15)throw std::invalid_argument("UART FIFO index exceeds ring");
 if(get("m_regs.lsr")!=0x60||get("m_tra_flags")!=TRANSMIT_REGISTER_EMPTY||get("m_tra_bit_count_transmitted")!=get("m_tra_bit_count")||
    get("m_tra_bit_count")>12||get("m_thead")!=get("m_ttail")||get("m_rhead")!=get("m_rtail")||get("m_rnum")||
    get("m_rcv_flags")!=RECEIVE_REGISTER_WAITING_FOR_START_BIT||get("m_rcv_bit_count_received")||
    !get("m_rxd")||!get("m_rcv_line")||!get("m_txd")||get("m_regs.lcr")&0x40)
  throw std::invalid_argument("UART import requires an idle transmitter and receiver, empty FIFOs and no break");
 const auto dl=get("m_regs.dl"),lcr=get("m_regs.lcr"),fcr=get("m_regs.fcr");
 if(!dl||fcr&~0xc9u||get("m_regs.mcr")&~0x1fu)throw std::invalid_argument("UART capture has invalid divisor/control state");
 const uint64_t half=(second/clock_hz_)*dl*8;
 if(get("m_rcv_rate.seconds")||get("m_tra_rate.seconds")||get("m_rcv_rate.attoseconds")!=half||get("m_tra_rate.attoseconds")!=half)
  throw std::invalid_argument("UART captured half-bit rate differs from the pinned divisor clock");
 const unsigned parity=(lcr&8)?unsigned((lcr>>4)&3)+1:0;
 const unsigned bits=unsigned(lcr&3)+5,stop=(lcr&4)?2:1;
 if(get("m_df_start_bit_count")!=1||get("m_df_word_length")!=bits||get("m_df_parity")!=parity||
    get("m_df_stop_bit_count")!=stop||get("m_df_min_rx_stop_bit_count")!=1||get("m_rcv_bit_count")!=bits+1+(parity!=0))
  throw std::invalid_argument("UART captured frame description contradicts line control");
 const uint64_t thresholds[]={1,4,8,14};
 if((fcr&1)&&get("m_rintlvl")!=thresholds[(fcr>>6)&3])throw std::invalid_argument("UART receive threshold contradicts FIFO control");
 uint8_t expected_iir=(fcr&1)?0xc0:0;
 const auto enabled=get("m_int_pending")&get("m_regs.ier")&15;
 if(!enabled)expected_iir|=1;
 else if(enabled&4)expected_iir|=6;
 else if(enabled&1)expected_iir|=((get("m_int_pending")&0x11)==0x11)?12:4;
 else if(enabled&2)expected_iir|=2;
 if(get("m_regs.iir")!=expected_iir)throw std::invalid_argument("UART interrupt identification contradicts pending sources");
 // All validation precedes the first mutation. Timers are explicitly absent
 // for this idle-only format; active serial state requires a fuller capture.
 m_regs.thr=static_cast<decltype(m_regs.thr)>(get("m_regs.thr"));
 m_regs.rbr=static_cast<decltype(m_regs.rbr)>(get("m_regs.rbr"));
 m_regs.ier=static_cast<decltype(m_regs.ier)>(get("m_regs.ier"));
 m_regs.dl=static_cast<decltype(m_regs.dl)>(get("m_regs.dl"));
 m_regs.iir=static_cast<decltype(m_regs.iir)>(get("m_regs.iir"));
 m_regs.fcr=static_cast<decltype(m_regs.fcr)>(get("m_regs.fcr"));
 m_regs.lcr=static_cast<decltype(m_regs.lcr)>(get("m_regs.lcr"));
 m_regs.mcr=static_cast<decltype(m_regs.mcr)>(get("m_regs.mcr"));
 m_regs.lsr=static_cast<decltype(m_regs.lsr)>(get("m_regs.lsr"));
 m_regs.msr=static_cast<decltype(m_regs.msr)>(get("m_regs.msr"));
 m_regs.scr=static_cast<decltype(m_regs.scr)>(get("m_regs.scr"));
 m_int_pending=static_cast<decltype(m_int_pending)>(get("m_int_pending"));
 m_txd=static_cast<decltype(m_txd)>(get("m_txd"));
 m_rxd=static_cast<decltype(m_rxd)>(get("m_rxd"));
 m_dcd=static_cast<decltype(m_dcd)>(get("m_dcd"));
 m_dsr=static_cast<decltype(m_dsr)>(get("m_dsr"));
 m_ri=static_cast<decltype(m_ri)>(get("m_ri"));
 m_cts=static_cast<decltype(m_cts)>(get("m_cts"));
 m_rintlvl=static_cast<decltype(m_rintlvl)>(get("m_rintlvl"));
 m_rhead=static_cast<decltype(m_rhead)>(get("m_rhead"));
 m_rtail=static_cast<decltype(m_rtail)>(get("m_rtail"));
 m_rnum=static_cast<decltype(m_rnum)>(get("m_rnum"));
 m_thead=static_cast<decltype(m_thead)>(get("m_thead"));
 m_ttail=static_cast<decltype(m_ttail)>(get("m_ttail"));
 m_df_start_bit_count=static_cast<decltype(m_df_start_bit_count)>(get("m_df_start_bit_count"));
 m_df_word_length=static_cast<decltype(m_df_word_length)>(get("m_df_word_length"));
 m_df_parity=static_cast<decltype(m_df_parity)>(get("m_df_parity"));
 m_df_stop_bit_count=static_cast<decltype(m_df_stop_bit_count)>(get("m_df_stop_bit_count"));
 m_df_min_rx_stop_bit_count=static_cast<decltype(m_df_min_rx_stop_bit_count)>(get("m_df_min_rx_stop_bit_count"));
 m_rcv_register_data=static_cast<decltype(m_rcv_register_data)>(get("m_rcv_register_data"));
 m_rcv_flags=static_cast<decltype(m_rcv_flags)>(get("m_rcv_flags"));
 m_rcv_bit_count_received=static_cast<decltype(m_rcv_bit_count_received)>(get("m_rcv_bit_count_received"));
 m_rcv_bit_count=static_cast<decltype(m_rcv_bit_count)>(get("m_rcv_bit_count"));
 m_rcv_byte_received=static_cast<decltype(m_rcv_byte_received)>(get("m_rcv_byte_received"));
 m_rcv_framing_error=static_cast<decltype(m_rcv_framing_error)>(get("m_rcv_framing_error"));
 m_rcv_parity_error=static_cast<decltype(m_rcv_parity_error)>(get("m_rcv_parity_error"));
 m_tra_register_data=static_cast<decltype(m_tra_register_data)>(get("m_tra_register_data"));
 m_tra_flags=static_cast<decltype(m_tra_flags)>(get("m_tra_flags"));
 m_tra_bit_count_transmitted=static_cast<decltype(m_tra_bit_count_transmitted)>(get("m_tra_bit_count_transmitted"));
 m_tra_bit_count=static_cast<decltype(m_tra_bit_count)>(get("m_tra_bit_count"));
 m_rcv_line=static_cast<decltype(m_rcv_line)>(get("m_rcv_line"));
 m_tra_clock_state=static_cast<decltype(m_tra_clock_state)>(get("m_tra_clock_state"));
 m_rcv_clock_state=static_cast<decltype(m_rcv_clock_state)>(get("m_rcv_clock_state"));

 for(unsigned i=0;i<16;++i){m_rfifo[i]=uint8_t(values.at("m_rfifo["+std::to_string(i)+"]"));m_efifo[i]=uint8_t(values.at("m_efifo["+std::to_string(i)+"]"));m_tfifo[i]=uint8_t(values.at("m_tfifo["+std::to_string(i)+"]"));}
 m_rcv_rate=m_tra_rate=Duration{half};
 rx_timer_.adjust(Duration::never);tx_timer_.adjust(Duration::never);timeout_timer_.adjust(Duration::never);
 update_interrupt();
}

std::map<std::string,uint64_t> Uart16550::diagnostic_state() const {
 std::map<std::string,uint64_t> d;
#define SAVE(x) d[#x]=uint64_t(x)
 SAVE(m_regs.thr);SAVE(m_regs.rbr);SAVE(m_regs.ier);SAVE(m_regs.dl);SAVE(m_regs.iir);SAVE(m_regs.fcr);SAVE(m_regs.lcr);SAVE(m_regs.mcr);SAVE(m_regs.lsr);SAVE(m_regs.msr);SAVE(m_regs.scr);
 SAVE(m_int_pending);SAVE(m_txd);SAVE(m_rxd);SAVE(m_dcd);SAVE(m_dsr);SAVE(m_ri);SAVE(m_cts);
 SAVE(m_rintlvl);SAVE(m_rhead);SAVE(m_rtail);SAVE(m_rnum);SAVE(m_thead);SAVE(m_ttail);
 SAVE(m_df_start_bit_count);SAVE(m_df_word_length);SAVE(m_df_parity);SAVE(m_df_stop_bit_count);SAVE(m_df_min_rx_stop_bit_count);
 SAVE(m_rcv_register_data);SAVE(m_rcv_flags);SAVE(m_rcv_bit_count_received);SAVE(m_rcv_bit_count);SAVE(m_rcv_byte_received);SAVE(m_rcv_framing_error);SAVE(m_rcv_parity_error);
 SAVE(m_tra_register_data);SAVE(m_tra_flags);SAVE(m_tra_bit_count_transmitted);SAVE(m_tra_bit_count);SAVE(m_rcv_line);SAVE(m_tra_clock_state);SAVE(m_rcv_clock_state);
 for(unsigned i=0;i<16;++i){d["m_rfifo["+std::to_string(i)+"]"]=m_rfifo[i];d["m_efifo["+std::to_string(i)+"]"]=m_efifo[i];d["m_tfifo["+std::to_string(i)+"]"]=m_tfifo[i];}
 d["m_clock_scale"]=0x3ff0000000000000ull;d["m_unscaled_clock"]=clock_hz_;
 d["m_rcv_rate.seconds"]=m_rcv_rate.is_never()?1000000000:0;d["m_rcv_rate.attoseconds"]=m_rcv_rate.is_never()?0:m_rcv_rate.value;
 d["m_tra_rate.seconds"]=m_tra_rate.is_never()?1000000000:0;d["m_tra_rate.attoseconds"]=m_tra_rate.is_never()?0:m_tra_rate.value;
 d["tx_remaining_attoseconds"]=tx_timer_.remaining.value;d["rx_remaining_attoseconds"]=rx_timer_.remaining.value;d["timeout_remaining_attoseconds"]=timeout_timer_.remaining.value;
 d["tx_half_period_attoseconds"]=m_tra_rate.value;d["rx_half_period_attoseconds"]=m_rcv_rate.value;d["irq"]=irq_level_;
#undef SAVE
 return d;
}
}
#undef LOG
#undef LOGMASKED
