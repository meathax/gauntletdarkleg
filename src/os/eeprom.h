#ifndef GDL_OS_EEPROM_H
#define GDL_OS_EEPROM_H

#include <stdint.h>

uint32_t eeprom_decimal_digits(int64_t value);
int64_t eeprom_boot_post(void);
int64_t eeprom_update_bit(uint64_t bit);
int64_t eeprom_update_slot(uint64_t slot);

uint32_t eeprom_update_pending(void);
int64_t eeprom_clear_slot(uint64_t slot);
uint32_t eeprom_clear_slots(void);

uint64_t eeprom_schedule_update(void);

uint32_t eeprom_work_status(void);
int64_t eeprom_service_update(void);

int64_t eeprom_decode_record(uint64_t offset, uint64_t output, int64_t length);

uint64_t eeprom_write_step(void);

uint32_t eeprom_begin_record(void);

uint32_t eeprom_load_audits(uint64_t clear);
int64_t eeprom_read_audit(uint64_t group, uint64_t field);
uint64_t eeprom_write_audit(uint64_t group, uint64_t field, uint64_t value);
int64_t eeprom_halve_audit(uint64_t group);
int64_t eeprom_clear_audit(uint64_t group);

int64_t eeprom_read_field(uint64_t index);
int64_t eeprom_write_field(uint64_t index, uint64_t input);
int64_t eeprom_add_field(uint64_t index, uint64_t delta);
int64_t eeprom_add_field_capped(uint64_t index, int64_t delta);

int64_t eeprom_add_audit(uint64_t group, uint64_t field, uint64_t delta);
int64_t eeprom_count_sample(uint64_t group, uint64_t sample);
int64_t eeprom_open_slot(uint64_t slot, uint64_t length_out);
uint32_t eeprom_load_slots(uint64_t clear);
int64_t eeprom_accumulate_sample(uint64_t bank, int64_t index, uint64_t value);
int64_t eeprom_clear_sample(uint64_t bank, int64_t index);
int64_t eeprom_sample_count(uint64_t bank, int64_t index);
int64_t eeprom_sample_average(uint64_t bank, int64_t index);
uint32_t eeprom_load_sample_banks(uint64_t clear);
int64_t eeprom_delay_callback(void);
int64_t eeprom_histogram_text(uint64_t group, uint64_t buffer, int64_t size, uint64_t largest_out,
                              uint32_t median_out, uint32_t bar);
int64_t eeprom_histogram_line(uint64_t line, uint64_t buffer, uint64_t size);
int64_t eeprom_read_slot_blocking(uint64_t slot);

#endif
