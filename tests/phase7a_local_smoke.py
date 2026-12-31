#!/usr/bin/env python3
"""Exercise deployment adapter + authenticated runtime + restart over loopback.

This is a local process test, not container or Kubernetes validation.
"""
import json
import hmac
import os
from pathlib import Path
import re
import secrets
import signal
import socket
import subprocess
import struct
import tempfile
import time

ROOT = Path(__file__).resolve().parents[1]
BUILD = ROOT / "build"
WORKLOAD = BUILD / "idr-workload"
WRAPPER = ROOT / "packaging/kubernetes/worker-entrypoint.sh"


def wait_until(check, description, seconds=30):
    end = time.monotonic() + seconds
    while time.monotonic() < end:
        result = check()
        if result is not None:
            return result
        time.sleep(1.1)  # identical signed queries need a fresh timestamp
    raise AssertionError("Timed out: " + description)


def stop(proc):
    if proc is not None and proc.poll() is None:
        os.killpg(proc.pid, signal.SIGTERM)
        try:
            proc.wait(timeout=10)
        except subprocess.TimeoutExpired:
            os.killpg(proc.pid, signal.SIGKILL)
            proc.wait(timeout=5)
            raise AssertionError("Process failed graceful stop")


def main():
    with tempfile.TemporaryDirectory(prefix="idr-phase7a-local-") as tmp:
        directory = Path(tmp)
        with socket.socket() as sock:
            sock.bind(("127.0.0.1", 0))
            port = sock.getsockname()[1]
        env = {k: v for k, v in os.environ.items() if not k.startswith("IDR_")}
        env.update(
            PATH=f"{BUILD}:{env['PATH']}",
            IDR_BIND_ADDR="127.0.0.1", IDR_PORT=str(port),
            IDR_COORDINATOR_PORT=str(port), IDR_COORDINATOR_HOST="127.0.0.1",
            IDR_COORDINATOR_SERVICE="localhost", IDR_METRICS_PORT="0",
            IDR_WAL_PATH=str(directory / "wal"), IDR_HA_ENABLED="0",
            IDR_INSECURE="0", IDR_ALLOWED_COMMANDS=str(WORKLOAD),
            IDR_CPU_WORKLOAD_BINARY=str(WORKLOAD), IDR_AGENT_INTERVAL_SECONDS="1",
            IDR_DRAIN_TIMEOUT_SECONDS="3",
            IDR_WORKER_SECRET=secrets.token_hex(32),
            IDR_CLIENT_SECRET=secrets.token_hex(32),
        )
        procs = []
        logs = []

        def launch(args, name, **overrides):
            path = directory / name
            log = path.open("w")
            logs.append(log)
            proc = subprocess.Popen(args, env={**env, **overrides}, cwd=tmp,
                                    stdout=log, stderr=subprocess.STDOUT,
                                    start_new_session=True)
            procs.append(proc)
            return proc

        def call(*args):
            return subprocess.run([str(BUILD / args[0]), *args[1:]], env=env,
                                  cwd=tmp, text=True, capture_output=True, timeout=8)

        def active():
            p = call("idrctl", "--json", "workers")
            if p.returncode == 0:
                try:
                    rows = json.loads(p.stdout)
                    if sorted(r["id"] for r in rows if r["status"] == "active") == [1, 2]:
                        return rows
                except (ValueError, KeyError, TypeError):
                    pass
            return None

        def register_log(name):
            return True if '"event":"worker_registered"' in (directory / name).read_text() else None

        def submit():
            result = call("client_submit", "--timeout", "20", str(WORKLOAD), "cpu",
                          "vadd", "128", "7", "0", "1")
            match = re.search(r"^Response: SUBMIT_ACK\|([1-9]\d*)\|[01]$", result.stdout, re.M)
            assert result.returncode == 0 and match, result.stdout + result.stderr
            return int(match[1])

        def query(task_id):
            p = call("client_query", str(task_id))
            match = re.search(r"^Response: QUERY_RESULT\|(\d+)\|(\d+)\|(-?\d+)\|(\d+)$",
                              p.stdout, re.M)
            if match:
                observed, worker, code, state = map(int, match.groups())
                assert observed == task_id and worker in (1, 2) and code == 0 and state == 2, p.stdout
                assert p.returncode == 0
                return worker
            return None

        try:
            # Reproduce the kubelet Service-link collision captured in the
            # original kind CI. The runtime must still reject a nonnumeric
            # configured endpoint; the chart, not the parser, prevents it.
            collision = subprocess.run(
                [str(BUILD / "runtime_server")],
                env={**env, "IDR_COORDINATOR_PORT": "tcp://10.96.0.15:5001"},
                cwd=tmp, text=True, capture_output=True, timeout=5,
            )
            assert collision.returncode != 0, collision.stdout + collision.stderr
            assert '"event":"config_invalid_value"' in collision.stdout + collision.stderr
            assert "tcp://10.96.0.15:5001" in collision.stdout + collision.stderr
            print("PASS: service-link port collision reproduced and rejected")
            coord = launch([str(BUILD / "runtime_server")], "coordinator-0.log")
            workers = [
                launch(["sh", str(WRAPPER)], f"worker-{i}.log", IDR_WORKER_POD_NAME=f"idr-workers-{i}")
                for i in range(2)
            ]
            wait_until(active, "two distinct active workers")
            first = submit()
            worker = wait_until(lambda: query(first), "first native result")
            ref = call("idr-workload", "cpu", "vadd", "128", "7", "0", "1")
            assert ref.returncode == 0
            expected = json.loads(ref.stdout)
            assert expected["verified"] is True
            records = []
            for line in (directory / f"worker-{worker - 1}.log").read_text().splitlines():
                try:
                    records.append(json.loads(line))
                except ValueError:
                    pass
            assert any(r.get("verified") is True and r.get("digest") == expected["digest"]
                       for r in records), records
            print("PASS: adapter identities, authenticated task and verified native digest", expected["digest"])

            # Admin commands with no arguments must be classified before
            # auth verification, but matched exactly after verification.
            for cmd, marker in [("status", "workers=2"), ("tasks", "TASKS_REPLY"),
                                ("metrics", "submitted=1"), ("snapshot", "SNAPSHOT_ACK"),
                                ("drain", "DRAIN_ACK"), ("resume", "RESUME_ACK")]:
                response = call("idrctl", cmd)
                assert response.returncode == 0 and marker in response.stdout, (
                    cmd, response.stdout, response.stderr
                )
            # An unauthenticated admin request must never return worker data.
            # A properly signed command with extra fields must also fail
            # exact post-auth dispatch. Construct a wire envelope using the
            # published IDR-AUTH-V1 message format.
            message = "WORKERS|extra"
            timestamp = str(int(time.time()))
            mac_input = f"IDR-AUTH-V1|client-to-coordinator|client|{timestamp}|{message}"
            mac = hmac.new(env["IDR_CLIENT_SECRET"].encode(), mac_input.encode(), "sha256").hexdigest()
            malformed = f"{message}|{timestamp}|{mac}".encode()
            for payload in (b"WORKERS", b"WORKERSX", b"WORKERS|0|badmac", malformed):
                with socket.create_connection(("127.0.0.1", port), timeout=2) as sock:
                    sock.sendall(struct.pack("!I", len(payload)) + payload)
                    try:
                        response = sock.recv(1)
                    except (TimeoutError, ConnectionResetError):
                        response = b""
                    assert response == b"", response
            print("PASS: secure bare admin verbs; no unauthenticated worker data")

            rejected = call("client_submit", "/bin/true")
            assert rejected.returncode != 0 and "Response: SUBMIT_REJECT" in rejected.stdout
            print("PASS: rejected non-allowlisted command")

            stop(workers[0])
            workers[0] = launch(["sh", str(WRAPPER)], "worker-replacement.log",
                                IDR_WORKER_POD_NAME="idr-workers-0")
            wait_until(lambda: register_log("worker-replacement.log"), "replacement registration")
            wait_until(active, "replacement identity")
            print("PASS: replacement process registered same worker ID")

            # Sequential graceful stop/start with the exact same durable files.
            stop(coord)
            assert coord.returncode == 0
            coord = launch([str(BUILD / "runtime_server")], "coordinator-1.log")
            wait_until(lambda: query(first), "durable result after restart")
            wait_until(active, "workers re-registered after coordinator restart")
            second = submit()
            assert second > first
            wait_until(lambda: query(second), "new result after restart")
            print("PASS: retained result, monotonic task ID and fresh completion")
            print("PASS: Phase 7A loopback integration (not a Kubernetes run)")
        except BaseException:
            for path in sorted(directory.glob("*.log")):
                print(f"--- {path.name} ---")
                print(path.read_text()[-10000:])
            raise
        finally:
            for proc in reversed(procs):
                stop(proc)
            for log in logs:
                log.close()


if __name__ == "__main__":
    main()
