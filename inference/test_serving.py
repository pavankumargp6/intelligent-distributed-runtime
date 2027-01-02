"""Physical/native service lifecycle checks; no Kubernetes claims."""
import argparse
import base64
import hashlib
import json
import math
import os
from pathlib import Path
import re
import select
import signal
import subprocess
import tempfile
import threading
import time
import unittest
import urllib.error
import urllib.request

from checkpoint import encode_checkpoint
from checkpoint_configmap import manifest
from service import Batcher
from test_checkpoint import features, reference, weights

BINARY = BACKEND = ""
SERVICE = str(Path(__file__).with_name("service.py"))


def request(base, path, body=None):
    req = urllib.request.Request(base + path, None if body is None else json.dumps(body).encode(),
                                 {"Content-Type": "application/json"})
    with urllib.request.urlopen(req, timeout=5) as reply:
        return json.load(reply)


class ServingTests(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.raw = encode_checkpoint(weights(1))
        self.path = Path(self.tmp.name) / "model.idr"
        self.path.write_bytes(self.raw)
        self.digest = hashlib.sha256(self.raw).hexdigest()

    def args(self, *extra):
        return ["python3", SERVICE, "--binary", BINARY, "--backend", BACKEND,
                "--port", "0", *extra]

    def pinned(self):
        return ["--checkpoint", str(self.path), "--checkpoint-sha256", self.digest]

    def start(self, *extra):
        proc = subprocess.Popen(self.args(*extra), stdout=subprocess.PIPE,
                                stderr=subprocess.PIPE, text=True)
        def cleanup():
            if proc.poll() is None:
                proc.terminate()
                try:
                    proc.wait(timeout=20)
                except subprocess.TimeoutExpired:
                    proc.kill()
                    proc.wait(timeout=5)
            proc.stdout.close()
            proc.stderr.close()
        self.addCleanup(cleanup)
        self.assertTrue(select.select([proc.stdout], [], [], 15)[0], "startup timeout")
        line = proc.stdout.readline().strip()
        self.assertRegex(line, r"^READY HTTP (127\.0\.0\.1|0\.0\.0\.0):[0-9]+ backend=" + BACKEND + "$")
        address, port = re.search(r"HTTP ([\d.]+):(\d+)", line).groups()
        return proc, address, f"http://127.0.0.1:{port}"

    def child(self, proc):
        # Linux native subprocess PID, not a simulated failure.
        pids = []
        for status in Path("/proc").glob("[0-9]*/status"):
            try:
                parent = re.search(r"^PPid:\s+(\d+)$", status.read_text(), re.M)
            except (FileNotFoundError, PermissionError, ProcessLookupError):
                continue
            if parent and int(parent.group(1)) == proc.pid:
                pids.append(int(status.parent.name))
        self.assertEqual(len(pids), 1, pids)
        return pids[0]

    def test_configmap_exact_immutable_snapshot(self):
        obj = manifest(self.path, self.digest, "model-a")
        self.assertEqual(obj["kind"], "ConfigMap")
        self.assertIs(obj["immutable"], True)
        self.assertEqual(base64.b64decode(obj["binaryData"]["model.idr"]), self.raw)
        self.assertEqual(obj["metadata"]["annotations"]["idr.example/model-sha256"], self.digest)
        for name in ("", "a.b", "A", "-x", "x" * 64):
            with self.assertRaises(ValueError):
                manifest(self.path, self.digest, name)
        self.path.write_bytes(encode_checkpoint(weights(2)))
        with self.assertRaises(ValueError):
            manifest(self.path, self.digest, "model-a")

    def test_network_binding_requires_checkpoint_and_fails_closed(self):
        for args in (self.args("--listen-address", "0.0.0.0", "--seed", "42"),
                     self.args("--listen-address", "0.0.0.0", "--checkpoint", str(self.path),
                               "--checkpoint-sha256", "0" * 64)):
            completed = subprocess.run(args, capture_output=True, timeout=10)
            self.assertNotEqual(completed.returncode, 0)
            self.assertNotIn(b"READY HTTP", completed.stdout)
        default = self.start("--seed", "42")
        self.assertEqual(default[1], "127.0.0.1")
        self.assertEqual(request(default[2], "/health")["model_seed"], 42)

    def test_pinned_nonloopback_inference_and_sigterm(self):
        proc, address, base = self.start("--listen-address", "0.0.0.0", *self.pinned())
        self.assertEqual(address, "0.0.0.0")
        health = request(base, "/health")
        self.assertTrue(health["ready"])
        self.assertEqual(health["model_sha256"], self.digest)
        for i in range(8):
            row = features(i)
            result = request(base, "/infer", {"features": row})
            self.assertEqual(result["model_sha256"], self.digest)
            self.assertEqual(len(result["logits"]), 8)
            for a, b in zip(result["logits"], reference(weights(1), row)):
                self.assertTrue(math.isclose(a, b, rel_tol=2e-5, abs_tol=2e-5))
        child = self.child(proc)
        proc.terminate()
        self.assertEqual(proc.wait(timeout=20), 0)
        self.assertFalse(Path(f"/proc/{child}").exists(), "child not reaped")
        print("PASS eight independent rows, pinned network bind and SIGTERM child cleanup")

    def test_idle_native_child_failure_readiness(self):
        proc, _, base = self.start(*self.pinned())
        self.assertTrue(request(base, "/health")["ready"])
        os.kill(self.child(proc), signal.SIGKILL)
        deadline = time.monotonic() + 5
        while True:
            try:
                request(base, "/health")
            except urllib.error.HTTPError as error:
                self.assertEqual(error.code, 503)
                self.assertFalse(json.load(error)["ready"])
                break
            self.assertLess(time.monotonic(), deadline)
            time.sleep(0.05)
        with self.assertRaises(urllib.error.HTTPError) as error:
            request(base, "/infer", {"features": features(0)})
        self.assertEqual(error.exception.code, 503)
        self.assertIsNone(proc.poll(), "HTTP readiness tested before parent restart")
        print("PASS real idle native child death caused readiness/inference 503")

    def test_shutdown_rejects_new_and_queued_work(self):
        class Blocked:
            started = threading.Event()
            release = threading.Event()

            def alive(self):
                return True

            def run(self, rows):
                self.started.set()
                if not self.release.wait(5):
                    raise TimeoutError("test fixture")
                return [[0] * 8 for _ in rows]

            def close(self):
                self.release.set()

        engine = Blocked()
        batcher = Batcher(engine, 42, max_batch=1, wait_ms=0)
        self.addCleanup(batcher.close)
        first = batcher.submit([0] * 32)
        try:
            self.assertTrue(engine.started.wait(5))
            second = batcher.submit([0] * 32)
            batcher.begin_shutdown()
            self.assertFalse(batcher.snapshot()["ready"])
            with self.assertRaises(RuntimeError):
                batcher.submit([0] * 32)
            with self.assertRaises(RuntimeError):
                second.result(timeout=1)
        finally:
            engine.release.set()
        self.assertEqual(first.result(timeout=5)["logits"], [0] * 8)


if __name__ == "__main__":
    p = argparse.ArgumentParser()
    p.add_argument("--binary", required=True)
    p.add_argument("--backend", choices=["cpu", "cuda"], required=True)
    args = p.parse_args()
    BINARY, BACKEND = str(Path(args.binary).resolve()), args.backend
    unittest.main(argv=[__file__], verbosity=2)
