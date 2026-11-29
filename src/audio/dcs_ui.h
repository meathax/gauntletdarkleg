/* DCS UI public prototypes for verified tail functions and active candidates. */
#ifndef GDL_AUDIO_DCS_UI_H
#define GDL_AUDIO_DCS_UI_H
#include <stdint.h>
#include "gdl_guest.h"

void dcs_driver_800d8dd0(int64_t threshold, gaddr request);             /* 0x800D8DD0 */
int32_t StAudioVolume(void);                                   /* 0x800D8F10 */
uint64_t dcs_driver_800d9630(int64_t mode);                    /* 0x800D9630 */
void dcs_driver_800d9b18(uint64_t callback, int64_t mode);      /* 0x800D9B18 */
int32_t StAudioSpeakerTest(void);                              /* 0x800D9DE0 */
void dcs_driver_800d8d94(gaddr record);                         /* 0x800D8D94 */
void dcs_driver_800da108(void);                                 /* 0x800DA108 */
void BootPost_helper_a160(void);                               /* 0x800DA160 */
int32_t dcs_driver_800da1f4(int32_t mask);                     /* 0x800DA1F4 */
int32_t dcs_driver_800da274(int32_t value);                    /* 0x800DA274 */
void stub_dcs_driver_800da2f0(void);                           /* 0x800DA2F0 */
void dcs_driver_800da470(void);                                /* 0x800DA470 */
int32_t dcs_driver_800da554(void);                             /* 0x800DA554 */
void dcs_driver_800da6c4(void);                                /* 0x800DA6C4 */
int64_t dcs_driver_800da728(uint64_t list, uint64_t node);        /* 0x800DA728 */
uint32_t dcs_driver_800da7e8(void);                               /* 0x800DA7E8 */
void dcs_driver_800da92c(gaddr context);                        /* 0x800DA92C */
uint32_t get_8021d2e0_aa20(void);                               /* 0x800DAA20 */
void dcs_driver_800daacc(uint32_t old_mask, uint32_t new_mask); /* 0x800DAACC */
void dcs_driver_800dab1c(gaddr context, int32_t vector);        /* 0x800DAB1C */
uint32_t get_8021d2d0_acc8(void);                               /* 0x800DACC8 */
int64_t dcs_driver_800dacd4(uint64_t context);                     /* 0x800DACD4 */
void dcs_driver_800db07c(gaddr context);                        /* 0x800DB07C */
int64_t dcs_driver_800db038(uint64_t vector, gaddr out_index); /* 0x800DB038 */

uint64_t dcs_driver_800da7fc(uint64_t node);                           /* 0x800DA7FC */

void dcs_driver_800da2f8(void); /* 0x800DA2F8 */
void dcs_driver_800da494(void); /* 0x800DA494 */
uint64_t prc_q_ast(int64_t state, int64_t argument); /* 0x800DAA2C */

uint64_t dcs_driver_800dac04(uint64_t context, uint64_t live_a3); /* 0x800DAC04 */
void dcs_driver_800dad5c(uint64_t context); /* 0x800DAD5C */
uint64_t dcs_driver_800da59c(void); /* 0x800DA59C */
uint64_t dcs_driver_800da83c(uint64_t old_mask, uint64_t new_mask,
                             uint64_t live_a2, uint64_t live_a3); /* 0x800DA83C */

#endif
