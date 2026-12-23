#include "workload.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static void known_answers(void)
{
    struct IdrWorkload j={0};
    assert(idr_workload_create(&j,IDR_VADD,3,1));
    uint32_t a[]={1,2,255}, b[]={3,4,255}, out[]={4,6,510};
    memcpy(j.a,a,sizeof a); memcpy(j.b,b,sizeof b);
    idr_workload_reference(&j); idr_workload_cpu(&j);
    assert(idr_workload_verify(&j) && !memcmp(j.out,out,sizeof out));
    ((uint32_t *)j.out)[1]++;
    assert(!idr_workload_verify(&j)); idr_workload_destroy(&j);
    assert(idr_workload_create(&j,IDR_REDUCE,3,2));
    memcpy(j.a,a,sizeof a);
    idr_workload_reference(&j); idr_workload_cpu(&j);
    assert(idr_workload_verify(&j) && *(uint64_t *)j.out==258);
    idr_workload_destroy(&j);
    assert(idr_workload_create(&j,IDR_MATMUL,2,3));
    uint32_t m1[]={1,2,3,4},m2[]={5,6,7,8},m3[]={19,22,43,50};
    memcpy(j.a,m1,sizeof m1); memcpy(j.b,m2,sizeof m2);
    idr_workload_reference(&j); idr_workload_cpu(&j);
    assert(idr_workload_verify(&j) && !memcmp(j.out,m3,sizeof m3));
    idr_workload_destroy(&j);
}

int main(void)
{
    known_answers();
    struct IdrWorkload j={0}, k={0};
    assert(!idr_workload_create(&j,IDR_VADD,0,1));
    assert(!idr_workload_create(&j,IDR_MATMUL,513,1));
    assert(!idr_workload_create(&j,IDR_REDUCE,4194305,1));
    assert(!idr_workload_create(&j,IDR_VADD,1,0));
    for (int kind=IDR_VADD;kind<=IDR_MATMUL;kind++) {
        unsigned sizes[]={1,17,129};
        for (unsigned idx=0;idx<3;idx++) {
            assert(idr_workload_create(&j,(enum IdrWorkloadKind)kind,sizes[idx],2026));
            assert(idr_workload_create(&k,(enum IdrWorkloadKind)kind,sizes[idx],2026));
            idr_workload_reference(&j); idr_workload_cpu(&j);
            idr_workload_reference(&k); idr_workload_cpu(&k);
            assert(idr_workload_verify(&j) && idr_workload_verify(&k));
            assert(idr_workload_digest(&j)==idr_workload_digest(&k));
            idr_workload_destroy(&j); idr_workload_destroy(&k);
        }
    }
    puts("PASS: exact known answers, corruption detection, odd sizes, bounds, deterministic digests");
    return 0;
}
