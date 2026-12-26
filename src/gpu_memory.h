#ifndef IDR_GPU_MEMORY_H
#define IDR_GPU_MEMORY_H
#include <stdint.h>
#include <string.h>

/* Exact payload allocation sizes for the named native workload contract.
 * Keep context/driver and allocator overhead separate from these bytes.
 * Bounds match workload_main.c. Repeats reuse the allocation. */
#define IDR_GPU_MEMORY_ENV "IDR_CUDA_MEMORY_BUDGET_BYTES"
#define IDR_STREAM_SLOTS_ENV "IDR_CUDA_STREAM_SLOTS"
#define IDR_STREAM_MAX_SLOTS 2
#define IDR_STREAM_MAX_BUDGET (64ULL * 1024 * 1024)
/* Two arena segments grow inward from opposite aligned ends. */
static inline uint64_t idr_stream_aligned_bytes(uint64_t bytes)
{ return (bytes + 7u) & ~UINT64_C(7); }
#define IDR_GPU_GUARD_BYTES (64ULL * 1024 * 1024)
#define IDR_GPU_REDUCE_BLOCK 256u
#define IDR_GPU_REDUCE_MAX_BLOCKS 1024u

static inline int idr_gpu_u64(const char *s, uint64_t *out)
{
    uint64_t n=0;
    if (!s || !*s || !out) return 0;
    for (; *s; ++s) {
        if (*s<'0' || *s>'9' || n>(UINT64_MAX-(unsigned)(*s-'0'))/10) return 0;
        n=n*10+(unsigned)(*s-'0');
    }
    *out=n;
    return 1;
}
static inline int idr_gpu_payload_bytes(const char *kind,uint64_t size,uint64_t *out)
{
    if (!kind || !out || !size || size>4194304) return 0;
    if (!strcmp(kind,"vadd")) *out=12*size;
    else if (!strcmp(kind,"matmul")) {
        if (size>512) return 0;
        *out=12*size*size;
    } else if (!strcmp(kind,"reduce")) {
        uint64_t blocks=(size+IDR_GPU_REDUCE_BLOCK-1)/IDR_GPU_REDUCE_BLOCK;
        if (blocks>IDR_GPU_REDUCE_MAX_BLOCKS) blocks=IDR_GPU_REDUCE_MAX_BLOCKS;
        *out=4*size+8+8*blocks;
    } else return 0;
    return 1;
}
static inline int idr_gpu_effective_budget(uint64_t configured,uint64_t total,uint64_t free_bytes,uint64_t *out)
{
    if (!configured || !total || free_bytes>total || free_bytes<=IDR_GPU_GUARD_BYTES || !out) return 0;
    uint64_t usable=free_bytes-IDR_GPU_GUARD_BYTES;
    *out=configured<usable?configured:usable;
    return 1;
}
#endif
