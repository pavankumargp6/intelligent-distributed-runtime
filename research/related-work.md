# Targeted related-work comparison (not a systematic novelty assessment)

The following primary works were selected for direct conceptual relevance
to the current independent-job scheduling question. This is not an
exhaustive or systematic survey; no superiority or novelty claim follows
from the comparison.

| Work | Policy or mechanism | Relationship to IDR and required comparison |
|---|---|---|
| Topcuoglu, Hariri and Wu (2002), [HEFT/CPOP](https://doi.org/10.1109/71.993206) | DAG scheduling with predicted finish time. | IDR's online independent tasks have no DAG ranking; earliest finish alone is not novel. Compare static earliest finish, not label the IDR candidate selector a full HEFT implementation. |
| Augonnet, Thibault and Namyst (2010), [StarPU technical report RR-7240](https://inria.hal.science/inria-00467677), §§5.3.1–5.3.3 and 6 | Predicted processor availability plus compute, a locality-sensitive transfer penalty, and prefetch to overlap movement with work. Automatic performance-model construction. | Strongest conceptual antecedent for IDR's additive score and calibration. IDR uses task-keyed estimates without coherent data copies or DAG prefetch. No novelty claim for these cost terms. |
| Augonnet et al. (2011), [StarPU journal paper](https://doi.org/10.1002/cpe.1631); StarPU [1.4.12 handbook, §§13.1–13.2](https://files.inria.fr/starpu/doc/html/Scheduling.html); [2014 tutorial](https://starpu.gitlabpages.inria.fr/tutorials/2014-05-PATC/) (illustration) | Unified task/data library; eager shared ready queue versus model-based dmda with transfer estimates; the tutorial illustrates prefetch. | The proposed comparison must include a simple first-fit policy and a transfer-aware baseline. A native StarPU comparison should use matching task/data contracts, with IDR durability costs accounted for separately. No external benchmark has yet been run. |
| Mitzenmacher (2001), [Power of Two Choices](https://doi.org/10.1109/71.963420) | Sample servers with replacement and choose shortest queue in an idealized homogeneous FIFO model with Poisson arrivals and exponential service. | A low-information comparator for cost-aware placement: sample compatible memory-feasible workers and select the least occupied. With two eligible workers sampling both without replacement is full scan. Heterogeneous service rates and pull eligibility violate the classical assumptions; no theoretical transfer of the guarantee. A separate many-worker controlled homogeneous study is proposed in the evaluation roadmap. |
| Moritz et al. (2018), [Ray](https://www.usenix.org/conference/osdi18/presentation/moritz) | Distributed dynamic tasks and actors. | Compare model, placement, and fault semantics; durable distributed task execution is not itself a novel idea. |
| Narayanan et al. (2020), [Gavel](https://www.usenix.org/conference/osdi20/presentation/narayanan-deepak) | Heterogeneity-aware allocation for deep learning using effective throughput. | Different workload and optimization objective; no comparative performance conclusion. |

## Scope and next work

The paper's supported contribution is a working experimental artifact that
integrates explicit device routing, task durability, bounded reservations,
and verified physical workloads. Cost-model superiority and algorithmic
novelty remain unestablished. IDR has not implemented StarPU or its data
management, and no claim of superior failure semantics follows from these
architectural differences. The next physical study must vary placement
policy while keeping dispatch symmetric and otherwise fixed. See
[proposed placement protocol](evaluation-next.md).

The source-selection process was targeted: availability/compute/transfer
prediction in CPU/GPU runtimes, low-information sampled dispatch, and the
existing DAG, distributed-task and training-job precedents. A broader
review should search recent systems/HPC literature, record search dates,
inclusion and exclusion decisions, inspect citation chains, and compare
task-data, scheduling, resource, and durability assumptions before any
submission.
