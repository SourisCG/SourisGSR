#include "cuda_loader.h"

#include <stdio.h>
#include <string.h>

#ifdef _WIN32

#define WIN32_LEAN_AND_MEAN
#include <windows.h>

static void *library_open(const char *name) {
    return (void*)LoadLibraryA(name);
}

static void *library_symbol(void *library, const char *name) {
    return (void*)GetProcAddress((HMODULE)library, name);
}

static void library_close(void *library) {
    FreeLibrary((HMODULE)library);
}

#else

#include <dlfcn.h>

static void *library_open(const char *name) {
    return dlopen(name, RTLD_NOW);
}

static void *library_symbol(void *library, const char *name) {
    return dlsym(library, name);
}

static void library_close(void *library) {
    dlclose(library);
}

#endif

static void *library_symbol_with_v2_fallback(void *library, const char *name) {
    void *symbol = library_symbol(library, name);
#ifdef _WIN32
    /* The CUDA driver on Windows exports some symbols without the _v2 suffix
       that the Linux driver uses (and vice versa). */
    if (!symbol) {
        const size_t length = strlen(name);
        if (length > 3 && strcmp(name + length - 3, "_v2") == 0) {
            char base_name[128];
            if (length - 3 < sizeof(base_name)) {
                memcpy(base_name, name, length - 3);
                base_name[length - 3] = '\0';
                symbol = library_symbol(library, base_name);
            }
        }
    }
#else
    (void)name;
#endif
    return symbol;
}

bool cuda_loader_init(cuda_loader *self) {
    memset(self, 0, sizeof(*self));
#ifdef _WIN32
    self->library = library_open("nvcuda.dll");
#else
    self->library = library_open("libcuda.so.1");
    if (!self->library)
        self->library = library_open("libcuda.so");
#endif
    if (!self->library)
        return false;

    #define LOAD(name, vsym)                                                          \
        do {                                                                          \
            void *p = library_symbol_with_v2_fallback(self->library, (vsym));          \
            if (!p) {                                                                  \
                fprintf(stderr, "cuda: missing symbol %s\n", (vsym));                  \
                cuda_loader_deinit(self);                                              \
                return false;                                                          \
            }                                                                          \
            *(void**)&self->name = p;                                                  \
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
        library_close(self->library);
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
