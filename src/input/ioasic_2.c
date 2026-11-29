/* Module "ioasic", part 2: the control and cancel requests of the serial device, its close and initialisation
 * (0x800D0794 .. 0x800D1074).  See ioasic.h and ioasic.c. */
#include "input/ioasic_priv.h"

/* 0x800D0794  Handler of the control requests 0x202 (set the line parameters from the block at +0x54) and 0x204
 * (set the modem control and the divisor from the word at +0x54, then read the settings back). */
void ioasic_800d0794(uint32_t req)
{
    GDL_SAVED_OWN(0x000F0000u); /* raw SW/LW: s0 s1 s2 s3 (saved_width_own.py) */
    uint32_t file = qio_fd2file(IA_U32(req + 0xC));
    uint32_t dev = IA_U32(IA_U32(file + 0x18) + 0x14);
    uint32_t s0 = IA_U32(req + 0x54);
    uint32_t cnt = 0;

    if (IA_U32(req + 0x60) == 0x204) {
        uint32_t a2 = (s0 >> 4) & 3;

        if (s0 & 0x40)
            a2 |= 0x10;
        uart_set(dev, 8, a2);
        uart_set(dev, 7, (s0 >> 7) & 0x7F);
        ioasic_800d06d8(dev, req);
    }
    if (IA_U32(req + 0x60) == 0x202) {
        uint32_t flags = IA_U32(s0);

        if (flags & 1) { IA_U32(dev + 0x94) = IA_U32(s0 + 4); cnt += 4; }
        if (flags & 2) { IA_U32(dev + 0x98) = IA_U32(s0 + 8); cnt += 4; }
        if (flags & 4) { IA_U32(dev + 0x9C) = IA_U32(s0 + 0xC); cnt += 4; }
        if (flags & 8) { IA_U32(dev + 0xA0) = IA_U32(s0 + 0x10); cnt += 4; }
        if (flags & 0x10) {
            uint32_t a3 = IA_U32(s0 + 0x14), t0 = IA_U32(s0 + 0x18), t1 = IA_U32(s0 + 0x1C), t2 = IA_U32(s0 + 0x20);

            IA_U32(dev + 0xA4) = a3;
            IA_U32(dev + 0xA8) = t0;
            IA_U32(dev + 0xAC) = t1;
            IA_U32(dev + 0xB0) = t2;
            a3 = IA_U32(s0 + 0x24);
            {
                int16_t h = (int16_t)IA_U16(s0 + 0x28);
                int8_t b = IA_I8(s0 + 0x2A);

                IA_U32(dev + 0xB4) = a3;
                IA_U16(dev + 0xB8) = (uint16_t)h;
                IA_U8(dev + 0xBA) = (uint8_t)b;
            }
            cnt += 0x17;
        }
        IA_U32(req + 0x18) = cnt;
        if (flags & 4)
            gdl_call_i4(FN_UART_CONFIG, dev, 0, 0, 0);
    }
    IA_U32(req + 0x14) = 0x3100;
    qio_unqueue(IA_U32(dev + 0x1C), req);
    qio_complete(req);
}

/* 0x800D0934  Control request: 0x201 get the line parameters (block of 0x2C bytes at p, count 0x2C), 0x202 / 0x204 set
 * them (queued for the handler 0x800D0794), 0x203 read the settings back, 0x205 the number of bytes waiting in the
 * receive ring, 0x206 flush the ring.  Anything else: status 0x3001. */
uint32_t ioasic_800d0934(uint32_t req, uint32_t code, uint32_t p)
{
    GDL_SAVED_OWN(0x000F0000u); /* raw SW/LW: s0 s1 s2 s3 (saved_width_own.py) */
    uint32_t file, dev, status, sr, a1, d;

    if (code - 0x201 >= 6) {
        status = 0x3001;
        IA_U32(req + 0x14) = status;
        return status;
    }
    file = qio_fd2file(IA_U32(req + 0xC));
    if (IA_U32(file + 0x18) == 0) {
        status = 0x3002;
        IA_U32(req + 0x14) = status;
        return status;
    }
    dev = IA_U32(IA_U32(file + 0x18) + 0x14);
    if (dev == 0) {
        status = 0x3002;
        IA_U32(req + 0x14) = status;
        return status;
    }
    switch (code) {
    case 0x203:
        ioasic_800d06d8(dev, req);
        IA_U32(req + 0x14) = 0x3100;
        qio_complete(req);
        return 0;
    case 0x201:
        if (p == 0) {
            status = 0x3001;
            IA_U32(req + 0x14) = status;
            return status;
        }
        IA_U32(p) = 0x1F;
        IA_U32(p + 4) = IA_U32(dev + 0x94);
        IA_U32(p + 8) = IA_U32(dev + 0x98);
        IA_U32(p + 0xC) = IA_U32(dev + 0x9C);
        IA_U32(p + 0x10) = IA_U32(dev + 0xA0);
        {
            uint32_t a3 = IA_U32(dev + 0xA4), t0 = IA_U32(dev + 0xA8), t1 = IA_U32(dev + 0xAC), t2 = IA_U32(dev + 0xB0);

            IA_U32(p + 0x14) = a3;
            IA_U32(p + 0x18) = t0;
            IA_U32(p + 0x1C) = t1;
            IA_U32(p + 0x20) = t2;
            a3 = IA_U32(dev + 0xB4);
            {
                int16_t h = (int16_t)IA_U16(dev + 0xB8);
                int8_t b = IA_I8(dev + 0xBA);

                IA_U32(p + 0x24) = a3;
                IA_U16(p + 0x28) = (uint16_t)h;
                IA_U8(p + 0x2A) = (uint8_t)b;
            }
        }
        IA_U32(req + 0x18) = 0x2C;
        IA_U32(req + 0x14) = 0x3100;
        qio_complete(req);
        return 0;
    case 0x205:
        sr = irq_set(0x7F00);
        a1 = IA_U8(dev + 0x84);
        d = IA_U8(dev + 0x85);
        irq_set(sr);
        d = a1 - d;
        if ((int32_t)d < 0)
            d += 0x10;
        IA_U32(req + 0x18) = d;
        IA_U32(req + 0x14) = 0x3100;
        qio_complete(req);
        return 0;
    case 0x206:
        sr = irq_set(0x7F00);
        IA_U8(dev + 0x85) = 0;
        IA_U8(dev + 0x84) = IA_U8(dev + 0x85);
        irq_set(sr);
        IA_U32(req + 0x14) = 0x3100;
        qio_complete(req);
        return 0;
    default: /* 0x202, 0x204 */
        if (p == 0) {
            status = 0x3001;
            IA_U32(req + 0x14) = status;
            return status;
        }
        IA_U32(req + 0x54) = p;
        IA_U32(req + 0x60) = code;
        status = qio_queue(IA_U32(dev + 0x1C), 0x800D0794u, req);
        if (status != 0)
            IA_U32(req + 0x14) = status;
        return status;
    }
}

/* 0x800D0B2C  Request that is accepted without doing anything: status 0x3100, count 0. */
uint32_t ioasic_800d0b2c(uint32_t req)
{
    IA_U32(req + 0x14) = 0x3100;
    IA_U32(req + 0x18) = 0;
    qio_complete(req);
    return 0;
}

/* 0x800D0B58  Cancel handler: ends every request waiting in the two queues of the device (status 0x3012, time-out
 * stopped, completed) and counts them in +0x18 of the cancel request, whose own time-out is stopped.  If the count
 * changed the handler queues itself again, otherwise the cancel request completes with 0x3100. */
void ioasic_800d0b58(uint32_t req)
{
    GDL_SAVED_OWN(0x003F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 (saved_width_own.py) */
    uint32_t dev = IA_U32(req + 0x54);
    uint32_t before = IA_U32(req + 0x18);
    uint32_t sr = irq_set(0x7F00);
    uint32_t q;

    if (IA_U32(req + 0x44) != 0)
        timer_stop(req + 0x40);
    while ((q = IA_U32(IA_U32(dev + 0x1C))) != 0) {
        uint32_t x = IA_U32(q + 0xC);

        IA_U32(x + 0x14) = 0x3012;
        if (IA_U32(x + 0x44) != 0)
            timer_stop(x + 0x40);
        qio_complete(x);
        qio_unqueue(IA_U32(dev + 0x1C), x);
        IA_U32(req + 0x18) = IA_U32(req + 0x18) + 1;
    }
    IA_U32(dev + 0x20) = 0;
    if (IA_U32(dev + 0x44) & 1) {
        uart_write(dev, 8, 2);
        IA_U32(dev + 0x44) &= (uint32_t)-7;
    }
    while ((q = IA_U32(IA_U32(dev + 0x18))) != 0) {
        uint32_t x = IA_U32(q + 0xC);

        IA_U32(x + 0x14) = 0x3012;
        if (IA_U32(x + 0x44) != 0)
            timer_stop(x + 0x40);
        qio_complete(x);
        qio_unqueue(IA_U32(dev + 0x18), x);
        IA_U32(req + 0x18) = IA_U32(req + 0x18) + 1;
    }
    IA_U32(dev + 0x24) = 0;
    irq_set(sr);
    if (IA_U32(req + 0x18) != before) {
        IA_U32(req + 0x38) = 0x800D0B58u;
        IA_U32(req + 0x3C) = req;
        prc_q_ast(0, req + 0x30);
    } else {
        IA_U32(req + 0x14) = 0x3100;
        qio_complete(req);
    }
}

/* 0x800D0CF8  Cancel request: queues the cancel handler 0x800D0B58 with the device record in +0x54 (status 0x3002
 * when the descriptor has no device). */
uint32_t ioasic_800d0cf8(uint32_t req)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    uint32_t file = qio_fd2file(IA_U32(req + 0xC));
    uint32_t q = IA_U32(file + 0x18);
    uint32_t dev, status;

    if (q == 0) {
        status = 0x3002;
        IA_U32(req + 0x14) = status;
        return status;
    }
    dev = IA_U32(q + 0x14);
    if (dev == 0) {
        status = 0x3002;
        IA_U32(req + 0x14) = status;
        return status;
    }
    IA_U32(req + 0x54) = dev;
    IA_U32(req + 0x38) = 0x800D0B58u;
    IA_U32(req + 0x3C) = req;
    prc_q_ast(0, req + 0x30);
    return 0;
}

/* 0x800D0D64  Completion handler of a close: frees the request block, drops the open count of the device (register 8
 * is cleared when the last user goes), frees the file record and completes the parent request with 0x3500. */
void ioasic_800d0d64(uint32_t req)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    uint32_t parent = IA_U32(req + 0x20);
    uint32_t file, q, dev;

    IA_U32(parent + 0x18) = IA_U32(req + 0x18);
    gdl_call_i4(FN_QIO_FREEIOQ, req, 0, 0, 0);
    file = qio_fd2file(IA_U32(parent + 0xC));
    if (file != 0) {
        q = IA_U32(file + 0x18);
        if (q == 0) {
            IA_U32(file + 0x18) = 0;
        } else {
            dev = IA_U32(q + 0x14);
            if (dev == 0) {
                IA_U32(file + 0x18) = 0;
            } else {
                int32_t n = IA_I32(dev + 0x5C);

                if (n > 0)
                    IA_I32(dev + 0x5C) = n - 1;
                if (IA_U32(dev + 0x5C) != 0) {
                    IA_U32(file + 0x18) = 0;
                } else {
                    uart_write(dev, 8, (uint32_t)-4);
                    IA_U32(file + 0x18) = 0;
                }
            }
        }
        gdl_call_i4(FN_QIO_FREEFILE, file, 0, 0, 0);
    }
    IA_U32(parent + 0xC) = (uint32_t)-1;
    IA_U32(parent + 0x14) = 0x3500;
    IA_U32(parent + 0x18) = 0;
    qio_complete(parent);
}

/* 0x800D0E24  Close: takes a request block, marks the file record (+0x10 bit 0), has the cancel routine run on the
 * block with the completion handler 0x800D0D64; status 0x3005 when no block is free. */
uint32_t ioasic_800d0e24(uint32_t req)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    uint32_t blk = gdl_call_i4(FN_QIO_GETIOQ, req, 0, 0, 0);
    uint32_t file, sr, v;

    if (blk == 0) {
        IA_U32(req + 0x14) = 0x3005;
        qio_complete(req);
        return 0;
    }
    file = qio_fd2file(IA_U32(req + 0xC));
    sr = irq_set(0x7F00);
    v = IA_U32(file + 0x10) | 1;
    IA_U32(file + 0x10) = v;
    irq_set(sr);
    IA_U32(blk + 0x1C) = 0x800D0D64u;
    IA_U32(blk + 0x20) = req;
    IA_U32(blk + 0xC) = IA_U32(req + 0xC);
    return ioasic_800d0cf8(blk);
}

/* 0x800D0EC4  Sets up the register block of UART channel n of the driver table: register base 0xBFA00000, the
 * accessor table, the queue heads; registers the driver entry. */
uint32_t ioasic_800d0ec4(uint32_t idx)
{
    uint32_t entry = IA_UART_DRIVERS + idx * 24;
    uint32_t n = IA_U32(entry + 0x10);
    uint32_t dev = IA_UART_RECORDS + n * IA_UART_RECORD_SIZE;

    IA_U32(dev + 0x28) = 0xBFA00000u;
    IA_U32(dev + 0x40) = IA_UART_REG_TABLE;
    IA_U32(dev + 0x18) = dev;
    IA_U32(dev + 0x1C) = dev + 0xC;
    IA_U32(dev + 0x44) = 0;
    return gdl_call_i4(FN_QIO_REGISTER, entry, 0, 0, 0);
}

/* 0x800D0F40  Creates the driver object of channel n (type 0x23, name at 0x800CFE68); the record keeps it in +0x58. */
void ioasic_800d0f40(uint32_t idx)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    uint32_t entry = IA_UART_DRIVERS + idx * 24;
    uint32_t n = IA_U32(entry + 0x10);
    uint32_t dev = IA_UART_RECORDS + n * IA_UART_RECORD_SIZE;

    IA_U32(dev + 0x58) = gdl_call_i4(FN_CREATE_DRIVER, 0x23, IA_UART_DRIVER_NAME, 0, 0);
}

/* 0x800D0FAC  Initialises every channel once (the first call), then configures the channels that have a register
 * base: settings word 0x31E00D, configure, registers 3 and 8 set. */
void ioasic_800d0fac(void)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    uint32_t dev = IA_UART_RECORDS;
    int32_t i;

    if (IA_U32(IA_UART_INIT_DONE) == 0) {
        i = 0;
        do { ioasic_800d0ec4((uint32_t)i); i++; } while (i <= 0);
        i = 0;
        do { ioasic_800d0f40((uint32_t)i); i++; } while (i <= 0);
        IA_U32(IA_UART_INIT_DONE) = 1;
    }
    i = 0;
    do {
        if (IA_U32(dev + 0x28) != 0) {
            IA_U32(dev + 0x9C) = 0x31E00Du;
            gdl_call_i4(FN_UART_CONFIG, dev, 0, 0, 0);
            uart_set(dev, 3, 1);
            uart_set(dev, 8, 8);
        }
        i++;
        dev += IA_UART_RECORD_SIZE;
    } while (i <= 0);
}
