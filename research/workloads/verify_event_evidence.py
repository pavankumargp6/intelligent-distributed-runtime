"""Independent verification of Phase 4G native evidence (no mock speedups)."""
import argparse
import hashlib
import json
from pathlib import Path
import statistics

from event_dispatch_experiment import SEEDS, SHAPES, BUDGET
from verify_persistent_evidence import require, events, p95


def verify(directory):
    def read(name): return json.loads((directory/name).read_text())
    gpu,status=read('gpu-probe.json'),read('status.json')
    require(gpu['mode']=='native' and gpu['backend']=='cuda' and gpu['device']==0,'not native CUDA')
    require(status==dict(state='passed',mode='physical_native',trials=10,tasks=90),'incomplete run')
    controls=read('control.json'); echo=read('wrong-echo.json')
    require(controls['mode']=='control_only' and controls['cases']==[
        'same_second_heartbeats','identical_signed_replay_rejected','idle_timeout',
        'duplicate_wait_rejected','registration_generation_cancel','pipelining_cancel',
        'disconnect_no_lease','fresh_wait_dispatch_and_wrong_epoch_rejection',
        'submission_wakes_parked_waiter'] and controls['dispatch_count']==2 and
        850<=controls['idle_wait_ms']<=2500 and 0<=controls['submit_to_assignment_ms']<1000 and
        controls['heartbeat_requests']==12 and controls['distinct_heartbeat_seconds']<12,
        'incomplete control checks')
    require(echo==dict(mode='control_only',case='wrong_signed_response_nonce',rejected=True),'wrong nonce test')
    rr=read('references.json')
    refs={(r['workload'],r['size'],r['seed']):r['digest'] for r in rr}
    require(len(refs)==len(rr)==47 and all(r['backend']=='cpu' and r['verified'] for r in rr),'reference matrix')
    represented=set()
    def outputs(rows,expected):
        found={}
        for r in rows:
            if r.get('contract')!=1: continue
            key=(r['workload'],r['size'],r['seed'])
            require(key in expected and key not in found and r['backend']=='cuda' and r['mode']=='native' and
                    r['persistent']==1 and r['device']==0 and r['verified'] is True and
                    r['repeat']==0 and r['digest']==refs[key],'wrong, extra or duplicate output')
            require(all(type(r[x]) is int and r[x]>=0 for x in ('setup_ns','total_ns','h2d_ns','compute_ns','d2h_ns')),'timing')
            found[key]=r; represented.add(key)
        require(set(found)==set(expected),'missing output')
        return found
    trials=read('trials.json')
    require(len(trials)==10,'trial matrix')
    pairs={}; measured=0; hit_counts={'poll':0,'event':0}
    for i,t in enumerate(trials):
        seed,mode=t['seed'],t['mode']
        require(seed==SEEDS[i//2] and mode==(('poll','event') if i//2%2==0 else ('event','poll'))[i%2],
                'trial order')
        tasks=t['tasks']
        require(len(tasks)==9 and len({r['task'] for r in tasks})==9 and t['span_ns']>0 and t['startup_ns']>0,'trial size')
        expected=[(k,n,seed*100+j) for j,(k,n) in enumerate(k for k in SHAPES for _ in range(3))]
        require([(r['kind'],r['size'],r['seed']) for r in tasks]==expected,'workload schedule')
        observed=outputs(t['worker'],expected)
        latencies=events(t['coordinator'],'task_latency')
        reserve=events(t['coordinator'],'gpu_memory_reserve')
        release=events(t['coordinator'],'gpu_memory_release')
        require(len(latencies)==len(reserve)==len(release)==9,'missing lifecycle')
        require({r['task'] for r in reserve}=={r['task'] for r in release}=={r['task'] for r in tasks},'reservation identity')
        require(all(r['worker']==2 and r['budget_bytes']==BUDGET and 0<r['bytes']<=BUDGET for r in reserve),'reservation cap')
        require({(r['task'],r['bytes']) for r in reserve}=={(r['task'],r['bytes']) for r in release},'release mismatch')
        for j,(row,key) in enumerate(zip(tasks,expected)):
            f=row['latency']; rec=observed[key]
            require(f in latencies and f['task_id']==row['task'] and f['worker_id']==2 and f['exit']==0 and f['state']==2
                    and row['result']==[row['task'],2,0,2],'terminal status')
            require(all(f[k]>=0 for k in ('queue_wait_ms','dispatch_to_result_ms','end_to_end_ms')),'negative runtime timing')
            require(rec['task_id']==row['task'] and rec['epoch']>0 and rec['cache_hit']==(j%3!=0),'cache identity')
            require(rec['setup_ns']==0 if rec['cache_hit'] else rec['setup_ns']>0,'cache timing')
            hit_counts[mode]+=int(rec['cache_hit'])
        pids={r['pid'] for r in observed.values()}
        dispatch=events(t['worker'],'persistent_cuda_dispatch')
        ready=events(t['worker'],'persistent_cuda_ready')
        require(len(pids)==len(ready)==1 and ready[0]['pid'] in pids and len(dispatch)==9,'service changed')
        require({(r['task_id'],r['epoch'],r['pid']) for r in dispatch}==
                {(r['task_id'],r['epoch'],r['pid']) for r in observed.values()},'dispatch identity')
        event_dispatches=events(t['coordinator'],'event_wait_dispatch')
        require(len(event_dispatches)==(9 if mode=='event' else 0),'wrong dispatch mode')
        require(len([r for r in t['worker'] if r.get('event')=='event_dispatch_enabled'])==(1 if mode=='event' else 0),'wrong worker mode')
        if mode=='event':
            bad={'event_response_mismatch','heartbeat_failed','heartbeat_rejected','worker_verify_failed',
                 'task_request_failed','task_accept_failed','task_result_retry'}
            require(not any(r.get('event') in bad for r in t['worker']),'event transport or auth failure')
            require(not any(r.get('event')=='auth_failed' for r in t['coordinator']),'event auth failure')
        pairs.setdefault(seed,{})[mode]=dict(span_ns=t['span_ns'],startup_ns=t['startup_ns'],
             median_dispatch_ms=statistics.median(r['latency']['dispatch_to_result_ms'] for r in tasks),
             median_queue_ms=statistics.median(r['latency']['queue_wait_ms'] for r in tasks),
             p95_end_to_end_ms=p95([r['latency']['end_to_end_ms'] for r in tasks]),
             median_setup_ns=statistics.median(r['setup_ns'] for r in observed.values()))
        measured+=len(observed)
    f=read('fault.json'); obs=f['observations']
    require([r['case'] for r in obs]==['death','timeout','over_budget'],'fault cases')
    fr=outputs(f['worker'],[('vadd',257,10001),('vadd',257,10002)])
    require(len([r for r in f['worker'] if r.get('event')=='persistent_cuda_reset'])==2,'reset count')
    for row,seed,state in zip(obs,(10001,10002),(3,4)):
        require(row['result']==[row['task'],2,-1,state] and row['recovery_result']==[row['recovery_task'],2,0,2] and
                row['old_pid']!=row['new_pid'] and row['dispatch']['pid']==row['old_pid'] and
                row['recovery_dispatch']['pid']==row['new_pid'] and fr['vadd',257,seed]['pid']==row['new_pid'],
                'recovery mismatch')
    require(obs[-1]['pending'] and obs[-1]['task'] not in {r['task'] for r in events(f['coordinator'],'gpu_memory_reserve')},'budget bypass')
    require(represented==set(refs) and hit_counts=={'poll':30,'event':30},'incomplete coverage')
    ratios={}
    for key in ('span_ns','median_dispatch_ms','median_queue_ms','p95_end_to_end_ms','startup_plus_span_ns'):
        values=[]
        for pair in pairs.values():
            def val(mode):
                return pair[mode]['startup_ns']+pair[mode]['span_ns'] if key=='startup_plus_span_ns' else pair[mode][key]
            # Millisecond-rounded timings may have zero denominator. Do not
            # manufacture a speedup; preserve the underlying per-pair values.
            values.append(val('poll')/val('event') if val('event')>0 else None)
        ratios[key]=dict(paired=values,median=statistics.median(values) if None not in values else None,
                         min=min(values) if None not in values else None,max=max(values) if None not in values else None)
    files=('gpu-probe.json','status.json','references.json','trials.json','fault.json','control.json','wrong-echo.json')
    return dict(gpu=gpu,benchmark_tasks=measured,paired_trials=len(pairs),reference_jobs=len(refs),
                verified_job_records=measured+2,cache_hits=hit_counts,controls=controls,
                faults=['daemon_death','task_timeout'],pairs=pairs,ratios=ratios,
                raw_sha256={name:hashlib.sha256((directory/name).read_bytes()).hexdigest() for name in files})


if __name__=='__main__':
    ap=argparse.ArgumentParser(description=__doc__)
    ap.add_argument('directory',type=Path)
    print(json.dumps(verify(ap.parse_args().directory),indent=2,sort_keys=True))
