"""Offline strict verifier for the paired physical Phase 4F pilot."""
import argparse
import hashlib
import json
from pathlib import Path
import statistics

from auto_concurrent_experiment import fields
from persistent_experiment import BUDGET, SEEDS, SHAPES


def require(value, message):
    if not value: raise ValueError(message)


def records(log):
    return [json.loads(line) for line in log.splitlines() if line.startswith('{')]


def events(rows,event):
    return [fields(r) for r in rows if r.get('event')==event]


def p95(a):
    a=sorted(a)
    return a[(95*len(a)+99)//100-1]


def verify(directory):
    def read(name): return json.loads((directory/name).read_text())
    gpu,status=read('gpu-probe.json'),read('status.json')
    require(gpu['mode']=='native' and gpu['backend']=='cuda' and gpu['device']==0,'not native CUDA')
    require(status==dict(state='passed',mode='physical_native',trials=10,tasks=90),'status matrix')
    rr=read('references.json')
    refs={(r['workload'],r['size'],r['seed']):r['digest'] for r in rr}
    require(len(refs)==len(rr)==55 and all(r['backend']=='cpu' and r['verified'] for r in rr),'reference matrix')
    represented=set()
    def outputs(rows, expected):
        found={}
        for r in rows:
            if r.get('contract')!=1: continue
            key=(r['workload'],r['size'],r['seed'])
            require(key in expected and key not in found and r['backend']=='cuda' and r['mode']=='native' and
                    r['device']==0 and r['verified'] is True and r['repeat']==0 and r['digest']==refs[key],
                    'wrong, extra or duplicate output')
            require(all(type(r[x]) is int and r[x]>=0 for x in ('setup_ns','total_ns','h2d_ns','compute_ns','d2h_ns')),'timing')
            found[key]=r; represented.add(key)
        require(set(found)==set(expected),'missing outputs')
        return found
    trials=read('trials.json')
    require(len(trials)==10,'missing trials')
    pairs={}; measured=0
    for i,t in enumerate(trials):
        seed,mode=t['seed'],t['mode']
        require(seed==SEEDS[i//2] and mode==(('oneshot','persistent') if i//2%2==0 else ('persistent','oneshot'))[i%2],
                'trial order mismatch')
        tasks=t['tasks']
        require(len(tasks)==9 and len({r['task'] for r in tasks})==9 and t['span_ns']>0 and t['startup_ns']>0,'trial size')
        expected=[(k,n,seed*100+j) for j,(k,n) in enumerate(k for k in SHAPES for _ in range(3))]
        require([(r['kind'],r['size'],r['seed']) for r in tasks]==expected,'workload schedule')
        observed=outputs(t['worker'],expected)
        latencies=events(t['coordinator'],'task_latency')
        reserve=events(t['coordinator'],'gpu_memory_reserve')
        release=events(t['coordinator'],'gpu_memory_release')
        require(len(latencies)==len(reserve)==len(release)==9,'missing lifecycle records')
        require({r['task'] for r in reserve}=={r['task'] for r in release}=={r['task'] for r in tasks},'reservation identities')
        require(all(r['worker']==2 and r['budget_bytes']==BUDGET and 0<r['bytes']<=BUDGET for r in reserve),'reservation cap')
        require({(r['task'],r['bytes']) for r in reserve}=={(r['task'],r['bytes']) for r in release},'release mismatch')
        for j,(row,key) in enumerate(zip(tasks,expected)):
            f=row['latency']; rec=observed[key]
            require(f in latencies and f['task_id']==row['task'] and f['worker_id']==2 and f['exit']==0 and f['state']==2
                    and row['result']==[row['task'],2,0,2],'bad terminal status')
            require(all(f[k]>=0 for k in ('queue_wait_ms','dispatch_to_result_ms','end_to_end_ms')),'negative runtime timing')
            if mode=='persistent':
                require(rec['persistent']==1 and rec['task_id']==row['task'] and rec['epoch']>0 and
                        rec['cache_hit']==(j%3!=0),'bad cache/task identity')
                require(rec['setup_ns']==0 if rec['cache_hit'] else rec['setup_ns']>0,'cache setup mismatch')
            else: require('persistent' not in rec,'baseline was persistent')
        if mode=='persistent':
            pids={r['pid'] for r in observed.values()}
            dispatch=events(t['worker'],'persistent_cuda_dispatch')
            ready=events(t['worker'],'persistent_cuda_ready')
            require(len(pids)==len(ready)==1 and ready[0]['pid'] in pids and len(dispatch)==9,'service PID changed')
            require({(r['task_id'],r['epoch'],r['pid']) for r in dispatch}==
                    {(r['task_id'],r['epoch'],r['pid']) for r in observed.values()},'dispatch identity mismatch')
        pairs.setdefault(seed,{})[mode]=dict(span_ns=t['span_ns'],startup_ns=t['startup_ns'],
             median_dispatch_ms=statistics.median(r['latency']['dispatch_to_result_ms'] for r in tasks),
             p95_end_to_end_ms=p95([r['latency']['end_to_end_ms'] for r in tasks]),
             median_setup_ns=statistics.median(r['setup_ns'] for r in observed.values()))
        measured+=len(observed)
    f=read('fault.json')
    obs=f['observations']
    require([r['case'] for r in obs]==['death','timeout','over_budget'],'fault cases')
    fr=outputs(f['worker'],[('vadd',257,10001),('vadd',257,10002)])
    resets=[r for r in f['worker'] if r.get('event')=='persistent_cuda_reset']
    require(len(resets)==2,'reset count')
    for row,seed,state in zip(obs,(10001,10002),(3,4)):
        require(row['result']==[row['task'],2,-1,state] and row['recovery_result']==[row['recovery_task'],2,0,2] and
                row['old_pid']!=row['new_pid'] and row['dispatch']['pid']==row['old_pid'] and
                row['recovery_dispatch']['pid']==row['new_pid'] and fr['vadd',257,seed]['pid']==row['new_pid'],
                'fault recovery mismatch')
    require(obs[-1]['pending'] and obs[-1]['task'] not in {r['task'] for r in events(f['coordinator'],'gpu_memory_reserve')},'budget bypass')
    direct=read('direct.json')
    require([r['name'] for r in direct]==['budget','malformed','sanitizer'],'direct cases')
    require(direct[0]['exit']==3 and direct[0]['budget']==3084 and direct[0]['replies']==['DONE_V1|1|1|0','DONE_V1|2|1|0','DONE_V1|3|1|3'],'budget edge')
    br=outputs(records(direct[0]['log']),[('vadd',257,8801),('vadd',257,8802)])
    require(not br['vadd',257,8801]['cache_hit'] and br['vadd',257,8802]['cache_hit'],'exact budget reuse')
    require(direct[1]['exit']==2 and direct[1]['replies']==[''],'malformed service request accepted')
    checked_shapes=[('vadd',257),('vadd',257),('reduce',65537),('reduce',65537),('matmul',33),('matmul',33)]
    sr=outputs(records(direct[2]['log']),[(k,n,8810+j) for j,(k,n) in enumerate(checked_shapes)])
    require(direct[2]['exit']==0 and direct[2]['sanitizer'] and 'ERROR SUMMARY: 0 errors' in direct[2]['log'] and
            'LEAK SUMMARY: 0 bytes leaked' in direct[2]['log'],'sanitizer failed')
    require(all(sr[k,n,8810+j]['cache_hit']==bool(j%2) for j,(k,n) in enumerate(checked_shapes)),'sanitizer cache sequence')
    require(represented==set(refs) and len(read('invalid.json'))==3 and all(r['exit']==1 for r in read('invalid.json')),'validation incomplete')
    ratios={}
    for key in ('span_ns','median_dispatch_ms','p95_end_to_end_ms','startup_plus_span_ns'):
        values=[]
        for pair in pairs.values():
            def val(m):
                return pair[m]['startup_ns']+pair[m]['span_ns'] if key=='startup_plus_span_ns' else pair[m][key]
            require(val('persistent')>0,'zero measured denominator')
            values.append(val('oneshot')/val('persistent'))
        ratios[key]=dict(median=statistics.median(values),min=min(values),max=max(values),paired=values)
    return dict(gpu=gpu,benchmark_tasks=measured,paired_trials=len(pairs),reference_jobs=len(refs),
                verified_job_records=measured+2+2+6,cache_hits=30,cache_misses=15,
                faults=['daemon_death','task_timeout'],direct_memcheck_jobs=6,pairs=pairs,ratios=ratios,
                raw_sha256={name:hashlib.sha256((directory/name).read_bytes()).hexdigest()
                            for name in ('gpu-probe.json','status.json','references.json','trials.json','fault.json','direct.json','invalid.json')})


if __name__=='__main__':
    ap=argparse.ArgumentParser(description=__doc__)
    ap.add_argument('directory',type=Path)
    print(json.dumps(verify(ap.parse_args().directory),indent=2,sort_keys=True))
