/* Shared kernel implementations. Include inside an anonymous namespace. */
constexpr unsigned BLOCK=IDR_GPU_REDUCE_BLOCK, TILE=16, MAX_BLOCKS=IDR_GPU_REDUCE_MAX_BLOCKS;

__global__ void vadd(const uint32_t *a,const uint32_t *b,uint32_t *out,size_t n)
{
    size_t idx=static_cast<size_t>(blockIdx.x)*blockDim.x+threadIdx.x;
    size_t stride=static_cast<size_t>(gridDim.x)*blockDim.x;
    for (;idx<n;idx+=stride) out[idx]=a[idx]+b[idx];
}

template <typename T>
__global__ void sum_blocks(const T *input,uint64_t *output,size_t n)
{
    __shared__ uint64_t scratch[BLOCK];
    size_t idx=static_cast<size_t>(blockIdx.x)*blockDim.x+threadIdx.x;
    size_t stride=static_cast<size_t>(gridDim.x)*blockDim.x;
    uint64_t value=0;
    for (;idx<n;idx+=stride) value+=input[idx];
    scratch[threadIdx.x]=value;
    __syncthreads();
    for (unsigned offset=BLOCK/2;offset;offset/=2) {
        if (threadIdx.x<offset) scratch[threadIdx.x]+=scratch[threadIdx.x+offset];
        __syncthreads();
    }
    if (!threadIdx.x) output[blockIdx.x]=scratch[0];
}

__global__ void matmul(const uint32_t *a,const uint32_t *b,uint32_t *out,unsigned n)
{
    __shared__ uint32_t lhs[TILE][TILE], rhs[TILE][TILE];
    unsigned row=blockIdx.y*TILE+threadIdx.y, col=blockIdx.x*TILE+threadIdx.x;
    uint32_t sum=0;
    for (unsigned base=0;base<n;base+=TILE) {
        unsigned ac=base+threadIdx.x, br=base+threadIdx.y;
        lhs[threadIdx.y][threadIdx.x]=(row<n && ac<n)?a[row*n+ac]:0;
        rhs[threadIdx.y][threadIdx.x]=(br<n && col<n)?b[br*n+col]:0;
        __syncthreads();
        for (unsigned k=0;k<TILE;k++) sum+=lhs[threadIdx.y][k]*rhs[k][threadIdx.x];
        __syncthreads();
    }
    if (row<n && col<n) out[row*n+col]=sum;
}
