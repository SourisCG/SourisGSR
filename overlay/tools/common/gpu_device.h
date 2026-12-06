#ifndef GSR_GPU_DEVICE_H
#define GSR_GPU_DEVICE_H

#include <stdbool.h>
#include <stddef.h>

#define GPU_DEVICE_PATH_MAX 128
#define GPU_DEVICE_ID_MAX 32
#define GPU_DEVICE_MAX_DEVICES 32
#define PCI_VENDOR_ID_NVIDIA 0x10de

typedef struct {
    unsigned int domain;
    unsigned int bus;
    unsigned int device;
    unsigned int function;
} pci_address;

typedef struct {
    char primary_node_path[GPU_DEVICE_PATH_MAX];
    char render_node_path[GPU_DEVICE_PATH_MAX];
    bool is_pci;
    pci_address pci;
    unsigned int pci_vendor_id;
    unsigned int pci_device_id;
} gpu_device;

bool gpu_device_init(gpu_device *self, const char *device_path);
int gpu_device_list(gpu_device *devices, int max_devices);
void gpu_device_get_id(const gpu_device *self, char *id, size_t id_size);

bool pci_address_parse(const char *str, pci_address *address);
bool pci_address_equals(pci_address a, pci_address b);

#endif
