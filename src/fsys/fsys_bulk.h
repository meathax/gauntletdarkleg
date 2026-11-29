#ifndef GDL_FSYS_BULK_H
#define GDL_FSYS_BULK_H

#include <stdint.h>
#include "gdl_guest.h"

/* Sorted FSYS name-table helpers. */
void fsys_800ec5c0(gaddr table, gaddr node);
gaddr fsys_800ec63c(gaddr table, gaddr name);
int32_t fsys_800ed5a8(gaddr stats);
void fsys_800edf58(gaddr request);
void fsys_800edf90(uint32_t status, gaddr request);
void fsys_800ee004(gaddr request);
void fsys_800ee510(gaddr request);
uint32_t fsys_lseek(gaddr request, uint32_t offset, uint32_t origin);
void fsys_800efdf0(gaddr request);
void fsys_800efbb0(gaddr request, uint32_t unused_a1, uint32_t output,
                   uint32_t length, uint32_t search_mode, uint32_t flags);
void fsys_800ef8dc(gaddr request);
uint32_t fsys_800ef940(gaddr request);
void fsys_800efaf8(gaddr request);
uint32_t fsys_800ee41c(uint32_t arg0, uint32_t arg1, gaddr progress_callback);
uint32_t fsys_800ee4d8(uint32_t arg0, uint32_t arg1, gaddr callback);
uint32_t fsys_800ee4f4(uint32_t arg0, uint32_t arg1);
uint32_t fsys_800f02d4(gaddr input, gaddr request);
void fsys_800ef834(gaddr request);
uint32_t fsys_800effe0(gaddr file, gaddr request);
uint32_t fsys_800f0010(gaddr file, gaddr request);
void fsys_800f0088(gaddr file);
void fsys_FsysMaxOpen_00f4(void); /* 0x800F00F4 */

/* Search a directory's two-word records and publish the matching record. */
void fsys_800f0290(uint32_t id, gaddr directory);

#endif
