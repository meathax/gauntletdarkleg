/* Module kernel_sync (0x800E7CE0 .. 0x800E80A0): the latched switch words and the request helpers of the I/O queue
 * ("qio"): every queue request is a record whose +0x14 word is a status and whose +0x30.. part is the packet handed to
 * the device. */
#include "os/os_b.h"
#ifdef GDL_NATIVE_SAVE_KERNEL
#include "native_save_kernel.h"
#endif

#define U32(a) GVAR(uint32_t, (a))
#define U16(a) GVAR(uint16_t, (a))

/* request record fields */
#define RQ_DEVICE 0x0Cu   /* file descriptor of the target file */
#define RQ_STATUS 0x14u
#define RQ_ARG 0x18u
#define RQ_PORT 0x1Cu     /* non-zero: the request is handed to the device */
#define RQ_PACKET 0x30u   /* packet start; +0x38 = copy of RQ_PORT, +0x3C = the request itself */

/* 0x800E7CE0  Stores three values in the record at 0x802581AC (+0x10 word, +0x16 and +0x18 halfwords). */
void kernel_sync_800e7ce0(uint32_t a, uint16_t b, uint16_t c)
{
    U32(0x802581BCu) = a;
    U16(0x802581C2u) = b;
    U16(0x802581C4u) = c;
}

/* 0x800E7D64  Reads switch word `index` (0..6; others read 0).  The record holds, at 0x80258120 + 0x1C * index, two
 * words whose OR is the live switches (+0 and +4) and two words (+8 raw latch, +0xC acknowledged copy) whose XOR is the
 * set of latched edges not yet acknowledged.  For bits selected by clear_mask, only live bits without a pending edge are returned;
 * the latch copy is updated to record those newly taken bits. Unselected bits remain level-sensitive. */
uint32_t SwitchRead(uint32_t index, uint32_t clear_mask)
{
    uint32_t live, edges, taken;
    gaddr rec;

    if (index >= 7)
        return 0;
    rec = G_SWITCH_RAW + index * 0x1Cu;
    live = U32(rec + 4) | U32(rec);
    edges = U32(rec + 8) ^ U32(rec + 0xC);
    if (clear_mask == 0)
        return live;
    taken = ~edges & live & clear_mask;
    edges |= taken;
    U32(rec + 0xC) = U32(rec + 8) ^ edges;
    return (live & ~clear_mask) | taken;
}

/* 0x800E7DD4  Switch word 5 (see SwitchRead). */
uint32_t switches(uint32_t clear_mask)
{
    return SwitchRead(5, clear_mask);
}

/* 0x800E7DF4  Switch word 4. */
uint32_t kernel_sync_800e7df4(uint32_t clear_mask)
{
    return SwitchRead(4, clear_mask);
}

/* 0x800E7E14  Hands a request to its device: when the request has a port (+0x1C) the port and the request address go
 * into the packet at +0x30 and the packet is started through the replacement routine in 0x8021D354 or, without one,
 * the default start routine 0x800DAA2C(0, packet).  A start that reports an error while the request has no status yet
 * sets status 0x3002. */
void qio_complete(gaddr req)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
#ifdef GDL_NATIVE_SAVE_KERNEL
    if (gdl_native_services_enabled()) {
        uint32_t port = U32(req + RQ_PORT);
        uint32_t r;
        if (port == 0)
            return;
        U32(req + 0x38) = port;
        U32(req + 0x3C) = req;
        gaddr hook = U32(G_QIO_DEVICE_HOOK);
        if (hook != 0)
            r = gdl_call_i4(hook, req + RQ_PACKET, 0, 0, 0);
        else
            r = (uint32_t)gdl_native_event_post(0, req + RQ_PACKET);
        if (U32(req + RQ_STATUS) == 0 && r != 0)
            U32(req + RQ_STATUS) = 0x3002;
        return;
    }
#endif
    /* ORACLE-ONLY: generated service calls remain for comparison builds. */
    gaddr hook = U32(G_QIO_DEVICE_HOOK);
    uint32_t port = U32(req + RQ_PORT);
    uint32_t r;

    if (port == 0)
        return;
    U32(req + 0x38) = port;
    U32(req + 0x3C) = req;
    if (hook == 0)
        r = gdl_call_i4(FN_QIO_DEVICE_START, 0, req + RQ_PACKET, 0, 0);
    else
        r = gdl_call_i4(hook, req + RQ_PACKET, 0, 0, 0);
    if (U32(req + RQ_STATUS) == 0 && r != 0)
        U32(req + RQ_STATUS) = 0x3002;
}

/* 0x800E7E88  Request status 0x300C with argument 0, then start it.  Returns 0. */
int32_t kernel_sync_800e7e88(gaddr req)
{
    U32(req + RQ_STATUS) = 0x300C;
    U32(req + RQ_ARG) = 0;
    qio_complete(req);
    return 0;
}

/* 0x800E7EB4  Callback form of 0x800E7E88 (three arguments, the other two ignored). */
int32_t kernel_sync_800e7eb4(gaddr req, uint32_t a1, uint32_t a2)
{
    (void)a1; (void)a2;
    return kernel_sync_800e7e88(req);
}

/* 0x800E7EDC  Request status 0x0500 with argument a3, then start it.  Returns 0. */
int32_t kernel_sync_800e7edc(gaddr req, uint32_t a1, uint32_t a2, uint32_t a3)
{
    (void)a1; (void)a2;
    U32(req + RQ_STATUS) = 0x500;
    U32(req + RQ_ARG) = a3;
    qio_complete(req);
    return 0;
}

/* 0x800E7F08  Callback form of 0x800E7EDC: the third argument (a2) becomes the request's argument. */
int32_t kernel_sync_800e7f08(gaddr req, uint32_t a1, uint32_t a2)
{
    (void)a1;
    return kernel_sync_800e7edc(req, 0, a1, a2);
}

/* 0x800E7F30  Request status 0x0500 with argument 0, then start it.  Returns 0. */
int32_t kernel_sync_800e7f30(gaddr req)
{
    U32(req + RQ_STATUS) = 0x500;
    U32(req + RQ_ARG) = 0;
    qio_complete(req);
    return 0;
}

/* 0x800E7F5C  Closes the file of the request: finds its open-file record from the descriptor in +0xC, clears the
 * record's port and five more words (+4 .. +0x10, +0x20), and starts the request with status 0x3100.  Returns 0. */
int32_t kernel_sync_800e7f5c(gaddr req)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    gaddr file;

    U32(req + RQ_STATUS) = 0x500;
    file = qio_fd2file(U32(req + RQ_DEVICE));
    U32(file + 0x1C) = 0;
    U32(file + 4) = 0;
    U32(file + 8) = 0;
    U32(file + 0xC) = 0;
    U32(file + 0x10) = 0;
    U32(file + 0x20) = 0;
    U32(req + RQ_STATUS) = 0x3100;
    qio_complete(req);
    return 0;
}

/* 0x800E7FC0  Request status 0x3100 with argument 0; the file record gets state 0x2000 and loses its +0x10, +0x2C and
 * +0x30 words; then the request is started.  Returns 0. */
int32_t kernel_sync_800e7fc0(gaddr req, gaddr file)
{
    U32(req + RQ_STATUS) = 0x3100;
    U32(req + RQ_ARG) = 0;
    U32(file + 4) = 0x2000;
    U32(file + 0x10) = 0;
    U32(file + 0x2C) = 0;
    U32(file + 0x30) = 0;
    qio_complete(req);
    return 0;
}

/* 0x800E7FFC  Open-file record of a descriptor: the low bits (under the table mask) index the 0x30-byte records and the
 * rest, truncated to 15 bits, must equal the record's generation word at +0x14.  Returns 0 when the index lies beyond
 * the table or the generation differs. */
gaddr qio_fd2file(uint32_t fd)
{
    uint32_t mask = U32(G_QIO_MASK);
    gaddr rec = G_QIO_TABLE + (fd & mask) * 0x30u;

    if (rec >= G_QIO_TABLE + QIO_TABLE_BYTES)
        return 0;
    return U32(rec + 0x14) == ((fd & ~mask) & 0x7FFFu) ? rec : 0;
}

/* 0x800E8054  Descriptor of an open-file record: its index (record offset / 0x30) ORed with the generation word at
 * +0x14.  Returns -1 for a null pointer or one outside the table. */
int32_t qio_file2fd(gaddr file)
{
    if (file == 0 || file < G_QIO_TABLE || file >= G_QIO_TABLE + QIO_TABLE_BYTES)
        return -1;
    return (int32_t)(((int32_t)((file - G_QIO_TABLE) * 0xAAAAAAABu)) >> 4) | (int32_t)U32(file + 0x14);
}
