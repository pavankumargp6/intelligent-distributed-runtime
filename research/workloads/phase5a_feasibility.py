"""Pre-holdout correctness gate for symmetric native event-driven placement."""
import argparse
import hashlib
import json
import random
from pathlib import Path
import subprocess
from auto_concurrent_experiment import run_burst
from auto_placement_experiment import calibrate, invoke, write_jsonl
from runtime_smoke import checked

ROOT = Path(__file__).resolve().parents[2]
POLICIES = ('first-fit', 'sampled-least-occupied', 'compute-only',
            'static-eft', 'adaptive-eft')
CASES = (('vadd', 262145, 12), ('reduce', 524289, 12), ('matmul', 256, 12))
SEED = 14901


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument('--build', type=Path, default=ROOT/'build')
    ap.add_argument('--output', type=Path, required=True)
    ap.add_argument('--cpu-only-test', action='store_true')
    args = ap.parse_args()
    build = args.build.resolve()
    out = args.output.resolve()
    out.mkdir(parents=True, exist_ok=False)
    cpu, cuda = build/'idr-workload', build/'idr-workload-cuda'
    mode = 'cpu-only-fixture' if args.cpu_only_test else 'physical-native'
    status = dict(state='running', mode=mode, protocol='phase5a-feasibility-v1',
                  seed=SEED, completed=[], attempted=[], tasks=0)
    rows, events, records = [], [], []
    try:
        if args.cpu_only_test:
            cases = [('vadd', 1024, 1)]
            (out/'profile.txt').write_text('IDR_AUTO_PROFILE_V1\nvadd 1024 0 1 cpu 100 100 0\nvadd 1024 0 1 cuda 1 1 1\n')
        else:
            cases = CASES
            probe = json.loads(subprocess.check_output([str(cuda), '--probe', 'cuda', '0'],
                                                        text=True, timeout=30))
            checked(probe['mode']=='native' and probe['backend']=='cuda', 'native CUDA required')
            (out/'gpu-probe.json').write_text(json.dumps(probe, indent=2)+'\n')
            # Cold process launch, same executable contract as the one-shot
            # worker. Excludes coordinator/transport/WAL; not the final runtime
            # calibration mandated by the held-out protocol.
            calibrate(cpu, cuda, out, cases, seeds=range(15001, 15006))
        status['binary_sha256'] = {p.name:hashlib.sha256(p.read_bytes()).hexdigest()
                                    for p in ([cpu] if args.cpu_only_test else [cpu,cuda])}
        status['profile_sha256'] = hashlib.sha256((out/'profile.txt').read_bytes()).hexdigest()
        shapes = list(cases)*4 if not args.cpu_only_test else list(cases)*6
        random.Random(SEED).shuffle(shapes)
        jobs = [dict(kind=k,size=n,repeats=r,seed=SEED*100+i)
                for i,(k,n,r) in enumerate(shapes)]
        refs = {j['seed']:invoke(cpu,'cpu',(j['kind'],j['size'],1),j['seed'])['digest']
                for j in jobs}
        write_jsonl(out/'references.jsonl',[dict(**j,digest=refs[j['seed']]) for j in jobs])
        order = list(POLICIES)
        random.Random(SEED+10000).shuffle(order)
        (out/'manifest.json').write_text(json.dumps(dict(jobs=jobs,order=order,seed=SEED),indent=2)+'\n')
        for policy in order:
            status['attempted'].append(policy)
            print('RUN',mode,policy,len(jobs),flush=True)
            r,e,w = run_burst(build,out/'profile.txt',policy,SEED,jobs,refs,
                              args.cpu_only_test,out,event_dispatch=True)
            rows.extend(r); events.extend(e); records.extend(w)
            status['completed'].append(policy)
            status['tasks'] = len(rows)
            write_jsonl(out/'evaluation.jsonl',rows)
            write_jsonl(out/'events.jsonl',events)
            write_jsonl(out/'worker_records.jsonl',records)
            print('PASS',policy,len(r), 'CPU',sum(x['backend']=='cpu' for x in r),
                  'CUDA',sum(x['backend']=='cuda' for x in r),flush=True)
        if not args.cpu_only_test:
            checked({r['backend'] for r in rows}=={'cpu','cuda'},'both backends must execute')
        status['state']='passed'
    except Exception as exc:
        status.update(state='failed',error=str(exc))
        raise
    finally:
        (out/'status.json').write_text(json.dumps(status,indent=2,sort_keys=True)+'\n')
        print(json.dumps(status,sort_keys=True),flush=True)


if __name__=='__main__':
    main()
