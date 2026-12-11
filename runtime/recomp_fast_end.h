#ifndef GDL_FAST_BLOCKS_V2
/* Restore the ordinary out-of-line memory helpers after a fast function. */
#undef GDL_FAST_RAM
#undef GDL_FAST_LOAD
#undef GDL_FAST_STORE
#pragma pop_macro("gdl_load8")
#pragma pop_macro("gdl_load16")
#pragma pop_macro("gdl_load32")
#pragma pop_macro("gdl_load64")
#pragma pop_macro("gdl_store8")
#pragma pop_macro("gdl_store16")
#pragma pop_macro("gdl_store32")
#pragma pop_macro("gdl_store64")
#else
/* Restore the ordinary out-of-line helpers and FP settings after a fast function. */
#undef GDL_FAST_RAM
#undef GDL_FAST_LOAD
#undef GDL_FAST_STORE
#undef GDL_COLD_BY_WIDTH
#undef GDL_COLD_PC_RAW
#undef GDL_FP_COLD
#undef GDL_FBITS
#undef GDL_TRUNC_W_S
#undef GDL_TRUNC_W_D
#undef GDL_FP_OPEN
#undef GDL_FP_VERIFY
#undef GDL_FP_PORTABLE
#undef GDL_FP_SIMPLE_LAZY
#undef GDL_FP_SIMPLE_OPEN_LAZY
#undef GDL_FP_SIMPLE_LAZY2
#undef GDL_FP_SIMPLE_OPEN_LAZY2
#undef GDL_FP_ZERO_LAZY2
#undef GDL_FP_SIMPLE_FINAL_OPEN
#undef GDL_FP_SIMPLE_FINAL_CLOSED
#undef GDL_FP_ZERO_DIRECT
#undef GDL_FP_ZERO_LAZY
#undef GDL_FP_ZERO_CLOSE
#undef GDL_FP_COMPARE
#undef GDL_FP_COMPARE_S
#undef GDL_FP_COMPARE_D
#if defined(__clang__)
#pragma float_control(pop)
#endif
#pragma pop_macro("gdl_load8")
#pragma pop_macro("gdl_load16")
#pragma pop_macro("gdl_load32")
#pragma pop_macro("gdl_load64")
#pragma pop_macro("gdl_store8")
#pragma pop_macro("gdl_store16")
#pragma pop_macro("gdl_store32")
#pragma pop_macro("gdl_store64")
#pragma pop_macro("GDL_FPR_S")
#pragma pop_macro("GDL_FPR_D")
#pragma pop_macro("GDL_FPR_U32")
#pragma pop_macro("GDL_FPR_U64")
#undef GDL_FAST_BLOCKS_V2
#endif
