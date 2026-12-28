"""Fresh Phase 4C trace replay on the budgeted one-shot event path.

Separate configuration and artifact; not a rerun of the polling protocol,
not an ablation or a placement-quality experiment.
"""
import argparse
import hashlib
import json
from pathlib import Path
import random
import subprocess

from auto_concurrent_experiment import ROOT, CASES, POLICIES, TRACE_SEEDS, trace, run_burst
from auto_placement_experiment import calibrate, invoke, write_jsonl
from runtime_smoke import checked

def main():
    ap=argparse.ArgumentParser(description=__doc__)
    ap.add_argument('--build',type=Path,default=ROOT/'build')
    ap.add_argument('--output',type=Path,required=True)

    args=ap.parse_args()
    out=args.output.resolve(); out.mkdir(parents=True,exist_ok=False)
    build=args.build.resolve(); cpu=build/'idr-workload'; cuda=build/'idr-workload-cuda'
    probe=json.loads(subprocess.check_output([str(cuda),'--probe','cuda','0'],text=True,timeout=30))
    checked(probe['mode']=='native' and probe['backend']=='cuda','physical CUDA required')
    (out/'gpu-probe.json').write_text(json.dumps(probe,indent=2)+'\n')
    calibrate(cpu,cuda,out,CASES)
    seeds=TRACE_SEEDS; policies=POLICIES
    all_rows=[]; all_events=[]; all_records=[]; all_refs=[]; order=[]
    try:
        for seed in seeds:
            jobs=trace(seed)
            refs={j['seed']:invoke(cpu,'cpu',(j['kind'],j['size'],1),j['seed'])['digest'] for j in jobs}
            all_refs.extend(dict(trace_seed=seed,**j,digest=refs[j['seed']]) for j in jobs)
            write_jsonl(out/'references.jsonl',all_refs)
            run_order=list(policies); random.Random(seed+10000).shuffle(run_order)
            for policy in run_order:
                print('RUN burst',seed,policy,len(jobs),flush=True)
                rows,events,records=run_burst(build,out/'profile.txt',policy,seed,jobs,refs,False,out,event_dispatch=True)
                all_rows.extend(rows); all_events.extend(events); all_records.extend(records)
                order.append(dict(trace_seed=seed,policy=policy))
                write_jsonl(out/'evaluation.jsonl',all_rows)
                write_jsonl(out/'events.jsonl',all_events)
                write_jsonl(out/'worker_records.jsonl',all_records)
                write_jsonl(out/'run_order.jsonl',order)
                print('PASS burst',seed,policy,len(rows),flush=True)
        status=dict(state='passed',mode='physical_native',
                    protocol='event-one-shot-6c',
                    tasks=len(all_rows),bursts=len(order),records=len(all_records),
                    binary_sha256={b:hashlib.sha256(p.read_bytes()).hexdigest() for b,p in
                                   [('cpu',cpu),('cuda',cuda)] if p.is_file()})
    except Exception as exc:
        status=dict(state='failed',tasks=len(all_rows),bursts=len(order),error=str(exc))
        raise
    finally:
        (out/'status.json').write_text(json.dumps(status,indent=2,sort_keys=True)+'\n')
    print(json.dumps(status,sort_keys=True),flush=True)

if __name__=='__main__':
    main()
