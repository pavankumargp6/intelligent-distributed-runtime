#!/usr/bin/env python3
"""Replay Phase 5C from its published commit and optionally run fresh native gates.

Creates a disposable clone, never changes the caller's checkout. A CPU-only
pass is not evidence that CUDA was tested. New pilot cells are not holdout data.
"""
import argparse
import hashlib
import json
import os
from pathlib import Path
import platform
import re
import shutil
import signal
import subprocess
import sys
import tempfile
import time

PIN = '69e54280d1aeda18a9946d23636b3b5be25c15ae'
TREE = '9644cd22317ca5adedc010ef9c56211b3fc58640'
URL = 'https://github.com/pavankumargp6/intelligent-distributed-runtime.git'
ORIGINAL_HTTP_TEST = 'c6a7912189dffaeb99d9bb6c310b5de8e89dccb21f1bdcfeb695e363bf8e9e65'
AUDITED_HTTP_TEST = '9ac3d840a758466f3f2afdf74bc8fd86e29ed50153dc52a33fd60268db3aefaa'
ORIGINAL_CONCURRENT_VERIFIER = '804bf8b3f7301ed5efdaf703b165a3bd864ce54ee7915ca1610dc6ddabe85554'
DIAGNOSTIC_CONCURRENT_VERIFIER = 'c5655baa240a24564e802cb23033298a2bc1bd17eb7b3dcb240217cde35822a4'
NATIVE_GATES = (
    'test-workloads-cuda', 'test-cuda-routing-native',
    'test-auto-placement-native', 'test-auto-adaptive-native',
    'test-gpu-memory-native', 'test-workloads-pipeline',
    'test-persistent-native', 'test-event-dispatch-native', 'test-stream-native',
)


def sha(path):
    with path.open('rb') as stream:
        return hashlib.file_digest(stream, 'sha256').hexdigest()


def require(condition, message):
    if not condition:
        raise RuntimeError(message)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--source', default=URL, help='public repository or local Git clone')
    parser.add_argument('--output', type=Path, required=True, help='new evidence directory')
    parser.add_argument('--native', action='store_true', help='require physical CUDA, sanitizer and fresh pilot')
    parser.add_argument('--jobs', type=int, default=2)
    parser.add_argument('--metrics-port', type=int, default=8080, help='HTTP test port (e.g. 18080 on Colab)')
    args = parser.parse_args()
    require(args.jobs > 0, 'jobs must be positive')
    require(1 <= args.metrics_port <= 65535 and args.metrics_port != 5001, 'invalid metrics port')
    out = args.output.resolve()
    out.mkdir(parents=True, exist_ok=False)
    summary = dict(phase='6A', commit=PIN, tree=TREE,
                   mode='native-cuda' if args.native else 'cpu-only',
                   python=platform.python_version(), metrics_test_port=args.metrics_port, gates=[], status='running')

    def save():
        (out / 'status.json').write_text(json.dumps(summary, indent=2, sort_keys=True) + '\n')

    def gate(name, argv, cwd=None, timeout=900, marker=None, essential=False):
        log = out / (name + '.log')
        print('START', name, flush=True)
        start = time.monotonic()
        with log.open('w') as f:
            f.write('$ ' + ' '.join(map(str, argv)) + '\n')
            f.flush()
            try:
                with subprocess.Popen(list(map(str, argv)), cwd=cwd, stdout=f,
                                      stderr=subprocess.STDOUT, start_new_session=True) as p:
                    try:
                        code = p.wait(timeout=timeout)
                    except subprocess.TimeoutExpired:
                        os.killpg(p.pid, signal.SIGKILL)
                        p.wait()
                        code = 124
            except OSError as exc:
                f.write(str(exc) + '\n')
                code = 127
        contents = log.read_text(errors='replace')
        ok = code == 0 and (marker is None or marker in contents)
        summary['gates'].append(dict(gate=name, exit_code=code, passed=ok,
                                     seconds=round(time.monotonic() - start, 3),
                                     log_sha256=sha(log),
                                     warning_lines=len(re.findall(r'warning:', contents, re.I)),
                                     skip_lines=[line for line in contents.splitlines() if line.startswith('SKIP:')]))
        save()
        print('PASS' if ok else 'FAIL', name, flush=True)
        if essential:
            require(ok, f'{name} failed; see {log.name}')
        return ok

    try:
        with tempfile.TemporaryDirectory(prefix='idr6a-') as temp:
            root = Path(temp)
            repo = root / 'repo'
            gate('clone', ['git', 'clone', '--no-checkout', '--no-hardlinks', '--', args.source, repo], timeout=300, essential=True)
            gate('checkout', ['git', 'checkout', '--detach', PIN], repo, essential=True)
            require(subprocess.check_output(['git', 'rev-parse', 'HEAD'], cwd=repo, text=True).strip() == PIN, 'commit mismatch')
            require(subprocess.check_output(['git', 'rev-parse', 'HEAD^{tree}'], cwd=repo, text=True).strip() == TREE, 'tree mismatch')
            gate('compiler', ['cc', '--version'], repo, essential=True)
            if args.native:
                gate('gpu-info', ['nvidia-smi', '--query-gpu=name,driver_version,memory.total', '--format=csv'], repo, essential=True)
                gate('nvcc', ['nvcc', '--version'], repo, essential=True)
            gate('clean', ['make', 'clean'], repo, essential=True)
            build = ['make', f'-j{args.jobs}', 'all', 'workloads']
            if args.native:
                build += ['workloads-cuda', 'CUDA_ARCH=-arch=native']
            gate('build', build, repo, timeout=300, essential=True)
            require(summary['gates'][-1]['warning_lines'] == 0, 'build warnings')
            if args.native:
                gate('gpu-probe', [repo / 'build/idr-workload-cuda', '--probe', 'cuda', '0'], repo, essential=True)
                probe = json.loads((out / 'gpu-probe.log').read_text().splitlines()[-1])
                require(probe['mode'] == 'native' and probe['backend'] == 'cuda', 'native CUDA required')
                summary['gpu'] = probe
            # Only the regression fixture changes. Production and experiment files remain pinned.
            fixture = repo / 'tests/metrics_http_test.sh'
            corrected = root / 'phase6a-metrics-http.sh'
            corrected.write_bytes(subprocess.check_output(
                ['git', 'show', '971e83905bfb6b8202fea2fc441cff9316263ced:tests/metrics_http_test.sh'], cwd=repo))
            require(sha(fixture) == ORIGINAL_HTTP_TEST, 'unexpected pinned HTTP test')
            require(sha(corrected) == AUDITED_HTTP_TEST, 'unexpected audit HTTP test')
            shutil.copyfile(corrected, fixture)
            require(subprocess.check_output(['git', 'diff', '--name-only'], cwd=repo, text=True).strip() == 'tests/metrics_http_test.sh', 'unexpected tracked modifications')
            summary['test_harness_sha256'] = sha(fixture)
            (out / 'metrics-port-fix.diff').write_bytes(subprocess.check_output(['git', 'diff', '--', 'tests/metrics_http_test.sh'], cwd=repo))
            gate('test-harness-syntax', ['bash', '-n', 'tests/metrics_http_test.sh'], repo, essential=True)
            gate('regression', ['env', 'IDR_METRICS_TEST_PORT=' + str(args.metrics_port), 'make', 'test'], repo, marker='All tests passed.')
            gate('analysis-unit', ['make', 'test-phase5c'], repo, marker='OK')
            archive = repo / 'research/results/phase5c/idr-phase5b-full-evidence.zip'
            gate('checksums', ['sha256sum', '-c', 'SHA256SUMS'], archive.parent, essential=True)
            gate('raw-replay', [sys.executable, 'research/workloads/phase5b_verify.py', archive], repo, timeout=300, essential=True)
            gate('paired-reanalysis', [sys.executable, 'research/workloads/phase5c_analysis.py', archive, '--output', root / 'replay'], repo, timeout=300, essential=True)
            for name in ('analysis.json', 'cells.csv', 'pairs.csv'):
                gate('compare-' + name, ['cmp', root / 'replay' / name, archive.parent / name], repo, essential=True)
            gate('aggregate-replay', [sys.executable, 'research/workloads/verify_phase5c_summary.py', archive.parent], repo, marker='PASS: complete compact matrix')
            if args.native:
                for name in NATIVE_GATES:
                    gate(name, ['make', f'-j{args.jobs}', name, 'CUDA_ARCH=-arch=native'], repo)
                for workload, size in [('vadd', 257), ('reduce', 65537), ('matmul', 33)]:
                    gate('memcheck-' + workload, ['compute-sanitizer', '--tool', 'memcheck', '--error-exitcode', '99', repo / 'build/idr-workload-cuda', 'cuda', workload, size, 3001, 0, 1, 0], repo, timeout=120, marker='ERROR SUMMARY: 0 errors')
                passed = gate('fresh-pilot', [sys.executable, '-u', 'research/workloads/phase5b_experiment.py', '--mode', 'pilot', '--output', root / 'pilot'], repo, marker='STATUS passed 14 / 14')
                # Retain partial/failed pilot evidence as well as complete runs.
                if (root / 'pilot').is_dir():
                    pilot = Path(shutil.make_archive(str(out / 'phase6a-pilot'), 'zip', root_dir=root, base_dir='pilot'))
                    summary['pilot_sha256'] = sha(pilot)
                    if passed:
                        gate('pilot-replay', [sys.executable, 'research/workloads/phase5b_verify.py', pilot], repo, essential=True)
                        totals = json.loads((out / 'pilot-replay.log').read_text().split('\n', 1)[1])['pilot']
                        require(totals['state'] == 'passed' and totals['planned'] == totals['attempted'] == totals['completed'] == 14, 'pilot completeness')
                        require(totals['evaluation']['tasks'] == 84 and totals['evaluation']['repeats'] == 1008, 'pilot task counts')
                # Keep any adaptive run that failed its strict verifier. The diagnostic
                # is non-passing if overlap is absent; it does not change the old gate.
                adaptive = repo / 'build/phase4c-native'
                failure_log = out / 'test-auto-adaptive-native.log'
                if adaptive.is_dir() and 'no observed simultaneous worker occupancy' in failure_log.read_text(errors='replace'):
                    failed = Path(shutil.make_archive(str(out / 'phase6a-adaptive-failed'), 'zip', root_dir=adaptive.parent, base_dir=adaptive.name))
                    summary['adaptive_failed_archive_sha256'] = sha(failed)
                    verifier = repo / 'research/workloads/verify_concurrent_evidence.py'
                    diagnostic = Path(__file__).with_name('verify_concurrent_evidence.py')
                    require(sha(verifier) == ORIGINAL_CONCURRENT_VERIFIER and sha(diagnostic) == DIAGNOSTIC_CONCURRENT_VERIFIER, 'unexpected diagnostic revision')
                    shutil.copyfile(diagnostic, verifier)
                    summary['diagnostic_verifier_sha256'] = sha(verifier)
                    (out / 'overlap-diagnostic.diff').write_bytes(subprocess.check_output(['git', 'diff', '--', 'research/workloads/verify_concurrent_evidence.py'], cwd=repo))
                    gate('adaptive-overlap-diagnostic', [sys.executable, 'research/workloads/verify_concurrent_evidence.py', adaptive, '--diagnose-overlap'], repo)
                    require(not summary['gates'][-1]['passed'], 'diagnostic unexpectedly passed')
            summary['status'] = 'passed' if all(r['passed'] for r in summary['gates']) else 'failed'
    except Exception as exc:
        summary.update(status='failed', error=str(exc))
    finally:
        save()
        print('AUDIT', summary['status'], out, flush=True)
    return 0 if summary['status'] == 'passed' else 1


if __name__ == '__main__':
    sys.exit(main())
