"""Reproducible Phase 1B synthetic evaluation; run from repository root."""
import argparse
import csv
import hashlib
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

ROOT = Path(__file__).resolve().parents[2]
CONFIGS = ((1, 1), (4, 1), (1, 4), (2, 2))
WORKLOADS = ('CPU-favored', 'GPU-favored', 'Transfer-heavy', 'Mixed', 'Bursty mixed')
POLICIES = ('rr', 'random', 'least_count', 'gpu_first', 'static_eft', 'adaptive')
SIZES = (1000, 10000, 100000)
SEEDS = tuple(range(1001, 1031))
SOURCE_FILES = ('research/simulator/sweep.c', 'research/simulator/sweep.py',
                'research/simulator/phase1b-protocol.md', 'src/device_cost.c', 'src/device_cost.h')
METRICS = ('span_us', 'tasks_s', 'mean_latency_us', 'p50_us', 'p95_us', 'p99_us',
           'maxwait_us', 'cpu_util', 'gpu_util', 'cpu_tasks', 'gpu_tasks',
           'mean_abs_wait_error_us', 'underestimated_wait_count')

def sha256(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()

def checked(condition, message):
    if not condition:
        raise ValueError(message)

def build(exe, cc):
    command = shlex.split(cc) + ['-std=c11', '-O2', '-Wall', '-Wextra', '-Werror', '-Isrc',
                                  'research/simulator/sweep.c', 'src/device_cost.c', '-o', str(exe)]
    subprocess.run(command, cwd=ROOT, check=True)
    return command

def run(exe, config, n, first, count):
    return subprocess.check_output([str(exe), str(config), str(n), str(first), str(count)], text=True)

def validate(raw, configs, sizes, seeds):
    data, hashes = {}, {}
    for row in csv.DictReader(io.StringIO(raw)):
        cfg, n, seed, w = (int(row[key]) for key in ('config', 'n', 'seed', 'workload'))
        p = row['policy']
        key = cfg, n, seed, w, p
        checked(key not in data, f'duplicate {key}')
        checked(row['mode'] == 'simulated' and cfg in configs and n in sizes and
                seed in seeds and 0 <= w < len(WORKLOADS) and p in POLICIES, f'unexpected key {key}')
        cpu, gpu = CONFIGS[cfg]
        checked((int(row['cpu_lanes']), int(row['gpu_lanes'])) == (cpu, gpu), f'lanes {key}')
        h = row['trace_hash']
        checked(len(h) == 16 and all(c in '0123456789abcdef' for c in h), f'invalid trace hash {key}')
        checked(hashes.setdefault((n, seed, w), h) == h, f'unpaired trace {key}')
        m = {metric: float(row[metric]) for metric in METRICS}
        checked(all(math.isfinite(x) and x >= 0 for x in m.values()), f'metric bounds {key}')
        checked(0 < m['p50_us'] <= m['p95_us'] <= m['p99_us'] <= m['span_us'], f'percentiles {key}')
        checked(m['span_us'] > 0 and 0 < m['mean_latency_us'] <= m['span_us'], f'latency {key}')
        checked(0 <= m['cpu_util'] <= 1 and 0 <= m['gpu_util'] <= 1, f'utilization {key}')
        checked(m['cpu_tasks'] + m['gpu_tasks'] == n and
                all(m[k].is_integer() for k in ('cpu_tasks', 'gpu_tasks', 'underestimated_wait_count')) and
                0 <= m['underestimated_wait_count'] <= n, f'counts {key}')
        checked(m['maxwait_us'] <= m['span_us'] and
                math.isclose(m['tasks_s'], n*1e6/m['span_us'], abs_tol=0.000001), f'throughput {key}')
        if p == 'gpu_first':
            checked(m['cpu_tasks'] == 0, f'GPU first {key}')
        data[key] = m
    expected = set(itertools.product(configs, sizes, seeds, range(len(WORKLOADS)), POLICIES))
    checked(set(data) == expected, f'missing/unexpected cells: {len(expected)} expected, {len(data)} found')
    return data

def ci(values):
    # Fixed design, 30 seed-level replicates; no CI from correlated individual jobs.
    checked(len(values) == 30, 'interval requires exactly 30 paired observations')
    mean = statistics.mean(values)
    half = 2.045229642 * statistics.stdev(values) / math.sqrt(len(values))
    return {'mean': mean, 'low95': mean-half, 'high95': mean+half}

def summarize(data):
    cells = []
    for cfg, n, w in itertools.product(range(4), SIZES, range(5)):
        means = {}
        for p in POLICIES:
            means[p] = {m: statistics.mean(data[cfg,n,s,w,p][m] for s in SEEDS) for m in METRICS}
        base = [data[cfg,n,s,w,'static_eft']['p95_us'] for s in SEEDS]
        adaptive = [data[cfg,n,s,w,'adaptive']['p95_us'] for s in SEEDS]
        diff = [a-b for a,b in zip(adaptive,base)]
        percent = [100*(a-b)/b for a,b in zip(adaptive,base)]
        cells.append({'config':cfg,'cpu_lanes':CONFIGS[cfg][0],'gpu_lanes':CONFIGS[cfg][1],
                      'n':n,'workload':w,'workload_name':WORKLOADS[w],'pairs':len(SEEDS),
                      'adaptive_minus_static_p95_us':ci(diff),'adaptive_minus_static_p95_pct':ci(percent),
                      'seed_improvements':sum(d < 0 for d in diff),
                      'seed_ties':sum(d == 0 for d in diff),'policy_means':means})
    return cells

def smoke(exe):
    subprocess.run([str(exe), '--self-test'], check=True)
    one = run(exe, 0, 1, 1001, 1)
    data = validate(one, (0,), (1,), (1001,))
    checked(all(m['maxwait_us'] == 0 and m['p99_us'] == m['span_us'] for m in data.values()), 'one job')
    raw = run(exe, 3, 500, 1001, 2)
    checked(raw == run(exe, 3, 500, 1001, 2), 'determinism')
    validate(raw, (3,), (500,), (1001,1002))
    # A truncated table must fail rather than silently summarize missing cells.
    try:
        validate(raw.rsplit('\n', 2)[0]+'\n', (3,), (500,), (1001,1002))
    except ValueError:
        pass
    else:
        raise AssertionError('truncated CSV accepted')
    for args in [('4','1','1','1'),('0','0','1','1'),('0','100001','1','1'),('0','1','0','1'),
                 ('0','1','1','101'),('0','1x','1','1')]:
        result = subprocess.run([str(exe), *args], capture_output=True)
        checked(result.returncode == 2, f'accepted invalid input {args}')
    print('PASS: deterministic output, paired trace IDs, metric/count bounds, missing rows and CLI bounds', flush=True)

def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--output', type=Path, default=ROOT/'build'/'phase1b')
    parser.add_argument('--cc', default=os.environ.get('CC','cc'))
    parser.add_argument('--smoke', action='store_true', help='only run quick correctness checks')
    args = parser.parse_args()
    out = args.output.resolve()
    out.mkdir(parents=True, exist_ok=True)
    exe = out/'idr-sweep'
    command = build(exe, args.cc)
    smoke(exe)
    if args.smoke:
        return
    started = time.monotonic()
    # Append one header and all rows; never publish a partially validated sweep as raw.csv.
    parts = []
    for cfg, n in itertools.product(range(4), SIZES):
        block = run(exe, cfg, n, SEEDS[0], len(SEEDS))
        parts.append(block if not parts else block.split('\n', 1)[1])
        print(f'Completed config {cfg}, n={n:,} ({len(parts)}/12)', flush=True)
    raw = ''.join(parts)
    data = validate(raw, tuple(range(4)), SIZES, SEEDS)
    cells = summarize(data)
    raw_path = out/'raw.csv'
    raw_path.write_text(raw, encoding='utf-8')
    summary = {'mode':'simulated','runs':len(data),'placements':sum(k[1] for k in data),
               'cells':cells,'raw_sha256':sha256(raw_path),
               'interval':'marginal paired Student-t, 29 df; exploratory, not multiplicity adjusted'}
    (out/'summary.json').write_text(json.dumps(summary,indent=2,allow_nan=False)+'\n')
    manifest = {'mode':'simulated','base_commit':subprocess.check_output(
                    ['git','rev-parse','HEAD'],cwd=ROOT,text=True).strip(),
                'source_sha256':{f:sha256(ROOT/f) for f in SOURCE_FILES},
                'raw_sha256':summary['raw_sha256'], 'build_command':command,
                'compiler':subprocess.check_output(shlex.split(args.cc)+['--version'],text=True).splitlines()[0],
                'python':platform.python_version(),'host':platform.system()+' '+platform.machine(),
                'configs':CONFIGS,'sizes':SIZES,'seeds':SEEDS,'workloads':WORKLOADS,'policies':POLICIES,
                'runs':len(data),'placements':summary['placements'],'wall_seconds':round(time.monotonic()-started,3)}
    (out/'manifest.json').write_text(json.dumps(manifest,indent=2)+'\n')
    print(f'PASS: {len(data):,} rows, {summary["placements"]:,} placements, raw SHA-256 {summary["raw_sha256"]}',flush=True)

if __name__ == '__main__':
    main()
