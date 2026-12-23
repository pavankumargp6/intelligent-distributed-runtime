#ifndef IDR_DEVICE_FEEDBACK_H
#define IDR_DEVICE_FEEDBACK_H
#include <stdint.h>

/* Experimental completion-only per-device-type/workload statistics.
 * Microseconds, uint32_t bounds. Residual is a heuristic, not a confidence bound. */
struct IdrFeedback {
    uint32_t prior_us, mean_us, residual_us, samples;
};
void idr_feedback_init(struct IdrFeedback *f, uint32_t prior_us);
void idr_feedback_observe(struct IdrFeedback *f, uint32_t measured_us);
uint32_t idr_feedback_mean(const struct IdrFeedback *f, int regularized);
/* Exact ceil(sqrt(outstanding squared residuals + new residual squared)).
 * Saturates to UINT64_MAX on sum overflow. */
uint64_t idr_feedback_margin(uint64_t outstanding_sq, uint32_t residual_us);
#endif
