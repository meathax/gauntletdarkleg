/* 32-bit newlib conversion routines used by the game's O32 runtime. */
#include "newlib_runtime.h"
#include "gdl_newlib.h"
#include "../include/gdl_fp.h"

enum { NEWLIB_ERANGE = 34 };

typedef struct parsed_u32 {
    uint32_t value;
    uint32_t end;
    int any;
    int overflow;
    int negative;
} parsed_u32;

/* 0x8011C298 / 0x8011C424: the shared ASCII whitespace predicate. */
static int is_newlib_space(uint8_t ch)
{
    return ch == ' ' || (ch >= '\t' && ch <= '\r');
}

/* 0x8011C298 / 0x8011C424: apply the target's base-dependent byte tests. */
static int digit_value(uint8_t ch, uint32_t base, uint32_t *digit)
{
    uint32_t byte = (uint32_t)(int32_t)(int8_t)ch;
    uint32_t numeric = byte - 0x30u;
    if (numeric < 10u) {
        if (byte < base + 0x30u) {
            *digit = numeric;
            return 1;
        }
        return 0;
    }
    if ((int32_t)base < 11) return 0;
    if (byte < 0x61u) {
        if (byte < 0x41u || byte >= base + 0x37u) return 0;
        *digit = byte - 0x37u;
        return 1;
    }
    if (byte < base + 0x57u) {
        *digit = byte - 0x57u;
        return 1;
    }
    if (byte < base + 0x37u) {
        *digit = byte - 0x37u;
        return 1;
    }
    return 0;
}

/* 0x8011C298 / 0x8011C424: accumulate the unsigned magnitude and end pointer. */
static parsed_u32 parse_unsigned(gaddr s, int32_t base_arg)
{
    parsed_u32 out = { 0, s, 0, 0, 0 };
    gaddr p = s;
    uint32_t base = (uint32_t)base_arg;
    uint8_t ch;

    while (is_newlib_space(GVAR(uint8_t, p))) p++;
    ch = GVAR(uint8_t, p);
    if (ch == '-') {
        out.negative = 1;
        p++;
    } else if (ch == '+') {
        p++;
    }

    if (base == 0 || base == 16) {
        if (GVAR(uint8_t, p) == '0') {
            out.any = 1;
            p++;
            ch = GVAR(uint8_t, p);
            if (ch == 'x' || ch == 'X') {
                out.any = 0;
                p++;
                base = 16;
            } else if (base == 0) {
                base = 8;
            }
        }
    }
    if (base == 0) base = 10;

    /* newlib does not reject bases outside 2..36; its unsigned division and
       byte tests define the observed behavior for those inputs. */
    uint32_t cutoff = UINT32_MAX / base;
    uint32_t cutlim = UINT32_MAX % base;
    uint32_t value = 0;
    for (;;) {
        ch = GVAR(uint8_t, p);
        if (ch == 0) break;
        uint32_t digit;
        if (!digit_value(ch, base, &digit)) break;
        out.any = 1;
        if (value > cutoff || (value == cutoff && digit > cutlim))
            out.overflow = 1;
        value = value * base + digit;
        p++;
    }

    out.value = value;
    out.end = out.any ? p : s;
    if (out.overflow) out.value = UINT32_MAX;
    else if (out.negative) out.value = 0u - out.value;
    return out;
}

/* 0x80118C64: return the game's pointer to its single reentrancy structure. */
gaddr gdl_get_impure_ptr(void)
{
    return GVAR(gaddr, G_IMPURE_PTR);
}

/* 0x8011C424: parse an unsigned long, updating errno and an optional end pointer. */
uint32_t gdl__strtoul_r(gaddr r, gaddr s, gaddr endptr, int32_t base)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    if (s == 0) {
        GVAR(uint32_t, r) = NEWLIB_ERANGE;
        if (endptr == 0) __builtin_trap(); /* the original stores through the null end pointer here */
        return 0;
    }

    parsed_u32 parsed = parse_unsigned(s, base);
    if (parsed.overflow) GVAR(uint32_t, r) = NEWLIB_ERANGE;
    if (endptr != 0) GVAR(gaddr, endptr) = parsed.end;
    return parsed.value;
}

/* 0x8011C298: parse a signed long with the target's 32-bit overflow limits. */
int32_t gdl__strtol_r(gaddr r, gaddr s, gaddr endptr, int32_t base)
{
    GDL_SAVED_OWN(0x001F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 (saved_width_own.py) */
    if (s == 0) {
        GVAR(uint32_t, r) = NEWLIB_ERANGE;
        if (endptr == 0) __builtin_trap(); /* the original stores through the null end pointer here */
        return 0;
    }

    gaddr p = s;
    while (is_newlib_space(GVAR(uint8_t, p))) p++;
    uint8_t ch = GVAR(uint8_t, p);
    int negative = 0;
    if (ch == '-') {
        negative = 1;
        p++;
    } else if (ch == '+') {
        p++;
    }

    parsed_u32 parsed = parse_unsigned(p, base);
    if (endptr != 0) GVAR(gaddr, endptr) = parsed.any ? parsed.end : s;

    if (negative) {
        if (parsed.value > 0x80000000u) {
            GVAR(uint32_t, r) = NEWLIB_ERANGE;
            return INT32_MIN;
        }
        return (int32_t)(0u - parsed.value);
    }
    if (parsed.value > 0x7fffffffu) {
        GVAR(uint32_t, r) = NEWLIB_ERANGE;
        return INT32_MAX;
    }
    return (int32_t)parsed.value;
}

/* 0x8011C3F0: use the game's reentrancy object for signed conversion. */
int32_t gdl_strtol(gaddr s, gaddr endptr, int32_t base)
{
    return gdl__strtol_r(GVAR(gaddr, G_IMPURE_PTR), s, endptr, base);
}

/* 0x8011C658: use the game's reentrancy object for unsigned conversion. */
uint32_t gdl_strtoul(gaddr s, gaddr endptr, int32_t base)
{
    return gdl__strtoul_r(GVAR(gaddr, G_IMPURE_PTR), s, endptr, base);
}

/* 0x80117B00: convert a base-10 string to int through strtol. */
int32_t gdl_atoi(const char *s)
{
    return gdl_strtol(gdl_guest(s), 0, 10);
}

/* 0x80117B20: second base-10 integer wrapper from the linked newlib archive. */
int32_t gdl_atol(const char *s)
{
    return gdl_strtol(gdl_guest(s), 0, 10);
}

/* 0x80119078: initialize the target's small stream-like record. */
uint32_t gdl_80119078(gaddr record, uint32_t flags, uint32_t status, gaddr cookie)
{
    GVAR(uint32_t, record + 0x00) = 0;
    GVAR(uint32_t, record + 0x04) = 0;
    GVAR(uint32_t, record + 0x08) = 0;
    GVAR(uint16_t, record + 0x0c) = (uint16_t)flags;
    GVAR(uint16_t, record + 0x0e) = (uint16_t)status;
    GVAR(uint32_t, record + 0x10) = 0;
    GVAR(uint32_t, record + 0x18) = 0;
    GVAR(gaddr, record + 0x1c) = record;
    GVAR(gaddr, record + 0x20) = 0x8011bb00u;
    GVAR(gaddr, record + 0x24) = 0x8011bb64u;
    GVAR(gaddr, record + 0x28) = 0x8011bbdcu;
    GVAR(gaddr, record + 0x2c) = 0x8011bc44u;
    GVAR(gaddr, record + 0x54) = cookie;
    return 0x8011bc44u;
}

/* 0x80119228: initialize a record through the unresolved newlib helper. */
uint32_t gdl_80119228(gaddr record)
{
    return gdl_call_i4(0x8011a08cu, record, 0x80118d84u, 0, 0);
}

/* 0x80119248: initialize the current reentrancy record through 0x80119228. */
uint32_t gdl_80119248(void)
{
    return gdl_80119228(GVAR(gaddr, G_IMPURE_PTR));
}

/* 0x801193E0: open through the current reentrancy record. The open helper
   remains original code on both sides of the equivalence comparison. */
uint32_t gdl_801193e0(gaddr path, gaddr mode)
{
    return gdl_call_i4(0x801192f8u, GVAR(gaddr, G_IMPURE_PTR), path, mode, 0);
}

/* 0x8011A560: find the first matching byte within a bounded guest span. */
gaddr gdl_memchr(gaddr s, uint32_t needle, uint32_t count)
{
    if (count == 0) return 0;
    for (uint32_t i = 0; i < count; i++) {
        if ((uint32_t)GVAR(uint8_t, s + i) == needle) return s + i;
    }
    return 0;
}

/* 0x8011A6D4: push a stream node onto its indexed free-list head. */
void gdl_8011a6d4(gaddr owner, gaddr node)
{
    if (node == 0) return;
    uint32_t index = GVAR(uint32_t, node + 4);
    gaddr slot = GVAR(gaddr, owner + 0x70) + index * 4;
    GVAR(gaddr, node) = GVAR(gaddr, slot);
    GVAR(gaddr, slot) = node;
}

/* 0x8011FC98: duplicate linked-libc free-list insertion entry. */
void gdl_8011fc98(gaddr owner, gaddr node)
{
    if (node == 0) return;
    uint32_t index = GVAR(uint32_t, node + 4);
    gaddr slot = GVAR(gaddr, owner + 0x70) + index * 4;
    GVAR(gaddr, node) = GVAR(gaddr, slot);
    GVAR(gaddr, slot) = node;
}

/* 0x8011DE30: widen the single-precision value in place (CVT.D.S at 0x8011DE34: any NaN raises Invalid (the interpreter CVT.D.S model: conversions signal on every NaN);
 * an infinity or a finite value raises nothing). */
void gdl_8011de30(gaddr where)
{
    const uint32_t bits = GVAR(uint32_t, where);
    const int is_nan = (bits & 0x7F800000u) == 0x7F800000u && (bits & 0x007FFFFFu) != 0u;
    double value = (double)GVAR(float, where);
    gdl_guest_fp_instruction(is_nan ? GDL_FP_INVALID : 0u, 0x8011DE34u);
    __builtin_memcpy(GPTR(uint8_t, where), &value, sizeof(value));
}

