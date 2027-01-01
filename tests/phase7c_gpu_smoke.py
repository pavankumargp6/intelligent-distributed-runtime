#!/usr/bin/env python3
"""Test the real Kubernetes adapter and authenticated CPU/CUDA workers on loopback.

The CPU fixture rejects a CPU-only executable bearing the CUDA basename.
--native requires a physical CUDA device; it never substitutes a mock GPU.
Kubernetes scheduling and container-driver injection are separate CI/cluster gates.
"""
import argparse
import json
import os
from pathlib import Path
import re
import secrets
import shutil
import socket
import subprocess
import tempfile
import time

from phase7a_local_smoke import stop, wait_until

ROOT = Path(__file__).resolve().parents[1]
BUILD = ROOT / "build"
WRAPPER = ROOT / "packaging/kubernetes/worker-entrypoint.sh"


def run(native):
    cpu = BUILD / "idr-workload"
    with tempfile.TemporaryDirectory(prefix="idr-7c-") as tmp:
        d = Path(tmp)
        cuda = BUILD / "idr-workload-cuda"
        if not native:
            cuda = d / "idr-workload-cuda"
            shutil.copy2(cpu, cuda)
        else:
            probe = json.loads(subprocess.check_output([str(cuda), "--probe", "cuda", "0"], text=True, timeout=30))
            assert probe["mode"] == "native" and probe["backend"] == "cuda", probe
            print("PHYSICAL CUDA PROBE", json.dumps(probe), flush=True)
        with socket.socket() as sock:
            sock.bind(("127.0.0.1", 0))
            port = sock.getsockname()[1]
        env = {k: v for k, v in os.environ.items() if not k.startswith("IDR_")}
        env.update(PATH=f"{BUILD}:{env['PATH']}", IDR_BIND_ADDR="127.0.0.1",
                   IDR_PORT=str(port), IDR_COORDINATOR_HOST="127.0.0.1",
                   IDR_COORDINATOR_PORT=str(port), IDR_COORDINATOR_SERVICE="localhost",
                   IDR_METRICS_PORT="0", IDR_WAL_PATH=str(d/"wal"), IDR_HA_ENABLED="0",
                   IDR_INSECURE="0", IDR_ALLOWED_COMMANDS=f"{cpu},{cuda}",
                   IDR_WORKER_POOL_CAPACITY="64", IDR_WORKER_REGISTRY_CAPACITY="64",
                   IDR_WORKER_SECRET=secrets.token_hex(32), IDR_CLIENT_SECRET=secrets.token_hex(32),
                   IDR_AGENT_INTERVAL_SECONDS="1", IDR_DRAIN_TIMEOUT_SECONDS="3")
        procs = []

        def launch(name, argv, **overrides):
            with (d/f"{name}.log").open("w") as log:
                proc = subprocess.Popen([str(a) for a in argv], env={**env, **overrides},
                                        cwd=tmp, stdout=log, stderr=subprocess.STDOUT,
                                        start_new_session=True)
            procs.append(proc)
            return proc

        def call(binary, *args):
            return subprocess.run([str(BUILD/binary), *map(str, args)], env=env, cwd=tmp,
                                  text=True, capture_output=True, timeout=10)

        def active(expected):
            result = call("idrctl", "--json", "workers")
            if result.returncode == 0:
                rows = json.loads(result.stdout)
                if sorted(r["id"] for r in rows if r["status"] == "active") == expected:
                    return rows
            return None

        def submit(backend, workload, size):
            cmd = cuda if backend == "cuda" else cpu
            args = [str(cmd), backend, workload, size, 7001, 0, 1]
            if backend == "cuda":
                args.append(0)
            result = call("client_submit", "--timeout", 90, *args)
            match = re.search(r"^Response: SUBMIT_ACK\|(\d+)\|[01]$", result.stdout, re.M)
            assert result.returncode == 0 and match, result.stdout + result.stderr
            return int(match[1])

        def query(task, worker):
            result = call("client_query", task)
            match = re.search(r"QUERY_RESULT\|(\d+)\|(\d+)\|(-?\d+)\|(\d+)", result.stdout)
            if match:
                assert tuple(map(int, match.groups())) == (task, worker, 0, 2), result.stdout
                return True
            return None

        def worker(name, pool, **overrides):
            e = {"IDR_K8S_WORKER_POOL": pool, "IDR_WORKER_POD_NAME": "idr-workers-0"}
            if pool == "cuda":
                e.update(IDR_WORKER_POD_NAME="idr-gpu-workers-0",
                         IDR_CUDA_WORKLOAD_BINARY=str(cuda),
                         IDR_CUDA_MEMORY_BUDGET_BYTES="67108864")
            else:
                e["IDR_CPU_WORKLOAD_BINARY"] = str(cpu)
            return launch(name, ["sh", WRAPPER], **{**e, **overrides})

        def digest(workload, size):
            result = call("idr-workload", "cpu", workload, size, 7001, 0, 1)
            row = json.loads(result.stdout)
            assert result.returncode == 0 and row["verified"] is True, result.stdout
            return row["digest"]

        def digest_rows(name):
            result = {}
            for line in (d/f"{name}.log").read_text().splitlines():
                try:
                    row = json.loads(line)
                except ValueError:
                    continue
                if row.get("contract") == 1:
                    assert row["verified"] is True and row["backend"] == "cuda", row
                    result[row["workload"]] = row["digest"]
            return result

        try:
            launch("coord", [BUILD/"runtime_server"])
            cpu_worker = worker("cpu", "cpu")
            wait_until(lambda: active([1]), "CPU worker ID 1")
            # CUDA task may queue without a GPU; it must not run on CPU.
            pending = submit("cuda", "vadd", 257)
            cpu_task = submit("cpu", "reduce", 257)
            bad_worker = worker("bad-cuda", "cuda", CUDA_VISIBLE_DEVICES="")
            assert bad_worker.wait(timeout=30) != 0, "unavailable CUDA worker did not fail closed"
            assert "cuda_capability_unavailable" in (d/"bad-cuda.log").read_text()
            wait_until(lambda: query(cpu_task, 1), "CPU task completion")
            assert "QUERY_PENDING|" + str(pending) in call("client_query", pending).stdout
            assert active([1]) and cpu_worker.poll() is None
            print("PASS: unavailable CUDA worker never registered; CUDA task pending; CPU remained available", flush=True)
            if not native:
                return
            gpu = worker("gpu", "cuda")
            wait_until(lambda: active([1, 33]), "disjoint CPU/GPU IDs 1 and 33")
            wait_until(lambda: query(pending, 33), "queued CUDA task completed on GPU")
            jobs = [("vadd", 257), ("reduce", 65537), ("matmul", 33)]
            for workload, size in jobs[1:]:
                task = submit("cuda", workload, size)
                wait_until(lambda: query(task, 33), workload)
            expected = {kind: digest(kind, size) for kind, size in jobs}
            assert digest_rows("gpu") == expected, digest_rows("gpu")
            assert gpu.poll() is None and cpu_worker.poll() is None
            # A budgeted worker advertises CUDA_MEM_V1 rather than CUDA_V1.
            registrations = [json.loads(line) for line in (d/"coord.log").read_text().splitlines()
                             if line.startswith("{")]
            assert any(row.get("event") == "gpu_memory_capability" and
                       row.get("msg") == "worker=33 budget_bytes=67108864"
                       for row in registrations), "missing exact GPU memory capability registration"
            print("PASS: three physical CUDA tasks on ID 33, exact CPU reference digests", json.dumps(expected), flush=True)
        except BaseException:
            for path in sorted(d.glob("*.log")):
                print(f"--- {path.name} ---\n{path.read_text(errors='replace')[-5000:]}", flush=True)
            raise
        finally:
            for proc in reversed(procs):
                stop(proc)


if __name__ == "__main__":
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--native", action="store_true")
    run(ap.parse_args().native)
