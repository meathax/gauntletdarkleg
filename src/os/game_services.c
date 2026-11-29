#include "os/game_services.h"
#include "engine/gdl_engine.h"
#if defined(GDL_NATIVE_FILE_SERVICE) && !defined(GDL_FILE_SERVICE_ORACLE)
#include "file_service.h"
#endif

#if defined(GDL_NATIVE_FILE_SERVICE) && !defined(GDL_FILE_SERVICE_ORACLE)
static const char *file_service_name(uint32_t address)
{
    return address == 0u ? NULL : GPTR(const char, address);
}

static uint64_t file_service_result(int32_t result)
{
    return (uint64_t)(int64_t)result;
}
#endif

/* 0x800C3F58: original guest state operation. */
uint64_t game_services_800c3f58(uint64_t mask)
{
    uint32_t old = GVAR(uint32_t, 0x8020C2F8u);
    GVAR(uint32_t, 0x8020C2F8u) = mask == UINT64_MAX ? 0x1000u : (uint32_t)mask;
    return (uint64_t)(int64_t)(int32_t)old;
}

/* 0x800C45E4: original guest state operation. */
uint32_t game_services_800c45e4(void)
{
    return GVAR(uint32_t, 0xA0000010u) == 0u;
}

/* 0x800C4930: original guest state operation. */
void game_services_800c4930(void)
{
    for (uint32_t i = 40u; i != 0u; --i)
        GVAR(uint8_t, 0x8020C310u + (i - 1u) * 0x40u) = 0;
    GVAR(uint8_t, 0x8020C308u) = 0;
    GVAR(uint8_t, 0x8020C309u) = 0;
    GVAR(uint8_t, 0x8020C30Au) = 0;
}

/* 0x800C4B00: original guest state operation. */
uint64_t game_services_800c4b00(uint64_t value)
{
    return value;
}

/* 0x800C4B18: original guest state operation. */
void game_services_800c4b18(void)
{
    GDL_SAVED_OWN(0x40000000u); /* raw SW/LW: fp (saved_width_own.py) */
    GVAR(uint32_t, 0x8021D26Cu) = 0;
    GVAR(uint32_t, 0x8021D274u) = 0;
    GVAR(uint32_t, 0x8021D288u) = 0;
}

/* 0x800C563C: original guest state operation. */
uint64_t game_services_800c563c(void)
{
    GDL_SAVED_OWN(0x40000000u); /* raw SW/LW: fp (saved_width_own.py) */
    uint32_t delta = GVAR(uint32_t, 0x8021D280u) - GVAR(uint32_t, 0x8021D27Cu);
    return (uint64_t)(int64_t)(int32_t)delta;
}

/* 0x800C56BC: original guest state operation. */
void game_services_800c56bc(void)
{
    GDL_SAVED_OWN(0x40000000u); /* raw SW/LW: fp (saved_width_own.py) */
    GVAR(uint32_t, 0x8021D27Cu) = GVAR(uint32_t, 0x8021D270u);
    GVAR(uint32_t, 0x8021D274u) = GVAR(uint32_t, 0x8021D288u);
}

/* 0x800C56FC: original guest state operation. */
void game_services_800c56fc(void)
{
    GDL_SAVED_OWN(0x40000000u); /* raw SW/LW: fp (saved_width_own.py) */
    GVAR(uint32_t, 0x8021D270u) = GVAR(uint32_t, 0x8021D27Cu);
    GVAR(uint32_t, 0x8021D288u) = GVAR(uint32_t, 0x8021D274u);
}

/* 0x800C573C: original guest state operation. */
uint32_t game_services_800c573c(void)
{
    GDL_SAVED_OWN(0x40000000u); /* raw SW/LW: fp (saved_width_own.py) */
    GVAR(uint32_t, 0x8021D278u) = 1u;
    return 1u;
}

/* 0x800C5768: original guest state operation. */
void game_services_800c5768(void)
{
    GDL_SAVED_OWN(0x40000000u); /* raw SW/LW: fp (saved_width_own.py) */
    GVAR(uint32_t, 0x8021D278u) = 0u;
}


uint32_t game_services_800c496c(void)
{
    GVAR(uint32_t, 0x8021D260u) = 0u;
    game_services_800c4930();
    GVAR(uint32_t, 0x8021D25Cu) = 8u;
    return 8u;
}

void game_services_800c567c(void)
{
    GDL_SAVED_OWN(0x40000000u); /* raw SW/LW: fp (saved_width_own.py) */
    GVAR(uint32_t, 0x8021D27Cu) = 0u;
    GVAR(uint32_t, 0x8021D274u) = 0u;
    game_services_800c4b18();
}

void game_services_800c4490(gaddr string)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    gdl_guest_regs regs = {0};
    regs.a[0] = string;
    gdl_guest_call(0x8011C110u, &regs);
    int64_t length = (int64_t)regs.v0_64;
    for (uint32_t i=0; (int64_t)(int32_t)i < length; ++i) {
        int32_t index = (int8_t)GVAR(uint8_t, string);
        uint8_t flags = GVAR(uint8_t, 0x80150D41u + (uint32_t)index);
        uint8_t value = GVAR(uint8_t, string);
        if (flags & 2u) value = (uint8_t)(value - 0x20u);
        GVAR(uint8_t, string) = value;
        ++string;
    }
}

void game_services_800c44fc(gaddr string)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    gdl_guest_regs regs = {0};
    regs.a[0] = string;
    gdl_guest_call(0x8011C110u, &regs);
    int64_t length = (int64_t)regs.v0_64;
    for (uint32_t i=0; (int64_t)(int32_t)i < length; ++i) {
        int32_t index = (int8_t)GVAR(uint8_t, string);
        uint8_t flags = GVAR(uint8_t, 0x80150D41u + (uint32_t)index);
        uint8_t value = GVAR(uint8_t, string);
        if (flags & 1u) value = (uint8_t)(value + 0x20u);
        GVAR(uint8_t, string) = value;
        ++string;
    }
}

uint64_t game_services_800c45f4(void)
{
    uint8_t previous = GVAR(uint8_t, 0x8020C309u);
    int32_t capacity = GVAR(int32_t, 0x8021D25Cu);
    uint8_t next = (uint8_t)(previous + 1u);
    GVAR(uint8_t, 0x8020C309u) = next;
    if ((int32_t)next >= capacity) GVAR(uint8_t, 0x8020C309u) = 0u;
    uint8_t count = GVAR(uint8_t, 0x8020C30Au);
    if ((int32_t)count < capacity)
        GVAR(uint8_t, 0x8020C30Au) = (uint8_t)(count + 1u);
    else
        GVAR(uint8_t, 0x8020C308u) = GVAR(uint8_t, 0x8020C309u);
    return (uint64_t)(int64_t)(int32_t)(0x8020C310u + (uint32_t)previous * 64u);
}

void game_services_800c4ae8(void)
{
    /* Original: jr ra; nop. */
}

void game_services_800c4af0(void)
{
    /* Original: jr ra; nop. */
}

void game_services_800c4af8(void)
{
    /* Original: jr ra; nop. */
}

void game_services_800c4b08(void)
{
    /* Original: jr ra; nop. */
}

void game_services_800c4b10(void)
{
    /* Original: jr ra; nop. */
}

void game_services_800c3f34(void)
{
    (void)gdl_call_i4(0x800DE3F0u, 0u, 0u, 0u, 0u);
    GVAR(uint32_t, 0x8020C300u) = 0u;
}

void game_services_800c4464(void)
{
    (void)game_services_800c3f58(UINT64_MAX);
    game_services_800c3f34();
    GVAR(uint32_t, 0x8020C2FCu) = 0u;
}

void game_services_800c4784(uint32_t format, uint32_t arg1, uint32_t arg2, uint32_t arg3)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(0x20u);
    GVAR(uint32_t, frame + 0x20u) = format;
    GVAR(uint32_t, frame + 0x24u) = arg1;
    GVAR(uint32_t, frame + 0x28u) = arg2;
    GVAR(uint32_t, frame + 0x2Cu) = arg3;
    if (game_services_800c45e4() == 0u) {
        gaddr buffer = (gaddr)game_services_800c45f4();
        (void)gdl_call_i4(0x8011DC94u, buffer, format, frame + 0x24u, 0u);
        GVAR(uint8_t, buffer + 0x3Fu) = 0u;
        GVAR(uint32_t, 0x8021D260u) = 1u;
    }
    gdl_guest_frame_release();
}

void game_services_800c4568(gaddr string)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    gdl_guest_frame(0x20u);
    gdl_guest_regs read = {0}; read.a[0] = 0x4Eu;
    gdl_guest_call(0x800CAF68u, &read);
    uint64_t index = (int64_t)read.v0_64 < 15 ? read.v0_64 : 0u;
    gdl_guest_regs entry = {0}; entry.a64_mask = 1u; entry.a64[0] = index;
    gdl_guest_call(0x800CBF90u, &entry);
    if (entry.v0_64 != 0u)
        (void)gdl_call_i4(0x8011C1F0u, entry.v0, string, 0x40u, 0u);
    gdl_guest_regs mark = {0}; mark.a64_mask = 1u; mark.a64[0] = index;
    gdl_guest_call(0x800CBFFCu, &mark);
    uint32_t next = (uint32_t)index + 1u;
    (void)gdl_call_i4(0x800CB050u, 0x4Eu, (int32_t)next < 15 ? next : 0u, 0u, 0u);
    gdl_guest_frame_release();
}

void game_services_800c47f4(uint32_t format, uint32_t arg1, uint32_t arg2, uint32_t arg3)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(0x20u);
    GVAR(uint32_t, frame + 0x20u) = format;
    GVAR(uint32_t, frame + 0x24u) = arg1;
    GVAR(uint32_t, frame + 0x28u) = arg2;
    GVAR(uint32_t, frame + 0x2Cu) = arg3;
    if (game_services_800c45e4() == 0u) {
        gaddr buffer = (gaddr)game_services_800c45f4();
        (void)gdl_call_i4(0x8011DC94u, buffer, format, frame + 0x24u, 0u);
        GVAR(uint8_t, buffer + 0x3Fu) = 0u;
        game_services_800c4568(buffer);
        GVAR(uint32_t, 0x8021D260u) = 1u;
    }
    gdl_guest_frame_release();
}

void game_services_800c4658(void)
{
    GDL_SAVED_OWN(0x40FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 fp (saved_width_own.py) */
    gdl_guest_frame(0x40u);
    uint32_t index = GVAR(uint8_t, 0x8020C308u);
    GVAR(uint32_t, 0x80158CE4u) = 1u;
    GVAR(uint32_t, 0x80158CE8u) = 1u;
    uint32_t count = GVAR(uint8_t, 0x8020C30Au);
    uint32_t line = GVAR(uint32_t, 0x8021D264u) + 1u - count;
    uint32_t done = 0u;
    while (done < count) {
        (void)gdl_call_i4(0x800DF8A8u, 0u, line, 0x8020CD50u, 0x1000u);
        gaddr text = 0x8020C310u + (index << 6);
        (void)gdl_call_i4(0x800DF8A8u, 0u, line, text, 0x1000u);
        gdl_guest_regs print = {0};
        print.a[0] = 0x1000u; print.a[2] = line; print.a[3] = 0x80135DACu;
        print.stack[0] = text; print.stack_words = 1u;
        gdl_guest_call(0x800C4098u, &print);
        index += 1u; line += 1u; done += 1u;
        uint32_t capacity = GVAR(uint32_t, 0x8021D25Cu);
        count = GVAR(uint8_t, 0x8020C30Au);
        if ((int32_t)index >= (int32_t)capacity) index = 0u;
    }
    GVAR(uint32_t, 0x80158CE4u) = 0u;
    GVAR(uint32_t, 0x80158CE8u) = 0u;
    gdl_guest_frame_release();
}

/* 0x800C4BB4: wait for QIO, service watchdog, diagnose and record its status. */
uint64_t FileWaitIo(gaddr request, uint32_t status)
{
    GDL_SAVED_OWN(0x40000000u); /* raw SW/LW: fp (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(0x20u);
    GVAR(uint32_t, frame + 0x20u) = request;
    GVAR(uint32_t, frame + 0x24u) = status;
    GVAR(uint32_t, frame + 0x10u) = GVAR(uint32_t, request + 0x20u);
    GVAR(uint32_t, frame + 0x14u) = gdl_call_i4(0x80010FBCu, 0u, 0u, 0u, 0u);
    while (GVAR(uint32_t, frame + 0x24u) == 0u) {
        uint32_t tick = gdl_call_i4(0x80010FBCu, 0u, 0u, 0u, 0u);
        uint32_t elapsed_twice = (tick - GVAR(uint32_t, frame + 0x14u)) << 1;
        uint32_t frequency = GVAR(uint32_t, 0x8021D300u);
        uint32_t timeout = (frequency << 4) - frequency;
        if ((uint64_t)(int64_t)(int32_t)timeout < (uint64_t)(int64_t)(int32_t)elapsed_twice)
            (void)gdl_call_i4(0x800C486Cu, 0x80135DE8u, 0u, 0u, 0u);
        request = GVAR(uint32_t, frame + 0x20u);
        GVAR(uint32_t, frame + 0x24u) = GVAR(uint32_t, request + 0x14u);
        gdl_hw_write8(0xA4207000u, 0u);
    }
    status = GVAR(uint32_t, frame + 0x24u);
    if ((status & 0xFFu) != 0u && status != 0x300Cu) {
        (void)gdl_call_i4(0x800F1DDCu, status, 0x80256FF0u, 0x50u, 0u);
        gaddr context = GVAR(uint32_t, frame + 0x10u);
        gaddr text = context != 0u ? context + 0x18u : 0x80135E0Cu;
        (void)gdl_call_i4(0x800C47F4u, 0x80135DFCu, text, 0u, 0u);
        (void)gdl_call_i4(0x800C486Cu, 0x80135E14u, 0x80256FF0u, 0u, 0u);
    }
    uint32_t index = GVAR(uint32_t, 0x80158CF0u);
    GVAR(uint32_t, 0x80256BF0u + (index << 2)) = GVAR(uint32_t, frame + 0x24u);
    index = GVAR(uint32_t, 0x80158CF0u) + 1u;
    GVAR(uint32_t, 0x80158CF0u) = index;
    if ((int32_t)index >= 0x100) GVAR(uint32_t, 0x80158CF0u) = 0u;
    uint64_t result = (uint64_t)(int64_t)(int32_t)GVAR(uint32_t, frame + 0x24u);
    gdl_guest_frame_release();
    return result;
}

static void file_size_check(gaddr frame, uint32_t status)
{
    GVAR(uint32_t, frame + 0x5Cu) = status;
    (void)gdl_call_i4(0x800C4BB4u, GVAR(uint32_t, frame + 0x10u),
                      GVAR(uint32_t, frame + 0x5Cu), 0u, 0u);
}

/* 0x800C5354: stat through a local QIO request and retain size across close/free. */
uint64_t FileSize(uint32_t dir, uint32_t name)
{
    GDL_SAVED_OWN(0x40000000u); /* raw SW/LW: fp (saved_width_own.py) */
#if defined(GDL_NATIVE_FILE_SERVICE) && !defined(GDL_FILE_SERVICE_ORACLE)
    return file_service_result(gdl_file_size(file_service_name(dir), file_service_name(name)));
#else
    gaddr frame = gdl_guest_frame(0x68u);
    GVAR(uint32_t, frame + 0x68u) = dir;
    GVAR(uint32_t, frame + 0x6Cu) = name;
    if (dir != 0u)
        (void)gdl_call_i4(0x8011BA20u, 0x8020D688u, 0x80135E24u, dir, name);
    else
        (void)gdl_call_i4(0x8011BA20u, 0x8020D688u, 0x80135E30u, name, 0u);
    GVAR(uint32_t, frame + 0x10u) = gdl_call_i4(0x800E8288u, 0u, 0u, 0u, 0u);
    GVAR(uint32_t, GVAR(uint32_t, frame + 0x10u) + 0x1Cu) = 0u;
    GVAR(uint32_t, GVAR(uint32_t, frame + 0x10u) + 0x10u) = 0x4C4B40u;
    GVAR(uint32_t, GVAR(uint32_t, frame + 0x10u) + 0x20u) = 0x8020D670u;
    uint32_t status = gdl_call_i4(0x800E8C78u, GVAR(uint32_t, frame + 0x10u), 0x8020D688u, 0u, 0u);
    file_size_check(frame, status);
    status = gdl_call_i4(0x800E8798u, GVAR(uint32_t, frame + 0x10u), frame + 0x18u, 0u, 0u);
    file_size_check(frame, status);
    GVAR(uint32_t, frame + 0x58u) = GVAR(uint32_t, frame + 0x28u);
    status = gdl_call_i4(0x800E92D4u, GVAR(uint32_t, frame + 0x10u), 0u, 0u, 0u);
    file_size_check(frame, status);
    (void)gdl_call_i4(0x800E83D0u, GVAR(uint32_t, frame + 0x10u), 0u, 0u, 0u);
    uint64_t result = (uint64_t)(int64_t)(int32_t)GVAR(uint32_t, frame + 0x58u);
    gdl_guest_frame_release();
    return result;
#endif
}

/* 0x800C52A4: format a path and return the inverse sign bit of stat's word result. */
uint32_t FileExists(uint32_t dir, uint32_t name)
{
    GDL_SAVED_OWN(0x40000000u); /* raw SW/LW: fp (saved_width_own.py) */
#if defined(GDL_NATIVE_FILE_SERVICE) && !defined(GDL_FILE_SERVICE_ORACLE)
    return (uint32_t)gdl_file_exists(file_service_name(dir), file_service_name(name));
#else
    gaddr frame = gdl_guest_frame(0x60u);
    GVAR(uint32_t, frame + 0x60u) = dir;
    GVAR(uint32_t, frame + 0x64u) = name;
    if (dir != 0u)
        (void)gdl_call_i4(0x8011BA20u, 0x8020D688u, 0x80135E24u, dir, name);
    else
        (void)gdl_call_i4(0x8011BA20u, 0x8020D688u, 0x80135E30u, name, 0u);
    uint32_t status = gdl_call_i4(0x800EB538u, 0x8020D688u, frame + 0x10u, 0u, 0u);
    GVAR(uint32_t, frame + 0x50u) = (~status) >> 31;
    uint32_t result = GVAR(uint32_t, frame + 0x50u);
    gdl_guest_frame_release();
    return result;
#endif
}

static void file_write_check(gaddr frame)
{
    (void)gdl_call_i4(0x800C4BB4u, GVAR(uint32_t, 0x8020D78Cu),
                      GVAR(uint32_t, frame + 0x10u), 0u, 0u);
}

/* 0x800C5038: positioned write; preserves the original stale stat-status check. */
uint64_t FileWrite(uint32_t dir, uint32_t name, uint32_t offset, uint32_t length)
{
    GDL_SAVED_OWN(0x40000000u); /* raw SW/LW: fp (saved_width_own.py) */
#if defined(GDL_NATIVE_FILE_SERVICE) && !defined(GDL_FILE_SERVICE_ORACLE)
    gaddr frame = gdl_guest_frame(0x60u);
    uint32_t destination = GVAR(uint32_t, frame + 0x70u);
    int32_t result = gdl_file_write(file_service_name(dir), file_service_name(name),
                                    offset, (int32_t)length, GPTR(const void, destination));
    gdl_guest_frame_release();
    return file_service_result(result);
#else
    gaddr frame = gdl_guest_frame(0x60u);
    GVAR(uint32_t, frame + 0x60u) = dir;
    GVAR(uint32_t, frame + 0x64u) = name;
    GVAR(uint32_t, frame + 0x68u) = offset;
    GVAR(uint32_t, frame + 0x6Cu) = length;
    if (dir != 0u)
        (void)gdl_call_i4(0x8011BA20u, 0x8020D688u, 0x80135E24u, dir, name);
    else
        (void)gdl_call_i4(0x8011BA20u, 0x8020D688u, 0x80135E30u, name, 0u);
    GVAR(uint32_t, 0x8020D78Cu) = gdl_call_i4(0x800E8288u, 0u, 0u, 0u, 0u);
    GVAR(uint32_t, GVAR(uint32_t, 0x8020D78Cu) + 0x20u) = 0x8020D670u;
    GVAR(uint32_t, GVAR(uint32_t, 0x8020D78Cu) + 0x1Cu) = 0u;
    GVAR(uint32_t, GVAR(uint32_t, 0x8020D78Cu) + 0x10u) = 0x4C4B40u;
    GVAR(uint32_t, frame + 0x10u) = gdl_call_i4(0x800E8C78u, GVAR(uint32_t, 0x8020D78Cu), 0x8020D688u, 2u, 0u);
    file_write_check(frame);
    GVAR(uint32_t, frame + 0x10u) = gdl_call_i4(0x800E8798u, GVAR(uint32_t, 0x8020D78Cu), frame + 0x18u, 0u, 0u);
    file_write_check(frame);
    (void)gdl_call_i4(0x800E8AE0u, GVAR(uint32_t, 0x8020D78Cu),
                      GVAR(uint32_t, frame + 0x68u), GVAR(uint32_t, frame + 0x70u), GVAR(uint32_t, frame + 0x6Cu));
    /* Raw code does not save the write result; it reuses the stat result. */
    file_write_check(frame);
    GVAR(uint32_t, frame + 0x10u) = gdl_call_i4(0x800E92D4u, GVAR(uint32_t, 0x8020D78Cu), 0u, 0u, 0u);
    file_write_check(frame);
    gdl_guest_regs release = {0}; release.a[0] = GVAR(uint32_t, 0x8020D78Cu);
    gdl_guest_call(0x800E83D0u, &release);
    gdl_guest_frame_release();
    return release.v0_64;
#endif
}

static void file_read_check(gaddr frame, uint32_t status)
{
    GVAR(uint32_t, frame + 0x54u) = status;
    (void)gdl_call_i4(0x800C4BB4u, GVAR(uint32_t, 0x8020D788u),
                      GVAR(uint32_t, frame + 0x54u), 0u, 0u);
}

/* 0x800C4D58: open/stat/seek/read/close, with destination in guest argument five. */
uint64_t FileRead(uint32_t dir, uint32_t name, uint32_t offset, uint32_t length)
{
    GDL_SAVED_OWN(0x40000000u); /* raw SW/LW: fp (saved_width_own.py) */
#if defined(GDL_NATIVE_FILE_SERVICE) && !defined(GDL_FILE_SERVICE_ORACLE)
    gaddr frame = gdl_guest_frame(0x60u);
    uint32_t destination = GVAR(uint32_t, frame + 0x70u);
    int32_t result = gdl_file_read(file_service_name(dir), file_service_name(name),
                                   offset, (int32_t)length, GPTR(void, destination));
    gdl_guest_frame_release();
    return file_service_result(result);
#else
    gaddr frame = gdl_guest_frame(0x60u);
    GVAR(uint32_t, frame + 0x60u) = dir;
    GVAR(uint32_t, frame + 0x64u) = name;
    GVAR(uint32_t, frame + 0x68u) = offset;
    GVAR(uint32_t, frame + 0x6Cu) = length;
    if (dir != 0u)
        (void)gdl_call_i4(0x8011BA20u, 0x8020D688u, 0x80135E24u, dir, name);
    else
        (void)gdl_call_i4(0x8011BA20u, 0x8020D688u, 0x80135E30u, name, 0u);
    GVAR(uint32_t, 0x8020D788u) = gdl_call_i4(0x800E8288u, 0u, 0u, 0u, 0u);
    GVAR(uint32_t, GVAR(uint32_t, 0x8020D788u) + 0x1Cu) = 0u;
    GVAR(uint32_t, GVAR(uint32_t, 0x8020D788u) + 0x10u) = 0x4C4B40u;
    GVAR(uint32_t, GVAR(uint32_t, 0x8020D788u) + 0x20u) = 0x8020D670u;
    uint32_t status = gdl_call_i4(0x800E8C78u, GVAR(uint32_t, 0x8020D788u), 0x8020D688u, 0u, 0u);
    file_read_check(frame, status);
    status = gdl_call_i4(0x800E8798u, GVAR(uint32_t, 0x8020D788u), frame + 0x10u, 0u, 0u);
    file_read_check(frame, status);
    GVAR(uint32_t, frame + 0x50u) = GVAR(uint32_t, frame + 0x20u);
    GVAR(uint32_t, frame + 0x50u) -= GVAR(uint32_t, frame + 0x68u);
    uint32_t remaining = GVAR(uint32_t, frame + 0x50u);
    if ((int32_t)remaining > 0) {
        length = GVAR(uint32_t, frame + 0x6Cu);
        if ((int32_t)length <= 0 || (int32_t)length > (int32_t)remaining)
            GVAR(uint32_t, frame + 0x6Cu) = remaining;
        offset = GVAR(uint32_t, frame + 0x68u);
        if ((int32_t)offset > 0) {
            status = gdl_call_i4(0x800E9418u, GVAR(uint32_t, 0x8020D788u), offset, 0u, 0u);
            file_read_check(frame, status);
        }
        status = gdl_call_i4(0x800E8A1Cu, GVAR(uint32_t, 0x8020D788u),
                            GVAR(uint32_t, frame + 0x70u), GVAR(uint32_t, frame + 0x6Cu), 0u);
        file_read_check(frame, status);
    }
    status = gdl_call_i4(0x800E92D4u, GVAR(uint32_t, 0x8020D788u), 0u, 0u, 0u);
    file_read_check(frame, status);
    (void)gdl_call_i4(0x800E83D0u, GVAR(uint32_t, 0x8020D788u), 0u, 0u, 0u);
    uint64_t result = (uint64_t)(int64_t)(int32_t)GVAR(uint32_t, frame + 0x50u);
    gdl_guest_frame_release();
    return result;
#endif
}

/* 0x800C4F8C: read into a supplied destination and diagnose an exceeded limit. */
uint64_t FileLoadInto(uint32_t dir, uint32_t name, uint32_t limit, uint32_t dest)
{
    GDL_SAVED_OWN(0x40000000u); /* raw SW/LW: fp (saved_width_own.py) */
#if defined(GDL_NATIVE_FILE_SERVICE) && !defined(GDL_FILE_SERVICE_ORACLE)
    int32_t size = gdl_file_read(file_service_name(dir), file_service_name(name),
                                 0u, (int32_t)limit, GPTR(void, dest));
    if ((int32_t)limit > 0 && size > (int32_t)limit)
        (void)gdl_call_i4(0x800C486Cu, 0x80135E38u, 0x8020D688u, (uint32_t)size, limit);
    return file_service_result(size);
#else
    gaddr frame = gdl_guest_frame(0x28u);
    GVAR(uint32_t, frame + 0x28u) = dir;
    GVAR(uint32_t, frame + 0x2Cu) = name;
    GVAR(uint32_t, frame + 0x30u) = limit;
    GVAR(uint32_t, frame + 0x34u) = dest;
    gdl_guest_regs read = {0};
    read.a[0] = dir; read.a[1] = name; read.a[2] = 0u; read.a[3] = limit;
    read.stack[0] = dest; read.stack_words = 1u;
    gdl_guest_call(0x800C4D58u, &read);
    GVAR(uint32_t, frame + 0x18u) = read.v0;
    limit = GVAR(uint32_t, frame + 0x30u);
    uint32_t size = GVAR(uint32_t, frame + 0x18u);
    if ((int32_t)limit > 0 && (int32_t)size > (int32_t)limit)
        (void)gdl_call_i4(0x800C486Cu, 0x80135E38u, 0x8020D688u, size, limit);
    uint64_t result = (uint64_t)(int64_t)(int32_t)GVAR(uint32_t, frame + 0x18u);
    gdl_guest_frame_release();
    return result;
#endif
}

/* 0x800C55B8: return the current allocation address, truncating used/4. */
uint64_t game_services_800c55b8(void)
{
    GDL_SAVED_OWN(0x40000000u); /* raw SW/LW: fp (saved_width_own.py) */
    gdl_guest_frame(0x18u);
    if (GVAR(uint32_t, 0x8021D278u) != 0u)
        (void)gdl_call_i4(0x800C486Cu, 0x80135EB8u, 0u, 0u, 0u);
    int32_t used = (int32_t)GVAR(uint32_t, 0x8021D27Cu);
    uint32_t rounded = (uint32_t)(used / 4) * 4u;
    uint32_t result = GVAR(uint32_t, 0x8021D284u) + rounded;
    gdl_guest_frame_release();
    return (uint64_t)(int64_t)(int32_t)result;
}

/* 0x800C54A0: reserve an eight-byte-rounded size and return the old address. */
uint64_t game_services_800c54a0(uint32_t size)
{
    GDL_SAVED_OWN(0x40000000u); /* raw SW/LW: fp (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(0x20u);
    GVAR(uint32_t, frame + 0x20u) = size;
    if (GVAR(uint32_t, 0x8021D278u) != 0u)
        (void)gdl_call_i4(0x800C486Cu, 0x80135E5Cu, 0u, 0u, 0u);
    size = GVAR(uint32_t, frame + 0x20u);
    if ((size & 7u) != 0u) {
        size = size + 8u - (size & 7u);
        GVAR(uint32_t, frame + 0x20u) = size;
    }
    int32_t used = (int32_t)GVAR(uint32_t, 0x8021D27Cu);
    uint32_t rounded = (uint32_t)(used / 4) * 4u;
    GVAR(uint32_t, frame + 0x10u) = GVAR(uint32_t, 0x8021D284u) + rounded;
    GVAR(uint32_t, 0x8021D27Cu) += size;
    uint32_t next = GVAR(uint32_t, 0x8021D27Cu);
    uint32_t limit = GVAR(uint32_t, 0x8021D280u);
    if ((int32_t)next > (int32_t)limit)
        (void)gdl_call_i4(0x800C486Cu, 0x80135E84u, size, next - limit, 0u);
    uint64_t result = (uint64_t)(int64_t)(int32_t)GVAR(uint32_t, frame + 0x10u);
    gdl_guest_frame_release();
    return result;
}

/* 0x800C5228: load a file into the current allocator and commit its size. */
uint64_t FileLoad(uint32_t arg0, uint32_t arg1)
{
    GDL_SAVED_OWN(0x40000000u); /* raw SW/LW: fp (saved_width_own.py) */
#if defined(GDL_NATIVE_FILE_SERVICE) && !defined(GDL_FILE_SERVICE_ORACLE)
    gaddr destination = (gaddr)game_services_800c55b8();
    int32_t available = (int32_t)game_services_800c563c();
    int32_t size = gdl_file_read(file_service_name(arg0), file_service_name(arg1),
                                 0u, available, GPTR(void, destination));
    if (size < 0) return file_service_result(-1);
    (void)game_services_800c54a0((uint32_t)size);
    return file_service_result((int32_t)destination);
#else
    gaddr frame = gdl_guest_frame(0x20u);
    GVAR(uint32_t, frame + 0x20u) = arg0;
    GVAR(uint32_t, frame + 0x24u) = arg1;
    gdl_guest_regs begin = {0};
    gdl_guest_call(0x800C55B8u, &begin);
    GVAR(uint32_t, frame + 0x10u) = begin.v0;
    uint64_t available = game_services_800c563c();
    gdl_guest_regs copy = {0};
    copy.a[0] = GVAR(uint32_t, frame + 0x20u);
    copy.a[1] = GVAR(uint32_t, frame + 0x24u);
    copy.a64_mask = 4u; copy.a64[2] = available;
    copy.a[3] = GVAR(uint32_t, frame + 0x10u);
    gdl_guest_call(0x800C4F8Cu, &copy);
    GVAR(uint32_t, frame + 0x14u) = copy.v0;
    gdl_guest_regs finish = {0};
    finish.a[0] = GVAR(uint32_t, frame + 0x14u);
    gdl_guest_call(0x800C54A0u, &finish);
    uint64_t result = (uint64_t)(int64_t)(int32_t)GVAR(uint32_t, frame + 0x10u);
    gdl_guest_frame_release();
    return result;
#endif
}

/* 0x800C51D0: forward a file operation with a zero third argument. */
uint64_t game_services_800c51d0(uint32_t arg0, uint32_t arg1, uint32_t arg2, uint32_t arg3)
{
    GDL_SAVED_OWN(0x40000000u); /* raw SW/LW: fp (saved_width_own.py) */
#if defined(GDL_NATIVE_FILE_SERVICE) && !defined(GDL_FILE_SERVICE_ORACLE)
    return file_service_result(gdl_file_write(file_service_name(arg0), file_service_name(arg1),
                                               0u, (int32_t)arg2, GPTR(const void, arg3)));
#else
    gaddr frame = gdl_guest_frame(0x20u);
    GVAR(uint32_t, frame + 0x20u) = arg0;
    GVAR(uint32_t, frame + 0x24u) = arg1;
    GVAR(uint32_t, frame + 0x28u) = arg2;
    GVAR(uint32_t, frame + 0x2Cu) = arg3;
    gdl_guest_regs call = {0};
    call.a[0] = arg0; call.a[1] = arg1; call.a[2] = 0u; call.a[3] = arg2;
    call.stack[0] = arg3; call.stack_words = 1u;
    gdl_guest_call(0x800C5038u, &call);
    gdl_guest_frame_release();
    return call.v0_64;
#endif
}

void game_services_800c4098(uint64_t attributes, uint64_t column, uint64_t line, gaddr format)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(0x68u);
    GVAR(uint32_t, frame + 0x74u) = format;
    if (GVAR(uint32_t, 0x8021CCECu) != 0u) {
        if (line == UINT64_MAX) line = (uint64_t)(int64_t)(int32_t)GVAR(uint32_t, 0x8020C2FCu);
        GVAR(uint32_t, 0x8020C2FCu) = (uint32_t)line + 1u;
        (void)gdl_call_i4(0x8011DC94u, frame + 0x10u, format, frame + 0x78u, 0u);
        /* vfprintf saves s0/s1/s2 with SW and restores each with LW. */
        attributes = (uint64_t)(int64_t)(int32_t)attributes;
        column = (uint64_t)(int64_t)(int32_t)column;
        line = (uint64_t)(int64_t)(int32_t)line;
        if (GVAR(uint32_t, 0x80158CE0u) != 0u) {
            uint32_t offset = ((uint32_t)attributes >> 8) & 0x1Cu;
            gdl_guest_regs color = {0}; color.a[0] = GVAR(uint32_t, 0x80135D8Cu + offset);
            gdl_guest_call(0x800AE2E4u, &color);
            gdl_guest_regs draw = {0}; draw.a[0] = (uint32_t)column << 3;
            draw.a[1] = (uint32_t)line << 3; draw.a[2] = frame + 0x10u;
            gdl_guest_call(0x800AE0C0u, &draw);
            gdl_guest_regs restore = {0}; restore.a64_mask = 1u; restore.a64[0] = color.v0_64;
            gdl_guest_call(0x800AE2E4u, &restore);
            if (draw.v0_64 != 0u) {
                gaddr object = draw.v0;
                if (GVAR(uint32_t, 0x80158CE4u) != 0u) GVAR(uint16_t, object + 0x2Au) |= 0x20u;
                if (GVAR(uint32_t, 0x80158CE8u) != 0u) GVAR(uint16_t, object + 0x2Au) |= 0x40u;
            }
        } else {
            gdl_guest_regs draw = {0}; draw.a64_mask = 11u;
            draw.a64[0] = column; draw.a64[1] = line; draw.a[2] = frame + 0x10u; draw.a64[3] = attributes;
            gdl_guest_call(0x800DF8A8u, &draw);
        }
    }
    gdl_guest_frame_release();
}

/* 0x800C5884: finish an async record, notify its callback, then free request. */
uint64_t game_services_800c5884(gaddr request)
{
    GDL_SAVED_OWN(0x40000000u); /* raw SW/LW: fp (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(0x20u);
    GVAR(uint32_t, frame + 0x20u) = request;
    GVAR(uint32_t, frame + 0x10u) = GVAR(uint32_t, request + 0x20u);
    gaddr record = GVAR(uint32_t, frame + 0x10u);
    GVAR(uint32_t, record + 0x14u) = 2u;
    gaddr callback = GVAR(uint32_t, record + 4u);
    if (callback != 0u) {
        gdl_guest_regs call = {0}; call.a[0] = GVAR(uint32_t, frame + 0x10u);
        gdl_guest_call(callback, &call);
    }
    record = GVAR(uint32_t, frame + 0x10u);
    GVAR(uint32_t, record) = 0u;
    request = GVAR(uint32_t, frame + 0x20u);
    GVAR(uint32_t, request + 0x1Cu) = 0u;
    gdl_guest_regs free_call = {0}; free_call.a[0] = GVAR(uint32_t, frame + 0x20u);
    gdl_guest_call(0x800E83D0u, &free_call);
    gdl_guest_frame_release();
    return free_call.v0_64;
}

/* 0x800C4998: initialize display state once and select its text position. */
uint64_t game_services_800c4998(uint64_t offset, uint64_t spacing)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    gdl_guest_frame(0x20u);
    if (GVAR(uint32_t, 0x80158CECu) == 0u) {
        GVAR(uint32_t, 0x80158CECu) = 1u;
        for (uint32_t i = 64u; i != 0u; --i)
            GVAR(uint8_t, 0x8020CD50u + i - 1u) = 0x20u;
        GVAR(uint8_t, 0x8020CD8Fu) = 0u;
        GVAR(uint32_t, 0x8021D260u) = 0u;
        (void)game_services_800c496c();
        game_services_800c4930();
        game_services_800c4b18();
    }
    uint32_t value;
    if ((int64_t)offset >= 0)
        value = GVAR(uint32_t, 0x8021D25Cu) + (uint32_t)offset;
    else {
        int32_t dimension = (int32_t)GVAR(uint32_t, 0x8021D1F8u);
        value = (uint32_t)(dimension / 8) - 2u;
    }
    GVAR(uint32_t, 0x8021D264u) = value;
    uint64_t result = (uint64_t)(int64_t)(int32_t)value;
    if ((int64_t)spacing > 0) {
        GVAR(uint32_t, 0x8021D25Cu) = (uint32_t)spacing;
        result = UINT64_C(0xFFFFFFFF80220000);
    }
    gdl_guest_frame_release();
    return result;
}

/* 0x800C5790: initialize the file arena and eight async records. */
uint64_t game_services_800c5790(void)
{
    GDL_SAVED_OWN(0x40000000u); /* raw SW/LW: fp (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(0x20u);
    gdl_guest_regs reset = {0}; gdl_guest_call(0x800CE998u, &reset);
    gdl_guest_regs available = {0}; gdl_guest_call(0x800CE974u, &available);
    GVAR(uint32_t, 0x8021D280u) = available.v0 - 0x8000u;
    gdl_guest_regs allocate = {0}; allocate.a[0] = GVAR(uint32_t, 0x8021D280u);
    gdl_guest_call(0x800CE294u, &allocate);
    GVAR(uint32_t, 0x8021D284u) = allocate.v0;
    GVAR(uint32_t, 0x8021D27Cu) = 0u;
    GVAR(uint32_t, 0x8021D270u) = 0u;
    GVAR(uint32_t, frame + 0x10u) = 0u;
    while ((int32_t)GVAR(uint32_t, frame + 0x10u) < 8) {
        uint32_t index = GVAR(uint32_t, frame + 0x10u);
        GVAR(uint32_t, 0x8020CDC4u + index * 280u) = 0xFFFFFFFFu;
        index = GVAR(uint32_t, frame + 0x10u);
        GVAR(uint32_t, 0x8020CDB0u + index * 280u) = 0u;
        GVAR(uint32_t, frame + 0x10u) = GVAR(uint32_t, frame + 0x10u) + 1u;
    }
    uint64_t result = (uint64_t)(int64_t)(int32_t)GVAR(uint32_t, frame + 0x10u);
    gdl_guest_frame_release();
    return result;
}

/* 0x800C4A64: report a libm error to the text ring and return positive zero. */
float MathError(uint64_t name, uint32_t argument_bits)
{
    gaddr frame = gdl_guest_frame(0x60u);
    uint32_t type = GVAR(uint32_t, frame + 0x70u);
    gaddr format = 0x80135DE0u;
    if (type == 1u) format = 0x80135DC8u;
    if (type == 2u) format = 0x80135DB4u;
    GVAR(uint32_t, frame + 0x10u) = argument_bits;
    gdl_guest_regs print = {0};
    print.a[0] = frame + 0x18u;
    print.a[1] = 0x40u;
    print.a[2] = format;
    print.a64_mask = 8u;
    print.a64[3] = name;
    gdl_guest_call(0x80114DB8u, &print);
    game_services_800c4784(frame + 0x18u, 0u, 0u, 0u);
    gdl_guest_frame_release();
    return 0.0f;
}
