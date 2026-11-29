/* NaN-operand rule of the native decomp link (integrator3 L24; declared in gdl_fp.h).
 * The verifier defines gdl_guest_fp_full_causes() itself (tools/decomp_verify/dv_main.c: the running test's
 * fp_full_causes).  The native build has no test: it uses the default rule (any NaN operand of an arithmetic FP
 * instruction raises Invalid), the verifier interpreter's model of the original's FP behaviour. */
#include "gdl_fp.h"
#ifdef GDL_DECOMP_LIVE_STACK
int gdl_guest_fp_full_causes(void) { return 0; }
#endif

/* gdl_guest_saved_word (L29 save-width accumulator): defined by the verifier in dv_main.c and natively in
 * runtime/decomp_link/decomp_link.cpp (r1c_lockstep, 2026-11-18). */
