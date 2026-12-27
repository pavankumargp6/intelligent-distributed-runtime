"""Independently replay Phase 4C evidence, including every adaptive update."""
import argparse
from collections import Counter, defaultdict
import hashlib
import json
import math
from pathlib import Path
import random
import statistics
import sys

from auto_concurrent_experiment import POLICIES, TRACE_SEEDS, CASES, FIRST_CASES, trace


def require(ok,msg):
    if not ok:
        raise ValueError(msg)


def rows(path):
    return [json.loads(line) for line in path.read_text().splitlines()]


def key(r):
    return r['kind'],r['size'],r['repeats']


def quantile(values,p):
    return sorted(values)[math.ceil(p*len(values))-1]


def verify(d,cpu_only=False,first_pilot=False,diagnose_overlap=False):
    cases=FIRST_CASES if first_pilot else CASES
    status=json.loads((d/'status.json').read_text())
    require(status['state']=='passed' and status['mode']==('synthetic_profile_cpu_only_test' if cpu_only else 'physical_native'),'status/mode')
    seeds=TRACE_SEEDS[:1] if cpu_only else TRACE_SEEDS
    policies=('confidence-eft',) if cpu_only else POLICIES
    priors={}
    profile=(d/'profile.txt').read_text().splitlines()
    require(profile[0]=='IDR_AUTO_PROFILE_V1','profile header')
    for line in profile[1:]:
        k,n,w,r,b,o,c,x=line.split()
        require(w=='0' and b in ('cpu','cuda') and min(map(int,[o,c,x]))>=0,'profile values')
        priors[(k,int(n),int(r),b)]=sum(map(int,(o,c,x)))
    if not cpu_only:
        p=json.loads((d/'gpu-probe.json').read_text())
        require(p['mode']=='native' and p['backend']=='cuda' and p['device']==0,'no physical CUDA probe')
        cal=rows(d/'calibration.jsonl')
        require(len(cal)==18 and {(key(r),r['backend'],r['seed']) for r in cal}==
                {(c,b,s) for c in cases for b in ('cpu','cuda') for s in (4001,4002,4003)},'calibration grid')
        for c in cases:
            for seed in (4001,4002,4003):
                pair=[r for r in cal if key(r)==c and r['seed']==seed]
                require(len({r['digest'] for r in pair})==1,'calibration paired digest')
            for b in ('cpu','cuda'):
                group=[r for r in cal if key(r)==c and r['backend']==b]
                require(all(r['wall_ns']==r['residual_ns']+r['compute_ns']+r['transfer_ns'] and
                            min(r['residual_ns'],r['compute_ns'],r['transfer_ns'])>=0 for r in group),'calibration accounting')
                reconstructed=sum(round(statistics.median(r[f] for r in group)/1000) for f in
                                  ('residual_ns','compute_ns','transfer_ns'))
                require(priors[(*c,b)]==reconstructed,'profile mismatch')
    refs=rows(d/'references.jsonl')
    expected={(s,j['seed']):j for s in seeds for j in trace(s,cpu_only,first_pilot)}
    ref_by={(r['trace_seed'],r['seed']):r for r in refs}
    require(len(refs)==len(expected)==len(ref_by) and set(ref_by)==set(expected),'reference grid')
    require(all(key(r)==key(expected[k]) for k,r in ref_by.items()),'reference workload mismatch')
    evaluation=rows(d/'evaluation.jsonl'); events=rows(d/'events.jsonl'); records=rows(d/'worker_records.jsonl')
    order=rows(d/'run_order.jsonl')
    expected_order=[]
    for s in seeds:
        p=list(policies); random.Random(s+10000).shuffle(p)
        expected_order.extend(dict(trace_seed=s,policy=x) for x in p)
    require(order==expected_order,'run order')
    require(len(evaluation)==len(expected)*len(policies)==status['tasks'] and
            len(events)==2*len(evaluation) and len(records)==sum(r['repeats'] for r in evaluation)==status['records'] and
            len(order)==status['bursts'],'incomplete evaluation counts')
    require({(r['trace_seed'],r['seed'],r['policy']) for r in evaluation}==
            {(s,j,p) for s,j in expected for p in policies},'evaluation grid')
    by_records=defaultdict(list)
    for r in records: by_records[(r['trace_seed'],r['policy'],r['seed'])].append(r)
    summaries=[]; n_updates=0; margin_dispatches=0
    for run in order:
        seed,policy=run['trace_seed'],run['policy']
        group=[r for r in evaluation if r['trace_seed']==seed and r['policy']==policy]
        ev=[r for r in events if r['trace_seed']==seed and r['policy']==policy]
        by_id={r['task_id']:r for r in group}
        require(len(by_id)==len(group) and len(ev)==2*len(group),'duplicate task or event count')
        model={}; forecasts={}; completed=set(); active={}; intervals=defaultdict(list); update_count=0; margin_count=0
        for e in ev:
            r=by_id[e['task']]; b=r['backend']; k=(*key(r),b)
            require(e['backend']==b and e['worker']==r['worker']==(1 if b=='cpu' else 2),'dispatch/backend mapping')
            require(b=='cpu' or not cpu_only,'CPU test used CUDA')
            prior=priors[k]; count,mean,residual=model.get(k,(0,prior,0))
            if e['event']=='auto_forecast':
                require(e['task'] not in forecasts and b not in active,'duplicate dispatch or occupied worker')
                margin=residual if policy=='confidence-eft' and count>=3 else 0
                prediction=(mean if policy in ('adaptive-eft','confidence-eft') else prior)+margin
                require(e['predicted_us']==prediction and e['start_us']>=r['submitted_us'],'dispatch forecast mismatch')
                if margin: margin_count+=1
                forecasts[e['task']]=e; active[b]=e['task']
            elif e['event']=='auto_observation':
                require(e['task'] in forecasts and e['task'] not in completed and active.get(b)==e['task'],'unmatched completion')
                f=forecasts[e['task']]
                require(e['attempt']==1 and e['exit']==0 and e['state']==2 and e['predicted_us']==f['predicted_us'] and
                        e['service_us']>0 and e['queue_us']>=0 and e['service_us']==r['service_us'] and
                        e['queue_us']==r['queue_us'] and e['submitted_us']==r['submitted_us'] and
                        e['finished_us']==r['finished_us'],'terminal observation mismatch')
                require(abs(e['finished_us']-f['start_us']-e['service_us'])<=2 and
                        abs(f['start_us']-e['submitted_us']-e['queue_us'])<=2,'monotonic timing mismatch')
                learn=policy in ('adaptive-eft','confidence-eft')
                require(e['learned']==int(learn),'unexpected learning')
                if learn:
                    sample=e['service_us']; residual=(3*residual+abs(sample-mean)+2)//4
                    mean=(3*mean+sample+2)//4; count+=1
                    require((e['samples'],e['mean_us'],e['residual_us'])==(count,mean,residual),'EWMA update mismatch')
                    model[k]=(count,mean,residual); update_count+=1
                else:
                    require((e['samples'],e['mean_us'],e['residual_us'])==(0,0,0),'static model changed')
                intervals[b].append((f['start_us'],e['finished_us']))
                completed.add(e['task']); del active[b]
            else: raise ValueError('unknown event')
        require(completed==set(by_id) and not active,'unfinished burst')
        for r in group:
            ref=ref_by[(seed,r['seed'])]
            rr=by_records[(seed,policy,r['seed'])]
            require(key(r)==key(ref) and r['digest']==ref['digest'] and r['verified'] is True,'reference mismatch')
            require(len(rr)==r['repeats'] and all(x['contract']==1 and x['mode']=='native' and
                    x['backend']==r['backend'] and x['workload']==r['kind'] and x['size']==r['size'] and
                    x['repeat']==i and x['verified'] is True and x['digest']==r['digest']
                    for i,x in enumerate(rr)),'worker repeat verification')
        overlap=sum(max(0,min(b,d)-max(a,c)) for a,b in intervals['cpu'] for c,d in intervals['cuda'])
        if not cpu_only and not first_pilot and not diagnose_overlap:
            require(overlap>0,'no observed simultaneous worker occupancy')
        span=max(r['finished_us'] for r in group)-min(r['submitted_us'] for r in group)
        lat=[r['queue_us']+r['service_us'] for r in group]
        n_updates+=update_count; margin_dispatches+=margin_count
        summaries.append(dict(**run,tasks=len(group),cpu=sum(r['backend']=='cpu' for r in group),
                              cuda=sum(r['backend']=='cuda' for r in group),overlap_us=overlap,
                              span_us=span,throughput_tasks_s=len(group)*1e6/span,
                              p50_us=statistics.median(lat),p95_us=quantile(lat,.95),p99_us=quantile(lat,.99),
                              updates=update_count,margin_dispatches=margin_count))
    aggregate=[]
    for p in policies:
        g=[r for r in summaries if r['policy']==p]
        aggregate.append(dict(policy=p,bursts=len(g),tasks=sum(r['tasks'] for r in g),
                              cpu=sum(r['cpu'] for r in g),cuda=sum(r['cuda'] for r in g),
                              updates=sum(r['updates'] for r in g),margin_dispatches=sum(r['margin_dispatches'] for r in g),
                              **{f'median_{f}':statistics.median(r[f] for r in g) for f in
                                 ('span_us','throughput_tasks_s','p50_us','p95_us','p99_us','overlap_us')}))
    if cpu_only: require(n_updates==len(evaluation) and margin_dispatches>0,'adaptive smoke did not exercise margin')
    return dict(mode=status['mode'],protocol='short-interval-v1' if first_pilot else 'replay-paced-v2',
                concurrency_gate_passed=None if cpu_only else all(r['overlap_us']>0 for r in summaries),
                overlap_bursts=sum(r['overlap_us']>0 for r in summaries),gpu=None if cpu_only else p_device(d),tasks=len(evaluation),bursts=len(order),
                records=len(records),updates=n_updates,margin_dispatches=margin_dispatches,
                per_burst=summaries,aggregate=aggregate,
                sha256={p.name:hashlib.sha256(p.read_bytes()).hexdigest() for p in sorted(d.iterdir())
                        if p.is_file() and p.name!='verified-summary.json'})


def p_device(d):
    return json.loads((d/'gpu-probe.json').read_text())['name']


if __name__=='__main__':
    ap=argparse.ArgumentParser(description=__doc__)
    ap.add_argument('directory',type=Path)
    ap.add_argument('--cpu-only-test',action='store_true')
    ap.add_argument('--first-pilot',action='store_true',help='audit initial pilot without suppressing its failed concurrency gate')
    ap.add_argument('--diagnose-overlap',action='store_true',help='replay all other gates and report every overlap result; nonzero if strict overlap gate fails')
    a=ap.parse_args()
    result=verify(a.directory,a.cpu_only_test,a.first_pilot,a.diagnose_overlap)
    print(json.dumps(result,indent=2,sort_keys=True))
    if a.diagnose_overlap and not a.cpu_only_test and not a.first_pilot and not result['concurrency_gate_passed']:
        sys.exit(1)
