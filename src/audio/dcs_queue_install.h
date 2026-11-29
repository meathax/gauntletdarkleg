#ifndef GDL_DCS_QUEUE_INSTALL_H
#define GDL_DCS_QUEUE_INSTALL_H

#include <stdint.h>

#define DCS_QUEUE_INSTALL_ENTRY        0x800D66D4u
#define DCS_QUEUE_INSTALL_END_EXCLUSIVE 0x800D677Cu

/* Install an I/O queue node using the DCS transfer cursor and table. */
uint64_t DcsQueueInstall(uint64_t queue_node);

#endif
