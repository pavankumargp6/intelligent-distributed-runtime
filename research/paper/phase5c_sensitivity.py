#!/usr/bin/env python3
"""Exploratory design sensitivity from the frozen Phase 5C trace summaries.

Requires SciPy (tested with 1.17.0). This is not a replacement for the
pre-specified bootstrap analysis or a formal prospective power calculation.
"""
import csv
import math
import statistics
from pathlib import Path

from scipy.optimize import brentq
from scipy.stats import nct, t

RESULTS = Path(__file__).resolve().parents[1] / "results/phase5c"
SEEDS = set(range(15101, 15121))
REGIMES = ("burst", "paced")
POLICIES = (
    "first-fit", "sampled-least-occupied", "compute-only", "static-eft",
    "adaptive-eft", "forced-cpu", "forced-cuda",
)


def rows(name):
    with (RESULTS / name).open(newline="", encoding="utf-8") as f:
        return list(csv.DictReader(f))


def power(n, effect, sd, alpha=0.05):
    """Two-sided paired t-test power under iid normal differences."""
    df = n - 1
    critical = t.ppf(1 - alpha / 2, df)
    noncentrality = abs(effect) * math.sqrt(n) / sd
    return nct.cdf(-critical, df, noncentrality) + nct.sf(
        critical, df, noncentrality
    )


def required_pairs(effect, sd, alpha=0.05, target=0.8):
    return next(n for n in range(2, 10000) if power(n, effect, sd, alpha) >= target)


def main():
    cell_rows = rows("cells.csv")
    pairs = rows("pairs.csv")
    cells = {(r["regime"], r["policy"], int(r["seed"])): r for r in cell_rows}
    expected = {(r, p, s) for r in REGIMES for p in POLICIES for s in SEEDS}
    if len(cell_rows) != len(expected) or set(cells) != expected:
        raise ValueError("incomplete or duplicate cell grid")
    if any(r["state"] != "passed" for r in cell_rows):
        raise ValueError("unexpected nonpassing cell")

    print("regime,n,mean_ms,sd_ms,mde_ms,n_150ms_alpha_0.05,n_150ms_alpha_0.025")
    for regime in REGIMES:
        primary = [
            r for r in pairs if r["regime"] == regime
            and r["policy"] == "static-eft" and r["baseline"] == "first-fit"
        ]
        if len(primary) != len(SEEDS) or {int(r["seed"]) for r in primary} != SEEDS:
            raise ValueError("incomplete or duplicate primary pair grid")
        differences = []
        for r in primary:
            seed = int(r["seed"])
            delta = float(r["delta_mean_latency_us"])
            reconstructed = (
                float(cells[regime, "static-eft", seed]["mean_latency_us"])
                - float(cells[regime, "first-fit", seed]["mean_latency_us"])
            )
            if not math.isfinite(delta) or not math.isclose(
                delta, reconstructed, rel_tol=0, abs_tol=1e-6
            ):
                raise ValueError("paired contrast does not match cells")
            differences.append(delta / 1000)
        n, sd = len(differences), statistics.stdev(differences)
        mde = brentq(lambda d: power(n, d, sd) - 0.8, 0, sd)
        required = required_pairs(150, sd)
        adjusted = required_pairs(150, sd, alpha=0.025)
        print(f"{regime},{n},{statistics.mean(differences):.3f},{sd:.3f},"
              f"{mde:.3f},{required},{adjusted}")

    print("\nregime,policy,mean_latency_ms,sd_latency_ms,mean_queue_ms,mean_service_ms")
    for regime in REGIMES:
        for policy in POLICIES:
            group = [cells[regime, policy, seed] for seed in sorted(SEEDS)]
            means = [float(r["mean_latency_us"]) / 1000 for r in group]
            queue = statistics.mean(float(r["mean_queue_us"]) / 1000 for r in group)
            service = statistics.mean(float(r["mean_service_us"]) / 1000 for r in group)
            if not math.isclose(statistics.mean(means), queue + service, abs_tol=0.001):
                raise ValueError("queue and service do not reconstruct mean latency")
            print(f"{regime},{policy},{statistics.mean(means):.3f},"
                  f"{statistics.stdev(means):.3f},{queue:.3f},{service:.3f}")


if __name__ == "__main__":
    main()
