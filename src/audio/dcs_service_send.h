#ifndef GDL_DCS_SERVICE_SEND_H
#define GDL_DCS_SERVICE_SEND_H

#include <stdint.h>

#define DCS_CMD0        0x8020E264u /* int32 */
#define DCS_STATE2      0x8020E250u /* int32: state to restore */
#define DCS_ALLOC_CNT   0x8020E258u /* int32: transactions allocated */
#define DCS_ALLOC_MAX   0x8020E25Cu /* int32: allocation high-water mark */
#define DCS_FIFO_MODE   0x8020FCF2u
#define DCS_FIFO_SIZE   0x8020FCF4u
#define DCS_PORT_CTRL   0xA4A00006u /* interrupt / control halfword: 0x08 / 0x80 are "wake" bits */
#define DCS_PORT_DATA   0xA4A01000u /* sound data halfword */
#define DCS_PORT_STATUS 0xA4A00018u /* status halfword */
#define DCS_Q_PARK_H    0x8020FCE0u
#define DCS_Q_PARK_T    0x8020FCE4u
#define DCS_Q_PEND_H    0x8020E4D0u
#define DCS_Q_PEND_T    0x8020E4D4u
#define DCS_Q_FREE_H    0x8020E4C8u
#define DCS_Q_FREE_T    0x8020E4CCu
#define DCS_Q_SENT_H    0x8020E4D8u
#define DCS_Q_SENT_T    0x8020E4DCu
#define DCS_STATE       0x8020E24Cu /* int32: driver state (0 off, 1 boot, 2 running (3: sending streams), 4 monitor) */
#define DCS_STREAM_STATE 0x80158E2Cu
#define DCS_WAITING     0x8020E448u
#define DCS_WAITING_TIMER 0x8020E440u /* timer object base; callback is +8 */
#define DCS_WAITING_ARG 0x8020E44Cu
#define DCS_WAITING_PERIOD 0x8020E450u
#define DCS_WAKE        0x8020E278u /* int32 */
#define FN_DCS_AST          0x800DAA2Cu
#define FN_DCS_INTERRUPT_INIT 0x800D6F94u
#define FN_TIMER_START      0x800C918Cu /* guts_core_800c918c(timer, ...) */
#define FN_TIMER_STOP       0x800C9270u /* guts_core_800c9270(timer) */

uint64_t DcsServiceSend(void);

#endif

