#ifndef IDR_AUTO_ADAPTIVE_H
#define IDR_AUTO_ADAPTIVE_H
#include "auto_profile.h"

/* Volatile, per exact key/backend completion model. No wall-clock or
 * future completion information, and no learning from failed/retried tasks. */
enum IdrAutoPolicy { IDR_AUTO_IDLE_STATIC, IDR_AUTO_STATIC_EFT,
                     IDR_AUTO_ADAPTIVE_EFT, IDR_AUTO_CONFIDENCE_EFT,
                     IDR_AUTO_FIRST_FIT, IDR_AUTO_SAMPLED_LEAST_OCCUPIED,
                     IDR_AUTO_COMPUTE_ONLY, IDR_AUTO_FORCED_CPU, IDR_AUTO_FORCED_CUDA };
#define IDR_AUTO_SERVICE_MAX (3ULL * IDR_AUTO_MAX_US)

struct IdrAutoEstimate {
    uint64_t mean_us, residual_us, observations;
};

static inline const char *idr_auto_policy_name(enum IdrAutoPolicy p)
{
    switch (p) {
    case IDR_AUTO_IDLE_STATIC: return "idle-static";
    case IDR_AUTO_STATIC_EFT: return "static-eft";
    case IDR_AUTO_ADAPTIVE_EFT: return "adaptive-eft";
    case IDR_AUTO_CONFIDENCE_EFT: return "confidence-eft";
    case IDR_AUTO_FIRST_FIT: return "first-fit";
    case IDR_AUTO_SAMPLED_LEAST_OCCUPIED: return "sampled-least-occupied";
    case IDR_AUTO_COMPUTE_ONLY: return "compute-only";
    case IDR_AUTO_FORCED_CPU: return "forced-cpu";
    case IDR_AUTO_FORCED_CUDA: return "forced-cuda";
    default: return "invalid";
    }
}

static inline int idr_auto_policy_parse(const char *name,enum IdrAutoPolicy *out)
{
    for (int i=IDR_AUTO_IDLE_STATIC;i<=IDR_AUTO_FORCED_CUDA;i++)
        if (!strcmp(name,idr_auto_policy_name((enum IdrAutoPolicy)i))) {
            *out=(enum IdrAutoPolicy)i; return 1;
        }
    return 0;
}

static inline int idr_auto_learns(enum IdrAutoPolicy p)
{
    return p==IDR_AUTO_ADAPTIVE_EFT || p==IDR_AUTO_CONFIDENCE_EFT;
}

/* Domain-separated deterministic per-task hash ranks implement two
 * pseudorandom draws with replacement over the eligible set. Taking the
 * minimum hash for each draw is order-independent, and retains the same
 * choice across worker pull requests until eligibility changes. */
static inline uint64_t idr_auto_mix(uint64_t x)
{
    x ^= x >> 30; x *= UINT64_C(0xbf58476d1ce4e5b9);
    x ^= x >> 27; x *= UINT64_C(0x94d049bb133111eb);
    return x ^ (x >> 31);
}
static inline uint64_t idr_auto_draw_rank(uint64_t seed,int task,int worker,unsigned draw)
{
    uint64_t key=idr_auto_mix(seed ^ (uint64_t)(unsigned)task);
    uint64_t domain=draw?UINT64_C(0x243f6a8885a308d3):UINT64_C(0x9e3779b97f4a7c15);
    return idr_auto_mix(key ^ idr_auto_mix((uint64_t)(unsigned)worker ^ domain));
}

static inline uint64_t idr_auto_prior(const struct IdrAutoRow *r)
{
    return r->overhead_us+r->compute_us+r->transfer_us;
}

/* Rounded integer EWMA, alpha=1/4. Residual uses the pre-update mean.
 * The bounds make all products/sums safe in uint64_t. */
static inline int idr_auto_observe(struct IdrAutoEstimate *e,uint64_t prior,uint64_t sample)
{
    if (!prior || prior>IDR_AUTO_SERVICE_MAX || !sample || sample>IDR_AUTO_SERVICE_MAX) return 0;
    uint64_t old=e->observations?e->mean_us:prior;
    uint64_t err=sample>old?sample-old:old-sample;
    e->mean_us=(3*old+sample+2)/4;
    e->residual_us=(3*e->residual_us+err+2)/4;
    if (e->observations<UINT64_MAX) e->observations++;
    return 1;
}

static inline uint64_t idr_auto_service(enum IdrAutoPolicy p,const struct IdrAutoRow *r,
                                        const struct IdrAutoEstimate *e)
{
    uint64_t mean=(idr_auto_learns(p) && e->observations)?e->mean_us:idr_auto_prior(r);
    /* Heuristic error margin; not a probabilistic confidence interval. */
    return mean+((p==IDR_AUTO_CONFIDENCE_EFT && e->observations>=3)?e->residual_us:0);
}

/* Do not indefinitely defer runnable work behind an overrun or an
 * untracked busy worker. A frozen dispatch-time forecast is never revised
 * by completions of other tasks. */
static inline int idr_auto_remaining(uint64_t frozen,double started,double now,uint64_t *out)
{
    if (!frozen || !(started>0.0 && now>=started)) return 0;
    double elapsed=(now-started)*1000000.0;
    if (!(elapsed>=0.0 && elapsed<(double)frozen)) return 0;
    *out=frozen-(uint64_t)elapsed;
    return 1;
}

static inline uint64_t idr_auto_duration_us(double seconds)
{
    if (!(seconds>0.0 && seconds<=(double)IDR_AUTO_SERVICE_MAX/1000000.0)) return 0;
    uint64_t v=(uint64_t)(seconds*1000000.0+0.5);
    return v?v:1;
}
#endif
