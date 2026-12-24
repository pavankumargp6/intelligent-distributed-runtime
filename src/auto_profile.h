#ifndef IDR_AUTO_PROFILE_H
#define IDR_AUTO_PROFILE_H
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include "workload_routing.h"

#define IDR_AUTO_MAX_ROWS 128
#define IDR_AUTO_MAX_US 3600000000ULL

struct IdrAutoRow {
    char kind[8];
    unsigned size, warmups, repeats;
    int cuda;
    uint64_t overhead_us, compute_us, transfer_us;
};
struct IdrAutoProfile {
    size_t count;
    struct IdrAutoRow rows[IDR_AUTO_MAX_ROWS];
};
static inline int idr_auto_same_key(const struct IdrAutoRow *a,const struct IdrAutoRow *b)
{
    return !strcmp(a->kind,b->kind) && a->size==b->size &&
           a->warmups==b->warmups && a->repeats==b->repeats;
}
static inline const struct IdrAutoRow *idr_auto_lookup(const struct IdrAutoProfile *p,
                                                       const struct Task *t,int cuda)
{
    if (!idr_auto_task_valid(t)) return NULL;
    unsigned long size=strtoul(t->arguments[2],NULL,10), warm=strtoul(t->arguments[4],NULL,10),
                  repeat=strtoul(t->arguments[5],NULL,10);
    for (size_t i=0;i<p->count;i++) {
        const struct IdrAutoRow *r=&p->rows[i];
        if (r->cuda==cuda && !strcmp(r->kind,t->arguments[1]) &&
            r->size==size && r->warmups==warm && r->repeats==repeat) return r;
    }
    return NULL;
}
/* Complete, bounded paired calibration grid. No interpolation or implicit
 * hardware substitution. On any error, leave the profile disabled. */
static inline int idr_auto_load(struct IdrAutoProfile *p,const char *path)
{
    memset(p,0,sizeof(*p));
    FILE *f=fopen(path,"r");
    if (!f) return 0;
    char line[256];
    struct IdrAutoProfile tmp={0};
    int ok=fgets(line,sizeof(line),f) && !strcmp(line,"IDR_AUTO_PROFILE_V1\n");
    while (ok && fgets(line,sizeof(line),f)) {
        char field[8][32],extra;
        if (tmp.count==IDR_AUTO_MAX_ROWS || !strchr(line,'\n') ||
            sscanf(line,"%31s %31s %31s %31s %31s %31s %31s %31s %c",
                   field[0],field[1],field[2],field[3],field[4],field[5],field[6],field[7],&extra)!=8 ||
            !idr_workload_kind_valid(field[0]) ||
            !idr_positive_decimal(field[1],1,!strcmp(field[0],"matmul")?512:4194304) ||
            !idr_positive_decimal(field[2],0,100) ||
            !idr_positive_decimal(field[3],1,1000) ||
            (strcmp(field[4],"cpu") && strcmp(field[4],"cuda")) ||
            !idr_positive_decimal(field[5],0,IDR_AUTO_MAX_US) ||
            !idr_positive_decimal(field[6],0,IDR_AUTO_MAX_US) ||
            !idr_positive_decimal(field[7],0,IDR_AUTO_MAX_US)) { ok=0; break; }
        struct IdrAutoRow *r=&tmp.rows[tmp.count];
        memcpy(r->kind,field[0],strlen(field[0])+1);
        r->size=(unsigned)strtoul(field[1],NULL,10); r->warmups=(unsigned)strtoul(field[2],NULL,10);
        r->repeats=(unsigned)strtoul(field[3],NULL,10); r->cuda=!strcmp(field[4],"cuda");
        r->overhead_us=strtoull(field[5],NULL,10); r->compute_us=strtoull(field[6],NULL,10);
        r->transfer_us=strtoull(field[7],NULL,10);
        if ((!r->cuda && r->transfer_us) || !(r->overhead_us+r->compute_us+r->transfer_us)) { ok=0; break; }
        for (size_t j=0;j<tmp.count;j++)
            if (idr_auto_same_key(r,&tmp.rows[j]) && r->cuda==tmp.rows[j].cuda) ok=0;
        tmp.count++;
    }
    if (ferror(f) || !tmp.count) ok=0;
    if (fclose(f)!=0) ok=0;
    for (size_t i=0;ok && i<tmp.count;i++) {
        int paired=0;
        for (size_t j=0;j<tmp.count;j++)
            if (idr_auto_same_key(&tmp.rows[i],&tmp.rows[j]) && tmp.rows[i].cuda!=tmp.rows[j].cuda) paired=1;
        if (!paired) ok=0;
    }
    if (ok) *p=tmp;
    return ok;
}
#endif
