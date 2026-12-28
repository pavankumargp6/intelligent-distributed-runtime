"""Phase 6C release audit with unchanged strict legacy replay and new controls."""
import argparse
import json
import os
from pathlib import Path
import re
import shutil
import signal
import subprocess
import sys
import time

from phase6a_audit import NATIVE_GATES, sha

ROOT=Path(__file__).resolve().parents[2]


def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('--output',type=Path,required=True)
    p.add_argument('--native',action='store_true')
    p.add_argument('--jobs',type=int,default=2)
    args=p.parse_args()
    out=args.output.resolve(); out.mkdir(parents=True,exist_ok=False)
    env={k:v for k,v in os.environ.items() if not k.startswith('IDR_')}
    git=lambda *argv:subprocess.check_output(['git',*argv],cwd=ROOT,text=True).strip()
    status=dict(phase='6C',mode='native-cuda' if args.native else 'cpu-only',
                base=git('rev-parse','HEAD'),tree=git('write-tree'),gates=[],state='running')
    def save():
        (out/'status.json').write_text(json.dumps(status,indent=2,sort_keys=True)+'\n')
    def gate(name,argv,marker=None,timeout=900,role='acceptance'):
        log=out/(name+'.log')
        start=time.monotonic()
        print('START',name,flush=True)
        with log.open('w') as f:
            f.write('$ '+' '.join(map(str,argv))+'\n'); f.flush()
            try:
                with subprocess.Popen(list(map(str,argv)),cwd=ROOT,env=env,stdout=f,
                    stderr=subprocess.STDOUT,start_new_session=True) as proc:
                    try: code=proc.wait(timeout=timeout)
                    except subprocess.TimeoutExpired:
                        os.killpg(proc.pid,signal.SIGKILL); proc.wait(); code=124
            except OSError as exc:
                f.write(str(exc)+'\n'); code=127
        content=log.read_text(errors='replace')
        warnings=len(re.findall(r'warning:',content,re.I))
        ok=code==0 and (marker is None or marker in content) and (name!='build' or warnings==0)
        status['gates'].append(dict(gate=name,role=role,passed=ok,exit_code=code,
            seconds=round(time.monotonic()-start,3),warnings=warnings,log_sha256=sha(log),
            skip_lines=[l for l in content.splitlines() if l.startswith('SKIP:')]))
        save()
        print('PASS' if ok else 'FAIL',name,'seconds',round(time.monotonic()-start,2),flush=True)
        if not ok: print(content[-2000:],flush=True)
        return ok
    py=sys.executable
    mk=['make',f'-j{args.jobs}']
    cuda=['CUDA_ARCH=-arch=native']
    try:
        if args.native:
            if not gate('gpu-info',['nvidia-smi','--query-gpu=name,driver_version,memory.total','--format=csv']): raise RuntimeError('GPU unavailable')
            if not gate('nvcc',['nvcc','--version']): raise RuntimeError('CUDA toolkit unavailable')
        gate('compiler',['cc','--version'])
        if not gate('clean',['make','clean']): raise RuntimeError('clean failed')
        if not gate('build',mk+['all','workloads']+(['workloads-cuda']+cuda if args.native else []),timeout=300): raise RuntimeError('build failed')
        # Put the newly introduced native gate first to retain evidence even
        # if a hosted session interrupts the later, longer historical replay.
        if args.native:
            gate('native-concurrency',[py,'research/workloads/phase6b_concurrency.py','--output',out/'native-concurrency'],
                 marker='PASS: all 3 controlled event-path cases',timeout=180)
        gate('controlled-auto-cpu',[py,'research/workloads/phase6c_auto_control.py','--cpu-control','--output',out/'controlled-auto-cpu'],
             marker='PASS: all 8 controlled auto-placement cases',timeout=180)
        if args.native:
            gate('controlled-auto-native',[py,'research/workloads/phase6c_auto_control.py','--output',out/'controlled-auto-native'],
                 marker='PASS: all 24 controlled auto-placement cases',timeout=360)
            gate('event-replay',[py,'research/workloads/phase6c_event_replay.py','--output',out/'event-replay'],timeout=300)
            if (out/'event-replay'/'status.json').exists():
                gate('event-strict',[py,'research/workloads/verify_concurrent_evidence.py',out/'event-replay'],role='event-strict')
                gate('event-diagnostic',[py,'research/workloads/verify_concurrent_evidence.py',out/'event-replay','--diagnose-overlap'],
                     role='event-diagnostic')
        gate('regression',['make','test'],marker='All tests passed.',timeout=1200)
        gate('metrics-isolation',['make','test-metrics-isolation'],marker='PASS: four concurrent isolated metrics fixtures')
        gate('analysis-unit',['make','test-phase5c'],marker='OK')
        archive=ROOT/'research/results/phase5c/idr-phase5b-full-evidence.zip'
        for label in ('phase5c','phase6a','phase6b'):
            gate('checksums-'+label,['bash','-c','cd research/results/'+label+' && sha256sum -c SHA256SUMS'])
        gate('raw-replay',[py,'research/workloads/phase5b_verify.py',archive],timeout=300)
        gate('phase6b-evidence',[py,'research/workloads/verify_phase6b_evidence.py',ROOT/'research/results/phase6b'],
             marker='PASS: retained evidence replay')
        gate('aggregate-replay',[py,'research/workloads/verify_phase5c_summary.py',archive.parent],marker='PASS: complete compact matrix')
        if args.native:
            # Retain the unchanged historical strict criterion as an
            # observational gate; a failure is never counted as a pass.
            for name in NATIVE_GATES:
                role='historical-strict' if name=='test-auto-adaptive-native' else 'acceptance'
                gate(name,mk+[name]+cuda,timeout=900,role=role)
                if role=='historical-strict':
                    adaptive=ROOT/'build/phase4c-native'
                    if adaptive.is_dir():
                        z=Path(shutil.make_archive(str(out/'phase4c-replay'),'zip',adaptive.parent,adaptive.name))
                        status['historical_archive_sha256']=sha(z)
                        gate('historical-diagnostic',[py,'research/workloads/verify_concurrent_evidence.py',adaptive,'--diagnose-overlap'],
                             role='historical-diagnostic')
            for kind,size in [('vadd',257),('reduce',65537),('matmul',33)]:
                gate('memcheck-'+kind,['compute-sanitizer','--tool','memcheck','--error-exitcode','99',
                     ROOT/'build/idr-workload-cuda','cuda',kind,size,3001,0,1,0],
                     marker='ERROR SUMMARY: 0 errors',timeout=120)
        # Run both sanitizer modes, preserving their logs and hosted limitations.
        gate('asan',['bash','scripts/run_sanitizers.sh','asan'],timeout=360)
        gate('ubsan',['bash','scripts/run_sanitizers.sh','ubsan'],timeout=360)
        status['acceptance_passed']=all(g['passed'] for g in status['gates'] if g['role']=='acceptance')
        status['strict_observations_passed']=all(g['passed'] for g in status['gates'] if g['role']!='acceptance')
        status['state']='passed' if all(g['passed'] for g in status['gates']) else 'failed'
    except Exception as exc:
        status.update(state='failed',error=str(exc),acceptance_passed=False)
    finally:
        save()
        print('FINAL',status['state'],'acceptance',status.get('acceptance_passed'),flush=True)
    return 0 if status['state']=='passed' else 1


if __name__=='__main__':
    sys.exit(main())
