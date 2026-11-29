#ifndef GDL_VIDEO_TEST_SCREENS_H
#define GDL_VIDEO_TEST_SCREENS_H

#include "gdl_guest.h"

/* Operator video test screens (entries of the menu table at 0x8014BE74).
 * Each runs until a button in the 0x600000 group is pressed. */
uint64_t video_800de678(void); /* colour bars, page per button press */
uint64_t video_800de858(void); /* convergence grid in three colours */
uint64_t video_800dee6c(void); /* screen size / border frames */

#endif
