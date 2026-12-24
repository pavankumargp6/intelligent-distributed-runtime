#ifndef IDR_WORKLOAD_H
#define IDR_WORKLOAD_H
#include <stddef.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif

enum IdrWorkloadKind { IDR_VADD, IDR_REDUCE, IDR_MATMUL };

struct IdrWorkload {
    enum IdrWorkloadKind kind;
    unsigned size; /* vector length or square matrix dimension */
    size_t inputs; /* number of elements in each input vector/matrix */
    size_t output_bytes;
    uint32_t *a, *b; /* b is NULL for reduction */
    void *out, *reference;
};

struct IdrWorkloadTiming {
    uint64_t h2d_ns, compute_ns, d2h_ns, total_ns;
};

struct IdrCudaInfo {
    char name[256];
    uint64_t memory_bytes;
    int major, minor, driver_version, runtime_version, device;
};

int idr_workload_create(struct IdrWorkload *job, enum IdrWorkloadKind kind,
                        unsigned size, uint32_t seed);
void idr_workload_destroy(struct IdrWorkload *job);
void idr_workload_reference(struct IdrWorkload *job);
void idr_workload_cpu(struct IdrWorkload *job);
int idr_workload_verify(const struct IdrWorkload *job);
uint64_t idr_workload_digest(const struct IdrWorkload *job);
uint64_t idr_workload_now_ns(void);

/* CUDA is explicit and optional. A failed call returns 0 with a diagnostic
 * in err; it never executes CPU work. Context owned by a single thread. */
int idr_cuda_probe(int device, struct IdrCudaInfo *info, char *err, size_t cap);
int idr_cuda_memory_info(int device,uint64_t *total,uint64_t *free_bytes,char *err,size_t cap);
int idr_cuda_open(const struct IdrWorkload *job, int device, void **context,
                  char *err, size_t cap);
int idr_cuda_run(void *context, struct IdrWorkload *job, struct IdrWorkloadTiming *timing,
                 char *err, size_t cap);
void idr_cuda_close(void *context);

#ifdef __cplusplus
}
#endif
#endif
