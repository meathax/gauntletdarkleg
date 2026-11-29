#pragma once
#include "gdl_guest.h"

/* 8011B3F4: results include both floating-point registers. The original also
 * has explicit GPR effects, including a modification to saved S0. */
void gdl_bigint_ratio_single(uint64_t numerator, uint64_t denominator,
                             uint32_t *f0_bits, uint32_t *f1_bits);
