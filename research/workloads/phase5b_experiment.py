"""Phase 5B: pre-registered event-driven placement cells, with auditable traces."""
import argparse
from collections import defaultdict
import hashlib
import json
import math
from pathlib import Path
import random
import statistics
import subprocess
import time

from auto_concurrent_experiment import run_burst
from auto_placement_experiment import invoke, write_jsonl
from phase5a_feasibility import CASES, POLICIES
from runtime_smoke import checked

ROOT = Path(__file__).resolve().parents[2]
POLICIES = (*POLICIES, 'forced-cpu', 'forced-cuda')
SEEDS = tuple(range(15101, 15121))
MASK = (1 << 64) - 1


def sha(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def dump(path, data):
    temporary = path.with_suffix('.tmp')
    temporary.write_text(json.dumps(data, indent=2, sort_keys=True)+'\n')
    temporary.replace(path)


def mix(x):
    x = ((x ^ (x >> 30)) * 0xbf58476d1ce4e5b9) & MASK
    x = ((x ^ (x >> 27)) * 0x94d049bb133111eb) & MASK
    return x ^ (x >> 31)


def rank(seed, task, worker, draw):
    domain = (0x9e3779b97f4a7c15, 0x243f6a8885a308d3)[draw]
    return mix(mix(seed ^ task) ^ mix(worker ^ domain))


def replay(path, policy, seed, rows):
    decisions, candidates, pulls = {}, defaultdict(list), {}
    for line in path.read_text().splitlines():
        r = json.loads(line)
        if r['event'] == 'auto_candidate':
            candidates[r['decision']].append(r)
        elif r['event'] == 'auto_decision':
            checked(r['decision'] not in decisions, 'duplicate decision')
            decisions[r['decision']] = r
        elif r['event'] == 'auto_pull':
            checked(r['pull'] not in pulls, 'duplicate pull')
            pulls[r['pull']] = r
    checked(decisions and pulls, 'missing trace')
    by_pull = defaultdict(list)
    for key, d in decisions.items():
        cs = candidates[key]
        checked(d['clock_ok'] and d['eligible'] == len(cs) <= d['scanned']
                and len({c['worker'] for c in cs}) == len(cs), 'invalid candidate trace')
        for c in cs:
            expected = (0 if policy in ('first-fit', 'sampled-least-occupied')
                        else c['compute_us'] if policy == 'compute-only'
                        else c['service_us'] + c['wait_us'])
            checked(c['score_us'] == expected, 'score replay mismatch')
            if policy == 'forced-cpu': checked(c['worker'] == 1, 'CPU control eligibility')
            if policy == 'forced-cuda': checked(c['worker'] == 2, 'CUDA control eligibility')
        winner = 0
        if cs:
            if policy == 'sampled-least-occupied':
                a, b = [min(cs,key=lambda c:(rank(seed,d['task'],c['worker'],i),c['worker']))
                        for i in range(2)]
                winner = (a if a['busy'] <= b['busy'] else b)['worker']
            else:
                winner = min(cs,key=lambda c:(c['score_us'],c['worker']))['worker']
        checked(winner == d['winner'], 'winner replay mismatch')
        by_pull[d['pull']].append(d)
    checked(set(candidates) <= set(decisions) and set(by_pull) <= set(pulls),'orphan trace')
    assigned = []
    for key,p in pulls.items():
        ds = by_pull[key]
        checked(len(ds) == p['scans'], 'missing scan')
        if p['selected']:
            checked(any(d['task']==p['selected'] and d['winner']==p['worker'] for d in ds),
                    'reservation differs from ranking')
            assigned.append((p['selected'],p['worker']))
    checked(sorted(assigned)==sorted((r['task_id'],r['worker']) for r in rows),
            'assignment/result mismatch')
    return dict(scans=len(decisions), pulls=len(pulls),
                pulls_empty=sum(p['queued']==0 for p in pulls.values()),
                pulls_no_assignment=sum(not p['selected'] for p in pulls.values()),
                scans_no_winner=sum(not d['winner'] for d in decisions.values()),
                scan_wall_ns=sum(d['elapsed_ns'] for d in decisions.values()),
                scan_cpu_ns=sum(d['cpu_ns'] for d in decisions.values()),
                median_scan_ns=statistics.median(d['elapsed_ns'] for d in decisions.values()))


def run_cell(build, profile, out, policy, seed, jobs, refs, offsets, fixture,
             serial=False, trace=True):
    out.mkdir(parents=True, exist_ok=False)
    metrics = {}
    dump(out/'status.json',dict(state='running',seed=seed,policy=policy,jobs=len(jobs)))
    try:
        rows, events, records = run_burst(build,profile,policy,seed,jobs,refs,fixture,out,
                        event_dispatch=True,arrival_offsets_ns=offsets,serial=serial,
                        decision_trace=trace,metrics=metrics)
        for name, data in [('evaluation',rows),('events',events),('worker_records',records)]:
            write_jsonl(out/(name+'.jsonl'),data)
        if policy.startswith('forced-'):
            checked(all(r['backend']==policy[7:] for r in rows),'forced backend mismatch')
        if trace:
            metrics.update(replay(out/'decisions.jsonl',policy,seed,rows))
        latency = sorted(r['finished_us']-r['submitted_us'] for r in rows)
        checked(all(v>=0 for v in latency),'invalid coordinator timing')
        span=max(r['finished_us'] for r in rows)-min(r['submitted_us'] for r in rows)
        metrics.update(tasks=len(rows),repeat_checks=len(records),
            mean_latency_us=statistics.mean(latency),median_latency_us=statistics.median(latency),
            p95_latency_us=latency[math.ceil(.95*len(latency))-1],max_latency_us=max(latency),
            span_us=span,cpu_tasks=sum(r['backend']=='cpu' for r in rows),
            cuda_tasks=sum(r['backend']=='cuda' for r in rows),
            mean_service_us=statistics.mean(r['service_us'] for r in rows),
            mean_queue_us=statistics.mean(r['queue_us'] for r in rows))
        dump(out/'status.json',dict(state='passed',**metrics))
        return rows, records, metrics
    except Exception as exc:
        dump(out/'status.json',dict(state='failed',error=str(exc),**metrics))
        raise


def refs_for(cpu, jobs):
    return {j['seed']:invoke(cpu,'cpu',(j['kind'],j['size'],1),j['seed'])['digest'] for j in jobs}


def calibration(build,out,cases,fixture):
    bootstrap=out/'bootstrap.txt'
    bootstrap.write_text('IDR_AUTO_PROFILE_V1\n'+''.join(
        f'{kind} {size} 0 {n} {b} 100 100 0\n' for kind,size,n in cases for b in ('cpu','cuda')))
    if fixture: return bootstrap, 100_000
    # Warmups and the five calibration seeds are separate serialized native jobs.
    jobs=[dict(kind=k,size=s,repeats=n,seed=seed*100+i,warmup=seed==15000)
          for seed in range(15000,15006) for i,(k,s,n) in enumerate(cases)]
    refs=refs_for(build/'idr-workload',jobs)
    write_jsonl(out/'calibration_references.jsonl',[dict(**j,digest=refs[j['seed']]) for j in jobs])
    profile=['IDR_AUTO_PROFILE_V1']; fastest=defaultdict(list)
    for b in ('cpu','cuda'):
        rows, records, _=run_cell(build,bootstrap,out/('calibration-'+b),'forced-'+b,15000,
                                 jobs,refs,None,False,serial=True)
        for k,s,n in cases:
            group=[]
            for r in rows:
                if r['warmup'] or (r['kind'],r['size'],r['repeats'])!=(k,s,n): continue
                rec=[w for w in records if w['seed']==r['seed']]
                compute=sum(w['compute_ns'] for w in rec)
                transfer=sum(w['h2d_ns']+w['d2h_ns'] for w in rec)
                residual=r['service_us']*1000-compute-transfer
                checked(residual>=0,'invalid calibration residual')
                group.append((residual,compute,transfer))
            checked(len(group)==5,'missing calibration cells')
            values=[round(statistics.median(g[i] for g in group)/1000) for i in range(3)]
            checked(sum(values)>0,'zero prior')
            profile.append(f'{k} {s} 0 {n} {b} '+' '.join(map(str,values)))
            fastest[(k,s,n)].append(sum(values))
    path=out/'profile.txt'
    path.write_text('\n'.join(profile)+'\n')
    return path,round(statistics.mean(min(v) for v in fastest.values())*500)


def main():
    ap=argparse.ArgumentParser(description=__doc__)
    ap.add_argument('--build',type=Path,default=ROOT/'build')
    ap.add_argument('--output',type=Path,required=True)
    ap.add_argument('--mode',choices=('fixture','pilot','holdout'),required=True)
    ap.add_argument('--max-cells',type=int,default=280,help='stop at a frozen manifest prefix, without claiming full completion')
    a=ap.parse_args()
    checked(1<=a.max_cells<=280,'cell limit')
    build=a.build.resolve(); out=a.output.resolve(); out.mkdir(parents=True,exist_ok=False)
    fixture=a.mode=='fixture'
    cases=(('vadd',1024,1),) if fixture else CASES
    status=dict(state='running',mode=a.mode,completed=[],attempted=[],planned=[])
    dump(out/'status.json',status)
    try:
        if not fixture:
            probe=json.loads(subprocess.check_output([str(build/'idr-workload-cuda'),'--probe','cuda','0'],text=True,timeout=30))
            checked(probe['backend']=='cuda' and probe['mode']=='native','native GPU required')
            dump(out/'gpu-probe.json',probe)
            (out/'hardware.txt').write_text(subprocess.check_output(['nvidia-smi','-q'],text=True,timeout=30))
        profile, spacing=calibration(build,out,cases,fixture)
        # All cells are frozen before running any evaluation. Pilot seeds never enter holdout.
        manifest=[]; policies=tuple(p for p in POLICIES if not (fixture and p=='forced-cuda'))
        for seed in SEEDS if a.mode=='holdout' else (14902,):
            shapes=list(cases)*(20 if a.mode=='holdout' else 2 if not fixture else 6)
            random.Random(seed).shuffle(shapes)
            jobs=[dict(kind=k,size=s,repeats=n,seed=seed*100+i) for i,(k,s,n) in enumerate(shapes)]
            for regime in ('burst','paced'):
                order=list(policies); random.Random(seed*2+int(regime=='paced')).shuffle(order)
                offsets=[i*spacing if regime=='paced' else 0 for i in range(len(jobs))]
                manifest.extend(dict(seed=seed,regime=regime,policy=p,jobs=jobs,offsets_ns=offsets)
                                for p in order)
        dump(out/'manifest.json',manifest)
        status.update(planned=[f"{c['seed']}-{c['regime']}-{c['policy']}" for c in manifest],
                      profile_sha256=sha(profile),manifest_sha256=sha(out/'manifest.json'),
                      binary_sha256={n:sha(build/n) for n in ('runtime_server','worker_agent','idr-workload','idr-workload-cuda') if (build/n).is_file()},
                      verifier_sha256=sha(Path(__file__)),runner_sha256=sha(Path(__file__).with_name('auto_concurrent_experiment.py')),
                      spacing_ns=spacing)
        dump(out/'status.json',status)
        reference_cache={}
        for cell,name in zip(manifest[:a.max_cells],status['planned']):
            seed=cell['seed']; jobs=cell['jobs']
            if seed not in reference_cache:
                reference_cache[seed]=refs_for(build/'idr-workload',jobs)
                write_jsonl(out/f'references-{seed}.jsonl',[dict(**j,digest=reference_cache[seed][j['seed']]) for j in jobs])
            status['attempted'].append(name); dump(out/'status.json',status)
            print('RUN',name,flush=True)
            _,_,m=run_cell(build,profile,out/name,cell['policy'],seed,jobs,reference_cache[seed],
                         cell['offsets_ns'],fixture)
            status['completed'].append(name); dump(out/'status.json',status)
            print('PASS',name,json.dumps(m,sort_keys=True),flush=True)
        if a.mode=='pilot' and len(status['completed'])==len(manifest):
            # Fixed pre-holdout perturbation check; never used to select policies.
            for cell in manifest:
                if cell['regime']=='burst' and cell['policy'] in ('first-fit','static-eft'):
                    name=f"{cell['seed']}-{cell['regime']}-{cell['policy']}-trace-off"
                    _,_,m=run_cell(build,profile,out/name,cell['policy'],cell['seed'],cell['jobs'],
                                  reference_cache[cell['seed']],cell['offsets_ns'],False,trace=False)
                    print('PASS',name,json.dumps(m,sort_keys=True),flush=True)
        status['state']='passed' if len(status['completed'])==len(manifest) else 'incomplete'
    except Exception as exc:
        status.update(state='failed',error=str(exc))
        raise
    finally:
        dump(out/'status.json',status)
        print('STATUS',status['state'],len(status['completed']),'/',len(status['planned']),flush=True)


if __name__=='__main__':
    main()
