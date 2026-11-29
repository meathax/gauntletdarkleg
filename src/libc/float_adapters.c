/* Original newlib floating conversion adapters; parsing stays in the guest core. */
#include "float_adapters.h"

static double call_double(gaddr function, uint32_t a, uint32_t b, uint32_t c)
{
    gdl_guest_regs regs = {{a, b, c, 0}};
    gdl_guest_call(function, &regs);
    double result;
    __builtin_memcpy(&result, &regs.d0, sizeof result);
    return result;
}

/* 0x801218B0: supply the process reentrancy context. */
double gdl_strtod(gaddr text, gaddr endptr)
{
    return call_double(0x80120AB4u, GVAR(gaddr, G_IMPURE_PTR), text, endptr);
}

/* 0x801218DC: round the double result using the current floating-point mode. */
float gdl_strtof(gaddr text, gaddr endptr)
{
    return (float)call_double(0x801218B0u, text, endptr, 0);
}

/* 0x8011DDF8: discard the parse-end pointer. */
double gdl_atof(gaddr text)
{
    return call_double(0x801218B0u, text, 0, 0);
}

/* 0x8011DE14: single-precision convenience entry. */
float gdl_atof_float(gaddr text)
{
    gdl_guest_regs regs = {{text, 0, 0, 0}};
    gdl_guest_call(0x801218DCu, &regs);
    return gdl_bits_float(regs.f0);
}
