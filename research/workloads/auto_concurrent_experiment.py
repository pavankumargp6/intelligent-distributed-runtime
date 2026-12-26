"""Phase 4C: physical paired burst pilot, completion-derived telemetry."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import random
import re
import secrets
import socket
import subprocess
import tempfile
import time

from auto_placement_experiment import CASES as FIRST_CASES, calibrate, invoke, write_jsonl
from runtime_smoke import checked, stop

ROOT = Path(__file__).resolve().parents[2]
POLICIES = ('idle-static', 'static-eft', 'adaptive-eft', 'confidence-eft')
TRACE_SEEDS = (6101, 6102, 6103)
CASES = (FIRST_CASES[0], FIRST_CASES[1], ('matmul', 512, 96))


def trace(seed, cpu_only=False, first_pilot=False):
    grid = FIRST_CASES if first_pilot else CASES
    cases = ([grid[0]] * 6 if cpu_only else list(grid) * 4)
    random.Random(seed).shuffle(cases)
    return [dict(kind=k, size=n, repeats=r, seed=seed*100+i)
            for i, (k,n,r) in enumerate(cases)]


def log_rows(path):
    records = []
    for line in path.read_text(errors='replace').splitlines():
        try:
            row = json.loads(line)
        except json.JSONDecodeError:
            continue
        if isinstance(row, dict):
            records.append(row)
    return records


def fields(row):
    result = {}
    for part in row['msg'].split():
        k,v = part.split('=',1)
        result[k] = v if k == 'backend' else int(v)
    return result


def wait_until(predicate, processes, timeout, message):
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        checked(all(p.poll() is None for p in processes), 'runtime process exited: '+message)
        result = predicate()
        if result:
            return result
        time.sleep(.05)
    raise RuntimeError(message)


def run_burst(build, profile, policy, seed, jobs, references, cpu_only, out, first_pilot=False, *, event_dispatch=False, arrival_offsets_ns=None, serial=False, decision_trace=False, metrics=None):
    cpu,cuda,auto = (build/name for name in ('idr-workload','idr-workload-cuda','idr-workload-auto'))
    with tempfile.TemporaryDirectory(prefix='idr-4c-') as tmp:
        tmp=Path(tmp)
        with socket.socket() as sock:
            sock.bind(('127.0.0.1',0)); port=sock.getsockname()[1]
        env={k:v for k,v in os.environ.items() if not k.startswith('IDR_')}
        env.update(IDR_BIND_ADDR='127.0.0.1',IDR_PORT=str(port),IDR_METRICS_PORT='0',
                   IDR_COORDINATOR_HOST='127.0.0.1',IDR_COORDINATOR_PORT=str(port),
                   IDR_WAL_PATH=str(tmp/'wal'),IDR_HA_ENABLED='0',
                   IDR_ALLOWED_COMMANDS=f'{cpu},{cuda},{auto}',IDR_AUTO_PROFILE=str(profile),
                   IDR_AUTO_POLICY=policy,IDR_WORKER_SECRET=secrets.token_hex(32),
                   IDR_CLIENT_SECRET=secrets.token_hex(32),IDR_AGENT_INTERVAL_SECONDS='0.025' if first_pilot else '1.05')
        if event_dispatch:
            env.update(IDR_AGENT_EVENT_DISPATCH='1', IDR_LOG_LEVEL='debug',
                       IDR_AUTO_SAMPLE_SEED=str(seed))
        env['IDR_AUTO_DECISION_TRACE']='1' if decision_trace else '0'
        processes=[]
        cl=tmp/'coordinator.log'
        def launch(name, argv, extra):
            with (tmp/f'{name}.log').open('w') as f:
                p=subprocess.Popen(list(map(str,argv)),env=dict(env,**extra),cwd=tmp,
                                    stdout=f,stderr=subprocess.STDOUT,start_new_session=True)
            processes.append(p); return p
        def client(name,*args):
            return subprocess.run([str(build/name),*map(str,args)],env=env,cwd=tmp,
                                  text=True,capture_output=True,timeout=15)
        def ready():
            try:
                with socket.create_connection(('127.0.0.1',port),timeout=.2): return True
            except OSError: return False
        by_id={}
        admissions=[]
        startup_ns=time.monotonic_ns()
        try:
            coordinator=launch('coordinator',[build/'runtime_server'],{})
            wait_until(ready,processes,10,'coordinator startup')
            launch('cpu',[build/'worker_agent',1],{'IDR_CPU_WORKLOAD_BINARY':str(cpu)})
            if not cpu_only:
                launch('cuda',[build/'worker_agent',2],dict(IDR_CUDA_WORKLOAD_BINARY=str(cuda),
                        **({'IDR_CUDA_MEMORY_BUDGET_BYTES':str(16*1024*1024)} if event_dispatch else {})))
            wait_until(lambda: 'Worker 1 registered CPU_V1' in cl.read_text() and
                       (cpu_only or ('gpu_memory_capability' if event_dispatch else 'Worker 2 registered CUDA_V1') in cl.read_text()),
                       processes,30,'dedicated worker registration')
            if event_dispatch:
                def parked():
                    seen={r['msg'] for r in log_rows(cl) if r.get('event')=='event_wait_parked'}
                    return 'worker=1' in seen and (cpu_only or 'worker=2' in seen)
                wait_until(parked,processes,10,'both workers park')
            # Burst: submit in fixed order without waiting for any result.
            origin=time.monotonic_ns()
            for index,j in enumerate(jobs):
                offset=arrival_offsets_ns[index] if arrival_offsets_ns is not None else 0
                delay=(origin+offset-time.monotonic_ns())/1e9
                if delay>0: time.sleep(delay)
                submit_start=time.monotonic_ns()
                p=client('client_submit','--timeout',90,auto,'auto',j['kind'],j['size'],j['seed'],0,j['repeats'])
                m=re.search(r'SUBMIT_ACK\|(\d+)\|[01]',p.stdout)
                checked(p.returncode==0 and m,'submit failed: '+p.stdout+' '+p.stderr)
                job_id=int(m.group(1))
                checked(job_id not in by_id,'duplicate task ID')
                by_id[job_id]=j
                admissions.append(dict(task_id=job_id,scheduled_ns=origin+offset,
                    submit_start_ns=submit_start,submit_ack_ns=time.monotonic_ns()))
                if serial:
                    wait_until(lambda: sum(r.get('event')=='auto_observation' for r in log_rows(cl))>=index+1,
                               processes,150,'serial completion')
            def finished():
                ev=[r for r in log_rows(cl) if r.get('event')=='auto_observation']
                if len(ev)>=len(jobs): return ev
            obs=wait_until(finished,processes,150,'burst completion')
            completion_ns=time.monotonic_ns()
            if metrics is not None:
                stat=Path(f'/proc/{coordinator.pid}/stat').read_text().rsplit(')',1)[1].split()
                ticks=int(stat[11])+int(stat[12])
                metrics.update(startup_ns=startup_ns,origin_ns=origin,completion_seen_ns=completion_ns,
                               coordinator_cpu_ticks=ticks,clock_ticks_per_second=os.sysconf('SC_CLK_TCK'))
                write_jsonl(out/'admissions.jsonl',admissions)
            if decision_trace:
                write_jsonl(out/'decisions.jsonl',[dict(event=r['event'],**fields(r))
                    for r in log_rows(cl) if r.get('event') in ('auto_decision','auto_candidate','auto_pull')])
            checked(len(obs)==len(jobs),'unexpected extra observations')
            events=[]
            for row in log_rows(cl):
                if row.get('event') in ('auto_forecast','auto_observation'):
                    events.append(dict(policy=policy,trace_seed=seed,event=row['event'],**fields(row)))
            checked(len(events)==2*len(jobs),'missing forecast or observation')
            worker_records=[]
            for backend in ('cpu',) if cpu_only else ('cpu','cuda'):
                worker_records.extend(dict(policy=policy,trace_seed=seed,**row)
                                      for row in log_rows(tmp/f'{backend}.log') if row.get('contract')==1)
            rows=[]
            for row in obs:
                o=fields(row); task_id=o['task']; j=by_id[task_id]
                checked(o['attempt']==1 and o['state']==2 and o['exit']==0 and o['service_us']>0,
                        f'non-successful task {o}')
                # Read only after coordinator observed terminal completion. An
                # identical signed QUERY, if needed, must wait >1 second.
                for attempt in range(3):
                    p=client('client_query',task_id)
                    m=re.search(r'QUERY_RESULT\|(\d+)\|(\d+)\|(-?\d+)\|(\d+)',p.stdout)
                    if m:
                        checked(p.returncode==0 and tuple(map(int,m.groups()))==(task_id,o['worker'],0,2),
                                'wrong terminal query '+p.stdout)
                        break
                    checked(p.returncode==1 and f'QUERY_PENDING|{task_id}' in p.stdout,'query error '+p.stdout)
                    time.sleep(1.05)
                else: raise RuntimeError('terminal query not visible')
                reference=references[j['seed']]
                records=[r for r in worker_records if r['seed']==j['seed']]
                checked(len(records)==j['repeats'] and all(
                    r['workload']==j['kind'] and r['size']==j['size'] and r['backend']==o['backend'] and
                    r['verified'] is True and r['digest']==reference and r['repeat']==i
                    for i,r in enumerate(records)),f'worker digest/count mismatch task {task_id}')
                rows.append(dict(policy=policy,trace_seed=seed,task_id=task_id,**j,
                                 backend=o['backend'],worker=o['worker'],digest=reference,verified=True,
                                 queue_us=o['queue_us'],service_us=o['service_us'],
                                 submitted_us=o['submitted_us'],finished_us=o['finished_us']))
            checked(len(worker_records)==sum(j['repeats'] for j in jobs),'extraneous workload outputs')
            if event_dispatch:
                # Coordinator dispatch and same-connection result path must
                # be observed for every successfully verified task.
                dispatch=[r['msg'] for r in log_rows(cl) if r.get('event')=='event_wait_dispatch']
                reported=[]
                for backend in ('cpu',) if cpu_only else ('cpu','cuda'):
                    reported.extend(r['msg'] for r in log_rows(tmp/f'{backend}.log')
                                    if r.get('event')=='event_oneshot_result')
                from collections import Counter
                checked(Counter(dispatch)==Counter('worker='+str(r['worker']) for r in rows),
                        'event dispatch counts differ from results')
                checked(len(reported)==len(rows),'one-shot result count mismatch')
                write_jsonl(out/f'path-{seed}-{policy}.jsonl',
                            [dict(event='dispatch',msg=m) for m in dispatch]+
                            [dict(event='result',msg=m) for m in reported])
            return rows,events,worker_records
        except Exception:
            # Preserve useful diagnostics, never raw authentication messages.
            for p in processes:
                stop(p)
            filtered=[r for r in log_rows(cl) if r.get('event') in
                      ('auto_forecast','auto_observation','auto_dispatched','task_result','auto_decision','auto_candidate','auto_pull')]
            write_jsonl(out/f'failed-{seed}-{policy}-events.jsonl',filtered)
            if metrics is not None: write_jsonl(out/'admissions.jsonl',admissions)
            print('FAILED burst',seed,policy,'observations',len(filtered),flush=True)
            raise
        finally:
            for p in reversed(processes): stop(p)


def main():
    ap=argparse.ArgumentParser(description=__doc__)
    ap.add_argument('--build',type=Path,default=ROOT/'build')
    ap.add_argument('--output',type=Path,required=True)
    ap.add_argument('--cpu-only-test',action='store_true')
    ap.add_argument('--first-pilot',action='store_true',help='replay the initial serialized pilot protocol')
    args=ap.parse_args()
    out=args.output.resolve(); out.mkdir(parents=True,exist_ok=True)
    build=args.build.resolve(); cpu=build/'idr-workload'; cuda=build/'idr-workload-cuda'
    if args.cpu_only_test:
        # Fixture deliberately underestimates CPU service; no CUDA execution.
        (out/'profile.txt').write_text('IDR_AUTO_PROFILE_V1\nvadd 1024 0 1 cpu 100 100 0\nvadd 1024 0 1 cuda 1 1 1\n')
        seeds=TRACE_SEEDS[:1]; policies=('confidence-eft',)
    else:
        probe=json.loads(subprocess.check_output([str(cuda),'--probe','cuda','0'],text=True,timeout=30))
        checked(probe['mode']=='native' and probe['backend']=='cuda','physical CUDA required')
        (out/'gpu-probe.json').write_text(json.dumps(probe,indent=2)+'\n')
        calibrate(cpu,cuda,out,FIRST_CASES if args.first_pilot else CASES)
        seeds=TRACE_SEEDS; policies=POLICIES
    all_rows=[]; all_events=[]; all_records=[]; all_refs=[]; order=[]
    try:
        for seed in seeds:
            jobs=trace(seed,args.cpu_only_test,args.first_pilot)
            refs={j['seed']:invoke(cpu,'cpu',(j['kind'],j['size'],1),j['seed'])['digest'] for j in jobs}
            all_refs.extend(dict(trace_seed=seed,**j,digest=refs[j['seed']]) for j in jobs)
            write_jsonl(out/'references.jsonl',all_refs)
            run_order=list(policies); random.Random(seed+10000).shuffle(run_order)
            for policy in run_order:
                print('RUN burst',seed,policy,len(jobs),flush=True)
                rows,events,records=run_burst(build,out/'profile.txt',policy,seed,jobs,refs,args.cpu_only_test,out,args.first_pilot)
                all_rows.extend(rows); all_events.extend(events); all_records.extend(records)
                order.append(dict(trace_seed=seed,policy=policy))
                write_jsonl(out/'evaluation.jsonl',all_rows)
                write_jsonl(out/'events.jsonl',all_events)
                write_jsonl(out/'worker_records.jsonl',all_records)
                write_jsonl(out/'run_order.jsonl',order)
                print('PASS burst',seed,policy,len(rows),flush=True)
        status=dict(state='passed',mode='synthetic_profile_cpu_only_test' if args.cpu_only_test else 'physical_native',
                    protocol='short-interval-v1' if args.first_pilot else 'replay-paced-v2',
                    tasks=len(all_rows),bursts=len(order),records=len(all_records),
                    binary_sha256={b:hashlib.sha256(p.read_bytes()).hexdigest() for b,p in
                                   [('cpu',cpu),('cuda',cuda)] if p.is_file() and (not args.cpu_only_test or b=='cpu')})
    except Exception as exc:
        status=dict(state='failed',tasks=len(all_rows),bursts=len(order),error=str(exc))
        raise
    finally:
        (out/'status.json').write_text(json.dumps(status,indent=2,sort_keys=True)+'\n')
    print(json.dumps(status,sort_keys=True),flush=True)

if __name__=='__main__':
    main()
