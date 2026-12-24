"""Offline replay of physical microbatch evidence and paired wall-time statistics."""
import argparse
import hashlib
import json
from pathlib import Path
import random
import statistics
from pipeline_experiment import CASES, SMOKE, SEEDS, POLICIES, WARM, JOBS


def need(ok,msg):
    if not ok:
        raise ValueError(msg)


def read(p):
    return [json.loads(x) for x in p.read_text().splitlines()]


def payload(kind,n):
    e=n*n if kind=='matmul' else n
    i=e*4*(1 if kind=='reduce' else 2)
    o=8 if kind=='reduce' else e*4
    return i+o+(8*min(1024,(n+255)//256) if kind=='reduce' else 0),i+o


def overlap(records):
    # Union of intersections of one stream's kernel event interval with
    # another stream's H2D/D2H event intervals. Events are not profiler proof.
    ints=[]
    for a in records:
        for b in records:
            if a['lane']==b['lane']: continue
            _,x,y,_=a['events_ns']; p,q,r,s=b['events_ns']
            for u,v in [(p,q),(r,s)]:
                if max(x,u)<min(y,v): ints.append((max(x,u),min(y,v)))
    total=0; end=0
    for a,b in sorted(ints):
        total+=max(0,b-max(a,end)); end=max(end,b)
    return total


def verify(d):
    probe=json.loads((d/'gpu-probe.json').read_text())
    need(probe['backend']=='cuda' and probe['mode']=='native' and probe['memory_bytes']>0,'native probe')
    status=json.loads((d/'status.json').read_text())
    need(status['state']=='passed' and status['mode']=='physical_native','status')
    refs=read(d/'references.jsonl'); batches=read(d/'batches.jsonl')
    expected_refs={(stage,k,n,s,i) for stage,cells,seeds,count in
        [('smoke',SMOKE,[8001],3),('benchmark',CASES,[x*100 for x in SEEDS],JOBS),
         ('boundary',[('vadd',257)],[8051],3)] for k,n in cells for s in seeds for i in range(count)}
    rmap={(r['stage'],r['kind'],r['size'],r['seed'],r['index']):r for r in refs}
    need(len(refs)==len(rmap)==len(expected_refs) and set(rmap)==expected_refs,'CPU reference grid')
    need(all(r['job_seed']==r['seed']+({'smoke':1,'benchmark':WARM,'boundary':0}[r['stage']])+r['index'] and
             len(r['digest'])==16 and all(c in '0123456789abcdef' for c in r['digest']) for r in refs),'reference identities')

    def validate(stage,b,records,cap=None):
        k,n,s,policy=b['kind'],b['size'],b['seed'],b['policy']
        pinned=policy.startswith('pinned'); lanes=2 if policy=='pinned2' else 1
        required,pinned_per=payload(k,n)
        warm,count={'smoke':(1,3),'benchmark':(WARM,JOBS),'boundary':(0,3)}[stage]
        need((b['record'],b['backend'],b['mode'],b['lanes'],b['warmups'],b['jobs'])==
             ('batch','cuda','native',lanes,warm,count),'batch identity')
        need(b['payload_bytes']==required and b['reserved_bytes']==required*lanes and
             b['pinned_bytes']==(pinned_per*lanes if pinned else 0) and
             b['reserved_bytes']<=b['budget_bytes']<=probe['memory_bytes'],'budget accounting')
        if cap is not None: need(b['budget_bytes']==cap,'boundary budget')
        need(all(type(b[x]) is int and b[x]>=0 for x in ('setup_ns','wall_ns','close_ns')) and b['wall_ns']>0,'timings')
        need(len(records)==count,'job count')
        lane_end=[0]*lanes
        for i,r in enumerate(records):
            ref=rmap[(stage,k,n,s,i)]
            need((r['record'],r['index'],r['seed'],r['lane'],r['verified'],r['digest'])==
                 ('job',i,ref['job_seed'],i%lanes,True,ref['digest']),'exact CPU reference mismatch')
            ev=r['events_ns']
            need(len(ev)==4 and all(type(x) is int and x>=0 for x in ev) and ev==sorted(ev),'event order')
            if pinned:
                need(ev[3]>ev[0] and ev[0]>=lane_end[r['lane']] and ev[3]<=b['wall_ns']+100000,'event timing')
                lane_end[r['lane']]=ev[3]
            else: need(ev==[0]*4,'unexpected non-pipeline events')
            need(type(r['allocation_ns']) is int and (r['allocation_ns']>0 if policy=='fresh' else r['allocation_ns']==0),'allocation reuse')
        return overlap(records) if pinned else 0

    expected=[]
    for k,n in SMOKE:
        expected.extend(('smoke',k,n,8001,p) for p in POLICIES)
    for k,n in CASES:
        for replica in SEEDS:
            order=list(POLICIES); random.Random(replica*100000+n).shuffle(order)
            expected.extend(('benchmark',k,n,replica*100,p) for p in order)
    actual=[(r['stage'],r['batch']['kind'],r['batch']['size'],r['batch']['seed'],r['batch']['policy']) for r in batches]
    need(actual==expected,'prespecified order/grid mismatch')
    by={}; checks=0; smoke=0
    for v in batches:
        b=v['batch']; stage=v['stage']; ov=validate(stage,b,v['records'])
        checks+=len(v['records'])
        if stage=='benchmark':
            by[b['kind'],b['size'],b['seed'],b['policy']]=(b,ov)
        else: smoke+=1
    boundary=read(d/'boundary.jsonl')
    need(len(boundary)==2 and [r['budget'] for r in boundary]==[6167,6168],'boundary grid')
    need(boundary[0]['exit']==3 and not boundary[0]['rows'] and 'GPU memory admission rejected' in boundary[0]['stderr'],'under-budget rejection')
    need(boundary[1]['exit']==0,'exact fit')
    validate('boundary',boundary[1]['rows'][0],boundary[1]['rows'][1:],6168); checks+=3
    invalid=read(d/'invalid.jsonl')
    need(len(invalid)==6 and all(r['exit']==2 and not r['stdout'] for r in invalid),'invalid input checks')
    need(status['benchmark_batches']==len(by)==80 and status['smoke_batches']==smoke==12 and
         status['boundary_cases']==2 and status['invalid_cases']==6,'status counts')
    aggregates=[]
    for k,n in CASES:
        for policy in POLICIES:
            entries=[by[k,n,s*100,policy] for s in SEEDS]
            baselines=[by[k,n,s*100,'serial'][0] for s in SEEDS]
            walls=[b['wall_ns'] for b,_ in entries]
            ratios=[base['wall_ns']/w for base,w in zip(baselines,walls)]
            inclusive=[(base['wall_ns']+base['setup_ns']+base['close_ns'])/
                       (b['wall_ns']+b['setup_ns']+b['close_ns']) for base,(b,_) in zip(baselines,entries)]
            aggregates.append(dict(kind=k,size=n,policy=policy,replicas=len(entries),
                median_batch_ms=round(statistics.median(walls)/1e6,5),
                median_paired_speedup=round(statistics.median(ratios),5),
                min_paired_speedup=round(min(ratios),5),max_paired_speedup=round(max(ratios),5),
                median_paired_inclusive_speedup=round(statistics.median(inclusive),5),
                positive_event_overlap_batches=sum(ov>0 for _,ov in entries),
                median_event_overlap_us=round(statistics.median(ov for _,ov in entries)/1000,3)))
    return dict(gpu=probe['name'],benchmark_batches=len(by),benchmark_jobs=len(by)*JOBS,
        smoke_batches=smoke,verified_job_records=checks,cpu_reference_records=len(refs),
        boundary_cases=2,invalid_cases=len(invalid),aggregates=aggregates,
        sha256={p.name:hashlib.sha256(p.read_bytes()).hexdigest() for p in sorted(d.iterdir())
                if p.is_file() and p.name!='verified-summary.json'})


if __name__=='__main__':
    ap=argparse.ArgumentParser(description=__doc__); ap.add_argument('directory',type=Path)
    print(json.dumps(verify(ap.parse_args().directory),indent=2,sort_keys=True))
