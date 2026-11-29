#ifndef GDL_UART_REGISTERS_H
#define GDL_UART_REGISTERS_H
#include "gdl_guest.h"
uint64_t UartInitializeRequests(void);
uint64_t UartTransmit(gaddr device, gaddr request);
uint64_t UartApplySettings(gaddr device);
uint64_t UartDispatch(gaddr device);
uint64_t UartDrainInput(gaddr device, uint64_t entry_v0);
uint64_t UartReceive(gaddr device, uint64_t entry_v0);
uint64_t UartServiceOutput(gaddr device);
uint32_t UartUpdateRegister(gaddr device, uint64_t selector, int64_t bits);
uint32_t UartReadRegister(gaddr device, uint64_t selector);
uint64_t UartWriteRegister(gaddr device, uint64_t selector, uint32_t value);
uint64_t UartService(uint64_t arg0, uint64_t arg1, uint64_t arg2, uint64_t arg3);
uint64_t UartUpdateFlowControl(gaddr device);
#endif
