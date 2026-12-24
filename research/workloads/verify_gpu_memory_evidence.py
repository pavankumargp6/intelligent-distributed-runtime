"""Independently check admission transitions, byte counts, output and reservation balance."""
import argparse
import hashlib
import json
from pathlib import Path

from gpu_memory_experiment import CASES, HIGH, LOW, SEEDS


def require(ok,msg):
    if not ok:
        raise ValueError(msg)


def read(path):
    return [json.loads(l) for l in path.read_text().splitlines()]


def payload(kind,size):
    if kind=='vadd': return 12*size
    if kind=='matmul': return 12*size**2
    if kind=='reduce': return 4*size+8+8*min(1024,(size+255)//256)
    raise ValueError(kind)


def verify(d):
    probe=json.loads((d/'gpu-probe.json').read_text())
    require(probe['mode']=='native' and probe['backend']=='cuda','physical probe')
    status=json.loads((d/'status.json').read_text())
    direct=read(d/'direct.jsonl'); tasks=read(d/'tasks.jsonl')
    records=read(d/'worker_records.jsonl'); events=read(d/'events.jsonl'); probes=read(d/'memory_probes.jsonl')
    require(status==dict(state='passed',mode='physical_native',trials=3,tasks=18,records=36,direct_cases=6),'status')
    require(len(tasks)==18 and len(records)==36 and len(direct)==6 and len(probes)==6,'counts')
    require({(r['kind'],r['size'],r['budget']-payload(r['kind'],r['size'])) for r in direct}==
        {(k,n,delta) for k,n in [('vadd',1024),('matmul',32),('reduce',257)] for delta in (-1,0)},'direct grid')
    for r in direct:
        req=payload(r['kind'],r['size']); require(req==r['required'],'direct byte accounting')
        if r['budget']<req:
            require(r['exit']==3 and not r['records'] and 'GPU memory admission rejected' in r['stderr'],'native rejection')
        else:
            rr=r['records']; require(r['exit']==0 and len(rr)==1 and rr[0]['backend']=='cuda' and
                rr[0]['mode']=='native' and rr[0]['verified'] and rr[0]['digest']==r['reference'] and
                rr[0]['device_payload_bytes']==req,'native boundary execution')
    total_gpu=0; releases=0; fallbacks=0
    for s in SEEDS:
        tt=[r for r in tasks if r['trial']==s]
        require(len(tt)==len(CASES) and [r['index'] for r in tt]==list(range(len(CASES))),'task grid')
        by={r['task']:r for r in tt}
        require(len(by)==len(tt) and len({r['seed'] for r in tt})==len(tt),'unique tasks')
        pp=[r for r in probes if r['trial']==s]
        require({(r['supplier'],r['budget_bytes']) for r in pp}=={('low',LOW),('high',HIGH)},'negotiated probes')
        for r in pp:
            require(0<r['free_bytes']<=r['total_bytes'] and r['budget_bytes']<=r['free_bytes']-64*1024**2,'probe guard')
        for i,r in enumerate(tt):
            role,k,n,w,repeats=CASES[i]
            require((r['role'],r['kind'],r['size'],r['worker'],r['repeats'],r['seed'],r['state'],r['exit'])==
                    (role,k,n,w,repeats,s*100+i,2,0),'task fields')
            req=payload(k,n)
            require((r.get('pending_under_low') is True)==(role=='pending'),'queue transition')
            rr=[x for x in records if x['trial']==s and x['seed']==r['seed']]
            supplier='cpu' if w==1 else 'high' if role=='pending' else 'low'
            require(len(rr)==repeats and all(x['supplier']==supplier and x['backend']==('cpu' if w==1 else 'cuda') and
                x['mode']=='native' and x['workload']==k and x['size']==n and x['verified'] and x['digest']==r['digest'] and
                x['repeat']==j and x['device_payload_bytes']==(0 if w==1 else req) for j,x in enumerate(rr)),'output evidence')
            if w==1: require(req>LOW,'fallback feasibility'); fallbacks+=1
            else: total_gpu+=1
        budget=0; active=None; completed=set(); capabilities=[]
        for e in [r for r in events if r['trial']==s]:
            require(e['worker']==2,'memory event worker')
            if e['event']=='gpu_memory_capability':
                require(active is None,'registration during active reservation')
                budget=e['budget_bytes']; capabilities.append(budget)
            elif e['event']=='gpu_memory_reserve':
                t=by[e['task']]
                require(active is None and t['worker']==2 and t['task'] not in completed and
                        e['bytes']==payload(t['kind'],t['size']) and e['budget_bytes']==budget and 0<e['bytes']<=budget,'invalid reservation')
                require((budget==HIGH)==(t['role']=='pending'),'oversized assignment before uplift')
                active=(e['task'],e['bytes'])
            elif e['event']=='gpu_memory_release':
                require(active==(e['task'],e['bytes']),'unbalanced release')
                completed.add(e['task']); active=None; releases+=1
            else: raise ValueError('unknown event')
        require(active is None and capabilities==[LOW,HIGH] and completed=={r['task'] for r in tt if r['worker']==2},'incomplete reservation replay')
    require(total_gpu==15 and releases==15 and fallbacks==3,'coverage')
    return dict(gpu=probe['name'],trials=3,tasks=18,records=36,cuda_tasks=total_gpu,cpu_fallbacks=fallbacks,
                pending_then_dispatched=3,reservations=releases,releases=releases,direct_rejections=3,direct_exact_fits=3,
                sha256={p.name:hashlib.sha256(p.read_bytes()).hexdigest() for p in sorted(d.iterdir()) if p.is_file() and p.name!='verified-summary.json'})

if __name__=='__main__':
    ap=argparse.ArgumentParser(description=__doc__); ap.add_argument('directory',type=Path)
    print(json.dumps(verify(ap.parse_args().directory),indent=2,sort_keys=True))
