/* Operator self-test screens (modules selftest_menu 0x800C9314..0x800CA84C, memory_tests 0x800E1A50..0x800E7CE0,
 * fsys_tests 0x800F04D8..0x800F1DDC).  Reached from the test switch: a text-mode menu system on the debug
 * display (the 'video_800dfxxx' routines write characters into the operator text screen), the RAM / NVRAM
 * tests and the file-system test.  The text and timing routines are other modules' guest code and are
 * bridged (gdl_call_i4); the switch read routine 0x800E7DD4 returns the latched switch bits. */
#ifndef GDL_DEBUG_H
#define GDL_DEBUG_H
#include <stdint.h>
#include "gdl_guest.h"

/* ---- globals ---- */
#define G_TEXT_ROWS 0x8021D31Cu    /* int32: rows of the operator text screen */
#define G_TEXT_COLS 0x8021D324u    /* int32: columns of the operator text screen */
#define G_ST_TICKS 0x8021D294u     /* int32: tick counter (60 Hz), g_ide_8021d294 */
#define G_ST_FLAGS 0x8021D290u     /* u32: self-test flags (0x10: secret menu items shown, 0x400: file test running) */
#define G_ST_LINE 0x8020D7B0u      /* int32: text line the next prompt goes on (0 = unset, bottom line - 1) */
#define G_ST_DEPTH 0x8020D7B4u     /* int32: menu nesting depth */
#define G_ST_LAST_TICK 0x8020D7B8u /* int32: ticks at the last StTestButtonPoll */
#define G_ST_HELD 0x8020D7A8u      /* u32: ticks the test button has been held */
#define G_ST_RELEASED 0x8020D7ACu  /* u32: ticks the test button has been released */
#define G_ST_SWCFG 0x8013DDFCu     /* u32 const: switch configuration (0x101: P1/P2 joystick up/down as one switch) */
#define G_ST_GAMEINFO 0x8021D2CCu  /* gaddr: pointer to the game record (+0 entry point, +0xC name string) */
#define G_ST_HOOKMAGIC 0x80126178u /* u32: 0xFEEBF00D when the hook list below is valid */
#define G_ST_HOOKLIST 0x8012617Cu  /* gaddr: head of the debugger's hook list */
#define G_ST_HOOKS 0x8013DEDCu     /* the built-in hook list: {name, function, next} records */
#define G_ROM_VERSION 0xBFC00030u  /* boot ROM word: address of the EPROM version string + 0x30 */

#define G_MEM_COLS 0x80212A60u     /* int32: words per dump line */
#define G_MEM_ROWS 0x80212A64u     /* int32: dump lines */
#define G_MEM_BYTES 0x80212A68u    /* int32: bytes in the dump window */
#define G_MENU_COPY 0x80212A78u    /* the memory-test menu: 6 option records of 10 words, copied from the ROM table 0x8014C6C8 */
#define G_MENU_COPY_VALUES 0x80212AF0u
#define G_MENU_COPY_LOOPS 0x80212B18u
#define G_ST_FSYS_STATE 0x802139F8u /* u32: file-system test progress (1 = disk checked) */
#define G_ST_FSYS_TEXTPOS 0x80214514u /* int32: saved text cursor of the file-system test */

uint32_t gdl_hw_read32(gaddr addr); /* a word load from hardware memory (the boot ROM) */

/* ---- other modules' guest routines (bridged) ---- */
#define FN_TEXT_AT 0x800DF8A8u          /* video_800df8a8(x, y, text, attr): x = -1 centres; sets the text cursor after it */
#define FN_TEXT_AT_ALT 0x800DF4FCu      /* video_800df4fc(x, y, text, attr): the same in the alternate (blink) plane */
#define FN_TEXT_CONT 0x800DF4D4u        /* video_800df4d4(text, attr): text at the cursor */
#define FN_TEXT_CLEAR 0x800DF334u       /* video_800df334(x, y, width): blank a run of characters */
#define FN_TEXT_DEC_AT 0x800DF69Cu      /* video_800df69c(x, y, value, digits, pad, attr): decimal number (pad and attr are stack arguments) */
#define FN_TEXT_DEC 0x800DF6FCu         /* video_800df6fc(value, digits, pad, attr): decimal number at the cursor */
#define FN_TEXT_HEX_AT 0x800DF734u      /* video_800df734(x, y, value, digits, pad, attr): hexadecimal number (pad and attr are stack arguments) */
#define FN_TEXT_HEX 0x800DF794u         /* video_800df794(value, digits, pad, attr): hexadecimal number at the cursor */
#define FN_TEXT_CHAR 0x800DFDECu        /* video_800dfdec(x, y, char, attr): one character */
#define FN_TEXT_WIDTH 0x800DF5C8u       /* strlen_800df5c8(text, attr): width of a string */
#define FN_TEXT_CURSOR 0x800DF2CCu      /* video_800df2cc(pos): cursor position get (0) / set */
#define FN_TIME_DELAY 0x800DD944u       /* timekeeper_800dd944(ticks) */
#define FN_FRAME_WAIT 0x800DD9B4u       /* timekeeper_800dd9b4(): wait for the next frame */
#define FN_SWITCHES 0x800E7DD4u         /* kernel_sync_800e7dd4(clear): latched switch bits (see StSwitchBits) */
#define FN_SWITCHES2 0x800E7DF4u        /* kernel_sync_800e7df4(clear): the second switch word */
#define FN_VIDEO_RESET1 0x800DE48Cu     /* video_SstColorBuff_e48c() */
#define FN_VIDEO_RESET2 0x800DE544u     /* video_800de544() */
#define FN_VIDEO_800DE0F8 0x800DE0F8u
#define FN_TIMEKEEPER_D808 0x800DD808u  /* timekeeper_800dd808(v): swaps a timekeeper state word */
#define FN_STMAIN_D818 0x800DD818u
#define FN_TIMEKEEPER_D1E0 0x800DD1E0u
#define FN_TIMEKEEPER_D20C 0x800DD20Cu
#define FN_TIMEKEEPER_D944 0x800DD944u
#define FN_IOASIC_1540 0x800D1540u
#define FN_IOASIC_30E8 0x800D30E8u
#define FN_IOASIC_1A30 0x800D1A30u
#define FN_DCS_A494 0x800DA494u
#define FN_STARTUP_10F40 0x80010F40u    /* startup_80010f40(n): short busy delay */
#define FN_STARTUP_116D0 0x800116D0u    /* startup_800116d0(text): error halt */
#define FN_STARTUP_111C8 0x800111C8u    /* startup_800111c8(v): swaps the interrupt-enable state */
#define FN_BOOTPOST 0x800CCA4Cu
#define FN_HEXSTR 0x800CD4D8u           /* runtime_lib_800cd4d8(value, buf, digits, 0): hexadecimal text */
#define FN_DECSTR 0x800CD544u           /* runtime_lib_800cd544(value, buf, digits, 0): decimal text */
#define FN_STACK_SIZE 0x800CE444u       /* heap_StackSize_e444(0) */
#define FN_HEAP_INIT 0x800CE5F4u
#define FN_ALLOC_MAX 0x800CE180u        /* runtime_lib_800ce180(&got, size): largest block up to size */
#define FN_FREE_800CE160 0x800CE160u
#define FN_ALLOC_800CE120 0x800CE120u
#define FN_MEMSET 0x800CD8D0u
#define FN_EEPROM_READ 0x800CAF68u
#define FN_ERRMSG 0x800F1DDCu           /* qio_errmsg(status, buf, size) */
#define FN_BRAM_HELPER 0x80011EBCu      /* StBramEraseTest_helper_1ebc(&result) */

/* ---- call helpers ---- */
static inline void TextAt(int32_t x, int32_t y, gaddr s, uint32_t attr) { gdl_call_i4(FN_TEXT_AT, (uint32_t)x, (uint32_t)y, s, attr); }
static inline void TextAtAlt(int32_t x, int32_t y, gaddr s, uint32_t attr) { gdl_call_i4(FN_TEXT_AT_ALT, (uint32_t)x, (uint32_t)y, s, attr); }
static inline void TextCont(gaddr s, uint32_t attr) { gdl_call_i4(FN_TEXT_CONT, s, attr, 0, 0); }
static inline void TextClear(int32_t x, int32_t y, int32_t width) { gdl_call_i4(FN_TEXT_CLEAR, (uint32_t)x, (uint32_t)y, (uint32_t)width, 0); }
static inline void TextDecAt(int32_t x, int32_t y, uint32_t v, uint32_t digits, uint32_t pad, uint32_t attr)
{
    gdl_guest_regs r = { { (uint32_t)x, (uint32_t)y, v, digits } };
    r.stack[0] = pad;
    r.stack[1] = attr;
    r.stack_words = 2;
    gdl_guest_call(FN_TEXT_DEC_AT, &r);
}
static inline void TextDec(uint32_t v, uint32_t digits, uint32_t pad, uint32_t attr) { gdl_call_i4(FN_TEXT_DEC, v, digits, pad, attr); }
static inline void TextHexAt(int32_t x, int32_t y, uint32_t v, uint32_t digits, uint32_t pad, uint32_t attr)
{
    gdl_guest_regs r = { { (uint32_t)x, (uint32_t)y, v, digits } };
    r.stack[0] = pad;
    r.stack[1] = attr;
    r.stack_words = 2;
    gdl_guest_call(FN_TEXT_HEX_AT, &r);
}
static inline void TextHex(uint32_t v, uint32_t digits, uint32_t pad, uint32_t attr) { gdl_call_i4(FN_TEXT_HEX, v, digits, pad, attr); }
static inline void TextChar(int32_t x, int32_t y, uint32_t ch, uint32_t attr) { gdl_call_i4(FN_TEXT_CHAR, (uint32_t)x, (uint32_t)y, ch, attr); }
static inline int32_t TextWidth(gaddr s, uint32_t attr) { return (int32_t)gdl_call_i4(FN_TEXT_WIDTH, s, attr, 0, 0); }
static inline void TimeDelay(uint32_t ticks) { gdl_call_i4(FN_TIME_DELAY, ticks, 0, 0, 0); }
static inline void FrameWait(void) { gdl_call_i4(FN_FRAME_WAIT, 0, 0, 0, 0); }
static inline uint32_t SwitchBits(uint32_t clear) { return gdl_call_i4(FN_SWITCHES, clear, 0, 0, 0); }
static inline uint32_t Switch2Bits(uint32_t clear) { return gdl_call_i4(FN_SWITCHES2, clear, 0, 0, 0); }

#endif
