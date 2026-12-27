"""Audit one physical holdout archive and compute pre-specified trace-level pairs.

The default analysis requires the entire frozen 280-cell matrix. An explicit
descriptive mode retains incomplete pairs/failures without statistical claims.
Never pool archives, pilot cells or individual task observations.
"""
import argparse
import csv
import json
import math
from pathlib import Path
import random
import re
import statistics as stats
import tempfile
import zipfile

from phase5b_experiment import CASES, POLICIES, SEEDS, sha
from phase5b_verify import read_rows, verify
from runtime_smoke import checked

REGIMES = ('burst', 'paced')
BASELINE = 'first-fit'
PRIMARY = 'static-eft'
DRAWS = 20_000
METRICS = (
    'mean_latency_us', 'median_latency_us', 'p95_latency_us',
    'max_latency_us', 'span_us', 'throughput_tasks_s',
    'mean_service_us', 'mean_queue_us', 'startup_inclusive_us',
    'cpu_tasks', 'cuda_tasks', 'mean_admission_lag_us',
    'mean_submit_overhead_us', 'median_scan_ns', 'scan_wall_ns',
    'scan_cpu_ns', 'coordinator_cpu_ticks', 'clock_ticks_per_second',
    'scans', 'pulls', 'pulls_empty', 'pulls_no_assignment', 'scans_no_winner',
)


def expected_manifest(spacing):
    checked(type(spacing) is int and spacing > 0, 'invalid frozen pacing')
    result = []
    for seed in SEEDS:
        shapes = list(CASES) * 20
        random.Random(seed).shuffle(shapes)
        jobs = [dict(kind=k, size=s, repeats=n, seed=seed*100+i)
                for i, (k, s, n) in enumerate(shapes)]
        for regime in REGIMES:
            order = list(POLICIES)
            random.Random(seed*2+int(regime == 'paced')).shuffle(order)
            offsets = [i*spacing if regime == 'paced' else 0 for i in range(60)]
            result.extend(dict(seed=seed, regime=regime, policy=p,
                               jobs=jobs, offsets_ns=offsets) for p in order)
    return result


def cell_name(cell):
    return f"{cell['seed']}-{cell['regime']}-{cell['policy']}"


def validate_design(study):
    status = json.loads((study/'status.json').read_text())
    checked(status['mode']=='holdout', 'not a held-out study')
    checked(status['state'] in ('passed', 'incomplete', 'failed', 'running'),
            'unknown run state')
    manifest = json.loads((study/'manifest.json').read_text())
    checked(manifest == expected_manifest(status['spacing_ns']),
            'frozen 20-seed grid, workloads, policy order or arrivals differ')
    names = [cell_name(c) for c in manifest]
    checked(status['planned']==names and
            status['attempted']==names[:len(status['attempted'])] and
            status['completed']==status['attempted'][:len(status['completed'])],
            'lost, duplicate or reordered cells')
    checked(status['state']!='passed' or status['completed']==names,
            'passed run missing cells')
    checked(status['state']!='incomplete' or
            len(status['completed'])==len(status['attempted'])<len(names),
            'inconsistent incomplete run')
    for name, expected in (
        ('verifier_sha256', Path(__file__).with_name('phase5b_experiment.py')),
        ('runner_sha256', Path(__file__).with_name('auto_concurrent_experiment.py')),
    ):
        checked(status[name]==sha(expected), f'{name}: unrecognized frozen runner')
    binaries = status['binary_sha256']
    checked(set(binaries)=={'runtime_server','worker_agent','idr-workload',
                            'idr-workload-cuda'} and
            all(re.fullmatch(r'[0-9a-f]{64}',v) for v in binaries.values()),
            'missing binary fingerprints')
    gpu = json.loads((study/'gpu-probe.json').read_text())
    checked(gpu['backend']=='cuda' and gpu['mode']=='native' and
            gpu['name']=='Tesla T4', 'expected physical T4 profile')
    checked((study/'hardware.txt').is_file(), 'missing hardware snapshot')
    return status, manifest, gpu


def metric_row(folder, cell):
    """Recompute outcome metrics from native rows; cross-check archived summaries."""
    st = json.loads((folder/'status.json').read_text())
    rows = read_rows(folder/'evaluation.jsonl')
    admissions = read_rows(folder/'admissions.jsonl')
    checked(len(rows)==60 and len(admissions)==60 and st['repeat_checks']==720,
            'unexpected held-out cell size')
    checked(all(r['policy']==cell['policy'] and r['trace_seed']==cell['seed'] and
                r['backend'] in ('cpu','cuda') and r['worker']==(1 if r['backend']=='cpu' else 2)
                for r in rows), 'row identity/backend mismatch')
    by_id = {r['task_id']:r for r in rows}
    checked([by_id[a['task_id']]['seed'] for a in admissions] ==
            [j['seed'] for j in cell['jobs']], 'arrival/input order mismatch')
    checked([a['scheduled_ns']-st['origin_ns'] for a in admissions]==cell['offsets_ns'],
            'actual scheduled offsets differ from manifest')
    checked(st['startup_ns'] <= st['origin_ns'] <= st['completion_seen_ns'] and
            all(st['origin_ns']<=a['submit_start_ns']<=a['submit_ack_ns']<=st['completion_seen_ns']
                for a in admissions), 'invalid run timing')
    latency=sorted(r['finished_us']-r['submitted_us'] for r in rows)
    # Absolute stamps and duration components are independently quantized to us.
    checked(all(r['service_us']>=0 and r['queue_us']>=0 and
                abs(r['finished_us']-r['submitted_us']-r['service_us']-r['queue_us'])<=1
                for r in rows), 'inconsistent latency/service/queue timing')
    span=max(r['finished_us'] for r in rows)-min(r['submitted_us'] for r in rows)
    checked(span>0,'nonpositive span')
    found=dict(mean_latency_us=stats.mean(latency), median_latency_us=stats.median(latency),
               p95_latency_us=latency[math.ceil(.95*len(latency))-1],max_latency_us=max(latency),
               span_us=span, cpu_tasks=sum(r['backend']=='cpu' for r in rows),
               cuda_tasks=sum(r['backend']=='cuda' for r in rows),
               mean_service_us=stats.mean(r['service_us'] for r in rows),
               mean_queue_us=stats.mean(r['queue_us'] for r in rows))
    checked(all(math.isclose(st[k],v,rel_tol=1e-12,abs_tol=1e-8)
                for k,v in found.items()), 'archived outcome metric mismatch')
    found.update(throughput_tasks_s=60e6/span,
                 startup_inclusive_us=(st['completion_seen_ns']-st['startup_ns'])/1000,
                 mean_admission_lag_us=stats.mean(a['submit_start_ns']-a['scheduled_ns']
                                                 for a in admissions)/1000,
                 mean_submit_overhead_us=stats.mean(a['submit_ack_ns']-a['submit_start_ns']
                                                    for a in admissions)/1000)
    for key in METRICS:
        if key not in found:
            found[key]=st[key]
        checked(math.isfinite(found[key]) and found[key]>=0, f'invalid {key}')
    checked(found['clock_ticks_per_second']>0,'invalid CPU tick frequency')
    return dict(seed=cell['seed'],regime=cell['regime'],policy=cell['policy'],
                state='passed',**found)


def percentile(values, q):
    """Linear interpolation on sorted observations: index q*(n-1)."""
    checked(bool(values) and 0<=q<=1, 'bad percentile input')
    ordered=sorted(values)
    position=q*(len(ordered)-1)
    lo=int(position)
    hi=min(lo+1,len(ordered)-1)
    return ordered[lo]+(ordered[hi]-ordered[lo])*(position-lo)


def bootstrap_mean(differences, *, seed, draws=DRAWS):
    """Resample entire paired trace differences, not individual tasks."""
    checked(len(differences)>=2 and draws>0 and all(map(math.isfinite,differences)),
            'bootstrap requires finite independent trace differences')
    rng=random.Random(seed)
    n=len(differences)
    samples=[stats.mean(rng.choices(differences,k=n)) for _ in range(draws)]
    return [percentile(samples,.025),percentile(samples,.975)]


def comparisons(cells, complete):
    passed={(r['seed'],r['regime'],r['policy']):r for r in cells
            if r['state']=='passed'}
    pairs=[]
    primary={}
    for regime in REGIMES:
        for seed in SEEDS:
            ref=passed.get((seed,regime,BASELINE))
            for policy in POLICIES:
                if policy==BASELINE: continue
                candidate=passed.get((seed,regime,policy))
                if not ref or not candidate: continue
                pairs.append(dict(seed=seed,regime=regime,policy=policy,
                                  baseline=BASELINE,
                                  **{f'delta_{k}':candidate[k]-ref[k] for k in METRICS}))
        diffs=[p['delta_mean_latency_us'] for p in pairs
               if p['regime']==regime and p['policy']==PRIMARY]
        result=dict(n=len(diffs),expected=len(SEEDS),
                    negative=sum(x<0 for x in diffs),zero=sum(x==0 for x in diffs),
                    positive=sum(x>0 for x in diffs),
                    mean_delta_us=stats.mean(diffs) if diffs else None,
                    median_delta_us=stats.median(diffs) if diffs else None,
                    range_delta_us=[min(diffs),max(diffs)] if diffs else None,
                    interval_95_us=None)
        if complete:
            checked(len(diffs)==len(SEEDS),'missing primary pairs')
            rng_seed=5001+REGIMES.index(regime)
            result.update(interval_95_us=bootstrap_mean(diffs,seed=rng_seed),
                          bootstrap_seed=rng_seed,bootstrap_draws=DRAWS)
        primary[regime]=result
    return pairs,primary


def extract_archive(archive, root):
    with zipfile.ZipFile(archive) as z:
        names=z.namelist()
        checked(len(names)==len(set(names)), 'duplicate ZIP entries')
        checked(z.testzip() is None,'ZIP CRC mismatch')
        for name in names:
            checked((root/name).resolve().is_relative_to(root),'unsafe archive path')
        z.extractall(root)


def analyze(archive, output, allow_incomplete=False):
    with tempfile.TemporaryDirectory(prefix='idr5c-') as directory:
        root=Path(directory)
        extract_archive(archive,root)
        study=root/'holdout'
        status,manifest,gpu=validate_design(study)
        complete=status['state']=='passed' and status['completed']==status['planned']
        checked(complete or allow_incomplete,
                'incomplete holdout: no confirmatory analysis; use --allow-incomplete for audit only')
        # Independent replay and reference checks precede computation.
        audit=verify(root)['holdout']
        cells=[]
        for cell in manifest:
            name=cell_name(cell)
            if name in status['completed']:
                row=metric_row(study/name,cell)
            else:
                row=dict(seed=cell['seed'],regime=cell['regime'],policy=cell['policy'],
                         state='attempted_not_passed' if name in status['attempted'] else 'unattempted')
            cells.append(row)
        pairs,primary=comparisons(cells,complete)
        summary=dict(state='complete' if complete else 'descriptive_only',
                     archive_sha256=sha(archive),gpu=gpu,
                     profile_sha256=status['profile_sha256'],
                     manifest_sha256=status['manifest_sha256'],
                     binary_sha256=status['binary_sha256'],
                     verifier_sha256=status['verifier_sha256'],runner_sha256=status['runner_sha256'],
                     audit=audit,primary_contrast='static-eft minus first-fit',
                     primary_outcome='per-trace mean coordinator arrival-to-terminal latency (us)',
                     interval_method='paired percentile bootstrap, independently by regime; nominal, not multiplicity-adjusted',
                     primary=primary,
                     limitations=['Single T4 host, one-shot execution, shared workload and eligibility.',
                                  'Regime results are conditional on the frozen workload/configuration.',
                                  'Tail outcomes and other policy contrasts are descriptive/exploratory.',
                                  'Startup-inclusive observer time includes completion detection lag.',
                                  'Replay checks logged eligible sets, not excluded-worker eligibility.'])
        output.mkdir(parents=True,exist_ok=False)
        def write_csv(name,fields,rows):
            with (output/name).open('w',newline='') as f:
                w=csv.DictWriter(f,fieldnames=fields)
                w.writeheader(); w.writerows(rows)
        write_csv('cells.csv',['seed','regime','policy','state',*METRICS],cells)
        write_csv('pairs.csv',['seed','regime','policy','baseline',
                              *(f'delta_{k}' for k in METRICS)],pairs)
        (output/'analysis.json').write_text(json.dumps(summary,indent=2,sort_keys=True)+'\n')
        return summary


def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('archive',type=Path)
    p.add_argument('--output',required=True,type=Path)
    p.add_argument('--allow-incomplete',action='store_true',
                   help='audit prefix/failure only; suppress every interval')
    a=p.parse_args()
    print(json.dumps(analyze(a.archive,a.output,a.allow_incomplete),indent=2,sort_keys=True))


if __name__=='__main__':
    main()
