/* Block copy / fill used by the OS layer and the game.  The originals are
 * hand-written assembly that moves 8-, 4- or 2-byte units when the pointers
 * are aligned for them and single bytes otherwise. */
#include "gdl_os.h"

/* 0x800CD7F4
 * Forward copy, lowest address first, so an overlapping copy to a higher
 * address smears the source (this is memcpy, not memmove).
 *
 * The wide-unit paths of the original need no separate treatment: a unit of
 * U bytes is only used when both addresses are multiples of U, so the two
 * regions are then at least U bytes apart and copying U bytes at a time gives
 * the same bytes as copying one at a time.  The negative controls in
 * tools/decomp_verify/mutation_check.py confirmed this.
 *
 * A count <= 0 copies nothing.  (On the original a negative count with
 * aligned pointers runs off the end of memory; that case is not reproduced.) */
void *OsMemcpy(void *dst, const void *src, int32_t n)
{
    uint8_t *d = (uint8_t *)dst;
    const uint8_t *s = (const uint8_t *)src;
    for (; n > 0; n--)
        *d++ = *s++;
    return dst;
}

/* 0x800CD8D0
 * Fill with the low byte of c.  A count <= 0 stores nothing (same remark as
 * for OsMemcpy about negative counts with an aligned pointer). */
void *OsMemset(void *dst, int32_t c, int32_t n)
{
    uint8_t *d = (uint8_t *)dst;
    for (; n > 0; n--)
        *d++ = (uint8_t)c;
    return dst;
}
