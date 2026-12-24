"""Paired loopback CUDA worker pilot, plus process death/timeout recovery.
Mock mode tests control protocol only; never produces GPU measurements."""
import argparse
import json
import os
from pathlib import Path
import re
import secrets
import signal
import socket
import subprocess
import tempfile
import time

from auto_concurrent_experiment import log_rows, fields, wait_until
from runtime_smoke import checked, stop

BUDGET = 16 * 1024 * 1024
SEEDS = (9101, 9102, 9103, 9104, 9105)
SHAPES = (('vadd', 262144), ('reduce', 1048576), ('matmul', 256))
PARAM = 'IDR_CUDA_MEMORY_BUDGET_BYTES'
INTERVAL = '1.05'


def write(path, data):
    path.write_text(json.dumps(data, indent=2, sort_keys=True) + '\n')


def client(build, name, args, env):
    return subprocess.run([str(build/name), *map(str,args)], env=env,
                          capture_output=True, text=True, timeout=15)


def rows(path, event):
    return [r for r in log_rows(path) if r.get('event') == event]


def mock_binary(path):
    # Test fixture only, not installed nor used in native experiments.
    path.write_text("""#!/usr/bin/env python3
import os,socket,sys
assert sys.argv[1:]==['--serve-v1']
s=socket.socket(fileno=0)
s.send(('READY_V1|'+os.environ['IDR_CUDA_MEMORY_BUDGET_BYTES']).encode())
while True:
    data=s.recv(256)
    if not data: break
    tag,task,epoch,kind,size,seed,warm,reps=data.decode().split('|')
    assert tag=='RUN_V1'
    if seed=='9904': epoch=str(int(epoch)+1)
    s.send(f'DONE_V1|{task}|{epoch}|0'.encode())
""")
    path.chmod(0o755)


class Trial:
    def __init__(self, build, tmp, mode, cuda):
        self.build, self.tmp, self.mode, self.cuda = build, tmp, mode, cuda
        with socket.socket() as s:
            s.bind(('127.0.0.1',0)); port=s.getsockname()[1]
        self.env={k:v for k,v in os.environ.items() if not k.startswith('IDR_')}
        self.env.update(IDR_BIND_ADDR='127.0.0.1',IDR_PORT=str(port),IDR_METRICS_PORT='0',
                        IDR_COORDINATOR_HOST='127.0.0.1',IDR_COORDINATOR_PORT=str(port),
                        IDR_WAL_PATH=str(tmp/'wal'),IDR_HA_ENABLED='0',IDR_ALLOWED_COMMANDS=str(cuda),
                        IDR_WORKER_SECRET=secrets.token_hex(32),IDR_CLIENT_SECRET=secrets.token_hex(32),
                        IDR_AGENT_INTERVAL_SECONDS=INTERVAL)
        self.procs=[]; self.log=tmp/'coordinator.log'; self.wlog=tmp/'worker.log'
        self.port=port

    def launch(self, path, argv, extra):
        with path.open('w') as f:
            p=subprocess.Popen(list(map(str,argv)),env=dict(self.env,**extra),cwd=self.tmp,
                               stdout=f,stderr=subprocess.STDOUT,start_new_session=True)
        self.procs.append(p)
        return p

    def wait(self,pred,timeout,msg):
        return wait_until(pred,self.procs,timeout,msg)

    def start(self):
        t=time.monotonic_ns()
        self.launch(self.log,[self.build/'runtime_server'],{})
        def ready():
            try:
                with socket.create_connection(('127.0.0.1',self.port),timeout=.2): return True
            except OSError: return False
        self.wait(ready,10,'coordinator startup')
        self.worker=self.launch(self.wlog,[self.build/'worker_agent',2],
             {'IDR_CUDA_WORKLOAD_BINARY':str(self.cuda),PARAM:str(BUDGET),
              'IDR_CUDA_PERSISTENT':'0' if self.mode=='oneshot' else '1'})
        self.wait(lambda: len(rows(self.log,'gpu_memory_capability'))==1,20,'worker registration')
        self.startup_ns=time.monotonic_ns()-t

    def submit(self,kind,size,seed,timeout=30):
        p=client(self.build,'client_submit',['--timeout',timeout,self.cuda,'cuda',kind,size,seed,0,1,0],self.env)
        m=re.search(r'SUBMIT_ACK\|(\d+)\|[01]',p.stdout)
        checked(p.returncode==0 and m,'submit failed: '+p.stdout+' '+p.stderr)
        return int(m.group(1))

    def latency(self,task):
        for r in rows(self.log,'task_latency'):
            f=fields(r)
            if f['task_id']==task: return f
        return None

    def query(self,task,expected):
        p=client(self.build,'client_query',[task],self.env)
        m=re.search(r'QUERY_RESULT\|(\d+)\|(\d+)\|(-?\d+)\|(\d+)',p.stdout)
        checked(m and tuple(map(int,m.groups()))==(task,2,*expected),
                'wrong query: '+p.stdout+' '+p.stderr)
        return list(map(int,m.groups()))

    def terminal(self,task,expected):
        f=self.wait(lambda:self.latency(task),40,'terminal task '+str(task))
        # Wait for the existing durable result ACK in the worker path.
        result=self.query(task,expected)
        checked((f['exit'],f['state'])==expected,'unexpected terminal log')
        return f,result

    def service_pid(self,after=0):
        def current():
            items=rows(self.wlog,'persistent_cuda_ready')
            if items:
                pid=fields(items[-1])['pid']
                if pid!=after: return pid
            return None
        return self.wait(current,15,'new persistent service generation')

    def dispatch(self,task):
        def event():
            for r in rows(self.wlog,'persistent_cuda_dispatch'):
                f=fields(r)
                if f['task_id']==task: return f
            return None
        return self.wait(event,15,'persistent task dispatch')

    def close(self):
        for p in reversed(self.procs): stop(p)

    def evidence(self):
        return dict(coordinator=[r for r in log_rows(self.log) if r.get('event') in
                                 ('task_latency','task_result','task_dispatched','gpu_memory_capability',
                                  'gpu_memory_reserve','gpu_memory_release','task_unknown','task_result_rejected')],
                    worker=[r for r in log_rows(self.wlog) if r.get('contract')==1 or r.get('persistent')==1 or
                            str(r.get('event','')).startswith('persistent_cuda_') or r.get('event') in
                            ('task_received','task_finished','task_result_reported','task_result_retry',
                             'heartbeat_failed','heartbeat_rejected','worker_verify_failed')])


def fault_trial(build,tmp,cuda,mock):
    trial=Trial(build,tmp,'persistent',cuda)
    observations=[]
    try:
        trial.start()
        pid=trial.service_pid()
        # Stopping before submission guarantees no CUDA task can execute
        # before the injected fault; no manufactured CUDA errors.
        for name,seed,expected in [('death',9901,(-1,3)),('timeout',9902,(-1,4))]:
            os.kill(pid,signal.SIGSTOP)
            task=trial.submit('vadd',257,seed,timeout=2 if name=='timeout' else 30)
            dispatch=trial.dispatch(task)
            checked(dispatch['pid']==pid,'wrong suspended generation')
            if name=='death': os.kill(pid,signal.SIGKILL)
            f,q=trial.terminal(task,expected)
            replacement=trial.service_pid(pid)
            follow=trial.submit('vadd',257,seed+100)
            f2,q2=trial.terminal(follow,(0,2))
            d2=trial.dispatch(follow)
            checked(d2['pid']==replacement,'recovery used stale generation')
            observations.append(dict(case=name,task=task,dispatch=dispatch,result=q,old_pid=pid,
                                     new_pid=replacement,recovery_task=follow,recovery_dispatch=d2,
                                     recovery_result=q2,latency=f,recovery_latency=f2))
            pid=replacement
        if mock:
            task=trial.submit('vadd',257,9904)
            d=trial.dispatch(task)
            f,q=trial.terminal(task,(-1,3))
            new=trial.service_pid(pid)
            observations.append(dict(case='wrong_epoch',task=task,dispatch=d,result=q,old_pid=pid,new_pid=new,latency=f))
        # An over-budget task must remain queued, not evict the cached
        # payload or bypass the existing coordinator memory admission.
        task=trial.submit('vadd',4194304,9903)
        time.sleep(1.2)
        p=client(build,'client_query',[task],trial.env)
        checked(p.returncode==1 and f'QUERY_PENDING|{task}' in p.stdout,'over-budget task not pending')
        observations.append(dict(case='over_budget',task=task,pending=True))
        return dict(observations=observations,**trial.evidence())
    finally: trial.close()


def benchmark_trial(build,tmp,cuda,mode,seed):
    trial=Trial(build,tmp,mode,cuda)
    tasks=[]
    try:
        trial.start()
        begin=time.monotonic_ns()
        for j,(kind,size) in enumerate(k for k in SHAPES for _ in range(3)):
            input_seed=seed*100+j
            task=trial.submit(kind,size,input_seed)
            tasks.append(dict(task=task,kind=kind,size=size,seed=input_seed))
        trial.wait(lambda:len(rows(trial.log,'task_latency'))==len(tasks),90,'benchmark results')
        span=time.monotonic_ns()-begin
        for row in tasks:
            row['latency']=trial.latency(row['task'])
            row['result']=trial.query(row['task'],(0,2))
        return dict(seed=seed,mode=mode,span_ns=span,startup_ns=trial.startup_ns,tasks=tasks,**trial.evidence())
    finally: trial.close()


def direct_service(cuda, clean, tmp, name, budget, packets, expected, sanitizer=False):
    parent,child=socket.socketpair(socket.AF_UNIX,socket.SOCK_SEQPACKET)
    parent.settimeout(30)
    path=tmp/(name+'.log')
    args=[str(cuda),'--serve-v1']
    if sanitizer:
        args=['compute-sanitizer','--tool','memcheck','--leak-check','full','--error-exitcode','99',*args]
    with path.open('w') as log:
        p=subprocess.Popen(args,stdin=child,stdout=log,stderr=subprocess.STDOUT,
                           env=dict(clean,**{PARAM:str(budget)}))
    child.close()
    replies=[]
    try:
        ready=parent.recv(256).decode()
        checked(ready==f'READY_V1|{budget}','direct service readiness')
        for request,response in zip(packets,expected):
            parent.sendall(request.encode())
            reply=parent.recv(256).decode()
            checked(reply==response,'unexpected service reply: '+reply)
            replies.append(reply)
        parent.close()
        exitcode=p.wait(timeout=30)
        checked(exitcode==(3 if name=='budget' else 2 if name=='malformed' else 0),'direct service exit')
        raw=path.read_text()
        if sanitizer:
            checked('ERROR SUMMARY: 0 errors' in raw and 'LEAK SUMMARY: 0 bytes leaked' in raw,'CUDA sanitizer failure')
        return dict(name=name,budget=budget,packets=packets,replies=replies,ready=ready,exit=exitcode,
                    sanitizer=sanitizer,log=raw)
    finally:
        parent.close()
        if p.poll() is None: p.kill(); p.wait()


def main():
    ap=argparse.ArgumentParser(description=__doc__)
    ap.add_argument('--build',type=Path,required=True)
    ap.add_argument('--output',type=Path,required=True)
    ap.add_argument('--mock',action='store_true')
    a=ap.parse_args()
    build=a.build.resolve(); out=a.output.resolve(); out.mkdir(parents=True,exist_ok=True)
    cpu,cuda=(build/'idr-workload',build/'idr-workload-cuda')
    clean={k:v for k,v in os.environ.items() if not k.startswith('IDR_')}
    with tempfile.TemporaryDirectory(prefix='idr4f-') as td:
        tmp=Path(td)
        if a.mock:
            cuda=tmp/'idr-workload-cuda'; mock_binary(cuda)
        else:
            p=client(build,'idr-workload-cuda',['--probe','cuda',0],clean)
            checked(p.returncode==0,'physical CUDA probe failed')
            gpu=json.loads(p.stdout); checked(gpu['backend']=='cuda' and gpu['mode']=='native','invalid CUDA device')
            write(out/'gpu-probe.json',gpu)
        # Config rejects persistent mode in sandbox, unbudgeted or CPU deployment.
        invalid=[]
        for extra in ({'IDR_CUDA_PERSISTENT':'yes'},
                      {'IDR_CUDA_PERSISTENT':'1','IDR_CUDA_WORKLOAD_BINARY':str(cuda)},
                      {'IDR_CUDA_PERSISTENT':'1','IDR_CUDA_WORKLOAD_BINARY':str(cuda),PARAM:str(BUDGET),'IDR_SANDBOX_DIR':'/tmp'}):
            p=client(build,'worker_agent',[2],dict(clean,**extra))
            checked(p.returncode==1 and 'persistent_cuda_config_invalid' in p.stdout+p.stderr,'unsafe configuration accepted')
            invalid.append(dict(config={k:v for k,v in extra.items() if k!='IDR_CUDA_WORKLOAD_BINARY'},exit=p.returncode))
        write(out/'invalid.json',invalid)
        d=tmp/'fault'; d.mkdir()
        fault=fault_trial(build,d,cuda,a.mock)
        write(out/'fault.json',fault)
        print('PASS fault: daemon death, timeout, restart, admission'+(', wrong epoch (mock)' if a.mock else ''),flush=True)
        if a.mock:
            write(out/'status.json',dict(state='passed',mode='mock_control_only'))
            return
        direct=[]
        direct.append(direct_service(cuda,clean,tmp,'budget',3084,
           ['RUN_V1|1|1|vadd|257|8801|0|1','RUN_V1|2|1|vadd|257|8802|0|1',
            'RUN_V1|3|1|vadd|258|8803|0|1'],['DONE_V1|1|1|0','DONE_V1|2|1|0','DONE_V1|3|1|3']))
        direct.append(direct_service(cuda,clean,tmp,'malformed',BUDGET,
           ['RUN_V1|1|1|vadd|257|1|0|1|extra'],['']))
        shapes=[('vadd',257),('vadd',257),('reduce',65537),('reduce',65537),('matmul',33),('matmul',33)]
        direct.append(direct_service(cuda,clean,tmp,'sanitizer',BUDGET,
           [f'RUN_V1|{j+1}|1|{k}|{n}|{8810+j}|0|1' for j,(k,n) in enumerate(shapes)],
           [f'DONE_V1|{j+1}|1|0' for j in range(len(shapes))],sanitizer=True))
        write(out/'direct.json',direct)
        print('PASS direct protocol, exact budget, cache switches and Compute Sanitizer',flush=True)
        trials=[]
        for i,seed in enumerate(SEEDS):
            for mode in (('oneshot','persistent') if i%2==0 else ('persistent','oneshot')):
                d=tmp/f'{seed}-{mode}'; d.mkdir()
                t=benchmark_trial(build,d,cuda,mode,seed)
                trials.append(t); write(out/'trials.json',trials)
                print('PASS',seed,mode,'span seconds',round(t['span_ns']/1e9,3),flush=True)
        refs=[]
        jobs={(r['kind'],r['size'],r['seed']) for t in trials for r in t['tasks']}
        jobs.update(('vadd',257,s) for s in (10001,10002,8801,8802))
        jobs.update((k,n,8810+j) for j,(k,n) in enumerate(shapes))
        for kind,size,seed in sorted(jobs):
            p=client(build,'idr-workload',['cpu',kind,size,seed,0,1],clean)
            checked(p.returncode==0,'CPU reference failed')
            refs.append(json.loads(p.stdout))
        write(out/'references.json',refs)
        write(out/'status.json',dict(state='passed',mode='physical_native',trials=len(trials),tasks=sum(len(t['tasks']) for t in trials)))


if __name__=='__main__': main()
