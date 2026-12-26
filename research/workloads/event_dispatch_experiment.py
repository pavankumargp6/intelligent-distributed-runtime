"""Phase 4G: paired persistent CUDA polling vs bounded event-wait dispatch.
Control tests use a fixture, not CUDA. Native experiments require real CUDA."""
import argparse
import hashlib
import hmac
import json
import os
from pathlib import Path
import re
import secrets
import signal
import socket
import struct
import tempfile
import time

from persistent_experiment import (Trial, BUDGET, PARAM, SHAPES, mock_binary,
                                   write, client, rows)
from auto_concurrent_experiment import log_rows, fields
from runtime_smoke import checked, stop

SEEDS = (9201, 9202, 9203, 9204, 9205)
SUFFIX = '|@IDR4G:'


class EventTrial(Trial):
    def __init__(self, build, tmp, mode, cuda):
        super().__init__(build, tmp, mode, cuda)
        self.env.update(IDR_AGENT_EVENT_DISPATCH='1' if mode=='event' else '0',
                        IDR_LOG_LEVEL='debug')

    def evidence(self):
        evidence=super().evidence()
        evidence['coordinator'] += [r for r in log_rows(self.log) if r.get('event') in
            ('event_wait_parked','event_wait_dispatch','auth_failed','task_accept_epoch_mismatch')]
        evidence['worker'] += [r for r in log_rows(self.wlog) if r.get('event') in
            ('event_dispatch_enabled','event_response_mismatch','task_request_failed','task_accept_failed')]
        return evidence


def sign(msg,secret,direction,role):
    ts=str(int(time.time()))
    mac=hmac.new(secret.encode(),f'IDR-AUTH-V1|{direction}|{role}|{ts}|{msg}'.encode(),
                 hashlib.sha256).hexdigest()
    return f'{msg}|{ts}|{mac}'.encode()


def pack(payload):
    return struct.pack('!I',len(payload))+payload


def read_frame(s):
    def exact(n):
        data=b''
        while len(data)<n:
            part=s.recv(n-len(data))
            if not part: raise EOFError('connection closed')
            data+=part
        return data
    n=struct.unpack('!I',exact(4))[0]
    checked(0<n<=4096,'invalid frame size')
    return exact(n)


def verified_response(payload,secret,nonce):
    msg,ts,mac=payload.decode().rsplit('|',2)
    expect=hmac.new(secret.encode(),f'IDR-AUTH-V1|coordinator-to-worker|coordinator|{ts}|{msg}'.encode(),
                    hashlib.sha256).hexdigest()
    checked(hmac.compare_digest(mac,expect),'wrong response MAC')
    checked(abs(int(time.time())-int(ts))<=60,'stale response')
    plain,echo=msg.rsplit(SUFFIX,1)
    checked(echo==nonce,'wrong request nonce')
    return plain


class Peer:
    def __init__(self,t):
        self.sock=socket.create_connection(('127.0.0.1',t.port),timeout=3)
        self.secret=t.env['IDR_WORKER_SECRET']
    def packet(self,msg,nonce):
        return pack(sign(msg+SUFFIX+nonce,self.secret,'worker-to-coordinator','worker'))
    def send(self,msg):
        nonce=secrets.token_hex(16)
        data=self.packet(msg,nonce)
        self.sock.sendall(data)
        return nonce,data
    def reply(self,nonce):
        return verified_response(read_frame(self.sock),self.secret,nonce)
    def rpc(self,msg):
        n,_=self.send(msg)
        return self.reply(n)
    def close(self): self.sock.close()


def control_trial(build,tmp,cuda):
    t=EventTrial(build,tmp,'event',cuda)
    peers=[]
    def peer():
        p=Peer(t); peers.append(p); return p
    def parked(previous):
        t.wait(lambda:len(rows(t.log,'event_wait_parked'))>previous,3,'wait not parked')
    def npark(): return len(rows(t.log,'event_wait_parked'))
    def closed(p):
        try: read_frame(p.sock)
        except (EOFError,ConnectionResetError): return
        raise AssertionError('wait was not cancelled')
    cases=[]
    try:
        t.launch(t.log,[build/'runtime_server'],{})
        def ready():
            try:
                with socket.create_connection(('127.0.0.1',t.port),timeout=.2): return True
            except OSError: return False
        t.wait(ready,10,'coordinator start')
        p=peer()
        reg=f'REGISTER|2|100|8192|0|1|CUDA_MEM_V1|{cuda}|{BUDGET}'
        checked(p.rpc(reg)=='REGISTER_ACK|CUDA_MEM_V1','registration failed')
        # Same message, different authenticated nonce: no false replay.
        timestamps=[]
        for _ in range(12):
            n,packet=p.send('HEARTBEAT|2|0|1|0')
            timestamps.append(packet[4:].decode().rsplit('|',2)[1])
            checked(p.reply(n)=='HEARTBEAT_ACK','heartbeat collision')
        checked(len(set(timestamps))<len(timestamps),'no same-second messages tested')
        cases.append('same_second_heartbeats')
        q=peer(); n,packet=q.send('HEARTBEAT|2|0|1|1')
        checked(q.reply(n)=='HEARTBEAT_ACK','fresh heartbeat')
        q.sock.sendall(packet)
        t.wait(lambda:any('replay_detected' in r['msg'] for r in rows(t.log,'auth_failed')),3,'replay not rejected')
        q.sock.settimeout(.15)
        try: read_frame(q.sock)
        except socket.timeout: pass
        else: raise AssertionError('replay got reply')
        q.close(); cases.append('identical_signed_replay_rejected')
        before=time.monotonic_ns(); n,_=p.send('TASK_WAIT|2|1')
        checked(p.reply(n)=='NO_TASK','idle wait failed')
        idle_ms=(time.monotonic_ns()-before)/1e6
        checked(850<=idle_ms<=2500,'idle wait not bounded')
        cases.append('idle_timeout')
        # Pending wait must not reserve a slot or occupy the event loop.
        b=npark(); n,_=p.send('TASK_WAIT|2|2'); parked(b)
        q=peer()
        checked(q.rpc('TASK_WAIT|2|3')=='EVENT_REJECT','duplicate wait accepted')
        q.close(); cases.append('duplicate_wait_rejected')
        q=peer(); checked(q.rpc(reg)=='REGISTER_ACK|CUDA_MEM_V1','re-registration')
        checked(p.reply(n)=='EVENT_REJECT','old wait survived generation change')
        cases.append('registration_generation_cancel')
        # Same socket sends a second frame while a wait is outstanding.
        b=npark(); p.send('TASK_WAIT|2|4'); parked(b)
        p.send('HEARTBEAT|2|0|1|4'); closed(p)
        cases.append('pipelining_cancel')
        b=npark(); q.send('TASK_WAIT|2|5'); parked(b); q.close()
        time.sleep(.12)
        task=t.submit('vadd',257,9350)
        checked(not rows(t.log,'task_dispatched'),'disconnected waiter leased task')
        cases.append('disconnect_no_lease')
        # Queued task is given to a fresh wait; accept is fenced. This is a
        # simulated peer deliberately not executing the assigned workload.
        p=peer(); resp=p.rpc('TASK_WAIT|2|6')
        checked(resp.startswith(f'TASK_ASSIGN|{task}|'),'fresh waiter missed queued task')
        checked(p.rpc(f'TASK_ACCEPT|{task}|999')==f'TASK_ACCEPT_REJECT|{task}|epoch_mismatch','wrong epoch accepted')
        cases.append('fresh_wait_dispatch_and_wrong_epoch_rejection')
        # Release the simulated lease (no CUDA is claimed) then verify a
        # waiter already parked on an empty queue wakes for a new SUBMIT.
        epoch=int(resp.rsplit('|',4)[1])
        checked(p.rpc(f'TASK_ACCEPT|{task}|{epoch}')==f'TASK_ACCEPT_ACK|{task}','control accept')
        checked(p.rpc(f'TASK_RESULT|{task}|2|-1|3|{epoch}')=='TASK_RESULT_ACK','control result')
        b=npark(); n,_=p.send('TASK_WAIT|2|7'); parked(b)
        begin=time.monotonic_ns()
        next_task=t.submit('vadd',257,9351)
        checked(p.reply(n).startswith(f'TASK_ASSIGN|{next_task}|'),'parked waiter missed submission')
        wake_ms=(time.monotonic_ns()-begin)/1e6
        checked(wake_ms<1000,'did not wake within wait interval')
        cases.append('submission_wakes_parked_waiter')
        checked(len(rows(t.log,'task_dispatched'))==2,'duplicate lease')
        return dict(mode='control_only',cases=cases,idle_wait_ms=idle_ms,
                    submit_to_assignment_ms=wake_ms,heartbeat_requests=12,
                    distinct_heartbeat_seconds=len(set(timestamps)),
                    dispatch_count=len(rows(t.log,'task_dispatched')))
    finally:
        for p in peers: p.close()
        t.close()


def wrong_echo_trial(build,tmp,cuda):
    # Authenticated mock server sends a valid MAC but the wrong nonce.
    # This fixture never executes a GPU workload.
    t=EventTrial(build,tmp,'event',cuda)
    with socket.socket() as listener:
        listener.setsockopt(socket.SOL_SOCKET,socket.SO_REUSEADDR,1)
        listener.bind(('127.0.0.1',t.port)); listener.listen(); listener.settimeout(8)
        try:
            worker=t.launch(t.wlog,[build/'worker_agent',2],
                {'IDR_CUDA_WORKLOAD_BINARY':str(cuda),PARAM:str(BUDGET),'IDR_CUDA_PERSISTENT':'1'})
            with listener.accept()[0] as c:
                c.settimeout(3)
                request=read_frame(c).decode().rsplit('|',2)[0]
                checked(request.startswith('REGISTER|2|') and SUFFIX in request,'expected correlated registration')
                nonce=request.rsplit(SUFFIX,1)[1]
                other=('0' if nonce[0]!='0' else '1')+nonce[1:]
                response=sign('REGISTER_ACK|CUDA_MEM_V1'+SUFFIX+other,t.env['IDR_WORKER_SECRET'],
                              'coordinator-to-worker','coordinator')
                c.sendall(pack(response))
                t.wait(lambda:rows(t.wlog,'event_response_mismatch'),3,'wrong nonce not rejected')
                checked(not rows(t.wlog,'worker_registered'),'wrong nonce accepted')
            return dict(mode='control_only',case='wrong_signed_response_nonce',rejected=True)
        finally: t.close()


def benchmark(build,tmp,cuda,mode,seed):
    t=EventTrial(build,tmp,mode,cuda)
    tasks=[]
    try:
        t.start()
        begin=time.monotonic_ns()
        for j,(kind,size) in enumerate(k for k in SHAPES for _ in range(3)):
            inp=seed*100+j
            tasks.append(dict(task=t.submit(kind,size,inp),kind=kind,size=size,seed=inp))
        t.wait(lambda:len(rows(t.log,'task_latency'))==len(tasks),90,'benchmark results')
        span=time.monotonic_ns()-begin
        for r in tasks:
            r['latency']=t.latency(r['task'])
            r['result']=t.query(r['task'],(0,2))
        return dict(seed=seed,mode=mode,span_ns=span,startup_ns=t.startup_ns,tasks=tasks,**t.evidence())
    finally: t.close()


def fault(build,tmp,cuda,mock):
    t=EventTrial(build,tmp,'event',cuda)
    observations=[]
    try:
        t.start()
        pid=t.service_pid()
        for name,seed,expected in [('death',9901,(-1,3)),('timeout',9902,(-1,4))]:
            os.kill(pid,signal.SIGSTOP)
            task=t.submit('vadd',257,seed,timeout=2 if name=='timeout' else 30)
            dispatch=t.dispatch(task)
            checked(dispatch['pid']==pid,'wrong suspended generation')
            if name=='death': os.kill(pid,signal.SIGKILL)
            f,q=t.terminal(task,expected)
            replacement=t.service_pid(pid)
            follow=t.submit('vadd',257,seed+100)
            f2,q2=t.terminal(follow,(0,2))
            d2=t.dispatch(follow)
            checked(d2['pid']==replacement,'stale service reused')
            observations.append(dict(case=name,task=task,dispatch=dispatch,result=q,old_pid=pid,
                                     new_pid=replacement,recovery_task=follow,recovery_dispatch=d2,
                                     recovery_result=q2,latency=f,recovery_latency=f2))
            pid=replacement
        if mock:
            task=t.submit('vadd',257,9904); d=t.dispatch(task); f,q=t.terminal(task,(-1,3))
            observations.append(dict(case='wrong_epoch',task=task,dispatch=d,result=q,new_pid=t.service_pid(pid)))
        task=t.submit('vadd',4194304,9903)
        time.sleep(1.2)
        p=client(build,'client_query',[task],t.env)
        checked(p.returncode==1 and f'QUERY_PENDING|{task}' in p.stdout,'over-budget task not pending')
        observations.append(dict(case='over_budget',task=task,pending=True))
        return dict(observations=observations,**t.evidence())
    finally: t.close()


def main():
    ap=argparse.ArgumentParser(description=__doc__)
    ap.add_argument('--build',type=Path,required=True)
    ap.add_argument('--output',type=Path,required=True)
    ap.add_argument('--mock',action='store_true')
    a=ap.parse_args()
    build=a.build.resolve(); out=a.output.resolve(); out.mkdir(parents=True,exist_ok=True)
    clean={k:v for k,v in os.environ.items() if not k.startswith('IDR_')}
    with tempfile.TemporaryDirectory(prefix='idr4g-') as td:
        tmp=Path(td); mock_path=tmp/'idr-workload-cuda'; mock_binary(mock_path)
        control_dir=tmp/'control'; control_dir.mkdir()
        write(out/'control.json',control_trial(build,control_dir,mock_path))
        echo_dir=tmp/'echo'; echo_dir.mkdir()
        write(out/'wrong-echo.json',wrong_echo_trial(build,echo_dir,mock_path))
        print('PASS bounded wait, cancellation, replay and response nonce controls',flush=True)
        cuda=mock_path if a.mock else build/'idr-workload-cuda'
        if not a.mock:
            p=client(build,'idr-workload-cuda',['--probe','cuda',0],clean)
            checked(p.returncode==0,'physical CUDA probe failed')
            gpu=json.loads(p.stdout); checked(gpu['backend']=='cuda' and gpu['mode']=='native','invalid CUDA device')
            write(out/'gpu-probe.json',gpu)
        d=tmp/'fault'; d.mkdir()
        write(out/'fault.json',fault(build,d,cuda,a.mock))
        print('PASS event path daemon death, timeout, restart and memory admission',flush=True)
        if a.mock:
            d=tmp/'mock-burst'; d.mkdir()
            write(out/'mock-burst.json',benchmark(build,d,cuda,'event',SEEDS[0]))
            write(out/'status.json',dict(state='passed',mode='mock_control_only'))
            return
        trials=[]
        for i,seed in enumerate(SEEDS):
            for mode in (('poll','event') if i%2==0 else ('event','poll')):
                d=tmp/f'{seed}-{mode}'; d.mkdir()
                trial=benchmark(build,d,cuda,mode,seed)
                trials.append(trial); write(out/'trials.json',trials)
                print('PASS',seed,mode,'span seconds',round(trial['span_ns']/1e9,3),flush=True)
        jobs={(r['kind'],r['size'],r['seed']) for t in trials for r in t['tasks']}
        jobs.update(('vadd',257,s) for s in (10001,10002))
        refs=[]
        for kind,size,seed in sorted(jobs):
            p=client(build,'idr-workload',['cpu',kind,size,seed,0,1],clean)
            checked(p.returncode==0,'CPU reference failed')
            refs.append(json.loads(p.stdout))
        write(out/'references.json',refs)
        write(out/'status.json',dict(state='passed',mode='physical_native',trials=len(trials),tasks=sum(len(t['tasks']) for t in trials)))


if __name__=='__main__': main()
