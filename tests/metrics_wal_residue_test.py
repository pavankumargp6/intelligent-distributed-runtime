"""Diagnostic reproducer for the pre-6B metrics cleanup vulnerability.

This is not a recovery bug: recovery is expected to restore retained
state. The old fixture removed only its WAL basename, not its family.
"""
import os
from pathlib import Path
import socket
import subprocess
import tempfile

from metrics_fixture import ROOT, checked, port, stop, wait_until


def main():
    build=ROOT/'build'
    with tempfile.TemporaryDirectory(prefix='idr-wal-residue-') as tmp:
        d=Path(tmp)
        endpoint=port()
        wal=d/'old-wal.log'
        env={k:v for k,v in os.environ.items() if not k.startswith('IDR_')}
        env.update(IDR_INSECURE='1',IDR_BIND_ADDR='127.0.0.1',IDR_PORT=str(endpoint),
                   IDR_COORDINATOR_HOST='127.0.0.1',IDR_COORDINATOR_PORT=str(endpoint),
                   IDR_METRICS_PORT='0',IDR_WAL_PATH=str(wal),IDR_HA_ENABLED='0',
                   IDR_ALLOWED_COMMANDS='echo')
        def start(name,*argv):
            with (d/(name+'.log')).open('w') as f:
                return subprocess.Popen(list(map(str,argv)),env=env,cwd=d,stdout=f,
                                        stderr=subprocess.STDOUT,start_new_session=True)
        def ready():
            try:
                with socket.create_connection(('127.0.0.1',endpoint),timeout=.2): return True
            except OSError: return False
        def cli(name,*args):
            return subprocess.check_output([str(build/name),*map(str,args)],cwd=d,
                                           env=env,text=True,timeout=5).strip()
        coordinator=worker=None
        try:
            coordinator=start('coordinator',build/'runtime_server')
            wait_until(ready,[coordinator],10,'startup')
            initial=cli('client_metrics')
            checked('submitted=0|completed=0' in initial,'initial state not zero')
            print('INITIAL:',initial)
            worker=start('worker',build/'worker_agent',1)
            wait_until(lambda:'worker_registered' in (d/'worker.log').read_text(),
                       [coordinator,worker],10,'registration')
            print(cli('client_submit','echo','first'))
            wait_until(lambda:'submitted=1|completed=1' in cli('client_metrics'),
                       [coordinator,worker],15,'task completion')
            stop(worker); stop(coordinator)
            wal.unlink(missing_ok=True)
            leftovers=sorted(x.name for x in d.glob('old-wal.log*'))
            checked(any('.snap.' in x for x in leftovers),'no snapshot retained')
            print('OLD CLEANUP LEAVES:',leftovers)
            coordinator=start('restarted',build/'runtime_server')
            wait_until(ready,[coordinator],10,'restart')
            reply=cli('client_metrics')
            print('AFTER REUSING WAL BASENAME:',reply)
            checked('submitted=1|completed=1' in reply,'recovery did not restore counters')
            print('PASS: retained snapshots/segments restore prior counters after basename-only cleanup')
        finally:
            stop(worker); stop(coordinator)


if __name__=='__main__':
    main()
