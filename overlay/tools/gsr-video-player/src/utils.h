#ifndef GSR_UTILS_H
#define GSR_UTILS_H

#include <stdint.h>

double clamp_double(double value, double min, double max);
uint64_t monotonic_us(void);

#endif
