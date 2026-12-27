"""Recheck a transferred Phase 5C aggregate bundle, not the raw task archive."""
import argparse
import csv
import json
import math
from pathlib import Path

from phase5c_analysis import METRICS, comparisons, expected_manifest


def require(condition, message):
    if not condition:
        raise ValueError(message)


def read_csv(path):
    with path.open(newline='') as f:
        return list(csv.DictReader(f))


def verify_summary(folder):
    summary = json.loads((folder / 'analysis.json').read_text())
    rows = read_csv(folder / 'cells.csv')
    raw_pairs = read_csv(folder / 'pairs.csv')
    # Spacing does not affect the manifest's cell identities or order.
    identity = ('seed', 'regime', 'policy')
    expected = [tuple(c[k] for k in identity) for c in expected_manifest(1)]
    require(len(rows) == len(expected) == 280, 'incorrect cell count')
    cells = []
    for r in rows:
        row = dict(seed=int(r['seed']), regime=r['regime'], policy=r['policy'], state=r['state'])
        require(row['state'] == 'passed', 'incomplete cell')
        for k in METRICS:
            v = float(r[k])
            require(math.isfinite(v) and v >= 0, f'invalid {k}')
            row[k] = v
        require(row['cpu_tasks'].is_integer() and row['cuda_tasks'].is_integer() and
                row['cpu_tasks'] + row['cuda_tasks'] == 60, 'invalid device counts')
        require(row['scans'].is_integer() and row['scans'] >= 60, 'invalid scan count')
        require(row['span_us'] > 0 and math.isclose(row['throughput_tasks_s'], 60e6 / row['span_us'], rel_tol=1e-12), 'inconsistent throughput')
        cells.append(row)
    require([tuple(r[k] for k in identity) for r in cells] == expected, 'cell identity/order mismatch')
    audit = summary['audit']
    require(summary['state'] == 'complete' and audit['state'] == 'passed' and
            audit['attempted'] == audit['completed'] == audit['planned'] == 280,
            'summary completeness mismatch')
    evaluation = audit['evaluation']
    require(evaluation['tasks'] == 16800 and evaluation['repeats'] == 201600 and
            evaluation['cpu'] == sum(r['cpu_tasks'] for r in cells) and
            evaluation['cuda'] == sum(r['cuda_tasks'] for r in cells) and
            evaluation['scans'] == sum(r['scans'] for r in cells), 'audit totals mismatch')
    pairs, primary = comparisons(cells, True)
    require(len(raw_pairs) == len(pairs) == 240, 'incorrect pair count')
    for saved, fresh in zip(raw_pairs, pairs):
        require(int(saved['seed']) == fresh['seed'] and all(saved[k] == fresh[k] for k in ('regime', 'policy', 'baseline')), 'pair identity mismatch')
        require(all(math.isclose(float(saved[k]), v, rel_tol=1e-12, abs_tol=1e-8) for k, v in fresh.items() if k.startswith('delta_')), 'pair metric mismatch')
    require(primary == summary['primary'], 'primary bootstrap/statistics mismatch')
    return primary


if __name__ == '__main__':
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('folder', type=Path)
    args = p.parse_args()
    print(json.dumps(verify_summary(args.folder), indent=2, sort_keys=True))
    print('PASS: complete compact matrix, 240 paired contrasts, audit totals, and deterministic primary bootstrap')
