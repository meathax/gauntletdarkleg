/* Module "ioasic", part 4: coin pricing, credit mode and selector state. */
#include "input/ioasic_priv.h"

#define IA_CREDIT_ACCUMULATOR 0x800004FCu
#define IA_COIN_INIT_DONE     0x8020E1E8u
#define IA_COIN_MODE          0x8020E214u
#define IA_COIN_FLAGS         0x8020E218u
#define IA_COIN_MASK          0x8020E20Cu
#define IA_COIN_CURRENT       0x8020E228u
#define IA_COIN_TARGET        0x8020E230u
#define IA_COIN_PRICE_SLOTS   0x8020E200u
#define IA_COIN_SLOT_CURSOR   0x8020E1DCu
#define IA_COIN_PRICE_TICKS   0x8020E1F4u
#define IA_COIN_PRICE_TABLE   0x8013E9E4u
#define IA_COIN_SELECT        0x8020E240u

static void ioasic_credit_accumulate(uint32_t amount)
{
    uint32_t low = (IA_U16(IA_CREDIT_ACCUMULATOR) + amount) & 0xFFFFu;
    IA_U32(IA_CREDIT_ACCUMULATOR) = ((low * 19u) & 0xFFFFu) << 16 | low;
}

/* 0x800D1668: reconcile the six coin counters against their target values and price ticks. */
uint32_t ioasic_800d1668(void)
{
    GDL_SAVED_OWN(0x40FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 fp (saved_width_own.py) */
    int work = 0;

    if (IA_U8(IA_COIN_INIT_DONE) == 0)
        return 0;
    if (IA_U32(IA_COIN_MODE) & 1u) {
        for (int i = 5; i >= 0; --i)
            IA_U16(IA_COIN_PRICE_SLOTS + (uint32_t)i * 2u) = 0;
        IA_U32(IA_CREDIT_ACCUMULATOR) = 0;
        return 0;
    }
    if (IA_U32(IA_COIN_CURRENT) == IA_U32(IA_COIN_TARGET) &&
        IA_U32(IA_COIN_CURRENT + 4u) == IA_U32(IA_COIN_TARGET + 4u))
        return 0;

    for (;;) {
        int accepted = 0;
        int last = IA_U32(IA_COIN_CURRENT + 4u) != IA_U32(IA_COIN_TARGET + 4u) ? 7 : 3;

        for (int i = last; i >= 0; --i) {
            uint8_t current = IA_U8(IA_COIN_CURRENT + (uint32_t)i);
            uint8_t target = IA_U8(IA_COIN_TARGET + (uint32_t)i);
            uint32_t pulses = 1;
            int32_t shift;
            int32_t eeprom_index;

            if (current == target || (IA_U32(IA_COIN_MASK) & (1u << ((uint32_t)i & 31u))))
                continue;
            ++accepted;
            ++work;
            IA_U8(IA_COIN_TARGET + (uint32_t)i) = (uint8_t)(target + 1u);
            IA_U8(0x8020E21Cu + (uint32_t)i) = (uint8_t)(IA_U8(0x8020E21Cu + (uint32_t)i) + 1u);

            shift = IA_I8(IA_COIN_TABLE + (uint32_t)i * 8u + 6u);
            if (shift >= 0)
                pulses = ((IA_U32(IA_COIN_FLAGS) >> ((uint32_t)shift & 31u)) & 0x3Fu) + 1u;
            eeprom_index = IA_I8(IA_COIN_TABLE + (uint32_t)i * 8u + 7u);
            if (eeprom_index >= 0)
                (void)gdl_call_i4(FN_EEPROM_ADD, (uint32_t)eeprom_index,
                                  (IA_U32(IA_COIN_FLAGS) & 1u) ? 1u : pulses, 0, 0);

            IA_U16(IA_COIN_PRICE_SLOTS + (uint32_t)i * 2u) =
                (uint16_t)(IA_U16(IA_COIN_PRICE_SLOTS + (uint32_t)i * 2u) + pulses);
            ioasic_credit_accumulate(pulses);
            IA_U8(IA_COIN_PRICE_TICKS + (uint32_t)i) =
                (uint8_t)(IA_U8(IA_COIN_PRICE_TICKS + (uint32_t)i) + pulses);
        }
        if (accepted == 0)
            break;
    }

    if (work == 0)
        return 0;

    {
        uint8_t price = IA_U8(IA_COIN_PRICE_TABLE + ((IA_U32(IA_COIN_MODE) >> 9) & 0x1Fu));
        uint8_t unit = price & 0x0Fu;
        uint8_t period = price >> 4;

        if (unit != 0) {
            for (int i = 5; i >= 0; --i) {
                uint32_t bit = 1u << ((uint32_t)i & 31u);
                uint32_t tick_addr = IA_COIN_PRICE_TICKS + (uint32_t)i;
                uint32_t slot_addr = IA_COIN_PRICE_SLOTS + (uint32_t)i * 2u;

                if (IA_U32(IA_COIN_MASK) & bit)
                    continue;
                while (period <= IA_U8(tick_addr)) {
                    IA_U8(tick_addr) = (uint8_t)(IA_U8(tick_addr) - period);
                    IA_U16(slot_addr) = (uint16_t)(IA_U16(slot_addr) + unit);
                    ioasic_credit_accumulate(unit);
                }
                if (IA_U16(slot_addr) > 0x3Cu) {
                    IA_U16(slot_addr) = 0x3Cu;
                    IA_U32(IA_CREDIT_ACCUMULATOR) = 0x0474003Cu;
                }
            }
        }
    }
    return 1;
}

/* 0x800D19CC: reconcile coin counters, then collect and clear the six live coin deltas. */
int32_t ioasic_800d19cc(void)
{
    int32_t total = 0;
    (void)ioasic_800d1668();
    for (int i = 5; i >= 0; --i) {
        if (!(IA_U32(IA_COIN_MASK) & (1u << ((uint32_t)i & 31u)))) {
            int8_t delta = IA_I8(0x8020E21Cu + (uint32_t)i);
            IA_U8(0x8020E21Cu + (uint32_t)i) = 0;
            total += delta;
        }
    }
    return total;
}

/* 0x800D1A30: load coin mode and pricing, reset the seven input records, then restore the saved credit. */
int32_t ioasic_800d1a30(void)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    IA_U32(0x8020E210u) = IA_U32(0x8013EA6Cu);
    int32_t result = (int32_t)gdl_call_i4(FN_EEPROM_READ, 6u, 0, 0, 0);
    if (result == -1)
        return -1;
    IA_U32(0x8020E210u) = (uint32_t)result;
    result = ioasic_800d1348();
    if (result == -1)
        return -1;
    IA_U32(0x8020E218u) = (uint32_t)result;
    result = (int32_t)gdl_call_i4(FN_EEPROM_READ, 0x1Cu, 0, 0, 0);
    if (result != -1) {
        IA_U32(IA_COIN_MODE) = (uint32_t)result;
        for (uint32_t i = 0; i < 8u; ++i)
            IA_U8(IA_COIN_TARGET + i) = IA_U8(IA_COIN_CURRENT + i);
        uint32_t enabled = 0;
        for (uint32_t bit = 0, mask = 1; bit < 7u; ++bit, mask <<= 1)
            enabled |= mask;
        (void)ioasic_800d1540(enabled);
        IA_U32(IA_COIN_MASK) = 0;
        IA_U8(IA_COIN_INIT_DONE) = 1;
    }

    {
        uint32_t credit = IA_U32(IA_CREDIT_ACCUMULATOR);
        uint32_t low = credit & 0xFFFFu;
        uint32_t expected = (low * 19u) & 0xFFFFu;
        if ((credit >> 16) == expected)
            credit = low;
        if (credit > 0x3Cu)
            credit = 0;
        for (int i = 5; i >= 0; --i) {
            if (IA_I8(IA_COIN_TABLE + (uint32_t)i * 8u + 4u) == 6) {
                IA_U16(IA_COIN_PRICE_SLOTS + (uint32_t)i * 2u) = (uint16_t)credit;
                break;
            }
        }
    }
    return result;
}

/* 0x800D1B88: change the persisted coin-mode enable bit if it actually changes. */
uint32_t ioasic_800d1b88(uint32_t enabled)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    uint32_t mode = (uint32_t)gdl_call_i4(FN_EEPROM_READ, 0x1Cu, 0, 0, 0);
    if (mode == 0xFFFFFFFFu)
        return 0;
    uint32_t old = mode & 1u;
    if ((enabled != 0) != (old != 0)) {
        mode &= ~1u;
        if (enabled != 0)
            mode |= 1u;
        (void)gdl_call_i4(FN_EEPROM_WRITE, 0x1Cu, mode, 0, 0);
        IA_U32(IA_COIN_MODE) = mode;
    }
    return old;
}

/* 0x800D1C18: return the selected number of credits, or -1 before coin setup. */
int32_t ioasic_800d1c18(void)
{
    if (IA_U8(IA_COIN_INIT_DONE) == 0)
        return -1;
    uint32_t mode = IA_U32(IA_COIN_MODE);
    uint32_t current = (mode >> 1) & 0xFu;
    return current == ((mode >> 5) & 0xFu) ? 0 : (int32_t)(current + 1u);
}

/* 0x800D1C5C: return the coin-mode unit for automatic credit requests. */
int32_t ioasic_800d1c5c(void)
{
    if (IA_U8(IA_COIN_INIT_DONE) == 0)
        return -1;
    uint32_t mode = IA_U32(IA_COIN_MODE);
    return (mode & 1u) ? 0 : (int32_t)(((mode >> 5) & 0xFu) + 1u);
}

/* 0x800D1C98: use the selected credit count when nonzero, otherwise the automatic unit. */
int32_t ioasic_800d1c98(uint32_t selected)
{
    if (IA_U8(IA_COIN_INIT_DONE) == 0)
        return -1;
    int32_t value = selected ? ioasic_800d1c18() : 0;
    return selected && value != 0 ? value : ioasic_800d1c5c();
}

/* 0x800D1D08: pack the current coin balance, unit and remainder for the operator screens. */
uint32_t ioasic_800d1d08(uint32_t selected)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    if (IA_U8(IA_COIN_INIT_DONE) == 0)
        return 0xFFFFFFFFu;
    if (IA_U32(IA_COIN_MODE) & 1u)
        return 0x00040000u;
    int32_t unit = selected ? ioasic_800d1c18() : 0;
    if (!selected || unit == 0)
        unit = ioasic_800d1c5c();
    (void)ioasic_800d1668();
    uint32_t total = 0;
    for (int i = 5; i >= 0; --i)
        if (!(IA_U32(IA_COIN_MASK) & (1u << ((uint32_t)i & 31u))))
            total += IA_U16(IA_COIN_PRICE_SLOTS + (uint32_t)i * 2u);
    if (unit == 0)
        __builtin_trap(); /* MIPS break 0x1C00 at 0x800D1DB4; the unit guards above make it unreachable. */
    return ((total / (uint32_t)unit) << 16) | ((total % (uint32_t)unit) << 8) | (uint32_t)unit;
}

/* 0x800D1DE0 and 0x800D1DFC: choose the automatic or selected credit unit. */
uint32_t ioasic_800d1de0(void) { return ioasic_800d1d08(0); }
uint32_t ioasic_800d1dfc(void) { return ioasic_800d1d08(1); }

/* 0x800D1E90: spend one selected or automatic credit unit. */
uint32_t ioasic_800d1e90(uint32_t selected)
{
    if (IA_U8(IA_COIN_INIT_DONE) == 0)
        return 0xFFFFFFFFu;
    if (IA_U32(IA_COIN_MODE) & 1u)
        return 1;
    int32_t unit = selected ? ioasic_800d1c18() : 0;
    if (!selected || unit == 0)
        unit = ioasic_800d1c5c();
    return ioasic_800d1ef4(unit);
}

/* 0x800D1EF4: spend count coin units, decrementing the next enabled operator slot each time. */
uint32_t ioasic_800d1ef4(int32_t count)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    if (IA_U8(IA_COIN_INIT_DONE) == 0)
        return 0xFFFFFFFFu;
    if ((IA_U32(IA_COIN_MODE) & 1u) || count <= 0)
        return 1;
    (void)ioasic_800d1668();
    uint32_t enabled = IA_U32(IA_COIN_MASK);
    uint32_t total = 0;
    for (int i = 5; i >= 0; --i)
        if (!(enabled & (1u << ((uint32_t)i & 31u))))
            total += IA_U16(IA_COIN_PRICE_SLOTS + (uint32_t)i * 2u);
    if ((uint32_t)count > total)
        return 0;

    uint32_t low = (IA_U16(IA_CREDIT_ACCUMULATOR) - (uint32_t)count) & 0xFFFFu;
    if (IA_U16(IA_CREDIT_ACCUMULATOR) < (uint32_t)count)
        low = 0;
    IA_U32(IA_CREDIT_ACCUMULATOR) = ((low * 19u) & 0xFFFFu) << 16 | low;
    while (count != 0) {
        uint32_t cursor = IA_U32(IA_COIN_SLOT_CURSOR) - 1u;
        if ((int32_t)cursor < 0)
            cursor = 5;
        IA_U32(IA_COIN_SLOT_CURSOR) = cursor;
        if (!(enabled & (1u << (cursor & 31u)))) {
            uint32_t slot = IA_COIN_PRICE_SLOTS + cursor * 2u;
            if (IA_U16(slot) != 0) {
                IA_U16(slot) = (uint16_t)(IA_U16(slot) - 1u);
                --count;
            }
        }
    }
    return 1;
}

/* 0x800D21EC: report whether the persisted coin mode is available. */
int32_t ioasic_800d21ec(void)
{
    return (uint32_t)gdl_call_i4(FN_EEPROM_READ, 0x1Cu, 0, 0, 0) == 0xFFFFFFFFu ? 0 : -1;
}

/* 0x800D22A0: select a price mask and rebuild the six enabled counter bits. */
uint32_t ioasic_800d22a0(uint32_t select)
{
    uint32_t old = IA_U32(IA_COIN_SELECT) & 0xFu;
    select &= 0xFu;
    IA_U32(IA_COIN_SELECT) = select;
    uint32_t mask = 0x3Fu;
    uint32_t pricing = IA_U32(0x8020E210u);
    if (old != select) {
        do {
            if (select & 1u)
                mask &= pricing;
            select >>= 1;
            pricing >>= 6;
        } while (select != 0);
        IA_U32(IA_COIN_MASK) = mask;
    }
    return old;
}
