"""Check the archived Colab Phase 6A audit and its independent pilot replay.

This verifies archive/log consistency and the frozen pilot's recorded outputs;
it does not reexecute CUDA, authenticate the host or prove production safety.
"""
import argparse
import hashlib
import io
import json
from pathlib import Path
import re
import subprocess
import sys
import tempfile
import zipfile

from phase6a_audit import (PIN, TREE, NATIVE_GATES, AUDITED_HTTP_TEST,
                           DIAGNOSTIC_CONCURRENT_VERIFIER)


def require(ok, message):
    if not ok:
        raise RuntimeError(message)


def verify(path, allow_failed=False):
    with zipfile.ZipFile(path) as z:
        names = z.namelist()
        require(len(names) == len(set(names)), 'duplicate ZIP members')
        require(all(Path(n).name == n and not n.endswith('/') for n in names), 'unexpected archive path')
        require(z.testzip() is None, 'bad ZIP CRC')
        original = json.loads(z.read('status.json'))
        report_file = next(n for n in ('status-final.json', 'status-after-port-fix.json', 'status.json') if n in names)
        report = json.loads(z.read(report_file))
        for r in (original, report):
            require(r['commit'] == PIN and r['tree'] == TREE, 'source mismatch')
            require(r['gpu']['mode'] == 'native' and r['gpu']['backend'] == 'cuda', 'not native CUDA')
            gates = {g['gate']: g for g in r['gates']}
            require(len(gates) == len(r['gates']), 'duplicate gates')
            for name, row in gates.items():
                data = z.read(name + '.log')
                require(hashlib.sha256(data).hexdigest() == row['log_sha256'], f'log checksum: {name}')
                require(len(re.findall(b'warning:', data, re.I)) == row['warning_lines'], f'warning count: {name}')
                require(not row['passed'] or row['exit_code'] == 0, f'exit mismatch: {name}')
        gates = {g['gate']: g for g in report['gates']}
        required = {'clone', 'checkout', 'gpu-info', 'nvcc', 'compiler', 'clean', 'build', 'gpu-probe', 'analysis-unit', 'checksums', 'raw-replay', 'paired-reanalysis', 'compare-analysis.json', 'compare-cells.csv', 'compare-pairs.csv', 'aggregate-replay', *NATIVE_GATES, 'memcheck-vadd', 'memcheck-reduce', 'memcheck-matmul', 'fresh-pilot', 'pilot-replay'}
        require(required <= gates.keys(), 'missing required gates')
        failed_required = [n for n in sorted(required) if not gates[n]['passed']]
        require(allow_failed or (not failed_required and report['status'] in ('passed', 'passed_with_test_harness_port_fix')),
                'failed required gate (use --allow-failed to audit failure records)')
        # Archive reproduction must remain passing even if native regression fails.
        require(all(gates[n]['passed'] for n in required - set(NATIVE_GATES) - {'fresh-pilot', 'pilot-replay'}), 'failed archive/core audit gate')
        require(gates['build']['warning_lines'] == 0, 'build warning')
        require(b'PASS: complete compact matrix' in z.read('aggregate-replay.log'), 'missing aggregate pass marker')
        require(b'Ran 6 tests' in z.read('analysis-unit.log') and b'OK' in z.read('analysis-unit.log'), 'analysis regression marker')
        for name in ('vadd', 'reduce', 'matmul'):
            require(b'ERROR SUMMARY: 0 errors' in z.read('memcheck-' + name + '.log'), 'memcheck marker')
        if 'status-after-port-fix.json' in names:
            require(not gates['regression']['passed'] and b'port 5001 or 8080 already in use' in z.read('regression.log'), 'original failure not retained')
            require(report['test_harness_sha256'] == AUDITED_HTTP_TEST and report['metrics_test_port'] == 18080, 'unexpected fixture revision or port')
            require(gates['regression-rerun']['passed'] or allow_failed, 'retry not successful')
            require(report['status'] == 'passed_with_test_harness_port_fix' or (allow_failed and report['status'] == 'failed'), 'unexpected retry status')
            require(report['gates'][:len(original['gates'])] == original['gates'], 'initial gate history changed')
            regression_log = z.read('regression-rerun.log')
        else:
            require(gates['regression']['passed'] or allow_failed, 'regression failed')
            require(report['status'] == 'passed' or (allow_failed and report['status'] == 'failed'), 'unexpected audit status')
            require(report['test_harness_sha256'] == AUDITED_HTTP_TEST, 'unexpected fixture revision')
            require(1 <= report['metrics_test_port'] <= 65535 and report['metrics_test_port'] != 5001, 'invalid fixture port')
            regression_log = z.read('regression.log')
        regression_gate = gates.get('regression-rerun', gates['regression'])
        if regression_gate['passed']:
            require(b'All tests passed.' in regression_log, 'regression completion marker')
        else:
            require(allow_failed and report['status'] == 'failed', 'unacknowledged regression failure')
        skip_lines = [line for line in regression_log.decode(errors='replace').splitlines() if line.startswith('SKIP:')]
        holdout = json.loads(z.read('raw-replay.log').decode().split('\n', 1)[1])['holdout']
        require(holdout['state'] == 'passed' and holdout['planned'] == holdout['attempted'] == holdout['completed'] == 280, 'holdout incomplete')
        require(holdout['evaluation'] == dict(tasks=16800, repeats=201600, cpu=11828, cuda=4972, scans=1681469), 'holdout totals changed')
        raw = z.read('phase6a-pilot.zip')
        require(hashlib.sha256(raw).hexdigest() == report['pilot_sha256'], 'pilot checksum mismatch')
        with tempfile.TemporaryDirectory(prefix='idr6a-verify-') as tmp:
            pilot = Path(tmp) / 'pilot.zip'
            pilot.write_bytes(raw)
            output = subprocess.check_output([sys.executable, str(Path(__file__).with_name('phase5b_verify.py')), str(pilot)], text=True)
        totals = json.loads(output)['pilot']
        expected = json.loads(z.read('pilot-replay.log').decode().split('\n', 1)[1])['pilot']
        require(totals == expected, 'pilot replay mismatch')
        require(totals['state'] == 'passed' and totals['planned'] == totals['attempted'] == totals['completed'] == 14, 'pilot incomplete')
        require(totals['evaluation']['tasks'] == 84 and totals['evaluation']['repeats'] == 1008, 'pilot totals invalid')
        require(totals['trace_off']['tasks'] == 12 and totals['trace_off']['repeats'] == 144, 'trace-off pilot totals invalid')
        adaptive = None
        if 'phase6a-adaptive-failed.zip' in names:
            require(allow_failed, 'adaptive strict gate failed')
            require(report['diagnostic_verifier_sha256'] == DIAGNOSTIC_CONCURRENT_VERIFIER, 'unexpected diagnostic source')
            require(not gates['test-auto-adaptive-native']['passed'] and b'no observed simultaneous worker occupancy' in z.read('test-auto-adaptive-native.log'), 'strict failure not retained')
            require(not gates['adaptive-overlap-diagnostic']['passed'] and gates['adaptive-overlap-diagnostic']['exit_code'] == 1, 'diagnostic must preserve failure')
            failed = z.read('phase6a-adaptive-failed.zip')
            require(hashlib.sha256(failed).hexdigest() == report['adaptive_failed_archive_sha256'], 'adaptive archive checksum')
            with tempfile.TemporaryDirectory(prefix='idr6a-adaptive-') as tmp:
                folder = Path(tmp)
                with zipfile.ZipFile(io.BytesIO(failed)) as nested:
                    require(nested.testzip() is None, 'adaptive archive CRC')
                    require(all((folder / n).resolve().is_relative_to(folder) for n in nested.namelist()), 'unsafe nested archive member')
                    nested.extractall(folder)
                run = subprocess.run([sys.executable, str(Path(__file__).with_name('verify_concurrent_evidence.py')), str(folder / 'phase4c-native'), '--diagnose-overlap'], text=True, capture_output=True)
                require(run.returncode == 1, 'diagnostic exit code mismatch')
                adaptive = json.loads(run.stdout)
            saved = json.loads(z.read('adaptive-overlap-diagnostic.log').decode().split('\n', 1)[1])
            require(adaptive == saved and adaptive['concurrency_gate_passed'] is False, 'adaptive diagnostic mismatch')
            require(adaptive['tasks'] == 144 and adaptive['records'] == 4704 and adaptive['bursts'] == 12, 'adaptive record totals')
        return dict(status=report['status'], gate_count=len(gates),
                    pass_count=sum(g['passed'] for g in gates.values()),
                    failed_gates=[n for n,g in gates.items() if not g['passed']],
                    regression_skips=skip_lines, original_holdout=holdout, separate_pilot=totals,
                    adaptive_overlap_diagnostic=adaptive)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('archive', type=Path)
    parser.add_argument('--allow-failed', action='store_true', help='verify retained failure evidence without clearing its failed status')
    args = parser.parse_args()
    result = verify(args.archive, args.allow_failed)
    print(json.dumps(result, indent=2, sort_keys=True))
    # Explicit failure-audit mode permits verification exit 0, NOT a successful native test claim.
