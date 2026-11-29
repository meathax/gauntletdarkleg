/* 0x800F4C54: completion of an IDE close request (the callback that
 * 0x800F4DD0 arms).  The file's open-entry list is detached; when the first
 * open entry belongs to the closing descriptor, a fresh IOQ receives a copy of
 * that entry, the entry is turned into the dispose record (callback 0x800F4BC0)
 * and the controller's async timer is started for it.  Otherwise the detached
 * list is disposed and the request completes with its status. */
#include "fsys/ide.h"
#include "fsys/qio_sx.h"
#include "gdl_guest.h"
#include "engine/gdl_engine.h"

#define IDE_4C54_FD2FILE   0x800E7FFCu /* fd -> file record */
#define IDE_4C54_INTSET    0x800111C8u /* set interrupt mask, returns the previous one */
#define IDE_4C54_DETACH    0x800E9C64u /* detach the open entries of fd from a list */
#define IDE_4C54_GET_IOQ   0x800E8288u /* allocate an IOQ */
#define IDE_4C54_TIMER     0x800C918Cu /* arm a timer record */
#define IDE_4C54_DISPOSE   0x800F4B60u /* IdeQueueDispose */
#define IDE_4C54_COMPLETE  0x800E7E14u /* QIO completion */

/* One raw JAL: A0 is set by the caller, A1..A3 carry whatever the previous
 * guest call left (the original never reloads them), the callback sees the
 * original's return PC and stack pointer. */
static uint32_t ide_4c54_call(gaddr target, uint32_t a0, gdl_guest_regs *args,
                              uint32_t return_pc, gaddr frame)
{
    args->a[0] = a0;
    args->a64[0] = (uint64_t)(int64_t)(int32_t)a0;
    args->a64_mask = 0x0Fu;
    args->capture_a64 = 1u;
    args->use_callsite = 1u;
    args->callsite_pc = return_pc;
    args->callsite_sp = frame;
    qio_guest_call(target, args);
    return args->v0;
}

void ide_800f4c54(gaddr request)
{
    GDL_SAVED_OWN(0x000F0000u); /* raw SW/LW: s0 s1 s2 s3 (saved_width_own.py) */
    qio_sx_saves(0x000F0000u);
    const uint32_t saved_s0 = (uint32_t)gdl_guest_gpr_read64(16u);
    const uint32_t saved_s1 = (uint32_t)gdl_guest_gpr_read64(17u);
    const uint32_t saved_s2 = (uint32_t)gdl_guest_gpr_read64(18u);
    const uint32_t saved_s3 = (uint32_t)gdl_guest_gpr_read64(19u);
    const uint32_t saved_ra = (uint32_t)gdl_guest_gpr_read64(31u);
    const gaddr frame = gdl_guest_frame(0x28u);
    GVAR(uint32_t, frame + 0x14u) = saved_s1;
    GVAR(uint32_t, frame + 0x20u) = saved_ra;
    GVAR(uint32_t, frame + 0x1Cu) = saved_s3;
    GVAR(uint32_t, frame + 0x18u) = saved_s2;
    GVAR(uint32_t, frame + 0x10u) = saved_s0;

    gdl_guest_regs args = { { 0u, 0u, 0u, 0u } };
    args.a64[1] = gdl_guest_gpr_read64(5u);
    args.a64[2] = gdl_guest_gpr_read64(6u);
    args.a64[3] = gdl_guest_gpr_read64(7u);

    uint32_t status;
    const gaddr file = ide_4c54_call(IDE_4C54_FD2FILE,
                                     GVAR(uint32_t, request + 0x0Cu),
                                     &args, 0x800F4C78u, frame);
    if (file == 0u) {
        status = 0x300Bu;
        goto store_status;
    }
    const gaddr state = GVAR(gaddr, file + 0x18u);
    if (state == 0u) {
        status = 0x3002u;
        goto store_status;
    }

    const uint32_t old_mask = ide_4c54_call(IDE_4C54_INTSET, 0x7F00u, &args,
                                            0x800F4C9Cu, frame);
    args.a64[1] = (uint64_t)(int64_t)(int32_t)GVAR(uint32_t, request + 0x0Cu);
    const gaddr detached = ide_4c54_call(IDE_4C54_DETACH,
                                         GVAR(uint32_t, state + 0x0Cu),
                                         &args, 0x800F4CACu, frame);

    const gaddr head = GVAR(gaddr, GVAR(gaddr, state + 0x0Cu));
    gaddr entry = 0u;
    if (head != 0u) {
        entry = GVAR(gaddr, head + 0x0Cu);
        if (entry != 0u &&
            GVAR(uint32_t, entry + 0x0Cu) == GVAR(uint32_t, request + 0x0Cu)) {
            /* A0 still holds what 0x800E9C64 left in it. */
            const gaddr ioq = ide_4c54_call(IDE_4C54_GET_IOQ,
                                            (uint32_t)args.a64[0], &args,
                                            0x800F4CE0u, frame);
            if (ioq != 0u) {
                /* Copy the 0x70-byte entry into the IOQ, 16 bytes at a time,
                 * keeping the IOQ's own first word. */
                const uint32_t ioq_word0 = GVAR(uint32_t, ioq);
                uint32_t w0 = 0u, w1 = 0u, w2 = 0u, w3 = 0u;
                for (uint32_t off = 0u; off != 0x70u; off += 0x10u) {
                    w0 = GVAR(uint32_t, entry + off);
                    w1 = GVAR(uint32_t, entry + off + 4u);
                    w2 = GVAR(uint32_t, entry + off + 8u);
                    w3 = GVAR(uint32_t, entry + off + 0xCu);
                    GVAR(uint32_t, ioq + off) = w0;
                    GVAR(uint32_t, ioq + off + 4u) = w1;
                    GVAR(uint32_t, ioq + off + 8u) = w2;
                    GVAR(uint32_t, ioq + off + 0xCu) = w3;
                }
                GVAR(uint32_t, ioq) = ioq_word0;
                /* A1..A3 now hold what the copy loop left in them. */
                args.a64[1] = (uint64_t)(int64_t)(int32_t)(entry + 0x70u);
                args.a64[2] = (uint64_t)(int64_t)(int32_t)ioq_word0;
                args.a64[3] = (uint64_t)(int64_t)(int32_t)w0;

                GVAR(gaddr, entry + 0x20u) = ioq;
                const gaddr batch = GVAR(gaddr, entry + 0x2Cu);
                GVAR(gaddr, entry + 0x24u) = detached;
                GVAR(gaddr, entry + 0x28u) = request;
                GVAR(gaddr, entry + 0x1Cu) = 0x800F4BC0u;
                const gaddr controller =
                    GVAR(gaddr, GVAR(gaddr, batch + 4u) + 0x14u);
                if (GVAR(uint32_t, controller + 0x1Cu) == 0u) {
                    GVAR(uint32_t, controller + 0x28u) = 100000u;
                    GVAR(gaddr, controller + 0x20u) = 0x800F3530u;
                    GVAR(gaddr, controller + 0x24u) = entry;
                    (void)ide_4c54_call(IDE_4C54_TIMER, controller + 0x18u,
                                        &args, 0x800F4D74u, frame);
                }
                (void)ide_4c54_call(IDE_4C54_INTSET, old_mask, &args,
                                    0x800F4D7Cu, frame);
                gdl_guest_frame_release();
                return;
            }
            GVAR(uint32_t, request + 0x14u) = 0x3005u;
        }
    }

    (void)ide_4c54_call(IDE_4C54_INTSET, old_mask, &args, 0x800F4D94u, frame);
    (void)ide_4c54_call(IDE_4C54_DISPOSE, detached, &args, 0x800F4D9Cu, frame);
    if (GVAR(uint32_t, request + 0x14u) != 0u)
        goto complete;
    status = 0x3500u;

store_status:
    GVAR(uint32_t, request + 0x14u) = status;
complete:
    (void)ide_4c54_call(IDE_4C54_COMPLETE, request, &args, 0x800F4DB4u, frame);
    gdl_guest_frame_release();
}
