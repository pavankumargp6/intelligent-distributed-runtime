#include "device_inventory.h"

#include <inttypes.h>
#include <stdio.h>
#include <string.h>

int main(int argc, char **argv)
{
    struct IdrDeviceInventory inventory;
    int mock = argc == 2 && strcmp(argv[1], "--mock") == 0;
    if (argc > 1 && !mock) {
        fprintf(stderr, "Usage: %s [--mock]\n", argv[0]);
        return 2;
    }
    if (!(mock ? idr_device_mock(&inventory) : idr_device_discover_cpu(&inventory))) {
        fprintf(stderr, "Device inventory failed\n");
        return 1;
    }
    printf("{\"mode\":\"%s\",\"devices\":[", mock ? "simulated" : "host_cpu_only");
    for (size_t i = 0; i < inventory.count; i++) {
        const struct IdrDevice *d = &inventory.devices[i];
        printf("%s{\"id\":%u,\"kind\":\"%s\",\"backend\":\"%s\","
               "\"logical_cpus\":%u,\"total_memory_bytes\":%" PRIu64 "}",
               i ? "," : "", d->id, idr_device_kind_name(d->kind),
               idr_device_backend_name(d->backend), d->logical_cpus, d->total_memory_bytes);
    }
    puts("]}");
    return 0;
}
