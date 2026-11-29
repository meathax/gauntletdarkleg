/* IDE qualified-12 declarations; the module claim remains 0x800F2A0C..0x800F6E28. */
#ifndef GDL_FSYS_IDE_H
#define GDL_FSYS_IDE_H

#include <stdint.h>
#include "gdl_guest.h"
#define G_IDE_DRIVE_HANDLE 0x80214534u /* original SW at 0x800F2C30 */

void ide_800f69a4(void);                           /* 0x800F69A4 */
uint64_t ide_800f69d0(uint32_t command);           /* 0x800F69D0 */
uint64_t ide_800f6a98(gaddr value_out);             /* 0x800F6A98 */
uint64_t ide_800f6b60(uint32_t value);             /* 0x800F6B60 */
uint64_t ide_800f6ba0(gaddr bytes_out);             /* 0x800F6BA0 */
uint64_t ide_800f6c10(gaddr bytes);                 /* 0x800F6C10 */
uint64_t ide_800f6c7c(gaddr bytes_out);             /* 0x800F6C7C */
uint64_t ide_800f6d2c(uint32_t value, gaddr status_out); /* 0x800F6D2C */
uint64_t ide_800f6da0(uint32_t value_a, uint32_t value_b); /* 0x800F6DA0 */
uint64_t ide_800f507c(gaddr controller);             /* 0x800F507C */
uint64_t ide_800f50fc(gaddr controller, gaddr output, int32_t sectors); /* 0x800F50FC */
uint64_t ide_800f51e0(gaddr controller, gaddr input, int32_t sectors); /* 0x800F51E0 */

void ide_800f4e04(gaddr request); /* 0x800F4E04 */
void ide_800f4ea0(gaddr callback); /* 0x800F4EA0 */
uint32_t ide_800f4f0c(gaddr request); /* 0x800F4F0C */

void ide_800f4fac(gaddr request);
uint32_t ide_800f4dd0(gaddr request);             /* 0x800F4DD0 */
uint32_t ide_800f4e64(gaddr request, uint32_t value); /* 0x800F4E64 */
uint32_t ide_800f5040(gaddr request, uint32_t value); /* 0x800F5040 */
void ide_800f4c54(gaddr request); /* 0x800F4C54 */
uint64_t ide_800f5b70(uint32_t mask, uint32_t title); /* 0x800F5B70 */
uint64_t ide_800f5f20(void); /* 0x800F5F20 */
uint32_t ide_800f5e18(uint32_t unused, uint32_t timeout, uint32_t status); /* 0x800F5E18 */
void ide_800f5ebc(uint32_t start, uint32_t end); /* 0x800F5EBC */
void ide_800f5ee0(void);                         /* 0x800F5EE0 */
void ide_800f3384(uint32_t key); /* 0x800F3384 */

uint32_t ide_800f2bd8(void); /* 0x800F2BD8 */

void ide_800f33c8(uint32_t callback, gaddr qio, gaddr context); /* 0x800F33C8 */

uint64_t ide_800f2c10(void); /* 0x800F2C10 */

#include <stdbool.h>
#define G_IDE_BATCH_FREE       0x80214528u /* gaddr: head of free 0x40-byte batches */
#define G_IDE_BATCH_CAPACITY   0x8021452Cu /* int32: number of batches owned by the pool */
#define G_IDE_BATCH_IN_USE     0x80214530u /* int32: number of batches checked out */
bool ide_800f2b78(gaddr batch);

void ide_800f2fd4(gaddr qio);
int32_t ide_800f345c(uint32_t callback, gaddr transfer, gaddr controller, uint32_t completion);
uint64_t ide_800f2e3c(gaddr device, uint32_t offset, uint8_t value);
void ide_800f3530(gaddr qio);
#define G_IDE_POOL 0x8021D2ACu
gaddr ide_IdeHdioBatch_2a0c(void);
/* Existing declaration in src/fsys/ide.h; no signature change. */
/* The native scheduler can resume this leaf at any interruptible instruction. */
uint64_t ide_800f2ddc(gaddr device); /* 0x800F2DDC */

uint32_t ide_800f4b60(gaddr list); /* 0x800F4B60 */

uint32_t ide_800f4ad8(gaddr request, uint32_t command); /* 0x800F4AD8 */
uint32_t ide_800f4a00(gaddr request); /* 0x800F4A00 */

uint32_t ide_800f2fb4(gaddr controller); /* 0x800F2FB4 */

void ide_800f4bc0(gaddr request); /* 0x800F4BC0 */
gaddr ide_800f4100(gaddr request); /* 0x800F4100 */
gaddr ide_800f4588(gaddr request); /* 0x800F4588 */
uint32_t ide_800f495c(gaddr request, uint32_t bytes, gaddr buffer); /* 0x800F495C */
uint64_t ide_800f4654(gaddr request, uint64_t entry_a2, uint64_t entry_a3); /* 0x800F4654 */
uint64_t ide_800f4878(gaddr request); /* 0x800F4878 */
uint64_t ide_800f47c0(uint64_t request, uint64_t arg1, uint64_t arg2, uint64_t arg3); /* 0x800F47C0 */
/* src/fsys/ide.h */
uint32_t ide_800f4358(gaddr request, uint32_t arg1, uint32_t arg2, uint32_t arg3); /* 0x800F4358 */

#include <stdint.h>
#include "gdl_guest.h"

uint64_t ide_800f4410(gaddr request);

uint64_t ide_800f41cc(gaddr request);

#include "fsys/ide.h"

uint64_t ide_800f44e4(gaddr request, uint32_t arg1, uint32_t arg2);

uint64_t ide_800f2f04(void);

uint64_t ide_800f30b0(gaddr request, gaddr transfer, uint64_t mode);

uint64_t ide_800f3174(gaddr controller, gaddr request);

uint64_t ide_800f3590(gaddr qio, uint32_t entry_a1, uint32_t entry_a2, uint32_t entry_a3); /* 0x800F3590 */
uint64_t ide_800f52c8(gaddr controller, gaddr output); /* 0x800F52C8 */
uint64_t ide_800f5458(uint32_t drive_index, gaddr drive); /* 0x800F5458 */
uint64_t ide_800f570c(void); /* 0x800F570C */
uint64_t ide_800f5688(void); /* 0x800F5688 */
#endif
