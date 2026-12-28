"""Prove independent fixtures even with inherited IDR settings and concurrent runs."""
from concurrent.futures import ThreadPoolExecutor
import os
from pathlib import Path
import subprocess
import sys
import tempfile

ROOT=Path(__file__).resolve().parents[1]


def main():
    with tempfile.TemporaryDirectory(prefix='idr-metrics-negative-') as d:
        env=dict(os.environ, IDR_PORT='invalid', IDR_COORDINATOR_PORT='invalid',
                 IDR_INSECURE='0', IDR_HA_ENABLED='1', IDR_WAL_PATH=d+'/must-not-exist',
                 IDR_METRICS_PORT='invalid')
        env.pop('IDR_METRICS_TEST_PORT',None)
        def run(mode):
            p=subprocess.run([sys.executable, str(ROOT/'tests/metrics_fixture.py'),mode],
                              cwd=d,env=env,text=True,capture_output=True,timeout=40)
            print(p.stdout, p.stderr, end='',flush=True)
            if p.returncode: raise RuntimeError('isolated fixture failed')
        with ThreadPoolExecutor(max_workers=4) as pool:
            list(pool.map(run,['protocol','http','protocol','http']))
        if list(Path(d).iterdir()): raise RuntimeError('inherited WAL directory modified')
        for bad in ('0','5001','65536','bad'):
            p=subprocess.run([sys.executable,str(ROOT/'tests/metrics_fixture.py'),'http'],
                    env=dict(env,IDR_METRICS_TEST_PORT=bad),capture_output=True,text=True,timeout=5)
            if p.returncode==0 or 'invalid IDR_METRICS_TEST_PORT' not in p.stderr:
                raise RuntimeError('invalid override not rejected')
    print('PASS: four concurrent isolated metrics fixtures and four invalid overrides')


if __name__=='__main__':
    main()
