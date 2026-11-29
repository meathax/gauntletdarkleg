/* QIO request queues and synchronous wrappers.  Functions retain the guest
 * queue layout and status values; calls outside this module stay bridged. */
#include "fsys/qio.h"
#include "fsys/qio_sx.h"
#include "os/gdl_os.h"
#include "engine/gdl_engine.h"

#define U32(a) GVAR(uint32_t, (a))
#define U8(a) GVAR(uint8_t, (a))
#define QIO_WAIT_GATE 0x800DAA20u
#define QIO_AST_START 0x800DAA2Cu

static uint64_t qio_call_v0_64(gaddr function, uint64_t a0, uint64_t a1,
                               uint64_t a2, uint64_t a3)
{
    gdl_guest_regs regs = { 0 };
    regs.a[0] = (uint32_t)a0;
    regs.a[1] = (uint32_t)a1;
    regs.a[2] = (uint32_t)a2;
    regs.a[3] = (uint32_t)a3;
    regs.a64[0] = a0;
    regs.a64[1] = a1;
    regs.a64[2] = a2;
    regs.a64[3] = a3;
    regs.a64_mask = 0x0Fu;
    qio_guest_call(function, &regs);
    return regs.v0_64;
}

static int32_t qio_wait_gate(void)
{
    return (int32_t)qio_call4(QIO_WAIT_GATE, 0, 0, 0, 0);
}

/* The IOQ status word is written by the disk interrupt (raw: LW/BEQZ spin).  No guest time passes inside C, so the
 * linked build waits for the interrupt with gdl_guest_idle() while the word is still zero (no-op in the verifier). */
static uint32_t qio_wait_status(gaddr ioq, uint32_t result)
{
    while (result == 0) {
        result = U32(ioq + 0x14);
        if (result == 0)
            gdl_guest_idle();
    }
    return result;
}

/* 0x800E99DC  Append an AST request and start the AST worker for an empty queue. */
uint32_t qio_800e99dc(gaddr queue, gaddr action, gaddr req)
{
    GDL_SAVED_OWN(0x000F0000u); /* raw SW/LW: s0 s1 s2 s3 (saved_width_own.py) */
    qio_sx_saves(0x000F0000u);
    (void)gdl_guest_frame(0x28u);
    uint64_t sr;
    gaddr entry;

    if (queue == 0 || action == 0 || req == 0) {
        gdl_guest_frame_release();
        return 0x2C01;
    }
    sr = qio_call_v0_64(FN_QIO_SWAP_IE, 0x7F00u, 0u, 0u, 0u);
    entry = req + 0x30;
    if (U32(req + 0x34) != 0) {
        (void)qio_call_v0_64(FN_QIO_SWAP_IE, sr, 0u, 0u, 0u);
        gdl_guest_frame_release();
        return 0x2C05;
    }
    if (U32(queue) == 0) {
        U32(entry) = 0;
        U32(req + 0x38) = action;
        U32(req + 0x3C) = req;
        U32(queue) = entry;
        if (qio_call_v0_64(QIO_AST_START, 0u,
                           (uint64_t)(int64_t)(int32_t)entry, 0u, 0u) != 0u) {
            U32(queue) = 0;
            (void)qio_call_v0_64(FN_QIO_SWAP_IE, sr, 0u, 0u, 0u);
            gdl_guest_frame_release();
            return 0x2C02;
        }
    } else {
        if (U32(U32(queue) + 0x0C) == req) {
            (void)qio_call_v0_64(FN_QIO_SWAP_IE, sr, 0u, 0u, 0u);
            gdl_guest_frame_release();
            return 0x2C03;
        }
        U32(entry) = 0;
        U32(req + 0x38) = action;
        U32(req + 0x3C) = req;
        if (U32(queue + 8) == 0)
            U32(queue + 4) = entry;
        else
            U32(U32(queue + 8)) = entry;
        U32(queue + 8) = entry;
        U32(req + 0x34) = queue + 4;
    }
    (void)qio_call_v0_64(FN_QIO_SWAP_IE, sr, 0u, 0u, 0u);
    gdl_guest_frame_release();
    return 0;
}

/* 0x800E9AEC  Remove the first AST request when it belongs to req; restart the worker after unlinking it. */
static uint32_t qio_800e9aec_paths(gaddr queue, gaddr req)
{
    (void)gdl_guest_frame(0x20u);
    gaddr entry, next;
    uint64_t sr;
    uint64_t result;

    if (queue == 0) {
        gdl_guest_frame_release();
        return 0x2C01;
    }
    if (U32(queue) == 0)
    {
        gdl_guest_frame_release();
        return 0x2C07;
    }
    entry = U32(queue);
    if (U32(entry + 0x0C) != req) {
        gdl_guest_frame_release();
        return 0x2C06;
    }
    sr = qio_call_v0_64(FN_QIO_SWAP_IE, 0x7F00u, 0u, 0u, 0u);
    next = U32(queue + 4);
    U32(queue) = next;
    if (next == 0) {
        U32(queue + 8) = 0;
        (void)qio_call_v0_64(FN_QIO_SWAP_IE, sr, 0u, 0u, 0u);
        gdl_guest_frame_release();
        return 0;
    }
    U32(queue + 4) = U32(next);
    if (U32(queue + 4) == 0)
        U32(queue + 8) = 0;
    (void)qio_call_v0_64(FN_QIO_SWAP_IE, sr, 0u, 0u, 0u);
    U32(next) = 0;
    U32(next + 4) = 0;
    result = qio_call_v0_64(QIO_AST_START, 0u,
                             (uint64_t)(int64_t)(int32_t)next, 0u, 0u);
    uint32_t answer = result == 0 ? 0u : 0x2C02u;
    gdl_guest_frame_release();
    return answer;
}

/* 0x800E9AEC: the path taken decides which s-registers come back as words (qio_sx.h). */
uint32_t qio_800e9aec(gaddr queue, gaddr req)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    const uint32_t sx_outer = qio_sx_begin();
    const uint32_t result = qio_800e9aec_paths(queue, req);
    qio_sx_end(sx_outer, 0x00030000u);
    return result;
}

/* 0x800E9B98  Cancel an IOQ through its device's cancel operation. */
uint32_t qio_800e9b98(gaddr ioq)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    qio_sx_saves(0x00010000u);
    uint32_t status = 0x3001;
    gaddr file, dev, ops, fn;

    if (ioq == 0)
        return status;
    status = 0x3007;
    if (U32(ioq + 0x34) == 0) {
        U32(ioq + 0x18) = 0;
        file = qio_call4(FN_QIO_FD2FILE, U32(ioq + 0x0C), 0, 0, 0);
        if (file == 0 || U32(file + 0x18) == 0) {
            status = 0x300B;
        } else {
            dev = U32(file + 0x18);
            ops = U32(dev + 8);
            fn = ops == 0 ? 0 : U32(ops + 0x38);
            U32(ioq + 0x14) = 0;
            if (fn != 0) {
                gdl_guest_regs r = { { ioq, 0, 0, 0 } };
                qio_guest_call(fn, &r);
                return r.v0;
            }
            status = 0x3004;
        }
    }
    U32(ioq + 0x14) = status;
    return status;
}

/* 0x800E9C20  Append an AST entry to a FIFO list, updating its tail pointer. */
void qio_800e9c20(gaddr first_link, gaddr tail_link, gaddr entry)
{
    if (entry == 0 || first_link == 0 || tail_link == 0)
        return;
    U32(entry + 0x30) = 0;
    U32(entry + 0x34) = first_link;
    if (U32(tail_link) != 0) {
        U32(U32(tail_link) + 0x30) = entry;
        U32(tail_link) = entry;
        return;
    }
    U32(tail_link) = entry;
    U32(first_link) = entry;
}

/* 0x800E9C64  Detach all AST requests whose owner IOQ has descriptor fd. */
gaddr qio_800e9c64(gaddr queue, uint32_t fd)
{
    GDL_SAVED_OWN(0x000F0000u); /* raw SW/LW: s0 s1 s2 s3 (saved_width_own.py) */
    qio_sx_saves(0x000F0000u);
    gaddr frame = gdl_guest_frame(0x30);
    gaddr head = frame + 0x10;
    gaddr tail = frame + 0x14;
    gaddr *link;
    gaddr entry;
    gaddr result;
    uint32_t sr;

    U32(head) = 0;
    U32(tail) = 0;
    sr = qio_call4(FN_QIO_SWAP_IE, 0x7F00, 0, 0, 0);
    link = GPTR(gaddr, queue + 4);
    U32(queue + 8) = 0;
    entry = *link;
    while (entry != 0) {
        gaddr next = U32(entry);
        gaddr owner = U32(entry + 0x0C);
        if (U32(owner + 0x0C) == fd) {
            *link = next;
            qio_800e9c20(head, tail, owner);
        } else {
            U32(queue + 8) = entry;
            link = GPTR(gaddr, entry);
        }
        entry = *link;
    }
    qio_call4(FN_QIO_SWAP_IE, sr, 0, 0, 0);
    result = U32(head);
    gdl_guest_frame_release();
    return result;
}

/* 0x800E9D10  Complete detached AST requests with status and return the queue's matching active IOQ. */
gaddr qio_800e9d10(gaddr queue, uint32_t fd, uint32_t status)
{
    GDL_SAVED_OWN(0x000F0000u); /* raw SW/LW: s0 s1 s2 s3 (saved_width_own.py) */
    qio_sx_saves(0x000F0000u);
    gaddr entry = qio_800e9c64(queue, fd);
    while (entry != 0) {
        gaddr next = U32(entry + 0x30);
        U32(entry + 0x30) = 0;
        U32(entry + 0x34) = 0;
        U32(entry + 0x14) = status;
        qio_call4(FN_QIO_COMPLETE, entry, 0, 0, 0);
        entry = next;
    }
    if (U32(queue) == 0)
        return 0;
    entry = U32(U32(queue) + 0x0C);
    return U32(entry + 0x0C) == fd ? entry : 0;
}

/* 0x800E9DA0  Complete every AST entry in a linked queue with status. */
uint32_t qio_800e9da0(gaddr entry, uint32_t status)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    qio_sx_saves(0x00070000u);
    uint32_t count = 0;
    while (entry != 0) {
        gaddr next = U32(entry + 0x30);
        U32(entry + 0x34) = 0;
        U32(entry + 0x30) = 0;
        U32(entry + 0x14) = status;
        count++;
        qio_call4(FN_QIO_COMPLETE, entry, 0, 0, 0);
        entry = next;
    }
    return count;
}

/* 0x800E9E04  Read at a position, requiring an open readable descriptor. */
uint32_t qio_800e9e04(gaddr ioq, gaddr buf, uint32_t len)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    qio_sx_saves(0x00070000u);
    uint32_t status = 0x3001;
    gaddr file, ops, fn;

    if (ioq == 0)
        return status;
    status = 0x3007;
    if (U32(ioq + 0x34) == 0) {
        U32(ioq + 0x18) = 0;
        status = 0x3001;
        if (buf != 0 && len != 0) {
            file = qio_call4(FN_QIO_FD2FILE, U32(ioq + 0x0C), 0, 0, 0);
            if (file == 0 || U32(file + 0x18) == 0) {
                status = 0x300B;
            } else {
                status = 0x300D;
                if ((U32(file) & 1u) != 0) {
                    ops = U32(U32(file + 0x18) + 8);
                    fn = U32(ops + 0x60);
                    if (fn != 0) {
                        U32(ioq + 0x14) = 0;
                        return qio_call4(fn, ioq, buf, len, 0);
                    }
                    status = 0x3004;
                }
            }
        }
    }
    U32(ioq + 0x14) = status;
    return status;
}

/* 0x800E9ECC  Write at a position, requiring an open writable descriptor. */
uint32_t qio_800e9ecc(gaddr ioq, gaddr buf, uint32_t len)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    qio_sx_saves(0x00070000u);
    uint32_t status = 0x3001;
    gaddr file, ops, fn;

    if (ioq == 0)
        return status;
    status = 0x3007;
    if (U32(ioq + 0x34) == 0) {
        U32(ioq + 0x18) = 0;
        status = 0x3001;
        if (buf != 0 && len != 0) {
            file = qio_call4(FN_QIO_FD2FILE, U32(ioq + 0x0C), 0, 0, 0);
            if (file == 0 || U32(file + 0x18) == 0) {
                status = 0x300B;
            } else {
                status = 0x300E;
                if ((U32(file) & 2u) != 0) {
                    ops = U32(U32(file + 0x18) + 8);
                    fn = U32(ops + 0x64);
                    if (fn != 0) {
                        U32(ioq + 0x14) = 0;
                        return qio_call4(fn, ioq, buf, len, 0);
                    }
                    status = 0x3004;
                }
            }
        }
    }
    U32(ioq + 0x14) = status;
    return status;
}

/* 0x800E9F94  Open and wait for the request's completion status. */
static uint32_t qio_800e9f94_paths(gaddr ioq, gaddr path, uint32_t mode)
{
    if (ioq == 0)
        return 0x3001;
    if (qio_wait_gate() < 0)
        return qio_wait_status(ioq, qio_open(ioq, path, mode));
    U32(ioq + 0x14) = 0x3003;
    return 0x3003;
}

/* 0x800E9F94: the path taken decides which s-registers come back as words (qio_sx.h). */
uint32_t qio_800e9f94(gaddr ioq, gaddr path, uint32_t mode)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    const uint32_t sx_outer = qio_sx_begin();
    const uint32_t result = qio_800e9f94_paths(ioq, path, mode);
    qio_sx_end(sx_outer, 0x00070000u);
    return result;
}

/* 0x800EA018  Open from a QIO record and wait for completion. */
static uint32_t qio_800ea018_paths(gaddr ioq, gaddr rec)
{
    if (ioq == 0)
        return 0x3001;
    if (qio_wait_gate() < 0)
        return qio_wait_status(ioq, qio_800e90f8(ioq, rec));
    U32(ioq + 0x14) = 0x3003;
    return 0x3003;
}

/* 0x800EA018: the path taken decides which s-registers come back as words (qio_sx.h). */
uint32_t qio_800ea018(gaddr ioq, gaddr rec)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    const uint32_t sx_outer = qio_sx_begin();
    const uint32_t result = qio_800ea018_paths(ioq, rec);
    qio_sx_end(sx_outer, 0x00030000u);
    return result;
}

/* 0x800EA08C  Close and wait for completion. */
static uint32_t qio_800ea08c_paths(gaddr ioq)
{
    if (ioq == 0)
        return 0x3001;
    if (qio_wait_gate() < 0)
        return qio_wait_status(ioq, qio_close(ioq));
    U32(ioq + 0x14) = 0x3003;
    return 0x3003;
}

/* 0x800EA08C: the path taken decides which s-registers come back as words (qio_sx.h). */
uint32_t qio_800ea08c(gaddr ioq)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    const uint32_t sx_outer = qio_sx_begin();
    const uint32_t result = qio_800ea08c_paths(ioq);
    qio_sx_end(sx_outer, 0x00010000u);
    return result;
}

/* 0x800EA0F0  Issue an ioctl and wait for completion. */
uint32_t qio_800ea0f0(gaddr ioq, uint32_t request, uint32_t arg)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    qio_sx_saves(0x00070000u);
    if (ioq == 0)
        return 0x3001;
    if (qio_wait_gate() < 0)
        return qio_wait_status(ioq, qio_800e922c(ioq, request, arg));
    U32(ioq + 0x14) = 0x3003;
    return 0x3003;
}

/* 0x800EA174  Run the first path-name operation synchronously. */
static uint32_t qio_800ea174_paths(gaddr ioq, gaddr path)
{
    if (ioq == 0)
        return 0x3001;
    if (qio_wait_gate() < 0)
        return qio_wait_status(ioq, qio_800e8da0(ioq, path));
    U32(ioq + 0x14) = 0x3003;
    return 0x3003;
}

/* 0x800EA174: the path taken decides which s-registers come back as words (qio_sx.h). */
uint32_t qio_800ea174(gaddr ioq, gaddr path)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    const uint32_t sx_outer = qio_sx_begin();
    const uint32_t result = qio_800ea174_paths(ioq, path);
    qio_sx_end(sx_outer, 0x00030000u);
    return result;
}

/* 0x800EA1E8  Run the second path-name operation synchronously. */
static uint32_t qio_800ea1e8_paths(gaddr ioq, gaddr path)
{
    if (ioq == 0)
        return 0x3001;
    if (qio_wait_gate() < 0)
        return qio_wait_status(ioq, qio_800e8eb4(ioq, path));
    U32(ioq + 0x14) = 0x3003;
    return 0x3003;
}

/* 0x800EA1E8: the path taken decides which s-registers come back as words (qio_sx.h). */
uint32_t qio_800ea1e8(gaddr ioq, gaddr path)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    const uint32_t sx_outer = qio_sx_begin();
    const uint32_t result = qio_800ea1e8_paths(ioq, path);
    qio_sx_end(sx_outer, 0x00030000u);
    return result;
}

/* 0x800EA25C  Rename a path synchronously. */
static uint32_t qio_800ea25c_paths(gaddr ioq, gaddr from, gaddr to)
{
    if (ioq == 0)
        return 0x3001;
    if (qio_wait_gate() < 0)
        return qio_wait_status(ioq, qio_800e8fc8(ioq, from, to));
    U32(ioq + 0x14) = 0x3003;
    return 0x3003;
}

/* 0x800EA25C: the path taken decides which s-registers come back as words (qio_sx.h). */
uint32_t qio_800ea25c(gaddr ioq, gaddr from, gaddr to)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    const uint32_t sx_outer = qio_sx_begin();
    const uint32_t result = qio_800ea25c_paths(ioq, from, to);
    qio_sx_end(sx_outer, 0x00070000u);
    return result;
}

/* 0x800EA2E0  Cancel a request synchronously. */
uint32_t qio_800ea2e0(gaddr ioq)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    qio_sx_saves(0x00010000u);
    if (ioq == 0)
        return 0x3001;
    if (qio_wait_gate() < 0)
        return qio_wait_status(ioq, qio_800e9390(ioq));
    U32(ioq + 0x14) = 0x3003;
    return 0x3003;
}

/* 0x800EA344  Get status of an open file and wait for the result. */
uint32_t qio_800ea344(gaddr ioq, gaddr stat)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    qio_sx_saves(0x00030000u);
    if (ioq == 0)
        return 0x3001;
    if (qio_wait_gate() < 0)
        return qio_wait_status(ioq, qio_fstat(ioq, stat));
    U32(ioq + 0x14) = 0x3003;
    return 0x3003;
}

/* 0x800EA3B8  Get status of a path and wait for the result. */
static uint32_t qio_800ea3b8_paths(gaddr ioq, gaddr path, gaddr stat, uint32_t size, uint32_t arg5)
{
    uint32_t result;
    if (ioq == 0)
        return 0x3001;
    if (qio_wait_gate() < 0) {
        gdl_guest_regs r = { { ioq, path, stat, size } };
        r.stack[0] = arg5;
        r.stack_words = 1;
        qio_guest_call(0x800E884Cu, &r);
        result = qio_wait_status(ioq, r.v0);
        return result;
    }
    U32(ioq + 0x14) = 0x3003;
    return 0x3003;
}

/* 0x800EA3B8: the path taken decides which s-registers come back as words (qio_sx.h). */
uint32_t qio_800ea3b8(gaddr ioq, gaddr path, gaddr stat, uint32_t size, uint32_t arg5)
{
    GDL_SAVED_OWN(0x000F0000u); /* raw SW/LW: s0 s1 s2 s3 (saved_width_own.py) */
    const uint32_t sx_outer = qio_sx_begin();
    const uint32_t result = qio_800ea3b8_paths(ioq, path, stat, size, arg5);
    qio_sx_end(sx_outer, 0x000F0000u);
    return result;
}

/* 0x800EA454  Wait for an IOQ status, kicking the keep-alive when its byte count changes. */
uint32_t qio_800ea454(gaddr ioq, uint32_t result)
{
    uint32_t last_count = 0;
    while (result == 0) {
        result = U32(ioq + 0x14);
        if (last_count != U32(ioq + 0x18)) {
            gdl_hw_write8(0xA4207000u, 0);
            last_count = U32(ioq + 0x18);
        }
        if (result == 0)
            gdl_guest_idle(); /* the status word is written by the disk interrupt (see qio_wait_status) */
    }
    return result;
}

/* 0x800EA48C  Read a buffer synchronously, using the keep-alive wait loop. */
uint32_t qio_800ea48c(gaddr ioq, gaddr buf, uint32_t len)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    qio_sx_saves(0x00070000u);
    uint32_t result;
    if (ioq == 0)
        return 0x3001;
    if (qio_wait_gate() < 0) {
        result = qio_read(ioq, buf, len);
        return qio_800ea454(ioq, result);
    }
    U32(ioq + 0x14) = 0x3003;
    return 0x3003;
}

/* 0x800EA508  Read at a position and wait for the completion status. */
uint32_t qio_800ea508(gaddr ioq, uint32_t pos, gaddr buf, uint32_t len)
{
    GDL_SAVED_OWN(0x000F0000u); /* raw SW/LW: s0 s1 s2 s3 (saved_width_own.py) */
    qio_sx_saves(0x000F0000u);
    uint32_t result;
    if (ioq == 0)
        return 0x3001;
    if (qio_wait_gate() < 0) {
        result = qio_800e8948(ioq, pos, buf, len);
        return qio_800ea454(ioq, result);
    }
    U32(ioq + 0x14) = 0x3003;
    return 0x3003;
}

/* 0x800EA594  Write a buffer synchronously, using the keep-alive wait loop. */
uint32_t qio_800ea594(gaddr ioq, gaddr buf, uint32_t len)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    qio_sx_saves(0x00070000u);
    uint32_t result;
    if (ioq == 0)
        return 0x3001;
    if (qio_wait_gate() < 0) {
        result = qio_800e8bb4(ioq, buf, len);
        return qio_800ea454(ioq, result);
    }
    U32(ioq + 0x14) = 0x3003;
    return 0x3003;
}

/* 0x800EA610  Write at a position and wait for the completion status. */
uint32_t qio_800ea610(gaddr ioq, uint32_t pos, gaddr buf, uint32_t len)
{
    GDL_SAVED_OWN(0x000F0000u); /* raw SW/LW: s0 s1 s2 s3 (saved_width_own.py) */
    qio_sx_saves(0x000F0000u);
    uint32_t result;
    if (ioq == 0)
        return 0x3001;
    if (qio_wait_gate() < 0) {
        result = qio_writewpos(ioq, pos, buf, len);
        return qio_800ea454(ioq, result);
    }
    U32(ioq + 0x14) = 0x3003;
    return 0x3003;
}

/* 0x800EA69C  Seek and wait for the completion status. */
uint32_t qio_800ea69c(gaddr ioq, uint32_t off, uint32_t whence)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    qio_sx_saves(0x00070000u);
    if (ioq == 0)
        return 0x3001;
    if (qio_wait_gate() < 0)
        return qio_wait_status(ioq, qio_lseek(ioq, off, whence));
    U32(ioq + 0x14) = 0x3003;
    return 0x3003;
}

/* 0x800EA720  Run a path-name operation with an argument synchronously. */
static uint32_t qio_800ea720_paths(gaddr ioq, gaddr path, uint32_t arg)
{
    if (ioq == 0)
        return 0x3001;
    if (qio_wait_gate() < 0)
        return qio_wait_status(ioq, qio_800e94cc(ioq, path, arg));
    U32(ioq + 0x14) = 0x3003;
    return 0x3003;
}

/* 0x800EA720: the path taken decides which s-registers come back as words (qio_sx.h). */
uint32_t qio_800ea720(gaddr ioq, gaddr path, uint32_t arg)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    const uint32_t sx_outer = qio_sx_begin();
    const uint32_t result = qio_800ea720_paths(ioq, path, arg);
    qio_sx_end(sx_outer, 0x00070000u);
    return result;
}

/* 0x800EA7A4  Open a directory synchronously. */
static uint32_t qio_800ea7a4_paths(gaddr ioq, gaddr out, gaddr path)
{
    if (ioq == 0)
        return 0x3001;
    if (qio_wait_gate() < 0)
        return qio_wait_status(ioq, qio_800e96dc(ioq, out, path));
    U32(ioq + 0x14) = 0x3003;
    return 0x3003;
}

/* 0x800EA7A4: the path taken decides which s-registers come back as words (qio_sx.h). */
uint32_t qio_800ea7a4(gaddr ioq, gaddr out, gaddr path)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    const uint32_t sx_outer = qio_sx_begin();
    const uint32_t result = qio_800ea7a4_paths(ioq, out, path);
    qio_sx_end(sx_outer, 0x00070000u);
    return result;
}

/* 0x800EA828  Read a directory entry synchronously. */
uint32_t qio_800ea828(gaddr ioq, gaddr out, uint32_t arg)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    qio_sx_saves(0x00070000u);
    if (ioq == 0)
        return 0x3001;
    if (qio_wait_gate() < 0)
        return qio_wait_status(ioq, qio_800e97e0(ioq, out));
    U32(ioq + 0x14) = 0x3003;
    return 0x3003;
}

/* 0x800EA8AC  Run the directory operation that preserves the byte count. */
uint32_t qio_800ea8ac(gaddr ioq, gaddr arg)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    qio_sx_saves(0x00030000u);
    if (ioq == 0)
        return 0x3001;
    if (qio_wait_gate() < 0)
        return qio_wait_status(ioq, qio_800e9870(ioq, arg));
    U32(ioq + 0x14) = 0x3003;
    return 0x3003;
}

/* 0x800EA920  Run the third directory operation synchronously. */
uint32_t qio_800ea920(gaddr ioq, gaddr arg)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    qio_sx_saves(0x00030000u);
    if (ioq == 0)
        return 0x3001;
    if (qio_wait_gate() < 0)
        return qio_wait_status(ioq, qio_800e98fc(ioq, arg));
    U32(ioq + 0x14) = 0x3003;
    return 0x3003;
}

/* 0x800EA994  Run the no-driver status operation synchronously. */
uint32_t qio_800ea994(gaddr ioq, gaddr arg, uint32_t extra)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    qio_sx_saves(0x00070000u);
    if (ioq == 0)
        return 0x3001;
    if (qio_wait_gate() < 0)
        return qio_wait_status(ioq, qio_800e998c(ioq, arg));
    U32(ioq + 0x14) = 0x3003;
    return 0x3003;
}

/* 0x800EAA18  Run the second no-driver status operation synchronously. */
uint32_t qio_800eaa18(gaddr ioq, gaddr arg)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    qio_sx_saves(0x00030000u);
    if (ioq == 0)
        return 0x3001;
    if (qio_wait_gate() < 0)
        return qio_wait_status(ioq, qio_800e99b4(ioq, arg));
    U32(ioq + 0x14) = 0x3003;
    return 0x3003;
}

/* 0x800EAA8C  Run the default-device path-name operation synchronously. */
static uint32_t qio_800eaa8c_paths(gaddr ioq, gaddr path)
{
    if (ioq == 0)
        return 0x3001;
    if (qio_wait_gate() < 0)
        return qio_wait_status(ioq, qio_800e95f8(ioq, path));
    U32(ioq + 0x14) = 0x3003;
    return 0x3003;
}

/* 0x800EAA8C: the path taken decides which s-registers come back as words (qio_sx.h). */
uint32_t qio_800eaa8c(gaddr ioq, gaddr path)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    const uint32_t sx_outer = qio_sx_begin();
    const uint32_t result = qio_800eaa8c_paths(ioq, path);
    qio_sx_end(sx_outer, 0x00030000u);
    return result;
}

/* 0x800EAB00  Cancel an IOQ and wait for completion. */
uint32_t qio_800eab00(gaddr ioq)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    qio_sx_saves(0x00010000u);
    if (ioq == 0)
        return 0x3001;
    if (qio_wait_gate() < 0)
        return qio_wait_status(ioq, qio_800e9b98(ioq));
    U32(ioq + 0x14) = 0x3003;
    return 0x3003;
}

/* 0x800EAB64  Read at a position and wait for its keep-alive completion. */
uint32_t qio_800eab64(gaddr ioq, uint32_t pos, gaddr buf)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    qio_sx_saves(0x00070000u);
    uint32_t result;
    if (ioq == 0)
        return 0x3001;
    if (qio_wait_gate() < 0) {
        result = qio_800e9e04(ioq, pos, buf);
        return qio_800ea454(ioq, result);
    }
    U32(ioq + 0x14) = 0x3003;
    return 0x3003;
}

/* 0x800EABE0  Write at a position and wait for its keep-alive completion. */
uint32_t qio_800eabe0(gaddr ioq, uint32_t pos, gaddr buf)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    qio_sx_saves(0x00070000u);
    uint32_t result;
    if (ioq == 0)
        return 0x3001;
    if (qio_wait_gate() < 0) {
        result = qio_800e9ecc(ioq, pos, buf);
        return qio_800ea454(ioq, result);
    }
    U32(ioq + 0x14) = 0x3003;
    return 0x3003;
}

static void qio_set_errno(uint32_t error)
{
    gaddr p = qio_call4(0x80118C64u, 0, 0, 0, 0);
    U32(p) = error;
}

static uint32_t qio_strlen(gaddr s)
{
    return qio_call4(0x8011C110u, s, 0, 0, 0);
}

static gaddr qio_strchr(gaddr s, uint32_t ch)
{
    return qio_call4(0x8011BD6Cu, s, ch, 0, 0);
}

static gaddr qio_pool_alloc(uint32_t size)
{
    return qio_call4(0x800CE120u, U32(QIO_POOL_HANDLE), size, 0, 0);
}

static void qio_pool_free(gaddr p)
{
    qio_call4(0x800CE160u, U32(QIO_POOL_HANDLE), p, 0, 0);
}

/* 0x800EAC5C  Remove a path name, returning zero on success and storing QIO status as errno. */
static uint32_t qio_800eac5c_paths(gaddr path)
{
    uint32_t error;
    uint32_t result = 0xFFFFFFFFu;
    gaddr ioq;

    if (path == 0 || U8(path) == 0) {
        error = 0x3001;
    } else {
        ioq = qio_getioq();
        if (ioq == 0) {
            error = 0x3005;
        } else {
            error = qio_800ea174(ioq, path);
            qio_freeioq(ioq);
            if ((error & 0xFFu) == 0) {
                result = 0;
                error = 0;
            }
        }
    }
    qio_set_errno(error);
    return result;
}

/* 0x800EAC5C: the path taken decides which s-registers come back as words (qio_sx.h). */
uint32_t qio_800eac5c(gaddr path)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    const uint32_t sx_outer = qio_sx_begin();
    const uint32_t result = qio_800eac5c_paths(path);
    qio_sx_end(sx_outer, 0x00070000u);
    return result;
}

/* 0x800EACFC  Run the second no-argument path operation. */
static uint32_t qio_800eacfc_paths(gaddr path)
{
    uint32_t error;
    uint32_t result = 0xFFFFFFFFu;
    gaddr ioq;

    if (path == 0 || U8(path) == 0) {
        error = 0x3001;
    } else {
        ioq = qio_getioq();
        if (ioq == 0) {
            error = 0x3005;
        } else {
            error = qio_800ea1e8(ioq, path);
            qio_freeioq(ioq);
            if ((error & 0xFFu) == 0) {
                result = 0;
                error = 0;
            }
        }
    }
    qio_set_errno(error);
    return result;
}

/* 0x800EACFC: the path taken decides which s-registers come back as words (qio_sx.h). */
uint32_t qio_800eacfc(gaddr path)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    const uint32_t sx_outer = qio_sx_begin();
    const uint32_t result = qio_800eacfc_paths(path);
    qio_sx_end(sx_outer, 0x00070000u);
    return result;
}

/* 0x800EAD9C  Rename from one nonempty path to another. */
static uint32_t qio_800ead9c_paths(gaddr from, gaddr to)
{
    uint32_t error;
    uint32_t result = 0xFFFFFFFFu;
    gaddr ioq;

    if (from == 0 || U8(from) == 0 || to == 0 || U8(to) == 0) {
        error = 0x3001;
    } else {
        ioq = qio_getioq();
        if (ioq == 0) {
            error = 0x3005;
        } else {
            error = qio_800ea25c(ioq, from, to);
            qio_freeioq(ioq);
            if ((error & 0xFFu) == 0) {
                result = 0;
                error = 0;
            }
        }
    }
    qio_set_errno(error);
    return result;
}

/* 0x800EAD9C: the path taken decides which s-registers come back as words (qio_sx.h). */
uint32_t qio_800ead9c(gaddr from, gaddr to)
{
    GDL_SAVED_OWN(0x000F0000u); /* raw SW/LW: s0 s1 s2 s3 (saved_width_own.py) */
    const uint32_t sx_outer = qio_sx_begin();
    const uint32_t result = qio_800ead9c_paths(from, to);
    qio_sx_end(sx_outer, 0x000F0000u);
    return result;
}

/* 0x800EAE60  Open a path and return the descriptor written into the IOQ. */
static uint32_t qio_800eae60_paths(gaddr path, uint32_t mode)
{
    uint32_t error, result = 0xFFFFFFFFu;
    gaddr ioq;

    if (path == 0) {
        error = 0x3001;
    } else {
        ioq = qio_getioq();
        if (ioq == 0) {
            error = 0x3005;
        } else {
            error = qio_800e9f94(ioq, path, mode);
            result = U32(ioq + 0x0C);
            qio_freeioq(ioq);
            if ((error & 0xFFu) == 0)
                error = 0;
            else
                result = 0xFFFFFFFFu;
        }
    }
    qio_set_errno(error);
    return result;
}

/* 0x800EAE60: the path taken decides which s-registers come back as words (qio_sx.h). */
uint32_t qio_800eae60(gaddr path, uint32_t mode)
{
    GDL_SAVED_OWN(0x000F0000u); /* raw SW/LW: s0 s1 s2 s3 (saved_width_own.py) */
    const uint32_t sx_outer = qio_sx_begin();
    const uint32_t result = qio_800eae60_paths(path, mode);
    qio_sx_end(sx_outer, 0x000F0000u);
    return result;
}

/* 0x800EAF10  Close a descriptor, returning the QIO status through errno. */
static uint32_t qio_800eaf10_paths(uint32_t fd)
{
    uint32_t error, result = 0xFFFFFFFFu;
    gaddr ioq = qio_getioq();

    if (ioq == 0) {
        error = 0x3005;
    } else {
        U32(ioq + 0x0C) = fd;
        error = qio_800ea08c(ioq);
        qio_freeioq(ioq);
        if ((error & 0xFFu) == 0) {
            result = 0;
            error = 0;
        }
    }
    qio_set_errno(error);
    return result;
}

/* 0x800EAF10: the path taken decides which s-registers come back as words (qio_sx.h). */
uint32_t qio_800eaf10(uint32_t fd)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    const uint32_t sx_outer = qio_sx_begin();
    const uint32_t result = qio_800eaf10_paths(fd);
    qio_sx_end(sx_outer, 0x00070000u);
    return result;
}

/* 0x800EAF94  Seek a descriptor and return the IOQ byte-count/result field. */
uint32_t qio_800eaf94(uint32_t fd, uint32_t off, uint32_t whence)
{
    GDL_SAVED_OWN(0x001F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 (saved_width_own.py) */
    qio_sx_saves(0x001F0000u);
    uint32_t error, result = 0xFFFFFFFFu;
    gaddr ioq = qio_getioq();

    if (ioq == 0) {
        error = 0x3005;
    } else {
        U32(ioq + 0x0C) = fd;
        error = qio_800ea69c(ioq, off, whence);
        result = U32(ioq + 0x18);
        qio_freeioq(ioq);
        if ((error & 0xFFu) == 0)
            error = 0;
        else
            result = 0xFFFFFFFFu;
    }
    qio_set_errno(error);
    return result;
}

/* 0x800EB03C  Open a path, optionally creating missing parent directories. */
uint32_t qio_800eb03c(gaddr path, uint32_t flags)
{
    GDL_SAVED_OWN(0x40FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 fp (saved_width_own.py) */
    qio_sx_saves(0x40FF0000u);

    gaddr frame = gdl_guest_frame(0x78);
    gaddr stat = frame + 0x10;
    gaddr ioq = qio_getioq();
    uint32_t result = 0xFFFFFFFFu;
    uint32_t error;
    gaddr tmp = 0;
    gaddr part = 0;
    uint32_t len = 0;
    int32_t aborted = 0;

    if (ioq == 0) {
        error = 0x3005;
        qio_set_errno(error);
    } else if (path == 0) {
        qio_set_errno(0x3001);
        gdl_guest_frame_release();
        return result;
    } else {
        if ((flags & 0x10000u) != 0) {
            if (qio_800e86b4(path) == 0) {
                error = 0x3004;
                qio_set_errno(error);
                qio_freeioq(ioq);
                gdl_guest_frame_release();
                return result;
            }
            len = qio_strlen(path);
            tmp = qio_pool_alloc(len + 1);
            if (tmp == 0) {
                error = 0x3006;
                qio_set_errno(error);
                qio_freeioq(ioq);
                gdl_guest_frame_release();
                return result;
            }
            qio_call4(0x8011BE04u, tmp, path, 0, 0);
            {
                gaddr last = tmp + len - 1;
                gaddr slash = qio_strchr(tmp + 1, '/');
                if (slash != 0) {
                    part = slash + 1;
                    while (part != 0) {
                        if (last <= part || U8(last) != '/') {
                            if (part < last)
                                goto qio_make_parents;
                            break;
                        }
                        U8(last) = 0;
                        last--;
                    }
                }
                qio_set_errno(0x1803);
                qio_pool_free(tmp);
                tmp = 0;
                if (last != 0)
                    aborted = 1;
            }
            if (aborted) {
                qio_freeioq(ioq);
                gdl_guest_frame_release();
                return result;
            }
            flags &= ~0x10000u;
        }
        error = qio_800ea720(ioq, path, flags);
        qio_freeioq(ioq);
        if ((error & 0xFFu) == 0) {
            qio_set_errno(0);
            result = 0;
        } else {
            qio_set_errno(error);
        }
        gdl_guest_frame_release();
        return result;

qio_make_parents:
        for (;;) {
            gaddr parent_slash = qio_strchr(part, '/');
            if (parent_slash == 0)
                break;
            U8(parent_slash) = 0;
            if (qio_call4(0x8011BDE4u, part, 0x8014CF24u, 0, 0) == 0 ||
                qio_call4(0x8011BDE4u, part, 0x8014CF28u, 0, 0) == 0) {
                U8(parent_slash) = '/';
            } else {
                error = qio_800eb538(tmp, stat);

                if ((error & 0xFFu) == 0) {
                    if ((U32(stat + 4) & 0xF000u) != 0x4000u) {
                        qio_set_errno(0x1807);
                        qio_pool_free(tmp);
                        qio_freeioq(ioq);
                        gdl_guest_frame_release();
                        return result;
                    }
                    U8(parent_slash) = '/';
                } else {
                    gaddr ep = qio_call4(0x80118C64u, 0, 0, 0, 0);
                    if (U32(ep) != 0x1804u) {
                        qio_pool_free(tmp);
                        qio_freeioq(ioq);
                        gdl_guest_frame_release();
                        return result;
                    }
                    error = qio_800ea720(ioq, tmp, 0);
                    if ((error & 0xFFu) != 0) {
                        qio_set_errno(error);
                        qio_pool_free(tmp);
                        qio_freeioq(ioq);
                        gdl_guest_frame_release();
                        return result;
                    }
                    U8(parent_slash) = '/';
                }
            }
            part = parent_slash + 1;
        }
        qio_pool_free(tmp);
        tmp = 0;
        flags &= ~0x10000u;
        error = qio_800ea720(ioq, path, flags);
        qio_freeioq(ioq);
        if ((error & 0xFFu) == 0) {
            qio_set_errno(0);
            result = 0;
        } else {
            qio_set_errno(error);
        }
        gdl_guest_frame_release();
        return result;
    }
    if (tmp != 0)
        qio_pool_free(tmp);
    if (ioq != 0)
        qio_freeioq(ioq);
    gdl_guest_frame_release();
    return result;
}

/* 0x800EB328  Read through an allocated IOQ; return bytes read or -1. */
uint32_t qio_800eb328(uint32_t fd, gaddr buf, uint32_t len)
{
    GDL_SAVED_OWN(0x001F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 (saved_width_own.py) */
    qio_sx_saves(0x001F0000u);
    uint32_t error;
    uint32_t result = 0xFFFFFFFFu;
    gaddr ioq = qio_getioq();

    if (ioq == 0) {
        error = 0x3005;
    } else {
        U32(ioq + 0x0C) = fd;
        error = qio_800ea48c(ioq, buf, len);
        result = U32(ioq + 0x18);
        qio_freeioq(ioq);
        if ((error & 0xFFu) == 0) {
            error = 0;
        } else if (error == 0x300Cu) {
            result = 0;
            error = 0;
        }
    }
    qio_set_errno(error);
    return result;
}

/* 0x800EB3DC  Write through an allocated IOQ; return bytes written or -1. */
uint32_t qio_800eb3dc(uint32_t fd, gaddr buf, uint32_t len)
{
    GDL_SAVED_OWN(0x001F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 (saved_width_own.py) */
    qio_sx_saves(0x001F0000u);
    uint32_t error;
    uint32_t result = 0xFFFFFFFFu;
    gaddr ioq = qio_getioq();

    if (ioq == 0) {
        error = 0x3005;
    } else {
        U32(ioq + 0x0C) = fd;
        error = qio_800ea594(ioq, buf, len);
        result = U32(ioq + 0x18);
        qio_freeioq(ioq);
        if ((error & 0xFFu) == 0) {
            error = 0;
        } else if (error == 0x300Cu) {
            result = 0;
            error = 0;
        }
    }
    qio_set_errno(error);
    return result;
}

/* 0x800EB490  Issue an ioctl through an allocated IOQ. */
uint32_t qio_800eb490(uint32_t fd, uint32_t request, uint32_t arg)
{
    GDL_SAVED_OWN(0x001F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 (saved_width_own.py) */
    qio_sx_saves(0x001F0000u);
    uint32_t error;
    uint32_t result = 0xFFFFFFFFu;
    gaddr ioq = qio_getioq();

    if (ioq == 0) {
        error = 0x3005;
    } else {
        U32(ioq + 0x0C) = fd;
        error = qio_800ea0f0(ioq, request, arg);
        result = U32(ioq + 0x18);
        qio_freeioq(ioq);
        if ((error & 0xFFu) == 0)
            error = 0;
        else
            result = 0xFFFFFFFFu;
    }
    qio_set_errno(error);
    return result;
}

/* 0x800EB538  Get path status by opening then statting the file. */
static uint32_t qio_800eb538_paths(gaddr path, gaddr stat)
{
    uint32_t error;
    uint32_t result = 0xFFFFFFFFu;
    gaddr ioq;

    if (path == 0 || stat == 0) {
        error = 0x3001;
    } else {
        qio_call4(0x800CD8D0u, stat, 0, 0x3C, 0);
        ioq = qio_getioq();
        if (ioq == 0) {
            error = 0x3005;
        } else {
            error = qio_800e9f94(ioq, path, 0);
            if ((error & 0xFFu) == 0) {
                error = qio_800ea344(ioq, stat);
                qio_800ea08c(ioq);
            }
            qio_freeioq(ioq);
            if ((error & 0xFFu) == 0) {
                error = 0;
                result = 0;
            }
        }
    }
    qio_set_errno(error);
    return result;
}

/* 0x800EB538: the path taken decides which s-registers come back as words (qio_sx.h). */
uint32_t qio_800eb538(gaddr path, gaddr stat)
{
    GDL_SAVED_OWN(0x000F0000u); /* raw SW/LW: s0 s1 s2 s3 (saved_width_own.py) */
    const uint32_t sx_outer = qio_sx_begin();
    const uint32_t result = qio_800eb538_paths(path, stat);
    qio_sx_end(sx_outer, 0x000F0000u);
    return result;
}

/* 0x800EB610  Get status of an open descriptor. */
static uint32_t qio_800eb610_paths(uint32_t fd, gaddr stat)
{
    uint32_t error;
    uint32_t result = 0xFFFFFFFFu;
    gaddr ioq;

    if (stat == 0) {
        error = 0x3001;
    } else {
        qio_call4(0x800CD8D0u, stat, 0, 0x3C, 0);
        ioq = qio_getioq();
        if (ioq == 0) {
            error = 0x3005;
        } else {
            U32(ioq + 0x0C) = fd;
            error = qio_800ea344(ioq, stat);
            qio_freeioq(ioq);
            if ((error & 0xFFu) == 0) {
                error = 0;
                result = 0;
            }
        }
    }
    qio_set_errno(error);
    return result;
}

/* 0x800EB610: the path taken decides which s-registers come back as words (qio_sx.h). */
uint32_t qio_800eb610(uint32_t fd, gaddr stat)
{
    GDL_SAVED_OWN(0x000F0000u); /* raw SW/LW: s0 s1 s2 s3 (saved_width_own.py) */
    const uint32_t sx_outer = qio_sx_begin();
    const uint32_t result = qio_800eb610_paths(fd, stat);
    qio_sx_end(sx_outer, 0x000F0000u);
    return result;
}

/* 0x800EB6C4  Get status of a path with the device-provided request argument. */
uint32_t qio_800eb6c4(gaddr path, gaddr stat, uint32_t arg)
{
    GDL_SAVED_OWN(0x003F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 (saved_width_own.py) */
    qio_sx_saves(0x003F0000u);
    uint32_t error;
    uint32_t result = 0xFFFFFFFFu;
    gaddr ioq;

    if (path == 0 || stat == 0) {
        error = 0x3001;
    } else {
        ioq = qio_getioq();
        if (ioq == 0) {
            error = 0x3005;
        } else {
            error = qio_800ea3b8(ioq, path, stat, arg, 0);
            qio_freeioq(ioq);
            if ((error & 0xFFu) == 0) {
                error = 0;
                result = 0;
            }
        }
    }
    qio_set_errno(error);
    return result;
}

/* 0x800EB790  Build a device-root path for a descriptor and stat that path. */
uint32_t qio_800eb790(uint32_t fd, gaddr stat, uint32_t size, uint32_t arg)
{
    GDL_SAVED_OWN(0x007F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 (saved_width_own.py) */
    qio_sx_saves(0x007F0000u);
    gaddr frame = gdl_guest_frame(0x58);
    gaddr path = frame + 0x18;
    uint32_t error = 0x300B;
    uint32_t result = 0xFFFFFFFFu;
    gaddr file = qio_call4(FN_QIO_FD2FILE, fd, 0, 0, 0);

    if (file != 0) {
        gaddr dev = U32(file + 0x18);
        gaddr name = U32(dev); /* original dereferences device->name before testing name */
        error = 0x3004;
        if (name != 0) {
            uint32_t len = qio_strlen(name);
            if (len < 0x1Fu || (path = qio_pool_alloc(len + 2)) != 0) {
                U8(path) = '/';
                qio_call4(0x8011BE04u, path + 1, name, 0, 0);
                gaddr ioq = qio_getioq();
                if (ioq == 0) {
                    error = 0x3005;
                } else {
                    error = qio_800ea3b8(ioq, path, stat, size, arg);
                    if (path != frame + 0x18)
                        qio_pool_free(path);
                    qio_freeioq(ioq);
                    if ((error & 0xFFu) == 0) {
                        error = 0;
                        result = 0;
                    }
                }
            } else {
                error = 0x3006;
            }
        }
    }
    qio_set_errno(error);
    gdl_guest_frame_release();
    return result;
}

