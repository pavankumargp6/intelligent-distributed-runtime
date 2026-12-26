"""Phase 4B: paired cold-process calibration and authenticated loopback evaluation."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import random
import re
import secrets
import socket
import statistics
import subprocess
import tempfile
import time

from runtime_smoke import checked, stop

ROOT = Path(__file__).resolve().parents[2]
# Profile keys include exact warmup and repeat counts; held-out input seeds.
CASES = [('vadd', 1024, 1), ('matmul', 256, 1), ('matmul', 512, 32)]
# Auth v1 signs identical QUERY payloads with second-granularity timestamps.
# Do not resend an identical signed request within one timestamp second.
QUERY_INTERVAL_SECONDS = 1.05


def write_jsonl(path, rows):
    path.write_text(''.join(json.dumps(row, sort_keys=True)+'\n' for row in rows))


def invoke(exe, backend, case, seed):
    kind, size, repeats = case
    cmd = [str(exe), backend, kind, str(size), str(seed), '0', str(repeats)]
    if backend == 'cuda':
        cmd.append('0')
    start = time.monotonic_ns()
    result = subprocess.run(cmd, capture_output=True, text=True, check=True, timeout=90)
    wall = time.monotonic_ns() - start
    rows = [json.loads(line) for line in result.stdout.splitlines()]
    checked(len(rows) == repeats and all(r['verified'] and r['backend']==backend and
            r['workload']==kind and r['size']==size and r['seed']==seed and r['repeat']==i
            for i,r in enumerate(rows)), 'native verification/contract mismatch')
    checked(len({r['digest'] for r in rows})==1, 'repeat digest mismatch')
    compute = sum(r['compute_ns'] for r in rows)
    transfer = sum(r['h2d_ns']+r['d2h_ns'] for r in rows)
    checked(wall >= compute+transfer,'inconsistent process timing components')
    return dict(kind=kind,size=size,repeats=repeats,seed=seed,backend=backend,
                wall_ns=wall,compute_ns=compute,transfer_ns=transfer,
                residual_ns=wall-compute-transfer,digest=rows[0]['digest'],
                setup_ns=rows[0]['setup_ns'])


def calibrate(cpu, cuda, out, cases=CASES, seeds=(4001,4002,4003)):
    rows=[]
    rng=random.Random(4001)
    for case in cases:
        for seed in seeds:
            order=['cpu','cuda']; rng.shuffle(order)
            pair=[invoke(cpu if b=='cpu' else cuda,b,case,seed) for b in order]
            checked(pair[0]['digest']==pair[1]['digest'],'calibration digest mismatch')
            rows.extend(pair)
    write_jsonl(out/'calibration.jsonl',rows)
    profile=['IDR_AUTO_PROFILE_V1']
    scores={}
    # Sum medians of non-overlapping components, in whole microseconds.
    for kind,size,repeats in cases:
        case=(kind,size,repeats)
        scores[case]={}
        for b in ('cpu','cuda'):
            group=[r for r in rows if (r['kind'],r['size'],r['repeats'])==case and r['backend']==b]
            values=[round(statistics.median(r[key] for r in group)/1000)
                    for key in ('residual_ns','compute_ns','transfer_ns')]
            profile.append(f'{kind} {size} 0 {repeats} {b} '+' '.join(map(str,values)))
            scores[case][b]=sum(values)
    (out/'profile.txt').write_text('\n'.join(profile)+'\n')
    return scores


def main():
    ap=argparse.ArgumentParser(description=__doc__)
    ap.add_argument('--build',type=Path,default=ROOT/'build')
    ap.add_argument('--output',type=Path,required=True)
    ap.add_argument('--cpu-only-test',action='store_true',
                    help='only verify routing/rejection; uses synthetic profile, never a GPU measurement')
    args=ap.parse_args()
    out=args.output.resolve(); out.mkdir(parents=True,exist_ok=True)
    build=args.build.resolve()
    cpu,cuda,auto=(build/name for name in ('idr-workload','idr-workload-cuda','idr-workload-auto'))
    if args.cpu_only_test:
        # The GPU appears faster in this fixture but is absent. Never call it.
        (out/'profile.txt').write_text('IDR_AUTO_PROFILE_V1\nvadd 1024 0 1 cpu 100 100 0\nvadd 1024 0 1 cuda 1 1 1\n')
        scores={('vadd',1024,1):{'cpu':200,'cuda':3}}
    else:
        checked(cuda.is_file(),'real CUDA binary required')
        probe=json.loads(subprocess.check_output([str(cuda),'--probe','cuda','0'],text=True,timeout=30))
        (out/'gpu-probe.json').write_text(json.dumps(probe,indent=2)+'\n')
        scores=calibrate(cpu,cuda,out)
    rows=[]
    worker_records=[]
    write_jsonl(out/'evaluation.jsonl',rows)
    write_jsonl(out/'worker_records.jsonl',worker_records)
    (out/'status.json').write_text(json.dumps({'state':'running'})+'\n')
    with tempfile.TemporaryDirectory(prefix='idr-auto-') as tmp:
        d=Path(tmp)
        with socket.socket() as sock:
            sock.bind(('127.0.0.1',0)); port=sock.getsockname()[1]
        env={k:v for k,v in os.environ.items() if not k.startswith('IDR_')}
        env.update(IDR_BIND_ADDR='127.0.0.1',IDR_PORT=str(port),IDR_METRICS_PORT='0',
                   IDR_COORDINATOR_HOST='127.0.0.1',IDR_COORDINATOR_PORT=str(port),
                   IDR_WAL_PATH=str(d/'wal'),IDR_HA_ENABLED='0',
                   IDR_ALLOWED_COMMANDS=f'{cpu},{cuda},{auto}',
                   IDR_AUTO_PROFILE=str(out/'profile.txt'),
                   IDR_WORKER_SECRET=secrets.token_hex(32),IDR_CLIENT_SECRET=secrets.token_hex(32),
                   IDR_AGENT_INTERVAL_SECONDS='0.025')
        processes=[]
        def start(name,exe,extra):
            with (d/f'{name}.log').open('w') as f:
                p=subprocess.Popen(list(map(str,exe)),env=dict(env,**extra),cwd=d,stdout=f,
                                   stderr=subprocess.STDOUT,start_new_session=True)
            processes.append(p); return p
        last_query={}
        def client(name,*argv):
            if name=='client_query':
                task_id=int(argv[0])
                delay=last_query.get(task_id,0)+QUERY_INTERVAL_SECONDS-time.monotonic()
                if delay>0: time.sleep(delay)
                last_query[task_id]=time.monotonic()
            return subprocess.run([str(build/name),*map(str,argv)],env=env,cwd=d,
                                  capture_output=True,text=True,timeout=15)
        def wait_log(name,needle,timeout=20):
            deadline=time.monotonic()+timeout
            while time.monotonic()<deadline:
                if needle in (d/f'{name}.log').read_text(): return
                time.sleep(.05)
            raise RuntimeError(f'log marker missing: {needle}')
        def submit(exe,backend,case,seed):
            k,n,repeats=case
            argv=[exe,backend,k,n,seed,0,repeats]
            if backend=='cuda': argv.append(0)
            return client('client_submit','--timeout',90,*argv)
        def reject(exe,backend,case,seed):
            result=submit(exe,backend,case,seed)
            checked('SUBMIT_REJECT' in result.stdout,f'expected rejection: {result.stdout}')
        def run(policy,case,seed,expected,expected_digest):
            logs={1:d/'cpu.log',2:d/'cuda.log'}
            before=logs[expected].stat().st_size
            exe={'auto':auto,'cpu':cpu,'cuda':cuda}[policy]
            start_ns=time.monotonic_ns()
            p=submit(exe,policy,case,seed)
            m=re.search(r'SUBMIT_ACK\|(\d+)\|[01]',p.stdout)
            checked(p.returncode==0 and m,f'submission failure: {p.stdout} {p.stderr}')
            task_id=int(m.group(1))
            deadline=time.monotonic()+95
            while time.monotonic()<deadline:
                p=client('client_query',task_id)
                m=re.search(r'QUERY_RESULT\|(\d+)\|(\d+)\|(-?\d+)\|(\d+)',p.stdout)
                if m:
                    elapsed=time.monotonic_ns()-start_ns
                    checked(p.returncode==0 and tuple(map(int,m.groups()))==(task_id,expected,0,2),
                            f'wrong dispatch/outcome: {p.stdout}, expected worker {expected}')
                    break
                checked(p.returncode==1 and f'QUERY_PENDING|{task_id}' in p.stdout,
                        f'query transport/protocol failure: {p.stdout} {p.stderr}')
            else: raise RuntimeError(f'query timed out: {task_id}')
            with logs[expected].open('rb') as f:
                f.seek(before); lines=f.read().decode('utf-8',errors='replace').splitlines()
            observed=[]
            for line in lines:
                try: x=json.loads(line)
                except json.JSONDecodeError: continue
                if x.get('contract')==1: observed.append(x)
            kind,size,repeats=case
            backend='cpu' if expected==1 else 'cuda'
            checked(len(observed)==repeats and all(r['verified'] and r['digest']==expected_digest and
                    r['workload']==kind and r['size']==size and r['seed']==seed and r['backend']==backend
                    and r['repeat']==i for i,r in enumerate(observed)),
                    f'worker output digest/count mismatch: task={task_id} expected={repeats} observed={len(observed)}')
            worker_records.extend(dict(task_id=task_id,**r) for r in observed)
            return dict(policy=policy,kind=kind,size=size,repeats=repeats,seed=seed,
                        task_id=task_id,worker=expected,backend=backend,latency_ns=elapsed,
                        digest=expected_digest,verified=True)
        def wait_ready(proc):
            deadline=time.monotonic()+10
            while time.monotonic()<deadline:
                checked(proc.poll() is None,'coordinator exited')
                try:
                    with socket.create_connection(('127.0.0.1',port),timeout=.25): return
                except OSError: time.sleep(.05)
            raise RuntimeError('coordinator not ready')
        try:
            # Check fail-closed configuration and allowlist. Use a fresh WAL per coordinator.
            bad=d/'bad-profile'; bad.write_text('broken\n')
            fail=start('bad-profile',[build/'runtime_server'],{'IDR_AUTO_PROFILE':str(bad)})
            checked(fail.wait(timeout=10)!=0,'invalid profile accepted')
            limited=start('limited',[build/'runtime_server'],
                          {'IDR_ALLOWED_COMMANDS':f'{cpu},{auto}','IDR_WAL_PATH':str(d/'limited-wal')})
            wait_ready(limited)
            reject(auto,'auto',CASES[0],5001)
            stop(limited)
            coord=start('coordinator',[build/'runtime_server'],{})
            wait_ready(coord)
            reject(auto,'auto',('vadd',2048,1),5001)
            reject(auto,'cpu',CASES[0],5001)
            legacy=start('legacy',[build/'worker_agent',9],{})
            wait_log('coordinator','Worker registration: id=9 ')
            # Prove virtual task remains pending with only legacy CPU available.
            p=submit(auto,'auto',CASES[0],5000)
            m=re.search(r'SUBMIT_ACK\|(\d+)\|[01]',p.stdout); checked(m,'valid auto submit rejected')
            job=int(m.group(1)); time.sleep(.2)
            checked(f'QUERY_PENDING|{job}' in client('client_query',job).stdout,'legacy worker consumed virtual auto')
            cpu_worker=start('cpu',[build/'worker_agent',1],{'IDR_CPU_WORKLOAD_BINARY':str(cpu)})
            wait_log('coordinator','Worker 1 registered CPU_V1')
            deadline=time.monotonic()+20
            while time.monotonic()<deadline:
                p=client('client_query',job)
                if f'QUERY_RESULT|{job}|1|0|2' in p.stdout: break
                time.sleep(.05)
            else: raise RuntimeError('dedicated CPU did not complete pending job')
            # Stop legacy so forced CPU baseline can only run on the dedicated CPU.
            stop(legacy)
            if not args.cpu_only_test:
                # Wait out the coordinator heartbeat timeout; the legacy worker
                # cannot pull after stop, so this only isolates the baseline.
                time.sleep(11)
                gpu_worker=start('cuda',[build/'worker_agent',2],{'IDR_CUDA_WORKLOAD_BINARY':str(cuda)})
                wait_log('coordinator','Worker 2 registered CUDA_V1')
                cases=CASES
            else: cases=CASES[:1]
            rng=random.Random(5001)
            for case in cases:
                for seed in ((5001,) if args.cpu_only_test else (5001,5002,5003)):
                    reference=invoke(cpu,'cpu',(case[0],case[1],1),seed)['digest']
                    policies=['auto'] if args.cpu_only_test else ['auto','cpu','cuda']
                    rng.shuffle(policies)
                    for policy in policies:
                        predicted=min(scores[case],key=lambda b:(scores[case][b],b!='cpu'))
                        expected=1 if args.cpu_only_test or policy=='cpu' or (policy=='auto' and predicted=='cpu') else 2
                        print(f'RUN {policy} {case} seed={seed} expected_worker={expected}',flush=True)
                        rows.append(run(policy,case,seed,expected,reference))
                        write_jsonl(out/'evaluation.jsonl',rows)
                        write_jsonl(out/'worker_records.jsonl',worker_records)
            checked(coord.poll() is None and cpu_worker.poll() is None,'process exited')
            if not args.cpu_only_test: checked(gpu_worker.poll() is None,'GPU worker exited')
        except Exception as exc:
            (out/'status.json').write_text(json.dumps({'state':'failed','verified_tasks':len(rows),
                                                     'error':str(exc)},indent=2)+'\n')
            for p in sorted(d.glob('*.log')):
                print(p.name,p.read_text(errors='replace')[-2500:])
            raise
        finally:
            for p in reversed(processes): stop(p)
            # Only selected, nonsecret evidence, not auth or full coordinator logs.
            if (d/'coordinator.log').exists(): (out/'dispatch.log').write_text('\n'.join(
                line for line in (d/'coordinator.log').read_text().splitlines()
                if '"event":"auto_dispatched"' in line or 'registered CPU_V1' in line or 'registered CUDA_V1' in line)+'\n')
    write_jsonl(out/'evaluation.jsonl',rows)
    summary=[]
    for case in cases:
        group=[r for r in rows if (r['kind'],r['size'],r['repeats'])==case]
        summary.append(dict(kind=case[0],size=case[1],repeats=case[2],score_us=scores[case],
                            auto_backend=next(r['backend'] for r in group if r['policy']=='auto'),
                            median_client_ms={p:statistics.median(r['latency_ns'] for r in group if r['policy']==p)/1e6
                                              for p in {r['policy'] for r in group}}))
    report=dict(mode='synthetic_profile_cpu_only_test' if args.cpu_only_test else 'physical_native_calibration',
                verified_tasks=len(rows),cells=summary,
                binary_sha256={b:hashlib.sha256(p.read_bytes()).hexdigest()
                               for b,p in [('cpu',cpu),('cuda',cuda)] if p.is_file() and not (b=='cuda' and args.cpu_only_test)})
    (out/'summary.json').write_text(json.dumps(report,indent=2,sort_keys=True)+'\n')
    (out/'status.json').write_text(json.dumps({'state':'passed','verified_tasks':len(rows)},indent=2)+'\n')
    print(json.dumps(report,indent=2,sort_keys=True))
    print('PASS: automatic placement, verified output, uncalibrated and allowlist rejection, legacy CPU exclusion')


if __name__=='__main__':
    main()
