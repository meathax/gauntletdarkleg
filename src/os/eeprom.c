#include "os/eeprom.h"
#include "audio/dcs_ui.h"
#include "engine/gdl_engine.h"
#include "debug/selftest_menu.h"
#include "gdl_guest.h"
#include "libc/gdl_libc.h"
#include "os/gdl_os.h"

/* 0x800CC8E8. The busy delay returns the initial CP0 Count in r2. */
int64_t eeprom_delay_callback(void)
{
    (void)gdl_guest_frame(0x18u);
    gdl_guest_regs regs = {0};
    regs.a[0] = 0x411Au;
    gdl_guest_call(0x80010F40u, &regs);
    gdl_guest_frame_release();
    return (int64_t)regs.v0_64;
}

/* 0x800CB6AC counts positive decimal thresholds; negative inputs return one. */
uint32_t eeprom_decimal_digits(int64_t value)
{
    uint32_t digits = 1;
    uint64_t threshold = 10;
    while (digits < 10 && value >= (int64_t)threshold) {
        ++digits;
        threshold *= 10;
    }
    return digits;
}

#define EEPROM_SLOT_BITS 0x8020DF88u

/* 0x800CA9C8 keeps the two image bits opposite and clears the pending bit. */
int64_t eeprom_update_bit(uint64_t bit)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    (void)gdl_guest_frame(0x18u);
    if (bit >= 25u) {
        gdl_guest_regs regs = {0};
        regs.a[0] = 0x8013E320u;
        gdl_guest_call(0x800116D0u, &regs);
    }

    uint32_t offset = (uint32_t)((int32_t)bit >> 3);
    uint8_t mask = (uint8_t)(1u << (bit & 7u));
    uint8_t reference = GVAR(uint8_t, 0x8020DF8Cu + offset);
    uint8_t current = GVAR(uint8_t, 0x8020DF90u + offset);
    if (((reference ^ current) & mask) == 0)
        GVAR(uint8_t, 0x8020DF90u + offset) = current ^ mask;
    gaddr pending = EEPROM_SLOT_BITS + offset;
    GVAR(uint8_t, pending) &= (uint8_t)~mask;
    gdl_guest_frame_release();
    return (int32_t)pending;
}

/* 0x800CBFFC maps the 15 public slots onto bits 10..24. */
int64_t eeprom_update_slot(uint64_t slot)
{
    if (slot >= 15u)
        return -1;
    (void)gdl_guest_frame(0x18u);
    eeprom_update_bit((uint32_t)slot + 10u);
    gdl_guest_frame_release();
    return 0;
}

/* 0x800CC02C processes pending bits in increasing order. */
uint32_t eeprom_update_pending(void)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    (void)gdl_guest_frame(0x20u);
    for (uint32_t bit = 10; bit < 25; ++bit) {
        uint8_t flags = GVAR(uint8_t, EEPROM_SLOT_BITS + (bit >> 3));
        if (flags & (1u << (bit & 7u)))
            eeprom_update_bit(bit);
    }
    gdl_guest_frame_release();
    return 0;
}

/* 0x800CC094 */
int64_t eeprom_clear_slot(uint64_t slot)
{
    if (slot >= 15u)
        return -1;
    uint32_t bit = (uint32_t)slot + 10u;
    GVAR(uint8_t, EEPROM_SLOT_BITS + (bit >> 3)) &= (uint8_t)~(1u << (bit & 7u));
    return 0;
}

/* 0x800CC0DC */
uint32_t eeprom_clear_slots(void)
{
    for (uint32_t bit = 10; bit < 25; ++bit)
        GVAR(uint8_t, EEPROM_SLOT_BITS + (bit >> 3)) &= (uint8_t)~(1u << (bit & 7u));
    return 0;
}

/* 0x800CAB08 posts the EEPROM update action to the deferred queue. */
uint64_t eeprom_schedule_update(void)
{
    const gaddr node = 0x8020DF98u;
    (void)gdl_guest_frame(0x18u);
    GVAR(gaddr, node + 8u) = 0x800CAA60u;
    uint64_t result = dcs_driver_800da7fc((uint64_t)(int64_t)(int32_t)node);
    gdl_guest_frame_release();
    return result;
}

/* 0x800CAB34 classifies queued work and the two EEPROM images. */
uint32_t eeprom_work_status(void)
{
    if (GVAR(uint32_t, 0x80258010u) != 0)
        return 2;
    uint32_t result = 0;
    for (int i = 3; i >= 0; --i) {
        if (GVAR(uint8_t, EEPROM_SLOT_BITS + i))
            result = 1;
        if (GVAR(uint8_t, 0x8020DF8Cu + i) != GVAR(uint8_t, 0x8020DF90u + i)) {
            result = 2;
            break;
        }
    }
    return GVAR(uint32_t, 0x80258010u) ? 2 : result;
}

/* 0x800CAA60 services a deferred transfer before draining pending work. */
int64_t eeprom_service_update(void)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    const gaddr state = 0x80258010u;
    (void)gdl_guest_frame(0x18u);
    gaddr request = GVAR(gaddr, state + 8u);
    ++GVAR(uint32_t, 0x8021D294u);
    if (request) {
        gdl_guest_regs args = {0};
        args.a[0] = GVAR(uint16_t, state + 0x10u);
        args.a[1] = request;
        args.a[2] = GVAR(uint16_t, state + 0x12u);
        gdl_guest_call(0x800CC4ECu, &args);
        gaddr destination = GVAR(gaddr, state + 0xCu);
        if (destination)
            GVAR(uint8_t, destination) = (uint8_t)args.v0;
        GVAR(gaddr, state + 8u) = 0;
    }
    int64_t result = 0;
    if (GVAR(uint8_t, state + 0x1Bu)) {
        unsigned retries = 0;
        do {
            gdl_guest_regs args = {0};
            gdl_guest_call(0x800CC6E8u, &args);
            if (eeprom_work_status() < 2)
                break;
            ++retries;
        } while (retries < 0x9F8u);
        if (retries < 0x910u)
            result = 1;
        else
            result = (int32_t)++GVAR(uint32_t, 0x8020DFA8u);
    }
    gdl_guest_frame_release();
    return result;
}

/* 0x800CC4EC. Each stored byte carries one bit from each of eight
 * parallel parity codes. Positions zero and powers of two hold parity. */
int64_t eeprom_decode_record(uint64_t offset, uint64_t output, int64_t length)
{
    GDL_SAVED_OWN(0x003F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(0x40u);
    gaddr parity = frame + 0x10u;
    gaddr source = GVAR(gaddr, 0x8013E2F0u) + (uint32_t)offset;
    gaddr destination = (gaddr)output + (uint32_t)length;
    uint32_t slots = (uint32_t)length + 1u;
    for (uint32_t power = 1; (int32_t)power < (int32_t)slots; power <<= 1)
        ++slots;

    gdl_call_i4(0x800CD8D0u, parity, 0, 10, 0);
    for (uint32_t pos = slots - 1u; (int32_t)pos >= 0; --pos) {
        uint8_t value = gdl_hw_read8(source + pos);
        if (pos & (pos - 1u)) {
            --destination;
            GVAR(uint8_t, destination) = value;
        }
        GVAR(uint8_t, parity) ^= value;
        gaddr check = parity + 1u;
        for (uint32_t mask = 1; mask <= pos; mask <<= 1, ++check) {
            if (pos & mask)
                GVAR(uint8_t, check) ^= value;
        }
    }

    uint8_t errors = 0;
    for (unsigned i = 0; i < 10; ++i)
        errors |= GVAR(uint8_t, parity + i);
    int64_t result = 1;
    if (errors) {
        result = -1;
        for (unsigned lane = 1; lane <= 0x80u; lane <<= 1) {
            unsigned syndrome = 0;
            for (int i = 9; i >= 0; --i)
                syndrome = syndrome * 2u + !!(GVAR(uint8_t, parity + i) & lane);
            if (!syndrome)
                continue;
            if (!(syndrome & 1u))
                goto uncorrectable;
            ++GVAR(uint8_t, 0x80258028u);
            unsigned pos = syndrome >> 1;
            if (!(pos & (pos - 1u)))
                continue;
            unsigned count = 0;
            for (; pos; --pos)
                if (pos & (pos - 1u))
                    ++count;
            if (length < (int32_t)count)
                goto uncorrectable;
            GVAR(uint8_t, (gaddr)output + count - 1u) ^= (uint8_t)lane;
        }
    }
    gdl_guest_frame_release();
    return result;

uncorrectable:
    ++GVAR(uint8_t, 0x80258029u);
    gdl_guest_frame_release();
    return -2;
}

/* 0x800CC6E8 advances one encoded record byte or retries the last write. */
uint64_t eeprom_write_step(void)
{
    GDL_SAVED_OWN(0x000F0000u); /* raw SW/LW: s0 s1 s2 s3 (saved_width_own.py) */
    const gaddr state = 0x80258010u;
    const gaddr config = 0x8013E2F0u;
    (void)gdl_guest_frame(0x28u);
    gaddr cursor = GVAR(gaddr, state);
    uint64_t result = 0;
    int32_t pos;
    gaddr base;
    gdl_guest_regs args = {0};
    if (cursor) {
        pos = GVAR(uint16_t, state + 0x14u);
        base = GVAR(gaddr, config) + GVAR(uint16_t, state + 4u);
        uint8_t expected = GVAR(uint8_t, state + 0x1Au);
        if (gdl_hw_read8(base + pos) != expected) {
            if (GVAR(uint8_t, state + 0x18u) != 0xffu)
                ++GVAR(uint8_t, state + 0x18u);
            uint8_t retries = GVAR(uint8_t, state + 7u);
            args.a[0] = base + pos;
            args.a[2] = expected;
            args.a[3] = cursor;
            if (retries) {
                args.a[1] = GVAR(gaddr, config + 8u);
                GVAR(uint8_t, state + 7u) = retries - 1u;
                gdl_guest_call(0x800DB2A4u, &args);
                result = args.v0_64;
                goto done;
            }
            if (GVAR(uint8_t, state + 0x19u) != 0xffu)
                ++GVAR(uint8_t, state + 0x19u);
            --pos;
            if (!GVAR(uint8_t, config + 4u)) {
                args.a[0] = 0x8013E350u;
                args.a[1] = (uint32_t)pos;
                gdl_guest_call(0x800116D0u, &args);
                result = args.v0_64;
                goto done;
            }
        }
        GVAR(uint8_t, state + 7u) = GVAR(uint8_t, config + 4u);
        if (--pos >= 0)
            goto encode;
        GVAR(gaddr, state) = 0;
    }
    args = (gdl_guest_regs){0};
    gdl_guest_call(0x800CA84Cu, &args);
    if (!args.v0_64)
        goto done;
    pos = GVAR(uint16_t, state + 0x14u);
    base = GVAR(gaddr, config) + GVAR(uint16_t, state + 4u);
    if (!cursor)
        GVAR(uint8_t, state + 7u) = GVAR(uint8_t, config + 4u);
    cursor = GVAR(gaddr, state);

encode:;
    uint8_t value;
    if (pos & (pos - 1)) {
        --cursor;
        value = GVAR(uint8_t, cursor);
        GVAR(gaddr, state) = cursor;
        for (unsigned bit = 0; bit < 9; ++bit)
            if (pos & (1u << bit))
                GVAR(uint8_t, state + 0x1Du + bit) ^= value;
    } else if (pos) {
        unsigned bit = 0;
        while ((1u << bit) != (uint32_t)pos)
            ++bit;
        value = GVAR(uint8_t, state + 0x1Du + bit);
    } else {
        value = GVAR(uint8_t, state + 0x1Cu);
    }
    uint8_t parity = GVAR(uint8_t, state + 0x1Cu);
    GVAR(uint16_t, state + 0x14u) = (uint16_t)pos;
    GVAR(uint8_t, state + 0x1Cu) = parity ^ value;
    if (gdl_hw_read8(base + pos) != value) {
        args = (gdl_guest_regs){0};
        args.a[0] = base + pos;
        args.a[1] = GVAR(gaddr, config + 8u);
        args.a[2] = value;
        args.a[3] = cursor;
        if (!(pos & (pos - 1)))
            --args.a[3];
        gdl_guest_call(0x800DB2A4u, &args);
        result = args.v0_64;
    } else {
        result = UINT64_C(0xFFFFFFFF80140000);
    }
    GVAR(uint8_t, state + 0x1Au) = value;
done:
    gdl_guest_frame_release();
    return result;
}

/* 0x800CA84C selects the next changed record and prepares its parity bytes. */
uint32_t eeprom_begin_record(void)
{
    GDL_SAVED_OWN(0x000F0000u); /* raw SW/LW: s0 s1 s2 s3 (saved_width_own.py) */
    const gaddr state = 0x80258010u;
    (void)gdl_guest_frame(0x28u);
    for (unsigned group = 0; group < 4; ++group) {
        uint8_t difference = GVAR(uint8_t, 0x8020DF8Cu + group) ^
                             GVAR(uint8_t, 0x8020DF90u + group);
        if (!(difference & ~GVAR(uint8_t, EEPROM_SLOT_BITS + group)))
            continue;
        unsigned bit = 0;
        while (!(difference & (1u << bit)))
            ++bit;
        unsigned record = group * 8u + bit;
        gaddr descriptor = 0x8013E228u + record * 8u;
        uint16_t offset = GVAR(uint16_t, descriptor);
        if (record == 0)
            offset = (uint16_t)StRecordOffset(GVAR(uint8_t, 0x8020D842u));
        GVAR(uint16_t, state + 4u) = offset;
        GVAR(gaddr, state) = GVAR(gaddr, descriptor + 4u);
        uint16_t bytes = GVAR(uint16_t, descriptor + 2u);
        GVAR(uint16_t, state + 0x16u) = bytes;
        GVAR(gaddr, state) += bytes;
        uint32_t slots = (uint32_t)StRoundUp(bytes);
        if ((int32_t)(offset + slots) >= 0x910) {
            gdl_guest_regs args = {0};
            args.a[0] = 0x8013E2FCu;
            args.a[1] = EEPROM_SLOT_BITS;
            args.a[2] = 0x8020DF90u;
            args.a[3] = slots;
            gdl_guest_call(0x800116D0u, &args);
            break;
        }
        GVAR(uint16_t, state + 0x14u) = (uint16_t)(slots - 1u);
        gdl_call_i4(0x800CD8D0u, state + 0x1Cu, 0, slots - bytes, slots);
        GVAR(uint8_t, 0x8020DF8Cu + group) ^= (uint8_t)(1u << bit);
        gdl_guest_frame_release();
        return 1;
    }
    gdl_guest_frame_release();
    return 0;
}

/* Five operator audit groups have independent field layouts and RAM buffers. */
#define EEPROM_AUDIT_FORMAT 0x8013E0A4u
#define EEPROM_AUDIT_RECORD 0x8013E240u

/* 0x800CB258 loads the records. A corrected or discarded record is rewritten. */
uint32_t eeprom_load_audits(uint64_t clear)
{
    GDL_SAVED_OWN(0x003F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 (saved_width_own.py) */
    (void)gdl_guest_frame(0x30u);
    for (unsigned group = 0; group < 5; ++group) {
        gaddr record = EEPROM_AUDIT_RECORD + group * 8u;
        gaddr buffer = GVAR(gaddr, record + 4u);
        int64_t status = -2;
        if (!clear)
            status = eeprom_decode_record(GVAR(uint16_t, record), buffer,
                                          GVAR(uint16_t, record + 2u));
        if (status < -1)
            gdl_call_i4(0x800CD8D0u, buffer, 0, GVAR(uint16_t, record + 2u), 0);
        if (status < 0)
            eeprom_update_bit(group + 3u);
    }
    gdl_guest_frame_release();
    return 0;
}

/* 0x800CB30C */
int64_t eeprom_read_audit(uint64_t group, uint64_t field)
{
    if (group >= 5)
        return -1;
    gaddr format = EEPROM_AUDIT_FORMAT + (uint32_t)group * 16u;
    if (field >= GVAR(uint8_t, format + 14u))
        return -1;
    unsigned width = GVAR(uint8_t, format + 15u);
    gaddr buffer = GVAR(gaddr, EEPROM_AUDIT_RECORD + (uint32_t)group * 8u + 4u);
    gaddr at = buffer + (uint32_t)field * width;
    int64_t result = GVAR(uint8_t, at);
    for (unsigned i = 1; i < width; ++i)
        result |= (int32_t)((uint32_t)GVAR(uint8_t, at + i) << ((i * 8u) & 31u));
    return result;
}

/* 0x800CB398 */
uint64_t eeprom_write_audit(uint64_t group, uint64_t field, uint64_t value)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    (void)gdl_guest_frame(0x18u);
    uint64_t result = UINT64_MAX;
    if (group < 5) {
        gaddr format = EEPROM_AUDIT_FORMAT + (uint32_t)group * 16u;
        if (field < GVAR(uint8_t, format + 14u)) {
            unsigned width = GVAR(uint8_t, format + 15u);
            unsigned bit = (unsigned)group + 3u;
            GVAR(uint8_t, EEPROM_SLOT_BITS) |= (uint8_t)(1u << bit);
            gaddr record = EEPROM_AUDIT_RECORD + (uint32_t)group * 8u;
            uint32_t offset = (uint32_t)field * width;
            result = value;
            if (width < 4)
                result &= (1u << (width * 8u)) - 1u;
            int32_t remaining = (int32_t)result;
            for (unsigned i = 0; i < width; ++i) {
                gaddr buffer = GVAR(gaddr, record + 4u);
                GVAR(uint8_t, buffer + offset + i) = (uint8_t)remaining;
                remaining >>= 8;
            }
            eeprom_update_bit(bit);
            /* The callee restores the live s0 through SW/LW. */
            result = (uint64_t)(int64_t)(int32_t)result;
        }
    }
    gdl_guest_frame_release();
    return result;
}

/* 0x800CB484 halves each byte in a byte-wide audit group. */
int64_t eeprom_halve_audit(uint64_t group)
{
    (void)gdl_guest_frame(0x18u);
    int64_t result = -1;
    if (group < 5 && GVAR(uint8_t, EEPROM_AUDIT_FORMAT + (uint32_t)group * 16u + 15u) < 2) {
        gaddr record = EEPROM_AUDIT_RECORD + (uint32_t)group * 8u;
        unsigned bit = (unsigned)group + 3u;
        gaddr buffer = GVAR(gaddr, record + 4u);
        GVAR(uint8_t, EEPROM_SLOT_BITS) |= (uint8_t)(1u << bit);
        unsigned bytes = GVAR(uint16_t, record + 2u);
        for (unsigned i = 0; i < bytes; ++i)
            GVAR(uint8_t, buffer + i) >>= 1;
        eeprom_update_bit(bit);
        result = 0;
    }
    gdl_guest_frame_release();
    return result;
}

/* 0x800CB53C */
int64_t eeprom_clear_audit(uint64_t group)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    (void)gdl_guest_frame(0x18u);
    int64_t result = -1;
    if (group < 5) {
        unsigned bit = (unsigned)group + 3u;
        GVAR(uint8_t, EEPROM_SLOT_BITS) |= (uint8_t)(1u << bit);
        gaddr record = EEPROM_AUDIT_RECORD + (uint32_t)group * 8u;
        gdl_call_i4(0x800CD8D0u, GVAR(gaddr, record + 4u), 0,
                    GVAR(uint16_t, record + 2u), 0);
        eeprom_update_bit(bit);
        result = 0;
    }
    gdl_guest_frame_release();
    return result;
}

#define EEPROM_FIELD_LAYOUT 0x8013DF68u
#define EEPROM_NIBBLES 0x8020D7C0u
#define EEPROM_LOW_BYTES 0x8020D848u

/* 0x800CAF68. Each layout word selects a span of one to eight nibbles
 * and optionally a separate low byte. Nibbles are stored least significant first. */
int64_t eeprom_read_field(uint64_t index)
{
    if (index >= 79)
        return -1;
    uint32_t layout = GVAR(uint32_t, EEPROM_FIELD_LAYOUT + 4u * (uint32_t)index);
    unsigned start = (layout >> 5) & 0x1ffu;
    unsigned count = ((layout >> 14) & 7u) + 1u;
    uint32_t value = 0;
    for (unsigned pos = start + count; pos > start;) {
        --pos;
        uint8_t byte = GVAR(uint8_t, EEPROM_NIBBLES + (pos >> 1));
        value = (value << 4) | ((byte >> (4u * (pos & 1u))) & 15u);
    }
    unsigned low = layout & 31u;
    if (low)
        value = (value << 8) | GVAR(uint8_t, EEPROM_LOW_BYTES + low - 1u);
    return (int32_t)value;
}

/* 0x800CB050 */
int64_t eeprom_write_field(uint64_t index, uint64_t input)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    (void)gdl_guest_frame(0x20u);
    if (index >= 79) {
        gdl_guest_frame_release();
        return -1;
    }
    uint32_t layout = GVAR(uint32_t, EEPROM_FIELD_LAYOUT + 4u * (uint32_t)index);
    unsigned low = layout & 31u;
    uint32_t value = (uint32_t)input;
    if (low) {
        GVAR(uint8_t, EEPROM_SLOT_BITS) |= 1u;
        GVAR(uint8_t, EEPROM_LOW_BYTES + low - 1u) = (uint8_t)value;
        eeprom_update_bit(0);
        value >>= 8;
    }
    unsigned pos = (layout >> 5) & 0x1ffu;
    unsigned count = ((layout >> 14) & 7u) + 1u;
    GVAR(uint8_t, EEPROM_SLOT_BITS) |= 6u;
    gaddr at = EEPROM_NIBBLES + (pos >> 1);
    if (pos & 1u) {
        uint8_t byte = GVAR(uint8_t, at);
        GVAR(uint8_t, at) = (uint8_t)((byte & 15u) | (value << 4));
        ++at;
        value >>= 4;
        --count;
    }
    while (count >= 2) {
        GVAR(uint8_t, at) = (uint8_t)value;
        ++at;
        value >>= 8;
        count -= 2;
    }
    if (count)
        GVAR(uint8_t, at) = (uint8_t)((GVAR(uint8_t, at) & 0xf0u) | (value & 15u));
    eeprom_update_bit(1);
    eeprom_update_bit(2);
    gdl_guest_frame_release();
    return 0;
}

/* 0x800CB19C */
int64_t eeprom_add_field(uint64_t index, uint64_t delta)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    (void)gdl_guest_frame(0x20u);
    int64_t value = eeprom_read_field(index);
    if (value >= 0) {
        value = (int32_t)((uint32_t)value + (uint32_t)delta);
        eeprom_write_field(index, (uint64_t)value);
    }
    gdl_guest_frame_release();
    return value;
}

/* 0x800CB1F0 caps the increment at the remaining distance to 65535. */
int64_t eeprom_add_field_capped(uint64_t index, int64_t delta)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    (void)gdl_guest_frame(0x20u);
    int64_t value = eeprom_read_field(index);
    if (value != -1) {
        int32_t available = (int32_t)(65535u - (uint32_t)value);
        if (delta > available)
            delta = available;
        if (delta)
            value = eeprom_add_field(index, (uint64_t)delta);
    }
    gdl_guest_frame_release();
    return value;
}

/* 0x800CB5C4. Overflow of a byte counter scales the configured groups together. */
int64_t eeprom_add_audit(uint64_t group, uint64_t field, uint64_t delta)
{
    GDL_SAVED_OWN(0x003F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 (saved_width_own.py) */
    (void)gdl_guest_frame(0x30u);
    int64_t result = eeprom_read_audit(group, field);
    if (result >= 0) {
        result = (int32_t)((uint32_t)result + (uint32_t)delta);
        gaddr format = EEPROM_AUDIT_FORMAT + (uint32_t)group * 16u;
        if (result >= 256 && GVAR(uint8_t, format + 15u) == 1u) {
            unsigned mask = GVAR(uint16_t, format + 12u);
            for (int bit = 4; bit >= 0; --bit) {
                if ((mask & (1u << bit)) && eeprom_halve_audit((unsigned)bit) < 0) {
                    result = -1;
                    goto done;
                }
            }
            result >>= 1;
        }
        eeprom_write_audit(group, field, (uint64_t)result);
    }
done:
    gdl_guest_frame_release();
    return result;
}

/* 0x800CBE50. Bin zero ends at the first threshold; the last bin is open-ended. */
int64_t eeprom_count_sample(uint64_t group, uint64_t sample)
{
    (void)gdl_guest_frame(0x18u);
    int64_t result = -1;
    if (group < 6u) {
        gaddr format = EEPROM_AUDIT_FORMAT + (uint32_t)group * 16u;
        uint64_t threshold = (uint64_t)(int64_t)GVAR(int32_t, format + 4u);
        unsigned bin = 0;
        if (sample >= threshold) {
            bin = 1;
            uint64_t remaining = (uint64_t)(int64_t)(int32_t)((uint32_t)sample - (uint32_t)threshold);
            int last = (int)GVAR(uint8_t, format + 14u) - 1;
            if (last > 1) {
                uint64_t width = (uint64_t)(int64_t)GVAR(int32_t, format + 8u);
                while ((int)bin < last && remaining >= width) {
                    ++bin;
                    remaining = (uint64_t)(int64_t)(int32_t)((uint32_t)remaining - (uint32_t)width);
                }
            }
        }
        result = eeprom_add_audit(group, bin, 1u);
    }
    gdl_guest_frame_release();
    return result;
}

/* 0x800CBF90. Publish the pending bit and optional length before loading the pointer. */
int64_t eeprom_open_slot(uint64_t slot, uint64_t length_out)
{
    if (slot >= 15u) return 0;
    unsigned bit = (unsigned)slot + 10u;
    GVAR(uint8_t, EEPROM_SLOT_BITS + (bit >> 3)) |= (uint8_t)(1u << (bit & 7u));
    gaddr descriptor = 0x8013E228u + bit * 8u;
    if (length_out)
        GVAR(uint32_t, (gaddr)length_out) = GVAR(uint16_t, descriptor + 2u);
    return GVAR(int32_t, descriptor + 4u);
}

/* 0x800CBEDC. Correctable records keep their decoded data and are rewritten. */
uint32_t eeprom_load_slots(uint64_t clear)
{
    GDL_SAVED_OWN(0x003F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 (saved_width_own.py) */
    (void)gdl_guest_frame(0x30u);
    for (unsigned slot = 0; slot < 15u; ++slot) {
        gaddr descriptor = 0x8013E278u + slot * 8u;
        gaddr buffer = GVAR(gaddr, descriptor + 4u);
        int64_t status = -2;
        if (clear == 0)
            status = eeprom_decode_record(GVAR(uint16_t, descriptor), buffer,
                                          GVAR(uint16_t, descriptor + 2u));
        if (status < -1)
            gdl_call_i4(0x800CD8D0u, buffer, 0, GVAR(uint16_t, descriptor + 2u), 0);
        if (status < 0)
            eeprom_update_bit(slot + 10u);
    }
    gdl_guest_frame_release();
    return 0;
}

/* Each sample has a four-byte sum followed by a two-byte count. The MIPS
 * byte offset wraps as a word before the signed comparison with the length. */
#define EEPROM_SAMPLE_BANKS 0x8013E268u

/* 0x800CC1BC */
uint32_t eeprom_load_sample_banks(uint64_t clear)
{
    GDL_SAVED_OWN(0x003F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 (saved_width_own.py) */
    (void)gdl_guest_frame(0x30u);
    for (unsigned bank = 0; bank < 2; ++bank) {
        gaddr descriptor = EEPROM_SAMPLE_BANKS + 8u * bank;
        gaddr buffer = GVAR(gaddr, descriptor + 4u);
        int64_t status = -2;
        if (!clear)
            status = eeprom_decode_record(GVAR(uint16_t, descriptor), buffer,
                                          GVAR(uint16_t, descriptor + 2u));
        if (status < -1)
            gdl_call_i4(0x800CD8D0u, buffer, 0, GVAR(uint16_t, descriptor + 2u), 0);
        if (status < 0)
            eeprom_update_bit(bank + 8u);
    }
    gdl_guest_frame_release();
    return 0;
}

/* 0x800CC270 */
int64_t eeprom_accumulate_sample(uint64_t bank, int64_t index, uint64_t value)
{
    (void)gdl_guest_frame(0x18u);
    int64_t result = 0;
    if (bank < 2u) {
        result = (int64_t)bank * 8;
        gaddr descriptor = EEPROM_SAMPLE_BANKS + (uint32_t)result;
        if (index >= 0) {
            uint32_t triple = (uint32_t)index * 3u;
            result = (int32_t)triple;
            int32_t offset = (int32_t)(triple * 2u);
            if (offset < GVAR(uint16_t, descriptor + 2u)) {
                gaddr p = GVAR(gaddr, descriptor + 4u) + (uint32_t)offset;
                uint32_t sum = (uint32_t)value;
                for (unsigned i = 0; i < 4; ++i)
                    sum += (uint32_t)GVAR(uint8_t, p + i) << (8u * i);
                uint8_t low = GVAR(uint8_t, p + 4u);
                for (unsigned i = 0; i < 4; ++i)
                    GVAR(uint8_t, p + i) = (uint8_t)(sum >> (8u * i));
                if (low == 255) {
                    uint8_t high = GVAR(uint8_t, p + 5u);
                    GVAR(uint8_t, p + 4u) = 0;
                    if (high != 255)
                        GVAR(uint8_t, p + 5u) = (uint8_t)(high + 1);
                } else {
                    GVAR(uint8_t, p + 4u) = (uint8_t)(low + 1);
                }
                result = eeprom_update_bit((uint32_t)bank + 8u);
            }
        }
    }
    gdl_guest_frame_release();
    return result;
}

/* 0x800CC348 */
int64_t eeprom_clear_sample(uint64_t bank, int64_t index)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    (void)gdl_guest_frame(0x18u);
    int64_t result = -1;
    if (bank < 2u && index >= 0) {
        gaddr descriptor = EEPROM_SAMPLE_BANKS + (uint32_t)bank * 8u;
        int32_t offset = (int32_t)((uint32_t)index * 6u);
        if (offset < GVAR(uint16_t, descriptor + 2u)) {
            gaddr p = GVAR(gaddr, descriptor + 4u) + (uint32_t)offset;
            gdl_call_i4(0x800CD8D0u, p, 0, 6u, 0);
            eeprom_update_bit((uint32_t)bank + 8u);
            result = 0;
        }
    }
    gdl_guest_frame_release();
    return result;
}

/* 0x800CC488 */
int64_t eeprom_sample_count(uint64_t bank, int64_t index)
{
    if (bank >= 2u || index < 0)
        return -1;
    gaddr descriptor = EEPROM_SAMPLE_BANKS + (uint32_t)bank * 8u;
    int32_t offset = (int32_t)((uint32_t)index * 6u);
    if (offset >= GVAR(uint16_t, descriptor + 2u))
        return -1;
    gaddr p = GVAR(gaddr, descriptor + 4u) + (uint32_t)offset;
    return ((unsigned)GVAR(uint8_t, p + 5u) << 8) | GVAR(uint8_t, p + 4u);
}

/* 0x800CC3C8. The six-byte records need not be word-aligned. */
int64_t eeprom_sample_average(uint64_t bank, int64_t index)
{
    if (bank >= 2u || index < 0)
        return -1;
    gaddr descriptor = EEPROM_SAMPLE_BANKS + (uint32_t)bank * 8u;
    int32_t offset = (int32_t)((uint32_t)index * 6u);
    if (offset >= (int32_t)GVAR(uint16_t, descriptor + 2u))
        return -1;
    gaddr p = GVAR(gaddr, descriptor + 4u) + (uint32_t)offset;
    int count = (GVAR(uint8_t, p + 5u) << 8) | GVAR(uint8_t, p + 4u);
    if (count == 0)
        return 0;
    uint32_t sum = 0;
    for (int i = 3; i >= 0; --i)
        sum = (sum << 8) | GVAR(uint8_t, p + (unsigned)i);
    return (int32_t)sum / count;
}

/* 0x800CABB8 loads the two EEPROM images and initializes their record tables. */
int64_t eeprom_boot_post(void)
{
    GDL_SAVED_OWN(0x000F0000u); /* raw SW/LW: s0 s1 s2 s3 (saved_width_own.py) */
    const gaddr state = 0x80258010u;
    const gaddr image = 0x8020D7C0u;
    const uint32_t saved_s0 = (uint32_t)gdl_guest_gpr_read64(16u);
    const uint32_t saved_s1 = (uint32_t)gdl_guest_gpr_read64(17u);
    const uint32_t saved_s2 = (uint32_t)gdl_guest_gpr_read64(18u);
    const uint32_t saved_s3 = (uint32_t)gdl_guest_gpr_read64(19u);
    const uint32_t saved_ra = (uint32_t)gdl_guest_gpr_read64(31u);
    const gaddr frame = gdl_guest_frame(0xB0u);
    GVAR(uint32_t, frame + 0x98u) = saved_s0;
    GVAR(uint32_t, frame + 0x9Cu) = saved_s1;
    GVAR(uint32_t, frame + 0xA0u) = saved_s2;
    GVAR(uint32_t, frame + 0xA4u) = saved_s3;
    GVAR(uint32_t, frame + 0xA8u) = saved_ra;
    GVAR(uint8_t, state + 0x19u) = 0;
    GVAR(uint8_t, state + 0x18u) = 0;

    int64_t primary = eeprom_decode_record(0u, image, 0x87);
    const uint32_t rounded = (uint32_t)StRoundUp(0x87);
    int64_t secondary = eeprom_decode_record(rounded, frame + 0x10u, 0x87);
    int64_t selected = primary;
    uint32_t initialize = 0;
    uint32_t early_return = 0;
    const uint8_t present = GVAR(uint8_t, 0x8013E2F4u);

    if (primary < 0 && !present) {
        if (primary >= secondary)
            selected = secondary;
        early_return = 1u;
    } else if (primary < secondary) {
        selected = secondary;
        GVAR(uint8_t, 0x8020DF88u) |= 2u;
        for (uint32_t i = 0u; i < 0x87u; ++i)
            GVAR(uint8_t, image + i) = GVAR(uint8_t, frame + 0x10u + i);
        if (present)
            eeprom_update_bit(1u);
    } else if (secondary < primary) {
        selected = primary;
        GVAR(uint8_t, 0x8020DF88u) |= 4u;
        if (present)
            eeprom_update_bit(2u);
        if (primary < 0 && present)
            eeprom_update_bit(1u);
    }

    if (!early_return) {
        uint32_t signature = 0;
        for (int i = 3; i >= 0; --i)
            signature = (signature << 8) | GVAR(uint8_t, image + 0x83u + (uint32_t)i);
        if (signature != 0x4A5EAD22u || selected < -1) {
            GVAR(uint8_t, state + 0x18u) = 0;
            GVAR(uint8_t, state + 0x19u) = 0;
            initialize = 1;
        }
    }

    if (!early_return && initialize) {
        gdl_call_i4(0x800CD8D0u, image, 0u, 0x87u, 0u);
        gdl_guest_regs clear_secondary = {0};
        clear_secondary.a[0] = image + 0x88u;
        clear_secondary.a[1] = 0u;
        clear_secondary.a[2] = 0x1Cu;
        clear_secondary.a[3] = 0u;
        clear_secondary.capture_a64 = 0x0Fu;
        gdl_guest_call(0x800CD8D0u, &clear_secondary);
        GVAR(uint8_t, image + 0x82u) = 0;
        gdl_guest_regs defaults = {0};
        defaults.a64[0] = clear_secondary.a64[0];
        defaults.a64[1] = clear_secondary.a64[1];
        defaults.a64[2] = clear_secondary.a64[2];
        defaults.a64[3] = clear_secondary.a64[3];
        defaults.a64_mask = 0x0Fu;
        defaults.capture_a64 = 0x0Fu;
        defaults.use_s0_64 = 1u;
        defaults.s0_64 = (uint64_t)(int64_t)(int32_t)0x80210000u;
        defaults.use_s1_64 = 1u;
        defaults.s1_64 = (uint64_t)(int64_t)(int32_t)image;
        defaults.use_s2_64 = 1u;
        defaults.s2_64 = (uint64_t)selected;
        defaults.use_s3_64 = 1u;
        defaults.s3_64 = initialize;
        gdl_guest_call_at(0x800DD03Cu, &defaults, clear_secondary.v0_64,
                          0x800CAE38u, frame);
        GVAR(uint8_t, image + 0x83u) = 0x22u;
        GVAR(uint8_t, image + 0x84u) = 0xADu;
        GVAR(uint8_t, image + 0x85u) = 0x5Eu;
        GVAR(uint8_t, image + 0x86u) = 0x4Au;
        if (GVAR(uint8_t, 0x8013E2F4u)) {
            eeprom_update_bit(1u);
            eeprom_update_bit(2u);
            eeprom_update_bit(0u);
        }
    } else if (!early_return) {
        const uint32_t offset = (uint32_t)StRecordOffset(GVAR(uint8_t, 0x8020D842u));
        int64_t record_status = eeprom_decode_record(offset, image + 0x88u, 0x1C);
        if (record_status < -1)
            gdl_call_i4(0x800CD8D0u, image + 0x88u, 0u, 0x1Cu, 0u);
        if (record_status < 0 && GVAR(uint8_t, 0x8013E2F4u))
            eeprom_update_bit(0u);
    }

    if (!early_return) {
        (void)eeprom_load_audits(initialize);
        (void)eeprom_load_slots(initialize);
        (void)eeprom_load_sample_banks(initialize);
    }

    int64_t result = selected;
    if (!early_return && (result >= 0 || GVAR(uint8_t, 0x8013E2F4u))) {
        GVAR(uint8_t, state + 0x1Bu) = 1;
        gdl_guest_regs read_args = {0};
        read_args.a64[0] = 0x1Bu;
        read_args.a64_mask = 1u;
        read_args.capture_a64 = 1u;
        gdl_guest_call_at(0x800CAF68u, &read_args, 1u, 0x800CAF28u, frame);
        result = (int64_t)read_args.v0_64;
        const uint32_t update = GVAR(uint8_t, state + 0x19u) +
                                GVAR(uint8_t, state + 0x18u);
        if (update) {
            gdl_guest_regs add_args = {0};
            add_args.a64[0] = 0x1Bu;
            add_args.a64[1] = update;
            add_args.a64_mask = 3u;
            add_args.capture_a64 = 1u;
            gdl_guest_call_at(0x800CB19Cu, &add_args, read_args.v0_64,
                              0x800CAF44u, frame);
            result = (int64_t)add_args.v0_64;
        }
    }

    gdl_guest_gpr_out_set(16u, (uint64_t)(int64_t)(int32_t)GVAR(uint32_t, frame + 0x98u));
    gdl_guest_gpr_out_set(17u, (uint64_t)(int64_t)(int32_t)GVAR(uint32_t, frame + 0x9Cu));
    gdl_guest_gpr_out_set(18u, (uint64_t)(int64_t)(int32_t)GVAR(uint32_t, frame + 0xA0u));
    gdl_guest_gpr_out_set(19u, (uint64_t)(int64_t)(int32_t)GVAR(uint32_t, frame + 0xA4u));
    gdl_guest_gpr_out_set(31u, (uint64_t)(int64_t)(int32_t)GVAR(uint32_t, frame + 0xA8u));
    gdl_guest_frame_release();
    return result;
}


/* Operator histogram text.  Histogram n uses audit group n; its format entry at 0x8013E0A4 + 16 * n holds the
 * title string (+0), the first bucket value (+4), the bucket step (+8), the bucket count (+14) and the bytes per
 * count (+15).  A title may continue after a tab with one tab-separated label per bucket; without labels the
 * buckets are numbered ranges.  0x800CB6E0 measures the histogram and keeps what the per-bucket lines need in
 * EEPROM_HIST_STATE; 0x800CBA50 then formats one bucket line at a time. */
#define EEPROM_HIST_STATE 0x8020DFB0u        /* +0 group+1, +4 largest count, +8 total, +0xC label column width,
                                              * +0x10 first-number digits, +0x14 second-number digits,
                                              * +0x18 the title's tab (0: numbered), +0x1C bar text, +0x20 its length */
#define EEPROM_HIST_BAR_TEXT 0x8013E33Cu     /* bar text used when the caller passes none */
#define EEPROM_HIST_DASH 0x8013E344u         /* "-" between the two numbers of a range */
#define EEPROM_HIST_OPEN_END 0x8013E348u     /* four bytes marking the open-ended last range */
#define EEPROM_HIST_SEPARATOR 0x8013E340u    /* two bytes closing the label column */

static int64_t eeprom_histogram_text_body(uint64_t group, uint64_t buffer, int64_t size,
                                          uint64_t largest_out, gaddr median_out, gaddr bar)
{
    const gaddr state = EEPROM_HIST_STATE;
    GVAR(uint32_t, state) = 0;
    if (group >= 5)
        return -1;
    if (buffer == 0 || size <= 0)
        return -1;
    if (bar == 0)
        bar = EEPROM_HIST_BAR_TEXT;
    GVAR(gaddr, state + 0x1Cu) = bar;
    GVAR(uint32_t, state + 0x20u) = gdl_strlen(GPTR(const char, bar));

    const gaddr format = EEPROM_AUDIT_FORMAT + (uint32_t)group * 16u;
    const gaddr title = GVAR(gaddr, format);
    const gaddr out = (uint32_t)buffer;

    /* The title up to its first tab, without the terminator; it must leave room for one. */
    uint32_t n = 0;
    for (;;) {
        int8_t c = GVAR(int8_t, title + n);
        if (c == 0 || c == '\t')
            break;
        GVAR(uint8_t, out + n) = (uint8_t)c;
        ++n;
        if ((int64_t)(int32_t)n >= size)
            return -1;
    }
    /* A title ending in a colon hides the median marker. */
    if (GVAR(int8_t, out + n - 1u) == ':') {
        GVAR(uint8_t, out + n - 1u) = 0;
        if (median_out)
            GVAR(int32_t, median_out) = -1;
        median_out = 0;
    }
    GVAR(uint8_t, out + n) = 0;
    GVAR(gaddr, state + 0x18u) = 0;

    gaddr at = title + n;
    if (GVAR(int8_t, at) != 0) {
        /* Labelled buckets: exactly one label per bucket; the column is as wide as the widest label plus its tab. */
        GVAR(gaddr, state + 0x18u) = at;
        uint32_t widest = 0;
        unsigned count = GVAR(uint8_t, format + 14u);
        for (unsigned label = 0; label < count; ++label) {
            gaddr start = at;
            int8_t c;
            do
                c = GVAR(int8_t, ++at);
            while (c != 0 && c != '\t');
            uint32_t width = at - start;
            if (widest < width)
                widest = width;
            if (label == (unsigned)GVAR(uint8_t, format + 14u) - 1u) {
                if (GVAR(int8_t, at) != 0)
                    return -1; /* more labels than buckets */
                break;
            }
            if (GVAR(int8_t, at) == 0)
                return -1;     /* fewer labels than buckets */
        }
        GVAR(uint32_t, state + 0x0Cu) = widest;
    } else {
        /* Numbered buckets: "first-last" columns sized for the largest numbers; the last bucket is open-ended. */
        if (GVAR(uint8_t, format + 14u) < 2u)
            return -1;
        uint32_t last = (uint32_t)(GVAR(uint8_t, format + 14u) - 2u) * GVAR(uint32_t, format + 8u) - 1u
                        + GVAR(uint32_t, format + 4u);
        GVAR(uint32_t, state + 0x10u) = eeprom_decimal_digits((int32_t)(last + 1u));
        if (GVAR(int32_t, format + 8u) == 1)
            last = GVAR(uint32_t, format + 4u) - 1u;
        if (last == 0) {
            GVAR(uint32_t, state + 0x14u) = 0;
            GVAR(uint32_t, state + 0x0Cu) = GVAR(uint32_t, state + 0x10u);
        } else {
            uint32_t digits = eeprom_decimal_digits((int32_t)last);
            GVAR(uint32_t, state + 0x14u) = digits;
            GVAR(uint32_t, state + 0x0Cu) = GVAR(uint32_t, state + 0x10u) + digits + 1u;
        }
        uint32_t first = GVAR(uint32_t, state + 0x10u);
        uint32_t width = GVAR(uint32_t, state + 0x0Cu);
        if (width < first + 4u) {
            if ((int32_t)(width - first) >= 3)
                GVAR(uint32_t, state + 0x0Cu) = first + 4u;
            else if ((int32_t)width < (int32_t)(first + 1u))
                GVAR(uint32_t, state + 0x0Cu) = first + 1u;
        }
    }
    GVAR(uint32_t, state + 0x0Cu) += 2u;

    /* Largest and total count; an unreadable bucket fails. */
    uint32_t largest = 0, total = 0;
    for (unsigned bucket = 0; bucket < GVAR(uint8_t, format + 14u); ++bucket) {
        int64_t count = eeprom_read_audit(group, bucket);
        if (count < 0)
            return -1;
        if ((uint64_t)largest < (uint64_t)count)
            largest = (uint32_t)count;
        total += (uint32_t)count;
    }
    GVAR(uint32_t, state + 4u) = largest;
    GVAR(uint32_t, state + 8u) = total;
    if (largest_out)
        GVAR(uint32_t, (uint32_t)largest_out) = largest;
    if (median_out) {
        /* The median bucket: the first one at which the remaining half of the total is reached. */
        int32_t remaining = (int32_t)(total + 1u) >> 1;
        unsigned bucket = 0;
        for (; bucket < GVAR(uint8_t, format + 14u); ++bucket) {
            int64_t count = eeprom_read_audit(group, bucket);
            if (count >= remaining)
                break;
            remaining = (int32_t)((uint32_t)remaining - (uint32_t)count);
        }
        GVAR(uint32_t, median_out) = bucket;
    }
    GVAR(uint32_t, state) = (uint32_t)group + 1u;
    gaddr tab = GVAR(gaddr, state + 0x18u);
    if (tab == 0)
        return (int32_t)gdl_strlen(GPTR(const char, GVAR(gaddr, format)));
    return (int32_t)(tab - (GVAR(uint32_t, format) + 1u));
}

/* 0x800CB6E0. Writes histogram `group`'s title into buffer (size bytes) and measures its buckets.  Returns the
 * title length (labelled: the title's length up to its tab, minus one), or -1. */
int64_t eeprom_histogram_text(uint64_t group, uint64_t buffer, int64_t size, uint64_t largest_out,
                              uint32_t median_out, uint32_t bar)
{
    GDL_SAVED_OWN(0x00FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 (saved_width_own.py) */
    (void)gdl_guest_frame(0x38u);
    int64_t result = eeprom_histogram_text_body(group, buffer, size, largest_out, median_out, bar);
    gdl_guest_frame_release();
    return result;
}

#define EEPROM_HIST_LINE_BREAK_PC 0x800CBD3Cu /* BREAK 6: count * 100 == INT32_MIN divided by a total of -1 */
#define EEPROM_HIST_LINE_BREAK_GPRS ((1u << 1) | (1u << 2) | (1u << 4) | (1u << 17) | (1u << 18) | (1u << 23) | (1u << 29) | (1u << 31))

static void eeprom_histogram_line_overflow(uint32_t product, uint32_t total, gaddr out, uint32_t count_digits,
                                           int64_t count, gaddr frame)
{
    uint64_t live[32] = {0};
    live[1] = (uint64_t)(int64_t)(int32_t)0x80000000u;      /* at: the INT32_MIN operand of the overflow test */
    live[2] = (uint64_t)(int64_t)(int32_t)product;          /* v0: count * 100 */
    live[4] = (uint64_t)(int64_t)(int32_t)total;            /* a0: the total, -1 */
    live[17] = (uint64_t)(int64_t)(int32_t)out;             /* s1: output position */
    live[18] = (uint64_t)count_digits;                      /* s2: digits of the largest count */
    live[23] = (uint64_t)count;                             /* s7: this bucket's count */
    live[29] = (uint64_t)(int64_t)(int32_t)frame;           /* sp */
    live[31] = (uint64_t)(int64_t)(int32_t)0x800CBCF0u;     /* ra: return PC of the last JAL 0x800CD544 */
    gdl_guest_break(EEPROM_HIST_LINE_BREAK_PC, 0x0006000Du, EEPROM_HIST_LINE_BREAK_GPRS, live);
}

static int64_t eeprom_histogram_line_body(uint64_t line, uint64_t buffer, uint64_t size, gaddr frame)
{
    const gaddr state = EEPROM_HIST_STATE;
    int64_t count = eeprom_read_audit((int32_t)(GVAR(uint32_t, state) - 1u), line);
    if (count < 0 || buffer == 0)
        return -1;
    const gaddr format = EEPROM_AUDIT_FORMAT + (GVAR(uint32_t, state) - 1u) * 16u;
    /* Room left for the bar after the label column, the count, the percentage and their separators. */
    int32_t room = (int32_t)((uint32_t)size - GVAR(uint32_t, state + 0x0Cu)
                             - eeprom_decimal_digits(GVAR(int32_t, state + 4u)) - 7u);
    if (room <= 0)
        return -1;

    gaddr out = (uint32_t)buffer;
    gaddr labels = GVAR(gaddr, state + 0x18u);
    if (labels != 0) {
        /* Label number `line` after the title's tab, right-aligned in the label column.  Labels are counted by
         * their terminators, so a line past the last label reads on beyond the title's NUL. */
        gaddr end = labels + 1u, start = end;
        uint64_t passed = 0;
        for (;;) {
            int8_t c;
            while ((c = GVAR(int8_t, end)) != 0 && c != '\t')
                ++end;
            ++passed;
            if (line < passed)
                break;
            start = ++end;
        }
        uint32_t length = end - start;
        uint32_t column = GVAR(uint32_t, state + 0x0Cu);
        if (length + 2u < column) {
            OsMemset(GPTR(void, out), ' ', (int32_t)(column - length - 2u));
            out += GVAR(uint32_t, state + 0x0Cu) - length - 2u;
        }
        while (start < end)
            GVAR(uint8_t, out++) = GVAR(uint8_t, start++);
        out += 2u;
    } else {
        /* "first-last", or "first" for a one-value bucket, then "+" or the open-end mark on the last bucket. */
        unsigned dash = GVAR(uint32_t, state + 0x14u) != 0;
        uint32_t first = 0, last;
        if (line == 0) {
            last = GVAR(uint32_t, format + 4u) - 1u;
        } else {
            uint32_t step = GVAR(uint32_t, format + 8u);
            first = ((uint32_t)line - 1u) * step + GVAR(uint32_t, format + 4u);
            last = first + step - 1u;
        }
        OsNumFormat((int32_t)first, GPTR(char, out), GVAR(int32_t, state + 0x10u), 1);
        uint32_t first_digits = GVAR(uint32_t, state + 0x10u);
        out += first_digits;
        OsMemset(GPTR(void, out), ' ', (int32_t)(GVAR(uint32_t, state + 0x0Cu) - first_digits));
        uint64_t final = (uint64_t)((int64_t)GVAR(uint8_t, format + 14u) - 1);
        if (first != last) {
            if (line != final) {
                OsMemcpy(GPTR(void, out), GPTR(const void, EEPROM_HIST_DASH), (int32_t)dash);
                OsNumFormat((int32_t)last, GPTR(char, out + dash), GVAR(int32_t, state + 0x14u), 1);
                GVAR(uint8_t, out + dash + GVAR(uint32_t, state + 0x14u)) = ' ';
                goto column_done;
            }
        } else if (line != final) {
            goto column_done;
        }
        {
            int32_t spare = (int32_t)(GVAR(uint32_t, state + 0x0Cu) - GVAR(uint32_t, state + 0x10u) - 6u);
            if (spare < 0) {
                GVAR(uint8_t, out) = '+';
            } else {
                gaddr mark = out + (uint32_t)((int32_t)((uint32_t)spare + 1u) >> 1);
                uint8_t b[4];
                for (unsigned i = 0; i < 4; ++i)
                    b[i] = GVAR(uint8_t, EEPROM_HIST_OPEN_END + i);
                for (unsigned i = 0; i < 4; ++i)
                    GVAR(uint8_t, mark + i) = b[i];
            }
        }
column_done:
        out += GVAR(uint32_t, state + 0x0Cu) - GVAR(uint32_t, state + 0x10u);
    }
    {
        uint8_t s0 = GVAR(uint8_t, EEPROM_HIST_SEPARATOR), s1 = GVAR(uint8_t, EEPROM_HIST_SEPARATOR + 1u);
        GVAR(uint8_t, out - 2u) = s0;
        GVAR(uint8_t, out - 1u) = s1;
    }

    /* The count, its share of the total in percent, then the bar. */
    uint32_t count_digits = eeprom_decimal_digits(GVAR(int32_t, state + 4u));
    OsNumFormat((int32_t)count, GPTR(char, out), (int32_t)count_digits, 1);
    out += count_digits;
    GVAR(uint8_t, out) = ' ';
    ++out;
    int32_t total = GVAR(int32_t, state + 8u);
    int32_t percent = 0;
    if (total != 0) {
        uint32_t product = (uint32_t)count * 100u;
        if (total == -1 && product == 0x80000000u)
            eeprom_histogram_line_overflow(product, (uint32_t)total, out, count_digits, count, frame);
        percent = (int32_t)product / total;
    }
    OsNumFormat(percent, GPTR(char, out), 3, 1);
    out += 3u;
    GVAR(uint8_t, out) = '%';
    ++out;
    GVAR(uint8_t, out) = ' ';

    /* Bar length = count * room / scale, scale = max(largest count, 4 * text length), rounded to the nearest
     * text character: whole characters use the text's first byte, the remaining fraction one of its later
     * bytes (each byte minus 6). */
    uint32_t text_length = GVAR(uint32_t, state + 0x20u);
    uint32_t amount = (uint32_t)count * ((uint32_t)room * text_length);
    uint32_t scale = GVAR(uint32_t, state + 4u);
    if (scale < text_length * 4u)
        scale = text_length * 4u;
    uint32_t unit = text_length * scale;
    amount += scale >> 1;
    ++out;
    while (amount >= unit) {
        amount -= unit;
        GVAR(uint8_t, out) = (uint8_t)(GVAR(int8_t, GVAR(gaddr, state + 0x1Cu)) - 6);
        ++out;
    }
    if (amount != 0) {
        amount /= scale;
        if (amount != 0) {
            GVAR(uint8_t, out) = (uint8_t)(GVAR(int8_t, GVAR(gaddr, state + 0x1Cu) + amount) - 6);
            ++out;
        }
    }
    GVAR(uint8_t, out) = 0;
    return count;
}

/* 0x800CBA50. Formats bucket `line` of the histogram measured last by 0x800CB6E0 into buffer (size bytes):
 * the label column, the count, its percentage and a bar.  Returns the count, or -1 past the last bucket. */
int64_t eeprom_histogram_line(uint64_t line, uint64_t buffer, uint64_t size)
{
    GDL_SAVED_OWN(0x40FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 fp (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(0x38u);
    /* The prologue's register saves: s0..s7 at +0x10, fp at +0x30, ra at +0x34 (compared at the BREAK). */
    for (unsigned k = 0; k < 8u; ++k)
        GVAR(uint32_t, frame + 0x10u + 4u * k) = (uint32_t)gdl_guest_gpr_read64(16u + k);
    GVAR(uint32_t, frame + 0x30u) = (uint32_t)gdl_guest_gpr_read64(30u);
    GVAR(uint32_t, frame + 0x34u) = (uint32_t)gdl_guest_gpr_read64(31u);
    int64_t result = eeprom_histogram_line_body(line, buffer, size, frame);
    gdl_guest_frame_release();
    return result;
}

#define EEPROM_REQUEST 0x80258010u /* +8 buffer of the pending record (0: idle), +0xC status byte, +0x10 record, +0x12 length */
#define EEPROM_RECORD_TABLE 0x8013E228u /* 8-byte records: +2 length, +4 buffer; slot n is record n + 10 */
#define EEPROM_SLOT_BUSY_SPIN 0x800CC164u   /* bnez v0,self with v0 = the busy word */
#define EEPROM_SLOT_STATUS_SPIN 0x800CC190u /* beqz v1,self with v1 = 0, the hoisted status byte */

/* 0x800CC124. Synchronous read of a public slot: queues the record and waits for its status byte.  Neither wait can
 * end: the compiler kept the busy word and the status byte in registers, so a valid slot never returns (the game
 * has no caller).  Slots past 14 return 0.  The endless waits end through the terminal transfer contract with the
 * register file as it stands in the loop. */
int64_t eeprom_read_slot_blocking(uint64_t slot)
{
    uint64_t r[32];
    for (unsigned k = 0; k < 32u; ++k)
        r[k] = k ? gdl_guest_gpr_read64(k) : 0;
    gaddr frame = gdl_guest_frame(0x20u);
    GVAR(uint32_t, frame + 0x18u) = (uint32_t)r[31]; /* the prologue's saved RA */
    r[6] = (uint64_t)(int64_t)(int32_t)EEPROM_REQUEST;
    if (slot >= 15u) {
        gdl_guest_frame_release();
        return 0;
    }
    uint32_t record = (uint32_t)slot + 10u;
    gaddr entry = EEPROM_RECORD_TABLE + record * 8u;
    r[4] = (uint64_t)(int64_t)(int32_t)record;
    r[3] = (uint64_t)(int64_t)(int32_t)entry;
    r[5] = (uint64_t)(int64_t)GVAR(int32_t, EEPROM_REQUEST + 8u);
    r[29] = (uint64_t)(int64_t)(int32_t)frame;
    if (r[5] != 0) {
        r[2] = r[5]; /* busy: waits on its copy of the busy word */
        gdl_guest_terminal_transfer(EEPROM_SLOT_BUSY_SPIN, 0xFFFFFFFEu, r);
    }
    GVAR(gaddr, EEPROM_REQUEST + 0x0Cu) = frame + 0x10u;
    GVAR(uint16_t, EEPROM_REQUEST + 0x10u) = (uint16_t)record;
    GVAR(uint16_t, EEPROM_REQUEST + 0x12u) = GVAR(uint16_t, entry + 2u);
    r[2] = (uint64_t)(int64_t)GVAR(int32_t, entry + 4u);
    GVAR(uint8_t, frame + 0x10u) = 0;
    GVAR(uint32_t, EEPROM_REQUEST + 8u) = (uint32_t)r[2];
    r[3] = 0;          /* the status byte, cleared and kept in v1 */
    r[2] = UINT64_MAX; /* ADDIU v0,zero,-1 in the loop's delay slot */
    gdl_guest_terminal_transfer(EEPROM_SLOT_STATUS_SPIN, 0xFFFFFFFEu, r);
}
