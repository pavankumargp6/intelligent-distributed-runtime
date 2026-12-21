#include "device_cost.h"

int idr_device_choose(const struct IdrDeviceCandidate *candidates, size_t count,
                      struct IdrDeviceChoice *choice)
{
    if (!candidates || !choice) return 0;
    int found = 0;
    struct IdrDeviceChoice best = {0};
    for (size_t i = 0; i < count; i++) {
        const struct IdrDeviceCandidate *c = &candidates[i];
        if (!c->eligible || c->queue_us > UINT64_MAX - c->compute_us)
            continue;
        uint64_t duration = c->queue_us + c->compute_us;
        if (duration > UINT64_MAX - c->transfer_us)
            continue;
        duration += c->transfer_us;
        if (!found || duration < best.estimated_finish_us ||
            (duration == best.estimated_finish_us && c->device_id < best.device_id)) {
            best = (struct IdrDeviceChoice){c->device_id, duration};
            found = 1;
        }
    }
    if (found) *choice = best;
    return found;
}
