/* QIO request entry points (module qio, second part): every routine checks its IOQ (null -> 0x3001, busy -> 0x3007), clears
 * the byte count, finds the QioFile of the IOQ's descriptor and its device, and hands the request to the device's operations
 * table (offset in the comment of each).  A missing operation completes the request with 0x3004 (not supported), a missing
 * descriptor with 0x300B, a wrong mode with 0x300D (not open for reading) / 0x300E (for writing), bad arguments with 0x3001.
 * Errors are stored in IOQ+0x14 and returned; a request that reached the driver returns the driver's result. */
#include "fsys/qio.h"
#include "fsys/qio_sx.h"
#include "os/gdl_os.h"

#define U32(a) GVAR(uint32_t, (a))
#define U8(a) GVAR(uint8_t, (a))
#define QIO_FD2FILE(fd) qio_call4(FN_QIO_FD2FILE, (fd), 0, 0, 0)
#define QIO_FILE2FD(f) qio_call4(FN_QIO_FILE2FD, (f), 0, 0, 0)
#define QIO_DEFAULT_DEV 0x8014CF20u   /* the default device name */
#define OP(ops, off) U32((ops) + (off))

/* 0x800E8798  Status of an open file (operations table +0x34); the 0x3C byte stat block is cleared first.
 * The device is needed: without a descriptor / device 0x300B, without the operation 0x3004. */
uint32_t qio_fstat(gaddr ioq, gaddr st)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    qio_sx_saves(0x00030000u);
    uint32_t status = 0x3001;
    gaddr file, dev;

    if (ioq != 0) {
        status = 0x3007;
        if (U32(ioq + 0x34) == 0) {
            U32(ioq + 0x18) = 0;
            if (st == 0) {
                status = 0x3001;
            } else {
                qio_call4(0x800CD8D0u, st, 0, 0x3C, 0);
                file = QIO_FD2FILE(U32(ioq + 0xC));
                if (file == 0) {
                    status = 0x300B;
                } else {
                    dev = U32(file + 0x18);
                    status = 0x300B;
                    if (dev != 0) {
                        status = 0x3004;
                        if (OP(U32(dev + 8), 0x34) != 0) {
                            U32(ioq + 0x14) = 0;
                            return qio_call4(OP(U32(dev + 8), 0x34), ioq, st, 0, 0);
                        }
                    }
                }
            }
        }
        U32(ioq + 0x14) = status;
    }
    return status;
}

/* 0x800E884C  Status of a path (operations table +0x30): the device of the path (private = IOQ+0x28), a buffer of at least 0xA4 bytes
 * which is cleared; the driver gets the original's fifth argument as well. */
static uint32_t qio_800e884c_paths(gaddr ioq, gaddr path, gaddr buf, uint32_t size, uint32_t arg5)
{
    uint32_t status = 0x3001;
    gaddr dev;

    if (ioq != 0) {
        status = 0x3007;
        if (U32(ioq + 0x34) == 0) {
            U32(ioq + 0x18) = 0;
            if (size < 0xA4 || buf == 0 || path == 0) {
                status = 0x3001;
                U32(ioq + 0x14) = 0x3001;
            } else {
                qio_call4(0x800CD8D0u, buf, 0, size, 0);
                dev = qio_800e86b4(path);
                if (dev == 0 || U32(dev + 8) == 0 || OP(U32(dev + 8), 0x30) == 0) {
                    status = 0x3004;
                    U32(ioq + 0x14) = 0x3004;
                } else {
                    gdl_guest_regs r = { { ioq, path, buf, size } };
                    U32(ioq + 0x28) = dev;
                    U32(ioq + 0x14) = 0;
                    r.stack[0] = arg5;
                    r.stack_words = 1;
                    qio_guest_call(OP(U32(dev + 8), 0x30), &r);
                    return r.v0;
                }
            }
        } else {
            U32(ioq + 0x14) = 0x3007;
        }
    }
    return status;
}

/* 0x800E884C: the path taken decides which s-registers come back as words (qio_sx.h). */
uint32_t qio_800e884c(gaddr ioq, gaddr path, gaddr buf, uint32_t size, uint32_t arg5)
{
    GDL_SAVED_OWN(0x000F0000u); /* raw SW/LW: s0 s1 s2 s3 (saved_width_own.py) */
    const uint32_t sx_outer = qio_sx_begin();
    const uint32_t result = qio_800e884c_paths(ioq, path, buf, size, arg5);
    qio_sx_end(sx_outer, 0x000F0000u);
    return result;
}

/* 0x800E8948  Read at a position (operations table +0x40): the file must be open for reading, the buffer pointer p3 not null. */
uint32_t qio_800e8948(gaddr ioq, uint32_t p2, uint32_t p3, uint32_t p4)
{
    GDL_SAVED_OWN(0x000F0000u); /* raw SW/LW: s0 s1 s2 s3 (saved_width_own.py) */
    qio_sx_saves(0x000F0000u);
    uint32_t status = 0x3001;
    gaddr file;

    if (ioq != 0) {
        status = 0x3007;
        if (U32(ioq + 0x34) == 0) {
            U32(ioq + 0x18) = 0;
            status = 0x3001;
            if (p3 != 0) {
                file = QIO_FD2FILE(U32(ioq + 0xC));
                if (file == 0) {
                    status = 0x300B;
                } else if (U32(file + 0x18) == 0) {
                    status = 0x300B;
                } else {
                    status = 0x300D;
                    if ((U32(file) & 1) != 0) {
                        gaddr ops = U32(U32(file + 0x18) + 8);
                        if (OP(ops, 0x40) != 0) {
                            U32(ioq + 0x14) = 0;
                            return qio_call4(OP(ops, 0x40), ioq, p2, p3, p4);
                        }
                        status = 0x3004;
                    }
                }
            }
        }
        U32(ioq + 0x14) = status;
    }
    return status;
}

/* 0x800E8A1C  qio_read: read p3 bytes into the buffer p2 (operations table +0x04); the file must be open for reading. */
uint32_t qio_read(gaddr ioq, gaddr buf, uint32_t len)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    qio_sx_saves(0x00070000u);
    uint32_t status = 0x3001;
    gaddr file;

    if (ioq != 0) {
        status = 0x3007;
        if (U32(ioq + 0x34) == 0) {
            U32(ioq + 0x18) = 0;
            status = 0x3001;
            if (buf != 0) {
                file = QIO_FD2FILE(U32(ioq + 0xC));
                if (file == 0) {
                    status = 0x300B;
                } else if (U32(file + 0x18) == 0) {
                    status = 0x300B;
                } else {
                    status = 0x300D;
                    if ((U32(file) & 1) != 0) {
                        gaddr ops = U32(U32(file + 0x18) + 8);
                        if (OP(ops, 4) != 0) {
                            U32(ioq + 0x14) = 0;
                            return qio_call4(OP(ops, 4), ioq, buf, len, 0);
                        }
                        status = 0x3004;
                    }
                }
            }
        }
        U32(ioq + 0x14) = status;
    }
    return status;
}

/* 0x800E8AE0  qio_writewpos: write at a position (operations table +0x44); the file must be open for writing; p3 not null. */
uint32_t qio_writewpos(gaddr ioq, uint32_t p2, uint32_t p3, uint32_t p4)
{
    GDL_SAVED_OWN(0x000F0000u); /* raw SW/LW: s0 s1 s2 s3 (saved_width_own.py) */
    qio_sx_saves(0x000F0000u);
    uint32_t status = 0x3001;
    gaddr file;

    if (ioq != 0) {
        status = 0x3007;
        if (U32(ioq + 0x34) == 0) {
            U32(ioq + 0x18) = 0;
            status = 0x3001;
            if (p3 != 0) {
                file = QIO_FD2FILE(U32(ioq + 0xC));
                if (file == 0) {
                    status = 0x300B;
                } else if (U32(file + 0x18) == 0) {
                    status = 0x300B;
                } else {
                    status = 0x300E;
                    if ((U32(file) & 2) != 0) {
                        gaddr ops = U32(U32(file + 0x18) + 8);
                        if (OP(ops, 0x44) != 0) {
                            U32(ioq + 0x14) = 0;
                            return qio_call4(OP(ops, 0x44), ioq, p2, p3, p4);
                        }
                        status = 0x3004;
                    }
                }
            }
        }
        U32(ioq + 0x14) = status;
    }
    return status;
}

/* 0x800E8BB4  Write p3 bytes from the buffer p2 (operations table +0x08); the file must be open for writing. */
uint32_t qio_800e8bb4(gaddr ioq, gaddr buf, uint32_t len)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    qio_sx_saves(0x00070000u);
    uint32_t status = 0x3001;
    gaddr file;

    if (ioq != 0) {
        status = 0x3007;
        if (U32(ioq + 0x34) == 0) {
            U32(ioq + 0x18) = 0;
            status = 0x3001;
            if (buf != 0) {
                file = QIO_FD2FILE(U32(ioq + 0xC));
                if (file == 0) {
                    status = 0x300B;
                } else if (U32(file + 0x18) == 0) {
                    status = 0x300B;
                } else {
                    status = 0x300E;
                    if ((U32(file) & 2) != 0) {
                        gaddr ops = U32(U32(file + 0x18) + 8);
                        if (OP(ops, 8) != 0) {
                            U32(ioq + 0x14) = 0;
                            return qio_call4(OP(ops, 8), ioq, buf, len, 0);
                        }
                        status = 0x3004;
                    }
                }
            }
        }
        U32(ioq + 0x14) = status;
    }
    return status;
}

/* The device of a path and the offset of the rest of the path in it: the device named by the path, else the default device (the
 * whole path is the rest).  Returns 0 when there is none (the caller completes with 0x3008). */
static gaddr qio_path_device(gaddr path, int32_t *rest)
{
    gaddr dev = qio_800e86b4(path);
    int32_t is_default = 0;

    if (dev == 0) {
        dev = qio_800e86b4(QIO_DEFAULT_DEV);
        is_default = 1;
        if (dev == 0)
            return 0;
    }
    *rest = is_default ? 0 : (int32_t)U32(dev + 4) + 1;
    return dev;
}

/* 0x800E8C78  qio_open: open `path` with `mode` (stored + 1 in the QioFile; operations table +0x10).  The IOQ gets the new
 * descriptor in +0x0C (-1 until then). */
uint32_t qio_open(gaddr ioq, gaddr path, uint32_t mode)
{
    GDL_SAVED_OWN(0x003F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 (saved_width_own.py) */
    qio_sx_saves(0x003F0000u);
    uint32_t status;
    gaddr dev, ops, file;
    int32_t rest;

    if (ioq == 0)
        return 0x3001;
    status = 0x3007;
    if (U32(ioq + 0x34) == 0) {
        U32(ioq + 0xC) = 0xFFFFFFFFu;
        U32(ioq + 0x18) = 0;
        status = 0x3001;
        if (path != 0) {
            dev = qio_path_device(path, &rest);
            if (dev == 0) {
                status = 0x3008;
            } else {
                ops = U32(dev + 8);
                if (ops == 0 || OP(ops, 0x10) == 0) {
                    status = 0x3004;
                } else {
                    file = qio_getfile();
                    if (file != 0) {
                        U32(file + 0x1C) = 0;
                        U32(file + 0x18) = dev;
                        U32(file) = mode + 1;
                        U32(ioq + 0xC) = QIO_FILE2FD(file);
                        U32(ioq + 0x14) = 0;
                        return qio_call4(OP(ops, 0x10), ioq, path + (uint32_t)rest, 0, 0);
                    }
                    status = 0x3009;
                }
            }
        }
    }
    U32(ioq + 0x14) = status;
    return status;
}

/* 0x800E8DA0  Name operation on a path (operations table +0x18): a QioFile is taken and attached to the device (no mode). */
static uint32_t qio_800e8da0_paths(gaddr ioq, gaddr path)
{
    uint32_t status;
    gaddr dev, ops, file;
    int32_t rest;

    if (ioq == 0)
        return 0x3001;
    status = 0x3007;
    if (U32(ioq + 0x34) == 0) {
        U32(ioq + 0xC) = 0xFFFFFFFFu;
        U32(ioq + 0x18) = 0;
        status = 0x3001;
        if (path != 0) {
            dev = qio_path_device(path, &rest);
            if (dev == 0) {
                status = 0x3008;
            } else {
                ops = U32(dev + 8);
                if (ops == 0 || OP(ops, 0x18) == 0) {
                    status = 0x3004;
                } else {
                    file = qio_getfile();
                    if (file != 0) {
                        U32(file + 0x1C) = 0;
                        U32(file + 0x18) = dev;
                        U32(ioq + 0xC) = QIO_FILE2FD(file);
                        U32(ioq + 0x14) = 0;
                        return qio_call4(OP(ops, 0x18), ioq, path + (uint32_t)rest, 0, 0);
                    }
                    status = 0x3009;
                }
            }
        }
    }
    U32(ioq + 0x14) = status;
    return status;
}

/* 0x800E8DA0: the path taken decides which s-registers come back as words (qio_sx.h). */
uint32_t qio_800e8da0(gaddr ioq, gaddr path)
{
    GDL_SAVED_OWN(0x001F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 (saved_width_own.py) */
    const uint32_t sx_outer = qio_sx_begin();
    const uint32_t result = qio_800e8da0_paths(ioq, path);
    qio_sx_end(sx_outer, 0x001F0000u);
    return result;
}

/* 0x800E8EB4  The same with operations table +0x24. */
static uint32_t qio_800e8eb4_paths(gaddr ioq, gaddr path)
{
    uint32_t status;
    gaddr dev, ops, file;
    int32_t rest;

    if (ioq == 0)
        return 0x3001;
    status = 0x3007;
    if (U32(ioq + 0x34) == 0) {
        U32(ioq + 0xC) = 0xFFFFFFFFu;
        U32(ioq + 0x18) = 0;
        status = 0x3001;
        if (path != 0) {
            dev = qio_path_device(path, &rest);
            if (dev == 0) {
                status = 0x3008;
            } else {
                ops = U32(dev + 8);
                if (ops == 0 || OP(ops, 0x24) == 0) {
                    status = 0x3004;
                } else {
                    file = qio_getfile();
                    if (file != 0) {
                        U32(file + 0x1C) = 0;
                        U32(file + 0x18) = dev;
                        U32(ioq + 0xC) = QIO_FILE2FD(file);
                        U32(ioq + 0x14) = 0;
                        return qio_call4(OP(ops, 0x24), ioq, path + (uint32_t)rest, 0, 0);
                    }
                    status = 0x3009;
                }
            }
        }
    }
    U32(ioq + 0x14) = status;
    return status;
}

/* 0x800E8EB4: the path taken decides which s-registers come back as words (qio_sx.h). */
uint32_t qio_800e8eb4(gaddr ioq, gaddr path)
{
    GDL_SAVED_OWN(0x001F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 (saved_width_own.py) */
    const uint32_t sx_outer = qio_sx_begin();
    const uint32_t result = qio_800e8eb4_paths(ioq, path);
    qio_sx_end(sx_outer, 0x001F0000u);
    return result;
}

/* 0x800E8FC8  Rename-like operation (operations table +0x28) on two paths that must lie on the same device: the driver gets
 * both rests (after the device name and the '/'). */
static uint32_t qio_800e8fc8_paths(gaddr ioq, gaddr from, gaddr to)
{
    uint32_t status = 0x3001;
    gaddr dev_a, dev_b, ops, file;

    if (ioq != 0) {
        status = 0x3007;
        if (U32(ioq + 0x34) == 0) {
            U32(ioq + 0xC) = 0xFFFFFFFFu;
            U32(ioq + 0x18) = 0;
            status = 0x3001;
            if (from != 0 && (status = 0x3001, U8(from) != 0) && to != 0 && (status = 0x3001, U8(to) != 0)) {
                dev_a = qio_800e86b4(from);
                status = 0x3008;
                if (dev_a != 0) {
                    dev_b = qio_800e86b4(to);
                    if (dev_b == 0) {
                        status = 0x3008;
                    } else {
                        status = 0x300F;
                        if (dev_a == dev_b) {
                            ops = U32(dev_a + 8);
                            status = 0x3004;
                            if (ops != 0 && (status = 0x3004, OP(ops, 0x28) != 0)) {
                                file = qio_getfile();
                                if (file != 0) {
                                    uint32_t len = U32(dev_a + 4);
                                    U32(file + 0x1C) = 0;
                                    U32(file + 0x18) = dev_a;
                                    U32(ioq + 0xC) = QIO_FILE2FD(file);
                                    U32(ioq + 0x14) = 0;
                                    return qio_call4(OP(ops, 0x28), ioq, from + len + 1, to + len + 1, 0);
                                }
                                status = 0x3009;
                            }
                        }
                    }
                }
            }
        }
        U32(ioq + 0x14) = status;
    }
    return status;
}

/* 0x800E8FC8: the path taken decides which s-registers come back as words (qio_sx.h). */
uint32_t qio_800e8fc8(gaddr ioq, gaddr from, gaddr to)
{
    GDL_SAVED_OWN(0x001F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 (saved_width_own.py) */
    const uint32_t sx_outer = qio_sx_begin();
    const uint32_t result = qio_800e8fc8_paths(ioq, from, to);
    qio_sx_end(sx_outer, 0x001F0000u);
    return result;
}

/* 0x800E90F8  Open with a record (operations table +0x10): rec[0] is the path, rec[1] the mode; the record is kept in the QioFile
 * (+0x1C). */
uint32_t qio_800e90f8(gaddr ioq, gaddr rec)
{
    GDL_SAVED_OWN(0x003F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 (saved_width_own.py) */
    qio_sx_saves(0x003F0000u);
    uint32_t status;
    gaddr dev, ops, file, path;
    int32_t rest;

    if (ioq == 0)
        return 0x3001;
    status = 0x3007;
    if (U32(ioq + 0x34) == 0) {
        U32(ioq + 0xC) = 0xFFFFFFFFu;
        U32(ioq + 0x18) = 0;
        status = 0x3001;
        if (rec != 0 && (path = U32(rec)) != 0) {
            dev = qio_path_device(path, &rest);
            if (dev == 0) {
                status = 0x3008;
            } else {
                ops = U32(dev + 8);
                if (ops == 0 || OP(ops, 0x10) == 0) {
                    status = 0x3004;
                } else {
                    file = qio_getfile();
                    status = 0x3009;
                    if (file != 0) {
                        U32(file + 0x1C) = rec;
                        U32(file + 0x18) = dev;
                        U32(file) = U32(rec + 4) + 1;
                        U32(ioq + 0xC) = QIO_FILE2FD(file);
                        U32(ioq + 0x14) = 0;
                        return qio_call4(OP(ops, 0x10), ioq, path + (uint32_t)rest, 0, 0);
                    }
                }
            }
        }
    }
    U32(ioq + 0x14) = status;
    return status;
}

/* 0x800E922C  Control operation on an open file (operations table +0x0C). */
uint32_t qio_800e922c(gaddr ioq, uint32_t p2, uint32_t p3)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    qio_sx_saves(0x00070000u);
    uint32_t status = 0x3001;
    gaddr file;

    if (ioq != 0) {
        status = 0x3007;
        if (U32(ioq + 0x34) == 0) {
            U32(ioq + 0x18) = 0;
            file = QIO_FD2FILE(U32(ioq + 0xC));
            if (file == 0) {
                status = 0x300B;
            } else if (U32(file + 0x18) == 0) {
                status = 0x300B;
            } else {
                gaddr ops = U32(U32(file + 0x18) + 8);
                U32(ioq + 0x14) = 0;
                if (OP(ops, 0xC) != 0)
                    return qio_call4(OP(ops, 0xC), ioq, p2, p3, 0);
                status = 0x3004;
            }
        }
        U32(ioq + 0x14) = status;
    }
    return status;
}

/* 0x800E92D4  qio_close: close the file of the IOQ (operations table +0x14).  A device without a close operation is closed here:
 * the QioFile loses its device, the descriptor is released and the request completes with 0x3100 (through qio_complete). */
static uint32_t qio_close_paths(gaddr ioq)
{
    uint32_t status = 0x3001;
    gaddr file;

    if (ioq != 0) {
        status = 0x3007;
        if (U32(ioq + 0x34) == 0) {
            U32(ioq + 0x18) = 0;
            file = QIO_FD2FILE(U32(ioq + 0xC));
            if (file == 0 || U32(file + 0x18) == 0) {
                status = 0x300B;
                U32(ioq + 0x14) = 0x300B;
            } else {
                gaddr ops = U32(U32(file + 0x18) + 8);
                U32(ioq + 0x14) = 0;
                if (OP(ops, 0x14) == 0) {
                    U32(file + 0x18) = 0;
                    U32(ioq + 0xC) = 0xFFFFFFFFu;
                    qio_freefile(file);
                    U32(ioq + 0x14) = 0x3100;
                    qio_call4(FN_QIO_COMPLETE, ioq, 0, 0, 0);
                    status = 0;
                } else {
                    status = qio_call4(OP(ops, 0x14), ioq, 0, 0, 0);
                }
            }
        } else {
            U32(ioq + 0x14) = 0x3007;
        }
    }
    return status;
}

/* 0x800E92D4: the path taken decides which s-registers come back as words (qio_sx.h). */
uint32_t qio_close(gaddr ioq)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    const uint32_t sx_outer = qio_sx_begin();
    const uint32_t result = qio_close_paths(ioq);
    qio_sx_end(sx_outer, 0x00010000u);
    return result;
}

/* 0x800E9390  Cancel (operations table +0x3C) on the device of the IOQ's file. */
uint32_t qio_800e9390(gaddr ioq)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    qio_sx_saves(0x00010000u);
    uint32_t status = 0x3001;
    gaddr file;

    if (ioq != 0) {
        status = 0x3007;
        if (U32(ioq + 0x34) == 0) {
            U32(ioq + 0x18) = 0;
            file = QIO_FD2FILE(U32(ioq + 0xC));
            if (file == 0) {
                status = 0x300B;
            } else if (U32(file + 0x18) == 0) {
                status = 0x300B;
            } else {
                gaddr ops = U32(U32(file + 0x18) + 8);
                U32(ioq + 0x14) = 0;
                if (OP(ops, 0x3C) != 0)
                    return qio_call4(OP(ops, 0x3C), ioq, 0, 0, 0);
                status = 0x3004;
            }
        }
        U32(ioq + 0x14) = status;
    }
    return status;
}

/* 0x800E9418  qio_lseek: the device's lseek (operations table +0x00). */
uint32_t qio_lseek(gaddr ioq, uint32_t p2, uint32_t p3)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    qio_sx_saves(0x00070000u);
    uint32_t status = 0x3001;
    gaddr file;

    if (ioq != 0) {
        status = 0x3007;
        if (U32(ioq + 0x34) == 0) {
            U32(ioq + 0x18) = 0;
            file = QIO_FD2FILE(U32(ioq + 0xC));
            if (file == 0 || U32(file + 0x18) == 0) {
                status = 0x300B;
                U32(ioq + 0x14) = 0x300B;
            } else {
                gaddr ops = U32(U32(file + 0x18) + 8);
                U32(ioq + 0x14) = 0;
                if (U32(ops) == 0)
                    status = 0x3004;
                else
                    status = qio_call4(U32(ops), ioq, p2, p3, 0);
            }
        } else {
            U32(ioq + 0x14) = 0x3007;
        }
    }
    return status;
}

/* 0x800E94CC  Name operation with an argument (operations table +0x20): the path must not be empty; the driver gets the rest of the
 * path and p3. */
uint32_t qio_800e94cc(gaddr ioq, gaddr path, uint32_t p3)
{
    GDL_SAVED_OWN(0x003F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 (saved_width_own.py) */
    qio_sx_saves(0x003F0000u);
    uint32_t status;
    gaddr dev, ops, file;
    int32_t rest;

    if (ioq == 0)
        return 0x3001;
    status = 0x3007;
    if (U32(ioq + 0x34) == 0) {
        U32(ioq + 0xC) = 0xFFFFFFFFu;
        U32(ioq + 0x18) = 0;
        status = 0x3001;
        if (path != 0 && (status = 0x3001, U8(path) != 0)) {
            dev = qio_path_device(path, &rest);
            if (dev == 0) {
                status = 0x3008;
            } else {
                ops = U32(dev + 8);
                if (ops == 0 || OP(ops, 0x20) == 0) {
                    status = 0x3004;
                } else {
                    file = qio_getfile();
                    if (file != 0) {
                        U32(file + 0x18) = dev;
                        U32(ioq + 0xC) = QIO_FILE2FD(file);
                        U32(ioq + 0x14) = 0;
                        return qio_call4(OP(ops, 0x20), ioq, path + (uint32_t)rest, p3, 0);
                    }
                    status = 0x3009;
                }
            }
        }
    }
    U32(ioq + 0x14) = status;
    return status;
}

/* 0x800E95F8  Name operation without an argument (operations table +0x1C): the device of the path or the default device; the
 * driver gets the IOQ only. */
static uint32_t qio_800e95f8_paths(gaddr ioq, gaddr path)
{
    uint32_t status;
    gaddr dev, ops, file;

    if (ioq == 0)
        return 0x3001;
    status = 0x3007;
    if (U32(ioq + 0x34) == 0) {
        U32(ioq + 0xC) = 0xFFFFFFFFu;
        U32(ioq + 0x18) = 0;
        status = 0x3001;
        if (path != 0 && (status = 0x3001, U8(path) != 0)) {
            dev = qio_800e86b4(path);
            if (dev == 0) {
                dev = qio_800e86b4(QIO_DEFAULT_DEV);
                status = 0x3008;
                if (dev == 0)
                    goto fail;
            }
            ops = U32(dev + 8);
            status = 0x3004;
            if (ops != 0 && (status = 0x3004, OP(ops, 0x1C) != 0)) {
                file = qio_getfile();
                if (file != 0) {
                    U32(file + 0x18) = dev;
                    U32(ioq + 0xC) = QIO_FILE2FD(file);
                    U32(ioq + 0x14) = 0;
                    return qio_call4(OP(ops, 0x1C), ioq, 0, 0, 0);
                }
                status = 0x3009;
            }
        }
    }
fail:
    U32(ioq + 0x14) = status;
    return status;
}

/* 0x800E95F8: the path taken decides which s-registers come back as words (qio_sx.h). */
uint32_t qio_800e95f8(gaddr ioq, gaddr path)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    const uint32_t sx_outer = qio_sx_begin();
    const uint32_t result = qio_800e95f8_paths(ioq, path);
    qio_sx_end(sx_outer, 0x00070000u);
    return result;
}

/* 0x800E96DC  Open a directory (operations table +0x48): p2 (a result word, cleared) and the path; the device is kept in IOQ+0x28. */
static uint32_t qio_800e96dc_paths(gaddr ioq, gaddr out, gaddr path)
{
    uint32_t status = 0x3001;
    gaddr dev, ops;
    int32_t rest;

    if (ioq != 0) {
        status = 0x3007;
        if (U32(ioq + 0x34) == 0) {
            U32(ioq + 0x18) = 0;
            if (out == 0 || (U32(out) = 0, path == 0)) {
                status = 0x3001;
                U32(ioq + 0x14) = 0x3001;
            } else {
                dev = qio_path_device(path, &rest);
                if (dev == 0) {
                    U32(ioq + 0x14) = 0x3008;
                    return 0x3008;
                }
                ops = U32(dev + 8);
                if (ops == 0 || OP(ops, 0x48) == 0) {
                    status = 0x3004;
                    U32(ioq + 0x14) = 0x3004;
                } else {
                    U32(ioq + 0x28) = dev;
                    U32(ioq + 0x14) = 0;
                    status = qio_call4(OP(ops, 0x48), ioq, out, path + (uint32_t)rest, 0);
                }
            }
        } else {
            U32(ioq + 0x14) = 0x3007;
        }
    }
    return status;
}

/* 0x800E96DC: the path taken decides which s-registers come back as words (qio_sx.h). */
uint32_t qio_800e96dc(gaddr ioq, gaddr out, gaddr path)
{
    GDL_SAVED_OWN(0x000F0000u); /* raw SW/LW: s0 s1 s2 s3 (saved_width_own.py) */
    const uint32_t sx_outer = qio_sx_begin();
    const uint32_t result = qio_800e96dc_paths(ioq, out, path);
    qio_sx_end(sx_outer, 0x000F0000u);
    return result;
}

/* The directory operations (read directory +0x58, +0x54, +0x5C): the device is the one recorded in IOQ+0x28 by the open; the
 * argument p2 must not be null.  qio_800e9870 does not clear the byte count. */
static uint32_t qio_dirop(gaddr ioq, uint32_t p2, uint32_t opoff, int clear_count)
{
    uint32_t status = 0x3001;
    gaddr dev, ops;

    if (ioq != 0) {
        status = 0x3007;
        if (U32(ioq + 0x34) == 0) {
            if (clear_count)
                U32(ioq + 0x18) = 0;
            status = 0x3001;
            if (p2 == 0) {
                U32(ioq + 0x14) = 0x3001;
            } else if (U32(ioq + 0x28) == 0) {
                status = 0x300B;
                U32(ioq + 0x14) = 0x300B;
            } else {
                dev = U32(ioq + 0x28);
                ops = U32(dev + 8);
                if (ops == 0 || OP(ops, opoff) == 0) {
                    status = 0x3004;
                    U32(ioq + 0x14) = 0x3004;
                } else {
                    return qio_call4(OP(ops, opoff), ioq, p2, 0, 0);
                }
            }
        } else {
            U32(ioq + 0x14) = 0x3007;
        }
    }
    return status;
}

/* 0x800E97E0  Read a directory entry (operations table +0x58). */
uint32_t qio_800e97e0(gaddr ioq, uint32_t p2) { return qio_dirop(ioq, p2, 0x58, 1); }
/* 0x800E9870  Operations table +0x54 (the byte count is not cleared). */
uint32_t qio_800e9870(gaddr ioq, uint32_t p2) { return qio_dirop(ioq, p2, 0x54, 0); }
/* 0x800E98FC  Operations table +0x5C. */
uint32_t qio_800e98fc(gaddr ioq, uint32_t p2) { return qio_dirop(ioq, p2, 0x5C, 1); }

/* 0x800E998C  Operations table +0x?? without a driver: only the status: 0x3001 for a null argument, else 0x3004. */
uint32_t qio_800e998c(gaddr ioq, uint32_t p2)
{
    uint32_t status = 0x3001;
    if (ioq != 0) {
        if (p2 == 0) {
            status = 0x3001;
            U32(ioq + 0x14) = 0x3001;
            return status;
        }
        status = 0x3004;
        U32(ioq + 0x14) = 0x3004;
    }
    return status;
}

/* 0x800E99B4  The same. */
uint32_t qio_800e99b4(gaddr ioq, uint32_t p2)
{
    uint32_t status = 0x3001;
    if (ioq != 0) {
        if (p2 == 0) {
            status = 0x3001;
            U32(ioq + 0x14) = 0x3001;
            return status;
        }
        status = 0x3004;
        U32(ioq + 0x14) = 0x3004;
    }
    return status;
}
