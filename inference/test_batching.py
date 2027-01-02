"""Deadline, accounting and physical CPU/CUDA checks for Phase 7G."""
import argparse
import concurrent.futures
import json
import math
from pathlib import Path
import queue
import threading
import time
import unittest
import urllib.error
import urllib.request

from checkpoint import encode_checkpoint, load_checkpoint
from service import ARENA_BYTES, Batcher, DeadlineExceeded, Engine, Server
from test_checkpoint import features, reference, weights

BINARY = BACKEND = ""


class BlockingEngine:
    """Deterministic test fixture: first native call holds a gate."""
    def __init__(self, fail=False):
        self.started = threading.Event()
        self.release = threading.Event()
        self.calls = []
        self.fail = fail

    def alive(self):
        return True

    def run(self, rows):
        self.calls.append(rows)
        if len(self.calls) == 1:
            self.started.set()
            if not self.release.wait(5):
                raise RuntimeError("fixture timeout")
            if self.fail:
                raise RuntimeError("injected failure")
        return [[row[0]] * 8 for row in rows]

    def close(self):
        self.release.set()


def eventually(predicate, timeout=3):
    stop = time.monotonic() + timeout
    while not predicate():
        if time.monotonic() >= stop:
            raise AssertionError("condition did not become true")
        time.sleep(.002)


def request(base, path, body=None):
    req = urllib.request.Request(base + path, None if body is None else json.dumps(body).encode(),
                                 {"Content-Type": "application/json"})
    try:
        with urllib.request.urlopen(req, timeout=5) as response:
            return response.status, json.load(response)
    except urllib.error.HTTPError as error:
        return error.code, json.load(error)


class BatchingTests(unittest.TestCase):
    def fixture(self, engine=None, **kwargs):
        engine = engine or BlockingEngine()
        b = Batcher(engine, 42, **kwargs)
        self.addCleanup(b.close)
        self.addCleanup(engine.release.set)
        return engine, b

    def assert_accounted(self, b):
        s = b.snapshot()
        self.assertEqual(s["accepted"], sum(s[key] for key in (
            "requests", "expired_before_dispatch", "expired_after_dispatch",
            "failed_requests", "cancelled", "shutdown_discarded", "pending", "in_flight")))
        self.assertEqual(s["batches"], sum(s["batch_sizes"]))
        self.assertEqual(s["dispatched"], sum((i + 1) * n for i, n in enumerate(s["batch_sizes"])))

    def test_fifo_full_and_queue_recovery(self):
        engine, b = self.fixture(capacity=3, max_batch=3, wait_ms=20)
        first = b.submit([0] * 32, 5)  # urgent: dispatch instead of collecting
        self.assertTrue(engine.started.wait(2))
        queued = [b.submit([x] * 32) for x in (1, 2, 3)]
        self.assertEqual(b.snapshot()["pending"], 3)
        with self.assertRaises(queue.Full):
            b.submit([4] * 32)
        engine.release.set()
        # The first request can expire while held; the queued group must succeed.
        try:
            first.result(timeout=2)
        except DeadlineExceeded:
            pass
        for i, f in enumerate(queued, 1):
            self.assertEqual(f.result(timeout=2)["logits"][0], i)
            self.assertEqual(f.result()["batch_size"], 3)
        self.assertEqual([row[0] for row in engine.calls[1]], [1, 2, 3])
        self.assertEqual(b.snapshot()["rejected"], 1)
        self.assert_accounted(b)

    def test_expiry_before_and_after_dispatch(self):
        engine, b = self.fixture(capacity=2, max_batch=1, wait_ms=0)
        active = b.submit([1] * 32, 50)
        self.assertTrue(engine.started.wait(2))
        stale = b.submit([2] * 32, 20)
        time.sleep(.09)
        # Admission prunes stale work while the active engine remains blocked.
        survivor = b.submit([3] * 32)
        with self.assertRaises(DeadlineExceeded):
            stale.result(timeout=1)
        engine.release.set()
        with self.assertRaises(DeadlineExceeded):
            active.result(timeout=2)
        self.assertEqual(survivor.result(timeout=2)["logits"][0], 3)
        self.assertEqual([r[0] for call in engine.calls for r in call], [1, 3])
        self.assertEqual(b.snapshot()["expired_before_dispatch"], 1)
        self.assertEqual(b.snapshot()["expired_after_dispatch"], 1)
        self.assert_accounted(b)

    def test_cancelled_pending_frees_capacity(self):
        engine, b = self.fixture(capacity=1, max_batch=1)
        first = b.submit([0] * 32)
        self.assertTrue(engine.started.wait(2))
        pending = b.submit([1] * 32)
        self.assertTrue(pending.cancel())
        last = b.submit([2] * 32)
        engine.release.set()
        first.result(timeout=2)
        self.assertEqual(last.result(timeout=2)["logits"][0], 2)
        self.assertEqual(b.snapshot()["cancelled"], 1)
        self.assert_accounted(b)

    def test_shutdown_discards_collected_and_pending(self):
        engine, b = self.fixture(capacity=2, max_batch=1, wait_ms=50)
        first = b.submit([0] * 32)
        self.assertTrue(engine.started.wait(2))
        second = b.submit([1] * 32)
        b.begin_shutdown()
        with self.assertRaises(RuntimeError):
            second.result(timeout=1)
        engine.release.set()
        first.result(timeout=2)
        self.assertEqual(b.snapshot()["shutdown_discarded"], 1)
        self.assert_accounted(b)

    def test_engine_failure_accounts_for_pending(self):
        engine, b = self.fixture(BlockingEngine(fail=True), max_batch=1)
        a = b.submit([0] * 32)
        self.assertTrue(engine.started.wait(2))
        c = b.submit([1] * 32)
        engine.release.set()
        for f in (a, c):
            with self.assertRaises(RuntimeError):
                f.result(timeout=2)
        self.assertFalse(b.snapshot()["ready"])
        self.assertEqual(b.snapshot()["failed_requests"], 2)
        self.assert_accounted(b)

    def test_http_timeout_overload_and_invalid_deadline(self):
        engine, b = self.fixture(capacity=1, max_batch=1, wait_ms=0, deadline_ms=2000)
        with Server(("127.0.0.1", 0), b) as server:
            t = threading.Thread(target=server.serve_forever)
            t.start()
            base = f"http://127.0.0.1:{server.server_port}"
            body = {"features": [0] * 32}
            try:
                with concurrent.futures.ThreadPoolExecutor(max_workers=2) as pool:
                    active = pool.submit(request, base, "/infer", {**body, "deadline_ms": 300})
                    self.assertTrue(engine.started.wait(2))
                    queued = pool.submit(request, base, "/infer", body)
                    eventually(lambda: b.snapshot()["pending"] == 1)
                    self.assertEqual(request(base, "/infer", body)[0], 429)
                    self.assertEqual(active.result(timeout=2)[0], 504)
                    for invalid in (0, -1, 2001, None, True, 1.5, "10"):
                        self.assertEqual(request(base, "/infer", {**body, "deadline_ms": invalid})[0], 400)
                    engine.release.set()
                    self.assertEqual(queued.result(timeout=2)[0], 200)
            finally:
                engine.release.set()
                server.shutdown()
                t.join()
        self.assert_accounted(b)

    def test_deadline_and_collection_window(self):
        # Hold the engine mutex indirectly with active work. Queued work that
        # already waited beyond the collection window must run without a new wait.
        engine, b = self.fixture(capacity=8, max_batch=8, wait_ms=50)
        active = b.submit([0] * 32, 40)
        self.assertTrue(engine.started.wait(2))
        future = b.submit([1] * 32)
        time.sleep(.08)
        engine.release.set()
        with self.assertRaises(DeadlineExceeded):
            active.result(timeout=2)
        self.assertEqual(future.result(timeout=2)["logits"][0], 1)
        self.assertEqual(len(engine.calls), 2)
        self.assertGreaterEqual(b.snapshot()["queue_us_max"], 50000)
        self.assert_accounted(b)

    def test_native_pinned_batching(self):
        import tempfile, hashlib
        with tempfile.TemporaryDirectory() as tmp:
            raw = encode_checkpoint(weights(1))
            path = Path(tmp) / "model.idr"
            path.write_bytes(raw)
            digest = hashlib.sha256(raw).hexdigest()
            checkpoint = load_checkpoint(path, digest)
            engine = Engine(BINARY, BACKEND, ARENA_BYTES)
            try:
                engine.load_checkpoint(checkpoint)
                batcher = Batcher(engine, None, capacity=64, max_batch=8, wait_ms=20,
                                  model_sha256=digest)
            except BaseException:
                engine.close()
                raise
            try:
                for start in range(0, 64, 8):
                    rows = [features(i) for i in range(start, start + 8)]
                    futures = [batcher.submit(row) for row in rows]
                    for row, f in zip(rows, futures):
                        actual = f.result(timeout=10)
                        self.assertEqual(actual["model_sha256"], digest)
                        self.assertGreaterEqual(actual["batch_size"], 1)
                        self.assertLessEqual(actual["batch_size"], 8)
                        for a, b in zip(actual["logits"], reference(weights(1), row)):
                            self.assertTrue(math.isclose(a, b, rel_tol=2e-5, abs_tol=2e-5), (a, b))
                s = batcher.snapshot()
                self.assertEqual(s["requests"], 64)
                self.assertGreater(s["max_batch"], 1)
                self.assert_accounted(batcher)
                print("PASS 64 checkpoint-pinned native rows", BACKEND, json.dumps(s, sort_keys=True))
            finally:
                batcher.close()


if __name__ == "__main__":
    p = argparse.ArgumentParser()
    p.add_argument("--binary", required=True)
    p.add_argument("--backend", choices=["cpu", "cuda"], required=True)
    args = p.parse_args()
    BINARY, BACKEND = str(Path(args.binary).resolve()), args.backend
    unittest.main(argv=[__file__], verbosity=2)
