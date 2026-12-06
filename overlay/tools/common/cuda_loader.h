#ifndef GSR_CUDA_LOADER_H
#define GSR_CUDA_LOADER_H

#include "gpu_device.h"

#include <stdbool.h>
#include <stddef.h>

/* Defining CUDA_VERSION makes <libavutil/hwcontext_cuda.h> skip including <cuda.h>, which requires the CUDA SDK. */
#define CUDA_VERSION 11070

#if defined(_WIN64) || defined(__LP64__)
typedef unsigned long long CUdeviceptr;
#else
typedef unsigned int        CUdeviceptr;
#endif

typedef int                       CUresult;
typedef int                       CUdevice;
typedef struct CUctx_st          *CUcontext;
typedef struct CUstream_st       *CUstream;
typedef struct CUarray_st        *CUarray;
typedef struct CUgraphicsResource_st *CUgraphicsResource;

#define CUDA_SUCCESS 0

typedef enum {
    CU_MEMORYTYPE_HOST    = 0x01,
    CU_MEMORYTYPE_DEVICE  = 0x02,
    CU_MEMORYTYPE_ARRAY   = 0x03,
    CU_MEMORYTYPE_UNIFIED = 0x04,
} CUmemorytype;

typedef struct {
    size_t srcXInBytes;
    size_t srcY;
    CUmemorytype srcMemoryType;
    const void *srcHost;
    CUdeviceptr srcDevice;
    CUarray srcArray;
    size_t srcPitch;

    size_t dstXInBytes;
    size_t dstY;
    CUmemorytype dstMemoryType;
    void *dstHost;
    CUdeviceptr dstDevice;
    CUarray dstArray;
    size_t dstPitch;

    size_t WidthInBytes;
    size_t Height;
} CUDA_MEMCPY2D;

typedef enum {
    CU_AD_FORMAT_UNSIGNED_INT8  = 0x01,
    CU_AD_FORMAT_UNSIGNED_INT16 = 0x02,
} CUarray_format;

typedef struct {
    size_t Width;
    size_t Height;
    size_t Depth;
    CUarray_format Format;
    unsigned int NumChannels;
    unsigned int Flags;
} CUDA_ARRAY3D_DESCRIPTOR;

#define CU_GRAPHICS_REGISTER_FLAGS_WRITE_DISCARD 0x02

typedef struct cuda_loader {
    void *library;

    CUresult (*cuInit)(unsigned int Flags);
    CUresult (*cuGetErrorString)(CUresult error, const char **pStr);
    CUresult (*cuDeviceGetCount)(int *count);
    CUresult (*cuDeviceGet)(CUdevice *device, int ordinal);
    CUresult (*cuDeviceGetPCIBusId)(char *pciBusId, int len, CUdevice dev);
    CUresult (*cuCtxPushCurrent)(CUcontext ctx);
    CUresult (*cuCtxPopCurrent)(CUcontext *pctx);
    CUresult (*cuMemcpy2D)(const CUDA_MEMCPY2D *pCopy);

    CUresult (*cuGraphicsGLRegisterImage)(CUgraphicsResource *pCudaResource,
                                          unsigned int image, unsigned int target,
                                          unsigned int Flags);
    CUresult (*cuGraphicsMapResources)(unsigned int count,
                                       CUgraphicsResource *resources,
                                       CUstream hStream);
    CUresult (*cuGraphicsUnmapResources)(unsigned int count,
                                         CUgraphicsResource *resources,
                                         CUstream hStream);
    CUresult (*cuGraphicsUnregisterResource)(CUgraphicsResource resource);
    CUresult (*cuGraphicsSubResourceGetMappedArray)(CUarray *pArray,
                                                    CUgraphicsResource resource,
                                                    unsigned int arrayIndex,
                                                    unsigned int mipLevel);
} cuda_loader;

bool cuda_loader_init(cuda_loader *self);
void cuda_loader_deinit(cuda_loader *self);
bool cuda_loader_find_device_ordinal(cuda_loader *self, pci_address pci, int *ordinal);

#endif
