"""Repeat the Phase 4C matrix using event dispatch, not the legacy polling transport."""
import argparse
import hashlib
import json
from pathlib import Path
import random
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "research" / "workloads"))
from auto_concurrent_experiment import CASES, POLICIES, TRACE_SEEDS, run_burst, trace
from auto_placement_experiment import calibrate, invoke, write_jsonl
from runtime_smoke import checked
from verify_concurrent_evidence import verify


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build", type=Path, default=ROOT / "build")
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    out = args.output.resolve()
    out.mkdir(parents=True, exist_ok=False)
    build = args.build.resolve()
    cpu, cuda = build / "idr-workload", build / "idr-workload-cuda"
    all_rows, all_events, all_records, all_refs, order = [], [], [], [], []
    status = dict(state="failed", mode="physical_native", dispatch="event",
                  protocol="replay-paced-v2", tasks=0, bursts=0, records=0)
    try:
        probe = json.loads(subprocess.check_output(
            [str(cuda), "--probe", "cuda", "0"], text=True, timeout=30))
        checked(probe["mode"] == "native" and probe["backend"] == "cuda",
                "physical CUDA required")
        (out / "gpu-probe.json").write_text(json.dumps(probe, indent=2) + "\n")
        calibrate(cpu, cuda, out, CASES)
        for seed in TRACE_SEEDS:
            jobs = trace(seed)
            refs = {j["seed"]: invoke(cpu, "cpu", (j["kind"], j["size"], 1),
                                      j["seed"])["digest"] for j in jobs}
            all_refs.extend(dict(trace_seed=seed, **j, digest=refs[j["seed"]]) for j in jobs)
            write_jsonl(out / "references.jsonl", all_refs)
            run_order = list(POLICIES)
            random.Random(seed + 10000).shuffle(run_order)
            for policy in run_order:
                print("RUN event burst", seed, policy, len(jobs), flush=True)
                rows, events, records = run_burst(
                    build, out / "profile.txt", policy, seed, jobs, refs, False, out,
                    event_dispatch=True)
                all_rows.extend(rows)
                all_events.extend(events)
                all_records.extend(records)
                order.append(dict(trace_seed=seed, policy=policy))
                write_jsonl(out / "evaluation.jsonl", all_rows)
                write_jsonl(out / "events.jsonl", all_events)
                write_jsonl(out / "worker_records.jsonl", all_records)
                write_jsonl(out / "run_order.jsonl", order)
                print("COLLECTED event burst", seed, policy, len(rows), flush=True)
        status.update(state="passed", binary_sha256={
            backend: hashlib.sha256(binary.read_bytes()).hexdigest()
            for backend, binary in (("cpu", cpu), ("cuda", cuda))})
    except Exception as exc:
        status.update(error=str(exc))
        raise
    finally:
        status.update(tasks=len(all_rows), bursts=len(order), records=len(all_records))
        (out / "status.json").write_text(json.dumps(status, indent=2, sort_keys=True) + "\n")
    # The unchanged Phase 4C verifier independently replays every task,
    # prediction/update and digest and requires positive occupancy in each burst.
    report = verify(out, diagnose_overlap=True)
    report["dispatch"] = "event"
    (out / "verified-summary.json").write_text(json.dumps(report, indent=2, sort_keys=True) + "\n")
    for burst in report["per_burst"]:
        print("OVERLAP", burst["trace_seed"], burst["policy"], burst["overlap_us"], flush=True)
    print(json.dumps({k: report[k] for k in (
        "dispatch", "mode", "concurrency_gate_passed", "overlap_bursts",
        "tasks", "bursts", "records", "updates", "margin_dispatches")}, sort_keys=True), flush=True)
    # Diagnostic mode verifies the same checks but reports every overlap.
    # Never treat a zero-overlap cell as a success.
    if not report["concurrency_gate_passed"]:
        raise SystemExit("FAIL: no observed simultaneous worker occupancy")
    strict = verify(out)
    checked(strict["concurrency_gate_passed"], "strict verifier rejected event matrix")
    print("PASS: unchanged strict verifier, all event-driven bursts overlap", flush=True)


if __name__ == "__main__":
    main()
