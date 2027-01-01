"""Checkpoint-specific tests. Run the same suite on CPU and physical CUDA."""
import argparse
import concurrent.futures
import hashlib
import json
import math
from pathlib import Path
import struct
import subprocess
import tempfile
import threading
import unittest
import urllib.request

from checkpoint import (MAGIC, FILE_BYTES, WEIGHT_COUNT, encode_checkpoint,
                        load_checkpoint)
from service import ARENA_BYTES, Batcher, Engine, Server
from test_inference import features

BINARY = BACKEND = ""


def weights(offset):
    # Deliberately independent of the engine's LCG; exact binary fractions.
    return [((i * 29 + offset * 17) % 101 - 50) / 128
            for i in range(WEIGHT_COUNT)]


def reference(w, row):
    h = [max(0, math.fsum(w[j * 32 + k] * row[k] for k in range(32))
             + w[2048 + j]) for j in range(64)]
    return [math.fsum(w[2112 + j * 64 + k] * h[k] for k in range(64))
            + w[2624 + j] for j in range(8)]


class CheckpointTests(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.path = Path(self.tmp.name) / "model.idr"
        self.raw = encode_checkpoint(weights(1))
        self.digest = hashlib.sha256(self.raw).hexdigest()
        self.path.write_bytes(self.raw)

    def engine(self, budget=ARENA_BYTES):
        engine = Engine(BINARY, BACKEND, budget)
        self.addCleanup(engine.close)
        return engine

    def assert_row(self, row, expected):
        self.assertEqual(len(row), 8)
        for a, b in zip(row, expected):
            self.assertTrue(math.isclose(a, b, rel_tol=2e-5, abs_tol=2e-5),
                            (a, b))

    def test_format_digest_and_single_snapshot(self):
        self.assertEqual(len(self.raw), FILE_BYTES)
        checkpoint = load_checkpoint(self.path, self.digest)
        self.assertEqual(checkpoint.payload, self.raw[len(MAGIC):])
        for raw in (self.raw[:-1], self.raw + b"x", b"BADMAGIC" + self.raw[len(MAGIC):],
                    MAGIC + struct.pack("<f", math.nan) + self.raw[len(MAGIC)+4:],
                    MAGIC + struct.pack("<f", math.inf) + self.raw[len(MAGIC)+4:],
                    MAGIC + struct.pack("<f", 4.01) + self.raw[len(MAGIC)+4:]):
            self.path.write_bytes(raw)
            with self.assertRaises(ValueError):
                load_checkpoint(self.path, hashlib.sha256(raw).hexdigest())
        self.path.write_bytes(self.raw)
        for digest in ("0" * 64, self.digest.upper(), "abc"):
            with self.assertRaises(ValueError):
                load_checkpoint(self.path, digest)
        # A file replaced after validation cannot change the admitted bytes.
        self.path.write_bytes(encode_checkpoint(weights(2)))
        engine = self.engine()
        engine.load_checkpoint(checkpoint)
        self.assert_row(engine.run([features(1)])[0], reference(weights(1), features(1)))

    def test_converter(self):
        src = Path(self.tmp.name) / "weights.json"
        dst = Path(self.tmp.name) / "converted.idr"
        src.write_text(json.dumps(weights(1)))
        args = ["python3", str(Path(__file__).with_name("checkpoint.py")),
                "--weights-json", str(src), "--output", str(dst)]
        result = subprocess.run(args, capture_output=True, text=True, timeout=10)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(result.stdout.strip(), self.digest)
        self.assertEqual(dst.read_bytes(), self.raw)
        self.assertNotEqual(subprocess.run(args, capture_output=True, timeout=10).returncode, 0)
        for item in ([0] * 2631, [True] * 2632, [float("nan")] * 2632, [5] * 2632):
            with self.assertRaises(ValueError):
                encode_checkpoint(item)

    def test_native_protocol_and_independent_numerics(self):
        engine = self.engine()
        self.assertEqual(engine.exchange("RUN 1"), "ERR not_loaded")
        valid = self.raw[len(MAGIC):].hex()
        for command in ("LOAD_CHECKPOINT", "LOAD_CHECKPOINT " + valid[:-1],
                        "LOAD_CHECKPOINT g" + valid[1:],
                        "LOAD_CHECKPOINT " + valid + " extra",
                        "LOAD_CHECKPOINT " + struct.pack("<f", math.nan).hex() + valid[8:],
                        "LOAD_CHECKPOINT " + struct.pack("<f", 5).hex() + valid[8:]):
            self.assertEqual(engine.exchange(command), "ERR checkpoint")
            self.assertEqual(engine.exchange("RUN 1"), "ERR not_loaded")
        for offset in (1, 2):
            w = weights(offset)
            raw = encode_checkpoint(w)
            self.path.write_bytes(raw)
            engine.load_checkpoint(load_checkpoint(self.path, hashlib.sha256(raw).hexdigest()))
            self.assertEqual(engine.exchange("LOAD_CHECKPOINT " + valid), "ERR loaded")
            self.assertEqual(engine.exchange("LOAD 42"), "ERR loaded")
            for n in (1, 2, 8, 32):
                rows = [features(i + offset) for i in range(n)]
                actual = engine.run(rows)
                for row, got in zip(rows, actual):
                    self.assert_row(got, reference(w, row))
                self.assertEqual(actual, engine.run(rows))
            self.assertEqual(engine.exchange("UNLOAD"), "OK")
        engine.load(42)
        self.assertEqual(len(engine.run([features(0)])), 1)
        print("PASS 86 independently checked checkpoint rows and deterministic repeats")

    def test_checkpoint_budget(self):
        if BACKEND == "cuda":
            engine = self.engine(ARENA_BYTES - 1)
            self.assertEqual(engine.exchange("LOAD_CHECKPOINT " + self.raw[len(MAGIC):].hex()),
                             "ERR budget")
            self.assertEqual(engine.exchange("RUN 1"), "ERR not_loaded")
        # Both backends accept the exact budget.
        exact = self.engine()
        exact.load_checkpoint(load_checkpoint(self.path, self.digest))
        self.assert_row(exact.run([features(1)])[0], reference(weights(1), features(1)))

    def test_http_identity_and_batched_logits(self):
        engine = self.engine()
        engine.load_checkpoint(load_checkpoint(self.path, self.digest))
        batcher = Batcher(engine, 42, max_batch=8, wait_ms=20, model_sha256=self.digest)
        self.addCleanup(batcher.close)
        with Server(("127.0.0.1", 0), batcher) as server:
            thread = threading.Thread(target=server.serve_forever)
            thread.start()
            try:
                url = f"http://127.0.0.1:{server.server_port}"
                def request(i):
                    req = urllib.request.Request(url + "/infer",
                        json.dumps({"features": features(i)}).encode(),
                        {"Content-Type": "application/json"})
                    with urllib.request.urlopen(req, timeout=15) as response:
                        return json.load(response)
                with concurrent.futures.ThreadPoolExecutor(max_workers=8) as pool:
                    replies = list(pool.map(request, range(32)))
                for i, reply in enumerate(replies):
                    self.assertEqual(reply["model_sha256"], self.digest)
                    self.assertNotIn("model_seed", reply)
                    self.assert_row(reply["logits"], reference(weights(1), features(i)))
                with urllib.request.urlopen(url + "/health", timeout=5) as response:
                    health = json.load(response)
                self.assertEqual(health["model_sha256"], self.digest)
                self.assertNotIn("model_seed", health)
                self.assertEqual(health["requests"], 32)
                self.assertTrue(health["ready"])
                print("PASS 32 independently checked HTTP checkpoint requests with digest identity")
            finally:
                server.shutdown()
                thread.join()

    def test_cli_fail_closed_before_engine_start(self):
        service = str(Path(__file__).with_name("service.py"))
        args = ["python3", service, "--binary", "/nonexistent/idr-engine", "--backend", BACKEND,
                "--checkpoint", str(self.path)]
        empty = subprocess.run(args[:-1] + ["", "--checkpoint-sha256", ""],
                               capture_output=True, text=True, timeout=10)
        self.assertNotEqual(empty.returncode, 0)
        self.assertIn("SHA-256", empty.stderr)
        self.assertNotIn("FileNotFoundError", empty.stderr)
        for extra, expected in (([], "must be provided together"),
                                (["--checkpoint-sha256", "0"*64], "SHA-256 mismatch"),
                                (["--checkpoint-sha256", self.digest, "--seed", "42"],
                                 "not allowed with argument")):
            result = subprocess.run(args + extra, capture_output=True, text=True, timeout=10)
            self.assertNotEqual(result.returncode, 0)
            self.assertIn(expected, result.stderr)
            self.assertNotIn("FileNotFoundError", result.stderr)
            self.assertNotIn("READY HTTP", result.stdout)


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("--binary", required=True)
    parser.add_argument("--backend", choices=["cpu", "cuda"], required=True)
    args = parser.parse_args()
    BINARY, BACKEND = args.binary, args.backend
    unittest.main(argv=[__file__], verbosity=2)
