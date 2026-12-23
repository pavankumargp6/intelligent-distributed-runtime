#define _POSIX_C_SOURCE 200809L
#include "workload.h"
#include <stdlib.h>
#include <string.h>
#include <time.h>

uint64_t idr_workload_now_ns(void)
{
    struct timespec t;
    if (clock_gettime(CLOCK_MONOTONIC, &t) != 0) abort();
    return (uint64_t)t.tv_sec * UINT64_C(1000000000) + (uint64_t)t.tv_nsec;
}

static uint32_t next(uint32_t *s)
{
    *s ^= *s << 13;
    *s ^= *s >> 17;
    *s ^= *s << 5;
    return *s & 255u;
}

int idr_workload_create(struct IdrWorkload *job, enum IdrWorkloadKind kind,
                        unsigned size, uint32_t seed)
{
    if (!job || kind < IDR_VADD || kind > IDR_MATMUL || !seed || !size ||
        size > (kind == IDR_MATMUL ? 512u : 4194304u)) return 0;
    struct IdrWorkload j = {0};
    j.kind = kind;
    j.size = size;
    j.inputs = kind == IDR_MATMUL ? (size_t)size*size : size;
    size_t bytes=j.inputs*sizeof(uint32_t);
    j.output_bytes=kind==IDR_REDUCE ? sizeof(uint64_t) : bytes;
    j.a=malloc(bytes);
    if (kind!=IDR_REDUCE) j.b=malloc(bytes);
    j.out=malloc(j.output_bytes);
    j.reference=malloc(j.output_bytes);
    if (!j.a || (kind!=IDR_REDUCE && !j.b) || !j.out || !j.reference) {
        idr_workload_destroy(&j);
        return 0;
    }
    for (size_t i=0;i<j.inputs;i++) {
        j.a[i]=next(&seed);
        if (j.b) j.b[i]=next(&seed);
    }
    *job=j;
    return 1;
}

void idr_workload_destroy(struct IdrWorkload *job)
{
    if (!job) return;
    free(job->a); free(job->b); free(job->out); free(job->reference);
    memset(job,0,sizeof *job);
}

void idr_workload_reference(struct IdrWorkload *j)
{
    if (j->kind==IDR_REDUCE) {
        uint64_t sum=0;
        for (size_t i=0;i<j->inputs;i++) sum+=j->a[i];
        *(uint64_t *)j->reference=sum;
    } else if (j->kind==IDR_VADD) {
        uint32_t *ref=j->reference;
        for (size_t i=0;i<j->inputs;i++) ref[i]=j->a[i]+j->b[i];
    } else {
        uint32_t *ref=j->reference;
        size_t n=j->size;
        for (size_t i=0;i<n;i++) for (size_t k=0;k<n;k++) {
            uint64_t sum=0;
            for (size_t l=0;l<n;l++) sum+=(uint64_t)j->a[i*n+l]*j->b[l*n+k];
            ref[i*n+k]=(uint32_t)sum;
        }
    }
}

void idr_workload_cpu(struct IdrWorkload *j)
{
    if (j->kind==IDR_REDUCE) {
        uint64_t sum=0;
        for (size_t i=0;i<j->inputs;i++) sum+=j->a[i];
        *(uint64_t *)j->out=sum;
    } else if (j->kind==IDR_VADD) {
        uint32_t *out=j->out;
        for (size_t i=0;i<j->inputs;i++) out[i]=j->a[i]+j->b[i];
    } else {
        uint32_t *out=j->out;
        size_t n=j->size;
        memset(out,0,j->output_bytes);
        for (size_t i=0;i<n;i++) for (size_t k=0;k<n;k++) {
            uint32_t a=j->a[i*n+k];
            for (size_t l=0;l<n;l++) out[i*n+l]+=a*j->b[k*n+l];
        }
    }
}

int idr_workload_verify(const struct IdrWorkload *j)
{
    return memcmp(j->out,j->reference,j->output_bytes)==0;
}

uint64_t idr_workload_digest(const struct IdrWorkload *j)
{
    /* FNV-1a over explicit little-endian words, independent of host order. */
    uint64_t h=UINT64_C(14695981039346656037);
    unsigned bytes=j->kind==IDR_REDUCE?8:4;
    size_t count=j->output_bytes/bytes;
    for (size_t i=0;i<count;i++) {
        uint64_t v=bytes==8?((const uint64_t *)j->out)[i]:((const uint32_t *)j->out)[i];
        for (unsigned b=0;b<bytes;b++) {
            h^=(v>>(8*b))&255u;
            h*=UINT64_C(1099511628211);
        }
    }
    return h;
}
