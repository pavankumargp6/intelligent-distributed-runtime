"""Bounded HTTP model-serving prototype; loopback unless explicitly enabled."""
import argparse
import concurrent.futures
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

INPUTS, OUTPUTS, MAX_BATCH = 32, 8, 32
ARENA_BYTES = 23840
MAX_BODY = 4096
ENGINE_TIMEOUT = 10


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


class Batcher:
    def __init__(self, engine, seed, capacity=64, max_batch=8, wait_ms=5, *,
                 model_sha256=None):
        if not 1 <= capacity <= 256 or not 1 <= max_batch <= MAX_BATCH or not 0 <= wait_ms <= 50:
            raise ValueError("invalid limits")
        self.engine = engine
        self.identity = ({"model_seed": seed} if model_sha256 is None else
                         {"model_sha256": model_sha256})
        self.capacity = capacity
        self.max_batch = max_batch
        self.wait = wait_ms / 1000
        self.pending = queue.Queue(capacity)
        self.lock = threading.Lock()
        self.closed = False
        self.failed = False
        self.stop = threading.Event()
        self.stats = {"requests": 0, "batches": 0, "max_batch": 0, "rejected": 0}
        self.thread = threading.Thread(target=self._run, name="inference-batcher")
        self.thread.start()

    def _available(self):
        # Called with the lock held. Detect an idle native-child exit as well
        # as failures observed during inference. No probe consumes a batch slot.
        return not (self.closed or self.failed) and self.engine.alive()

    def submit(self, values):
        row = validate_input(values)
        future = concurrent.futures.Future()
        with self.lock:
            if not self._available():
                raise RuntimeError("service unavailable")
            try:
                self.pending.put_nowait((row, future))
            except queue.Full:
                self.stats["rejected"] += 1
                raise
        return future

    def snapshot(self):
        with self.lock:
            return {**self.stats, "ready": self._available(),
                    "pending": self.pending.qsize(), **self.identity}

    def _run(self):
        while not self.stop.is_set() or not self.pending.empty():
            try:
                first = self.pending.get(timeout=0.05)
            except queue.Empty:
                continue
            batch = [first]
            deadline = time.monotonic() + self.wait
            while len(batch) < self.max_batch:
                try:
                    batch.append(self.pending.get(timeout=max(0, deadline - time.monotonic())))
                except queue.Empty:
                    break
            try:
                results = self.engine.run([row for row, _ in batch])
                if len(results) != len(batch):
                    raise RuntimeError("engine result count mismatch")
            except Exception as exc:
                with self.lock:
                    self.failed = True
                for _, future in batch:
                    future.set_exception(exc)
                while True:
                    try:
                        _, future = self.pending.get_nowait()
                    except queue.Empty:
                        break
                    future.set_exception(RuntimeError("service unavailable"))
                return
            with self.lock:
                self.stats["requests"] += len(batch)
                self.stats["batches"] += 1
                self.stats["max_batch"] = max(self.stats["max_batch"], len(batch))
            for (_, future), result in zip(batch, results):
                future.set_result({"logits": result, **self.identity,
                                   "batch_size": len(batch)})

    def begin_shutdown(self):
        # Stop admission immediately, discard queued (not yet executing) work.
        # At most the batch already taken by the worker can finish.
        with self.lock:
            self.closed = True
            self.stop.set()
            while True:
                try:
                    _, future = self.pending.get_nowait()
                except queue.Empty:
                    break
                future.set_exception(RuntimeError("service shutting down"))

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
        self.send_response(status)
        self.send_header("Content-Type", "application/json")
        self.send_header("Content-Length", str(len(data)))
        self.send_header("Connection", "close")
        self.end_headers()
        self.wfile.write(data)

    def do_GET(self):
        if self.path == "/health":
            status = self.server.batcher.snapshot()
            self.respond(200 if status["ready"] else 503, status)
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
            if not isinstance(payload, dict) or set(payload) != {"features"}:
                raise ValueError("expected features")
            future = self.server.batcher.submit(payload["features"])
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
            result = future.result(timeout=15)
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
                          model_sha256=checkpoint.sha256 if checkpoint else None)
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
