#ifndef GDL_DCS_START_ASYNC_H
#define GDL_DCS_START_ASYNC_H

#include <stdint.h>
#include "gdl_guest.h"

#define DCS_START_ASYNC_ENTRY 0x800D4F2Cu
#define DCS_START_ASYNC_END   0x800D50F8u

#define DCSA_STATE             0x8020E24Cu
#define DCSA_STATE_SAVED       0x8020E250u
#define DCSA_INDEX             0x8020E260u
#define DCSA_COMMAND           0x8020E264u
#define DCSA_RETRY             0x8020E268u
#define DCSA_MODE              0x8020E26Cu
#define DCSA_SERIAL            0x8020E298u
#define DCSA_FILE_SIZE         0x8020E2A4u
#define DCSA_DATA_POINTER      0x8020E2B8u
#define DCSA_QUEUE_STATE       0x8020E2E8u
#define DCSA_SERIAL_SNAPSHOT   0x8020E2F8u
#define DCSA_QUEUE_DESC        0x8020E3C0u
#define DCSA_DESC_CALLBACK     (DCSA_QUEUE_DESC + 0x1Cu)
#define DCSA_DESC_STATE        (DCSA_QUEUE_DESC + 0x20u)
#define DCSA_DESC_CONTROL      (DCSA_QUEUE_DESC + 0x24u)
#define DCSA_SOURCE_ARG        0x8020E488u
#define DCSA_PARAMS            0x8020FCF0u

#define DCSA_PORT_RESET        0xA4A00012u
#define DCSA_PORT_RESET_PHYS   0x04A00012u
#define DCSA_FN_BUSY_DELAY     0x80010F40u
#define DCSA_FN_QIO_ARM        0x800E90F8u
#define DCSA_FN_READ_INIT_DONE 0x800D527Cu
#define DCSA_GLOBAL_BASE       0x80210000u

int32_t DcsStartAsync(uint64_t source, uint64_t control, uint64_t variant,
                      uint64_t count);

#endif
