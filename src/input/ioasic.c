/* Module "ioasic", part 1: the queued-I/O handlers of the serial device, the device initialisation and the coin scan
 * (0x800D0024 .. 0x800D15xx).  See ioasic.h.  A request block (qio request) has: +0x0C descriptor, +0x10 time-out
 * ticks, +0x14 status, +0x18 count, +0x20 parent request, +0x30 queue message (+0x38 handler, +0x3C argument),
 * +0x40 time-out timer (+0x48 handler, +0x4C argument, +0x50 ticks), +0x44 timer armed, +0x54 argument, +0x58 device
 * record, +0x60 command, +0x64 flag.  The device record (a UART channel, 0xBC bytes): +0x18 / +0x1C the two request
 * queues, +0x20 the request in progress, +0x24 the request being handled, +0x28 the register base, +0x2C a timer
 * (+0x34 handler, +0x38 argument, +0x3C ticks, +0x30 armed), +0x44 state flags, +0x48 the last modem status, +0x5C the
 * open count, +0x84 / +0x85 receive ring head and tail, +0x88 interrupt-enable shadow, +0x94.. the line settings. */
#include "input/ioasic.h"

#include "input/ioasic_priv.h"

#define H_DEV_HANDLER 0x800D0094u /* the handler that runs a read / write request on the device */

/* 0x800D0024  Queue the request (flag +0x64 = 1) for the handler 0x800D0094; returns the queue result. */
uint32_t ioasic_800d0024(uint32_t req)
{
    IA_U32(req + 0x64) = 1;
    IA_U32(req + 0x38) = 0x800D0094u;
    IA_U32(req + 0x3C) = req;
    return prc_q_ast(0, req + 0x30);
}

/* 0x800D0060  Queue the request for the handler 0x800D0024 (the time-out of a request). */
uint32_t ioasic_800d0060(uint32_t req)
{
    IA_U32(req + 0x38) = 0x800D0024u;
    IA_U32(req + 0x3C) = req;
    return prc_q_ast(0, req + 0x30);
}

/* 0x800D0094  Handler: finishes the request (flag +0x64 set: status 0x3013, the request leaves the queue, completes)
 * or starts it (arms the time-out timer, starts the device). */
void ioasic_800d0094(uint32_t req)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    uint32_t dev = IA_U32(req + 0x58);

    if (IA_U32(req + 0x64) != 0) {
        IA_U32(dev + 0x24) = 0;
        IA_U32(req + 0x14) = 0x3013;
        qio_unqueue(IA_U32(dev + 0x18), req);
        qio_complete(req);
        return;
    }
    IA_U32(dev + 0x24) = req;
    if (IA_U32(req + 0x44) == 0 && IA_U32(req + 0x10) != 0) {
        uint32_t timer = req + 0x40;
        IA_U32(timer + 8) = 0x800D0060u;
        IA_U32(timer + 0xC) = req;
        IA_U32(timer + 0x10) = IA_U32(req + 0x10);
        timer_start(timer);
    }
    gdl_call_i4(FN_UART_START, dev, 0, 0, 0);
}

/* 0x800D0130  Receive request (a3 = nonblocking): a device with bit 0 set in its first word. */
uint32_t ioasic_800d0130(uint32_t req, uint32_t a1, uint32_t a2, uint32_t a3)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    uint32_t file, q, status;

    (void)a1;
    file = qio_fd2file(IA_U32(req + 0xC));
    if (!(IA_U32(file) & 1)) {
        status = 0x300D;
        IA_U32(req + 0x14) = status;
        return status;
    }
    if (a3 == 0)
        IA_U32(req + 0x14) = 0x3100;
    if (IA_U32(req + 0x14) != 0) {
        IA_U32(req + 0x18) = 0;
        qio_complete(req);
        return 0;
    }
    q = IA_U32(IA_U32(file + 0x18) + 0x14);
    if (q == 0) {
        status = 0x3002;
        IA_U32(req + 0x14) = status;
        return status;
    }
    IA_U32(req + 0x54) = a2;
    IA_U32(req + 0x60) = a3;
    IA_U32(req + 0x58) = q;
    IA_U32(req + 0x64) = 0;
    return qio_queue(IA_U32(q + 0x18), 0x800D0094u, req);
}

/* 0x800D01F0  ioasic_800d0130 with a1 = 0 (the blocking form). */
uint32_t ioasic_800d01f0(uint32_t req, uint32_t a1, uint32_t a2)
{
    return ioasic_800d0130(req, 0, a1, a2);
}

/* 0x800D0218  Handler of the transmit request: stops the transmit interrupt, status 0x3100 (0x3013 when the
 * count is 0), the request leaves the queue and completes. */
void ioasic_800d0218(uint32_t req)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    uint32_t dev = IA_U32(req + 0x58);
    uint32_t sr = irq_set(0x7F00);

    uart_write(dev, 3, (uint32_t)-3);
    IA_U32(dev + 0x88) &= (uint32_t)-3;
    if (IA_U32(dev + 0x44) & 1) {
        uart_write(dev, 8, 2);
        IA_U32(dev + 0x44) &= (uint32_t)-7;
    }
    IA_U32(req + 0x14) = IA_U32(req + 0x18) != 0 ? 0x3100 : 0x3013;
    IA_U32(dev + 0x20) = 0;
    irq_set(sr);
    qio_unqueue(IA_U32(dev + 0x1C), req);
    qio_complete(req);
}

/* 0x800D02D8  Queue the request for the handler 0x800D0218. */
uint32_t ioasic_800d02d8(uint32_t req)
{
    IA_U32(req + 0x38) = 0x800D0218u;
    IA_U32(req + 0x3C) = req;
    return prc_q_ast(0, req + 0x30);
}

/* 0x800D030C  Timer handler of a device record: polls the modem status (register 0xA) while bit 8 of the state is
 * set; when the line has settled (bit 4) it enables the interrupt again; re-arms the timer (1000 ticks). */
void ioasic_800d030c(uint32_t dev)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    if (IA_U32(dev + 0x44) & 8) {
        uint32_t sr = irq_set(0x7F00);
        uint32_t st = uart_read(dev, 0xA);

        IA_U32(dev + 0x48) = st & 0xFF;
        if (st & 0x10) {
            IA_U32(dev + 0x44) &= (uint32_t)-9;
            if (IA_U32(dev + 0x20) != 0 && !(IA_U32(dev + 0x88) & 2)) {
                IA_U32(dev + 0x88) |= 2;
                uart_write(dev, 3, 2);
            }
        }
        irq_set(sr);
    }
    IA_U32(dev + 0x3C) = 0x3E8;
    timer_start(dev + 0x2C);
}

/* 0x800D03C0  Handler of the transmit side: records the request in progress, enables the transmit interrupt (starting
 * the status poll timer when the modem lines are not ready) and arms the request's time-out timer. */
void ioasic_800d03c0(uint32_t req)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    uint32_t dev = IA_U32(req + 0x58);
    uint32_t sr = irq_set(0x7F00);

    IA_U32(dev + 0x20) = req;
    if ((IA_U32(dev + 0x9C) & 0x80000800u) == 0x80000000u) {
        IA_U32(dev + 0x88) |= 4;
        uart_write(dev, 3, 8);
        if (IA_U32(dev + 0x30) == 0) {
            IA_U32(dev + 0x34) = 0x800D030Cu;
            IA_U32(dev + 0x38) = dev;
            IA_U32(dev + 0x3C) = 0x3E8;
            timer_start(dev + 0x2C);
        }
    }
    if (!(IA_U32(dev + 0x88) & 2)) {
        if (IA_U32(dev + 0x44) & 1) {
            uart_write(dev, 8, (uint32_t)-3);
            uart_set(dev, 1, 0xFF);
            IA_U32(dev + 0x44) |= 2;
        } else {
            IA_U32(dev + 0x88) |= 2;
            uart_write(dev, 3, 2);
        }
    }
    irq_set(sr);
    if (IA_U32(req + 0x10) != 0 && IA_U32(req + 0x60) != 0) {
        IA_U32(req + 0x48) = 0x800D02D8u;
        IA_U32(req + 0x4C) = req;
        IA_U32(req + 0x50) = IA_U32(req + 0x10);
        timer_start(req + 0x40);
    }
}

/* 0x800D0500  Transmit request (a3 = nonblocking): a device with bit 1 set in its first word. */
uint32_t ioasic_800d0500(uint32_t req, uint32_t a1, uint32_t a2, uint32_t a3)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    uint32_t file, q, status;

    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (by hand: saved_width_own.py does not find this definition) */
    (void)a1;
    file = qio_fd2file(IA_U32(req + 0xC));
    if (!(IA_U32(file) & 2)) {
        status = 0x300E;
        IA_U32(req + 0x14) = status;
        return status;
    }
    if (a3 == 0)
        IA_U32(req + 0x14) = 0x3100;
    if (IA_U32(req + 0x14) != 0) {
        IA_U32(req + 0x18) = 0;
        qio_complete(req);
        return 0;
    }
    q = IA_U32(IA_U32(file + 0x18) + 0x14);
    if (q == 0) {
        status = 0x3002;
        IA_U32(req + 0x14) = status;
        return status;
    }
    IA_U32(req + 0x54) = a2;
    IA_U32(req + 0x58) = q;
    IA_U32(req + 0x60) = a3;
    IA_U32(req + 0x64) = 0;
    return qio_queue(IA_U32(q + 0x1C), 0x800D03C0u, req);
}

/* 0x800D05C0  ioasic_800d0500 with a1 = 0. */
uint32_t ioasic_800d05c0(uint32_t req, uint32_t a1, uint32_t a2)
{
    return ioasic_800d0500(req, 0, a1, a2);
}

/* 0x800D05E8  Open: the first open of the device enables its interrupts (register 8, value 3); the file record is
 * cleared; the request completes with status 0x3100. */
uint32_t ioasic_800d05e8(uint32_t req)
{
    GDL_SAVED_OWN(0x000F0000u); /* raw SW/LW: s0 s1 s2 s3 (saved_width_own.py) */
    uint32_t file = qio_fd2file(IA_U32(req + 0xC));
    uint32_t dev = IA_U32(IA_U32(file + 0x18) + 0x14);
    uint32_t sr = irq_set(0x7F00);

    if (IA_U32(dev + 0x5C) == 0)
        uart_write(dev, 8, 3);
    IA_U32(dev + 0x5C) += 1;
    irq_set(sr);
    IA_U32(file + 0x1C) = 0;
    IA_U32(file + 4) = 0;
    IA_U32(file + 8) = 0;
    IA_U32(file + 0xC) = 0;
    IA_U32(file + 0x10) = 0;
    IA_U32(file + 0x20) = 0;
    IA_U32(req + 0x14) = 0x3100;
    qio_complete(req);
    return 0;
}

/* 0x800D069C  Status 0x3100 with no data; the info block gets +4 = 0x2000 and zeros. */
uint32_t ioasic_800d069c(uint32_t req, uint32_t out)
{
    IA_U32(req + 0x14) = 0x3100;
    IA_U32(req + 0x18) = 0;
    IA_U32(out + 4) = 0x2000;
    IA_U32(out + 0x10) = 0;
    IA_U32(out + 0x2C) = 0;
    IA_U32(out + 0x30) = 0;
    qio_complete(req);
    return 0;
}

/* 0x800D06D8  Reads the line settings back from the registers into the request's word at +0x18 (bits 0..3 from
 * register 0xA >> 4, 0x10 / 0x20 / 0x40 from register 8 bits 0 / 1 / 4, the divisor register 7 in bits 7..13). */
void ioasic_800d06d8(uint32_t dev, uint32_t out)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    uint32_t v = uart_read(dev, 0xA);
    uint32_t m;

    IA_U32(out + 0x18) = ((int32_t)v >> 4) & 0xF;
    m = uart_read(dev, 8);
    if (m & 1)
        IA_U32(out + 0x18) |= 0x10;
    if (m & 2)
        IA_U32(out + 0x18) |= 0x20;
    if (m & 0x10)
        IA_U32(out + 0x18) |= 0x40;
    v = uart_read(dev, 7) & 0x7F;
    IA_U32(out + 0x18) |= v << 7;
}
