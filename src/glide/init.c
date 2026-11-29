#include "glide_hw.h"
#include "../include/gdl_fp.h"
#include "../include/gdl_guest.h"

/* 0x800F896C
 * Return the position of the highest set cause bit in bits 5..0.
 * No bit set is reported as 6.
 */
int32_t sst1init_low_800f896c(uint32_t cause)
{
    uint32_t mask = 0x20u;
    int32_t position = 5;

    do {
        if (cause & mask)
            return position;
        mask >>= 1;
        --position;
    } while (mask != 0);
    return 6;
}

/* 0x800F8A64
 * Accept finite normal values and zero; accept any bit pattern while the
 * board's NaN check is disabled by the global flag.
 */
bool sst1init_low_800f8a64(const uint32_t *bits)
{
    uint32_t raw = *bits;
    uint32_t exponent;

    if ((GVAR(uint32_t, 0x8021D290u) & 0x20u) == 0)
        return true;
    exponent = (raw >> 23) & 0xFFu;
    if (exponent == 0)
        return (raw & 0x7FFFFFu) == 0;
    return exponent != 0xFFu;
}

/* 0x800F8AB0
 * Multiply the two single-precision values addressed by the arguments.
 */
float sst1init_low_800f8ab0(const float *left, const float *right)
{
    return *left * *right;
}

/* 0x800F8BD8
 * Check two FPU operands and clear the destination when both are acceptable.
 */
bool sst1init_low_800f8bd8(gaddr context, uint32_t dst_index, uint32_t left, uint32_t right)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    uint32_t left_raw = GVAR(uint32_t, context + 0x130u + left * 8u);
    uint32_t right_raw = GVAR(uint32_t, context + 0x130u + right * 8u);
    bool left_ok = sst1init_low_800f8a64(&left_raw);
    bool right_ok = sst1init_low_800f8a64(&right_raw);
    bool reject = !(left_ok && right_ok);

    if (!reject)
        GVAR(uint32_t, context + 0x130u + dst_index * 8u) = 0;
    return reject;
}

/* 0x800F8C58
 * Check one FPU operand and clear the destination when it is acceptable.
 */
bool sst1init_low_800f8c58(gaddr context, uint32_t destination, uint32_t source)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    uint32_t raw = GVAR(uint32_t, context + 0x130u + source * 8u);
    bool accepted = sst1init_low_800f8a64(&raw);

    if (accepted)
        GVAR(uint32_t, context + 0x130u + destination * 8u) = 0;
    return !accepted;
}

/* 0x800F8AC0
 * Validate three operands, then write product plus or minus a third value.
 * The two product operands retain the disassembled order.
 */
uint32_t sst1init_low_800f8ac0(gaddr context, uint32_t operation, uint32_t destination,
                               uint32_t right, uint32_t left, uint32_t addend)
{
    GDL_SAVED_OWN(0x00FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 (saved_width_own.py) */
    gaddr left_slot = context + 0x130u + left * 8u;
    gaddr right_slot = context + 0x130u + right * 8u;
    gaddr addend_slot = context + 0x130u + addend * 8u;
    gaddr destination_slot = context + 0x130u + destination * 8u;
    uint32_t left_raw = GVAR(uint32_t, left_slot);
    uint32_t right_raw = GVAR(uint32_t, right_slot);
    uint32_t addend_raw = GVAR(uint32_t, addend_slot);

    if (!sst1init_low_800f8a64(&left_raw) ||
        !sst1init_low_800f8a64(&right_raw) ||
        !sst1init_low_800f8a64(&addend_raw))
        return 1;

    float product = sst1init_low_800f8ab0(GPTR(const float, right_slot), GPTR(const float, left_slot));
    float value = gdl_bits_float(addend_raw);
    if ((operation & 1u) == 0)
        value = product + value;
    else
        value = product - value;
    if ((operation & 2u) != 0)
        value = -value;
    GVAR(float, destination_slot) = value;
    return 0;
}

/* 0x800F8F98
 * Execute the jump and register-jump forms used by the interpreter loop.
 * Other opcodes use the original decoder as a bounded nested dependency.
 */
uint32_t sst1init_low_800f8f98(gaddr pc, gaddr context)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    uint32_t word = GVAR(uint32_t, pc);
    uint32_t opcode = word >> 26;
    uint32_t result;

    if (opcode == 2u || opcode == 3u) {
        result = (pc & 0xF0000000u) | ((word & 0x03FFFFFFu) << 2);
        if (opcode == 3u)
            GVAR(uint32_t, context + 0xF8u) = pc + 8u;
    } else if (opcode == 0u && ((word & 0x3Fu) == 8u || (word & 0x3Fu) == 9u)) {
        uint32_t target_reg = (word >> 21) & 31u;
        uint32_t link_reg = (word >> 11) & 31u;

        if ((word & 0x3Fu) == 9u && link_reg != 0)
            GVAR(uint32_t, context + link_reg * 8u) = pc + 8u;
        result = GVAR(uint32_t, context + target_reg * 8u);
    } else {
        gdl_guest_regs nested = {0};
        nested.a[0] = pc;
        nested.a[1] = context;
        gdl_guest_call(0x800F8E98u, &nested);
        result = (uint32_t)nested.v0;
    }

    if (result != 0) {
        uint32_t ra = GVAR(uint32_t, context + 0xF8u);
        GVAR(uint32_t, context + 0xFCu) = (ra & 0x80000000u) ? 0xFFFFFFFFu : 0u;
    }
    return result;
}

/* 0x800F9400
 * Clear the low word of every architectural FPR through MTC1 semantics, then
 * clear FCR31. In FR=0 an odd register is the high word of its even pair; in
 * FR=1 each register has its own low word. The paired high lane is preserved.
 */
void sst1init_low_800f9400(void)
{
    for (uint32_t reg = 0; reg < 32u; ++reg)
        gdl_guest_fpr_write_u32(reg, 0u);
    gdl_guest_fcr31_write32(0u, 0x800F9484u);
}

/* 0x800F9488
 * Initialize the floating-point register bank, install the game FP exception
 * handler for exception 30, then select the game's FCR31 mode. The two helper
 * calls retain the original JAL PCs so their return and callback context match.
 */
uint32_t sst1init_low_800f9488(void)
{
    sst1init_low_800f9400();
    gaddr frame = gdl_guest_frame(0x18u);
    GVAR(uint32_t, frame + 0x10u) = (uint32_t)gdl_guest_gpr_read64(31u);

    gdl_guest_regs handler = { 0 };
    handler.a[0] = 30u;
    handler.a[1] = 0x800F907Cu;
    gdl_guest_call_at(0x800F7AACu, &handler, gdl_guest_gpr_read64(2u),
                      0x800F94A8u, frame);

    gdl_guest_regs mode = { 0 };
    mode.a[0] = 0x01000F01u;
    gdl_guest_call_at(0x800110A8u, &mode, handler.v0_64,
                      0x800F94B4u, frame);
    gdl_guest_frame_release();
    return mode.v0;
}

/* 0x800F8E08
 * Copy and patch the six-word BC1 thunk on the guest stack, run both cache
 * helpers at their original callsites, then evaluate the live FCC predicate.
 * Branch-likely forms bypass this helper in 0x800F8E98.
 */
uint32_t sst1init_low_800f8e08(gaddr instruction_pc)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    const uint32_t instruction = GVAR(uint32_t, instruction_pc);
    const uint32_t rt = (instruction >> 16) & 31u;
    const uint32_t cc = (rt >> 2) & 7u;
    const bool branch_true = (rt & 1u) != 0u;

    const gaddr frame = gdl_guest_frame(0x30u);
    const gaddr code = frame + 0x10u;
    GVAR(uint32_t, frame + 0x28u) = (uint32_t)gdl_guest_gpr_read64(16u);
    GVAR(uint32_t, frame + 0x2Cu) = (uint32_t)gdl_guest_gpr_read64(31u);
    for (uint32_t word = 0; word < 6u; ++word)
        GVAR(uint32_t, code + word * 4u) = GVAR(uint32_t, 0x8014FB6Cu + word * 4u);

    const uint32_t first_word = GVAR(uint32_t, code) | (instruction & 0xFFFF0000u);
    GVAR(uint32_t, code) = first_word;

    gdl_guest_regs flush = { 0 };
    flush.a[0] = code;
    flush.a[1] = 0x18u;
    flush.use_s0_64 = 1u;
    flush.s0_64 = code;
    gdl_guest_call_at(0x800C8A6Cu, &flush,
                      (uint64_t)(int64_t)(int32_t)first_word,
                      0x800F8E74u, frame);

    gdl_guest_regs invalidate = { 0 };
    invalidate.a[0] = (uint32_t)flush.s0_64;
    invalidate.a[1] = 0x18u;
    invalidate.use_s0_64 = 1u;
    invalidate.s0_64 = flush.s0_64;
    gdl_guest_call_at(0x800C8A24u, &invalidate, flush.v0_64,
                      0x800F8E80u, frame);

    const uint32_t fcc_bit = cc == 0u ? 23u : 24u + cc;
    const uint32_t fcr31 = gdl_guest_fcr31_read32();
    const bool condition = ((fcr31 >> fcc_bit) & 1u) != 0u;
    gdl_guest_frame_release();
    return condition == branch_true ? 1u : 0u;
}

/* 0x800F8E98
 * Decode the conditional branch forms used by the FP instruction walker.
 * The raw routine builds and executes a small instruction template in its
 * frame; retain those three original helper calls and their JAL+8 context.
 */
uint32_t sst1init_low_800f8e98(gaddr pc, gaddr context)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    const uint32_t word = GVAR(uint32_t, pc);
    const uint32_t opcode = word >> 26;
    const int32_t displacement = (int16_t)(word & 0xFFFFu);
    const uint32_t direct_branch = pc + 4u + (uint32_t)(displacement * 4);
    uint32_t helper = 0u, return_pc = 0u;
    uint64_t entry_r2 = 0u;
    gdl_guest_regs regs = { 0 };

    if (opcode == 1u) {
        if (word & 0x00020000u)
            return direct_branch;
        const uint32_t rs = (word >> 21) & 31u;
        const gaddr slot = context + rs * 8u;
        regs.a[0] = pc;
        regs.a[1] = GVAR(uint32_t, slot);
        helper = 0x800F8CB0u;
        return_pc = 0x800F8F08u;
        entry_r2 = (uint64_t)(int64_t)(int32_t)slot;
    } else if (opcode >= 4u && opcode <= 7u) {
        const uint32_t rs = (word >> 21) & 31u;
        const uint32_t rt = (word >> 16) & 31u;
        const gaddr rs_slot = context + rs * 8u;
        const gaddr rt_slot = context + rt * 8u;
        regs.a[0] = pc;
        regs.a[1] = GVAR(uint32_t, rs_slot);
        regs.a[2] = GVAR(uint32_t, rt_slot);
        helper = 0x800F8D54u;
        return_pc = 0x800F8F3Cu;
        entry_r2 = (uint64_t)(int64_t)(int32_t)rs_slot;
    } else if (opcode == 17u) {
        if (word & 0x00020000u)
            return direct_branch;
        regs.a[0] = pc;
        helper = 0x800F8E08u;
        return_pc = 0x800F8F60u;
    } else if (opcode >= 20u && opcode <= 23u) {
        return direct_branch;
    } else {
        return 0u;
    }

    const gaddr frame = gdl_guest_frame(0x18u);
    GVAR(uint32_t, frame + 0x10u) = (uint32_t)gdl_guest_gpr_read64(16u);
    GVAR(uint32_t, frame + 0x14u) = (uint32_t)gdl_guest_gpr_read64(31u);
    regs.use_s0_64 = 1u;
    regs.s0_64 = pc;
    gdl_guest_call_at(helper, &regs, entry_r2, return_pc, frame);
    gdl_guest_frame_release();
    return regs.v0 != 0u ? direct_branch : pc + 8u;
}

/* 0x800F8D54
 * Evaluate BEQ/BNE/BLEZ/BGTZ after patching the original branch template.
 * The data-cache and instruction-cache helpers retain their exact callsites.
 */
uint32_t sst1init_low_800f8d54(gaddr instruction_pc, uint32_t left, uint32_t right)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    const uint32_t instruction = GVAR(uint32_t, instruction_pc);
    const uint32_t opcode = instruction >> 26;
    const bool take = opcode == 4u ? left == right :
                      opcode == 5u ? left != right :
                      opcode == 6u ? (int32_t)left <= 0 : (int32_t)left > 0;

    const gaddr frame = gdl_guest_frame(0x38u);
    const gaddr code = frame + 0x10u;
    GVAR(uint32_t, frame + 0x28u) = (uint32_t)gdl_guest_gpr_read64(16u);
    GVAR(uint32_t, frame + 0x2Cu) = (uint32_t)gdl_guest_gpr_read64(17u);
    GVAR(uint32_t, frame + 0x30u) = (uint32_t)gdl_guest_gpr_read64(31u);
    for (uint32_t word = 0; word < 6u; ++word)
        GVAR(uint32_t, code + word * 4u) = GVAR(uint32_t, 0x8014FB6Cu + word * 4u);

    const uint32_t register_select = right == 0u ? 0x00800000u : 0x00850000u;
    const uint32_t first_word = GVAR(uint32_t, code) | register_select |
                                (instruction & 0xFC000000u);
    GVAR(uint32_t, code) = first_word;

    const uint64_t argument_s1 = gdl_guest_gpr_read64(5u);
    gdl_guest_regs flush = { 0 };
    flush.a[0] = code;
    flush.a[1] = 0x18u;
    flush.use_s0_64 = 1u;
    flush.s0_64 = code;
    flush.use_s1_64 = 1u;
    flush.s1_64 = argument_s1;
    gdl_guest_call_at(0x800C8A6Cu, &flush,
                      (uint64_t)(int64_t)(int32_t)first_word,
                      0x800F8DD8u, frame);

    gdl_guest_regs invalidate = { 0 };
    invalidate.a[0] = (uint32_t)flush.s0_64;
    invalidate.a[1] = 0x18u;
    invalidate.use_s0_64 = 1u;
    invalidate.s0_64 = flush.s0_64;
    invalidate.use_s1_64 = 1u;
    invalidate.s1_64 = flush.s1_64;
    gdl_guest_call_at(0x800C8A24u, &invalidate, flush.v0_64,
                      0x800F8DE4u, frame);
    gdl_guest_frame_release();
    return take ? 1u : 0u;
}

/* 0x800FA1AC: adapt snprintf arguments to the internal formatter at 0x800F9900.
 * The fifth argument is the guest address of the variadic words. */
uint32_t sst1init_low_800fa1ac(gaddr destination, uint32_t capacity,
                               gaddr format, gaddr arguments)
{
    gaddr frame = gdl_guest_frame(0x20u);
    GVAR(uint32_t, frame + 0x10u) = arguments;
    GVAR(uint32_t, frame + 0x18u) = (uint32_t)gdl_guest_gpr_read64(31u);

    gdl_guest_regs formatter = { 0 };
    formatter.a[0] = 0u;
    formatter.a[1] = destination;
    formatter.a[2] = capacity;
    formatter.a[3] = format;
    formatter.stack[0] = arguments;
    formatter.stack_words = 1u;
    gdl_guest_call_at(0x800F9900u, &formatter, destination,
                      0x800FA1D8u, frame);
    gdl_guest_frame_release();
    return formatter.v0;
}

/* Keep the register state at each original JAL/JALR when the dispatcher crosses
 * back into guest code. The optional callback observes the exact S4/S5 lanes. */
static uint64_t sst1init_low_sx32(uint32_t value)
{
    return (uint64_t)(int64_t)(int32_t)value;
}

static void sst1init_low_call_at_state(gaddr target, gaddr return_pc, uint64_t entry_r2,
                                 gaddr call_sp, uint64_t args[4], uint64_t s[6],
                                 const uint32_t *stack, uint32_t stack_words,
                                 gdl_guest_regs *result, gdl_guest_call_state *return_state)
{
    gdl_guest_regs call = {0};
    for (uint32_t i = 0; i < 4u; ++i) {
        call.a[i] = (uint32_t)args[i];
        call.a64[i] = args[i];
    }
    call.return_state = return_state;
    call.preserve_fp_args = 1u;
    if (return_state) {
        call.use_entry_v1 = 1u;
        call.entry_v1_64 = sst1init_low_sx32(0x8014F9E8u);
    }
    call.a64_mask = 15u;
    call.capture_a64 = 1u;
    call.use_s0_64 = call.use_s1_64 = call.use_s2_64 = 1u;
    call.use_s3_64 = call.use_s4_64 = call.use_s5_64 = 1u;
    call.s0_64 = s[0]; call.s1_64 = s[1]; call.s2_64 = s[2];
    call.s3_64 = s[3]; call.s4_64 = s[4]; call.s5_64 = s[5];
    if (stack_words > 12u) stack_words = 12u;
    call.stack_words = stack_words;
    for (uint32_t i = 0; i < stack_words; ++i) call.stack[i] = stack[i];

    gdl_guest_call_at(target, &call, entry_r2, return_pc, call_sp);
    for (uint32_t i = 0; i < 4u; ++i) args[i] = call.a64[i];
    s[0] = call.s0_64; s[1] = call.s1_64; s[2] = call.s2_64;
    s[3] = call.s3_64; s[4] = call.s4_64; s[5] = call.s5_64;
    if (result) *result = call;
}

static void sst1init_low_call_at(gaddr target, gaddr return_pc, uint64_t entry_r2,
                                 gaddr call_sp, uint64_t args[4], uint64_t s[6],
                                 const uint32_t *stack, uint32_t stack_words, gdl_guest_regs *result)
{
    sst1init_low_call_at_state(target, return_pc, entry_r2, call_sp, args, s,
                               stack, stack_words, result, 0);
}

/* 0x800F907C: dispatch one floating-point exception using its saved context. */
void sst1init_low_800f907c(gaddr context)
{
    GDL_SAVED_OWN(0x003F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 (saved_width_own.py) */
    uint64_t saved_s[6];
    uint64_t s[6];
    uint64_t args[4];
    uint64_t r2 = gdl_guest_gpr_read64(2u);
    for (uint32_t i = 0; i < 6u; ++i) saved_s[i] = gdl_guest_gpr_read64(16u + i);
    for (uint32_t i = 0; i < 4u; ++i) args[i] = gdl_guest_gpr_read64(4u + i);

    gaddr frame = gdl_guest_frame(0x40u);
    GVAR(uint32_t, frame + 0x28u) = (uint32_t)saved_s[2];
    GVAR(uint32_t, frame + 0x24u) = (uint32_t)saved_s[1];
    GVAR(uint32_t, frame + 0x38u) = (uint32_t)gdl_guest_gpr_read64(31u);
    GVAR(uint32_t, frame + 0x34u) = (uint32_t)saved_s[5];
    GVAR(uint32_t, frame + 0x30u) = (uint32_t)saved_s[4];
    GVAR(uint32_t, frame + 0x2Cu) = (uint32_t)saved_s[3];
    GVAR(uint32_t, frame + 0x20u) = (uint32_t)saved_s[0];
    GVAR(uint32_t, frame + 0x18u) = 0x80000000u;

    s[0] = saved_s[0]; s[1] = sst1init_low_sx32(0x80000000u);
    s[2] = sst1init_low_sx32((uint32_t)args[0]);
    s[3] = saved_s[3]; s[4] = saved_s[4]; s[5] = saved_s[5];

    gdl_guest_regs call_result;
    sst1init_low_call_at(0x800110B8u, 0x800F90ACu, r2, frame,
                         args, s, 0, 0u, &call_result);
    const uint32_t old_fcr = (uint32_t)call_result.v0_64;
    r2 = call_result.v0_64;
    s[0] = sst1init_low_sx32(old_fcr);

    const uint32_t write_fcr = old_fcr & 0xFFFC0FFFu;
    args[0] = sst1init_low_sx32(write_fcr);
    GVAR(uint32_t, context + 0x230u) = write_fcr;
    sst1init_low_call_at(0x800110A8u, 0x800F90C4u, r2, frame,
                         args, s, 0, 0u, &call_result);
    r2 = call_result.v0_64;

    const uint32_t encoded_type = (((old_fcr >> 7) | 0x20u) & (old_fcr >> 12)) & 0x3Fu;
    args[0] = sst1init_low_sx32(encoded_type);
    sst1init_low_call_at(0x800F896Cu, 0x800F90DCu, r2, frame,
                         args, s, 0, 0u, &call_result);
    const uint32_t exception_type = (uint32_t)call_result.v0_64;
    s[5] = sst1init_low_sx32(exception_type);

    const gaddr counter = 0x802581F0u + exception_type * 4u;
    const gaddr function_slot = 0x8014F9E8u + exception_type * 4u;
    GVAR(uint32_t, counter) = GVAR(uint32_t, counter) + 1u;
    GVAR(uint32_t, 0x80000030u) = GVAR(uint32_t, function_slot);
    args[0] = sst1init_low_sx32(counter);
    args[1] = sst1init_low_sx32(GVAR(uint32_t, frame + 0x18u));
    s[0] = 0u;

    const uint32_t epc = GVAR(uint32_t, context + 0x128u);
    const uint32_t cause = GVAR(uint32_t, context + 0x120u);
    s[4] = sst1init_low_sx32(epc + 4u);
    s[3] = sst1init_low_sx32(epc);
    r2 = sst1init_low_sx32(cause & 0x80000000u);

    if (cause & 0x80000000u) {
        args[0] = s[3];
        args[1] = s[2];
        sst1init_low_call_at(0x800F8F98u, 0x800F913Cu, r2, frame,
                             args, s, 0, 0u, &call_result);
        s[4] = call_result.v0_64;
        r2 = call_result.v0_64;
        if ((uint32_t)s[4] == 0u) {
            s[0] = sst1init_low_sx32(2u);
        } else {
            s[3] = sst1init_low_sx32(epc + 4u);
        }
    }

    if ((uint32_t)s[0] == 0u) {
        const gaddr instruction_pc = (gaddr)s[3];
        const uint32_t instruction = GVAR(uint32_t, instruction_pc);
        const uint32_t opcode = instruction >> 26;
        const uint32_t flags = GVAR(uint32_t, 0x8021D290u);
        if (opcode != 17u && opcode != 19u) {
            s[0] = sst1init_low_sx32(1u);
        } else if (exception_type != 1u && exception_type != 5u) {
            if (flags & 0x20u) {
                s[0] = sst1init_low_sx32(3u);
            } else if (exception_type == 3u && opcode == 17u &&
                       (instruction & 0xFFE0003Fu) == 0x46000003u) {
                const uint32_t destination = (instruction >> 6) & 31u;
                const uint32_t source = (instruction >> 11) & 31u;
                const uint32_t value = GVAR(uint32_t, context + 0x130u + source * 8u);
                GVAR(uint32_t, context + 0x130u + destination * 8u) = value;
                s[0] = 0u;
                goto finish_907c;
            }
        }
    }

    if ((uint32_t)s[0] == 0u) {
        const gaddr instruction_pc = (gaddr)s[3];
        const uint32_t instruction = GVAR(uint32_t, instruction_pc);
        const uint32_t opcode = instruction >> 26;
        if (opcode == 17u) {
            uint32_t rows = GVAR(uint32_t, 0x8014FA8Cu);
            gaddr row = 0x8014FA8Cu;
            const uint32_t format = (instruction >> 21) & 31u;
            const uint32_t function = instruction & 63u;
            uint32_t target = 0;
            while (rows) {
                if (GVAR(uint32_t, row + 8u) == format &&
                    GVAR(uint32_t, row + 12u) == function) {
                    target = GVAR(uint32_t, row + 4u);
                    break;
                }
                --rows; row += 0x10u;
            }
            if (!rows || !target) {
                s[0] = sst1init_low_sx32(1u);
            } else {
                args[0] = s[2];
                args[1] = sst1init_low_sx32((instruction >> 6) & 31u);
                args[2] = sst1init_low_sx32((instruction >> 11) & 31u);
                args[3] = sst1init_low_sx32((instruction >> 16) & 31u);
                s[1] = sst1init_low_sx32(1u);
                r2 = sst1init_low_sx32(target);
                sst1init_low_call_at(target, 0x800F92ACu, r2, frame,
                                     args, s, 0, 0u, &call_result);
                s[0] = (uint32_t)call_result.v0_64 ? sst1init_low_sx32(3u) : 0u;
                r2 = call_result.v0_64;
            }
        } else if (opcode == 19u) {
            uint32_t rows = GVAR(uint32_t, 0x8014FB1Cu);
            gaddr row = 0x8014FB1Cu;
            const uint32_t function = instruction & 63u;
            uint32_t target = 0;
            while (rows) {
                if (GVAR(uint32_t, row + 12u) == function) {
                    target = GVAR(uint32_t, row + 4u);
                    break;
                }
                --rows; row += 0x10u;
            }
            if (!rows || !target) {
                s[0] = sst1init_low_sx32(1u);
            } else {
                const uint32_t stack_words[2] = {
                    (instruction >> 16) & 31u,
                    (instruction >> 21) & 31u
                };
                args[0] = s[2];
                args[1] = sst1init_low_sx32(GVAR(uint32_t, row + 8u));
                args[2] = sst1init_low_sx32((instruction >> 6) & 31u);
                args[3] = sst1init_low_sx32((instruction >> 11) & 31u);
                s[1] = sst1init_low_sx32(1u);
                r2 = sst1init_low_sx32(stack_words[1]);
                sst1init_low_call_at(target, 0x800F92E8u, r2, frame,
                                     args, s, stack_words, 2u, &call_result);
                s[0] = (uint32_t)call_result.v0_64 ? sst1init_low_sx32(3u) : 0u;
                r2 = call_result.v0_64;
            }
        } else {
            s[0] = sst1init_low_sx32(1u);
        }
    }

    if ((uint32_t)s[0] != 0u) {
        const gaddr globals = GVAR(uint32_t, frame + 0x18u);
        const uint32_t descriptor = GVAR(uint32_t, globals + 0x1Cu);
        s[0] = sst1init_low_sx32(descriptor);
        uint32_t callback;
        if (!descriptor) {
            const gaddr slot = 0x8014F9E8u + exception_type * 4u;
            args[0] = s[2];
            args[1] = sst1init_low_sx32(GVAR(uint32_t, slot));
            r2 = sst1init_low_sx32(slot);
            gdl_guest_call_state return_state;
            sst1init_low_call_at_state(0x800F8998u, 0x800F937Cu, r2, frame,
                                       args, s, 0, 0u, &call_result, &return_state);
            r2 = call_result.v0_64;
            callback = gdl_guest_load32_after_call(0x800F937Cu, s[0] + 0x18u, &return_state);
        } else {
            callback = gdl_guest_load32_checked(0x800F937Cu, (gaddr)(s[0] + 0x18u));
        }
        s[0] = sst1init_low_sx32(callback);
        if (callback) {
            s[0] = sst1init_low_sx32(callback);
            args[0] = 0u;
            r2 = sst1init_low_sx32(0x80000000u);
            sst1init_low_call_at(0x800110A8u, 0x800F9390u, r2, frame,
                                 args, s, 0, 0u, &call_result);
            r2 = call_result.v0_64;
            args[0] = s[2];
            sst1init_low_call_at(callback, 0x800F9398u, r2, frame,
                                 args, s, 0, 0u, &call_result);
            r2 = call_result.v0_64;
        } else {
            const gaddr slot = 0x8014F9E8u + exception_type * 4u;
            args[0] = s[2];
            args[1] = sst1init_low_sx32(GVAR(uint32_t, slot));
            r2 = sst1init_low_sx32(slot);
            sst1init_low_call_at(0x800F8998u, 0x800F93B8u, r2, frame,
                                 args, s, 0, 0u, &call_result);
            r2 = call_result.v0_64;
        }
    }

finish_907c:
    if (GVAR(uint32_t, context + 0x100u) & 4u)
        GVAR(uint32_t, context + 0x2F0u) = (uint32_t)s[4];
    else
        GVAR(uint32_t, context + 0x298u) = (uint32_t)s[4];
    GVAR(uint32_t, context + 0x128u) = (uint32_t)s[4];
    const gaddr globals = GVAR(uint32_t, frame + 0x18u);
    GVAR(uint32_t, globals + 0x30u) = 0u;
    gdl_guest_gpr_out_set(31u, sst1init_low_sx32(GVAR(uint32_t, frame + 0x38u)));
    for (uint32_t i = 0; i < 6u; ++i)
        gdl_guest_gpr_out_set(16u + i, sst1init_low_sx32(GVAR(uint32_t, frame + 0x20u + i * 4u)));
    gdl_guest_frame_release();
}

/* 0x800F8CB0: execute the caller's REGIMM branch word in the six-word
 * stack thunk. Keep the patched code and cache helper callsites observable. */
uint32_t sst1init_low_800f8cb0(gaddr instruction_pc, uint32_t source_value)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    const uint64_t saved_s0 = gdl_guest_gpr_read64(16u);
    const uint64_t saved_s1 = gdl_guest_gpr_read64(17u);
    const uint64_t saved_ra = gdl_guest_gpr_read64(31u);
    const uint64_t source_s1 = sst1init_low_sx32(source_value);
    const gaddr frame = gdl_guest_frame(0x38u);
    const gaddr code = frame + 0x10u;

    GVAR(uint32_t, frame + 0x28u) = (uint32_t)saved_s0;
    GVAR(uint32_t, frame + 0x2Cu) = (uint32_t)saved_s1;
    GVAR(uint32_t, frame + 0x30u) = (uint32_t)saved_ra;
    for (uint32_t word = 0; word < 6u; ++word)
        GVAR(uint32_t, code + word * 4u) = GVAR(uint32_t, 0x8014FB6Cu + word * 4u);

    const uint32_t instruction = GVAR(uint32_t, instruction_pc);
    const uint32_t first_word = GVAR(uint32_t, code) | 0x00800000u |
                                (instruction & 0xFC1F0000u);
    GVAR(uint32_t, code) = first_word;

    gdl_guest_regs flush = { 0 };
    flush.a[0] = code;
    flush.a[1] = 0x18u;
    flush.use_s0_64 = 1u;
    flush.s0_64 = sst1init_low_sx32(code);
    flush.use_s1_64 = 1u;
    flush.s1_64 = source_s1;
    gdl_guest_call_at(0x800C8A6Cu, &flush,
                      (uint64_t)(int64_t)(int32_t)first_word,
                      0x800F8D2Cu, frame);
    /* The raw JAL's delay slot installs this word after the first cache call. */
    GVAR(uint32_t, code) = first_word;

    gdl_guest_regs invalidate = { 0 };
    invalidate.a[0] = (uint32_t)flush.s0_64;
    invalidate.a[1] = 0x18u;
    invalidate.use_s0_64 = 1u;
    invalidate.s0_64 = flush.s0_64;
    invalidate.use_s1_64 = 1u;
    invalidate.s1_64 = source_s1;
    gdl_guest_call_at(0x800C8A24u, &invalidate, flush.v0_64,
                      0x800F8D38u, frame);

    gdl_guest_regs thunk = { 0 };
    thunk.a[0] = source_value;
    thunk.use_s0_64 = 1u;
    thunk.s0_64 = invalidate.s0_64;
    thunk.use_s1_64 = 1u;
    thunk.s1_64 = invalidate.s1_64;
    gdl_guest_call_at(code, &thunk, invalidate.v0_64, 0x800F8D40u, frame);

    const uint32_t result = thunk.v0;
    gdl_guest_frame_release();
    gdl_guest_gpr_out_set(16u, sst1init_low_sx32((uint32_t)saved_s0));
    gdl_guest_gpr_out_set(17u, sst1init_low_sx32((uint32_t)saved_s1));
    gdl_guest_gpr_out_set(31u, sst1init_low_sx32((uint32_t)saved_ra));
    return result;
}

/* One raw JAL from 0x800F8998 with its live A0-A3, V0, V1 and S0-S5. */
static void sst1init_low_8998_call(gaddr target, gaddr return_pc, uint64_t entry_r2,
                                   uint64_t entry_v1, gaddr frame, uint64_t args[4],
                                   uint64_t s[6], gdl_guest_regs *result)
{
    gdl_guest_regs call = {0};
    for (uint32_t i = 0; i < 4u; ++i) {
        call.a[i] = (uint32_t)args[i];
        call.a64[i] = args[i];
    }
    call.a64_mask = 15u;
    call.capture_a64 = 1u;
    call.use_entry_v1 = 1u;
    call.entry_v1_64 = entry_v1;
    call.use_s0_64 = call.use_s1_64 = call.use_s2_64 = 1u;
    call.use_s3_64 = call.use_s4_64 = call.use_s5_64 = 1u;
    call.s0_64 = s[0]; call.s1_64 = s[1]; call.s2_64 = s[2];
    call.s3_64 = s[3]; call.s4_64 = s[4]; call.s5_64 = s[5];

    gdl_guest_call_at(target, &call, entry_r2, return_pc, frame);
    for (uint32_t i = 0; i < 4u; ++i) args[i] = call.a64[i];
    s[0] = call.s0_64; s[1] = call.s1_64; s[2] = call.s2_64;
    s[3] = call.s3_64; s[4] = call.s4_64; s[5] = call.s5_64;
    *result = call;
}

/* 0x800F8998: publish an exception context to the fatal-error record and leave
 * through the exception-return path.  The record at 0x80000404 receives the
 * code, the 31 saved general registers (context+8, stride 8), the saved Cause
 * (context+0x120), EPC (context+0x128), three further context words, the heap
 * base, the current break and the Cause-selected vector entry.  The
 * exception return at 0x8001169C does not come back in the game; if it did,
 * the original's epilogue simply returns its R2. */
uint64_t sst1init_low_800f8998(gaddr context, uint32_t code)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    const gaddr record = 0x80000404u;
    const uint64_t context64 = gdl_guest_gpr_read64(4u);
    uint64_t s[6] = {
        sst1init_low_sx32(record), context64, gdl_guest_gpr_read64(5u),
        gdl_guest_gpr_read64(19u), gdl_guest_gpr_read64(20u), gdl_guest_gpr_read64(21u),
    };
    uint64_t args[4] = { 0u, 0u, gdl_guest_gpr_read64(6u), gdl_guest_gpr_read64(7u) };
    gdl_guest_regs result;

    const uint64_t saved_s0 = gdl_guest_gpr_read64(16u);
    const uint64_t saved_s1 = gdl_guest_gpr_read64(17u);
    const uint64_t saved_s2 = gdl_guest_gpr_read64(18u);
    const uint64_t saved_ra = gdl_guest_gpr_read64(31u);
    const gaddr frame = gdl_guest_frame(0x20u);
    GVAR(uint32_t, frame + 0x14u) = (uint32_t)saved_s1;
    GVAR(uint32_t, frame + 0x18u) = (uint32_t)saved_s2;
    GVAR(uint32_t, frame + 0x10u) = (uint32_t)saved_s0;
    GVAR(uint32_t, frame + 0x1Cu) = (uint32_t)saved_ra;

    /* Registers r1..r31: the context keeps them as 64-bit slots. */
    for (uint32_t reg = 1u; reg < 32u; ++reg)
        GVAR(uint32_t, record + 0x70u + reg * 4u) =
            gdl_guest_load32_checked(0x800F89CCu, (gaddr)(context64 + reg * 8u));
    GVAR(uint32_t, record + 0x70u) = 0u;                       /* r0 */

    GVAR(uint32_t, record + 0xF0u) =
        gdl_guest_load32_checked(0x800F89E8u, (gaddr)(context64 + 0x120u));   /* Cause */
    const uint32_t word_e8 = gdl_guest_load32_checked(0x800F89F0u, (gaddr)(context64 + 0xE8u));
    const uint32_t heap_base = GVAR(uint32_t, 0x80000024u);
    GVAR(uint32_t, record + 0x58u) = heap_base;
    GVAR(uint32_t, record + 0x54u) = word_e8;
    /* OsStackSize(0): current break. */
    args[0] = 0u;
    args[1] = 32u;                                            /* loop counter left in A1 */
    sst1init_low_8998_call(0x800CE444u, 0x800F8A0Cu, sst1init_low_sx32(heap_base),
                           sst1init_low_sx32(word_e8), frame, args, s, &result);

    /* OsStackSize saved S0/S1 with SW and restored them with LW: later context
     * loads use that returned S1. */
    const uint32_t word_e8_again = GVAR(uint32_t, record + 0x54u);
    GVAR(uint32_t, record + 0x5Cu) = (uint32_t)result.v0_64;
    GVAR(uint32_t, record + 0x60u) = word_e8_again;
    GVAR(uint32_t, record + 0xF4u) = gdl_guest_load32_checked(0x800F8A18u, (gaddr)(s[1] + 0x118u));
    GVAR(uint32_t, record + 0x68u) = gdl_guest_load32_checked(0x800F8A20u, (gaddr)(s[1] + 0x128u)); /* EPC */
    const uint32_t word_100 = gdl_guest_load32_checked(0x800F8A28u, (gaddr)(s[1] + 0x100u));
    GVAR(uint32_t, record) = code;
    GVAR(uint32_t, record + 0x6Cu) = word_100;

    /* Vector-table entry for Cause; the helper stores its index + 0x27 at
     * record+0x64 and leaves the index in A0 for the exception return. */
    args[0] = sst1init_low_sx32(gdl_guest_load32_checked(0x800F8A38u, (gaddr)(s[1] + 0x120u)));
    args[1] = sst1init_low_sx32(record + 0x64u);
    sst1init_low_8998_call(0x800DB038u, 0x800F8A44u, sst1init_low_sx32(word_100),
                           sst1init_low_sx32(word_e8_again), frame, args, s, &result);

    sst1init_low_8998_call(0x8001169Cu, 0x800F8A4Cu, result.v0_64,
                           sst1init_low_sx32(result.v1), frame, args, s, &result);
    gdl_guest_frame_release();
    return result.v0_64;
}

/* ---- 0x800F94C0 / 0x800F9900: the Glide library's own printf engine ----
 * Output goes either to a callback, called as output(handle, bytes, count) and
 * failing when it returns a negative value, or (output == 0) into the buffer
 * `handle`, of which at most `limit` bytes are used. */
#define SST_FMT_MEMCPY     0x800CD7F4u
#define SST_FMT_STRLEN     0x8011C110u
#define SST_FMT_ZERO       0x8014FBE8u /* "0" */
#define SST_FMT_SPACE      0x8014FBECu /* " " */

enum {
    SST_FMT_LEFT = 0x002u,      /* '-' */
    SST_FMT_PLUS = 0x004u,      /* '+' */
    SST_FMT_BLANK = 0x008u,     /* ' ' */
    SST_FMT_ALT = 0x010u,       /* '#' */
    SST_FMT_PRECISION = 0x020u, /* '.' */
    SST_FMT_ZEROPAD = 0x040u,   /* '0' */
    SST_FMT_SHORT = 0x080u,     /* 'h' */
    SST_FMT_LONG = 0x100u,      /* 'l' */
    SST_FMT_LONGLONG = 0x200u,  /* 'L' */
    SST_FMT_ESCAPE = 0x400u     /* 'a': emit the field wrapped in "%%" */
};

static int32_t sst_fmt_strlen(gaddr text)
{
    return (int32_t)gdl_call_i4(SST_FMT_STRLEN, text, 0u, 0u, 0u);
}

static void sst_fmt_memcpy(gaddr destination, gaddr source, int32_t count)
{
    (void)gdl_call_i4(SST_FMT_MEMCPY, destination, source, (uint32_t)count, 0u);
}

static int32_t sst_fmt_put(gaddr output, gaddr handle, gaddr bytes, int32_t count)
{
    return (int32_t)gdl_call_i4(output, handle, bytes, (uint32_t)count, 0u);
}

/* 0x800F94C0: emit one converted field: prefix (sign or 0x), padding to the
 * field width, precision zeros, the text, and trailing blanks when left
 * justified.  Returns the number of bytes produced, -1 when the callback
 * fails.  In buffer mode a full buffer ends the field early and the count so
 * far is returned (0 when it is full before a zero-padded field's prefix). */
int32_t sst1init_low_800f94c0(gaddr text, int32_t length, uint32_t flags, int32_t zeros,
                              int32_t padding, gaddr prefix, gaddr output, gaddr handle,
                              int32_t limit)
{
    GDL_SAVED_OWN(0x40FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 fp (saved_width_own.py) */
    static const uint32_t saved_regs[10] = { 16u, 17u, 18u, 19u, 20u, 21u, 22u, 23u, 30u, 31u };
    uint32_t saved[10];
    for (uint32_t i = 0; i < 10u; ++i) saved[i] = (uint32_t)gdl_guest_gpr_read64(saved_regs[i]);
    const gaddr frame = gdl_guest_frame(0xC0u);
    for (uint32_t i = 0; i < 10u; ++i) GVAR(uint32_t, frame + 0x98u + i * 4u) = saved[i];
    GVAR(uint32_t, frame + 0xC0u) = text;
    GVAR(uint32_t, frame + 0xC4u) = (uint32_t)length;
    GVAR(uint32_t, frame + 0xC8u) = flags;
    GVAR(uint32_t, frame + 0xCCu) = (uint32_t)zeros;

    int32_t count = 0;
    int32_t result;

    if (flags & SST_FMT_ESCAPE) {
        if (output == 0u) { result = 0; goto done; }
        const gaddr escaped = frame + 0x10u;
        GVAR(uint8_t, escaped) = '%';
        GVAR(uint8_t, escaped + 1u) = '%';
        sst_fmt_memcpy(escaped + 2u, text, length);
        const gaddr tail = escaped + 2u + (uint32_t)length;
        GVAR(uint8_t, tail) = '%';
        GVAR(uint8_t, tail + 1u) = '%';
        GVAR(uint8_t, tail + 2u) = 0u;
        result = sst_fmt_put(output, handle, escaped, (int32_t)(tail + 2u - escaped)) < 0 ? -1 : 0;
        goto done;
    }

    const int32_t prefix_length = prefix != 0u ? sst_fmt_strlen(prefix) : 0;
    int prefix_pending = prefix != 0u;

    if (padding != 0 && !(flags & SST_FMT_LEFT)) {
        /* Zero padding goes after the prefix, blank padding before it. */
        if (prefix != 0u && (flags & SST_FMT_ZEROPAD)) {
            if (output != 0u) {
                if (sst_fmt_put(output, handle, prefix, prefix_length) < 0) { result = -1; goto done; }
                count = prefix_length;
            } else {
                if (!(count < limit)) { result = 0; goto done; }
                const int32_t n = limit < prefix_length ? limit : prefix_length;
                sst_fmt_memcpy(handle, prefix, n);
                handle += (uint32_t)n;
                count = n;
            }
        }
        if (padding > 0) {
            GVAR(uint32_t, frame + 0x90u) = flags & SST_FMT_ZEROPAD;
            for (int32_t i = 0; i < padding; ++i) {
                const gaddr pad = GVAR(uint32_t, frame + 0x90u) ? SST_FMT_ZERO : SST_FMT_SPACE;
                if (output != 0u) {
                    if (sst_fmt_put(output, handle, pad, 1) < 0) { result = -1; goto done; }
                    count = (int32_t)((uint32_t)count + 1u);
                } else {
                    if (!(count < limit)) { result = count; goto done; }
                    const int32_t room = (int32_t)((uint32_t)limit - (uint32_t)count);
                    const int32_t n = room > 0 ? 1 : room;
                    sst_fmt_memcpy(handle, pad, n);
                    handle += (uint32_t)n;
                    count = (int32_t)((uint32_t)count + (uint32_t)n);
                }
            }
        }
        prefix_pending = prefix != 0u && !(flags & SST_FMT_ZEROPAD);
    }

    if (prefix_pending) {
        if (output != 0u) {
            if (sst_fmt_put(output, handle, prefix, prefix_length) < 0) { result = -1; goto done; }
            count = (int32_t)((uint32_t)count + (uint32_t)prefix_length);
        } else {
            if (!(count < limit)) { result = count; goto done; }
            const int32_t room = (int32_t)((uint32_t)limit - (uint32_t)count);
            const int32_t n = room < prefix_length ? room : prefix_length;
            sst_fmt_memcpy(handle, prefix, n);
            handle += (uint32_t)n;
            count = (int32_t)((uint32_t)count + (uint32_t)n);
        }
    }

    /* Precision zeros, then the text itself. */
    for (int32_t i = 0; i < zeros; ++i) {
        if (output != 0u) {
            if (sst_fmt_put(output, handle, SST_FMT_ZERO, 1) < 0) { result = -1; goto done; }
            count = (int32_t)((uint32_t)count + 1u);
        } else {
            if (!(count < limit)) { result = count; goto done; }
            const int32_t room = (int32_t)((uint32_t)limit - (uint32_t)count);
            const int32_t n = room > 0 ? 1 : room;
            sst_fmt_memcpy(handle, SST_FMT_ZERO, n);
            handle += (uint32_t)n;
            count = (int32_t)((uint32_t)count + (uint32_t)n);
        }
    }
    if (output != 0u) {
        if (sst_fmt_put(output, handle, text, length) < 0) { result = -1; goto done; }
        count = (int32_t)((uint32_t)count + (uint32_t)length);
    } else {
        if (!(count < limit)) { result = count; goto done; }
        const int32_t room = (int32_t)((uint32_t)limit - (uint32_t)count);
        const int32_t n = room < length ? room : length;
        sst_fmt_memcpy(handle, text, n);
        handle += (uint32_t)n;
        count = (int32_t)((uint32_t)count + (uint32_t)n);
    }

    /* Trailing blanks of a left-justified field. */
    if (padding != 0 && (flags & SST_FMT_LEFT)) {
        for (int32_t i = 0; i < padding; ++i) {
            if (output != 0u) {
                if (sst_fmt_put(output, handle, SST_FMT_SPACE, 1) < 0) { result = -1; goto done; }
                count = (int32_t)((uint32_t)count + 1u);
            } else {
                if (!(count < limit)) break;
                const int32_t room = (int32_t)((uint32_t)limit - (uint32_t)count);
                const int32_t n = room > 0 ? 1 : room;
                sst_fmt_memcpy(handle, SST_FMT_SPACE, n);
                handle += (uint32_t)n;
                count = (int32_t)((uint32_t)count + (uint32_t)n);
            }
        }
    }
    result = count;

done:
    gdl_guest_frame_release();
    return result;
}

#define SST_FMT_FIELD       0x800F94C0u
#define SST_FMT_SHORT_TEXT  0x801180D4u /* (buffer, (short)value, conversion) */
#define SST_FMT_LONG_TEXT   0x80117C90u /* (buffer, -, low, high, conversion) */
#define SST_FMT_INT_TEXT    0x80117F48u /* (buffer, value, conversion) */
#define SST_FMT_FLOAT_TEXT  0x80118B70u /* (reent, buffer, bits, precision, width, conversion, alt) */
#define SST_FMT_IMPURE      0x8021D2B4u
#define SST_FMT_MINUS       0x8014FBF0u /* "-" */
#define SST_FMT_PLUS_SIGN   0x8014FBF4u /* "+" */
#define SST_FMT_HEX_LOWER   0x8014FBF8u /* "0x" */
#define SST_FMT_HEX_UPPER   0x8014FBFCu /* "0X" */
#define SST_FMT_NULL_TEXT   0x8014FC00u /* "{null}" */
#define SST_FMT_EMPTY       0x8014FC08u /* "" */
#define SST_FMT_PERCENT     0x8014FC0Cu /* "%" */
#define SST_FMT_IN_SPEC     0x001u      /* a percent sign was read: parsing a conversion */

/* The formatter keeps its state in its frame: the four argument homes, the
 * running count, and the last integer argument. */
#define SST_FMT_OUTPUT(f)   GVAR(uint32_t, (f) + 0xF0u)
#define SST_FMT_HANDLE(f)   GVAR(uint32_t, (f) + 0xF4u)
#define SST_FMT_LIMIT(f)    GVAR(int32_t, (f) + 0xF8u)
#define SST_FMT_CURSOR(f)   GVAR(uint32_t, (f) + 0xFCu)
#define SST_FMT_COUNT(f)    GVAR(int32_t, (f) + 0xACu)
#define SST_FMT_VALUE(f)    GVAR(uint32_t, (f) + 0xB0u)
#define SST_FMT_VALUE_LO(f) GVAR(uint32_t, (f) + 0xB8u)
#define SST_FMT_VALUE_HI(f) GVAR(uint32_t, (f) + 0xBCu)

static uint32_t sst_fmt_next_u32(gaddr *cursor)
{
    const gaddr aligned = (*cursor + 3u) & ~3u;
    *cursor = aligned + 4u;
    return GVAR(uint32_t, aligned);
}

/* Call 0x800F94C0 for one field; the output, handle and remaining room come
 * from the frame. */
static int32_t sst_fmt_field(gaddr frame, gaddr text, int32_t length, uint32_t flags,
                             int32_t zeros, int32_t padding, gaddr prefix)
{
    gdl_guest_regs field = { { text, (uint32_t)length, flags, (uint32_t)zeros } };
    field.stack[0] = (uint32_t)padding;
    field.stack[1] = prefix;
    field.stack[2] = SST_FMT_OUTPUT(frame);
    field.stack[3] = SST_FMT_HANDLE(frame);
    field.stack[4] = (uint32_t)SST_FMT_LIMIT(frame) - (uint32_t)SST_FMT_COUNT(frame);
    field.stack_words = 5u;
    gdl_guest_call(SST_FMT_FIELD, &field);
    return (int32_t)field.v0;
}

/* 0x800F9900: format `format` with the argument words at `arguments`.  With
 * an output callback every literal run and field goes to output(handle, ...);
 * otherwise into the buffer `handle` of `capacity` bytes, always terminated.
 * Returns the number of bytes produced, or -1 when the callback fails.  As in
 * the original, literal text sent to a callback is not counted, a NUL inside a
 * conversion restarts literal scanning after it, and 'a' prints like 'x'
 * wrapped in "%%" (callback only).  Conversions: d i o u x X a, e f g E F G,
 * s c p n %, with flags - + space # 0, width and precision (also '*') and the
 * size letters h l L. */
int32_t sst1init_low_800f9900(gaddr output, gaddr handle, int32_t capacity, gaddr format,
                              gaddr arguments)
{
    GDL_SAVED_OWN(0x40FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 fp (saved_width_own.py) */
    static const uint32_t saved_regs[10] = { 16u, 17u, 18u, 19u, 20u, 21u, 22u, 23u, 30u, 31u };
    uint32_t saved[10];
    for (uint32_t i = 0; i < 10u; ++i) saved[i] = (uint32_t)gdl_guest_gpr_read64(saved_regs[i]);
    const uint64_t saved_f20 = gdl_guest_fpr_read64(20u);
    const gaddr frame = gdl_guest_frame(0xF0u);
    for (uint32_t i = 0; i < 10u; ++i) GVAR(uint32_t, frame + 0xC0u + i * 4u) = saved[i];
    GVAR(uint64_t, frame + 0xE8u) = saved_f20;
    SST_FMT_OUTPUT(frame) = output;
    SST_FMT_HANDLE(frame) = handle;
    SST_FMT_LIMIT(frame) = capacity;
    SST_FMT_CURSOR(frame) = format;
    SST_FMT_COUNT(frame) = 0;
    SST_FMT_VALUE(frame) = 0u;
    SST_FMT_VALUE_LO(frame) = 0u;
    SST_FMT_VALUE_HI(frame) = 0u;

    const gaddr text_buffer = frame + 0x28u;
    gaddr args = arguments;
    uint32_t flags = 0u;
    int32_t width = 0;
    int32_t precision = -1;
    int32_t result;

    if (output == 0u) {
        /* Keep one byte of the buffer for the terminator. */
        SST_FMT_LIMIT(frame) = (int32_t)((uint32_t)capacity - 1u);
        if (!(SST_FMT_COUNT(frame) < SST_FMT_LIMIT(frame))) goto finish;
    }

    for (;;) {
        if (flags == 0u) {
            /* Literal text up to the next percent sign. */
            const gaddr start = SST_FMT_CURSOR(frame);
            gaddr scan = start;
            if (GVAR(int8_t, scan) != 0)
                while (GVAR(int8_t, scan) != '%') {
                    ++scan;
                    if (GVAR(int8_t, scan) == 0) break;
                }
            int32_t run = (int32_t)(scan - start);
            if (run != 0) {
                if (output != 0u) {
                    if (sst_fmt_put(output, SST_FMT_HANDLE(frame), start, run) < 0) {
                        result = -1;
                        goto leave;
                    }
                } else {
                    const int32_t room = (int32_t)((uint32_t)SST_FMT_LIMIT(frame) -
                                                   (uint32_t)SST_FMT_COUNT(frame));
                    if (room < run) run = room;
                    sst_fmt_memcpy(SST_FMT_HANDLE(frame), start, run);
                    SST_FMT_HANDLE(frame) += (uint32_t)run;
                    SST_FMT_COUNT(frame) = (int32_t)((uint32_t)SST_FMT_COUNT(frame) + (uint32_t)run);
                }
            }
            flags |= SST_FMT_IN_SPEC;
            if (GVAR(int8_t, scan) == 0) goto finish;
            SST_FMT_CURSOR(frame) = scan + 1u;
        }

        const int32_t ch = GVAR(int8_t, SST_FMT_CURSOR(frame));
        SST_FMT_CURSOR(frame) += 1u;
        gaddr field_text = 0u, prefix = 0u;
        int32_t field_length = 0, zeros = 0, padding = 0;
        uint32_t field_flags = flags;

        switch ((uint32_t)ch < 0x79u ? ch : -1) {
        case '-': flags |= SST_FMT_LEFT; goto next;
        case '+': flags |= SST_FMT_PLUS; goto next;
        case ' ': flags |= SST_FMT_BLANK; goto next;
        case '#': flags |= SST_FMT_ALT; goto next;
        case '.': flags |= SST_FMT_PRECISION; precision = 0; goto next;
        case '0':
            if (width == 0 && !(flags & SST_FMT_PRECISION)) {
                flags |= SST_FMT_ZEROPAD;
                goto next;
            }
            /* fall through: a digit of the width or precision */
        case '1': case '2': case '3': case '4': case '5':
        case '6': case '7': case '8': case '9':
            if (flags & SST_FMT_PRECISION)
                precision = (int32_t)((uint32_t)precision * 10u + (uint32_t)ch - '0');
            else
                width = (int32_t)((uint32_t)width * 10u + (uint32_t)ch - '0');
            goto next;
        case '*':
            if (flags & SST_FMT_PRECISION) {
                precision = (int32_t)sst_fmt_next_u32(&args);
            } else {
                width = (int32_t)sst_fmt_next_u32(&args);
                if (width < 0) {
                    flags |= SST_FMT_LEFT;
                    width = (int32_t)(0u - (uint32_t)width);
                }
            }
            goto next;
        case 'h': flags |= SST_FMT_SHORT; goto next;
        case 'l': flags |= SST_FMT_LONG; goto next;
        case 'L': flags |= SST_FMT_LONGLONG; goto next;

        case 'a':
            flags |= SST_FMT_ESCAPE;
            /* fall through: printed as x */
        case 'd': case 'i': case 'o': case 'u': case 'x': case 'X': {
            int32_t sign;
            if (flags & SST_FMT_LONGLONG) {
                const gaddr aligned = (args + 7u) & ~7u;
                args = aligned + 8u;
                SST_FMT_VALUE_LO(frame) = GVAR(uint32_t, aligned);
                SST_FMT_VALUE_HI(frame) = GVAR(uint32_t, aligned + 4u);
                const int32_t high = (int32_t)SST_FMT_VALUE_HI(frame);
                sign = (high > 0 || (high == 0 && SST_FMT_VALUE_LO(frame) != 0u)) ? 1 : 0;
                if (high < 0) sign -= 1;
            } else {
                SST_FMT_VALUE(frame) = sst_fmt_next_u32(&args);
                const int32_t value = (int32_t)SST_FMT_VALUE(frame);
                sign = (value > 0 ? 1 : 0) - (int32_t)((uint32_t)value >> 31);
            }
            if (precision != -1) flags &= ~(uint32_t)SST_FMT_ZEROPAD;
            if (precision == -1) precision = 1;
            int32_t conversion = (int32_t)GVAR(uint8_t, SST_FMT_CURSOR(frame) - 1u);
            if ((int8_t)conversion == 'a') conversion = 'x';
            if (precision == 0 && sign == 0) goto reset;     /* "%.0d" of zero prints nothing */

            if (flags & SST_FMT_SHORT) {
                field_text = gdl_call_i4(SST_FMT_SHORT_TEXT, text_buffer,
                                         (uint32_t)(int32_t)(int16_t)SST_FMT_VALUE(frame),
                                         (uint32_t)(int32_t)(int8_t)conversion, 0u);
            } else if (flags & SST_FMT_LONGLONG) {
                gdl_guest_regs text = { { text_buffer, 0u, SST_FMT_VALUE_LO(frame),
                                          SST_FMT_VALUE_HI(frame) } };
                text.stack[0] = (uint32_t)(int32_t)(int8_t)conversion;
                text.stack_words = 1u;
                gdl_guest_call(SST_FMT_LONG_TEXT, &text);
                field_text = text.v0;
            } else {
                field_text = gdl_call_i4(SST_FMT_INT_TEXT, text_buffer, SST_FMT_VALUE(frame),
                                         (uint32_t)(int32_t)(int8_t)conversion, 0u);
            }
            field_length = field_text != 0u ? sst_fmt_strlen(field_text) : 0;
            zeros = field_length < precision ? precision - field_length : 0;
            padding = field_length + zeros < width ? width - field_length - zeros : 0;
            if ((int8_t)conversion == 'd' || (int8_t)conversion == 'i') {
                if (sign < 0) prefix = SST_FMT_MINUS;
                else if (flags & SST_FMT_PLUS) prefix = SST_FMT_PLUS_SIGN;
                else if (flags & SST_FMT_BLANK) prefix = SST_FMT_SPACE;
            } else if (flags & SST_FMT_ALT) {
                if ((int8_t)conversion == 'o') prefix = SST_FMT_ZERO;
                else if ((int8_t)conversion == 'x') prefix = SST_FMT_HEX_LOWER;
                else if ((int8_t)conversion == 'X') prefix = SST_FMT_HEX_UPPER;
            }
            if (padding != 0 && prefix != 0u) padding -= sst_fmt_strlen(prefix);
            field_flags = flags;
            break;
        }

        case 'E': case 'F': case 'G': case 'e': case 'f': case 'g': {
            const uint32_t bits = sst_fmt_next_u32(&args);
            const int32_t conversion = GVAR(int8_t, SST_FMT_CURSOR(frame) - 1u);
            gdl_guest_fpr_write32(20u, bits);
            gdl_guest_regs text = { { GVAR(uint32_t, SST_FMT_IMPURE), text_buffer, bits,
                                      precision > -1 ? (uint32_t)precision : 6u } };
            text.stack[0] = (uint32_t)width;
            text.stack[1] = (uint32_t)conversion;
            text.stack[2] = flags & SST_FMT_ALT;
            text.stack_words = 3u;
            gdl_guest_call(SST_FMT_FLOAT_TEXT, &text);
            field_text = text.v0;
            field_length = field_text != 0u ? sst_fmt_strlen(field_text) : 0;
            padding = field_length < width ? width - field_length : 0;

            /* C.LT.S $f20, zero at 0x800F9E48: a NaN signals Invalid and compares
             * false; -0 is not less than zero.  Its FCC0 result (consumed by the
             * following BC1F) stays in the FP condition codes. */
            const int nan = (bits & 0x7FFFFFFFu) > 0x7F800000u;
            const int negative = !nan && (bits & 0x80000000u) && (bits & 0x7FFFFFFFu) != 0u;
            gdl_guest_fp_instruction(nan ? GDL_FP_INVALID : 0u, 0x800F9E48u);
            gdl_guest_fcc_write(0u, negative ? 1u : 0u);
            if (negative) prefix = SST_FMT_MINUS;
            else if (flags & SST_FMT_PLUS) prefix = SST_FMT_PLUS_SIGN;
            else if (flags & SST_FMT_BLANK) prefix = SST_FMT_SPACE;
            if (padding != 0 && prefix != 0u) padding -= sst_fmt_strlen(prefix);
            field_flags = flags;
            break;
        }

        case 's': {
            field_text = sst_fmt_next_u32(&args);
            if (field_text == 0u) field_text = SST_FMT_NULL_TEXT;
            const int32_t full = sst_fmt_strlen(field_text);
            field_length = precision == -1 || !(precision < full) ? full : precision;
            padding = field_length < width ? width - field_length : 0;
            prefix = SST_FMT_EMPTY;
            break;
        }
        case 'c':
            GVAR(uint8_t, frame + 0xA8u) = (uint8_t)sst_fmt_next_u32(&args);
            field_text = frame + 0xA8u;
            field_length = 1;
            padding = width < 2 ? 0 : width - 1;
            prefix = SST_FMT_EMPTY;
            break;
        case '%':
            field_text = SST_FMT_PERCENT;
            field_length = 1;
            padding = width < 2 ? 0 : width - 1;
            prefix = SST_FMT_EMPTY;
            break;
        case 'p':
            /* Eight hex digits, zero padded, after "0x"; flags and width are ignored. */
            field_text = gdl_call_i4(SST_FMT_INT_TEXT, text_buffer, sst_fmt_next_u32(&args), 'x', 0u);
            field_length = field_text != 0u ? sst_fmt_strlen(field_text) : 0;
            zeros = field_length < 8 ? 8 - field_length : 0;
            prefix = SST_FMT_HEX_LOWER;
            field_flags = SST_FMT_ZEROPAD;
            break;
        case 'n': {
            const gaddr destination = sst_fmt_next_u32(&args);
            if (flags & SST_FMT_SHORT)
                GVAR(uint16_t, destination) = (uint16_t)SST_FMT_COUNT(frame);
            else
                GVAR(int32_t, destination) = SST_FMT_COUNT(frame);
            goto reset;
        }
        case 0:
            goto reset;     /* NUL ends the conversion; scanning resumes after it */
        default:
            goto next;      /* unknown characters are skipped inside a conversion */
        }

        {
            const int32_t produced = sst_fmt_field(frame, field_text, field_length, field_flags,
                                                   zeros, padding, prefix);
            if (produced < 0) { result = -1; goto leave; }
            if (output == 0u) SST_FMT_HANDLE(frame) += (uint32_t)produced;
            SST_FMT_COUNT(frame) = (int32_t)((uint32_t)SST_FMT_COUNT(frame) + (uint32_t)produced);
        }
reset:
        flags = 0u;
        width = 0;
        precision = -1;
next:
        if (output == 0u && !(SST_FMT_COUNT(frame) < SST_FMT_LIMIT(frame))) break;
    }

finish:
    if (output == 0u) GVAR(uint8_t, SST_FMT_HANDLE(frame)) = 0u;
    result = SST_FMT_COUNT(frame);
leave:
    gdl_guest_fpr_write32(20u, (uint32_t)saved_f20);
    gdl_guest_frame_release();
    return result;
}
