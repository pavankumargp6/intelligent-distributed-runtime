# Phase 7H — inference observability and CPU autoscaling

The separate checkpoint-pinned FP32 inference appliance exposes Prometheus
text format at GET `/metrics` on the existing HTTP listener, including
when the batcher is not ready. The endpoint does not enqueue inference or
prune pending work. It shares the bounded HTTP connection/handler pool,
and is not authenticated. The `/health` and `/infer` contracts are unchanged.

## Metric semantics

All names start with `idr_inference_`. Counters reset on process replacement.
Metrics are snapshotted together under the same condition lock as scheduling
state; string formatting happens outside the lock. Histograms have 17 fixed
finite second bounds from 0.0001 to 15, plus +Inf. There are only fixed
batch-size (1–32) and histogram-bound labels; features, model digest,
request IDs and client identities never appear in the exposition.

| Metric suffix | Meaning |
|---|---|
| accepted_requests_total | admitted rows |
| dispatched_requests_total | rows sent to native engine |
| completed_requests_total | successful rows completed by deadline |
| queue_rejections_total | full pending queue (not connection-level rejection) |
| expired_before_dispatch_total / expired_after_dispatch_total | terminal expiry classifications |
| failed_requests_total / cancelled_requests_total / shutdown_discarded_total | terminal outcomes |
| pending_requests / in_flight_requests | occupied queue slots (including not-yet-pruned rows) / active native rows |
| ready / queue_capacity / batch_limit | availability and configured limits |
| batches_total / batches_by_size_total | native batch attempts, including failed attempts |
| queue_wait_seconds | admission to dispatch, one observation per dispatched row |
| engine_rpc_seconds | native RPC, one observation per finished batch attempt including failures |
| successful_request_seconds | admission to native successful completion, excluding HTTP transport |

The admitted total equals all terminal classifications plus pending and
in-flight rows. Engine histogram count may lag dispatch by one active batch.
These are **batcher** counters, not HTTP status totals: invalid bodies,
connection drops, and requests rejected while unavailable are not admitted.
A client can time out before a pending/native request is terminally
classified. Latency percentiles from histograms are bucket estimates, not
exact quantiles; success-only latency excludes unsuccessful rows. Scrapes
are snapshots, not guarantees of application-level availability.

## Scraping and dashboard

Use the existing immutable checkpoint and digest setup from
[INFERENCE_KUBERNETES.md](INFERENCE_KUBERNETES.md). Pass
`--set metrics.scrapeAnnotations=true` to the chart. Annotations are discovery
hints only. For a configured Prometheus instance, append
[`prometheus-scrape.example.yaml`](../packaging/observability/prometheus-scrape.example.yaml)
to its scrape jobs. Change namespace `idr` to the release namespace. The
scraper needs Pod discovery RBAC and same-namespace network access to port
8081; network policy requires CNI enforcement. Scrape individual Pod
endpoints rather than a load-balanced Service, so counter resets and per-Pod
queues are not conflated. Restrict metrics exposure to trusted clients.

Import [the Grafana dashboard](../packaging/observability/idr-inference-dashboard.json)
and select the Prometheus data source and namespace. It uses per-Pod
counter rates, aggregate histogram quantiles, queue/capacity, readiness and
batch-size distribution. The dashboard is a supplied configuration, not
a deployed Grafana instance.

## CPU-only HPA (opt-in)

With metrics-server available, add these values to a **new** CPU release:

```yaml
metrics:
  scrapeAnnotations: true
autoscaling:
  enabled: true
  metric: cpu
  minReplicas: 1
  maxReplicas: 4
  cpuUtilization: 65
```

Alternatively, choose `metric: queue` and `queueAverage: 8`. Select an
average target below the configured queue capacity so sustained backlog can
exceed it. A sampled pending gauge can miss short bursts. That requires
a working Prometheus Adapter (custom.metrics.k8s.io), with the per-Pod
pending gauge exposed and mapped to the Pod resource. The example
[adapter rule](../packaging/observability/prometheus-adapter-rule.example.yaml)
belongs in an existing adapter configuration. Verify the mapping before
enabling autoscaling:
```bash
kubectl get --raw '/apis/custom.metrics.k8s.io/v1beta1'
kubectl get --raw '/apis/custom.metrics.k8s.io/v1beta1/namespaces/idr/pods/*/idr_inference_pending_requests'
kubectl -n idr describe hpa idr-serve
```

The chart defaults to manual replicas. With HPA enabled it omits
Deployment replicas, bounds min/max to 1–16 and sets scale-up to at most
two Pods per 60-second policy period, scale-down to at most one Pod per
60-second period after a 300-second stabilization window. These policies
do not impose a resource quota. Use the same pinned checkpoint in every
replica. When migrating an existing release, inspect replica ownership
and plan for a one-time replica change on enabling/disabling HPA. Limit
CPU and memory with Kubernetes resource requests/limits and quotas.

CUDA replicas must be configured explicitly; HPA is rejected for that
backend. This phase does not implement GPU utilization telemetry (DCGM),
GPU autoscaling, global queue routing, authentication, TLS, multi-tenant
isolation, live adapter-driven scale events, or a production SLO. Kubernetes
admission tests check the HPA manifest, not controller behavior.
