# syntax=docker/dockerfile:1
#
# Build:
#   docker build -f packaging/Dockerfile -t idr:0.6.0 .
#
# Run a coordinator (secure mode is mandatory outside loopback):
#   docker run --rm -p 5001:5001 -p 8080:8080 \
#     -e IDR_WORKER_SECRET=... -e IDR_CLIENT_SECRET=... \
#     -e IDR_BIND_ADDR=0.0.0.0 -e IDR_METRICS_BIND=0.0.0.0 \
#     -v idr-data:/var/lib/idr idr:0.6.0 coordinator
#
# Run a worker:
#   docker run --rm -e IDR_WORKER_SECRET=... -e IDR_CLIENT_SECRET=... \
#     -e IDR_COORDINATOR_HOST=coordinator idr:0.6.0 worker 1

FROM debian:bookworm-slim AS build

RUN apt-get update \
 && apt-get install -y --no-install-recommends build-essential ca-certificates \
 && rm -rf /var/lib/apt/lists/*

WORKDIR /src
COPY Makefile VERSION ./
COPY src ./src
COPY tests ./tests
COPY research/workloads ./research/workloads
RUN make -j2 all workloads

FROM debian:bookworm-slim

RUN apt-get update \
 && apt-get install -y --no-install-recommends ca-certificates \
 && rm -rf /var/lib/apt/lists/* \
 && useradd --system --uid 10001 --home /var/lib/idr --shell /usr/sbin/nologin idr \
 && install -d -o idr -g idr /var/lib/idr

COPY --from=build /src/build/runtime_server /usr/local/bin/runtime_server
COPY --from=build /src/build/worker_agent /usr/local/bin/worker_agent
COPY --from=build /src/build/idrctl /usr/local/bin/idrctl
COPY --from=build /src/build/client_submit /usr/local/bin/client_submit
COPY --from=build /src/build/client_query /usr/local/bin/client_query
COPY --from=build /src/build/idr-workload /usr/local/bin/idr-workload
COPY packaging/docker/entrypoint.sh /usr/local/bin/entrypoint.sh
COPY packaging/kubernetes/worker-entrypoint.sh /usr/local/bin/idr-k8s-worker
RUN chmod 0755 /usr/local/bin/entrypoint.sh /usr/local/bin/idr-k8s-worker

USER idr
WORKDIR /var/lib/idr

ENV IDR_WAL_PATH=/var/lib/idr/idr.wal \
    IDR_METRICS_PORT=8080 \
    IDR_COORDINATOR_HOST=127.0.0.1

EXPOSE 5001 8080

HEALTHCHECK --interval=30s --timeout=5s --retries=3 \
    CMD ["/usr/local/bin/idrctl", "status"]

ENTRYPOINT ["/usr/local/bin/entrypoint.sh"]
CMD ["coordinator"]
