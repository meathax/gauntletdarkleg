/* MB renderer: the text queue drawn after the scene. */
#include "gdl_fp.h"
#include "mb_tree.h"
#include "libc/gdl_libc.h"

/* Queued text, 0x2C bytes (field offsets from this function). */
#define MB_TEXT_X        0x00 /* int */
#define MB_TEXT_Y        0x04 /* int, 0 at the bottom */
#define MB_TEXT_INT21C   0x08 /* float: the integer text parameter G_MB_TEXT_INT_21C */
#define MB_TEXT_STRING   0x0C /* gaddr into G_MB_TEXT_POOL */
#define MB_TEXT_SCALE    0x10 /* float[4]: x scale base, x scale, y scale base, y scale */
#define MB_TEXT_WORD20   0x20 /* G_MB_TEXT_204037C */
#define MB_TEXT_COLOUR   0x24 /* u32 */
#define MB_TEXT_S16_224  0x28 /* u16: G_MB_TEXT_S16_224 */
#define MB_TEXT_S16_218  0x2A /* u16: G_MB_TEXT_S16_218 */

/* 0x800AE0C0
 * Queue a string at (x, y) in the 512 x 384 design space with the current
 * text parameters.  x < 0 centres the string on -x; y < 0 counts from the
 * top (y + 384).  Returns the queue entry, or 0 when the queue or the string
 * pool is full or the position is off screen. */
gaddr mb_tree_800ae0c0(int32_t x, int32_t y, gaddr text)
{
    GDL_SAVED_OWN(0x007F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 (saved_width_own.py) */
    int32_t size;
    uint32_t count;
    gaddr entry, copy;
    uint8_t *e;
    uint32_t colour;
    uint16_t s224, s218;
    float int21c;

    if (GVAR(int32_t, G_MB_TEXT_COUNT) >= MB_TEXT_QUEUE_MAX)
        return 0;
    size = (int32_t)gdl_strlen(GPTR(const char, text)) + 1;
    if (GVAR(int32_t, G_MB_TEXT_POOL_USED) + size >= 0xFFF)
        return 0;
    if (x < 0) {
        int32_t width = (int32_t)gdl_call_i4(FN_MB_TEXT_WIDTH, text, 0, 0, 0);
        x = -x - (width >> 1);
    }
    if (y < 0)
        y += 0x180;
    if ((uint32_t)y >= 0x180 || (uint32_t)x >= 0x200)
        return 0;

    count = GVAR(uint32_t, G_MB_TEXT_COUNT);
    entry = G_MB_TEXT_QUEUE + count * 0x2Cu;
    e = GPTR(uint8_t, entry);
    copy = (gaddr)GVAR(int32_t, G_MB_TEXT_POOL_USED) + G_MB_TEXT_POOL;
    *(gaddr *)(e + MB_TEXT_STRING) = copy;
    GVAR(uint32_t, G_MB_TEXT_COUNT) = count + 1;
    colour = GVAR(uint32_t, G_MB_TEXT_COLOUR);
    s224 = GVAR(uint16_t, G_MB_TEXT_S16_224);
    s218 = GVAR(uint16_t, G_MB_TEXT_S16_218);
    int21c = (float)GVAR(int32_t, G_MB_TEXT_INT_21C);
    *(int32_t *)(e + MB_TEXT_X) = x;
    *(int32_t *)(e + MB_TEXT_Y) = y;
    *(float *)(e + MB_TEXT_INT21C) = int21c;
    *(uint32_t *)(e + MB_TEXT_WORD20) = 0;
    *(float *)(e + MB_TEXT_SCALE + 8) = 1.0f;
    *(float *)(e + MB_TEXT_SCALE + 0) = 1.0f;
    *(float *)(e + MB_TEXT_SCALE + 12) = 1.0f;
    *(float *)(e + MB_TEXT_SCALE + 4) = 1.0f;
    *(uint16_t *)(e + MB_TEXT_S16_218) = s218;
    *(uint32_t *)(e + MB_TEXT_COLOUR) = colour;
    *(uint16_t *)(e + MB_TEXT_S16_224) = s224;
    gdl_strcpy(GPTR(char, copy), GPTR(const char, text));
    GVAR(int32_t, G_MB_TEXT_POOL_USED) += size;
    return entry;
}

/* 0x800ADF08
 * Queue a string like mb_tree_800ae0c0, but with the current text scales and
 * the parameter G_MB_TEXT_204037C, and with a message when the queue or the
 * string pool is full. */
gaddr MBDrawTextQueue(int32_t x, int32_t y, gaddr text)
{
    GDL_SAVED_OWN(0x003F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 (saved_width_own.py) */
    int32_t size, count;
    gaddr entry, copy;
    uint8_t *e;
    float xscale, yscale, xbase, ybase, int21c;
    uint32_t word20, colour;
    uint16_t s224, s218;

    count = GVAR(int32_t, G_MB_TEXT_COUNT);
    if (count >= MB_TEXT_QUEUE_MAX) {
        gdl_call_i4(FN_DEBUG_PRINTF, 0x80133A2Cu, (uint32_t)count, 0, 0); /* "TOO MANY DRAWTEXT MESSAGES: %d" */
        return 0;
    }
    size = (int32_t)gdl_strlen(GPTR(const char, text)) + 1;
    if (GVAR(int32_t, G_MB_TEXT_POOL_USED) + size >= 0xFFF) {
        gdl_call_i4(FN_DEBUG_PRINTF, 0x80133A4Cu, (uint32_t)(GVAR(int32_t, G_MB_TEXT_POOL_USED) + size), 0, 0); /* "TOO MANY DRAWTEXT CHARACTERS: %d" */
        return 0;
    }
    if (x < 0) {
        int32_t width = (int32_t)gdl_call_i4(FN_MB_TEXT_WIDTH, text, 0, 0, 0);
        x = -x - (width >> 1);
    }
    if (y < 0)
        y += 0x180;
    if ((uint32_t)y >= 0x180 || (uint32_t)x >= 0x200)
        return 0;

    count = GVAR(int32_t, G_MB_TEXT_COUNT);
    xscale = GVAR(float, G_MB_TEXT_XSCALE);
    yscale = GVAR(float, G_MB_TEXT_YSCALE);
    s218 = GVAR(uint16_t, G_MB_TEXT_S16_218);
    entry = G_MB_TEXT_QUEUE + (uint32_t)count * 0x2Cu;
    e = GPTR(uint8_t, entry);
    copy = (gaddr)GVAR(int32_t, G_MB_TEXT_POOL_USED) + G_MB_TEXT_POOL;
    *(gaddr *)(e + MB_TEXT_STRING) = copy;
    GVAR(int32_t, G_MB_TEXT_COUNT) = count + 1;
    word20 = GVAR(uint32_t, G_MB_TEXT_204037C);
    xbase = GVAR(float, G_MB_TEXT_XSCALE_BASE);
    ybase = GVAR(float, G_MB_TEXT_YSCALE_BASE);
    colour = GVAR(uint32_t, G_MB_TEXT_COLOUR);
    s224 = GVAR(uint16_t, G_MB_TEXT_S16_224);
    int21c = (float)GVAR(int32_t, G_MB_TEXT_INT_21C);
    *(int32_t *)(e + MB_TEXT_X) = x;
    *(int32_t *)(e + MB_TEXT_Y) = y;
    *(float *)(e + MB_TEXT_INT21C) = int21c;
    *(float *)(e + MB_TEXT_SCALE + 4) = xscale;
    *(float *)(e + MB_TEXT_SCALE + 12) = yscale;
    *(uint16_t *)(e + MB_TEXT_S16_218) = s218;
    *(uint32_t *)(e + MB_TEXT_WORD20) = word20;
    *(float *)(e + MB_TEXT_SCALE + 0) = xbase;
    *(float *)(e + MB_TEXT_SCALE + 8) = ybase;
    *(uint32_t *)(e + MB_TEXT_COLOUR) = colour;
    *(uint16_t *)(e + MB_TEXT_S16_224) = s224;
    gdl_strcpy(GPTR(char, copy), GPTR(const char, text));
    GVAR(int32_t, G_MB_TEXT_POOL_USED) += size;
    return entry;
}
