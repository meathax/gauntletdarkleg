#include "audio/dcs_interrupt_reply.h"
#include "audio/dcs_core9.h"
#include "audio/dcs_post.h"
#include "engine/gdl_engine.h"

#define W(a) GVAR(uint32_t, (a))
#define H(a) GVAR(uint16_t, (a))

#define DCS_REPLY_ARMED   0x8020E274u
#define DCS_REPLY_RESULT  0x8020E28Eu
#define DCS_REPLY_AST_ARG 0x8020E430u

static void dcs_interrupt_reply_ast(uint32_t arg1)
{
    (void)gdl_call_i4(FN_DCS_AST, 0u, arg1, 0u, 0u);
}

static void dcs_interrupt_reply_ast_and_pop(uint32_t head)
{
    (void)gdl_call_i4(FN_DCS_AST, 0u, head + 4u, 0u, 0u);

    /* The common 0x800D74AC continuation reads these after the callback. */
    uint32_t next = W(head);
    uint32_t tail = W(DCS_Q_SENT_T);
    W(DCS_Q_SENT_H) = next;
    if (tail == head)
        W(DCS_Q_SENT_T) = next;
}

static void dcs_interrupt_reply_body(void)
{
    const uint16_t status_word = gdl_hw_read16(0xA4A00018u);
    const uint16_t reply_word = gdl_hw_read16(0xA4A00016u);
    const uint16_t status_byte = (uint16_t)(status_word >> 8);
    const uint16_t selector = (uint16_t)(status_byte & 7u);

    W(0x8020E294u) = 0x004C4BA4u;
    H(0x8020E248u) = status_byte;
    H(0x8020E24Au) = reply_word;

    uint32_t head = W(DCS_Q_SENT_H);
    if (selector == 0u) {
        if (head == 0u)
            return;

        if (W(DCS_STATE) == 1u) {
            uint32_t busy = W(DCS_BUSY);
            if (busy == 0u) {
                W(DCS_BUSY) = 1u;
                H(head + 0x2Cu) = reply_word;
                return;
            }
            if (busy != 1u)
                return;

            W(DCS_BUSY) = 0u;
            H(head + 0x30u) = 1u;
            dcs_interrupt_reply_ast_and_pop(head);
            return;
        }

        H(head + 0x2Cu) = reply_word;
        H(head + 0x2Eu) = selector;
        H(head + 0x30u) = 1u;
        dcs_interrupt_reply_ast_and_pop(head);
        return;
    }

    if (selector == 1u) {
        if (head == 0u)
            return;

        uint16_t command = H(head + 0x40u);
        if (command == 0x002Au || command == 0x55D4u || command == 0x55E9u) {
            H(head + 0x2Cu) = reply_word;
            H(head + 0x2Eu) = selector;
            H(head + 0x30u) = 1u;
            dcs_interrupt_reply_ast_and_pop(head);
            return;
        }

        if (W(DCS_REPLY_ARMED) == 0u)
            return;
        H(DCS_REPLY_RESULT) = reply_word;
        dcs_interrupt_reply_ast(DCS_REPLY_AST_ARG);
        return;
    }

    if (selector <= 6u && head != 0u) {
        H(head + 0x2Cu) = reply_word;
        H(head + 0x2Eu) = selector;
        H(head + 0x30u) = 1u;
        dcs_interrupt_reply_ast_and_pop(head);
    }
}

void DcsInterruptReply(void)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    /* The original allocates 0x18 guest bytes before any AST callback. */
    (void)gdl_guest_frame(0x18u);
    dcs_interrupt_reply_body();
    gdl_guest_frame_release();
}
