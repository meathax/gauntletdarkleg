#ifndef GDL_FLOAT_CONVERSION_ADAPTERS_H
#define GDL_FLOAT_CONVERSION_ADAPTERS_H
#include "gdl_newlib.h"
double gdl_strtod(gaddr text, gaddr endptr);
float gdl_strtof(gaddr text, gaddr endptr);
double gdl_atof(gaddr text);
float gdl_atof_float(gaddr text);
#endif
