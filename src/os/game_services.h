#ifndef GDL_GAME_SERVICES_H
#define GDL_GAME_SERVICES_H
#include "gdl_guest.h"
uint64_t GameFatalError(uint64_t format, uint32_t first, uint32_t second, uint32_t third);
uint64_t game_services_800c3f58(uint64_t mask);
uint32_t game_services_800c45e4(void);
void game_services_800c4930(void);
uint64_t game_services_800c4b00(uint64_t value);
void game_services_800c4b18(void);
uint64_t game_services_800c563c(void);
void game_services_800c56bc(void);
void game_services_800c56fc(void);
uint32_t game_services_800c573c(void);
void game_services_800c5768(void);
uint32_t game_services_800c496c(void);
void game_services_800c567c(void);
void game_services_800c4490(gaddr string);
void game_services_800c44fc(gaddr string);
uint64_t game_services_800c45f4(void);
void game_services_800c4ae8(void);
void game_services_800c4af0(void);
void game_services_800c4af8(void);
void game_services_800c4b08(void);
void game_services_800c4b10(void);
void game_services_800c3f34(void);
void game_services_800c4464(void);
void game_services_800c4784(uint32_t format, uint32_t arg1, uint32_t arg2, uint32_t arg3);
void game_services_800c4568(gaddr string);
void game_services_800c47f4(uint32_t format, uint32_t arg1, uint32_t arg2, uint32_t arg3);
void game_services_800c4658(void);
void GameDebugAttributedLine(uint64_t attributes, uint64_t column, uint64_t line, gaddr format);
void GameDebugLine(uint64_t column, uint64_t line, gaddr format, uint32_t first_word);
void GameDebugText(uint64_t column, uint64_t line, gaddr format, uint32_t first_word);
void game_services_800c4098(uint64_t attributes, uint64_t column, uint64_t line, gaddr format);
uint64_t game_services_800c51d0(uint32_t arg0, uint32_t arg1, uint32_t arg2, uint32_t arg3);
uint64_t FileLoad(uint32_t arg0, uint32_t arg1);
uint64_t game_services_800c55b8(void);
uint64_t game_services_800c54a0(uint32_t size);
uint64_t FileLoadInto(uint32_t dir, uint32_t name, uint32_t limit, uint32_t dest);
uint64_t FileRead(uint32_t dir, uint32_t name, uint32_t offset, uint32_t length);
uint64_t FileWrite(uint32_t dir, uint32_t name, uint32_t offset, uint32_t length);
uint32_t FileExists(uint32_t dir, uint32_t name);
uint64_t FileSize(uint32_t dir, uint32_t name);
uint64_t FileWaitIo(gaddr request, uint32_t status);
uint64_t game_services_800c5884(gaddr request);
uint64_t game_services_800c4998(uint64_t offset, uint64_t spacing);
uint64_t game_services_800c5790(void);
float MathError(uint64_t name, uint32_t argument_bits);
#endif
