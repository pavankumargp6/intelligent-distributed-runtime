"""Bounded Prometheus exposition; durations are recorded using monotonic time."""
from bisect import bisect_left

BUCKETS_US = (100, 250, 500, 1000, 2500, 5000, 10000, 25000, 50000,
              100000, 250000, 500000, 1000000, 2500000, 5000000, 10000000, 15000000)
PREFIX = "idr_inference_"


class Histogram:
    """Noncumulative internal buckets; caller serializes access."""
    def __init__(self):
        self.bins = [0] * (len(BUCKETS_US) + 1)
        self.total = 0

    def observe(self, us):
        self.bins[bisect_left(BUCKETS_US, us)] += 1
        self.total += us

    def snapshot(self):
        return tuple(self.bins), self.total


COUNTERS = {
    "accepted": ("accepted_requests_total", "Requests admitted to the bounded queue."),
    "dispatched": ("dispatched_requests_total", "Rows dispatched to the native engine."),
    "requests": ("completed_requests_total", "Successful native results completed before their deadline."),
    "batches": ("batches_total", "Native batch dispatch attempts."),
    "rejected": ("queue_rejections_total", "Requests rejected because the pending queue was full."),
    "expired_before_dispatch": ("expired_before_dispatch_total", "Admitted rows expired while pending."),
    "expired_after_dispatch": ("expired_after_dispatch_total", "Dispatched rows completed after their deadline."),
    "failed_requests": ("failed_requests_total", "Admitted rows failed due to engine failure."),
    "cancelled": ("cancelled_requests_total", "Cancelled pending rows removed from the queue."),
    "shutdown_discarded": ("shutdown_discarded_total", "Pending rows discarded on shutdown."),
}
GAUGES = {
    "ready": ("ready", "One if accepting work, otherwise zero."),
    "pending": ("pending_requests", "Rows currently occupying the pending queue, including unpruned rows."),
    "in_flight": ("in_flight_requests", "Rows dispatched but not yet classified."),
    "capacity": ("queue_capacity", "Configured pending queue capacity."),
    "batch_limit": ("batch_limit", "Configured maximum native batch size."),
}
HISTOGRAMS = {
    "queue": ("queue_wait_seconds", "Admission to dispatch duration for dispatched rows."),
    "engine": ("engine_rpc_seconds", "Native batch RPC duration, including failed calls."),
    "success": ("successful_request_seconds", "Admission to native completion for successful rows; excludes HTTP transport."),
}


def seconds(us):
    return f"{us / 1000000:.6f}".rstrip("0").rstrip(".") or "0"


def render(stats, histograms):
    lines = []

    def family(name, kind, help_text):
        name = PREFIX + name
        lines.extend([f"# HELP {name} {help_text}", f"# TYPE {name} {kind}"])
        return name
    for mapping, kind in ((COUNTERS, "counter"), (GAUGES, "gauge")):
        for key, (name, description) in mapping.items():
            lines.append(f"{family(name, kind, description)} {int(stats[key])}")
    name = family("batches_by_size_total", "counter", "Native batch attempts by exact row count.")
    for size in range(1, 33):
        count = stats["batch_sizes"][size - 1] if size <= len(stats["batch_sizes"]) else 0
        lines.append(f'{name}{{size="{size}"}} {count}')
    for key, (metric, description) in HISTOGRAMS.items():
        name = family(metric, "histogram", description)
        bins, total = histograms[key]
        count = 0
        for bound, value in zip(BUCKETS_US, bins):
            count += value
            lines.append(f'{name}_bucket{{le="{seconds(bound)}"}} {count}')
        count += bins[-1]
        lines.extend([f'{name}_bucket{{le="+Inf"}} {count}',
                      f"{name}_sum {seconds(total)}", f"{name}_count {count}"])
    return "\n".join(lines) + "\n"
