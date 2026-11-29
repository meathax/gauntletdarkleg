#pragma once
#include "gdl_guest.h"
uint32_t gdl_time_adapter(gaddr);
int32_t gdl_sprintf_guest(gaddr,gaddr,uint32_t,uint32_t);
int32_t gdl_sscanf_guest(gaddr,gaddr,uint32_t,uint32_t);
