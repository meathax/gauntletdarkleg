/* Module game_sound, part 2: per-event cue functions (see game_sound_cues.c). Generated list of the prototypes. */
#ifndef GDL_AUDIO_GAME_SOUND_CUES_H
#define GDL_AUDIO_GAME_SOUND_CUES_H
#include <stdint.h>
#include "gdl_guest.h"

void GameSound80047B1C(gaddr pos); /* 0x80047B1C */
void GameSound80047B94(void); /* 0x80047B94 */
void GameSound80047BB4(gaddr pos); /* 0x80047BB4 */
void GameSound80047BE0(gaddr pos); /* 0x80047BE0 */
void GameSound80047C0C(gaddr pos); /* 0x80047C0C */
void GameSound80047C34(gaddr pos); /* 0x80047C34 */
void GameSoundDuck(float delay, float scale); /* 0x80047A5C */
int32_t GameSoundEmitter(int32_t sound, gaddr pos, uint32_t gain_bits, uint32_t mode); /* 0x80047C74 */
void GameSound80047DE0(int32_t sound); /* 0x80047DE0 */
void GameSound8004800C(uint32_t seconds); /* 0x8004800C */
uint32_t GameSoundPlayerMuted(int32_t p); /* 0x80048050 */
void GameSoundChain(float limit, int32_t c0, int32_t player, int32_t c3, int32_t c4); /* 0x800481CC */
void GameSound80048424(int32_t player, int32_t id); /* 0x80048424 */
void GameSound8004846C(int32_t player); /* 0x8004846C */
void GameSound800484A0(int32_t player); /* 0x800484A0 */
void GameSound800484D8(int32_t player); /* 0x800484D8 */
void GameSound80048510(int32_t which, int32_t player); /* 0x80048510 */
void GameSound800485B0(int32_t player); /* 0x800485B0 */
void GameSound800487C4(int32_t player); /* 0x800487C4 */
void GameSound800487FC(int32_t player); /* 0x800487FC */
void GameSound8004B8F4(int32_t player, int32_t c3, int32_t c4); /* 0x8004B8F4 */
void GameSound8004BAE8(int32_t player, int32_t level); /* 0x8004BAE8 */
void GameSound8004B924(int32_t player, int32_t id, int32_t c4); /* 0x8004B924 */
void GameSound80048680(int32_t p); /* 0x80048680 */
void GameSound800486EC(int32_t p); /* 0x800486EC */
void GameSound80048758(int32_t p); /* 0x80048758 */
void GameSound80048B3C(int32_t p); /* 0x80048B3C */
void GameSound80048BA8(int32_t p); /* 0x80048BA8 */
void GameSound80048C14(int32_t p); /* 0x80048C14 */
void GameSound80048C80(int32_t p); /* 0x80048C80 */
void GameSound80048CEC(void); /* 0x80048CEC */
void GameSound80048D30(void); /* 0x80048D30 */
void GameSound8004B338(void); /* 0x8004B338 */
void GameSound8004B37C(void); /* 0x8004B37C */
void GameSound8004B3C0(void); /* 0x8004B3C0 */
void GameSound8004B404(void); /* 0x8004B404 */
void GameSound8004B448(void); /* 0x8004B448 */
void GameSound800485E8(gaddr pos); /* 0x800485E8 */
void GameSound80048634(gaddr pos); /* 0x80048634 */
void GameSound80048834(int32_t level); /* 0x80048834 */
void GameSound80048880(void); /* 0x80048880 */
void GameSound800489E0(int32_t n); /* 0x800489E0 */
void GameSoundTablesReset(void); /* 0x80049D8C */
void GameSound8004891C(void); /* 0x8004891C */
void GameSound8004895C(int32_t mode); /* 0x8004895C */
void GameSound80048AAC(uint32_t n); /* 0x80048AAC */
void GameSound80048AEC(void); /* 0x80048AEC */
void GameSound80048B14(void); /* 0x80048B14 */
void GameSound80048D74(void); /* 0x80048D74 */
void GameSound8004B270(void); /* 0x8004B270 */
void GameSound8004B234(int32_t credit); /* 0x8004B234 */
void GameSound80048D9C(int32_t p); /* 0x80048D9C */
void GameSound80048E78(int32_t p); /* 0x80048E78 */
void GameSound80048F20(int32_t p, int32_t k); /* 0x80048F20 */
void GameSound80048FEC(int32_t p, int32_t k); /* 0x80048FEC */
void GameSound800490CC(int32_t p); /* 0x800490CC */
void GameSound80049180(int32_t p); /* 0x80049180 */
void GameSound80049234(int32_t p); /* 0x80049234 */
void GameSound800492E8(int32_t p); /* 0x800492E8 */
void GameSound80049374(int32_t p); /* 0x80049374 */
void GameSound800494D0(int32_t p, int32_t kind, int32_t k); /* 0x800494D0 */
void GameSound800495F0(int32_t p); /* 0x800495F0 */
void GameSound80049690(int32_t p); /* 0x80049690 */
void GameSound800496E0(int32_t p); /* 0x800496E0 */
void GameSound80049730(int32_t p); /* 0x80049730 */
void GameSound80049780(int32_t p); /* 0x80049780 */
void GameSound800497D0(int32_t p); /* 0x800497D0 */
void GameSound80049A48(int32_t p); /* 0x80049A48 */
void GameSound80049A98(int32_t p); /* 0x80049A98 */
void GameSound8004B02C(int32_t p); /* 0x8004B02C */
void GameSound8004B07C(int32_t p); /* 0x8004B07C */
void GameSound8004B0F4(int32_t p); /* 0x8004B0F4 */
void GameSound8004B144(int32_t p); /* 0x8004B144 */
void GameSound8004B194(int32_t p); /* 0x8004B194 */
void GameSound8004B1E4(int32_t p); /* 0x8004B1E4 */
void GameSound8004B0CC(void); /* 0x8004B0CC */
void GameSound80049820(gaddr pos); /* 0x80049820 */
void GameSound80049864(int32_t p, int32_t k); /* 0x80049864 */
void GameSound800498DC(int32_t p); /* 0x800498DC */
void GameSound80049990(int32_t p); /* 0x80049990 */
void GameSound80049AE8(gaddr pos, int32_t k); /* 0x80049AE8 */
void GameSound80049B90(int32_t a, gaddr pos, int32_t k); /* 0x80049B90 */
void GameSound80049BD0(int32_t p, int32_t k, int32_t m); /* 0x80049BD0 */
void GameSound80049C3C(int32_t unused, gaddr pos); /* 0x80049C3C */
void GameSound80049C9C(gaddr pos); /* 0x80049C9C */
void GameSound80049CC4(int32_t p, int32_t k); /* 0x80049CC4 */
void GameSound80049D28(int32_t p, int32_t k);
void GameSound8004A458(gaddr cr); /* 0x8004A458 */
void GameSound8004A4CC(gaddr cr); /* 0x8004A4CC */
void GameSound8004A514(gaddr cr, int32_t k); /* 0x8004A514 */
void GameSound8004A5D0(gaddr cr, int32_t k); /* 0x8004A5D0 */
void GameSound8004A6BC(int32_t unused, gaddr pos); /* 0x8004A6BC */
void GameSound8004A6E0(gaddr pos); /* 0x8004A6E0 */
void GameSound8004A708(gaddr pos); /* 0x8004A708 */
void GameSound8004A730(gaddr pos); /* 0x8004A730 */
void GameSound8004A75C(gaddr pos); /* 0x8004A75C */
void GameSound8004A788(gaddr pos); /* 0x8004A788 */
void GameSound8004A7B0(void); /* 0x8004A7B0 */
void GameSound8004A82C(gaddr pos); /* 0x8004A82C */
void GameSound8004A9A4(gaddr pos); /* 0x8004A9A4 */
void GameSound8004AA98(gaddr pos); /* 0x8004AA98 */
void GameSound8004B004(gaddr pos); /* 0x8004B004 */
void GameSound8004B48C(gaddr pos); /* 0x8004B48C */
void GameSound8004B4B4(gaddr pos); /* 0x8004B4B4 */
void GameSound8004B624(gaddr pos); /* 0x8004B624 */
void GameSound8004BE34(int32_t sound, int32_t vol, gaddr pos); /* 0x8004BE34 */
void GameSound8004A7CC(gaddr pos); /* 0x8004A7CC */
void GameSound8004A9CC(gaddr pos); /* 0x8004A9CC */
void GameSound8004AA10(gaddr pos); /* 0x8004AA10 */
void GameSound8004AA54(gaddr pos); /* 0x8004AA54 */
void GameSound8004AB58(gaddr pos); /* 0x8004AB58 */
void GameSound8004B54C(gaddr pos); /* 0x8004B54C */
void GameSound8004B590(gaddr pos); /* 0x8004B590 */
void GameSound8004BC1C(gaddr pos); /* 0x8004BC1C */
void GameSound8004BCB0(gaddr pos); /* 0x8004BCB0 */
void GameSound8004BCF4(gaddr pos); /* 0x8004BCF4 */
void GameSound8004AAC4(gaddr pos); /* 0x8004AAC4 */
void GameSound8004B4E0(gaddr pos, int32_t k); /* 0x8004B4E0 */
void GameSound8004B5D4(gaddr pos, int32_t k); /* 0x8004B5D4 */
void GameSound8004BD38(gaddr pos); /* 0x8004BD38 */
void GameSound8004BD8C(gaddr pos); /* 0x8004BD8C */
void GameSound8004BC60(gaddr pos, int32_t k); /* 0x8004BC60 */
void GameSound8004A854(int32_t which, gaddr pos); /* 0x8004A854 */
void GameSound8004AB9C(int32_t mode, gaddr pos); /* 0x8004AB9C */
int32_t GameSoundLift(int32_t mode, gaddr pos, int32_t idx); /* 0x8004AC7C */
void GameSound8004AD9C(int32_t mode, gaddr pos); /* 0x8004AD9C */
void GameSound8004AE50(gaddr pos); /* 0x8004AE50 */
void GameSound8004AEA0(int32_t mode, gaddr pos); /* 0x8004AEA0 */
void GameSound8004AF80(int32_t mode, gaddr pos); /* 0x8004AF80 */
void GameSound8004B29C(int32_t p); /* 0x8004B29C */
void GameSound8004B64C(int32_t p); /* 0x8004B64C */
void GameSound8004B8A4(int32_t p); /* 0x8004B8A4 */
void GameSound8004B69C(int32_t p, int32_t amount); /* 0x8004B69C */
void GameSound8004B76C(int32_t p, int32_t a, uint32_t f); /* 0x8004B76C */
void GameSound8004B830(int32_t p); /* 0x8004B830 */
float SoundLength(int32_t id); /* 0x80044A74 */
void GameSound8004BDCC(int32_t realm, int32_t k); /* 0x8004BDCC */

/* batch 2 (game_sound_streams.c) */
void GameSoundHourglass(void); /* 0x80047E14 */
void GameSoundTablesBuild(void); /* 0x80048084 */
void GameSoundRealm(int32_t kind, gaddr pos); /* 0x8004BB4C */
void GameSoundMonsterSet(int32_t p, gaddr name); /* 0x80049DD0 */

#endif
