"""Bounded HTTP model-serving prototype; loopback unless explicitly enabled."""
import argparse
import concurrent.futures
from collections import deque
from dataclasses import dataclass
import http.server
import json
import math
import os
import queue
import select
import signal
import subprocess
import threading
import time

from checkpoint import load_checkpoint
from metrics import Histogram, render

INPUTS, OUTPUTS, MAX_BATCH = 32, 8, 32
ARENA_BYTES = 23840
MAX_BODY = 4096
ENGINE_TIMEOUT = 10
MAX_DEADLINE_MS = 15000


def validate_input(values):
    if not isinstance(values, list) or len(values) != INPUTS:
        raise ValueError("expected 32 features")
    for value in values:
        if type(value) not in (int, float) or not -16 <= value <= 16:
            raise ValueError("features must be finite numbers within [-16,16]")
    return [float(v) for v in values]


class Engine:
    def __init__(self, binary, backend, budget):
        self.process = subprocess.Popen([str(binary), backend, str(budget)],
                                        stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                                        bufsize=0)
        self.rx = bytearray()
        os.set_blocking(self.process.stdin.fileno(), False)
        os.set_blocking(self.process.stdout.fileno(), False)
        try:
            if self._read(time.monotonic() + ENGINE_TIMEOUT) != f"READY {backend} {ARENA_BYTES}":
                raise RuntimeError("unexpected engine identity")
        except BaseException:
            self.close()
            raise

    def _read(self, deadline):
        fd = self.process.stdout.fileno()
        while b"\n" not in self.rx:
            remaining = deadline - time.monotonic()
            if remaining <= 0 or not select.select([fd], [], [], remaining)[0]:
                raise TimeoutError("engine read timeout")
            block = os.read(fd, 4096)
            if not block:
                raise RuntimeError("engine closed")
            self.rx.extend(block)
            if len(self.rx) > 32768:
                raise RuntimeError("oversized engine reply")
        line, _, rest = self.rx.partition(b"\n")
        self.rx = bytearray(rest)
        return line.decode("ascii")

    def exchange(self, line):
        raw = memoryview((line + "\n").encode("ascii"))
        fd = self.process.stdin.fileno()
        deadline = time.monotonic() + ENGINE_TIMEOUT
        while raw:
            remaining = deadline - time.monotonic()
            if remaining <= 0 or not select.select([], [fd], [], remaining)[1]:
                raise TimeoutError("engine write timeout")
            raw = raw[os.write(fd, raw):]
        return self._read(deadline)

    def load(self, seed):
        if self.exchange(f"LOAD {seed}") != f"OK {seed}":
            raise RuntimeError("model load rejected")

    def load_checkpoint(self, checkpoint):
        if self.exchange("LOAD_CHECKPOINT " + checkpoint.payload.hex()) != "OK CHECKPOINT":
            raise RuntimeError("checkpoint load rejected")

    def run(self, rows):
        reply = self.exchange("RUN " + str(len(rows)) + " " +
                              " ".join(format(v, ".9g") for row in rows for v in row)).split()
        if reply[:2] != ["OK", str(len(rows))] or len(reply) != 2 + len(rows) * OUTPUTS:
            raise RuntimeError("invalid inference response")
        values = list(map(float, reply[2:]))
        if not all(map(math.isfinite, values)):
            raise RuntimeError("nonfinite inference response")
        return [values[i:i + OUTPUTS] for i in range(0, len(values), OUTPUTS)]

    def alive(self):
        return self.process.poll() is None

    def close(self):
        if self.process.poll() is None:
            self.process.kill()
        self.process.wait(timeout=5)
        self.process.stdin.close()
        self.process.stdout.close()


class DeadlineExceeded(TimeoutError):
    """The admission-relative service deadline elapsed."""


class RequestFuture(concurrent.futures.Future):
    def __init__(self, deadline):
        super().__init__()
        self.deadline = deadline


@dataclass(frozen=True)
class Pending:
    row: list
    admitted: float
    future: RequestFuture


class Batcher:
    """Single-engine FIFO; pending capacity excludes at most max_batch active rows."""
    def __init__(self, engine, seed, capacity=64, max_batch=8, wait_ms=5, *,
                 model_sha256=None, deadline_ms=MAX_DEADLINE_MS):
        if not 1 <= capacity <= 256 or not 1 <= max_batch <= MAX_BATCH or not 0 <= wait_ms <= 50:
            raise ValueError("invalid limits")
        if type(deadline_ms) is not int or not 1 <= deadline_ms <= MAX_DEADLINE_MS:
            raise ValueError("invalid deadline")
        self.engine = engine
        self.identity = ({"model_seed": seed} if model_sha256 is None else
                         {"model_sha256": model_sha256})
        self.capacity = capacity
        self.max_batch = max_batch
        self.wait = wait_ms / 1000
        self.deadline_ms = deadline_ms
        self.pending = deque()
        self.cv = threading.Condition()
        self.closed = False
        self.failed = False
        self.in_flight = 0
        self.stats = {"requests": 0, "accepted": 0, "dispatched": 0,
                      "batches": 0, "max_batch": 0, "rejected": 0,
                      "expired_before_dispatch": 0, "expired_after_dispatch": 0,
                      "failed_requests": 0, "cancelled": 0, "shutdown_discarded": 0,
                      "queue_us_total": 0, "queue_us_max": 0, "engine_us_total": 0}
        self.batch_sizes = [0] * (max_batch + 1)
        self.histograms = {key: Histogram() for key in ("queue", "engine", "success")}
        self.thread = threading.Thread(target=self._run, name="inference-batcher")
        self.thread.start()

    def _available(self):
        # Called with the condition held; probes consume no slot.
        return not (self.closed or self.failed) and self.engine.alive()

    def _prune(self, now):
        """Under cv: remove cancelled and stale queued requests, free slots."""
        live, expired = deque(), []
        for req in self.pending:
            if req.future.cancelled():
                self.stats["cancelled"] += 1
            elif req.future.deadline <= now:
                if req.future.set_running_or_notify_cancel():
                    self.stats["expired_before_dispatch"] += 1
                    expired.append(req.future)
                else:
                    self.stats["cancelled"] += 1
            else:
                live.append(req)
        self.pending = live
        return expired

    @staticmethod
    def _reject(futures, error):
        # Future callbacks may call back into the batcher; never run them under cv.
        for future in futures:
            future.set_exception(error)

    def submit(self, values, deadline_ms=None):
        row = validate_input(values)
        limit = self.deadline_ms if deadline_ms is None else deadline_ms
        if type(limit) is not int or not 1 <= limit <= self.deadline_ms:
            raise ValueError("invalid deadline")
        expired = []
        try:
            with self.cv:
                if not self._available():
                    raise RuntimeError("service unavailable")
                now = time.monotonic()
                expired = self._prune(now)
                if len(self.pending) >= self.capacity:
                    self.stats["rejected"] += 1
                    raise queue.Full
                future = RequestFuture(now + limit / 1000)
                self.pending.append(Pending(row, now, future))
                self.stats["accepted"] += 1
                self.cv.notify()
        finally:
            self._reject(expired, DeadlineExceeded("expired before dispatch"))
        return future

    def _snapshot_locked(self):
        return {**self.stats, "ready": self._available(),
                "pending": len(self.pending), "in_flight": self.in_flight,
                "capacity": self.capacity, "batch_limit": self.max_batch,
                "wait_ms": round(self.wait * 1000), "deadline_ms": self.deadline_ms,
                "batch_sizes": self.batch_sizes[1:], **self.identity}

    def snapshot(self):
        with self.cv:
            return self._snapshot_locked()

    def prometheus(self):
        with self.cv:
            stats = self._snapshot_locked()
            histograms = {key: value.snapshot() for key, value in self.histograms.items()}
        return render(stats, histograms)

    def _drain(self, counter):
        """Under cv: remove queued requests and classify their terminal outcomes."""
        futures = []
        while self.pending:
            req = self.pending.popleft()
            if req.future.set_running_or_notify_cancel():
                self.stats[counter] += 1
                futures.append(req.future)
            else:
                self.stats["cancelled"] += 1
        return futures

    def _run(self):
        while True:
            batch = []
            with self.cv:
                if self.closed:
                    return
                now = time.monotonic()
                expired = self._prune(now)
                if not expired:
                    if not self.pending:
                        self.cv.wait()
                        continue
                    candidates = list(self.pending)[:self.max_batch]
                    # Waiting is measured from oldest admission, not dequeue.
                    # A deadline inside the collection window forces immediate
                    # dispatch; never intentionally wait until expiry.
                    cutoff = candidates[0].admitted + self.wait
                    urgent = any(req.future.deadline <= cutoff for req in candidates)
                    if len(candidates) < self.max_batch and now < cutoff and not urgent:
                        self.cv.wait(cutoff - now)
                        continue
                    for _ in candidates:
                        req = self.pending.popleft()
                        if req.future.set_running_or_notify_cancel():
                            batch.append(req)
                        else:
                            self.stats["cancelled"] += 1
                    if batch:
                        self.in_flight = len(batch)
                        self.stats["dispatched"] += len(batch)
                        self.stats["batches"] += 1
                        self.stats["max_batch"] = max(self.stats["max_batch"], len(batch))
                        self.batch_sizes[len(batch)] += 1
                        waits = [int((now - req.admitted) * 1e6) for req in batch]
                        for wait_us in waits:
                            self.histograms["queue"].observe(wait_us)
                        self.stats["queue_us_total"] += sum(waits)
                        self.stats["queue_us_max"] = max(self.stats["queue_us_max"], max(waits))
            self._reject(expired, DeadlineExceeded("expired before dispatch"))
            if not batch:
                continue
            start = time.monotonic()
            try:
                results = self.engine.run([req.row for req in batch])
                if len(results) != len(batch):
                    raise RuntimeError("engine result count mismatch")
            except Exception as exc:
                with self.cv:
                    self.failed = True
                    self.in_flight = 0
                    self.stats["failed_requests"] += len(batch)
                    elapsed = int((time.monotonic() - start) * 1e6)
                    self.stats["engine_us_total"] += elapsed
                    self.histograms["engine"].observe(elapsed)
                    queued = self._drain("failed_requests")
                self._reject([req.future for req in batch], RuntimeError("engine failure: " + str(exc)))
                self._reject(queued, RuntimeError("service unavailable"))
                return
            finished = time.monotonic()
            with self.cv:
                self.in_flight = 0
                elapsed = int((finished - start) * 1e6)
                self.stats["engine_us_total"] += elapsed
                self.histograms["engine"].observe(elapsed)
                late = [req.future.deadline <= finished for req in batch]
                self.stats["expired_after_dispatch"] += sum(late)
                self.stats["requests"] += len(batch) - sum(late)
                for req, is_late in zip(batch, late):
                    if not is_late:
                        self.histograms["success"].observe(int((finished - req.admitted) * 1e6))
            for req, result, is_late in zip(batch, results, late):
                if is_late:
                    req.future.set_exception(DeadlineExceeded("expired during execution"))
                else:
                    req.future.set_result({"logits": result, **self.identity,
                                           "batch_size": len(batch)})

    def begin_shutdown(self):
        # Reject queued work, wake an idle/collecting worker, allow only the
        # already-dispatched native call to finish. No CUDA preemption.
        with self.cv:
            self.closed = True
            queued = self._drain("shutdown_discarded")
            self.cv.notify_all()
        self._reject(queued, RuntimeError("service shutting down"))

    def close(self):
        self.begin_shutdown()
        self.thread.join()
        self.engine.close()


class Server(http.server.ThreadingHTTPServer):
    daemon_threads = False
    request_queue_size = 64

    def __init__(self, address, batcher):
        self.batcher = batcher
        self.slots = threading.BoundedSemaphore(64)
        super().__init__(address, Handler)

    def process_request(self, request, client_address):
        if not self.slots.acquire(blocking=False):
            self.shutdown_request(request)
            return
        try:
            super().process_request(request, client_address)
        except BaseException:
            self.slots.release()
            raise

    def process_request_thread(self, request, client_address):
        try:
            super().process_request_thread(request, client_address)
        finally:
            self.slots.release()


class Handler(http.server.BaseHTTPRequestHandler):
    def setup(self):
        self.request.settimeout(5)
        super().setup()

    def respond(self, status, obj):
        data = json.dumps(obj, allow_nan=False, separators=(",", ":")).encode()
        self.respond_bytes(status, data, "application/json")

    def respond_bytes(self, status, data, content_type):
        self.send_response(status)
        self.send_header("Content-Type", content_type)
        self.send_header("Content-Length", str(len(data)))
        self.send_header("Connection", "close")
        self.end_headers()
        self.wfile.write(data)

    def do_GET(self):
        if self.path == "/health":
            status = self.server.batcher.snapshot()
            self.respond(200 if status["ready"] else 503, status)
        elif self.path == "/metrics":
            self.respond_bytes(200, self.server.batcher.prometheus().encode("ascii"),
                               "text/plain; version=0.0.4; charset=utf-8")
        else:
            self.respond(404, {"error": "not found"})

    def do_POST(self):
        if self.path != "/infer":
            self.respond(404, {"error": "not found"})
            return
        try:
            length = int(self.headers.get("Content-Length", "0"))
            if self.headers.get("Transfer-Encoding") or not 1 <= length <= MAX_BODY:
                raise ValueError("invalid body size")
            payload = json.loads(self.rfile.read(length))
            if (not isinstance(payload, dict) or
                    set(payload) not in ({"features"}, {"features", "deadline_ms"})):
                raise ValueError("expected features")
            if "deadline_ms" in payload and type(payload["deadline_ms"]) is not int:
                raise ValueError("invalid deadline")
            future = self.server.batcher.submit(payload["features"], payload.get("deadline_ms"))
        except (ValueError, TypeError, OverflowError, RecursionError):
            self.respond(400, {"error": "invalid request"})
            return
        except queue.Full:
            self.respond(429, {"error": "queue full"})
            return
        except (RuntimeError, OSError):
            self.respond(503, {"error": "service unavailable"})
            return
        try:
            result = future.result(timeout=max(0, future.deadline - time.monotonic()))
        except (DeadlineExceeded, concurrent.futures.TimeoutError):
            self.respond(504, {"error": "deadline exceeded"})
            return
        except Exception:
            self.respond(503, {"error": "inference failed"})
            return
        self.respond(200, result)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--binary", default="build/idr-inference")
    parser.add_argument("--backend", choices=["cpu", "cuda"], default="cpu")
    parser.add_argument("--budget", type=int, default=ARENA_BYTES)
    model = parser.add_mutually_exclusive_group()
    model.add_argument("--seed", type=int)
    model.add_argument("--checkpoint")
    parser.add_argument("--checkpoint-sha256")
    parser.add_argument("--port", type=int, default=8081)
    parser.add_argument("--listen-address", choices=["127.0.0.1", "0.0.0.0"],
                        default="127.0.0.1",
                        help="non-loopback serving requires an explicit pinned checkpoint")
    parser.add_argument("--capacity", type=int, default=64)
    parser.add_argument("--max-batch", type=int, default=8)
    parser.add_argument("--wait-ms", type=int, default=5)
    parser.add_argument("--deadline-ms", type=int, default=MAX_DEADLINE_MS,
                        help="default and maximum admission-relative request deadline")
    args = parser.parse_args()
    if (args.checkpoint is None) != (args.checkpoint_sha256 is None):
        parser.error("--checkpoint and --checkpoint-sha256 must be provided together")
    if args.listen_address != "127.0.0.1" and args.checkpoint is None:
        parser.error("non-loopback serving requires a pinned checkpoint")
    seed = 42 if args.seed is None else args.seed
    if not 0 <= seed <= 0xffffffff:
        parser.error("seed outside uint32 range")
    # Verify artifact before spawning or allocating the engine; never fall
    # back to generated weights if verification or device admission fails.
    checkpoint = (load_checkpoint(args.checkpoint, args.checkpoint_sha256)
                  if args.checkpoint is not None else None)
    engine = Engine(args.binary, args.backend, args.budget)
    try:
        if checkpoint:
            engine.load_checkpoint(checkpoint)
        else:
            engine.load(seed)
        batcher = Batcher(engine, seed, args.capacity, args.max_batch, args.wait_ms,
                          model_sha256=checkpoint.sha256 if checkpoint else None,
                          deadline_ms=args.deadline_ms)
    except BaseException:
        engine.close()
        raise
    try:
        with Server((args.listen_address, args.port), batcher) as server:
            # A signal handler must not call shutdown() from serve_forever's
            # thread. Signal only; let a separate thread close admission and
            # stop HTTP service while the active inference finishes.
            stopping = threading.Event()

            def handle_signal(signum, frame):
                stopping.set()

            def stop_server():
                stopping.wait()
                batcher.begin_shutdown()
                server.shutdown()

            previous = {sig: signal.signal(sig, handle_signal)
                        for sig in (signal.SIGTERM, signal.SIGINT)}
            stopper = threading.Thread(target=stop_server, daemon=True)
            stopper.start()
            try:
                print(f"READY HTTP {args.listen_address}:{server.server_port} backend={args.backend}",
                      flush=True)
                server.serve_forever()
            finally:
                stopping.set()
                stopper.join()
                for sig, handler in previous.items():
                    signal.signal(sig, handler)
    except KeyboardInterrupt:
        pass
    finally:
        batcher.close()


if __name__ == "__main__":
    main()
