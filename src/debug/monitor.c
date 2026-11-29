/* Module "monitor" (0x800CEBB8 .. 0x800CF290): the serial debug monitor.  See monitor.h. */
#include "gdl_fp.h"
#include "gdl_guest.h"
#include "engine/gdl_engine.h"
#include "monitor.h"

#define U32(a) GVAR(uint32_t, (a))
#define I32(a) GVAR(int32_t, (a))
#define U8(a) GVAR(uint8_t, (a))

#define FN_SNPRINTF 0x80114DB8u /* (buffer, size, format, ...) */
#define FN_STRLEN 0x8011C110u
#define FN_STRCPY 0x8011BE04u
#define FN_STRTOL 0x8011C3F0u   /* (string, &end, base) */
#define FN_QIO_WRITE 0x800E8BB4u /* (device, buffer, length) */
#define FN_QIO_READ 0x800E8A1Cu  /* (receive object, buffer, length) */

#define STR_HEXDIGITS 0x8013E778u /* "0123456789ABCDEF" */
#define STR_FMT_LX 0x8013E788u    /* "%lX" */
#define STR_FMT_SREC 0x8013E78Cu  /* the start of an S-record line, takes the length-and-address string */
#define STR_ECHO_REPLY 0x8013E798u /* the text printed for an empty range with replies on */
#define STR_PREFIX 0x8013E7A8u    /* three bytes put in front of a reply with the echo flag */
#define STR_FMT_RANGE 0x8013E7ACu /* range line (start, end - 1) */
#define STR_S9 0x8013E7C4u        /* the 11 bytes of the end record */

static uint32_t call4(gaddr fn, uint32_t a, uint32_t b, uint32_t c, uint32_t d)
{
    return gdl_call_i4(fn, a, b, c, d);
}

/* 0x800CEBB8
 * Format `value` as hexadecimal at buf + 1 (at most `size` characters) and put the number of digits, as a hex digit,
 * in buf[0].  Returns buf. */
gaddr MonitorHexNumber(gaddr buf, uint32_t size, uint32_t value)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    gaddr s = buf + 1;
    uint32_t n;
    call4(FN_SNPRINTF, s, size, STR_FMT_LX, value);
    n = call4(FN_STRLEN, s, 0, 0, 0);
    U8(buf) = U8(STR_HEXDIGITS + (n & 0xF));
    return buf;
}

/* 0x800CEC1C
 * Two hexadecimal digits of a byte at dst; returns dst + 2. */
gaddr MonitorHexByte(uint32_t byte, gaddr dst)
{
    U8(dst) = U8(STR_HEXDIGITS + ((byte & 0xFF) >> 4));
    dst++;
    U8(dst) = U8(STR_HEXDIGITS + (byte & 0xF));
    return dst + 1;
}

/* 0x800CEC54
 * Build the reply line (at mon + 0x48): an S-record of `count` NVRAM bytes starting at `addr`: the record start with
 * the address, the data bytes in hex, CR LF, then the two digits of the length (at +0x49) and of the checksum
 * (at +0x4C).  The checksum adds a weight per character (digits 0..9, capitals 10.., small letters from 40, and
 * $ % . _ as 36..39) of the line from its end back to the second character. */
void MonitorSRecord(gaddr mon, uint32_t addr, int32_t count)
{
    GDL_SAVED_OWN(0x003F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 (saved_width_own.py) */
    gaddr f = gdl_guest_frame(0x50);
    gaddr num = MonitorHexNumber(f + 0x18, 0x12, addr);
    gaddr out = mon + MON_REPLY;
    gaddr p;
    int32_t sum = 0, i;
    call4(FN_SNPRINTF, out, 0x50, STR_FMT_SREC, num);
    p = out + call4(FN_STRLEN, out, 0, 0, 0);
    for (i = 0; i < count; i++)
        p = MonitorHexByte(gdl_hw_read8(addr + (uint32_t)i + 0xA4600000u), p);
    U8(p) = 0xD; p++;
    U8(p) = 0xA; p++;
    U8(p) = 0;
    MonitorHexByte((uint32_t)(p - out - 3) & 0xFF, f + 0x10);
    p -= 3;
    U8(mon + 0x49) = U8(f + 0x10);
    U8(mon + 0x4A) = U8(f + 0x11);
    if (out < p) {
        do {
            uint32_t c = U8(p);
            if (c - 0x30 < 10u) sum += (int32_t)c - 0x30;
            else if (c - 0x41 < 0x1Au) sum += (int32_t)c - 0x37;
            else if (c - 0x61 < 0x1Au) sum += (int32_t)c - 0x39;
            else {
                int32_t sc = (int8_t)c;
                if (sc == 0x25) sum += 0x25;
                else if (sc < 0x26) { if (sc == 0x24) sum += 0x24; }
                else if (sc == 0x2E) sum += 0x26;
                else if (sc == 0x5F) sum += 0x27;
            }
            p--;
        } while (out < p);
    }
    MonitorHexByte((uint32_t)sum & 0xFF, f + 0x10);
    U8(mon + 0x4C) = U8(f + 0x10);
    U8(mon + 0x4D) = U8(f + 0x11);
    gdl_guest_frame_release();
}

/* 0x800CEE38
 * parse != 0: a line was typed (mon + 0x38, length at +0x14): "+E" / "-E" switch the reply flag, "+e" / "-e" the echo
 * flag, anything else is "start[ end]" in hex: the range to dump (end is one past the last, at most 0x7FF0; a bad
 * start clears the range).  With the reply flag a line announces the range.  Then (also with parse == 0, the call
 * made while a reply is idle) the next reply is sent: up to 32 bytes of the range as an S-record, the end record when
 * the range is used up, nothing when there is none. */
void MonitorCommand(gaddr mon, int32_t parse)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    gaddr f = gdl_guest_frame(0x30);
    gaddr endp = f + 0x18;
    if (parse != 0) {
        gaddr text = mon + MON_LINE;
        gaddr end;
        if (I32(mon + MON_LINE_LEN) == 3) {
            int32_t c0 = (int8_t)U8(mon + MON_LINE);
            if (c0 == 0x2B || c0 == 0x2D) {
                int32_t c1 = (int8_t)U8(text + 1);
                if (c1 == 0x45) {
                    U32(mon + MON_FLAGS) = c0 == 0x2B ? (U32(mon + MON_FLAGS) | 1u) : (U32(mon + MON_FLAGS) & ~1u);
                    I32(mon + MON_LINE_LEN) = 0;
                    goto done;
                }
                if (c1 != 0x65) {
                    I32(mon + MON_LINE_LEN) = 0;
                    goto done;
                }
                U32(mon + MON_FLAGS) = c0 == 0x2B ? (U32(mon + MON_FLAGS) | 2u) : (U32(mon + MON_FLAGS) & ~2u);
                I32(mon + MON_LINE_LEN) = 0;
                goto done;
            }
        }
        I32(mon + MON_DUMP_POS) = (int32_t)call4(FN_STRTOL, text, endp, 0x10, 0);
        end = U32(endp);
        if (text != end) {
            text = end;
            I32(mon + MON_DUMP_END) = (int32_t)call4(FN_STRTOL, text, endp, 0x10, 0) + 1;
        }
        I32(mon + MON_LINE_LEN) = 0;
        if (text == U32(endp)) {
            I32(mon + MON_DUMP_END) = 0;
            I32(mon + MON_DUMP_POS) = 0;
        } else {
            if (I32(mon + MON_DUMP_POS) < 0) I32(mon + MON_DUMP_POS) = 0;
            if (!(I32(mon + MON_DUMP_END) < 0x7FF0)) I32(mon + MON_DUMP_END) = 0x7FF0;
        }
        if (U32(mon + MON_FLAGS) & 1u) {
            gaddr src, dst = mon + MON_REPLY;
            int32_t size = 0x50, len;
            if (text == U32(endp)) { src = STR_ECHO_REPLY; len = 0xE; }
            else { src = 0; len = 0; }
            if (U32(mon + MON_FLAGS) & 2u) {
                U8(mon + 0x48) = U8(STR_PREFIX);
                U8(mon + 0x49) = U8(STR_PREFIX + 1);
                U8(mon + 0x4A) = U8(STR_PREFIX + 2);
                dst = mon + 0x4A;
                size = 0x4E;
                len += 2;
            }
            if (src != 0) {
                call4(FN_STRCPY, dst, src, 0, 0);
            } else {
                gdl_guest_regs r = { { dst, (uint32_t)size, STR_FMT_RANGE, U32(mon + MON_DUMP_POS) } };
                r.stack[0] = (uint32_t)(I32(mon + MON_DUMP_END) - 1);
                r.stack_words = 1;
                gdl_guest_call(FN_SNPRINTF, &r);
                len += (int32_t)r.v0;
            }
            call4(FN_QIO_WRITE, U32(mon + MON_OUT_DEV), mon + MON_REPLY, (uint32_t)len, 0);
            I32(mon + MON_BUSY) = 1;
        }
        if (I32(mon + MON_BUSY) != 0) goto done;
    }
    {
        int32_t n = I32(mon + MON_DUMP_END) - I32(mon + MON_DUMP_POS);
        int32_t len;
        gaddr out;
        if (n < 0) {
            n = 0;
            I32(mon + MON_DUMP_POS) = 0;
            I32(mon + MON_DUMP_END) = 0;
        }
        if (!(n < 0x21)) n = 0x20;
        U8(mon + MON_REPLY) = 0;
        if (n != 0) {
            MonitorSRecord(mon, (uint32_t)I32(mon + MON_DUMP_POS), n);
            I32(mon + MON_DUMP_POS) = I32(mon + MON_DUMP_POS) + n;
        } else {
            if (I32(mon + MON_DUMP_POS) != 0) {
                for (int k = 0; k < 11; k++) U8(mon + MON_REPLY + (uint32_t)k) = U8(STR_S9 + (uint32_t)k);
            }
            I32(mon + MON_DUMP_POS) = 0;
            I32(mon + MON_DUMP_END) = 0;
        }
        out = mon + MON_REPLY;
        len = (int32_t)call4(FN_STRLEN, out, 0, 0, 0);
        if (len != 0) {
            I32(mon + MON_BUSY) = 1;
            call4(FN_QIO_WRITE, U32(mon + MON_OUT_DEV), out, (uint32_t)len, 0);
        } else {
            I32(mon + MON_BUSY) = 0;
            I32(mon + MON_DUMP_POS) = 0;
            I32(mon + MON_DUMP_END) = 0;
        }
    }
done:
    gdl_guest_frame_release();
}

/* 0x800CF0FC
 * Poll of the serial monitor.  `rx` is the receive object of the driver: when it holds a received character (+0x20 is
 * its address) the character goes to the ring (echoed with the echo flag) and the next read is started.  Otherwise the
 * reply in progress is continued (and the dump range cleared when none is).  With no reply in progress the typed
 * characters of the ring are then collected into the line; a CR or LF ends the line (turned into LF + NUL) and runs
 * it; a full line sends the overflow character instead. */
void MonitorPoll(gaddr rx)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    gaddr mon = G_MON;
    gaddr ptr = U32(rx + 0x20);
    if (ptr != 0) {
        uint32_t w = U32(mon + MON_RING_W);
        U8(mon + MON_RING + w) = U8(ptr);
        if (U32(mon + MON_FLAGS) & 2u) call4(FN_QIO_WRITE, U32(mon + MON_ECHO_DEV), mon + w + MON_RING, 1, 0);
        w++;
        if (!((int32_t)w < 0x10)) w = 0;
        if (w != U32(mon + MON_RING_R)) U32(mon + MON_RING_W) = w;
        call4(FN_QIO_READ, rx, U32(rx + 0x20), 1, 0);
    } else {
        if (U32(mon + MON_BUSY) == 0) {
            U32(mon + MON_BUSY) = 0;
        } else if (U32(mon + MON_DUMP_END) != 0) {
            MonitorCommand(mon, 0);
            return;
        } else {
            U32(mon + MON_BUSY) = 0;
        }
        U32(mon + MON_DUMP_POS) = 0;
        U32(mon + MON_DUMP_END) = 0;
    }
    if (U32(mon + MON_BUSY) != 0) return;
    if (U32(mon + MON_RING_W) == U32(mon + MON_RING_R)) return;
    do {
        uint32_t r = U32(mon + MON_RING_R);
        int32_t c = (int8_t)U8(mon + MON_RING + r);
        r++;
        U32(mon + MON_RING_R) = r;
        if (!((int32_t)r < 0x10)) U32(mon + MON_RING_R) = 0;
        if (c == 0xD || c == 0xA) {
            uint32_t len = U32(mon + MON_LINE_LEN);
            U8(mon + MON_LINE + len) = 0xA;
            U32(mon + MON_LINE_LEN) = len + 1;
            U8(mon + MON_LINE + len + 1) = 0;
            MonitorCommand(mon, 1);
            return;
        }
        {
            int32_t len = I32(mon + MON_LINE_LEN);
            if (!(len < 0xF)) {
                call4(FN_QIO_WRITE, U32(mon + MON_ECHO_DEV), mon + MON_OVERFLOW_CHAR, 1, 0);
                return;
            }
            U8(mon + MON_LINE + (uint32_t)len) = (uint8_t)c;
            I32(mon + MON_LINE_LEN) = len + 1;
        }
    } while (U32(mon + MON_RING_W) != U32(mon + MON_RING_R));
}
