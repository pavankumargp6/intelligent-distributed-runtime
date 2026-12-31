#!/usr/bin/env python3
"""Deterministic Linux transport fault tests for the real polling worker.

No CUDA, container engine, forged ACKs or weakened authentication. The proxy
deliberately retains a stale TCP connection while the real coordinator restarts.
"""
import errno
import json
import os
from pathlib import Path
import re
import secrets
import select
import socket
import subprocess
import tempfile
import threading
import time

from phase7a_local_smoke import stop, wait_until

ROOT = Path(__file__).resolve().parents[1]
BUILD = ROOT / "build"
WORKLOAD = BUILD / "idr-workload"


class BlackholeProxy:
    """Transparent relay except for one intentionally blackholed connection."""

    def __init__(self, target):
        self.target = target
        self.listener = socket.socket()
        self.listener.bind(("127.0.0.1", 0))
        self.listener.listen()
        self.listener.settimeout(0.2)
        self.port = self.listener.getsockname()[1]
        self.shutdown = threading.Event()
        self.cut = threading.Event()
        self.dropped = threading.Event()
        self.old_closed = threading.Event()
        self.relays = []
        self.acceptor = threading.Thread(target=self.accept, daemon=True)
        self.acceptor.start()

    def accept(self):
        index = 0
        while not self.shutdown.is_set():
            try:
                client, _ = self.listener.accept()
            except socket.timeout:
                continue
            except OSError:
                return
            relay = threading.Thread(target=self.relay, args=(client, index), daemon=True)
            self.relays.append(relay)
            relay.start()
            index += 1

    def relay(self, client, index):
        with client:
            try:
                upstream = socket.create_connection(("127.0.0.1", self.target), timeout=1)
            except OSError:
                return
            with upstream:
                client.settimeout(0.2)
                upstream.settimeout(1)
                try:
                    while not self.shutdown.is_set():
                        if index == 0 and self.cut.is_set():
                            # Remove the backend, but never close or ACK the
                            # downstream socket. Bytes on it vanish until
                            # the worker abandons the connection itself.
                            upstream.close()
                            while not self.shutdown.is_set():
                                try:
                                    data = client.recv(8192)
                                except socket.timeout:
                                    continue
                                if not data:
                                    self.old_closed.set()
                                    return
                                self.dropped.set()
                            return
                        ready, _, _ = select.select([client, upstream], [], [], 0.1)
                        for source in ready:
                            data = source.recv(8192)
                            if not data:
                                return
                            (upstream if source is client else client).sendall(data)
                except (OSError, ValueError):
                    return

    def close(self):
        self.shutdown.set()
        self.listener.close()
        self.acceptor.join(timeout=2)
        for relay in self.relays:
            relay.join(timeout=2)


def make_env(directory, port):
    env = {k: v for k, v in os.environ.items() if not k.startswith("IDR_")}
    env.update(
        IDR_BIND_ADDR="127.0.0.1", IDR_PORT=str(port),
        IDR_COORDINATOR_PORT=str(port), IDR_COORDINATOR_HOST="127.0.0.1",
        IDR_METRICS_PORT="0", IDR_WAL_PATH=str(directory / "wal"),
        IDR_HA_ENABLED="0", IDR_INSECURE="0", IDR_ALLOWED_COMMANDS=str(WORKLOAD),
        IDR_CPU_WORKLOAD_BINARY=str(WORKLOAD), IDR_AGENT_INTERVAL_SECONDS="1",
        IDR_DRAIN_TIMEOUT_SECONDS="3",
        IDR_WORKER_SECRET=secrets.token_hex(32), IDR_CLIENT_SECRET=secrets.token_hex(32),
    )
    return env


def connect_timeout():
    # Linux permits one completed connection in a listen(0) accept queue.
    # Occupying that slot makes a later connect wait without a RST/FIN.
    # No unreachable external IP or firewall privilege is required.
    with tempfile.TemporaryDirectory(prefix="idr-connect-stall-") as tmp:
        directory = Path(tmp)
        with socket.socket() as listener:
            listener.bind(("127.0.0.1", 0))
            listener.listen(0)
            port = listener.getsockname()[1]
            with socket.create_connection(("127.0.0.1", port), timeout=2):
                # Confirm this kernel is actually withholding a second
                # connection, rather than acknowledging or rejecting it.
                with socket.socket() as probe:
                    probe.setblocking(False)
                    assert probe.connect_ex(("127.0.0.1", port)) == errno.EINPROGRESS
                    assert not select.select([], [probe], [], 0.25)[1], "accept queue is not stalled"
                path = directory / "worker.log"
                with path.open("w") as output:
                    worker = subprocess.Popen([str(BUILD / "worker_agent"), "1"],
                                              env=make_env(directory, port), cwd=tmp,
                                              stdout=output, stderr=subprocess.STDOUT,
                                              start_new_session=True)
                    try:
                        wait_until(lambda: True if '"event":"worker_registration_failed"' in path.read_text() else None,
                                   "bounded connect to full accept queue", seconds=12)
                        assert worker.poll() is None, "worker exited rather than retrying"
                        print("PASS: stalled connect returned to registration retry", flush=True)
                    except BaseException:
                        print(path.read_text()[-6000:], flush=True)
                        raise
                    finally:
                        stop(worker)


def recovery():
    with tempfile.TemporaryDirectory(prefix="idr-blackholed-worker-") as tmp:
        directory = Path(tmp)
        with socket.socket() as sock:
            sock.bind(("127.0.0.1", 0))
            port = sock.getsockname()[1]
        env = make_env(directory, port)
        procs = []
        logs = []
        proxy = None

        def launch(binary, name, *args, **overrides):
            log = (directory / name).open("w")
            logs.append(log)
            proc = subprocess.Popen([str(BUILD / binary), *args], env={**env, **overrides},
                                    cwd=tmp, stdout=log, stderr=subprocess.STDOUT,
                                    start_new_session=True)
            procs.append(proc)
            return proc

        def call(*args):
            return subprocess.run([str(BUILD / args[0]), *args[1:]], env=env, cwd=tmp,
                                  text=True, capture_output=True, timeout=8)

        def listening():
            try:
                with socket.create_connection(("127.0.0.1", port), timeout=0.25):
                    return True
            except OSError:
                return None

        def active():
            result = call("idrctl", "--json", "workers")
            if result.returncode == 0:
                try:
                    if sorted(r["id"] for r in json.loads(result.stdout) if r["status"] == "active") == [1]:
                        return True
                except (ValueError, KeyError, TypeError):
                    pass
            return None

        def submit():
            result = call("client_submit", "--timeout", "20", str(WORKLOAD), "cpu",
                          "vadd", "128", "7", "0", "1")
            match = re.search(r"^Response: SUBMIT_ACK\|([1-9]\d*)\|[01]$", result.stdout, re.M)
            assert result.returncode == 0 and match, result.stdout + result.stderr
            return int(match[1])

        def query(task_id):
            result = call("client_query", str(task_id))
            match = re.search(r"^Response: QUERY_RESULT\|(\d+)\|(\d+)\|(-?\d+)\|(\d+)$",
                              result.stdout, re.M)
            if not match:
                return None
            assert list(map(int, match.groups())) == [task_id, 1, 0, 2], result.stdout
            assert result.returncode == 0, result.stdout + result.stderr
            return True

        try:
            first_coord = launch("runtime_server", "coord-before.log")
            wait_until(listening, "real coordinator listen")
            proxy = BlackholeProxy(port)
            worker = launch("worker_agent", "worker.log", "1", IDR_COORDINATOR_PORT=str(proxy.port))
            wait_until(active, "authenticated polling worker registered")
            first = submit()
            wait_until(lambda: query(first), "initial durable native task")
            # After completed work, drop the old persistent control path.
            # Leave the downstream session established and unanswered.
            proxy.cut.set()
            assert proxy.dropped.wait(10), "did not observe a dropped worker request"
            start = time.monotonic()
            stop(first_coord)
            assert first_coord.returncode == 0
            launch("runtime_server", "coord-after.log")
            wait_until(listening, "recovered coordinator listen")
            wait_until(lambda: query(first), "WAL-retained result")
            # Old code hangs here: the peer sent no response and did not
            # close the established socket, even though a new backend lives.
            assert proxy.old_closed.wait(12), "worker did not abandon the blackholed connection"
            wait_until(active, "same worker re-registered after blackhole", seconds=25)
            assert worker.poll() is None, "worker process must survive and recover"
            second = submit()
            assert second > first
            wait_until(lambda: query(second), "fresh task after transport recovery")
            ref = call("idr-workload", "cpu", "vadd", "128", "7", "0", "1")
            expected = json.loads(ref.stdout)
            rows = []
            for line in (directory / "worker.log").read_text().splitlines():
                try:
                    rows.append(json.loads(line))
                except ValueError:
                    pass
            assert expected["verified"] is True
            assert sum(r.get("verified") is True and r.get("digest") == expected["digest"]
                       for r in rows) >= 2, rows
            print(f"PASS: blackholed connection abandoned, same worker re-registered, WAL/result/digest preserved ({time.monotonic()-start:.1f}s)", flush=True)
        except BaseException:
            for path in sorted(directory.glob("*.log")):
                print(f"--- {path.name} ---\n{path.read_text()[-6000:]}", flush=True)
            raise
        finally:
            if proxy is not None:
                proxy.close()
            for proc in reversed(procs):
                stop(proc)
            for log in logs:
                log.close()


if __name__ == "__main__":
    import sys
    cases = {"connect": connect_timeout, "recovery": recovery}
    selected = sys.argv[1:] or list(cases)
    for name in selected:
        cases[name]()
