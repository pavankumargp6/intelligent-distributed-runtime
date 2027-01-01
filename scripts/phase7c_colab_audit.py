#!/usr/bin/env python3
"""Run independent physical-GPU gates; retain failures rather than masking them."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import subprocess
import time

GATES = (
    "test-phase7c-native", "test-workloads-cuda", "test-cuda-routing-native",
    "test-gpu-memory-native", "test-auto-placement-native", "test-auto-adaptive-native",
    "test-workloads-pipeline", "test-persistent-native", "test-event-dispatch-native",
    "test-stream-native", "test-phase6b-concurrency-native", "test-phase6c-auto-native",
    "test-phase7c-event-adaptive-native",
)

def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--output", required=True, type=Path)
    args = ap.parse_args()
    output = args.output.resolve()
    output.mkdir(parents=True, exist_ok=False)
    root = Path(__file__).resolve().parents[1]
    summary = {"base_commit": subprocess.check_output(["git", "rev-parse", "HEAD"], cwd=root, text=True).strip(),
               "tested_index_tree": subprocess.check_output(["git", "write-tree"], cwd=root, text=True).strip(),
               "gates": []}
    def save():
        (output/"summary.json").write_text(json.dumps(summary, indent=2)+"\n")
    def gate(name, argv, timeout=900):
        start = time.monotonic()
        path = output/(name+".log")
        with path.open("w") as f:
            try:
                rc = subprocess.run(argv, cwd=root, stdout=f, stderr=subprocess.STDOUT, timeout=timeout).returncode
            except subprocess.TimeoutExpired:
                f.write("\nTIMEOUT\n")
                rc = 124
            except OSError as e:
                f.write(str(e)+"\n")
                rc = 127
        row = {"name": name, "exit": rc, "seconds": round(time.monotonic()-start, 2),
               "sha256": hashlib.sha256(path.read_bytes()).hexdigest()}
        summary["gates"].append(row)
        save()
        print(json.dumps(row), flush=True)
        print("\n".join(path.read_text(errors="replace").splitlines()[-12:]), flush=True)
        return rc
    if gate("nvidia-smi", ["nvidia-smi"]) or gate("nvcc-version", ["nvcc", "--version"]):
        return 1
    if gate("build", ["make", "-j2", "all", "workloads", "workloads-cuda", "CUDA_ARCH=-gencode arch=compute_75,code=sm_75 -gencode arch=compute_75,code=compute_75"]):
        return 1
    # Build recipes depend on the selected CUDA architecture; use the same flags each time.
    for name in GATES:
        gate(name, ["make", "-j2", name, "CUDA_ARCH=-gencode arch=compute_75,code=sm_75 -gencode arch=compute_75,code=compute_75"])
    return int(any(g["exit"] for g in summary["gates"]))

if __name__ == "__main__":
    raise SystemExit(main())
