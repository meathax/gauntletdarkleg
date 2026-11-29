#pragma once
#include "gdl_guest.h"
/* Register prefix of the guest variadic ABI; further arguments remain in the guest stack. */
int32_t gdl_fprintf_guest(gaddr,gaddr,uint32_t,uint32_t);
int32_t gdl_fscanf_guest(gaddr,gaddr,uint32_t,uint32_t);
