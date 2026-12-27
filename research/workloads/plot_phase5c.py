"""Plot only the frozen Phase 5C primary trace contrasts (no new inference)."""
import argparse
import csv
import json
from pathlib import Path

import matplotlib
matplotlib.use('Agg')
import matplotlib.pyplot as plt
from verify_phase5c_summary import verify_summary


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('results', type=Path)
    parser.add_argument('output', type=Path)
    args = parser.parse_args()
    verify_summary(args.results)
    summary = json.loads((args.results / 'analysis.json').read_text())['primary']
    with (args.results / 'pairs.csv').open(newline='') as f:
        pairs = [r for r in csv.DictReader(f) if r['policy'] == 'static-eft']
    fig, ax = plt.subplots(figsize=(6.5, 2.65), layout='constrained')
    ax.axvline(0, color='#3d4651', linestyle='--', linewidth=1)
    for i, regime in enumerate(('burst', 'paced')):
        rows = sorted((r for r in pairs if r['regime'] == regime), key=lambda r: int(r['seed']))
        assert len(rows) == 20
        y = 1-i
        x = [float(r['delta_mean_latency_us']) / 1000 for r in rows]
        jitter = [y + 0.015 * (j % 5 - 2) for j in range(len(x))]
        ax.scatter(x, jitter, s=19, facecolor='#627d98', edgecolor='white', linewidth=0.35, alpha=0.88, zorder=3, label='One paired trace' if i == 0 else None)
        s = summary[regime]
        mean = s['mean_delta_us'] / 1000
        lo, hi = (v / 1000 for v in s['interval_95_us'])
        ax.errorbar(mean, y-0.22, xerr=[[mean-lo], [hi-mean]], fmt='D', color='#16364a', capsize=4, markersize=5, linewidth=1.6, label='Mean and nominal 95% interval' if i == 0 else None)
    ax.set_yticks([1-0.09, -0.09], ['Burst (20)', 'Paced (20)'])
    ax.set_ylim(-0.42, 1.3)
    ax.set_xlabel('Static EFT minus first-fit mean coordinator latency (ms)')
    ax.grid(axis='x', color='#dce4ea', linewidth=0.7)
    ax.set_axisbelow(True)
    for side in ('top', 'right', 'left'):
        ax.spines[side].set_visible(False)
    ax.tick_params(axis='y', length=0)
    ax.legend(loc='upper center', bbox_to_anchor=(0.5, 1.24), ncol=2, frameon=False, fontsize=8)
    args.output.parent.mkdir(parents=True, exist_ok=True)
    fig.savefig(args.output, metadata={'CreationDate': None, 'ModDate': None})


if __name__ == '__main__':
    main()
