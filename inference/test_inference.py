"""Strict independent numerical, lifecycle, batching and loopback HTTP tests."""
import argparse
import concurrent.futures
import json
import math
import queue
import statistics
import subprocess
import threading
import time
import unittest
import urllib.error
import urllib.request

from service import ARENA_BYTES, Batcher, Engine, Server

BINARY = ""
BACKEND = ""


def reference(seed, row):
    # Independent Python double precision reference for a generated FP32 model.
    weights = []
    for _ in range(2632):
        seed = (seed * 1664525 + 1013904223) & 0xffffffff
        weights.append(((seed >> 24) - 128) / 512)
    h = [max(0, math.fsum(row[k] * weights[j * 32 + k] for k in range(32))
             + weights[2048 + j]) for j in range(64)]
    return [math.fsum(h[k] * weights[2112 + j * 64 + k] for k in range(64))
            + weights[2624 + j] for j in range(8)]


def features(i):
    return [((i * 13 + k * 7) % 127 - 63) / 16 for k in range(32)]


class InferenceTests(unittest.TestCase):
    def engine(self, budget=ARENA_BYTES):
        engine = Engine(BINARY, BACKEND, budget)
        self.addCleanup(engine.close)
        return engine

    def check_row(self, actual, expected):
        self.assertEqual(len(actual), 8)
        for a, b in zip(actual, expected):
            self.assertTrue(math.isclose(a, b, rel_tol=2e-5, abs_tol=2e-5), (a, b))

    def test_lifecycle_and_numerics(self):
        engine = self.engine()
        self.assertEqual(engine.exchange("RUN 1"), "ERR not_loaded")
        for seed in (0, 42, 4294967295):
            engine.load(seed)
            self.assertEqual(engine.exchange("LOAD 17"), "ERR loaded")
            for n in (1, 2, 8, 32):
                rows = [features(i + seed) for i in range(n)]
                result = engine.run(rows)
                for a, row in zip(result, rows):
                    self.check_row(a, reference(seed, row))
                self.assertEqual(engine.run(rows), result)
            self.assertEqual(engine.exchange("UNLOAD"), "OK")
            self.assertEqual(engine.exchange("UNLOAD"), "ERR not_loaded")
        print("PASS 129 independently checked rows and deterministic repeats per backend")

    def test_reject_invalid_requests(self):
        engine = self.engine()
        self.assertEqual(engine.exchange("LOAD -1"), "ERR seed")
        self.assertEqual(engine.exchange("LOAD 4294967296"), "ERR seed")
        engine.load(42)
        for command, error in (
            ("RUN 0", "batch"), ("RUN 33", "batch"), ("RUN 1", "input"),
            ("RUN 1 nan " + "0 " * 31, "input"),
            ("RUN 1 17 " + "0 " * 31, "input"),
            ("RUN 1 " + "0 " * 33, "input"),
            ("X" * 32769, "line"), ("LOAD 1 extra", "seed"),
        ):
            self.assertEqual(engine.exchange(command), "ERR " + error)
        self.check_row(engine.run([features(9)])[0], reference(42, features(9)))

    def test_backend_admission(self):
        if BACKEND == "cuda":
            engine = self.engine(ARENA_BYTES - 1)
            self.assertEqual(engine.exchange("LOAD 42"), "ERR budget")
            self.assertEqual(engine.exchange("RUN 1"), "ERR not_loaded")
            exact = self.engine()
            exact.load(42)
            self.check_row(exact.run([features(0)])[0], reference(42, features(0)))
        else:
            result = subprocess.run([BINARY, "cuda", str(ARENA_BYTES)], capture_output=True,
                                    timeout=10)
            self.assertEqual(result.returncode, 3)
            self.assertIn(b"CUDA not compiled", result.stderr)
            self.assertEqual(result.stdout, b"")

    def test_native_batcher_and_http(self):
        engine = Engine(BINARY, BACKEND, ARENA_BYTES)
        engine.load(42)
        batcher = Batcher(engine, 42, capacity=64, max_batch=8, wait_ms=20)
        self.addCleanup(batcher.close)
        # Submit each group before waiting: independently check every returned row.
        for start in range(0, 64, 8):
            futures = [batcher.submit(features(i)) for i in range(start, start + 8)]
            for i, future in enumerate(futures, start):
                reply = future.result(timeout=15)
                self.assertEqual(reply["model_seed"], 42)
                self.assertGreaterEqual(reply["batch_size"], 1)
                self.assertLessEqual(reply["batch_size"], 8)
                self.check_row(reply["logits"], reference(42, features(i)))
        self.assertEqual(batcher.snapshot()["requests"], 64)
        self.assertGreater(batcher.snapshot()["max_batch"], 1)
        with Server(("127.0.0.1", 0), batcher) as server:
            thread = threading.Thread(target=server.serve_forever)
            thread.start()
            try:
                base = f"http://127.0.0.1:{server.server_port}"
                def request(obj):
                    req = urllib.request.Request(base + "/infer", json.dumps(obj).encode(),
                                                 {"Content-Type": "application/json"})
                    with urllib.request.urlopen(req, timeout=20) as resp:
                        return json.load(resp)
                with concurrent.futures.ThreadPoolExecutor(max_workers=8) as pool:
                    replies = list(pool.map(request, [{"features": features(i)} for i in range(16)]))
                for i, reply in enumerate(replies):
                    self.check_row(reply["logits"], reference(42, features(i)))
                for invalid in ({"features": [0] * 31}, {"features": [True] * 32},
                                {"features": [float("nan")] * 32}, {"features": [10**400] * 32}):
                    with self.assertRaises(urllib.error.HTTPError) as err:
                        request(invalid)
                    self.assertEqual(err.exception.code, 400)
                with urllib.request.urlopen(base + "/health", timeout=5) as resp:
                    stats = json.load(resp)
                self.assertTrue(stats["ready"])
                self.assertEqual(stats["requests"], 80)
                print("PASS native batcher and HTTP", json.dumps(stats, sort_keys=True))
            finally:
                server.shutdown()
                thread.join()

    def test_queue_and_failure(self):
        # Deterministic blocking test double, not hardware evidence.
        class Failing:
            started = threading.Event()
            release = threading.Event()
            def run(self, rows):
                self.started.set()
                if not self.release.wait(5):
                    raise TimeoutError("test release")
                raise RuntimeError("injected failure")
            def alive(self):
                return True
            def close(self):
                self.release.set()
        fake = Failing()
        batcher = Batcher(fake, 42, capacity=1, max_batch=1, wait_ms=0)
        self.addCleanup(batcher.close)
        try:
            first = batcher.submit(features(1))
            self.assertTrue(fake.started.wait(5))
            second = batcher.submit(features(2))
            with self.assertRaises(queue.Full):
                batcher.submit(features(3))
            self.assertEqual(batcher.snapshot()["rejected"], 1)
        finally:
            fake.release.set()
        for future in (first, second):
            with self.assertRaises(RuntimeError):
                future.result(timeout=5)
        self.assertFalse(batcher.snapshot()["ready"])
        with self.assertRaises(RuntimeError):
            batcher.submit(features(4))

    def test_native_benchmark(self):
        engine = self.engine()
        engine.load(42)
        for n in (1, 8, 32):
            rows = [features(i) for i in range(n)]
            for _ in range(5):
                engine.run(rows)
            elapsed = []
            for _ in range(50):
                start = time.perf_counter_ns()
                result = engine.run(rows)
                elapsed.append((time.perf_counter_ns() - start) / 1000)
                self.assertEqual(len(result), n)
            for row, actual in zip(rows, result):
                self.check_row(actual, reference(42, row))
            print("MEASUREMENT", json.dumps({
                "backend": BACKEND, "batch": n, "repetitions": len(elapsed),
                "p50_us": round(statistics.median(elapsed), 3),
                "p95_us": round(sorted(elapsed)[math.ceil(0.95 * len(elapsed)) - 1], 3),
                "rows_per_second": round(n * len(elapsed) * 1e6 / sum(elapsed), 2),
                "scope": "local engine RPC, including serialization and transfers"
            }, sort_keys=True))


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("--binary", required=True)
    parser.add_argument("--backend", choices=["cpu", "cuda"], required=True)
    args = parser.parse_args()
    BINARY, BACKEND = args.binary, args.backend
    unittest.main(argv=[__file__], verbosity=2)
