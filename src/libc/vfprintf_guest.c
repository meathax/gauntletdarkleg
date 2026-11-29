/* Recovered 0x8011C8A0 vfprintf core.  Guest pointers, varargs alignment,
 * format flags, conversion helpers, and FILE output remain guest-visible. */
#include "vfprintf_guest.h"

#include "format_dispatch_guest.h"
#include "gdl_libc.h"
#include "gdl_fp.h"
#include "numeric_text.h"
#include "padded_output_guest.h"
#include "put.h"
#include "stream_pool.h"

extern gaddr gdl_integer64_format_guest(gaddr buffer, uint32_t unused,
                                       uint32_t low, uint32_t high,
                                       uint32_t format);

enum {
    VF_LEFT = 0x02u,
    VF_PLUS = 0x04u,
    VF_SPACE = 0x08u,
    VF_ALT = 0x10u,
    VF_PRECISION = 0x20u,
    VF_ZERO = 0x40u,
    VF_SHORT = 0x80u,
    VF_LONG = 0x100u,
    VF_LONG_LONG = 0x200u
};

static uint32_t vfprintf_next_u32(gaddr *cursor)
{
    gaddr aligned = (*cursor + 3u) & ~3u;
    *cursor = aligned + 4u;
    return GVAR(uint32_t, aligned);
}

static uint64_t vfprintf_next_u64(gaddr *cursor)
{
    gaddr aligned = (*cursor + 7u) & ~7u;
    *cursor = aligned + 8u;
    return ((uint64_t)GVAR(uint32_t, aligned + 4u) << 32) |
           GVAR(uint32_t, aligned);
}

static int32_t vfprintf_strlen(gaddr text)
{
    return (int32_t)gdl_strlen(GPTR(const char, text));
}

/* %s, %c and %% hand the empty string at 0x80151778 to padded output as the
 * prefix (raw 0x8011CEA0/0x8011CEA8, 0x8011CEF0/0x8011CEF8, 0x8011D010/
 * 0x8011D018), with no strlen adjustment of the padding: padded output then
 * calls fputs("") and strlen("") exactly as the original does. */
#define VF_EMPTY_PREFIX 0x80151778u

static int32_t vfprintf_padding(int32_t width, int32_t length)
{
    return length < width ? width - length : 0;
}

static int32_t vfprintf_write(gaddr text, int32_t length, uint32_t flags,
                              int32_t zeros, int32_t padding, gaddr prefix,
                              gaddr stream)
{
    if (padding != 0 && prefix != 0)
        padding = (int32_t)((uint32_t)padding - (uint32_t)vfprintf_strlen(prefix));
    return gdl_padded_output_guest(text, (int64_t)length, flags, zeros,
                                   padding, prefix, stream);
}

static int32_t vfprintf_sign32(uint32_t value)
{
    int32_t signed_value = (int32_t)value;
    return (signed_value > 0 ? 1 : 0) + (signed_value >> 31);
}

static int32_t vfprintf_sign64(uint32_t low, uint32_t high)
{
    int32_t sign = 0;
    if ((int32_t)high > 0 || (high == 0 && low != 0))
        sign = 1;
    if ((int32_t)high < 0)
        sign--;
    return sign;
}

static int vfprintf_is_float(int32_t conversion)
{
    return conversion == 'E' || conversion == 'F' || conversion == 'G' ||
           conversion == 'e' || conversion == 'f' || conversion == 'g';
}

static int vfprintf_is_conversion(int32_t conversion)
{
    return vfprintf_is_float(conversion) || conversion == 'd' ||
           conversion == 'i' || conversion == 'o' || conversion == 'u' ||
           conversion == 'x' || conversion == 'X' || conversion == '%' ||
           conversion == 's' || conversion == 'c' || conversion == 'n' ||
           conversion == 'p';
}

static gaddr vfprintf_float_prefix(uint32_t bits, uint32_t flags)
{
    uint32_t magnitude = bits & 0x7fffffffu;
    int is_nan = (magnitude & 0x7f800000u) == 0x7f800000u &&
                 (magnitude & 0x007fffffu) != 0;
    /* The raw caller performs C.LT.S $f20,$f0 at 0x8011CDC0 here.
       Predicate 12 signals Invalid for both quiet and signaling NaNs. */
    gdl_guest_fp_instruction(is_nan ? GDL_FP_INVALID : 0u, 0x8011CDC0u);
    if ((bits & 0x80000000u) != 0 && magnitude != 0 && !is_nan)
        return 0x80151758u;
    if (flags & VF_PLUS)
        return 0x8015175cu;
    if (flags & VF_SPACE)
        return 0x80151760u;
    return 0;
}

static int32_t vfprintf_float(gaddr frame, uint32_t context, gaddr stream,
                              gaddr *arguments, int32_t conversion,
                              uint32_t flags, uint64_t raw_s3, int32_t width,
                              int32_t precision)
{
    uint32_t bits = vfprintf_next_u32(arguments);
    if (precision < 0)
        precision = 6;

    gaddr buffer = frame + 0x20u;
    gdl_guest_fpr_write32(20u,bits);
    GVAR(uint32_t,frame+0x10u)=(uint32_t)width;
    GVAR(uint32_t,frame+0x14u)=(uint32_t)(int32_t)(int8_t)conversion;
    GVAR(uint32_t,frame+0x18u)=flags & VF_ALT;
    gaddr text = gdl_format_dispatch_guest_state(
        context, buffer, bits, (uint32_t)precision, (uint32_t)width,
        (uint32_t)(int32_t)(int8_t)conversion, flags & VF_ALT, raw_s3,
        UINT32_C(0x8011CD90));
    int32_t length = vfprintf_strlen(text);
    int32_t padding = vfprintf_padding(width, length);
    gaddr prefix = vfprintf_float_prefix(bits, flags);
    return vfprintf_write(text, length, flags, 0, padding, prefix, stream);
}

static int32_t vfprintf_integer(gaddr frame, gaddr stream,
                                gaddr *arguments, int32_t conversion,
                                uint32_t flags, int32_t width,
                                int32_t precision)
{
    uint32_t low = 0;
    uint32_t high = 0;
    int32_t sign;
    if (flags & VF_LONG_LONG) {
        uint64_t value = vfprintf_next_u64(arguments);
        low = (uint32_t)value;
        high = (uint32_t)(value >> 32);
        GVAR(uint32_t, frame + 0xb0u) = low;
        GVAR(uint32_t, frame + 0xb4u) = high;
        sign = vfprintf_sign64(low, high);
    } else {
        low = vfprintf_next_u32(arguments);
        GVAR(uint32_t, frame + 0xacu) = low;
        sign = vfprintf_sign32(low);
    }

    if (precision == -1) {
        precision = 1;
    } else {
        flags &= ~VF_ZERO;
    }

    if (precision == 0 && sign == 0)
        return 0;

    gaddr buffer = frame + 0x20u;
    gaddr text;
    if (flags & VF_SHORT) {
        text = libc_801180d4(buffer, low, (uint32_t)(int32_t)conversion);
    } else if (flags & VF_LONG_LONG) {
        text = gdl_integer64_format_guest(
            buffer, 0, low, high, (uint32_t)(int32_t)conversion);
    } else {
        text = libc_80117f48(buffer, low, (uint32_t)(int32_t)conversion);
    }

    int32_t length = vfprintf_strlen(text);
    int32_t zeros = precision > length ? precision - length : 0;
    int32_t padding = vfprintf_padding(width,
        (int32_t)((uint32_t)length + (uint32_t)zeros));
    gaddr prefix = 0;
    if (conversion == 'd' || conversion == 'i') {
        if (sign < 0)
            prefix = 0x80151758u;
        else if (flags & VF_PLUS)
            prefix = 0x8015175cu;
        else if (flags & VF_SPACE)
            prefix = 0x80151760u;
    } else if (flags & VF_ALT) {
        if (conversion == 'o')
            prefix = 0x80151764u;
        else if (conversion == 'x')
            prefix = 0x80151768u;
        else if (conversion == 'X')
            prefix = 0x8015176cu;
    }
    return vfprintf_write(text, length, flags, zeros, padding, prefix, stream);
}

static int32_t vfprintf_pointer(gaddr frame, gaddr stream,
                                gaddr *arguments)
{
    uint32_t value = vfprintf_next_u32(arguments);
    gaddr text = libc_80117f48(frame + 0x20u, value, 'x');
    int32_t length = vfprintf_strlen(text);
    int32_t padding = vfprintf_padding(8, length);
    return gdl_padded_output_guest(text, length, VF_ZERO, 0, padding,
                                   0x80151768u, stream);
}

static int32_t vfprintf_string(gaddr stream, gaddr *arguments,
                               uint32_t flags, int32_t width,
                               int32_t precision)
{
    gaddr text = vfprintf_next_u32(arguments);
    if (text == 0)
        text = 0x80151770u;
    int32_t length = vfprintf_strlen(text);
    if (precision != -1 && precision < length)
        length = precision;
    int32_t padding = vfprintf_padding(width, length);
    return gdl_padded_output_guest(text, (int64_t)length, flags, 0, padding,
                                   VF_EMPTY_PREFIX, stream);
}

static int32_t vfprintf_character(gaddr frame, gaddr stream,
                                  gaddr *arguments, uint32_t flags,
                                  int32_t width)
{
    GVAR(uint8_t, frame + 0xa0u) = (uint8_t)vfprintf_next_u32(arguments);
    int32_t padding = vfprintf_padding(width, 1);
    return gdl_padded_output_guest(frame + 0xa0u, 1, flags, 0, padding,
                                   VF_EMPTY_PREFIX, stream);
}

int32_t gdl_vfprintf_guest(gaddr reent, gaddr stream, gaddr format, gaddr args)
{
    GDL_SAVED_OWN(0x40FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 fp (saved_width_own.py) */
    static const uint32_t saved_regs[] = { 16u, 17u, 18u, 19u, 20u,
                                           21u, 22u, 23u, 30u, 31u };
    static const uint32_t save_offsets[] = { 0xc0u, 0xc4u, 0xc8u, 0xccu,
                                             0xd0u, 0xd4u, 0xd8u, 0xdcu,
                                             0xe0u, 0xe4u };
    uint32_t saved_values[sizeof(saved_regs) / sizeof(saved_regs[0])];
    uint64_t saved_f20=gdl_guest_fpr_read64(20u);
    for (uint32_t i = 0; i < sizeof(saved_regs) / sizeof(saved_regs[0]); ++i)
        saved_values[i] = (uint32_t)gdl_guest_gpr_read64(saved_regs[i]);

    gaddr frame = gdl_guest_frame(0xf0u);
    for (uint32_t i = 0; i < sizeof(saved_regs) / sizeof(saved_regs[0]); ++i)
        GVAR(uint32_t, frame + save_offsets[i]) = saved_values[i];
    GVAR(uint64_t,frame+0xe8u)=saved_f20;
    GVAR(uint32_t, frame + 0xf4u) = stream;
    GVAR(uint32_t, frame + 0xf8u) = format;
    GVAR(uint32_t, frame + 0xa8u) = 0;
    GVAR(uint32_t, frame + 0xb8u) = format - 1u;
    (void)reent;

    if (GVAR(gaddr, stream + 0x54u) == 0)
        GVAR(gaddr, stream + 0x54u) = GVAR(gaddr, G_IMPURE_PTR);
    uint32_t context = GVAR(gaddr, stream + 0x54u);
    GVAR(uint32_t, frame + 0xa4u) = context;
    if (GVAR(uint32_t, context + 0x5cu) == 0)
        (void)gdl_sinit(context);

    gaddr cursor = format;
    gaddr arguments = args;
    int32_t count = 0;
    int32_t result = 0;

    for (;;) {
        GVAR(uint32_t, frame + 0xf8u) = cursor;
        GVAR(uint32_t, frame + 0xb8u) = cursor - 1u;
        int32_t ch = (int8_t)GVAR(uint8_t, cursor);
        if (ch == 0) {
            result = count;
            goto done;
        }
        cursor++;
        GVAR(uint32_t, frame + 0xf8u) = cursor;
        GVAR(uint32_t, frame + 0xb8u) = cursor - 1u;
        if (ch != '%') {
            if (gdl_fputc(ch, stream) == -1) {
                result = -1;
                goto done;
            }
            count = (int32_t)((uint32_t)count + 1u);
            GVAR(uint32_t, frame + 0xa8u) = (uint32_t)count;
            continue;
        }

        uint32_t flags = 1u;
        int32_t width = 0;
        int32_t precision = -1;
        int32_t conversion;
        int32_t resume_after_nul = 0;
        for (;;) {
            conversion = (int8_t)GVAR(uint8_t, cursor);
            if (conversion == 0) {
                cursor++;
                GVAR(uint32_t, frame + 0xf8u) = cursor;
                GVAR(uint32_t, frame + 0xb8u) = cursor - 1u;
                resume_after_nul = 1;
                break;
            }
            cursor++;
            GVAR(uint32_t, frame + 0xf8u) = cursor;
            GVAR(uint32_t, frame + 0xb8u) = cursor - 1u;
            switch (conversion) {
            case ' ':
                flags |= VF_SPACE;
                continue;
            case '#':
                flags |= VF_ALT;
                continue;
            case '+':
                flags |= VF_PLUS;
                continue;
            case '-':
                flags |= VF_LEFT;
                continue;
            case '.':
                flags |= VF_PRECISION;
                precision = 0;
                continue;
            case '*':
                if (flags & VF_PRECISION) {
                    precision = (int32_t)vfprintf_next_u32(&arguments);
                } else {
                    width = (int32_t)vfprintf_next_u32(&arguments);
                    if (width < 0) {
                        flags |= VF_LEFT;
                        width = (int32_t)(0u - (uint32_t)width);
                    }
                }
                continue;
            case 'h':
                flags |= VF_SHORT;
                continue;
            case 'l':
                flags |= VF_LONG;
                continue;
            case 'L':
                flags |= VF_LONG_LONG;
                continue;
            default:
                if (conversion == '0') {
                    if (width != 0 || (flags & VF_PRECISION)) {
                        if (flags & VF_PRECISION)
                            precision = (int32_t)((uint32_t)precision * 10u);
                        else
                            width = (int32_t)((uint32_t)width * 10u);
                    } else {
                        flags |= VF_ZERO;
                    }
                    continue;
                }
                if (conversion >= '1' && conversion <= '9') {
                    uint32_t digit = (uint32_t)(conversion - '0');
                    if (flags & VF_PRECISION)
                        precision = (int32_t)((uint32_t)precision * 10u + digit);
                    else
                        width = (int32_t)((uint32_t)width * 10u + digit);
                    continue;
                }
                if (!vfprintf_is_conversion(conversion))
                    continue;
                break;
            }
            break;
        }
        if (resume_after_nul)
            continue;

        int32_t written = 0;
        if (vfprintf_is_float(conversion)) {
            written = vfprintf_float(frame, context, stream, &arguments,
                                     conversion, flags,
                                     (uint64_t)(int64_t)(int32_t)flags,
                                     width, precision);
        } else if (conversion == 'd' || conversion == 'i' ||
                   conversion == 'o' || conversion == 'u' ||
                   conversion == 'x' || conversion == 'X') {
            written = vfprintf_integer(frame, stream, &arguments, conversion,
                                       flags, width, precision);
        } else if (conversion == '%') {
            written = gdl_padded_output_guest(0x8015177cu, 1, flags, 0,
                                              vfprintf_padding(width, 1),
                                              VF_EMPTY_PREFIX, stream);
        } else if (conversion == 's') {
            written = vfprintf_string(stream, &arguments, flags, width,
                                      precision);
        } else if (conversion == 'c') {
            written = vfprintf_character(frame, stream, &arguments, flags,
                                         width);
        } else if (conversion == 'n') {
            gaddr destination = vfprintf_next_u32(&arguments);
            if (flags & VF_SHORT)
                GVAR(uint16_t, destination) = (uint16_t)count;
            else
                GVAR(uint32_t, destination) = (uint32_t)count;
            GVAR(uint32_t, frame + 0xa8u) = (uint32_t)count;
            continue;
        } else if (conversion == 'p') {
            written = vfprintf_pointer(frame, stream, &arguments);
        } else {
            /* The jump table sends unknown specifiers back to the parser. */
            continue;
        }

        if (written == -1) {
            result = -1;
            goto done;
        }
        count = (int32_t)((uint32_t)count + (uint32_t)written);
        GVAR(uint32_t, frame + 0xa8u) = (uint32_t)count;
    }

done:
    gdl_guest_frame_release();
    for (uint32_t i = 0; i < sizeof(saved_regs) / sizeof(saved_regs[0]); ++i)
        gdl_guest_gpr_out_set(saved_regs[i],
            (uint64_t)(int64_t)(int32_t)saved_values[i]);
    return result;
}
