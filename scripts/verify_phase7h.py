#!/usr/bin/env python3
"""Verify archived Phase 7H bytes, gate completeness and tested runtime blobs."""
import argparse
import hashlib
import json
import re
from pathlib import Path
from zipfile import ZipFile

ROOT = Path(__file__).resolve().parents[1]
EVIDENCE = ROOT / "docs/evidence/phase7h"
BASE = "1e4aad0477efc077ca28611fcbf6f4f224089592"
TREE = "6c8444ea1628a1028d84ddee7c77ea2ff975ef0d"
PATCH_SHA = "bee805f34e22df79160017ff5a1584ea1b428c0475cba277d4d0f0303f839d8d"
GATES = {"gpu", "nvcc", "inference", "inference-cuda"} | {
    f"test-phase7{phase}-{backend}" for phase in "defgh" for backend in ("cpu", "native")}


def digest(data):
    return hashlib.sha256(data).hexdigest()


def require(condition, message):
    if not condition:
        raise ValueError(message)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--check-runtime", action="store_true", help="also require current files to match Phase 7H candidate")
    args = parser.parse_args()
    checks = {}
    for line in (EVIDENCE / "SHA256SUMS").read_text().splitlines():
        sha, name = line.split("  ", 1)
        require(name not in checks, "duplicate checksum entry")
        checks[name] = sha
    require(set(checks) == {"colab-evidence.zip", "local-audit.zip", "runtime-files.json", "supplemental-local.zip", "inherited-gpu-audit.zip"}, "checksum manifest incomplete")
    for name, sha in checks.items():
        require(digest((EVIDENCE / name).read_bytes()) == sha, name + " SHA-256 mismatch")
    with ZipFile(EVIDENCE / "colab-evidence.zip") as archive:
        require(archive.testzip() is None, "corrupt ZIP")
        summary = json.loads(archive.read("summary.json"))
        require(summary["base_commit"] == BASE and summary["tested_index_tree"] == TREE, "unexpected candidate source")
        require(summary["patch_sha256"] == PATCH_SHA == digest(archive.read("runtime.patch")), "candidate patch mismatch")
        gates = summary["gates"]
        require(len(gates) == len(GATES) and {g["name"] for g in gates} == GATES, "missing or duplicate gate")
        require(set(archive.namelist()) == {"summary.json", "runtime.patch"} | {name + ".log" for name in GATES}, "unexpected evidence members")
        for g in gates:
            require(g["exit"] == 0 and digest(archive.read(g["name"] + ".log")) == g["sha256"], "gate failed or log mismatch: " + g["name"])
        gpu = archive.read("gpu.log").decode()
        require("Tesla T4" in gpu and "7.5" in gpu and "release 13.0" in archive.read("nvcc.log").decode(), "unexpected hardware")
        for suffix, backend in (("cpu", "cpu"), ("native", "cuda")):
            count = 0
            for phase in "defgh":
                log = archive.read(f"test-phase7{phase}-{suffix}.log").decode()
                match = re.search(r"Ran (\d+) tests? in", log)
                require(match and re.search(r"^OK$", log, re.M), "missing unittest success")
                count += int(match[1])
            require(count == 30 and f"PASS native HTTP rows=64 backend={backend}" in log, "focused totals differ")
    manifest = json.loads((EVIDENCE / "runtime-files.json").read_text())
    require(set(manifest) == {"inference/engine.cpp", "inference/service.py", "inference/metrics.py",
                            "inference/test_metrics.py", "inference/checkpoint.py", "inference/test_inference.py",
                            "inference/test_checkpoint.py", "inference/test_serving.py", "inference/test_batching.py",
                            "Makefile", "VERSION", "packaging/Dockerfile.inference"}, "runtime file set differs")
    if args.check_runtime:
        for name, sha in manifest.items():
            require(digest((ROOT / name).read_bytes()) == sha, name + " differs from tested candidate")
    with ZipFile(EVIDENCE / "local-audit.zip") as archive:
        require(archive.testzip() is None, "corrupt local archive")
        results = archive.read("results.txt").decode().splitlines()
        expected = {"build", "regression", "research", "frozen", "phase7g-evidence", "workers",
                    "local-recovery", "inference", "chart", "hpa-chart", "inference-api", "operator",
                    "parity", "operator-api", "sanitized-build", "sanitized-inference"}
        require(len(results) == len(expected) and {r.split()[0] for r in results} == expected, "local gate set differs")
        require(all(r.split()[1] == "0" for r in results), "local gate failed")
        for gate in expected:
            require(gate + ".log" in archive.namelist() and gate + ".command" in archive.namelist(), "missing local log")
    with ZipFile(EVIDENCE / "supplemental-local.zip") as archive:
        require(archive.testzip() is None, "corrupt supplemental local archive")
        expected = {"cpu-routing", "cpu-placement", "cpu-adaptive", "mock-persistent", "runtime-asan", "runtime-ubsan"}
        results = archive.read("results.txt").decode().splitlines()
        require(set(results) == {g + " 0" for g in expected} and len(results) == len(expected), "supplemental local gate failed or missing")
        require(set(archive.namelist()) == {"results.txt"} | {g + suffix for g in expected for suffix in (".log", ".command")}, "supplemental local logs missing")
    with ZipFile(EVIDENCE / "inherited-gpu-audit.zip") as archive:
        require(archive.testzip() is None, "corrupt inherited GPU archive")
        expected = {"nvidia-smi", "nvcc-version", "build", "test-phase7c-native",
                    "test-workloads-cuda", "test-cuda-routing-native", "test-gpu-memory-native",
                    "test-auto-placement-native", "test-auto-adaptive-native", "test-workloads-pipeline",
                    "test-persistent-native", "test-event-dispatch-native", "test-stream-native",
                    "test-phase6b-concurrency-native", "test-phase6c-auto-native", "test-phase7c-event-adaptive-native"}
        summary = json.loads(archive.read("summary.json"))
        require(summary["base_commit"] == BASE and summary["tested_index_tree"] == TREE, "inherited audit source mismatch")
        gates = summary["gates"]
        require(len(gates) == len(expected) and {g["name"] for g in gates} == expected, "inherited audit incomplete")
        require(set(archive.namelist()) == {"summary.json"} | {g + ".log" for g in expected}, "inherited logs missing")
        for g in gates:
            require(digest(archive.read(g["name"] + ".log")) == g["sha256"], "inherited log mismatch: " + g["name"])
        failed = [g["name"] for g in gates if g["exit"] != 0]
        require(not failed, f"inherited GPU gates failed: {failed}")
        require("Tesla T4" in archive.read("nvidia-smi.log").decode() and
                "release 13.0" in archive.read("nvcc-version.log").decode(), "inherited audit hardware differs")
        strict = archive.read("test-phase7c-event-adaptive-native.log").decode()
        require("PASS: unchanged strict verifier, all event-driven bursts overlap" in strict and
                '"overlap_bursts": 12' in strict and '"tasks": 144' in strict,
                "missing strict event-driven gate result")
        print("PASS: retained inherited GPU audit, 16/16 gates (13 native targets)")
    print("PASS: 14 focused Colab gates, 30 CPU + 30 CUDA tests, 64 verified HTTP rows per backend, 16 main + 6 supplemental local gates; retained evidence only")


if __name__ == "__main__":
    main()
