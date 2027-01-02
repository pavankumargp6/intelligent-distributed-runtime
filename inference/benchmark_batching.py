"""Paired, fixed-load benchmark of the admission-to-Future service path (not HTTP)."""
import argparse
import concurrent.futures
import hashlib
import json
import math
from pathlib import Path
import random
import statistics
import tempfile
import time

from checkpoint import encode_checkpoint, load_checkpoint
from service import ARENA_BYTES, Batcher, Engine
from test_checkpoint import features, reference, weights


def percentile(samples, p):
    return sorted(samples)[math.ceil(len(samples) * p) - 1]


def cell(binary, backend, checkpoint, rows, expected, offsets, max_batch, wait_ms):
    engine = Engine(binary, backend, ARENA_BYTES)
    try:
        engine.load_checkpoint(checkpoint)
        for _ in range(5):
            engine.run(rows[:8])
        batcher = Batcher(engine, None, capacity=256, max_batch=max_batch,
                          wait_ms=wait_ms, model_sha256=checkpoint.sha256)
    except BaseException:
        engine.close()
        raise
    accepted, completed, futures = [], [None] * len(rows), []
    start = time.monotonic_ns()
    try:
        for i, (row, offset) in enumerate(zip(rows, offsets)):
            delay = (start + offset - time.monotonic_ns()) / 1e9
            if delay > 0:
                time.sleep(delay)
            accepted.append(time.monotonic_ns())
            f = batcher.submit(row)
            f.add_done_callback(lambda _, i=i: completed.__setitem__(i, time.monotonic_ns()))
            futures.append(f)
        concurrent.futures.wait(futures, timeout=20)
        # Callbacks run after Future wakeup; close joins the batcher before reading timestamps.
    finally:
        batcher.close()
    for f, target in zip(futures, expected):
        result = f.result(timeout=0)
        assert result["model_sha256"] == checkpoint.sha256
        assert len(result["logits"]) == len(target)
        assert all(math.isclose(a, b, abs_tol=2e-5, rel_tol=2e-5)
                   for a, b in zip(result["logits"], target)), result
    stats = batcher.snapshot()
    n = len(rows)
    assert stats["requests"] == stats["accepted"] == stats["dispatched"] == n
    assert not any(stats[k] for k in ("pending", "in_flight", "rejected",
                   "expired_before_dispatch", "expired_after_dispatch", "failed_requests",
                   "shutdown_discarded", "cancelled"))
    elapsed = [(c - a) / 1000 for a, c in zip(accepted, completed)]
    span = (max(completed) - accepted[0]) / 1e6
    jitter = [(a - start - o) / 1000 for a, o in zip(accepted, offsets)]
    return {"rows": n, "verified": n, "span_ms": span, "rows_s": n * 1000 / span,
            "p50_us": statistics.median(elapsed), "p95_us": percentile(elapsed, .95),
            "p99_us": percentile(elapsed, .99), "arrival_jitter_p95_us": percentile(jitter, .95),
            "batches": stats["batches"], "batch_sizes": stats["batch_sizes"],
            "max_batch_observed": stats["max_batch"], "queue_us_total": stats["queue_us_total"],
            "engine_us_total": stats["engine_us_total"]}


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--binary", required=True)
    p.add_argument("--backend", choices=["cpu", "cuda"], required=True)
    p.add_argument("--output", required=True)
    p.add_argument("--pairs", type=int, default=6, choices=range(1, 21))
    args = p.parse_args()
    binary = str(Path(args.binary).resolve())
    # Fixed 128 rows; paced 1ms apart, burst groups of 16 every 5ms.
    matrix = []
    with tempfile.TemporaryDirectory() as tmp:
        model = weights(1)
        raw = encode_checkpoint(model)
        path = Path(tmp) / "model.idr"
        path.write_bytes(raw)
        checkpoint = load_checkpoint(path, hashlib.sha256(raw).hexdigest())
        for regime in ("paced", "burst"):
            offsets = [(i * 1_000_000 if regime == "paced" else i // 16 * 5_000_000)
                       for i in range(128)]
            for pair in range(args.pairs):
                rows = [features(i + 128 * pair) for i in range(128)]
                expected = [reference(model, row) for row in rows]
                configs = [("single", 1, 0), ("dynamic", 8, 2)]
                random.Random(7000 + pair).shuffle(configs)
                for order, (policy, max_batch, wait) in enumerate(configs):
                    result = cell(binary, args.backend, checkpoint, rows, expected,
                                  offsets, max_batch, wait)
                    record = dict(backend=args.backend, regime=regime, pair=pair,
                                  policy=policy, order=order, max_batch=max_batch, wait_ms=wait,
                                  **result)
                    matrix.append(record)
                    print(json.dumps(record, sort_keys=True), flush=True)
    assert len(matrix) == 4 * args.pairs
    out = {"schema": 1, "scope": "admission to Future callback, no HTTP or startup",
           "pairs": args.pairs, "cells": matrix}
    Path(args.output).write_text(json.dumps(out, indent=2, sort_keys=True) + "\n")


if __name__ == "__main__":
    main()
