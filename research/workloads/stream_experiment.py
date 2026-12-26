"""Phase 4H: native single-stream vs dual-stream paired task execution.
Mock mode exercises lifecycle and admission only, never GPU performance."""
import argparse
import json
from pathlib import Path
import signal
import subprocess
import time
import tempfile
import re

from persistent_experiment import Trial, PARAM, write, client, rows
from auto_concurrent_experiment import fields, log_rows
from runtime_smoke import checked

BUDGET = 16 * 1024 * 1024
SEEDS = (9401, 9402, 9403, 9404, 9405)
SHAPES = (('vadd', 262145), ('reduce', 524289), ('matmul', 256))
REPEATS = 12


def mock_binary(path):
    path.write_text("""#!/usr/bin/env python3
import os,socket,sys
assert sys.argv[1:]==['--serve-stream-v1']
s=socket.socket(fileno=0)
s.send(('READY_STREAM_V1|'+os.environ['IDR_CUDA_MEMORY_BUDGET_BYTES']+'|'+os.environ['IDR_CUDA_STREAM_SLOTS']).encode())
while True:
    data=s.recv(256)
    if not data: break
    tag,slot,task,epoch,kind,size,seed,warm,reps=data.decode().split('|')
    assert tag=='RUN_STREAM_V1'
    if seed=='9991':
        peer=s.recv(256).decode().split('|')
        assert peer[0]=='RUN_STREAM_V1'
        epoch=str(int(epoch)+1)
    s.send(f'DONE_STREAM_V1|{slot}|{task}|{epoch}|0'.encode())
""")
    path.chmod(0o755)


class StreamTrial(Trial):
    def __init__(self,build,tmp,slots,cuda):
        super().__init__(build,tmp,'persistent',cuda)
        self.slots=slots
        self.env.update(IDR_AGENT_EVENT_DISPATCH='1',IDR_CUDA_STREAM_SLOTS=str(slots),IDR_LOG_LEVEL='debug')

    def submit(self,kind,size,seed,timeout=30,repeats=1):
        p=client(self.build,'client_submit',['--timeout',timeout,self.cuda,'cuda',kind,size,seed,0,repeats,0],self.env)
        m=re.search(r'SUBMIT_ACK\|(\d+)\|[01]',p.stdout)
        checked(p.returncode==0 and m,'submit failed: '+p.stdout+' '+p.stderr)
        return int(m.group(1))

    def dispatch(self,task):
        def event():
            for row in rows(self.wlog,'stream_dispatch'):
                f=fields(row)
                if f['task_id']==task: return f
        return self.wait(event,15,'stream dispatch '+str(task))

    def evidence(self):
        evidence=super().evidence()
        evidence['coordinator'] += [r for r in log_rows(self.log) if r.get('event') in
            ('cuda_stream_capability','event_wait_dispatch','auth_failed','result_epoch_mismatch')]
        evidence['worker'] += [r for r in log_rows(self.wlog) if r.get('stream_service')==1 and r.get('contract')!=1 or
            r.get('event') in ('stream_dispatch','stream_reset','event_response_mismatch','task_request_failed','task_accept_failed')]
        # Evidence lifecycle is ordered in the original logs; don't concatenate
        # filtered lists when reconstructing reserve/release sequence.
        evidence['coordinator']=[r for r in log_rows(self.log) if r in evidence['coordinator']]
        evidence['worker']=[r for r in log_rows(self.wlog) if r in evidence['worker']]
        return evidence


def benchmark(build,tmp,slots,cuda,seed):
    t=StreamTrial(build,tmp,slots,cuda)
    tasks=[]
    try:
        t.start()
        begin=time.monotonic_ns()
        for j,(kind,size) in enumerate(k for k in SHAPES for _ in range(2)):
            inp=seed*100+j
            tasks.append(dict(task=t.submit(kind,size,inp,repeats=REPEATS),kind=kind,size=size,seed=inp,repeats=REPEATS))
        t.wait(lambda:len(rows(t.log,'task_latency'))==len(tasks),90,'benchmark completion')
        span=time.monotonic_ns()-begin
        for row in tasks:
            row['latency']=t.latency(row['task'])
            row['result']=t.query(row['task'],(0,2))
        return dict(seed=seed,slots=slots,span_ns=span,startup_ns=t.startup_ns,tasks=tasks,**t.evidence())
    finally: t.close()


def fault(build,tmp,cuda,mock):
    t=StreamTrial(build,tmp,2,cuda)
    obs=[]
    try:
        t.start()
        pid=t.service_pid()
        # Suspend before assignment. A 12-MiB lease blocks another
        # 12-MiB lease but leaves a 4-MiB aligned exact-fit lease.
        os_kill(pid,signal.SIGSTOP)
        a=t.submit('vadd',1048576,9801)
        da=t.dispatch(a)
        b=t.submit('vadd',1048576,9802)
        c=t.submit('vadd',349525,9803)
        dc=t.dispatch(c)
        checked(da['pid']==dc['pid']==pid and dc['active']==2 and dc['reserved_bytes']==BUDGET,'exact-fit admission')
        checked(not any(fields(r)['task']==b for r in rows(t.log,'gpu_memory_reserve')),'aggregate admission bypass')
        os_kill(pid,signal.SIGKILL)
        results=[t.terminal(i,(-1,3))[1] for i in (a,c)]
        replacement=t.service_pid(pid)
        fb,qb=t.terminal(b,(0,2))
        db=t.dispatch(b)
        checked(db['pid']==replacement,'blocked job ran on stale PID')
        obs.append(dict(case='death_with_exact_fit',old_pid=pid,new_pid=replacement,failed=[a,c],
                        results=results,blocked=b,blocked_result=qb,dispatch=[da,dc],recovery_dispatch=db))
        pid=replacement
        os_kill(pid,signal.SIGSTOP)
        a=t.submit('vadd',257,9804,timeout=2)
        da=t.dispatch(a)
        c=t.submit('reduce',259,9805,timeout=30)
        dc=t.dispatch(c)
        checked(da['pid']==dc['pid']==pid and dc['active']==2,'timeout did not have peer')
        results=[t.terminal(a,(-1,4))[1],t.terminal(c,(-1,3))[1]]
        replacement=t.service_pid(pid)
        follow=t.submit('reduce',259,9806)
        q=t.terminal(follow,(0,2))[1]
        d=t.dispatch(follow)
        checked(d['pid']==replacement,'timeout follow-up stale')
        obs.append(dict(case='deadline_collateral',old_pid=pid,new_pid=replacement,failed=[a,c],results=results,
                        recovery=follow,recovery_result=q,dispatch=[da,dc],recovery_dispatch=d))
        if mock:
            pid=replacement
            a=t.submit('vadd',257,9991); da=t.dispatch(a)
            c=t.submit('reduce',259,9992); dc=t.dispatch(c)
            results=[t.terminal(i,(-1,3))[1] for i in (a,c)]
            replacement=t.service_pid(pid)
            obs.append(dict(case='wrong_epoch_both_fail',failed=[a,c],results=results,old_pid=pid,new_pid=replacement))
        oversized=t.submit('vadd',2097152,9807)
        time.sleep(.3)
        p=client(build,'client_query',[oversized],t.env)
        checked(p.returncode==1 and f'QUERY_PENDING|{oversized}' in p.stdout,'oversized request not pending')
        obs.append(dict(case='oversized_pending',task=oversized))
        return dict(observations=obs,**t.evidence())
    finally: t.close()


def os_kill(pid,sig):
    import os
    os.kill(pid,sig)


def main():
    ap=argparse.ArgumentParser(description=__doc__)
    ap.add_argument('--build',type=Path,required=True)
    ap.add_argument('--output',type=Path,required=True)
    ap.add_argument('--mock',action='store_true')
    a=ap.parse_args(); build=a.build.resolve(); out=a.output.resolve(); out.mkdir(parents=True,exist_ok=True)
    with tempfile.TemporaryDirectory(prefix='idr4h-') as td:
        tmp=Path(td)
        cuda=build/'idr-workload-cuda'
        if a.mock:
            cuda=tmp/'idr-workload-cuda'; mock_binary(cuda)
        else:
            probe=subprocess.run([str(cuda),'--probe','cuda','0'],capture_output=True,text=True,check=True)
            gpu=json.loads(probe.stdout); checked(gpu['mode']=='native' and gpu['backend']=='cuda','native probe')
            write(out/'gpu-probe.json',gpu)
        d=tmp/'fault'; d.mkdir()
        write(out/'fault.json',fault(build,d,cuda,a.mock))
        print('PASS aggregate arena exact-fit, two-task service death/deadline, recovery and oversized pending',flush=True)
        if a.mock:
            write(out/'status.json',dict(state='passed',mode='mock_control_only'))
            return
        trials=[]
        for i,seed in enumerate(SEEDS):
            for slots in ((1,2) if i%2==0 else (2,1)):
                d=tmp/f'{seed}-{slots}'; d.mkdir()
                r=benchmark(build,d,slots,cuda,seed); trials.append(r); write(out/'trials.json',trials)
                print('PASS',seed,slots,'span seconds',round(r['span_ns']/1e9,3),flush=True)
        jobs={(r['kind'],r['size'],r['seed']) for t in trials for r in t['tasks']}
        jobs.update([('vadd',1048576,9802),('reduce',259,9806)])
        refs=[]
        for kind,size,seed in sorted(jobs):
            p=subprocess.run([str(build/'idr-workload'),'cpu',kind,str(size),str(seed),'0','1'],capture_output=True,text=True,check=True)
            refs.append(json.loads(p.stdout))
        write(out/'references.json',refs)
        write(out/'status.json',dict(state='passed',mode='physical_native',trials=len(trials),tasks=sum(len(t['tasks']) for t in trials)))


if __name__=='__main__': main()
