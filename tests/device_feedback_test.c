#include "device_feedback.h"
#include <assert.h>
#include <stdint.h>
#include <stdio.h>

int main(void)
{
    struct IdrFeedback f;
    idr_feedback_init(&f,100);
    assert(f.samples==0 && f.residual_us==20 && idr_feedback_mean(&f,1)==100);
    idr_feedback_observe(&f,200);
    assert(f.mean_us==125 && f.residual_us==40 && f.samples==1);
    assert(idr_feedback_mean(&f,1)==103 && idr_feedback_mean(&f,0)==125);
    idr_feedback_observe(&f,80);
    assert(f.mean_us==114 && f.residual_us==41 && f.samples==2);
    for (unsigned i=0;i<1000;i++) idr_feedback_observe(&f,80);
    assert(f.samples==256 && f.mean_us>=80 && f.mean_us<=82);
    assert(idr_feedback_margin(0,0)==0);
    assert(idr_feedback_margin(16,3)==5);
    assert(idr_feedback_margin(16,4)==6);
    assert(idr_feedback_margin(UINT64_MAX,1)==UINT64_MAX);
    assert(idr_feedback_margin(UINT64_MAX,0)==UINT64_C(4294967296));
    assert(idr_feedback_margin(0,UINT32_MAX)==UINT32_MAX);
    for (unsigned i=0;i<10000;i++) {
        uint64_t root=idr_feedback_margin(i,0);
        assert(root*root>=i && (!root || (root-1)*(root-1)<i));
    }
    idr_feedback_init(&f,UINT32_MAX);
    idr_feedback_observe(&f,0);
    assert(f.residual_us>0 && idr_feedback_mean(&f,1)>f.mean_us);
    puts("PASS: feedback init, completion EWMA, shrinkage, saturation, integer margin and overflow");
    return 0;
}
