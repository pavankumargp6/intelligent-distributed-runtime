"""Offline check of retained Phase 7G inference evidence, not a fresh GPU run."""
import hashlib
import json
from pathlib import Path
import re
import statistics
from zipfile import ZipFile

ROOT = Path(__file__).resolve().parents[1]
EVIDENCE = ROOT / "docs/evidence/phase7g"
GATES = {"gpu", "nvcc", "inference", "inference-cuda", "benchmark-cpu", "benchmark-cuda"}
COUNTS = {"7d": 6, "7e": 6, "7f": 5, "7g": 8}
GATES |= {f"test-phase{phase}-{mode}" for phase in COUNTS for mode in ("cpu", "native")}


def verify_matrix(raw, backend):
    doc = json.loads(raw)
    rows = doc["cells"]
    assert doc["pairs"] == 6 and len(rows) == 24
    by_key = {(r["regime"], r["pair"], r["policy"]): r for r in rows}
    assert len(by_key) == len(rows)
    assert set(by_key) == {(regime, pair, policy) for regime in ("paced", "burst")
                           for pair in range(6) for policy in ("single", "dynamic")}
    for (regime, pair, policy), r in by_key.items():
        assert r["backend"] == backend and r["rows"] == r["verified"] == 128
        limit, wait = (1, 0) if policy == "single" else (8, 2)
        assert r["max_batch"] == limit and r["wait_ms"] == wait
        sizes = r["batch_sizes"]
        assert len(sizes) == limit and all(type(n) is int and n >= 0 for n in sizes)
        assert r["batches"] == sum(sizes)
        assert sum((i + 1) * n for i, n in enumerate(sizes)) == 128
        assert r["max_batch_observed"] == max(i + 1 for i, n in enumerate(sizes) if n)
        assert 0 <= r["p50_us"] <= r["p95_us"] <= r["p99_us"]
        assert r["span_ms"] > 0 and r["rows_s"] > 0
        assert by_key[regime, pair, "single"]["order"] + by_key[regime, pair, "dynamic"]["order"] == 1
    for regime in ("paced", "burst"):
        for policy in ("single", "dynamic"):
            group = [r for r in rows if r["regime"] == regime and r["policy"] == policy]
            print(backend, regime, policy, "median p95 us",
                  round(statistics.median(r["p95_us"] for r in group), 3))
    return rows


def main():
    manifest = {}
    for line in (EVIDENCE / "SHA256SUMS").read_text().splitlines():
        digest, name = line.split("  ", 1)
        assert name not in manifest
        manifest[name] = digest
    assert set(manifest) == {"colab-evidence.zip", "local-audit.zip", "benchmark-local.json"}
    for name, sha in manifest.items():
        assert hashlib.sha256((EVIDENCE / name).read_bytes()).hexdigest() == sha
    with ZipFile(EVIDENCE / "colab-evidence.zip") as z:
        summary = json.loads(z.read("summary.json"))
        assert summary["base_commit"] == "82cd5a4d04857f300e50847a2bd5eec7af51de8b"
        assert summary["tested_index_tree"] == "00bc91cc0ead4ff29bf0065bc6217b61c814878c"
        assert hashlib.sha256(z.read("runtime.patch")).hexdigest() == summary["patch_sha256"]
        gates = summary["gates"]
        assert len(gates) == len(GATES) and {g["name"] for g in gates} == GATES
        for gate in gates:
            name = gate["name"]
            log = z.read(name + ".log")
            assert gate["exit"] == 0 and hashlib.sha256(log).hexdigest() == gate["sha256"]
            for phase, count in COUNTS.items():
                if name.startswith(f"test-phase{phase}-"):
                    assert re.search(rb"Ran " + str(count).encode() + rb" tests?", log)
                    assert re.search(rb"^OK\s*$", log, re.M)
        assert b"Tesla T4" in z.read("gpu.log") and b"7.5" in z.read("gpu.log")
        assert b"release 13.0" in z.read("nvcc.log")
        for mode in ("cpu", "cuda"):
            rows = verify_matrix(z.read(f"benchmark-{mode}.json"), mode)
            assert rows == [json.loads(line) for line in z.read(f"benchmark-{mode}.log").splitlines()]
    rows = verify_matrix((EVIDENCE / "benchmark-local.json").read_bytes(), "cpu")
    with ZipFile(EVIDENCE / "local-audit.zip") as z:
        assert rows == [json.loads(line) for line in z.read("benchmark-local.log").splitlines()]
        assert b"All tests passed." in z.read("full-regression.log")
        assert b"PASS: research artifact validation" in z.read("full-regression.log")
        assert b"Ran 8 tests" in z.read("sanitizers.log") and b"Ran 7 tests" in z.read("helm.log")
        assert b"PASS API-server accepted both chart variants" in z.read("api.log")
        assert b"--- PASS: TestReconcileRealAPI" in z.read("operator.log")
    print("PASS: 14 Colab gates, 72 complete benchmark cells, 9216 verified rows; retained evidence only")


if __name__ == "__main__":
    main()
