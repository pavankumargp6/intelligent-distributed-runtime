#ifndef DEVICE_COST_H
#define DEVICE_COST_H

#include <stddef.h>
#include <stdint.h>

/* Research-only policy: callers provide estimates, including queue delay and
 * all non-overlapping data movement. This module does not execute or reserve
 * devices and cannot establish actual availability. All times in microseconds. */
struct IdrDeviceCandidate {
    unsigned device_id;
    int eligible; /* caller has checked compatibility and resource feasibility */
    uint64_t queue_us;
    uint64_t compute_us;
    uint64_t transfer_us;
};

struct IdrDeviceChoice {
    unsigned device_id;
    uint64_t estimated_finish_us;
};

/* Same checked additive scoring primitive is used by the runtime's
 * calibrated auto policy. Queue delay is zero for idle-only candidates. */
static inline int idr_device_score(const struct IdrDeviceCandidate *c,uint64_t *out)
{
    if (!c->eligible || c->queue_us > UINT64_MAX-c->compute_us) return 0;
    uint64_t total=c->queue_us+c->compute_us;
    if (total > UINT64_MAX-c->transfer_us) return 0;
    *out=total+c->transfer_us;
    return 1;
}

/* Choose the eligible candidate with minimum estimated finish delay.
 * Invalid overflowing estimates are skipped. Ties resolve by lowest device ID.
 * Return 0 when no candidate is feasible; output is unchanged on failure. */
int idr_device_choose(const struct IdrDeviceCandidate *candidates, size_t count,
                      struct IdrDeviceChoice *choice);

#endif
