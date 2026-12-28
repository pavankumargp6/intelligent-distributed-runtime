"""Verify retained Phase 6B audit logs, strict replay and corrected controls.

A successful evidence verification is NOT a passing historical release gate.
"""
import argparse
import hashlib
import json
from io import BytesIO
from pathlib import Path
import subprocess
import tempfile
import zipfile

from phase6a_audit import NATIVE_GATES
from phase6b_concurrency import SEEDS
from verify_concurrent_evidence import require, verify

BASE = '971e83905bfb6b8202fea2fc441cff9316263ced'
INITIAL = 'f6ac237f760e4c5c64f94823536ce5a3b9c5fa25'
CORRECTED = '0ed27f7ab22aa5fc484add936a49f527ec9a13ee'
ROOT = Path(__file__).resolve().parents[2]


def sha(data):
    return hashlib.sha256(data).hexdigest()


def read(z, name):
    return json.loads(z.read(name))


def audit(directory, cpu):
    initial = directory / 'idr-phase6b-colab-audit.zip'
    corrected = directory / 'idr-phase6b-corrected-control.zip'
    with zipfile.ZipFile(initial) as z, zipfile.ZipFile(corrected) as c:
        require(z.testzip() is None and c.testzip() is None, 'archive CRC')
        status = read(z, 'status.json')
        require(status['base'] == BASE and status['tree'] == INITIAL and
                status['mode'] == 'native-cuda' and status['state'] == 'failed',
                'initial source/state')
        names = ['gpu-info', 'nvcc', 'compiler', 'clean', 'build',
                 'native-concurrency', 'regression', 'metrics-isolation',
                 'analysis-unit', 'raw-replay', 'aggregate-replay',
                 *NATIVE_GATES, 'historical-diagnostic', 'memcheck-vadd',
                 'memcheck-reduce', 'memcheck-matmul']
        gates = {g['gate']: g for g in status['gates']}
        require(len(gates) == len(status['gates']) == len(names) and
                set(gates) == set(names), 'gate coverage')
        for name, g in gates.items():
            log = z.read(name + '.log')
            require(sha(log) == g['log_sha256'], 'log hash: ' + name)
            require(g['passed'] == (g['exit_code'] == 0), 'status: ' + name)
            role = {'test-auto-adaptive-native': 'historical-strict',
                    'historical-diagnostic': 'historical-diagnostic'}.get(name, 'acceptance')
            require(g['role'] == role, 'gate role: ' + name)
        failed = sorted(n for n, g in gates.items() if not g['passed'])
        require(failed == ['historical-diagnostic', 'native-concurrency',
                           'test-auto-adaptive-native'] and not status['acceptance_passed'],
                'initial failure retention')
        require(gates['build']['warnings'] == 0 and
                b'All tests passed.' in z.read('regression.log') and
                b'PASS: four concurrent isolated metrics fixtures' in z.read('metrics-isolation.log'),
                'build/regression markers')
        for kind in ('vadd', 'reduce', 'matmul'):
            require(b'ERROR SUMMARY: 0 errors' in z.read('memcheck-'+kind+'.log'), 'memcheck')
        nested = z.read('phase4c-replay.zip')
        require(sha(nested) == status['historical_archive_sha256'], 'historical archive hash')
        expected = json.loads(z.read('historical-diagnostic.log').decode().split('\n', 1)[1])
        with tempfile.TemporaryDirectory() as tmp, zipfile.ZipFile(BytesIO(nested)) as h:
            d = Path(tmp)
            for name in expected['sha256']:
                require(Path(name).name == name, 'unsafe historical member')
                (d/name).write_bytes(h.read('phase4c-native/'+name))
            replay = verify(d, diagnose_overlap=True)
            require(replay == expected and not replay['concurrency_gate_passed'], 'historical replay')
            try:
                verify(d)
            except ValueError as exc:
                require(str(exc) == 'no observed simultaneous worker occupancy', 'strict replay error')
            else:
                raise ValueError('strict failure incorrectly passed')
        final = read(c, 'status.json')
        require(final['base'] == BASE and final['prior_tree'] == INITIAL and
                final['tree'] == CORRECTED and final['exit_code'] == 0 and
                sha(c.read('native-control.log')) == final['log_sha256'] and
                b'PASS: all 3 controlled event-path cases' in c.read('native-control.log'),
                'corrected control status')
        probe = read(c, 'native-concurrency/probe.json')
        require(probe['mode'] == 'native' and probe['backend'] == 'cuda' and
                probe['name'] == 'Tesla T4' and probe['runtime_version'] == 13000 and
                probe == read(z, 'native-concurrency/probe.json'), 'native probe')
        controls = []
        for seed in SEEDS:
            r = read(c, f'native-concurrency/{seed}.json')
            rows = read(c, f'native-concurrency/{seed}-coordinator.json')
            a, b = r['cpu_task'], r['cuda_task']
            require(r['seed'] == seed and r['mode'] == 'native-cuda' and
                    a != b and r['gpu_completed_before_cpu_release'] is True, 'control identity')
            dispatch = [f'Dispatched task {a} to worker 1.',
                        f'Dispatched task {b} to worker 2.']
            results = [f'Result: task={b} worker=2 exit=0 state=2',
                       f'Result: task={a} worker=1 exit=0 state=2']
            require([(row['event'],row['msg']) for row in rows
                     if row['event'] in ('task_dispatched','task_result')] ==
                    [('task_dispatched', x) for x in dispatch] +
                    [('task_result', x) for x in results], 'coordinator order')
            require(r['results'] == results and r['dispatch'] == ['worker=1','worker=2'] ==
                    [row['msg'] for row in rows if row['event']=='event_wait_dispatch'],
                    'event order')
            require(set(r['records']) == set(r['expected']) == {'cpu','cuda'}, 'record coverage')
            for backend, kind, size in [('cpu','reduce',65537),('cuda','matmul',33)]:
                record = r['records'][backend]
                ref = json.loads(subprocess.check_output(
                    [str(cpu),'cpu',kind,str(size),str(seed),'0','1'],text=True,timeout=10))
                require(record['contract']==1 and record['mode']=='native' and
                        record['backend']==backend and record['seed']==seed and
                        record['repeat']==0 and record['workload']==kind and record['size']==size and
                        record['verified'] is True and ref['verified'] is True and
                        record['digest']==r['expected'][backend]==ref['digest'], 'reference digest')
            controls.append({'seed':seed, 'digests':r['expected']})
        return dict(base=BASE,initial_tree=INITIAL,corrected_tree=CORRECTED,
                    archives={p.name:sha(p.read_bytes()) for p in (initial,corrected)},
                    initial_gates=len(gates), initial_passed=sum(g['passed'] for g in gates.values()),
                    initial_failures=failed, corrected_native_controls=controls,
                    native_probe=probe, regression_skips=gates['regression']['skip_lines'],
                    historical={k:replay[k] for k in ('bursts','overlap_bursts','tasks','records',
                                                     'updates','concurrency_gate_passed')},
                    zero_overlap=[r for r in replay['per_burst'] if r['overlap_us']==0],
                    historical_strict_passed=False, combined_release_gate_passed=False)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('directory', type=Path)
    parser.add_argument('--cpu', type=Path, default=ROOT/'build/idr-workload')
    parser.add_argument('--output', type=Path)
    args = parser.parse_args()
    result = audit(args.directory, args.cpu.resolve())
    formatted = json.dumps(result, sort_keys=True, indent=2)+'\n'
    if args.output:
        args.output.write_text(formatted)
    print(formatted,end='')
    print('PASS: retained evidence replay; historical strict gate remains FAILED')


if __name__ == '__main__':
    main()
