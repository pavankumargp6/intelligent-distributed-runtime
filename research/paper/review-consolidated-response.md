# Response to the consolidated manuscript review

Scope: working research report, not a new experiment. The measured
data, runtime implementation and acceptance gates are unchanged.

| Concern | Revision |
|---|---|
| Title, opening and genre | Reframe as "Toward Cost-Aware Placement in a Durable CPU–GPU Runtime: Feasibility and Control-Path Measurements"; explicitly deny an established physical placement superiority claim in title framing, abstract and opening. Use "working research report" for the document. |
| Phase 4C ranking and overlap | Remove ranking claims without substituting an unsupported equivalence claim. Add observed min–max ranges for three bursts per policy and identify the long idle-static burst. Relabel P95/P99 as the 12-task maximum. |
| Phase 4H attribution and overlap | Identify the one/two-stream metric as a configuration comparison, not a mechanism ablation. State overlap observed in all five two-stream bursts, without using that observation as proof of hardware concurrency or causality. |
| Fault-injection wording | Distinguish native service termination/deadline tests and collateral active-task failure from the separate mock wrong-epoch test. No hardware fault claim. |
| Primary StarPU policy source | Cite official StarPU 1.4.12 handbook §§13.1–13.2 for eager and dmda; retain journal/report precedent and tutorial only for illustration. |
| Scope of sampled dispatch | Distinguish replacement vs distinct sampling; propose a separate homogeneous many-worker study against one draw and full shortest-queue scan under controlled queueing assumptions. Not part of the Phase 5A matrix. |
| Notation and Phase 2 count | Explicitly define tilde as regularized estimate. The shrink-only contrast has 30 negative, five zero and 25 positive mean paired P95 percentage changes; all 30 seed-level P95 differences are zero in each tied cell. The sign of mean absolute microsecond change is a different statistic (29/5/26). |
| Calibration continuity | Table 4 costs are full O+C+X estimates for idle candidates. Fresh Phase 4C calibration uses that same accounting rule to initialize the aggregate service EWMA, with new heavy-cell repeat count; later observations update aggregate service directly. |
| Abstract and presentation | Condense; state synthetic sign counts, define One/Two ratio column, use official OSDI 20 Gavel pagination (481–498). |

## Reproducible evidence checks

From the repository root, the archived Phase 2 sign counts and Phase 4C
overlap ranges can be checked without a GPU:

```python
from collections import Counter
from pathlib import Path
import json
import statistics

root = Path("research/results")
cells = json.loads((root / "phase2/summary.json").read_text())["cells"]
for key in ("shrink_minus_adaptive", "risk_minus_adaptive",
            "confidence_minus_adaptive"):
    rows = [c["contrasts"][key]["p95_us"] for c in cells]
    signs = Counter((r["pct"]["mean"] > 0) - (r["pct"]["mean"] < 0)
                    for r in rows)
    print(key, [signs[-1], signs[0], signs[1]])
    if key == "shrink_minus_adaptive":
        assert all(r["seed_ties"] == 30 for r in rows
                   if r["pct"]["mean"] == 0)
s = json.loads((root / "phase4c/repeat/phase4c-native/verified-summary.json").read_text())
for policy in s["aggregate"]:
    vals = [b["overlap_us"] / 1000 for b in s["per_burst"]
            if b["policy"] == policy["policy"]]
    print(policy["policy"], statistics.median(vals), min(vals), max(vals))
```

Physical policy superiority, real decision overhead, causal profiling,
the separate sampled-dispatch study, and the external StarPU benchmark
remain open. The report makes no claim of novelty or journal readiness.
