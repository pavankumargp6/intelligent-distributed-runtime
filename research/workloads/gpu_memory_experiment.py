"""Phase 4D physical admission pilot (not a throughput or GPU OOM stress test)."""
import argparse
import json
import os
from pathlib import Path
import re
import secrets
import socket
import subprocess
import tempfile
import time

from auto_concurrent_experiment import log_rows, fields, wait_until
from auto_placement_experiment import write_jsonl
from runtime_smoke import checked, stop

LOW, HIGH = 12288, 65536
SEEDS = (7101, 7102, 7103)
PARAM = 'IDR_CUDA_MEMORY_BUDGET_BYTES'
# role, workload, size, expected worker, repeat count
CASES = (
    ('pending', 'vadd', 4096, 2, 2),
    ('auto', 'vadd', 2048, 1, 2),
    ('auto', 'vadd', 1024, 2, 2),
    ('explicit', 'reduce', 257, 2, 2),
    ('explicit', 'matmul', 32, 2, 2),
    ('explicit', 'vadd', 1024, 2, 2),
)


def invoke(exe, args, env):
    return subprocess.run([str(exe), *map(str,args)], env=env,
                          capture_output=True,text=True,timeout=30)


def output_records(p):
    return [json.loads(line) for line in p.stdout.splitlines() if line.startswith('{')]


def main():
    ap=argparse.ArgumentParser(description=__doc__)
    ap.add_argument('--build',type=Path,required=True)
    ap.add_argument('--output',type=Path,required=True)
    a=ap.parse_args()
    build=a.build.resolve(); out=a.output.resolve(); out.mkdir(parents=True,exist_ok=True)
    cpu,cuda,auto=(build/k for k in ('idr-workload','idr-workload-cuda','idr-workload-auto'))
    clean={k:v for k,v in os.environ.items() if not k.startswith('IDR_')}
    p=invoke(cuda,['--probe','cuda',0],clean)
    checked(p.returncode==0,'native CUDA probe failed')
    gpu=json.loads(p.stdout); checked(gpu['mode']=='native' and gpu['backend']=='cuda','no physical CUDA')
    (out/'gpu-probe.json').write_text(json.dumps(gpu,indent=2)+'\n')
    direct=[]
    for kind,size,required in [('vadd',1024,12288),('matmul',32,12288),('reduce',257,1052)]:
        args=['cuda',kind,size,7001,0,1,0]
        reference=invoke(cpu,['cpu',kind,size,7001,0,1],clean)
        checked(reference.returncode==0,'CPU reference error')
        for budget in (required-1,required):
            p=invoke(cuda,args,dict(clean,**{PARAM:str(budget)}))
            rows=output_records(p)
            direct.append(dict(kind=kind,size=size,budget=budget,required=required,exit=p.returncode,
                               stderr=p.stderr.strip(),records=rows,reference=output_records(reference)[0]['digest']))
            if budget<required:
                checked(p.returncode==3 and not rows and 'GPU memory admission rejected' in p.stderr,'under-budget native allocation accepted')
            else:
                checked(p.returncode==0 and len(rows)==1 and rows[0]['verified'] and
                        rows[0]['digest']==direct[-1]['reference'] and rows[0]['device_payload_bytes']==required,'exact fit native result')
    write_jsonl(out/'direct.jsonl',direct)
    all_tasks=[]; all_events=[]; all_records=[]; probes=[]
    for seed in SEEDS:
        with tempfile.TemporaryDirectory(prefix='idr-4d-') as tmp:
            d=Path(tmp)
            with socket.socket() as sock:
                sock.bind(('127.0.0.1',0)); port=sock.getsockname()[1]
            # Deliberately GPU-favoring synthetic priors isolate admission from
            # timing and calibration. All actual task outputs are physical.
            profile=d/'profile.txt'
            profile.write_text('IDR_AUTO_PROFILE_V1\n'+''.join(
              f'vadd {size} 0 2 cpu 10000000 0 0\nvadd {size} 0 2 cuda 1000 0 0\n' for size in (1024,2048)))
            env=dict(clean,IDR_BIND_ADDR='127.0.0.1',IDR_PORT=str(port),IDR_METRICS_PORT='0',
                IDR_COORDINATOR_HOST='127.0.0.1',IDR_COORDINATOR_PORT=str(port),IDR_WAL_PATH=str(d/'wal'),
                IDR_HA_ENABLED='0',IDR_ALLOWED_COMMANDS=f'{cpu},{cuda},{auto}',IDR_AUTO_PROFILE=str(profile),
                IDR_AUTO_POLICY='idle-static',IDR_WORKER_SECRET=secrets.token_hex(32),
                IDR_CLIENT_SECRET=secrets.token_hex(32),IDR_AGENT_INTERVAL_SECONDS='1.05')
            procs=[]; live=[]
            def launch(name,argv,extra):
                with (d/f'{name}.log').open('w') as f:
                    p=subprocess.Popen(list(map(str,argv)),env=dict(env,**extra),cwd=d,
                        stdout=f,stderr=subprocess.STDOUT,start_new_session=True)
                procs.append(p); live.append(p); return p
            def client(name,*args):
                return invoke(build/name,args,env)
            def ready():
                try:
                    with socket.create_connection(('127.0.0.1',port),timeout=.2): return True
                except OSError: return False
            def reg_count(budget,n):
                events=log_rows(d/'coord.log')
                return sum(r.get('event')=='gpu_memory_capability' and fields(r)=={'worker':2,'budget_bytes':budget} for r in events)>=n
            def submit(case,i):
                role,kind,size,worker,repeats=case
                input_seed=seed*100+i
                cmd=auto if role=='auto' else cuda
                args=['--timeout',90,'--priority',99 if role=='pending' else 1,cmd,
                      'auto' if role=='auto' else 'cuda',kind,size,input_seed,0,repeats]
                if role!='auto': args.append(0)
                p=client('client_submit',*args)
                m=re.search(r'SUBMIT_ACK\|(\d+)\|[01]',p.stdout)
                checked(p.returncode==0 and m,'submit failed: '+p.stdout+' '+p.stderr)
                return dict(trial=seed,index=i,role=role,kind=kind,size=size,seed=input_seed,
                            task=int(m.group(1)),worker=worker,repeats=repeats)
            def query(row,pending=False):
                def result():
                    p=client('client_query',row['task'])
                    m=re.search(r'QUERY_RESULT\|(\d+)\|(\d+)\|(-?\d+)\|(\d+)',p.stdout)
                    if pending:
                        checked(p.returncode==1 and f"QUERY_PENDING|{row['task']}" in p.stdout,'large job was not queued')
                        return True
                    if m:
                        checked(p.returncode==0 and tuple(map(int,m.groups()))==(row['task'],row['worker'],0,2),'wrong terminal result: '+p.stdout)
                        return True
                    checked(p.returncode==1 and f"QUERY_PENDING|{row['task']}" in p.stdout,'unexpected query: '+p.stdout)
                    time.sleep(1.1)
                    return False
                wait_until(result,live,35,'task query')
            try:
                launch('coord',[build/'runtime_server'],{})
                wait_until(ready,live,10,'coordinator ready')
                launch('cpu',[build/'worker_agent',1],{'IDR_CPU_WORKLOAD_BINARY':str(cpu)})
                low=launch('low',[build/'worker_agent',2],{'IDR_CUDA_WORKLOAD_BINARY':str(cuda),PARAM:str(LOW)})
                wait_until(lambda:reg_count(LOW,1) and 'Worker 1 registered CPU_V1' in (d/'coord.log').read_text(),live,20,'worker registration')
                pending=submit(CASES[0],0)
                time.sleep(1.1); query(pending,True)
                tasks=[pending]
                for i,case in enumerate(CASES[1:],1):
                    row=submit(case,i); query(row); tasks.append(row)
                query(pending,True)
                pending['pending_under_low']=True
                stop(low); live.remove(low)
                launch('high',[build/'worker_agent',2],{'IDR_CUDA_WORKLOAD_BINARY':str(cuda),PARAM:str(HIGH)})
                wait_until(lambda:reg_count(HIGH,1),live,20,'higher budget registration')
                query(pending)
                records=[]
                for name in ('cpu','low','high'):
                    log=log_rows(d/f'{name}.log')
                    records.extend(dict(trial=seed,supplier=name,**r) for r in log if r.get('contract')==1)
                    probes.extend(dict(trial=seed,supplier=name,**fields(r)) for r in log if r.get('event')=='gpu_memory_probe')
                events=[dict(trial=seed,event=r['event'],**fields(r)) for r in log_rows(d/'coord.log') if r.get('event') in
                        ('gpu_memory_capability','gpu_memory_reserve','gpu_memory_release')]
                for row in tasks:
                    ref=invoke(cpu,['cpu',row['kind'],row['size'],row['seed'],0,1],clean)
                    checked(ref.returncode==0,'reference failed')
                    row['digest']=output_records(ref)[0]['digest']
                    row['exit']=0; row['state']=2
                all_tasks.extend(tasks); all_events.extend(events); all_records.extend(records)
                write_jsonl(out/'tasks.jsonl',all_tasks); write_jsonl(out/'events.jsonl',all_events)
                write_jsonl(out/'worker_records.jsonl',all_records); write_jsonl(out/'memory_probes.jsonl',probes)
                print('PASS trial',seed,'six tasks including pending-to-fit transition',flush=True)
            finally:
                for p in reversed(procs): stop(p)
    (out/'status.json').write_text(json.dumps(dict(state='passed',mode='physical_native',trials=len(SEEDS),
             tasks=len(all_tasks),records=len(all_records),direct_cases=len(direct)),indent=2)+'\n')

if __name__=='__main__':
    main()
