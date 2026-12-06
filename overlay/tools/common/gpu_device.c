#include "gpu_device.h"

#include <xf86drm.h>

#include <sys/stat.h>

#include <stdio.h>
#include <string.h>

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

bool pci_address_parse(const char *str, pci_address *address) {
    return sscanf(str, "%x:%x:%x.%x", &address->domain, &address->bus, &address->device, &address->function) == 4;
}

bool pci_address_equals(pci_address a, pci_address b) {
    return a.domain == b.domain && a.bus == b.bus && a.device == b.device && a.function == b.function;
}
