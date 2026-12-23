#include "device_feedback.h"
#include <stdint.h>

void idr_feedback_init(struct IdrFeedback *f, uint32_t prior_us)
{
    *f = (struct IdrFeedback){prior_us, prior_us, (uint32_t)(((uint64_t)prior_us+4)/5), 0};
}

void idr_feedback_observe(struct IdrFeedback *f, uint32_t measured_us)
{
    uint32_t old = f->mean_us;
    uint32_t error = old > measured_us ? old - measured_us : measured_us - old;
    f->mean_us = (uint32_t)((3*(uint64_t)old + measured_us + 2)/4);
    f->residual_us = (uint32_t)((3*(uint64_t)f->residual_us + error + 2)/4);
    if (f->samples < 256) ++f->samples;
}

uint32_t idr_feedback_mean(const struct IdrFeedback *f, int regularized)
{
    if (!regularized) return f->mean_us;
    uint64_t n = f->samples;
    return (uint32_t)((8*(uint64_t)f->prior_us + n*f->mean_us + (8+n)/2)/(8+n));
}

uint64_t idr_feedback_margin(uint64_t outstanding_sq, uint32_t residual_us)
{
    uint64_t s = (uint64_t)residual_us * residual_us;
    if (outstanding_sq > UINT64_MAX - s) return UINT64_MAX;
    s += outstanding_sq;
    /* Integer square root (restoring algorithm). No floating-point rounding. */
    uint64_t rem=s, root=0, bit=UINT64_C(1)<<62;
    while (bit > rem) bit >>= 2;
    while (bit) {
        if (rem >= root + bit) {
            rem -= root + bit;
            root = (root >> 1) + bit;
        } else root >>= 1;
        bit >>= 2;
    }
    return root + (rem != 0);
}
