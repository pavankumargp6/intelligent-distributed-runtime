"""Independent replay of Phase 4H physical task/arena/stream evidence."""
import argparse
import hashlib
import json
from pathlib import Path
import statistics

from stream_experiment import BUDGET, SEEDS, SHAPES, REPEATS
from verify_persistent_evidence import require, events, p95
from auto_concurrent_experiment import fields


def payload(kind,n):
    if kind=='vadd': return 12*n
    if kind=='matmul': return 12*n*n
    if kind=='reduce': return 4*n+8+8*min(1024,(n+255)//256)
    raise ValueError('unknown kind')


def verify(directory):
    def read(n): return json.loads((directory/n).read_text())
    gpu,status=read('gpu-probe.json'),read('status.json')
    require(gpu['mode']=='native' and gpu['backend']=='cuda' and gpu['device']==0,'native CUDA probe')
    require(status==dict(state='passed',mode='physical_native',trials=10,tasks=60),'incomplete trial matrix')
    rr=read('references.json')
    refs={(r['workload'],r['size'],r['seed']):r['digest'] for r in rr}
    require(len(rr)==len(refs)==32 and all(r['backend']=='cpu' and r['verified'] is True for r in rr),'reference matrix')
    represented=set()

    def lifecycle(records,cap,expected):
        active={}; seen=set(); released=set(); peak=0; peak_bytes=0
        for rec in records:
            if rec['event'] not in ('gpu_memory_reserve','gpu_memory_release'): continue
            r=fields(rec); id=r['task']; b=r['bytes']
            require(id in expected and r['worker']==2,'unexpected reservation identity')
            want=(payload(*expected[id][:2])+7)&~7
            require(b==want,'reservation byte mismatch')
            if rec['event']=='gpu_memory_reserve':
                require(id not in seen and r['budget_bytes']==BUDGET,'duplicate/bad budget')
                seen.add(id); active[id]=b
                peak=max(peak,len(active)); peak_bytes=max(peak_bytes,sum(active.values()))
                require(len(active)<=cap and sum(active.values())<=BUDGET,'aggregate cap violated')
            else:
                require(active.pop(id,None)==b and id not in released,'release mismatch')
                released.add(id)
        require(not active and seen==released==set(expected),'unbalanced lifecycle')
        return peak,peak_bytes

    def outputs(records,expected):
        found={}
        for r in records:
            if r.get('contract')!=1: continue
            key=(r['workload'],r['size'],r['seed'])
            ident=(r['task_id'],r['repeat'])
            require(r['task_id'] in expected and key==expected[r['task_id']][:3] and
                    0<=r['repeat']<expected[r['task_id']][3] and ident not in found,'missing/extra output identity')
            require(r['mode']=='native' and r['backend']=='cuda' and r['stream_service']==1 and
                    r['device']==0 and r['verified'] is True and r['digest']==refs[key],'bad native output')
            require(r['payload_bytes']==payload(*key[:2]) and r['reserved_bytes']==((r['payload_bytes']+7)&~7),'payload accounting')
            e=r['event_ns']
            require(len(e)==4 and all(type(x) is int and x>=0 for x in e) and e==sorted(e),'GPU event order')
            require([r[k] for k in ('h2d_ns','compute_ns','d2h_ns')]==[e[i+1]-e[i] for i in range(3)] and
                    type(r['total_ns']) is int and r['total_ns']>=0,'timing arithmetic')
            found[ident]=r; represented.add(key)
        require(set(found)=={(id,j) for id,v in expected.items() for j in range(v[3])},'incomplete native repeat matrix')
        return found

    def overlap(records):
        # Compare disjoint per-stream event intervals on a common device
        # origin; an interval overlap is not proof of SM occupancy.
        a=[r['event_ns'] for r in records if r['slot']==0]
        b=[r['event_ns'] for r in records if r['slot']==1]
        return sum(max(0,min(x[3],y[3])-max(x[0],y[0])) for x in a for y in b)

    trials=read('trials.json'); require(len(trials)==10,'trials')
    pairs={}; count=0; overlap_trials=0
    for i,t in enumerate(trials):
        seed,slots=t['seed'],t['slots']
        require(seed==SEEDS[i//2] and slots==((1,2) if i//2%2==0 else (2,1))[i%2],'paired order')
        tasks=t['tasks']; expected={r['task']:(r['kind'],r['size'],r['seed'],r['repeats']) for r in tasks}
        require(len(expected)==len(tasks)==6 and t['span_ns']>0 and t['startup_ns']>0 and
                list(expected.values())==[(k,n,seed*100+j,REPEATS) for j,(k,n) in enumerate(k for k in SHAPES for _ in range(2))],
                'workload matrix')
        found=outputs(t['worker'],expected); count+=len(found)
        peak,peak_bytes=lifecycle(t['coordinator'],slots,expected)
        require(peak==slots,'coordinator did not occupy all slots')
        ready=events(t['worker'],'persistent_cuda_ready'); dispatch=events(t['worker'],'stream_dispatch')
        cap=events(t['coordinator'],'cuda_stream_capability')
        stream_ready=[r for r in t['worker'] if r.get('event')=='stream_ready']
        enqueued=[r for r in t['worker'] if r.get('event')=='stream_enqueued']
        require(len(cap)==len(ready)==len(stream_ready)==1 and len(dispatch)==len(enqueued)==6,'stream registration/dispatch')
        require(cap[0]['slots']==slots and cap[0]['arena_bytes']==BUDGET and
                stream_ready[0]['slots']==slots and stream_ready[0]['arena_bytes']==BUDGET and
                stream_ready[0]['pinned_bytes']==BUDGET*slots and stream_ready[0]['pid']==ready[0]['pid'],'arena configuration')
        require(max(r['active'] for r in enqueued)==slots and
                all(0<r['occupied_bytes']<=BUDGET and 0<=r['slot']<slots for r in enqueued),'service overlap/cap')
        lat=events(t['coordinator'],'task_latency')
        require(len(lat)==6 and {r['task_id'] for r in lat}==set(expected),'terminal count')
        for task in tasks:
            id=task['task']; f=task['latency']
            require(f in lat and task['result']==[id,2,0,2] and f['task_id']==id and f['worker_id']==2 and f['state']==2 and f['exit']==0,'bad terminal')
            require(all(f[k]>=0 for k in ('queue_wait_ms','dispatch_to_result_ms','end_to_end_ms')),'latency')
            r=[d for d in dispatch if d['task_id']==id]; q=[d for d in enqueued if d['task_id']==id]
            require(len(r)==len(q)==1,'dispatch/enqueue identity')
            for j in range(REPEATS):
                rec=found[id,j]
                require(rec['epoch']==r[0]['epoch']==q[0]['epoch'] and rec['pid']==r[0]['pid']==q[0]['pid']==ready[0]['pid'] and
                        rec['slot']==r[0]['slot']==q[0]['slot'],'stream fencing')
        bad={'stream_reset','event_response_mismatch','heartbeat_failed','heartbeat_rejected','task_request_failed','task_accept_failed','auth_failed'}
        require(not any(r['event'] in bad for r in t['coordinator']+t['worker'] if 'event' in r),'unexpected trial control failure')
        ov=overlap(found.values())
        if slots==1: require(not ov,'single slot overlap')
        elif ov>0: overlap_trials+=1
        pairs.setdefault(seed,{})[str(slots)]=dict(span_ns=t['span_ns'],startup_ns=t['startup_ns'],
            p95_ms=p95([r['latency']['end_to_end_ms'] for r in tasks]),
            median_dispatch_ms=statistics.median(r['latency']['dispatch_to_result_ms'] for r in tasks),
            event_overlap_ns=ov,peak_slots=peak,peak_bytes=peak_bytes)
    # Separate physical process faults. Reconstruct all reservations in order.
    f=read('fault.json'); a,b,c=f['observations']
    require([a['case'],b['case'],c['case']]==['death_with_exact_fit','deadline_collateral','oversized_pending'],'fault matrix')
    for obs,states in ((a,[3,3]),(b,[4,3])):
        require(len(obs['failed'])==2 and obs['results']==[[id,2,-1,state] for id,state in zip(obs['failed'],states)] and
                obs['old_pid']!=obs['new_pid'] and all(d['pid']==obs['old_pid'] for d in obs['dispatch']) and
                obs['dispatch'][1]['active']==2 and obs['recovery_dispatch']['pid']==obs['new_pid'],'fault recovery')
    require(a['dispatch'][1]['reserved_bytes']==BUDGET and a['blocked_result']==[a['blocked'],2,0,2] and
            b['recovery_result']==[b['recovery'],2,0,2],'boundary/recovery')
    expected={a['failed'][0]:('vadd',1048576,9801,1),a['failed'][1]:('vadd',349525,9803,1),
              a['blocked']:('vadd',1048576,9802,1),b['failed'][0]:('vadd',257,9804,1),
              b['failed'][1]:('reduce',259,9805,1),b['recovery']:('reduce',259,9806,1)}
    require(lifecycle(f['coordinator'],2,expected)==(2,BUDGET),'fault cap')
    fr=outputs(f['worker'],{id:expected[id] for id in (a['blocked'],b['recovery'])})
    for obs,id in ((a,a['blocked']),(b,b['recovery'])):
        require(fr[id,0]['pid']==obs['new_pid'] and fr[id,0]['epoch']==obs['recovery_dispatch']['epoch'],'recovery output')
    require(c['task'] not in expected and len([r for r in f['worker'] if r.get('event')=='stream_reset'])==2,'fault reset count')
    require(represented==set(refs),'missing CPU reference coverage')
    ratios={}
    for key in ('span_ns','startup_plus_span_ns','p95_ms','median_dispatch_ms'):
        values=[]
        for pair in pairs.values():
            def val(mode): return pair[mode]['startup_ns']+pair[mode]['span_ns'] if key=='startup_plus_span_ns' else pair[mode][key]
            values.append(val('1')/val('2') if val('2') else None)
        ratios[key]=dict(paired=values,median=statistics.median(values) if None not in values else None,
                         min=min(values) if None not in values else None,max=max(values) if None not in values else None)
    files=('gpu-probe.json','status.json','references.json','trials.json','fault.json')
    return dict(gpu=gpu,paired_trials=len(pairs),benchmark_tasks=60,benchmark_repeat_records=count,
                verified_repeat_records=count+2,reference_jobs=len(refs),dual_stream_event_overlap_trials=overlap_trials,
                pairs=pairs,ratios=ratios,raw_sha256={n:hashlib.sha256((directory/n).read_bytes()).hexdigest() for n in files})


if __name__=='__main__':
    ap=argparse.ArgumentParser(description=__doc__)
    ap.add_argument('directory',type=Path)
    print(json.dumps(verify(ap.parse_args().directory),indent=2,sort_keys=True))
