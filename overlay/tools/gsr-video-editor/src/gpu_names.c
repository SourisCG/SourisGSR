#include "gpu_names.h"

#include <ctype.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define PCI_NAME_MAX 256

typedef struct {
    unsigned int id;
    const char *name;
} vendor_name;

typedef struct {
    char vendor[PCI_NAME_MAX];
    char device[PCI_NAME_MAX];
} pci_names;

static const char *pci_ids_paths[] = {
    "/usr/share/hwdata/pci.ids",
    "/usr/share/misc/pci.ids",
    "/usr/share/pci.ids",
};

static const vendor_name short_vendor_names[] = {
    { PCI_VENDOR_ID_NVIDIA, "NVIDIA" },
    { 0x8086, "Intel" },
    { 0x1002, "AMD" },
};

static FILE *open_pci_ids(void) {
    for (size_t i = 0; i < sizeof(pci_ids_paths) / sizeof(pci_ids_paths[0]); ++i) {
        FILE *file = fopen(pci_ids_paths[i], "rb");
        if (file)
            return file;
    }
    return NULL;
}

static bool parse_id_line(const char *line, unsigned int *id, const char **name) {
    for (int i = 0; i < 4; ++i) {
        if (!isxdigit((unsigned char)line[i]))
            return false;
    }
    if (line[4] != ' ' || line[5] != ' ')
        return false;

    *id = (unsigned int)strtoul(line, NULL, 16);
    *name = line + 6;
    return true;
}

static void copy_name(char *dst, size_t dst_size, const char *name) {
    snprintf(dst, dst_size, "%.*s", (int)strcspn(name, "\r\n"), name);
}

static void lookup_pci_names(unsigned int vendor_id, unsigned int device_id, pci_names *names) {
#ifdef _WIN32
    /* Windows adapter names come from DXGI (stored in gpu->primary_node_path). */
    (void)vendor_id;
    (void)device_id;
    (void)names;
#else
    FILE *file = open_pci_ids();
    if (!file)
        return;

    char *line = NULL;
    size_t line_size = 0;
    bool in_vendor = false;
    unsigned int id = 0;
    const char *name = NULL;
    while (getline(&line, &line_size, file) != -1) {
        if (line[0] == '#')
            continue;

        if (line[0] != '\t') {
            if (in_vendor)
                break;

            in_vendor = parse_id_line(line, &id, &name) && id == vendor_id;
            if (in_vendor)
                copy_name(names->vendor, sizeof(names->vendor), name);
        } else if (in_vendor && parse_id_line(line + 1, &id, &name) && id == device_id) {
            copy_name(names->device, sizeof(names->device), name);
            break;
        }
    }

    free(line);
    fclose(file);
#endif
}

static const char *get_short_vendor_name(unsigned int vendor_id) {
    for (size_t i = 0; i < sizeof(short_vendor_names) / sizeof(short_vendor_names[0]); ++i) {
        if (short_vendor_names[i].id == vendor_id)
            return short_vendor_names[i].name;
    }
    return NULL;
}

static void get_model_name(const char *device_name, char *model, size_t model_size) {
    const char *start = strchr(device_name, '[');
    const char *end = start ? strrchr(start, ']') : NULL;
    if (start && end)
        snprintf(model, model_size, "%.*s", (int)(end - start - 1), start + 1);
    else
        snprintf(model, model_size, "%s", device_name);
}

void gpu_device_get_name(const gpu_device *gpu, char *name, size_t name_size) {
#ifdef _WIN32
    if (gpu->primary_node_path[0]) {
        snprintf(name, name_size, "%s", gpu->primary_node_path);
        return;
    }
#endif

    if (!gpu->is_pci) {
        snprintf(name, name_size, "GPU");
        return;
    }

    pci_names names = {0};
    lookup_pci_names(gpu->pci_vendor_id, gpu->pci_device_id, &names);

    const char *vendor = get_short_vendor_name(gpu->pci_vendor_id);
    if (!vendor)
        vendor = names.vendor[0] ? names.vendor : "Unknown";

    char model[PCI_NAME_MAX];
    get_model_name(names.device, model, sizeof(model));
    if (!model[0])
        snprintf(name, name_size, "%s GPU", vendor);
    else if (strncmp(model, vendor, strlen(vendor)) == 0)
        snprintf(name, name_size, "%s", model);
    else
        snprintf(name, name_size, "%s %s", vendor, model);
}
