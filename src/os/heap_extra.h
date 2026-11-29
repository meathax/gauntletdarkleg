#ifndef GDL_HEAP_EXTRA_H
#define GDL_HEAP_EXTRA_H
#include "os/gdl_os.h"
_Noreturn void HeapFatal(gaddr message); /* 0x800CDA18: deliberate break and loop */
int32_t OsTextSegment(gaddr state, gaddr text, int32_t length); /* 0x800CE9BC */
int32_t OsTextFormat(int32_t x, int32_t y, int32_t color, gaddr format, gaddr args); /* 0x800CEAF0 */
uint32_t OsLfsrStep(gaddr state); /* 0x800CD7D0 */
void OsFreeDefaultR(gaddr ptr); /* 0x800CE2E8 */
#endif
