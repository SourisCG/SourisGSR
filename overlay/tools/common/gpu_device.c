#include "gpu_device.h"

#include <stdio.h>
#include <string.h>

#ifdef _WIN32

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <dxgi.h>

static void copy_wide_string(char *dst, size_t dst_size, const WCHAR *src) {
    if (dst_size == 0)
        return;
    const int written = WideCharToMultiByte(CP_UTF8, 0, src, -1, dst, (int)dst_size, NULL, NULL);
    if (written <= 0)
        dst[0] = '\0';
}

bool gpu_device_init(gpu_device *self, const char *device_path) {
    (void)device_path;
    memset(self, 0, sizeof(*self));
    /* On Windows the gpu is selected by adapter index (gpuN) or automatically. */
    return false;
}

int gpu_device_list(gpu_device *devices, int max_devices) {
    IDXGIFactory1 *factory = NULL;
    if (FAILED(CreateDXGIFactory1(&IID_IDXGIFactory1, (void**)&factory)) || !factory)
        return 0;

    int num_devices = 0;
    for (UINT index = 0; num_devices < max_devices; ++index) {
        IDXGIAdapter1 *adapter = NULL;
        if (factory->lpVtbl->EnumAdapters1(factory, index, &adapter) != S_OK || !adapter)
            break;

        DXGI_ADAPTER_DESC1 desc;
        if (SUCCEEDED(adapter->lpVtbl->GetDesc1(adapter, &desc))) {
            gpu_device *device = &devices[num_devices];
            memset(device, 0, sizeof(*device));
            device->is_pci = true;
            device->pci_vendor_id = desc.VendorId;
            device->pci_device_id = desc.DeviceId;
            snprintf(device->render_node_path, sizeof(device->render_node_path), "gpu%u", index);
            snprintf(device->primary_node_path, sizeof(device->primary_node_path), "gpu%u", index);
            /* Store the human readable adapter name in an otherwise unused field
               so that gpu_device_get_name can report it without pci.ids. */
            copy_wide_string(device->primary_node_path, sizeof(device->primary_node_path), desc.Description);
            ++num_devices;
        }
        adapter->lpVtbl->Release(adapter);
    }

    factory->lpVtbl->Release(factory);
    return num_devices;
}

void gpu_device_get_id(const gpu_device *self, char *id, size_t id_size) {
    snprintf(id, id_size, "%s", self->render_node_path[0] ? self->render_node_path : "gpu");
}

#else

#include <xf86drm.h>

#include <sys/stat.h>

static void copy_node_path(char *dst, const drmDevice *device, int node_type) {
    if (device->available_nodes & (1 << node_type))
        snprintf(dst, GPU_DEVICE_PATH_MAX, "%s", device->nodes[node_type]);
}

static bool gpu_device_init_from_drm(gpu_device *self, const drmDevice *device) {
    memset(self, 0, sizeof(*self));
    copy_node_path(self->primary_node_path, device, DRM_NODE_PRIMARY);
    copy_node_path(self->render_node_path, device, DRM_NODE_RENDER);
    if (device->bustype == DRM_BUS_PCI) {
        const drmPciBusInfo *bus = device->businfo.pci;
        self->is_pci = true;
        self->pci = (pci_address){ .domain = bus->domain, .bus = bus->bus, .device = bus->dev, .function = bus->func };
        self->pci_vendor_id = device->deviceinfo.pci->vendor_id;
        self->pci_device_id = device->deviceinfo.pci->device_id;
    }
    return self->render_node_path[0] != '\0';
}

bool gpu_device_init(gpu_device *self, const char *device_path) {
    memset(self, 0, sizeof(*self));

    struct stat device_stat;
    if (stat(device_path, &device_stat) != 0 || !S_ISCHR(device_stat.st_mode)) {
        fprintf(stderr, "%s is not a gpu device\n", device_path);
        return false;
    }

    drmDevice *device = NULL;
    if (drmGetDeviceFromDevId(device_stat.st_rdev, 0, &device) != 0) {
        fprintf(stderr, "failed to get drm device info for %s\n", device_path);
        return false;
    }

    const bool has_render_node = gpu_device_init_from_drm(self, device);
    drmFreeDevice(&device);

    if (!has_render_node) {
        fprintf(stderr, "gpu device %s has no render node\n", device_path);
        return false;
    }
    return true;
}

int gpu_device_list(gpu_device *devices, int max_devices) {
    drmDevice *drm_devices[GPU_DEVICE_MAX_DEVICES];
    const int num_drm_devices = drmGetDevices2(0, drm_devices, GPU_DEVICE_MAX_DEVICES);
    if (num_drm_devices <= 0)
        return 0;

    int num_devices = 0;
    for (int i = 0; i < num_drm_devices && num_devices < max_devices; ++i) {
        if (gpu_device_init_from_drm(&devices[num_devices], drm_devices[i]))
            ++num_devices;
    }
    drmFreeDevices(drm_devices, num_drm_devices);
    return num_devices;
}

void gpu_device_get_id(const gpu_device *self, char *id, size_t id_size) {
    if (self->is_pci) {
        snprintf(id, id_size, "%04x:%02x:%02x.%x", self->pci.domain, self->pci.bus, self->pci.device, self->pci.function);
        return;
    }

    const char *slash = strrchr(self->render_node_path, '/');
    snprintf(id, id_size, "%s", slash ? slash + 1 : self->render_node_path);
}

#endif

bool pci_address_parse(const char *str, pci_address *address) {
    return sscanf(str, "%x:%x:%x.%x", &address->domain, &address->bus, &address->device, &address->function) == 4;
}

bool pci_address_equals(pci_address a, pci_address b) {
    return a.domain == b.domain && a.bus == b.bus && a.device == b.device && a.function == b.function;
}
