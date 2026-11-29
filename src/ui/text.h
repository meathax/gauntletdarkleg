/* Module "text" (0x8004BE5C .. 0x8004CE88, link order): the game's fonts and
 * its message text.
 *
 * Fonts: thirteen named fonts ("font8x8" .. "kanji20a") plus one extra slot
 * (13) are loaded from /d0/fonts (or /d0/fonts_lr, the low-resolution set,
 * for fonts that have one while the low-resolution flag is set) and handed to
 * the renderer (MBFontAdd).
 *
 * Messages: english.rom / japanese.rom is a resource directory
 * (math/gdl_math.h, ResDir) with six blocks:
 *   FONT  TextFont[]     names of the fonts the messages use, bound to font slots
 *   TEXT  char[]         all strings, NUL terminated
 *   TOFF  int32[]        offset in TEXT of each string
 *   STRS  TextMessage[]  a message: a run of strings (lines) in TOFF, a font and a scale
 *   LOFF  int32[]        message numbers of the lists
 *   LIST  TextList[]     a list: a run of message numbers in LOFF
 * The value word of each block (ResDirGet) is kept as its element count.
 *
 * Drawing: TextDraw queues one string in the renderer's text queue
 * (engine/mb_tree.h, MBDrawTextQueue) with a font, colour and scale, an
 * optional drop shadow and optional vertical centring.  The DrawStringText
 * family formats a message with printf arguments and draws it.
 *
 * Variable arguments: TextPrintf, TextPrintfScaled, DrawStringText and
 * DrawStringTextMLines take printf arguments.  The original passes the
 * address of its caller's stack argument area to vsprintf, so the C versions
 * name only the fixed arguments; the variable ones are read by the guest
 * vsprintf from the caller's argument area (the stack words after the last
 * fixed argument), which these functions reach through their guest frame
 * (gdl_guest_frame).  A C caller must therefore place them there, as the
 * guest caller does.
 *
 * Structures are proposed for gdl_structs.h; [C] = used by the verified code
 * of this module, [I] = inferred from its use elsewhere or from the data. */
#ifndef GDL_UI_TEXT_H
#define GDL_UI_TEXT_H
#include <stdint.h>
#include <stddef.h>
#include "gdl_guest.h"
#include "gdl_structs.h"

/* ---- message file records ---- */
typedef struct TextFont {    /* FONT block, stride 0x14 */
    char name[0x10];         /* +00 [C] font name, compared with G_FONT_NAMES */
    int32_t slot;            /* +10 [C] font slot (index into G_FONT_NAMES; 0 when the name is unknown) */
} TextFont;
GDL_OFFSET(TextFont, slot, 0x10);
GDL_SIZE(TextFont, 0x14);

typedef struct TextMessage { /* STRS block, stride 0x14 */
    int32_t lines;           /* +00 [C] number of strings */
    int32_t first;           /* +04 [C] index in TOFF of the first string */
    int32_t font;            /* +08 [C] index in FONT of the message font (negative: none) */
    float scale;             /* +0C [C] size; multiplied by the global text scale */
    float aspect;            /* +10 [C] height / width factor */
} TextMessage;
GDL_OFFSET(TextMessage, first, 0x04); GDL_OFFSET(TextMessage, font, 0x08);
GDL_OFFSET(TextMessage, scale, 0x0C); GDL_OFFSET(TextMessage, aspect, 0x10);
GDL_SIZE(TextMessage, 0x14);

typedef struct TextList {    /* LIST block, stride 8 */
    int32_t count;           /* +00 [C] number of messages */
    int32_t first;           /* +04 [C] index in LOFF of the first message number */
} TextList;
GDL_SIZE(TextList, 0x08);

/* ---- font flags (third argument of TextDraw; the low byte is the font slot) ---- */
#define TEXT_FONT_MASK   0xFFu
#define TEXT_SHADOW      0x100u  /* draw a drop shadow in G_TEXT_SHADOW_COLOUR first, 2 pixels up-left, 1.18 times larger */
#define TEXT_LOWRES_MODE 0x200u  /* draw with renderer text parameter G_MB_TEXT_S16_218 = 0x10; set automatically for low-resolution fonts */
#define TEXT_VCENTRE     0x1000u /* in the y argument: y is the centre line, not the top */

#define TEXT_FONT_COUNT  13      /* named fonts; slot 13 is loaded by FontLoadExtra */
#define TEXT_MLINES_MAX  8       /* DrawStringTextMLines draws at most this many lines */

/* ---- globals ---- */
#define G_LOWRES        0x8021CC7Cu /* int: non-zero = low-resolution display, use fonts_lr where available [I] */
#define G_TEXT_LANGUAGE      0x8021CBFCu /* int: 1 = Japanese messages (japanese.rom), otherwise English [I] */
#define G_FONT_NAMES         0x80154250u /* const gaddr[13]: font names ("font8x8", "8Hi_fonts5", ...) */
#define G_FONT_SPACE_WIDTH   0x80154284u /* const int32[13]: second argument of MBFontAdd per font (8, 8, 4, ...) [I] */
#define G_FONT_HAS_LOWRES    0x801542B8u /* const int32[14]: 1 = the font has a fonts_lr version */
#define G_FONTS              0x80191D70u /* gaddr[14]: loaded font file per slot */
#define G_TEXT_SHADOW_COLOUR 0x80191DA8u /* u32: colour of drop shadows */
#define G_FONTS_LOADED       0x80158CE0u /* int: 1 once FontLoadAll has run */
#define G_TEXT_SCALE         0x801542F0u /* float: global message scale (1.0) */
#define G_TEXT_SCALE_SAVED   0x801542F4u /* float: previous value, for TextPopScale */

#define G_TEXT_RESDIR        0x8022BB40u /* ResDir: handle of the loaded message file */
#define G_TEXT_LOFF_COUNT    0x8021CDE0u /* int32: LOFF entries */
#define G_TEXT_DATA_SIZE     0x8021CDE4u /* int32: TEXT bytes */
#define G_TEXT_FONTS         0x8021CDE8u /* gaddr: TextFont[] (FONT) */
#define G_TEXT_MESSAGE_COUNT 0x8021CDECu /* int32: STRS entries */
#define G_TEXT_FONT_COUNT    0x8021CDF0u /* int32: FONT entries */
#define G_TEXT_LISTS         0x8021CDF4u /* gaddr: TextList[] (LIST) */
#define G_TEXT_TOFF_COUNT    0x8021CDF8u /* int32: TOFF entries */
#define G_TEXT_LIST_MSGS     0x8021CDFCu /* gaddr: int32[] (LOFF) */
#define G_TEXT_MESSAGES      0x8021CE00u /* gaddr: TextMessage[] (STRS) */
#define G_TEXT_OFFSETS       0x8021CE04u /* gaddr: int32[] (TOFF) */
#define G_TEXT_LIST_COUNT    0x8021CE08u /* int32: LIST entries */
#define G_TEXT_DATA          0x8021CE0Cu /* gaddr: char[] (TEXT) */

#define G_TEXT_PRINT_BUF     0x8022BAF0u /* char[0x50]: output of the printf-style drawers */
#define G_TEXT_MLINES_SRC    0x8022BB50u /* char[0x200]: lines of a message joined with '\n' (DrawStringTextMLines) */
#define G_TEXT_MLINES_BUF    0x8022BD50u /* char[]: the joined lines after formatting */

#define PLAYER_TEXT_960      0x960u      /* player record field cleared by TextInit [I] */

/* ---- strings in the executable ---- */
#define STR_FNT_FORMAT    0x8012A9C4u /* "%s.fnt" */
#define STR_FONTS_LR      0x8012A9CCu /* "fonts_lr" */
#define STR_FONTS         0x8012A9D8u /* "fonts" */
#define STR_TEXT_DIR      0x8012A9E0u /* "text" */
#define STR_JAPANESE_ROM  0x8012A9E8u /* "japanese.rom" */
#define STR_ENGLISH_ROM   0x8012A9F8u /* "english.rom" */
#define STR_DST_ERROR     0x8012AA04u /* "DrawStringText: Msg=%d idx=%d > max" */
#define STR_DSTMULTI_ERROR 0x8012AA28u /* "DrawStringTextMulti: Msg=%d idx=%d > max" */
#define STR_DSTMLINES_ERROR 0x8012AA54u /* "DrawStringTextMLines: Msg=%d idx=%d > max" */
#define STR_NEWLINE       0x8012AA80u /* "\n" */

/* resource keys */
#define TEXT_KEY_FONT 0x464F4E54u /* 'FONT' */
#define TEXT_KEY_TEXT 0x54455854u /* 'TEXT' */
#define TEXT_KEY_TOFF 0x544F4646u /* 'TOFF' */
#define TEXT_KEY_STRS 0x53545253u /* 'STRS' */
#define TEXT_KEY_LOFF 0x4C4F4646u /* 'LOFF' */
#define TEXT_KEY_LIST 0x4C495354u /* 'LIST' */

/* ---- guest routines that have no C version yet ---- */
#define FN_FILE_LOAD       0x800C5228u /* game_services_800c5228(dir, name): load /d0/<dir>/<name> into the heap, returns its address */
#define FN_MB_FONT_ADD     0x800ADC0Cu /* MBFontAdd(font file, space width, glyph count, divisor) */
#define FN_TEXT_PIXEL_WIDTH 0x800AE5E4u /* mb_debug_800ae5e4(str): width of a string in the current font, pixels */
#define FN_FONT_HEIGHT     0x800AE69Cu /* mb_debug_800ae69c(slot): height of a font (slot < 0: the current one) */
#define FN_SPRINTF         0x8011BA20u /* sprintf(buf, fmt, ...) */
#define FN_VSPRINTF        0x8011DC94u /* vsprintf(buf, fmt, va_list) */
#define FN_DEBUG_PRINTF_T  0x800C4784u /* DebugPrintf(fmt, ...) */

/* ---- functions ---- */
void FontLoad(int32_t slot, gaddr name, int32_t space_width);                       /* 0x8004BE5C */
void FontLoadAll(void);                                                             /* 0x8004BF64 */
void FontLoadExtra(gaddr name, int32_t space_width);                                /* 0x8004BFE8 */
void TextSetShadowColour(uint32_t colour);                                          /* 0x8004C010 */
gaddr TextDraw(int32_t x, int32_t y, uint32_t font, uint32_t colour,
               float scale, float aspect, gaddr text);                              /* 0x8004C01C */
gaddr TextPrintf(int32_t x, int32_t y, uint32_t font, uint32_t colour, gaddr fmt);  /* 0x8004C1C4, + printf arguments */
gaddr TextPrintfScaled(int32_t x, int32_t y, uint32_t font, uint32_t colour,
                       float scale, gaddr fmt);                                     /* 0x8004C250, + printf arguments */
int32_t TextStringWidth(gaddr text, uint32_t font, float scale);                    /* 0x8004C2E8 */
int32_t TextFontHeight(int32_t font, float scale);                                  /* 0x8004C35C */
void TextInit(void);                                                                /* 0x8004C398 */
void TextLoadStrings(void);                                                         /* 0x8004C3D4 */
gaddr TextGetString(int32_t msg, int32_t line, gaddr font_out);                     /* 0x8004C5A0 */
int32_t TextListGet(int32_t list, int32_t index);                                   /* 0x8004C628 */
gaddr TextListGetString(int32_t list, int32_t index, int32_t line, gaddr font_out); /* 0x8004C670 */
float TextMessageScale(int32_t msg);                                                /* 0x8004C6C0 */
float TextPushScale(float scale);                                                   /* 0x8004C6E4 */
float TextPopScale(void);                                                           /* 0x8004C6FC */
gaddr DrawStringText(int32_t x, int32_t y, int32_t font, uint32_t colour,
                     int32_t msg, int32_t line);                                    /* 0x8004C710, + printf arguments */
uint32_t DrawStringTextMulti(int32_t x, int32_t y, int32_t spacing, int32_t font,
                             uint32_t colour, int32_t msg);                         /* 0x8004C86C */
uint32_t DrawStringTextMLines(int32_t x, int32_t y, int32_t spacing, int32_t font,
                              uint32_t colour, int32_t msg);                        /* 0x8004CA04, + printf arguments */
int32_t TextMessageWidth(int32_t msg, int32_t line, float scale);                   /* 0x8004CC68 */
int32_t TextMessageHeight(int32_t msg, int32_t line, int32_t spacing, float scale); /* 0x8004CDA4 */
int32_t TextMessageLines(int32_t msg);                                              /* 0x8004CE64 */

#endif
