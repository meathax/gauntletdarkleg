/* Module "demo_record" (0x8008F69C .. 0x80092FA4, link order): the attract-demo recorder and its camera-data text
 * file.  A developer build recorded a demo as a text file ("demo/camdata..."): per game step one line of the camera
 * and the player records, written with fprintf in fixed point (value * 1,000,000 as an integer), read back with fscanf
 * and divided by 1,000,000.  In the shipped game the recording switches are never set: the helpers below are called
 * from the camera and player code (they return at once while G_DEMO_ACTIVE is 0) and DemoPlaybackStep plays the demos
 * the attract loop shows.
 *
 * [C] = used by the verified code of this module. */
#ifndef GDL_DEBUG_DEMO_RECORD_H
#define GDL_DEBUG_DEMO_RECORD_H
#include <stdint.h>
#include "gdl_guest.h"

/* ---- globals (guest addresses) ---- */
#define G_DEMO_FILE 0x80157094u        /* gaddr [C]: the FILE of the camera-data file (0: none) */
#define G_DEMO_NAMES 0x80235920u       /* char[30][32] [C]: the demo names found in the file ("" ends the list) */
#define G_DEMO_NAME_BUF 0x80204188u    /* char[32] [C]: the name of the demo being recorded / played */
#define G_DEMO_ACTIVE 0x8021D124u      /* int16 [C]: 1 while recording or playing */
#define G_DEMO_SLOT 0x8021D120u        /* int32 [C]: demo slot (level) of the file, -1 none */
#define G_DEMO_STEP 0x802041A8u        /* int32 [C]: steps written so far */
#define G_DEMO_NAME_COUNT 0x8021D118u  /* int32 [C]: number of names in G_DEMO_NAMES */
#define G_DEMO_SCAN_COUNT 0x80204180u  /* int32 [C]: number of fscanf calls of the playback (counted by the readers) */
#define G_PAUSED 0x8021CBB4u           /* int32 [C] */
#define G_RECORD_MODE 0x8021D494u      /* int32 [C]: 2 = record, 1 = play (the debug switches of DemoToggle) */
#define G_DEMO_FORMAT_VER 0x802019C0u  /* int32 [C]: format version of the demo being read (DemoReadPlayer tests < 1100, < 1000) */
#define G_SAVED_PLAYERS 0x802019C8u    /* 4 player records of 0x964 bytes [C]: the players as DemoSaveState copied them */
#define G_PLAYERS_BASE 0x8021E3F0u     /* 4 player records of 0x964 bytes [C] */
#define DEMO_PLAYER_STRIDE 0x964u

/* ---- the routines (names after what they do; the originals are named by address) ---- */
void DemoPrintVec3(const float *v);                     /* 0x8008F69C */
void DemoReadVec3(float *out);                          /* 0x8008F700 */
void DemoPrintCamera(gaddr rec);                        /* 0x8008F78C */
void DemoReadCamera(gaddr rec);                         /* 0x8008FA0C */
void DemoTrimAtControl(gaddr s);                        /* 0x80091458 */
uint32_t DemoNamesClear(void);                          /* 0x80091488 */
uint32_t DemoNameAdd(gaddr name);                       /* 0x800914D0 */
uint32_t DemoZeroFrame(void);                           /* 0x80091544 */
uint32_t DemoNameBufClear(void);                        /* 0x8009156C */
uint32_t DemoNop(void);                                 /* 0x80091594 */
void DemoRecordEnd(void);                               /* 0x800915A4 */
uint32_t DemoNop2(void);                                /* 0x8009167C */
void DemoNamesCount(void);                              /* 0x80091698 */
uint32_t DemoMinus1a(void);                             /* 0x800916F8 */
uint32_t DemoMinus1b(void);                             /* 0x80091708 */
void DemoSaveState(void);                               /* 0x80091710 */
void DemoRecordStart(void);                             /* 0x8009189C */
void DemoRecordStep(void);                              /* 0x800918F0 */
void DemoRecordStop(void);                              /* 0x80091A24 */
void DemoCamDataOpen(void);                             /* 0x80091A5C */
void DemoRecordCamera(uint32_t a0, uint32_t a1, uint32_t a2, uint32_t a3, const uint32_t *stack); /* 0x80091ADC, 12 stack words */
void DemoPlaybackClose(void);                           /* 0x80091BF4 */
void DemoToggle(void);                                  /* 0x80091C1C */
void DemoStopAll(void);                                 /* 0x80092664 */
void DemoItemPos(uint32_t item, float *out);            /* 0x80092694 */
void DemoBegin(uint32_t item, uint32_t player, const float *pos); /* 0x80092B0C */
void DemoPlaybackFrame(void);                           /* 0x80092CE4 */
void DemoReset(void);                                   /* 0x80092E80 */
void DemoPrintPlayer(gaddr p);                          /* 0x8008FD60: one player record as text (demo_record_player.c) */
void DemoReadPlayer(gaddr p);                           /* 0x800906C8: the record read back (demo_record_player.c) */
void DemoRestorePlayers(int32_t playback);              /* 0x80091CDC: the saved players back into the game (demo_record_player.c) */
void DemoPlaybackStep(int32_t mode);                    /* 0x800926C8: 0 read a step, 1 save its tables, 2 put the step's words back */

#endif
