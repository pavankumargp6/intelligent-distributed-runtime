"""Loopback-only IDR execution smoke: submit named CPU workload commands."""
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

ROOT=Path(__file__).resolve().parents[2]


def checked(condition,message):
    if not condition:
        raise RuntimeError(message)


def stop(proc):
    if proc and proc.poll() is None:
        try:
            os.killpg(proc.pid,signal.SIGTERM)
            proc.wait(timeout=4)
        except subprocess.TimeoutExpired:
            os.killpg(proc.pid,signal.SIGKILL)
            proc.wait(timeout=4)
        except ProcessLookupError:
            pass


def main():
    ap=argparse.ArgumentParser(description=__doc__)
    ap.add_argument('--build',type=Path,default=ROOT/'build')
    args=ap.parse_args()
    build=args.build.resolve()
    exe=build/'idr-workload'
    cases={'vadd':257,'reduce':257,'matmul':17}
    expected={w:json.loads(subprocess.check_output([str(exe),'cpu',w,str(n),'3001','0','1'],
                                                  text=True,timeout=10))['digest'] for w,n in cases.items()}
    with tempfile.TemporaryDirectory(prefix='idr-native-smoke-') as tmp:
        with socket.socket() as s:
            s.bind(('127.0.0.1',0))
            port=s.getsockname()[1]
        env={k:v for k,v in os.environ.items() if not k.startswith('IDR_')}
        env.update(IDR_BIND_ADDR='127.0.0.1',IDR_PORT=str(port),IDR_METRICS_PORT='0',
                   IDR_COORDINATOR_HOST='127.0.0.1',IDR_COORDINATOR_PORT=str(port),
                   IDR_WAL_PATH=str(Path(tmp)/'wal'),IDR_HA_ENABLED='0',
                   IDR_ALLOWED_COMMANDS=str(exe),
                   IDR_WORKER_SECRET=secrets.token_hex(32),IDR_CLIENT_SECRET=secrets.token_hex(32))
        coord=worker=None
        coord_log=Path(tmp)/'coordinator.log'
        worker_log=Path(tmp)/'worker.log'
        try:
            with coord_log.open('w') as c, worker_log.open('w') as w:
                coord=subprocess.Popen([str(build/'runtime_server')],env=env,cwd=tmp,stdout=c,
                                       stderr=subprocess.STDOUT,start_new_session=True)
                deadline=time.monotonic()+10
                while time.monotonic()<deadline:
                    checked(coord.poll() is None,'coordinator exited before startup')
                    try:
                        with socket.create_connection(('127.0.0.1',port),timeout=.3):
                            break
                    except OSError:
                        time.sleep(.1)
                else:
                    raise RuntimeError('coordinator startup timed out')
                # Submit before worker startup to exercise the durable queue.
                ids={}
                for workload,n in cases.items():
                    answer=subprocess.check_output([str(build/'client_submit'),'--timeout','15',str(exe),
                                          'cpu',workload,str(n),'3001','0','1'],
                                          env=env,cwd=tmp,text=True,timeout=8)
                    match=re.search(r'SUBMIT_ACK\|(\d+)\|[01](?:\s|$)',answer)
                    checked(match is not None,f'submission rejected: {answer}')
                    ids[workload]=int(match.group(1))
                checked(len(set(ids.values()))==len(cases),'duplicate IDs')
                worker=subprocess.Popen([str(build/'worker_agent'),'1'],env=env,cwd=tmp,stdout=w,
                                        stderr=subprocess.STDOUT,start_new_session=True)
                for workload,task_id in ids.items():
                    deadline=time.monotonic()+20
                    while time.monotonic()<deadline:
                        checked(coord.poll() is None and worker.poll() is None,'runtime stopped')
                        query=subprocess.run([str(build/'client_query'),str(task_id)],env=env,
                                             cwd=tmp,text=True,capture_output=True,timeout=5)
                        answer=query.stdout
                        m=re.search(r'QUERY_RESULT\|(\d+)\|(\d+)\|(-?\d+)\|(\d+)',answer)
                        if m:
                            checked(query.returncode==0 and tuple(map(int,m.groups()))==(task_id,1,0,2),
                                    f'non-completed workload: {answer}')
                            break
                        checked(query.returncode==1 and re.search(r'QUERY_PENDING\|'+str(task_id)+r'(?:\s|$)',answer),
                                f'unexpected query response: {answer} {query.stderr}')
                        # Signed identical queries in the same second are
                        # intentionally rejected by the existing replay cache.
                        time.sleep(1.1)
                    else:
                        raise RuntimeError(f'query timeout for {workload}')
                # Workers inherit stdout for child executables. Verify actual
                # output JSON rather than just trusting exit status.
                observed={}
                for line in worker_log.read_text(errors='replace').splitlines():
                    try:
                        row=json.loads(line)
                    except json.JSONDecodeError:
                        continue
                    if row.get('contract')==1 and row.get('backend')=='cpu':
                        checked(row.get('verified') is True,'worker output not verified')
                        observed[row['workload']]=row['digest']
                checked(observed==expected,f'worker digests differ: {observed!r} vs {expected!r}')
                print(json.dumps({'mode':'native','backend':'cpu','runtime':'loopback',
                                  'tasks_completed':len(ids),'digests':observed,'task_ids':ids},sort_keys=True))
                print('PASS: 3 durable-queue submissions, worker execution, successful query and exact result digests')
        finally:
            stop(worker)
            stop(coord)


if __name__=='__main__':
    main()
