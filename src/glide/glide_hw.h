/* Readable source declarations for the GDL statically linked Glide init code. */
#ifndef GDL_GLIDE_HW_H
#define GDL_GLIDE_HW_H
#include <stdbool.h>
#include <stdint.h>
#include "gdl_guest.h"

int32_t sst1init_low_800f896c(uint32_t cause);
bool sst1init_low_800f8a64(const uint32_t *bits);
uint32_t sst1init_low_800f8cb0(gaddr instruction_pc, uint32_t source_value);
float sst1init_low_800f8ab0(const float *left, const float *right);
bool sst1init_low_800f8bd8(gaddr context, uint32_t destination, uint32_t left, uint32_t right);
bool sst1init_low_800f8c58(gaddr context, uint32_t destination, uint32_t source);
uint32_t sst1init_low_800f8ac0(gaddr context, uint32_t operation, uint32_t destination, uint32_t right, uint32_t left, uint32_t addend);
uint32_t sst1init_low_800f8f98(gaddr pc, gaddr context);
uint32_t sst1init_800fb46c(void);
float sst1init_800fb47c(void);
float sst1init_800fb488(uint64_t mode);
uint64_t grSstWinOpen_helper_b8dc(void);
uint64_t grSstWinClose_helper_b8e4(void);
uint64_t return_1_sst1init_b8ec(void);
uint64_t sst1init_800fb8f4(void);
uint64_t sst1init_800fb8fc(void);
uint64_t return_minus1_sst1init_b904(void);
uint32_t sst1init_800fd8c4(uint32_t return_value);
void grTexDownloadTable(uint32_t tmu, uint32_t table, gaddr data);
void sst1init_800fa394(uint32_t tmu, gaddr table_data, uint32_t start, uint32_t end);
void sst1init_800fa1e4(uint32_t tmu, uint32_t table, gaddr data, uint32_t start, uint32_t end);

uint32_t sst1init_hw_8010db10(uint32_t ignored0, uint32_t ignored1);
uint32_t sst1init_hw_8011046c(uint32_t code);
uint32_t sst1init_hw_80107e64(uint32_t first_index, uint32_t second_index, uint32_t third_index, gaddr output);

uint32_t sst1init_hw_8010d2a4(uint32_t index);
uint32_t sst1init_hw_8010d18c(uint32_t board_code);
uint32_t sst1init_hw_80111394(uint32_t index, gaddr records);
uint32_t sst1init_hw_8010d2fc(void);
uint32_t sst1init_800fb4e0(gaddr text);
uint32_t sst1init_hw_8010fdc0(uint32_t mode, uint32_t device_code);
/* Add to src/glide/glide_hw.h; gaddr is declared in gdl_guest.h. */
uint32_t sst1init_hw_80110504(gaddr base);

uint32_t sst1init_hw_80110874(gaddr device);
uint32_t sst1init_hw_80112acc(uint32_t ignored0, gaddr output, float scale);

uint32_t sst1init_hw_80112efc(uint32_t ignored0, gaddr output, float scale);

/* Add to src/glide/glide_hw.h. */
uint32_t sst1init_hw_80113204(gaddr device, gaddr descriptor);

uint32_t sst1init_hw_80113388(gaddr device, gaddr descriptor);

uint32_t sst1init_hw_80113630(gaddr device, uint32_t key0, uint32_t key1, uint32_t key2, uint32_t stack_key);

uint32_t sst1init_hw_80113940(gaddr device, gaddr descriptor);

uint32_t sst1init_hw_80113b90(gaddr device, gaddr descriptor);

uint32_t sst1init_hw_801142ec(gaddr device, uint32_t mode);

uint32_t sst1init_hw_8011440c(gaddr device, uint32_t mode);

uint32_t sst1init_hw_80114638(gaddr device, uint32_t key);

uint32_t sst1init_hw_801148d0(gaddr device, uint32_t mode);

uint64_t glide_snprintf(uint64_t destination, uint64_t capacity, uint64_t format, uint32_t first_argument);
void sst1init_hw_8010c4d8(gaddr object);


uint64_t sst1init_hw_8010f390(gaddr device, uint32_t mode, uint32_t submode);

uint64_t sst1init_hw_8010f5b8(gaddr device, uint32_t command);

uint64_t sst1init_hw_8010f6dc(gaddr device, uint32_t selector);

uint32_t sst1init_hw_8010fc7c(gaddr device, uint32_t mode_bits, uint32_t register_23c_value);

uint64_t sst1init_hw_8010f830(gaddr device, gaddr descriptor,
                              uint32_t set_register_mode);

uint32_t sst1init_hw_8010f9dc(uint32_t board_code, uint32_t scale_bits);

uint64_t sst1init_hw_8010fb28(uint32_t device, gaddr descriptor);

uint64_t sst1init_hw_80108acc(gaddr arg0, gaddr arg1);
uint32_t sst1init_hw_80113f54(gaddr device, gaddr mode_pointer);

/* Recovered register helpers and status/rate dispatch entry points. */
uint32_t sst1init_hw_80111800(gaddr device, uint32_t selector);
void sst1init_hw_801118ec(gaddr device, uint32_t selector, uint32_t value);
uint32_t sst1init_hw_801120c4(gaddr device);
uint32_t sst1init_hw_8011239c(gaddr device);
uint32_t sst1init_hw_80112678(gaddr device);
uint32_t sst1init_hw_80112848(uint32_t device);
uint64_t sst1init_hw_80112a3c(float scale, gaddr output);
uint64_t sst1init_hw_801128f0(uint32_t device);
uint64_t sst1init_hw_80107a74(uint64_t device, uint64_t selector,
                              uint32_t row_base, gaddr red_output,
                              gaddr green_output, gaddr blue_output);
void sst1init_hw_80107bb4(uint64_t register_base, uint64_t first_source,
                          uint64_t second_source, uint32_t index);
uint64_t sst1init_hw_80107cb8(uint64_t device);
uint64_t sst1init_hw_80107ecc(uint64_t device, uint64_t descriptor);
uint64_t sst1init_hw_80108168(uint64_t device, uint64_t descriptor,
                              uint64_t index, uint64_t selector,
                              uint32_t stack_flags);
uint64_t sst1init_hw_801082c4(uint64_t device, uint64_t descriptor,
                              uint64_t count, uint64_t output);
uint64_t sst1init_hw_80108430(uint64_t device, uint64_t descriptor);
uint64_t sst1init_hw_8010851c(uint64_t device);
/* sst1init_hw_board.c */
uint64_t sst1init_hw_80108908(uint64_t device, uint64_t info);
uint64_t sst1init_hw_80108994(uint64_t board_code, uint64_t output);
uint64_t sst1init_hw_80108a1c(uint64_t device, uint64_t info);
uint64_t sst1init_hw_8010aa4c(uint64_t device);
uint64_t sst1init_hw_8010ab08(uint64_t device);
uint64_t sst1init_hw_8010da28(void);
uint64_t sst1init_hw_8010db44(uint64_t device, uint64_t resolution, uint64_t refresh, uint64_t unused);
uint64_t sst1init_hw_80111fbc(uint64_t mode);
uint64_t sst1init_hw_801119b0(uint64_t device, uint64_t script);
uint64_t sst1init_hw_80111cd0(uint64_t device);
uint64_t sst1init_hw_801114cc(void);
uint64_t sst1init_hw_8010a7b8(uint64_t master);
uint64_t sst1init_hw_80110d08(void);
uint64_t sst1init_hw_8010cdb8(uint64_t device);

uint64_t sst1init_hw_8010dd50(gaddr device, uint32_t mode, uint32_t device_code,
    uint32_t pipe_count, uint32_t requested_extra, gaddr profile_override,
    uint32_t initialize_display);

#endif

/* ---- sst1init_hw_board2.c (agent w2c_sst_ab54, 2026-11-17) ---- */
#ifndef GLIDE_HW_BOARD2_PROTOTYPES
#define GLIDE_HW_BOARD2_PROTOTYPES
#include <stdint.h>
uint64_t sst1init_hw_8010ab54(uint64_t index, uint64_t reset_boards);
uint64_t sst1init_hw_8010b740(uint64_t device);
#endif
/* ---- end sst1init_hw_board2.c ---- */
