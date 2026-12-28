"""Supplement Phase 6C's make test with all five standalone CPU integrations."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import signal
import subprocess
import sys
import time

TARGETS=('test-workloads-runtime','test-cuda-routing-runtime','test-auto-placement-runtime',
         'test-auto-adaptive-runtime','test-persistent-runtime')


def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('--repo',type=Path,default=Path(__file__).resolve().parents[2])
    p.add_argument('--output',type=Path,required=True)
    args=p.parse_args()
    root=args.repo.resolve(); out=args.output.resolve()
    out.mkdir(parents=True,exist_ok=False)
    git=lambda *a:subprocess.check_output(['git',*a],cwd=root,text=True).strip()
    env={k:v for k,v in os.environ.items() if not k.startswith('IDR_')}
    status=dict(base=git('rev-parse','HEAD'),tree=git('write-tree'),state='running',gates=[])
    def save():
        (out/'status.json').write_text(json.dumps(status,indent=2,sort_keys=True)+'\n')
    save()
    for name in TARGETS:
        argv=['make','-j2',name]
        log=out/(name+'.log'); start=time.monotonic()
        print('START',name,flush=True)
        with log.open('w') as f:
            f.write('$ '+' '.join(argv)+'\n');f.flush()
            with subprocess.Popen(argv,cwd=root,env=env,stdout=f,stderr=subprocess.STDOUT,
                                  start_new_session=True) as proc:
                try:code=proc.wait(timeout=300)
                except subprocess.TimeoutExpired:
                    os.killpg(proc.pid,signal.SIGKILL);proc.wait();code=124
        content=log.read_bytes()
        status['gates'].append(dict(gate=name,passed=code==0,exit_code=code,
            seconds=round(time.monotonic()-start,3),log_sha256=hashlib.sha256(content).hexdigest(),
            skip_lines=[l for l in content.decode(errors='replace').splitlines() if l.startswith('SKIP:')]))
        save()
        print('PASS' if code==0 else 'FAIL',name,flush=True)
        if code: print(content[-2000:].decode(errors='replace'),flush=True)
    status['state']='passed' if all(g['passed'] for g in status['gates']) else 'failed'
    save()
    print('FINAL',status['state'],flush=True)
    return int(status['state']!='passed')


if __name__=='__main__':
    sys.exit(main())
