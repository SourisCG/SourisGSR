#include "cuda_loader.h"

#include <dlfcn.h>
#include <stdio.h>
#include <string.h>

bool cuda_loader_init(cuda_loader *self) {
    memset(self, 0, sizeof(*self));
    self->library = dlopen("libcuda.so.1", RTLD_NOW);
    if (!self->library) {
        self->library = dlopen("libcuda.so", RTLD_NOW);
        if (!self->library) return false;
    }

    #define LOAD(name, vsym)                                              \
        do {                                                              \
            void *p = dlsym(self->library, (vsym));                       \
            if (!p) {                                                     \
                fprintf(stderr, "cuda: missing symbol %s\n", (vsym));     \
                cuda_loader_deinit(self);                                 \
                return false;                                             \
            }                                                             \
            __extension__ *(void**)&self->name = p;                       \
        } while (0)

    LOAD(cuInit,                              "cuInit");
    LOAD(cuGetErrorString,                    "cuGetErrorString");
    LOAD(cuDeviceGetCount,                    "cuDeviceGetCount");
    LOAD(cuDeviceGet,                         "cuDeviceGet");
    LOAD(cuDeviceGetPCIBusId,                 "cuDeviceGetPCIBusId");
    LOAD(cuCtxPushCurrent,                    "cuCtxPushCurrent_v2");
    LOAD(cuCtxPopCurrent,                     "cuCtxPopCurrent_v2");
    LOAD(cuMemcpy2D,                          "cuMemcpy2D_v2");
    LOAD(cuGraphicsGLRegisterImage,           "cuGraphicsGLRegisterImage");
    LOAD(cuGraphicsMapResources,              "cuGraphicsMapResources");
    LOAD(cuGraphicsUnmapResources,            "cuGraphicsUnmapResources");
    LOAD(cuGraphicsUnregisterResource,        "cuGraphicsUnregisterResource");
    LOAD(cuGraphicsSubResourceGetMappedArray, "cuGraphicsSubResourceGetMappedArray");
    #undef LOAD

    CUresult r = self->cuInit(0);
    if (r != CUDA_SUCCESS) {
        const char *err = NULL;
        self->cuGetErrorString(r, &err);
        fprintf(stderr, "cuda: cuInit failed: %s\n", err ? err : "?");
        cuda_loader_deinit(self);
        return false;
    }
    return true;
}

void cuda_loader_deinit(cuda_loader *self) {
    if (self->library) {
        dlclose(self->library);
        self->library = NULL;
    }
}

bool cuda_loader_find_device_ordinal(cuda_loader *self, pci_address pci, int *ordinal) {
    int num_devices = 0;
    if (self->cuDeviceGetCount(&num_devices) != CUDA_SUCCESS)
        return false;

    for (int i = 0; i < num_devices; i++) {
        CUdevice device;
        char pci_bus_id[64];
        pci_address device_pci;
        if (self->cuDeviceGet(&device, i) == CUDA_SUCCESS
            && self->cuDeviceGetPCIBusId(pci_bus_id, sizeof(pci_bus_id), device) == CUDA_SUCCESS
            && pci_address_parse(pci_bus_id, &device_pci)
            && pci_address_equals(device_pci, pci)) {
            *ordinal = i;
            return true;
        }
    }
    return false;
}
