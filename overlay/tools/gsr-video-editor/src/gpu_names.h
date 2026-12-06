#ifndef GSR_GPU_NAMES_H
#define GSR_GPU_NAMES_H

#include "gpu_device.h"

#include <stddef.h>

#define GPU_NAME_MAX 256

void gpu_device_get_name(const gpu_device *gpu, char *name, size_t name_size);

#endif
