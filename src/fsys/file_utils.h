/* File utility routines in the original image, 0x800F1DDC..0x800F2A0C. */
#ifndef GDL_FILE_UTILS_H
#define GDL_FILE_UTILS_H

#include <stdint.h>
#include "gdl_guest.h"

uint64_t qio_errmsg(uint32_t status, gaddr out, int32_t capacity); /* 0x800F1DDC */
uint64_t GameInit_helper_1fe0(void); /* 0x800F1FE0 */
void file_utils_ErrorReadingFile_2178(gaddr headline, gaddr filename, uint32_t status); /* 0x800F2178 */
gaddr open_file(gaddr directory, gaddr name, gaddr ioq, gaddr record, uint32_t record_flags); /* 0x800F221C */
void file_utils_BufferTooSmall_2418(uint32_t actual, uint32_t requested, gaddr headline, gaddr filename); /* 0x800F2418 */
uint32_t file_utils_Rdfile_2530(gaddr directory, gaddr name, uint32_t requested, gaddr destination); /* 0x800F2530 */
void file_utils_Wrfile_2698(gaddr directory, gaddr name, gaddr source, uint32_t length); /* 0x800F2698 */
uint32_t file_utils_RdfileSeekTo_27a4(gaddr directory, gaddr name, uint32_t offset, uint32_t length, gaddr destination); /* 0x800F27A4 */

#endif
