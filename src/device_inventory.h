#ifndef DEVICE_INVENTORY_H
#define DEVICE_INVENTORY_H

#include <stddef.h>
#include <stdint.h>

/* Experimental research API. Device IDs are local to one inventory snapshot. */
enum IdrDeviceKind { IDR_DEVICE_CPU, IDR_DEVICE_GPU };
enum IdrDeviceBackend { IDR_BACKEND_NATIVE, IDR_BACKEND_SIMULATED };

struct IdrDevice {
    unsigned id;
    enum IdrDeviceKind kind;
    enum IdrDeviceBackend backend;
    unsigned logical_cpus; /* CPU only; zero for GPU */
    uint64_t total_memory_bytes; /* Reported total, NOT admission capacity. */
};

#define IDR_DEVICE_MAX 2
struct IdrDeviceInventory {
    struct IdrDevice devices[IDR_DEVICE_MAX];
    size_t count;
};

/* Discover host CPU only; no accelerator is inferred from its presence.
 * Return 1 on success, 0 on failure (output is empty). */
int idr_device_discover_cpu(struct IdrDeviceInventory *inventory);
/* Explicit deterministic synthetic CPU+GPU fixture. No GPU code executes. */
int idr_device_mock(struct IdrDeviceInventory *inventory);
const char *idr_device_kind_name(enum IdrDeviceKind kind);
const char *idr_device_backend_name(enum IdrDeviceBackend backend);

#endif
