"""Metrics accounting on deterministic failures and real CPU/CUDA requests."""
import argparse
import concurrent.futures
import hashlib
import math
from pathlib import Path
import queue
import tempfile
import threading
import time
import unittest
import urllib.request

from checkpoint import encode_checkpoint, load_checkpoint
from metrics import BUCKETS_US, Histogram, PREFIX
from service import ARENA_BYTES, Batcher, DeadlineExceeded, Engine, Server
from test_batching import BlockingEngine, request
from test_checkpoint import features, reference, weights

BINARY = BACKEND = ""


def read_metrics(base):
    with urllib.request.urlopen(base + "/metrics", timeout=5) as response:
        assert response.status == 200
        assert response.headers["Content-Type"] == "text/plain; version=0.0.4; charset=utf-8"
        content = response.read()
        assert int(response.headers["Content-Length"]) == len(content)
    raw = content.decode("ascii")
    assert raw.endswith("\n") and len(content) < 16000
    samples = {}
    for line in raw.splitlines():
        if not line.startswith("#"):
            key, value = line.split(" ")
            assert key.startswith(PREFIX) and key not in samples
            samples[key[len(PREFIX):]] = float(value)
    return raw, samples


class MetricsTests(unittest.TestCase):
    def serve(self, b):
        self.addCleanup(b.close)
        server = Server(("127.0.0.1", 0), b)
        thread = threading.Thread(target=server.serve_forever)
        thread.start()
        self.addCleanup(server.server_close)
        self.addCleanup(thread.join, 5)
        self.addCleanup(server.shutdown)
        return f"http://127.0.0.1:{server.server_port}"

    def fake(self, **kwargs):
        e = BlockingEngine(fail=kwargs.pop("fail", False))
        b = Batcher(e, 42, **kwargs)
        base = self.serve(b)
        self.addCleanup(e.release.set)
        return e, b, base

    def invariants(self, m, idle=False):
        self.assertEqual(m["accepted_requests_total"], sum(m[k] for k in (
            "completed_requests_total", "expired_before_dispatch_total",
            "expired_after_dispatch_total", "failed_requests_total", "cancelled_requests_total",
            "shutdown_discarded_total", "pending_requests", "in_flight_requests")))
        sizes = [m[f'batches_by_size_total{{size="{n}"}}'] for n in range(1, 33)]
        self.assertEqual(sum(sizes), m["batches_total"])
        self.assertEqual(sum(n * v for n, v in enumerate(sizes, 1)), m["dispatched_requests_total"])
        self.assertEqual(m["queue_wait_seconds_count"], m["dispatched_requests_total"])
        self.assertEqual(m["successful_request_seconds_count"], m["completed_requests_total"])
        self.assertEqual(m["engine_rpc_seconds_count"], m["batches_total"] if idle else
                         m["batches_total"] - int(m["in_flight_requests"] > 0))
        for name in ("queue_wait_seconds", "engine_rpc_seconds", "successful_request_seconds"):
            bounds = [float(k.split('"')[1]) for k in m if k.startswith(name + "_bucket")]
            counts = [v for k, v in m.items() if k.startswith(name + "_bucket")]
            self.assertEqual(bounds, [x / 1e6 for x in BUCKETS_US] + [float("inf")])
            self.assertEqual(counts, sorted(counts))
            self.assertEqual(counts[-1], m[name + "_count"])
            self.assertGreaterEqual(m[name + "_sum"], 0)

    def test_histogram_exact_boundary(self):
        h = Histogram()
        for value in (0, 100, 101, 15000000, 15000001):
            h.observe(value)
        bins, total = h.snapshot()
        self.assertEqual((bins[0], bins[1], bins[-2], bins[-1]), (2, 1, 1, 1))
        self.assertEqual(total, 30000202)

    def test_overload_expiry_cancellation_and_read_only_scrape(self):
        e, b, base = self.fake(capacity=2, max_batch=1, wait_ms=0)
        active = b.submit([0] * 32, 1000)
        self.assertTrue(e.started.wait(2))
        stale = b.submit([1] * 32, 800)
        cancelled = b.submit([2] * 32)
        with self.assertRaises(queue.Full):
            b.submit([3] * 32)
        before = b.snapshot()
        raw, m = read_metrics(base)
        self.assertEqual(b.snapshot(), before)
        self.assertEqual(m["pending_requests"], 2)
        self.assertEqual(m["in_flight_requests"], 1)
        self.assertEqual(m["queue_rejections_total"], 1)
        self.assertNotIn("model_seed", raw)
        self.invariants(m)
        cancelled.cancel()
        time.sleep(1.05)
        survivor = b.submit([3] * 32)
        with self.assertRaises(DeadlineExceeded):
            stale.result(1)
        e.release.set()
        with self.assertRaises(DeadlineExceeded):
            active.result(2)
        survivor.result(2)
        _, m = read_metrics(base)
        self.assertEqual(m["cancelled_requests_total"], 1)
        self.assertEqual(m["expired_before_dispatch_total"], 1)
        self.assertEqual(m["expired_after_dispatch_total"], 1)
        self.invariants(m, idle=True)

    def test_engine_failure_scrape_not_ready(self):
        e, b, base = self.fake(fail=True, max_batch=1)
        a = b.submit([0] * 32)
        self.assertTrue(e.started.wait(2))
        c = b.submit([1] * 32)
        e.release.set()
        for f in (a, c):
            with self.assertRaises(RuntimeError):
                f.result(2)
        self.assertEqual(request(base, "/health")[0], 503)
        _, m = read_metrics(base)
        self.assertEqual(m["ready"], 0)
        self.assertEqual(m["failed_requests_total"], 2)
        self.invariants(m, idle=True)

    def test_shutdown_accounting(self):
        e, b, base = self.fake(max_batch=1)
        a = b.submit([0] * 32)
        self.assertTrue(e.started.wait(2))
        c = b.submit([1] * 32)
        b.begin_shutdown()
        with self.assertRaises(RuntimeError):
            c.result(1)
        e.release.set()
        a.result(2)
        _, m = read_metrics(base)
        self.assertEqual(m["shutdown_discarded_total"], 1)
        self.assertEqual(m["ready"], 0)
        self.invariants(m, idle=True)

    def test_native_checkpoint_http_concurrent_scrapes(self):
        with tempfile.TemporaryDirectory() as temp:
            raw = encode_checkpoint(weights(1))
            p = Path(temp) / "model.idr"
            p.write_bytes(raw)
            digest = hashlib.sha256(raw).hexdigest()
            engine = Engine(BINARY, BACKEND, ARENA_BYTES)
            try:
                engine.load_checkpoint(load_checkpoint(p, digest))
                b = Batcher(engine, None, max_batch=8, wait_ms=3, model_sha256=digest)
            except BaseException:
                engine.close()
                raise
            base = self.serve(b)
            first, m = read_metrics(base)
            self.invariants(m, idle=True)
            self.assertNotIn(digest, first)
            self.assertEqual(m["ready"], 1)
            with concurrent.futures.ThreadPoolExecutor(max_workers=10) as pool:
                for offset in range(0, 64, 8):
                    futures = [pool.submit(request, base, "/infer", {"features": features(i)})
                               for i in range(offset, offset + 8)]
                    scrape = pool.submit(read_metrics, base)
                    self.invariants(scrape.result(10)[1])
                    for i, f in enumerate(futures, offset):
                        status, result = f.result(10)
                        self.assertEqual(status, 200)
                        self.assertEqual(result["model_sha256"], digest)
                        for a, z in zip(result["logits"], reference(weights(1), features(i))):
                            self.assertTrue(math.isclose(a, z, rel_tol=2e-5, abs_tol=2e-5))
            final, m = read_metrics(base)
            self.assertNotIn(digest, final)
            self.assertEqual(m["completed_requests_total"], 64)
            self.assertEqual(m["accepted_requests_total"], 64)
            self.invariants(m, idle=True)
            # Optional standards-compliant parser in environments that supply it.
            try:
                from prometheus_client.parser import text_string_to_metric_families
            except ImportError:
                print("Optional prometheus_client parser unavailable; structural checks ran")
            else:
                self.assertGreaterEqual(len(list(text_string_to_metric_families(final))), 19)
            print("PASS native HTTP rows=64 backend=" + BACKEND)


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("--binary", required=True)
    parser.add_argument("--backend", choices=["cpu", "cuda"], required=True)
    args = parser.parse_args()
    BINARY, BACKEND = str(Path(args.binary).resolve()), args.backend
    unittest.main(argv=[__file__], verbosity=2)
