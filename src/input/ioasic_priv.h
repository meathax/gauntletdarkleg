/* Private helpers of the ioasic module files (bridged callees and hardware halfword access). */
#ifndef GDL_INPUT_IOASIC_PRIV_H
#define GDL_INPUT_IOASIC_PRIV_H
#include "input/ioasic.h"

static inline uint32_t irq_set(uint32_t v) { return gdl_call_i4(FN_STARTUP_111C8, v, 0, 0, 0); }
static inline uint32_t qio_complete(uint32_t req) { return gdl_call_i4(FN_QIO_COMPLETE, req, 0, 0, 0); }
static inline uint32_t qio_fd2file(uint32_t fd) { return gdl_call_i4(FN_QIO_FD2FILE, fd, 0, 0, 0); }
static inline uint32_t qio_unqueue(uint32_t q, uint32_t req) { return gdl_call_i4(FN_QIO_UNQUEUE, q, req, 0, 0); }
static inline uint32_t qio_queue(uint32_t q, uint32_t handler, uint32_t req) { return gdl_call_i4(FN_QIO_QUEUE, q, handler, req, 0); }
static inline uint32_t prc_q_ast(uint32_t q, uint32_t msg) { return gdl_call_i4(FN_PRC_Q_AST, q, msg, 0, 0); }
static inline uint32_t timer_start(uint32_t t) { return gdl_call_i4(FN_GUTS_TIMER_START, t, 0, 0, 0); }
static inline uint32_t timer_stop(uint32_t t) { return gdl_call_i4(FN_GUTS_TIMER_STOP, t, 0, 0, 0); }
static inline uint32_t uart_write(uint32_t dev, uint32_t reg, uint32_t v) { return gdl_call_i4(FN_UART_REG_WRITE, dev, reg, v, 0); }
static inline uint32_t uart_read(uint32_t dev, uint32_t reg) { return gdl_call_i4(FN_UART_REG_READ, dev, reg, 0, 0); }
static inline uint32_t uart_set(uint32_t dev, uint32_t reg, uint32_t v) { return gdl_call_i4(FN_UART_REG_SET, dev, reg, v, 0); }

/* A hardware halfword. The scoped decomp_verify MMIO model supplies ordered values and records every access. */
uint16_t gdl_hw_read16(gaddr addr);
void gdl_hw_write16(gaddr addr, uint16_t value);
static inline uint16_t hw_read16(uint32_t a) { return gdl_hw_read16((gaddr)a); }
static inline void hw_write16(uint32_t a, uint16_t v) { gdl_hw_write16((gaddr)a, v); }

#endif
