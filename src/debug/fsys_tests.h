/* Module fsys_tests (0x800F04D8 .. 0x800F1DDC): the file-system test of the operator self-test (disk tests menu).  Written and verified:
 * StFsysWaitKey, StFsysCounters, StFsysCheckDir (the recursive directory checker), StFsysMount and StFsysTest (the test itself); the
 * file-system driver (qio / fsys) and the heap are other modules' guest code, called through the bridge. */
#ifndef GDL_FSYS_TESTS_H
#define GDL_FSYS_TESTS_H
#include "debug/gdl_debug.h"

int32_t StFsysWaitKey(gaddr unused, uint32_t timeout);     /* 0x800F04D8 */
void StFsysCounters(gaddr rec);                            /* 0x800F06FC */
uint32_t StFsysCheckDir(gaddr rec, gaddr path);            /* 0x800F0A0C */
int64_t StFsysMount(gaddr dev_a, gaddr dev_b, gaddr rec, int64_t show); /* 0x800F1018 */
int64_t StFsysTest(int64_t show);                           /* 0x800F1338: the FILESYSTEM CHECK of the disk tests menu */

#endif
