#include <stdint.h>
#include "glide_api.h"

#define FN_FIFO_DESC_LOOKUP UINT32_C(0x8010D18C)
#define FN_FIFO_STATUS_READ UINT32_C(0x800FCAC0)
#define FN_FIFO_REGISTER_WRITE UINT32_C(0x800FC928)
#define FN_FIFO_WAIT UINT32_C(0x800FC008)

typedef struct fifo_palette_sregs {
    uint64_t s0, s1, s2, s3, s4, s5;
} fifo_palette_sregs;

static uint32_t fifo_palette_read32(uint32_t pc, uint64_t address)
{
    return (uint32_t)gdl_guest_bus_read_at(pc, 0u, address, 4u);
}

static void fifo_palette_write32(uint32_t pc, uint64_t address, uint32_t value)
{
    gdl_guest_bus_write_at(pc, 0u, address, 4u, value);
}

static uint64_t fifo_palette_sx32(uint32_t value)
{
    return (uint64_t)(int64_t)(int32_t)value;
}

typedef struct fifo_palette_call_result {
    uint64_t v0;
    uint64_t a[4];
} fifo_palette_call_result;

static fifo_palette_call_result fifo_palette_call(
    uint32_t target, const uint64_t args[4], uint64_t entry_r2,
    uint32_t return_pc, gaddr frame, fifo_palette_sregs *s)
{
    gdl_guest_regs r = {{0u, 0u, 0u, 0u}};
    fifo_palette_call_result result;
    r.a64_mask = 0xFu;
    r.capture_a64 = 1u;
    for (uint32_t i = 0u; i < 4u; ++i)
        r.a64[i] = args[i];
    r.use_s0_64 = 1u; r.s0_64 = s->s0;
    r.use_s1_64 = 1u; r.s1_64 = s->s1;
    r.use_s2_64 = 1u; r.s2_64 = s->s2;
    r.use_s3_64 = 1u; r.s3_64 = s->s3;
    r.use_s4_64 = 1u; r.s4_64 = s->s4;
    r.use_s5_64 = 1u; r.s5_64 = s->s5;
    gdl_guest_call_at(target, &r, entry_r2, return_pc, frame);
    s->s0 = r.s0_64;
    s->s1 = r.s1_64;
    s->s2 = r.s2_64;
    s->s3 = r.s3_64;
    s->s4 = r.s4_64;
    s->s5 = r.s5_64;
    result.v0 = r.v0_64;
    for (uint32_t i = 0u; i < 4u; ++i)
        result.a[i] = r.a64[i];
    return result;
}

static void fifo_palette_capture_a(uint64_t live_a[4],
                                   const fifo_palette_call_result *call)
{
    for (uint32_t i = 0u; i < 4u; ++i)
        live_a[i] = call->a[i];
}

static void fifo_palette_restore_words(gaddr frame)
{
    static const struct {
        uint32_t reg;
        uint32_t offset;
        uint32_t pc;
    } saved[] = {
        {31u, 0xC30u, 0x80106400u},
        {23u, 0xC2Cu, 0x80106404u},
        {22u, 0xC28u, 0x80106408u},
        {21u, 0xC24u, 0x8010640Cu},
        {20u, 0xC20u, 0x80106410u},
        {19u, 0xC1Cu, 0x80106414u},
        {18u, 0xC18u, 0x80106418u},
        {17u, 0xC14u, 0x8010641Cu},
        {16u, 0xC10u, 0x80106420u}
    };
    for (uint32_t i = 0u; i < (uint32_t)(sizeof saved / sizeof saved[0]); ++i) {
        uint32_t value = fifo_palette_read32(saved[i].pc, frame + saved[i].offset);
        gdl_guest_gpr_out_set(saved[i].reg, fifo_palette_sx32(value));
    }
}

/* 0x80106264: copy three color arrays to the hardware palette FIFO. */
uint32_t FUN_80106264(uint64_t board, uint64_t count,
                      uint64_t red_source, uint64_t green_source)
{
    GDL_SAVED_OWN(0x00FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(0xC38u);
    uint64_t entry_s0 = gdl_guest_gpr_read64(16u);
    uint64_t entry_s1 = gdl_guest_gpr_read64(17u);
    uint64_t entry_s2 = gdl_guest_gpr_read64(18u);
    uint64_t entry_s3 = gdl_guest_gpr_read64(19u);
    uint64_t entry_s4 = gdl_guest_gpr_read64(20u);
    uint64_t entry_s5 = gdl_guest_gpr_read64(21u);
    uint64_t entry_s6 = gdl_guest_gpr_read64(22u);
    uint64_t entry_s7 = gdl_guest_gpr_read64(23u);
    uint64_t entry_ra = gdl_guest_gpr_read64(31u);
    fifo_palette_write32(0x80106268u, frame + 0xC1Cu, (uint32_t)entry_s3);
    uint64_t blue_source = fifo_palette_sx32(
        fifo_palette_read32(0x8010626Cu, frame + 0xC48u));
    fifo_palette_write32(0x80106270u, frame + 0xC24u, (uint32_t)entry_s5);
    fifo_palette_write32(0x80106278u, frame + 0xC28u, (uint32_t)entry_s6);
    fifo_palette_write32(0x80106280u, frame + 0xC14u, (uint32_t)entry_s1);
    fifo_palette_write32(0x80106288u, frame + 0xC18u, (uint32_t)entry_s2);
    fifo_palette_write32(0x80106290u, frame + 0xC20u, (uint32_t)entry_s4);
    fifo_palette_write32(0x80106298u, frame + 0xC30u, (uint32_t)entry_ra);
    fifo_palette_write32(0x8010629Cu, frame + 0xC2Cu, (uint32_t)entry_s7);
    fifo_palette_write32(0x801062A4u, frame + 0xC10u, (uint32_t)entry_s0);

    uint32_t result = 0u;
    uint32_t valid = 0u;
    uint64_t live_a[4] = {board, count, red_source, green_source};
    uint64_t live_r2 = gdl_guest_gpr_read64(2u);
    fifo_palette_call_result call;
    fifo_palette_sregs s = {entry_s0, red_source, green_source,
                            blue_source, board, board};
    if (board != 0u) {
        call = fifo_palette_call(FN_FIFO_DESC_LOOKUP, live_a, live_r2,
                                 0x801062B0u, frame, &s);
        valid = (uint32_t)call.v0;
        for (uint32_t i = 0u; i < 4u; ++i)
            live_a[i] = call.a[i];
        live_r2 = call.v0;
    }

    if (valid != 0u) {
        for (uint64_t index = 0u; index < count; ++index) {
            uint32_t red = fifo_palette_read32(
                0x801062D4u, red_source + index * 4u);
            uint32_t green = fifo_palette_read32(
                0x801062E4u, green_source + index * 4u);
            uint32_t blue = fifo_palette_read32(
                0x801062F4u, blue_source + index * 4u);
            fifo_palette_write32(0x801062E0u,
                                 (uint64_t)frame + 0x10u + index * 4u, red);
            fifo_palette_write32(0x801062F0u,
                                 (uint64_t)frame + 0x410u + index * 4u, green);
            fifo_palette_write32(0x80106300u,
                                 (uint64_t)frame + 0x810u + index * 4u, blue);
        }
        const uint64_t status_address = board + 0x214u;
        const uint64_t palette_address = board + 0x228u;
        uint64_t args[4];
        if (count != 0u) {
            live_r2 = 0u; /* final sltu at 0x80106304 */
            live_a[1] = fifo_palette_sx32(
                frame + 0x810u + (uint32_t)(count * 4u));
        }
        args[0] = status_address;
        args[1] = live_a[1];
        args[2] = live_a[2];
        args[3] = live_a[3];
        s.s0 = count;
        s.s1 = status_address;
        s.s2 = count == 0u ? green_source :
               fifo_palette_sx32((uint32_t)(green_source + count * 4u));
        s.s3 = count == 0u ? blue_source :
               fifo_palette_sx32((uint32_t)(blue_source + count * 4u));
        call = fifo_palette_call(FN_FIFO_STATUS_READ, args, live_r2,
                                 0x8010631Cu, frame, &s);
        fifo_palette_capture_a(live_a, &call);
        uint32_t status = (uint32_t)call.v0;
        uint32_t busy = status & 0x100u;
        live_r2 = status & 0x100u; /* andi v0,v0,0x100 */
        if (busy != 0u) {
            args[0] = board;
            args[1] = live_a[1];
            args[2] = live_a[2];
            args[3] = live_a[3];
            call = fifo_palette_call(FN_FIFO_WAIT, args, live_r2,
                                     0x80106330u, frame, &s);
            fifo_palette_capture_a(live_a, &call);
            live_r2 = call.v0;
            args[0] = status_address;
            args[1] = live_a[1];
            args[2] = live_a[2];
            args[3] = live_a[3];
            call = fifo_palette_call(FN_FIFO_STATUS_READ, args, live_r2,
                                     0x80106338u, frame, &s);
            fifo_palette_capture_a(live_a, &call);
            status = (uint32_t)call.v0;
            live_r2 = call.v0;
            args[0] = status_address;
            args[1] = fifo_palette_sx32(status & ~0x100u);
            args[2] = live_a[2];
            args[3] = live_a[3];
            call = fifo_palette_call(FN_FIFO_REGISTER_WRITE, args, live_r2,
                                     0x80106348u, frame, &s);
            fifo_palette_capture_a(live_a, &call);
            live_r2 = call.v0;
            args[0] = board;
            args[1] = live_a[1];
            args[2] = live_a[2];
            args[3] = live_a[3];
            call = fifo_palette_call(FN_FIFO_WAIT, args, live_r2,
                                     0x80106350u, frame, &s);
            fifo_palette_capture_a(live_a, &call);
            live_r2 = call.v0;
        }
        s.s0 = 0u; /* both raw branches clear S0 before the packet loop */

        if (count != 0u) {
            s.s0 = 0u;
            s.s1 = fifo_palette_sx32(frame + 0x10u);
            s.s2 = fifo_palette_sx32(frame + 0x410u);
            s.s3 = fifo_palette_sx32(frame + 0x810u);
            for (uint64_t index = 0u; index < count; ++index) {
                uint32_t red = fifo_palette_read32(0x80106384u,
                                                   (uint64_t)frame + 0x10u + index * 4u);
                uint32_t green = fifo_palette_read32(0x8010637Cu,
                                                     (uint64_t)frame + 0x410u + index * 4u);
                uint32_t blue = fifo_palette_read32(0x80106374u,
                                                    (uint64_t)frame + 0x810u + index * 4u);
                uint32_t packed = ((uint32_t)index << 24) |
                                  (red << 16) | (green << 8) | blue;
                args[0] = palette_address;
                args[1] = fifo_palette_sx32(packed);
                args[2] = fifo_palette_sx32(blue);
                args[3] = live_a[3];
                s.s0 = index + 1u;
                s.s1 = fifo_palette_sx32(frame + 0x10u + (uint32_t)((index + 1u) * 4u));
                s.s2 = fifo_palette_sx32(frame + 0x410u + (uint32_t)((index + 1u) * 4u));
                s.s3 = fifo_palette_sx32(frame + 0x810u + (uint32_t)((index + 1u) * 4u));
                call = fifo_palette_call(FN_FIFO_REGISTER_WRITE, args,
                                         fifo_palette_sx32(red << 16),
                                         0x801063ACu, frame, &s);
                fifo_palette_capture_a(live_a, &call);
                live_r2 = index + 1u < count ? 1u : 0u; /* sltu at 0x801063AC */
            }
        } else {
            /* The taken branch at 0x80106360 still executes its S3 delay slot. */
            s.s3 = fifo_palette_sx32(frame + 0x810u);
        }
        args[0] = palette_address;
        args[1] = UINT64_C(0x20FFFFFF);
        args[2] = live_a[2];
        args[3] = live_a[3];
        call = fifo_palette_call(FN_FIFO_REGISTER_WRITE, args, live_r2,
                                 0x801063C8u, frame, &s);
        fifo_palette_capture_a(live_a, &call);
        live_r2 = 1u; /* li v0,1 at 0x801063C8 */
        result = 1u;

        if (busy != 0u) {
            args[0] = board;
            args[1] = live_a[1];
            args[2] = live_a[2];
            args[3] = live_a[3];
            call = fifo_palette_call(FN_FIFO_WAIT, args, live_r2,
                                     0x801063DCu, frame, &s);
            fifo_palette_capture_a(live_a, &call);
            live_r2 = call.v0;
            s.s0 = status_address; /* addiu s0,s4,0x214 at 0x801063DC */
            args[0] = status_address;
            args[1] = live_a[1];
            args[2] = live_a[2];
            args[3] = live_a[3];
            call = fifo_palette_call(FN_FIFO_STATUS_READ, args, live_r2,
                                     0x801063E8u, frame, &s);
            fifo_palette_capture_a(live_a, &call);
            status = (uint32_t)call.v0;
            live_r2 = call.v0;
            args[0] = status_address;
            args[1] = fifo_palette_sx32(status | 0x100u);
            args[2] = live_a[2];
            args[3] = live_a[3];
            call = fifo_palette_call(FN_FIFO_REGISTER_WRITE, args, live_r2,
                                     0x801063F4u, frame, &s);
            fifo_palette_capture_a(live_a, &call);
            live_r2 = call.v0;
            args[0] = board;
            args[1] = live_a[1];
            args[2] = live_a[2];
            args[3] = live_a[3];
            call = fifo_palette_call(FN_FIFO_WAIT, args, live_r2,
                                     0x801063FCu, frame, &s);
            fifo_palette_capture_a(live_a, &call);
            live_r2 = call.v0;
        }

    }

    fifo_palette_restore_words(frame);
    /* fp is saved only by the callees: the descriptor lookup (and with it every later call) runs when board != 0 */
    gdl_guest_gpr_out_set(30u, board != 0u ? fifo_palette_sx32((uint32_t)gdl_guest_gpr_read64(30u))
                                           : gdl_guest_gpr_read64(30u));
    gdl_guest_frame_release();
    gdl_guest_gpr_out_set(2u, fifo_palette_sx32(result));
    return result;
}
