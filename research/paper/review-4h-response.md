# Response to Phase 4H manuscript review

Revision scope: consolidate the existing working research proposal.
No source-code behavior, measured artifact, acceptance gate, or timing
result was changed. This is not a response to a journal acceptance or
an assertion of novelty.

| Concern | Changes in this revision | Status |
|---|---|---|
| Abstract buries dispatch regression | Presents 1.240 span, 1.032 startup-inclusive near parity, and 0.773 dispatch ratio (37.5 vs 48.5 ms, regression in all five pairs) together. Removes earlier headline control-path speedup ratios. | Addressed |
| Small sample and P95 | Five paired six-task bursts, not pooled repeats; Phase 4H table relabels nearest-rank P95 as six-task maximum and explicitly limits inference. | Addressed |
| Event overlap interpretation | The abstract and both streaming results sections use consistent event semantics: intervals may include waiting; neither hardware occupancy nor causality is measured. | Addressed |
| Mechanism attribution | One/two-slot arena configuration comparison only; resource contention, verification, and polling were not separately ablated. | Addressed by limiting claim; profiling remains open |
| Startup dominance | States near parity and that startup dominates tested short bursts. | Addressed |
| Fault evidence | Exact fit, blocked peer, two active failures on service loss, one deadline timeout plus collateral failure, replacement-service completion, oversized pending; separate mock wrong-epoch. | Addressed |
| Verifier correction | Initial failure disclosed. The reset-event count expression was corrected; same count, acceptance checks, seeds, configurations, workload matrix and order on rerun. Final run only; initial failure is not a pass. | Addressed |
| Related work | StarPU report and tutorial, sampled dispatch paper, explicit differences vs IDR; add bibliographic references and limitations. | Targeted comparison addressed; systematic review and native external baseline not complete |
| Central physical placement question | Earlier 4B/4C polling limitation explicit; 4G/4H use explicit routing and do not answer policy superiority. New proposed symmetric event-driven comparison. | Open, protocol drafted |
| Decision overhead | Explicitly unmeasured; propose scoped candidate selection timer, clock overhead and CPU-only scaling microbenchmark. | Open, protocol drafted |
| Phase 4B client ratios | Retain raw medians as polling-quantized observations for provenance; remove misleading ratio claims from text. | Addressed |
| Notation | Define task, workload key, device/worker, hats and separate service estimate vs waiting. Use consistent key/device indexing; define unaligned payload bytes and aligned reservation set. | Addressed |
| CUDA reference version | Pin both CUDA API and programming guide references to archive 13.0.0, matching the tested 13.0 toolkit release family (toolkit build 13.0.88). | Addressed |

See the [physical placement protocol](../evaluation-next.md) and
[related-work comparison](../related-work.md). Existing evidence remains
in the repository and can be replayed using the original verifiers.
