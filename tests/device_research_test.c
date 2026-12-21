#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "device_inventory.h"
#include "device_cost.h"

int main(void)
{
    struct IdrDeviceInventory inventory;
    assert(!idr_device_discover_cpu(NULL));
    assert(!idr_device_mock(NULL));
    assert(idr_device_discover_cpu(&inventory));
    assert(inventory.count == 1);
    assert(inventory.devices[0].kind == IDR_DEVICE_CPU);
    assert(inventory.devices[0].backend == IDR_BACKEND_NATIVE);
    assert(inventory.devices[0].logical_cpus > 0 && inventory.devices[0].total_memory_bytes > 0);
    assert(idr_device_mock(&inventory));
    assert(inventory.count == 2 && inventory.devices[1].kind == IDR_DEVICE_GPU);
    assert(inventory.devices[0].id != inventory.devices[1].id);
    for (size_t i = 0; i < inventory.count; i++)
        assert(!strcmp(idr_device_backend_name(inventory.devices[i].backend), "simulated"));
    assert(inventory.devices[1].logical_cpus == 0);
    puts("PASS: CPU discovery; explicit synthetic CPU/GPU inventory");

    struct IdrDeviceChoice choice = {99, 99};
    struct IdrDeviceCandidate c[] = {{0, 1, 0, 1000, 0}, {1, 1, 0, 100, 200}};
    assert(idr_device_choose(c, 2, &choice) && choice.device_id == 1 && choice.estimated_finish_us == 300);
    c[1].transfer_us = 1500;
    assert(idr_device_choose(c, 2, &choice) && choice.device_id == 0);
    c[1].transfer_us = 200;
    c[1].queue_us = 800;
    assert(idr_device_choose(c, 2, &choice) && choice.device_id == 0);
    c[1].queue_us = 700;
    /* Tie remains deterministic even if input order is reversed. */
    struct IdrDeviceCandidate reversed[] = {c[1], c[0]};
    assert(idr_device_choose(reversed, 2, &choice) && choice.device_id == 0);
    c[0].eligible = 0;
    assert(idr_device_choose(c, 2, &choice) && choice.device_id == 1);
    c[1].queue_us = UINT64_MAX;
    assert(!idr_device_choose(c, 2, &choice));
    assert(choice.device_id == 1 && choice.estimated_finish_us == 1000);
    c[1].queue_us = UINT64_MAX - 100;
    assert(!idr_device_choose(c, 2, &choice));
    c[1].eligible = 0;
    assert(!idr_device_choose(c, 2, &choice));
    assert(!idr_device_choose(c, 0, &choice));
    assert(!idr_device_choose(NULL, 2, &choice));
    assert(!idr_device_choose(c, 2, NULL));
    puts("PASS: cost ranking, transfer/queue crossover, deterministic ties, ineligible and overflow cases");
    return 0;
}
