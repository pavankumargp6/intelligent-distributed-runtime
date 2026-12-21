#include "device_inventory.h"

#include <limits.h>
#include <unistd.h>

#define GIB (UINT64_C(1024) * 1024 * 1024)

int idr_device_discover_cpu(struct IdrDeviceInventory *inventory)
{
    if (!inventory) return 0;
    *inventory = (struct IdrDeviceInventory){0};
    long cpus = sysconf(_SC_NPROCESSORS_ONLN);
    long pages = sysconf(_SC_PHYS_PAGES);
    long page_size = sysconf(_SC_PAGESIZE);
    if (cpus <= 0 || (unsigned long)cpus > UINT_MAX || pages <= 0 || page_size <= 0 ||
        (uint64_t)pages > UINT64_MAX / (uint64_t)page_size)
        return 0;
    inventory->devices[0] = (struct IdrDevice){
        .id = 0, .kind = IDR_DEVICE_CPU, .backend = IDR_BACKEND_NATIVE,
        .logical_cpus = (unsigned)cpus,
        .total_memory_bytes = (uint64_t)pages * (uint64_t)page_size
    };
    inventory->count = 1;
    return 1;
}

int idr_device_mock(struct IdrDeviceInventory *inventory)
{
    if (!inventory) return 0;
    *inventory = (struct IdrDeviceInventory){
        .devices = {
            {.id = 0, .kind = IDR_DEVICE_CPU, .backend = IDR_BACKEND_SIMULATED,
             .logical_cpus = 8, .total_memory_bytes = 8 * GIB},
            {.id = 1, .kind = IDR_DEVICE_GPU, .backend = IDR_BACKEND_SIMULATED,
             .total_memory_bytes = 4 * GIB}
        }, .count = 2
    };
    return 1;
}

const char *idr_device_kind_name(enum IdrDeviceKind kind)
{
    switch (kind) {
        case IDR_DEVICE_CPU: return "cpu";
        case IDR_DEVICE_GPU: return "gpu";
        default: return "unknown";
    }
}

const char *idr_device_backend_name(enum IdrDeviceBackend backend)
{
    switch (backend) {
        case IDR_BACKEND_NATIVE: return "native";
        case IDR_BACKEND_SIMULATED: return "simulated";
        default: return "unknown";
    }
}
