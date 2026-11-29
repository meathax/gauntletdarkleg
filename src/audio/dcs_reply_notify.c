/* Forward a non-null reply callback through the DCS AST queue. */
#include "audio/dcs_reply_notify.h"

#define W(a) GVAR(uint32_t, (a))

uint64_t DcsReplyNotify(gaddr transaction)
{
    gaddr reply = W(transaction + 0x24u);
    if (W(reply + 0x1Cu) == 0u) return 0u;

    gdl_guest_regs ast = { { 0u, 0u, 0u, 0u } };
    ast.a[0] = 0u;
    ast.a[1] = reply;
    gdl_guest_call(DCS_REPLY_NOTIFY_AST, &ast);
    return ast.v0_64;
}
