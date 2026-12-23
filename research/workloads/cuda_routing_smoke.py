"""Authenticated loopback capability tests; physical CUDA is opt-in, never mocked."""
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
from runtime_smoke import checked, stop

ROOT = Path(__file__).resolve().parents[2]


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--build", type=Path, default=ROOT / "build")
    ap.add_argument("--cuda", action="store_true")
    args = ap.parse_args()
    build = args.build.resolve()
    cpu = build / "idr-workload"
    cuda = build / "idr-workload-cuda"
    with tempfile.TemporaryDirectory(prefix="idr-cuda-route-") as tmp:
        d = Path(tmp)
        if not args.cuda:
            # A CPU-only executable under the reserved name must fail probe.
            # This is a negative test, never a simulated GPU measurement.
            cuda = d / "idr-workload-cuda"
            shutil.copyfile(cpu, cuda)
            cuda.chmod(0o700)
        with socket.socket() as sock:
            sock.bind(("127.0.0.1", 0))
            port = sock.getsockname()[1]
        env = {k:v for k,v in os.environ.items() if not k.startswith("IDR_")}
        env.update(IDR_BIND_ADDR="127.0.0.1", IDR_PORT=str(port), IDR_METRICS_PORT="0",
                   IDR_COORDINATOR_HOST="127.0.0.1", IDR_COORDINATOR_PORT=str(port),
                   IDR_WAL_PATH=str(d / "wal"), IDR_HA_ENABLED="0",
                   IDR_ALLOWED_COMMANDS=f"{cpu},{cuda}", IDR_WORKER_SECRET=secrets.token_hex(32),
                   IDR_CLIENT_SECRET=secrets.token_hex(32), IDR_AGENT_INTERVAL_SECONDS="0.1")
        gpu_env = dict(env, IDR_CUDA_WORKLOAD_BINARY=str(cuda), IDR_WORKER_MAX_TASKS="99")
        processes = []
        def start(name, argv, e):
            with (d / f"{name}.log").open("w") as f:
                p = subprocess.Popen(list(map(str,argv)), cwd=d, env=e, stdout=f,
                                     stderr=subprocess.STDOUT, start_new_session=True)
            processes.append(p)
            return p

        def client(name, *argv):
            return subprocess.run([str(build/name), *map(str,argv)],cwd=d,env=env,
                                  text=True,capture_output=True,timeout=8)

        def submit(exe, backend, kind, size, priority, device=None):
            argv = ["--timeout", 15, "--priority", priority, exe, backend, kind, size, 3001, 0, 1]
            if device is not None:
                argv += [device]
            p = client("client_submit",*argv)
            match = re.search(r"SUBMIT_ACK\|(\d+)\|[01](?:\s|$)",p.stdout)
            checked(p.returncode == 0 and match,f"submission rejected: {p.stdout} {p.stderr}")
            return int(match.group(1))

        def query(task_id, worker_id=None):
            deadline = time.monotonic()+25
            while time.monotonic() < deadline:
                p = client("client_query",task_id)
                if worker_id is None:
                    checked(p.returncode == 1 and f"QUERY_PENDING|{task_id}" in p.stdout,
                            f"GPU task not pending: {p.stdout} {p.stderr}")
                    return
                m = re.search(r"QUERY_RESULT\|(\d+)\|(\d+)\|(-?\d+)\|(\d+)",p.stdout)
                if m:
                    checked(p.returncode==0 and tuple(map(int,m.groups()))==(task_id,worker_id,0,2),
                            f"wrong worker/result: {p.stdout} {p.stderr}")
                    return
                time.sleep(1.1)
            raise RuntimeError(f"query timed out: {task_id}")

        try:
            coordinator=start("coordinator",[build/"runtime_server"],env)
            deadline=time.monotonic()+10
            while time.monotonic()<deadline:
                checked(coordinator.poll() is None,"coordinator exited")
                try:
                    with socket.create_connection(("127.0.0.1",port),timeout=.3): break
                except OSError: time.sleep(.1)
            else: raise RuntimeError("coordinator not ready")
            # Higher-priority CUDA jobs cannot block a compatible CPU job.
            bad=client("client_submit",cuda,"cuda","matmul",128,3001,0,1,1)
            checked("SUBMIT_REJECT" in bad.stdout,"invalid device assignment accepted")
            ids=[submit(cuda,"cuda",kind,size,10,0) for kind,size in (("matmul",128),("vadd",257))]
            cpu_id=submit(cpu,"cpu","reduce",257,0)
            cpu_worker=start("cpu-worker",[build/"worker_agent",1],env)
            query(cpu_id,1)
            for i in ids: query(i)
            if not args.cuda:
                reject=start("probe-fail",[build/"worker_agent",2],gpu_env)
                checked(reject.wait(timeout=15)!=0,"CPU-only binary advertised CUDA")
                checked("cuda_capability_unavailable" in (d/"probe-fail.log").read_text(),
                        "missing fail-closed probe log")
                time.sleep(1.1)
                for i in ids: query(i)
                checked("worker_cuda_capability" not in (d/"coordinator.log").read_text(),
                        "unverified worker registered")
                print("PASS: authenticated CPU job completed; both CUDA jobs stayed pending; invalid device and CPU-only CUDA probe rejected")
                return
            # Real GPU worker: only now do the pending GPU tasks become eligible.
            gpu_worker=start("cuda-worker",[build/"worker_agent",2],gpu_env)
            time.sleep(1.1)
            for i in ids: query(i,2)
            checked(cpu_worker.poll() is None and gpu_worker.poll() is None,"worker exited")
            observed={}
            for line in (d/"cuda-worker.log").read_text().splitlines():
                try: row=json.loads(line)
                except json.JSONDecodeError: continue
                if row.get("contract")==1 and row.get("backend")=="cuda":
                    checked(row.get("verified") is True,"unverified CUDA result")
                    observed[row["workload"]]=row["digest"]
            expected={kind:json.loads(subprocess.check_output(
                [str(cpu),"cpu",kind,str(size),"3001","0","1"],text=True,timeout=10))["digest"]
                for kind,size in (("matmul",128),("vadd",257))}
            checked(observed==expected,"native CUDA worker output mismatch")
            checked("worker_cuda_capability" in (d/"coordinator.log").read_text(),"missing negotiated capability")
            print(json.dumps({"backend":"cuda","mode":"native","runtime":"authenticated_loopback",
                              "gpu_tasks":2,"cpu_tasks":1,"digests":observed},sort_keys=True))
            print("PASS: CPU and real CUDA dedicated workers completed compatible tasks; exact CPU/CUDA digests matched")
        except Exception:
            for p in sorted(d.glob("*.log")):
                print(p.name, p.read_text(errors="replace")[-3000:])
            raise
        finally:
            for p in reversed(processes): stop(p)


if __name__=="__main__":
    main()
