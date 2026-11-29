#ifndef GDL_SST1INIT_RUNTIME_H
#define GDL_SST1INIT_RUNTIME_H

#include <stdint.h>
#include "gdl_guest.h"

uint64_t sst1InitRead32(gaddr address);
uint64_t sst1InitWrite32(gaddr address, uint32_t value);
uint64_t sst1init_800fc008(uint64_t status_address);
uint64_t sst1init_800fc0c4(uint64_t status_address);
uint64_t sst1init_800fb340(uint64_t register_address, uint64_t unused_arg,
                           uint64_t access_mode, uint64_t pci_slot,
                           gaddr output_pointer);
uint64_t sst1init_800fb3e4(uint64_t register_address, uint64_t unused_arg,
                           uint64_t access_mode, uint64_t pci_slot);
uint64_t sst1init_800fc2d0(uint64_t board_code, uint64_t action);
uint64_t sst1init_800fc438(uint64_t board_arg);
uint64_t sst1init_800fc828(uint64_t board_arg);
uint64_t sst1init_800fcb24(uint64_t board_arg, uint64_t mode_arg,
                           uint64_t output_address_arg,
                           uint64_t offset_output_arg);

/* Generic guest bus write used by the native runtime and verifier MMIO model. */
void gdl_hw_write32(gaddr address, uint32_t value);

uint64_t sst1init_800fb934(uint64_t register_address);
uint64_t sst1init_800fbea0(uint64_t status_address);
uint64_t sst1init_800fbf34(uint64_t status_address);
uint64_t sst1init_800fd9c0(uint64_t board_arg, uint64_t selector_arg);
uint64_t sst1init_800fb450(uint64_t a0, uint64_t a1,
                           uint64_t a2, uint64_t a3);
uint64_t sst1init_800fb540(uint64_t a0, uint64_t a1,
                           uint64_t a2, uint64_t a3);
uint64_t sst1init_800fb55c(uint64_t board_address, uint64_t color_bits,
                           uint64_t wait_flag);

uint64_t sst1init_800fb630(uint64_t board_address, uint64_t red_gamma_bits,
                           uint64_t green_gamma_bits, uint64_t blue_gamma_bits,
                           uint64_t scale_bits, uint64_t offset_bits);
uint64_t sst1init_800fbd8c(uint64_t status_address, uint64_t initialize,
                           uint64_t poll_limit);
uint64_t sst1init_800fba78(uint64_t board_code, uint64_t poll_limit);

uint64_t sst1init_800fbccc(uint64_t status_address, uint64_t initialize);
uint64_t sst1init_800fbb88(uint64_t board_address);

uint64_t sst1init_800fd584(uint64_t board_address);
uint64_t sst1init_800fd4ac(uint64_t board_address);
uint64_t sst1init_800fd7ac(uint64_t board_address);
uint64_t sst1init_800fd6c8(uint64_t board_address);

uint64_t sst1init_800fe12c(uint64_t board_address, uint64_t mode,
                           uint64_t color_bits);
uint64_t sst1init_800fe400(uint64_t register_base, uint64_t x,
                           uint64_t y, uint64_t extent);
uint64_t sst1init_800fc114(uint64_t board_address);
uint64_t sst1init_800fde14(uint64_t board_address, uint64_t mode,
                           uint64_t color_bits);

uint64_t sst1init_800fd034(uint64_t board, uint64_t unused_arg,
                           uint64_t start_address, uint64_t byte_count,
                           uint64_t flag0, uint64_t flag1,
                           uint64_t descriptor_value);

#endif
