#include "device_cost.h"

int idr_device_choose(const struct IdrDeviceCandidate *candidates, size_t count,
                      struct IdrDeviceChoice *choice)
{
    if (!candidates || !choice) return 0;
    int found = 0;
    struct IdrDeviceChoice best = {0};
    for (size_t i = 0; i < count; i++) {
        const struct IdrDeviceCandidate *c = &candidates[i];
        uint64_t duration;
        if (!idr_device_score(c,&duration)) continue;
        if (!found || duration < best.estimated_finish_us ||
            (duration == best.estimated_finish_us && c->device_id < best.device_id)) {
            best = (struct IdrDeviceChoice){c->device_id, duration};
            found = 1;
        }
    }
    if (found) *choice = best;
    return found;
}
