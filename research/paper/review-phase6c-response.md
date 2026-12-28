# Response to the Phase 6C manuscript review

Scope: manuscript and documentation consolidation only. No new physical
measurements, changes to production runtime code, changes to test gates,
retuning, or replacements of failed observations.

| Review concern | Manuscript revision |
|---|---|
| Inconsistent gate denominators | Section 17 now defines a gate as a top-level command/marker verdict and provides one cross-phase ledger table. Phase 6C local is 15/15 main + 5/5 supplemental = 20/20; Colab is 35/35 main + 5/5 supplemental = 40/40. Phase 6A separate sanitizer runs and Phase 6B's corrected single control are listed separately. Earlier 29/31, 31/33 and 21/24 outcomes are retained without pooling. The first 6A run's exact gate breakdown is unavailable because its raw archive was not recovered. The exact retained gate IDs, pass/fail and reported skips are listed in [audit-gate-ledger.md](audit-gate-ledger.md). |
| Single rerun and occupancy wording | The abstract now leads the overlap statement with the two earlier recovered 11/12 polling observations and unrecovered strict failure before the one fresh replay per configuration. No repeatability, occupancy benefit or simultaneous-kernel claim. |
| Section 10.2 cross-reference | The original Phase 4C 12/12 observation is labeled as that original run and cross-referenced to the later failures and single passing polling rerun in Sections 17–17.2. |
| Harness emphasis and primary result | Opening, abstract and conclusion lead with the pre-specified inconclusive held-out result, including both paired estimates and intervals in the abstract. No demonstrated static-EFT benefit is not proof of zero effect, equivalence or first-fit superiority. Earlier audit prose is consolidated; the full protocols, logs and numerical measurements remain in the artifact READMEs and archives. |
| HA unit coverage change | The Phase 6C candidate change log names the previously uncalled `test_status()` regression test and explicitly identifies expanded coverage rather than a production protocol change. No pass is assigned retroactively to earlier gates. |

The output remains a working research report suitable for review as a
bounded preprint, not a submitted or accepted article. No claim of
scheduler novelty, broad placement superiority, repeatable natural
overlap or production readiness is made.
