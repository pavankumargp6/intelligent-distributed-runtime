"""Reproducible Phase 2 synthetic sweep. See phase2-protocol.md."""
import argparse
import csv
import io
import itertools
import json
import math
import os
from pathlib import Path
import platform
import shlex
import statistics
import subprocess
import time

import sweep

ROOT = sweep.ROOT
CONFIGS = sweep.CONFIGS
WORKLOADS = sweep.WORKLOADS
POLICIES = ('static_eft', 'adaptive', 'shrink', 'risk', 'confidence')
REGIMES = ('stationary', 'gpu_slowdown', 'alternating')
SEEDS = tuple(range(2001, 2031))
N = 10000
METRICS = (*sweep.METRICS, 'second_p95_us', 'mean_margin_us')
SOURCES = (*sweep.SOURCE_FILES, 'research/simulator/confidence.c',
           'research/simulator/confidence.py', 'research/simulator/phase2-protocol.md',
           'src/device_feedback.c', 'src/device_feedback.h', 'tests/device_feedback_test.c')
checked = sweep.checked


def build(out, cc):
    flags = shlex.split(cc) + ['-std=c11', '-O2', '-Wall', '-Wextra', '-Werror', '-Isrc']
    exe = out / 'idr-confidence'
    command = flags + ['research/simulator/confidence.c', 'src/device_cost.c',
                       'src/device_feedback.c', '-o', str(exe)]
    subprocess.run(command, cwd=ROOT, check=True)
    unit = out/'device-feedback-test'
    subprocess.run(flags + ['tests/device_feedback_test.c', 'src/device_feedback.c', '-o', str(unit)],
                   cwd=ROOT, check=True)
    subprocess.run([str(unit)], check=True)
    return exe, command


def run(exe, cfg, n, first, count, regime):
    return subprocess.check_output([str(exe), str(cfg), str(n), str(first), str(count), str(regime)], text=True)


def validate(raw, configs, n, seeds, regimes):
    data, hashes = {}, {}
    reader = csv.DictReader(io.StringIO(raw))
    required = {'mode','config','cpu_lanes','gpu_lanes','seed','workload','n','trace_hash','policy','regime',*METRICS}
    checked(reader.fieldnames is not None and len(reader.fieldnames)==len(required)
            and set(reader.fieldnames)==required, 'CSV schema')
    for row in reader:
        checked(None not in row and all(v is not None for v in row.values()), 'malformed row')
        cfg, seed, w, regime = (int(row[k]) for k in ('config','seed','workload','regime'))
        p = row['policy']
        key = cfg, regime, seed, w, p
        checked(key not in data and cfg in configs and seed in seeds and regime in regimes
                and 0 <= w < len(WORKLOADS) and p in POLICIES and int(row['n']) == n
                and row['mode']=='simulated', f'row key {key}')
        cpu, gpu = CONFIGS[cfg]
        checked((int(row['cpu_lanes']),int(row['gpu_lanes']))==(cpu,gpu), f'lanes {key}')
        h = row['trace_hash']
        checked(len(h)==16 and all(c in '0123456789abcdef' for c in h)
                and hashes.setdefault((seed,w), h)==h, f'trace pairing {key}')
        m = {k:float(row[k]) for k in METRICS}
        checked(all(math.isfinite(x) and x>=0 for x in m.values()), f'bounds {key}')
        checked(0<m['p50_us']<=m['p95_us']<=m['p99_us']<=m['span_us']
                and 0<m['second_p95_us']<=m['span_us']
                and 0<m['mean_latency_us']<=m['span_us'], f'latency {key}')
        checked(m['cpu_util']<=1 and m['gpu_util']<=1, f'utilization {key}')
        checked(m['cpu_tasks']+m['gpu_tasks']==n and m['underestimated_wait_count']<=n
                and all(m[k].is_integer() for k in ('cpu_tasks','gpu_tasks','underestimated_wait_count')),
                f'counts {key}')
        checked(m['maxwait_us']<=m['span_us'] and
                math.isclose(m['tasks_s'],n*1e6/m['span_us'],abs_tol=0.000001), f'throughput {key}')
        if p not in ('risk','confidence'):
            checked(m['mean_margin_us']==0, f'unexpected risk margin {key}')
        data[key]=m
    expected=set(itertools.product(configs,regimes,seeds,range(5),POLICIES))
    checked(set(data)==expected, f'incomplete matrix: {len(data)} of {len(expected)}')
    return data


def contrasts(data, cfg, regime, w, challenger, baseline, metric):
    a=[data[cfg,regime,s,w,challenger][metric] for s in SEEDS]
    b=[data[cfg,regime,s,w,baseline][metric] for s in SEEDS]
    d=[x-y for x,y in zip(a,b)]
    return {'absolute_us':sweep.ci(d), 'pct':sweep.ci([100*(x-y)/y for x,y in zip(a,b)]),
            'seed_improvements':sum(x<0 for x in d), 'seed_ties':sum(x==0 for x in d)}


def summarize(data):
    cells=[]
    for cfg, regime, w in itertools.product(range(4),range(3),range(5)):
        cell={'config':cfg,'cpu_lanes':CONFIGS[cfg][0],'gpu_lanes':CONFIGS[cfg][1],
              'regime':REGIMES[regime],'workload':w,'workload_name':WORKLOADS[w],'pairs':len(SEEDS),
              'policy_means':{p:{m:statistics.mean(data[cfg,regime,s,w,p][m] for s in SEEDS)
                                for m in METRICS} for p in POLICIES}, 'contrasts':{}}
        for challenger, base in (('confidence','static_eft'),('confidence','adaptive'),
                                  ('shrink','adaptive'),('risk','adaptive')):
            cell['contrasts'][f'{challenger}_minus_{base}']={
                metric:contrasts(data,cfg,regime,w,challenger,base,metric)
                for metric in ('p95_us','second_p95_us')}
        cells.append(cell)
    return cells


def smoke(exe, out, cc):
    subprocess.run([str(exe),'--self-test'],check=True)
    baseline=out/'idr-phase1b-reference'
    sweep.build(baseline,cc)
    for cfg in range(4):
        raw=run(exe,cfg,200,2001,2,0)
        checked(raw==run(exe,cfg,200,2001,2,0),'determinism')
        rows=validate(raw,(cfg,),200,(2001,2002),(0,))
        old=sweep.validate(sweep.run(baseline,cfg,200,2001,2),(cfg,),(200,),(2001,2002))
        for key,m in rows.items():
            c,r,s,w,p=key
            if p in ('static_eft','adaptive'):
                checked(all(m[k]==old[c,200,s,w,p][k] for k in sweep.METRICS),
                        f'Phase 1B baseline parity {key}')
        for r in (1,2):
            validate(run(exe,cfg,1200,2001,2,r),(cfg,),1200,(2001,2002),(r,))
    one=validate(run(exe,0,1,2001,1,0),(0,),1,(2001,),(0,))
    checked(all(m['maxwait_us']==0 and m['second_p95_us']==m['span_us'] for m in one.values()),'one job')
    try:
        validate(raw.rsplit('\n',2)[0]+'\n',(3,),200,(2001,2002),(0,))
    except ValueError:
        pass
    else:
        raise AssertionError('truncated table accepted')
    for args in (('4','1','1','1','0'),('0','0','1','1','0'),('0','100001','1','1','0'),
                 ('0','1','0','1','0'),('0','1','1','101','0'),('0','1','1','1','3')):
        checked(subprocess.run([str(exe),*args],capture_output=True).returncode==2,f'invalid args {args}')
    print('PASS: stationary baseline parity, deterministic traces, drift validation, missing rows and invalid input',flush=True)


def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--output',type=Path,default=ROOT/'build'/'phase2')
    parser.add_argument('--cc',default=os.environ.get('CC','cc'))
    parser.add_argument('--smoke',action='store_true')
    args=parser.parse_args()
    out=args.output.resolve()
    out.mkdir(parents=True,exist_ok=True)
    exe, command=build(out,args.cc)
    smoke(exe,out,args.cc)
    if args.smoke:
        return
    started=time.monotonic()
    parts=[]
    for cfg,regime in itertools.product(range(4),range(3)):
        block=run(exe,cfg,N,SEEDS[0],len(SEEDS),regime)
        parts.append(block if not parts else block.split('\n',1)[1])
        print(f'Completed config {cfg}, {REGIMES[regime]} ({len(parts)}/12)',flush=True)
    raw=''.join(parts)
    data=validate(raw,tuple(range(4)),N,SEEDS,tuple(range(3)))
    cells=summarize(data)
    raw_path=out/'raw.csv'
    raw_path.write_text(raw,encoding='utf-8')
    summary={'mode':'simulated','runs':len(data),'placements':len(data)*N,'n':N,
             'cells':cells,'raw_sha256':sweep.sha256(raw_path),
             'interval':'marginal paired Student-t, 29 df; exploratory, not multiplicity adjusted'}
    (out/'summary.json').write_text(json.dumps(summary,indent=2,allow_nan=False)+'\n')
    manifest={'mode':'simulated','base_commit':subprocess.check_output(
              ['git','rev-parse','HEAD'],cwd=ROOT,text=True).strip(),
              'source_sha256':{f:sweep.sha256(ROOT/f) for f in SOURCES},
              'raw_sha256':summary['raw_sha256'], 'build_command':command,
              'compiler':subprocess.check_output(shlex.split(args.cc)+['--version'],text=True).splitlines()[0],
              'python':platform.python_version(),'host':platform.system()+' '+platform.machine(),
              'configs':CONFIGS,'n':N,'seeds':SEEDS,'workloads':WORKLOADS,'policies':POLICIES,
              'regimes':REGIMES,'runs':len(data),'placements':summary['placements'],
              'wall_seconds':round(time.monotonic()-started,3)}
    (out/'manifest.json').write_text(json.dumps(manifest,indent=2)+'\n')
    print(f'PASS: {len(data):,} runs, {summary["placements"]:,} placements, raw SHA-256 {summary["raw_sha256"]}',flush=True)


if __name__=='__main__':
    main()
