# Literature review — initial seed, not a novelty assessment

| Work | Relevant idea | Distinction to investigate (not established novelty) |
|---|---|---|
| Topcuoglu, Hariri and Wu (2002), [HEFT/CPOP](https://doi.org/10.1109/71.993206) | Heterogeneous DAG scheduling; a processor is selected using estimated earliest finish time. | IDR's proposed scope is independently arriving jobs, online estimates and worker-pull durability. An online earliest-finish baseline is not the full HEFT algorithm. |
| Augonnet, Thibault, Namyst and Wacrenier (2011), [StarPU](https://doi.org/10.1002/cpe.1631) | Unified heterogeneous task runtime, data management and configurable scheduling. | Investigate existing performance models, locality and transfer-aware strategies before defining contribution. |
| Moritz et al. (2018), [Ray](https://www.usenix.org/conference/osdi18/presentation/moritz) | A distributed dynamic task and actor execution engine. | Study resource-aware placement, data locality and fault tolerance; avoid suggesting durable distributed task execution is new. |
| Narayanan et al. (2020), [Gavel](https://www.usenix.org/conference/osdi20/presentation/narayanan-deepak) | Heterogeneity-aware cluster scheduling for deep learning using effective throughput. | Compare scope (short tasks versus training jobs) and optimization objective; performance results are not directly comparable. |

Next search: online heterogeneous scheduling with transfer costs and unknown execution times; CPU/GPU task runtimes; online cost prediction; work-stealing and pull-based placement; fault-aware task scheduling. Read full papers, collect baselines and assumptions, check citation chains and recent conference work. Track inclusion/exclusion and gaps. No novelty conclusion from this seed list.
