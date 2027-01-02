# Intelligent Distributed Runtime — build and test targets

CC       ?= gcc
CFLAGS   ?= -Wall -Wextra -Isrc
BUILD    ?= build
PREFIX   ?= /usr/local
DESTDIR  ?=

VERSION  := $(shell cat VERSION 2>/dev/null || echo dev)
VERSION_CFLAGS = -DIDR_VERSION=\"$(VERSION)\"
CFLAGS += $(VERSION_CFLAGS)

# TLS support (optional, requires mbedTLS)
ifeq ($(IDR_TLS),1)
    TLS_SRCS = src/tls.c
    TLS_CFLAGS = -DIDR_TLS_MBEDTLS
    TLS_LIBS = -lmbedtls -lmbedx509 -lmbedcrypto
else
    TLS_SRCS =
    TLS_CFLAGS =
    TLS_LIBS =
endif

COMMON_SRCS = \
    src/network_protocol.c src/runtime_endpoint.c src/runtime_limits.c \
    src/wire_fields.c \
    src/sha256.c \
    src/hmac.c \
    src/auth.c \
    src/auth_config.c \
    src/policy.c \
    src/ha_protocol.c \
    $(TLS_SRCS)

COORDINATOR_SRCS = \
    src/log.c \
    src/wal.c \
    src/recovery.c \
	src/metrics_json.c \
    src/metrics_http.c \
    src/config.c \
    src/ha.c \
    src/ha_config.c \
    $(COMMON_SRCS) \
    src/runtime_server_main.c \
    src/runtime_server.c \
    src/runtime.c \
    src/worker_registry.c \
    src/task_manager.c \
    src/task_queue.c \
    src/scheduler.c \
    src/worker_pool.c \
    src/worker.c \
    src/worker_resources.c \
    src/process_info.c \
    src/cpu_monitor.c \
    src/task_executor.c \
    src/task_metrics.c \
    src/runtime_stats.c \
    src/worker_registration.c \
    src/coordinator_tasks.c \
    src/coordinator_handlers.c \
    src/connection_pool.c

WORKER_SRCS = \
    src/log.c \
    $(COMMON_SRCS) \
    src/worker_agent.c \
    src/persistent_worker.c \
    src/worker.c \
    src/worker_resources.c \
    src/process_info.c \
    src/cpu_monitor.c \
    src/worker_registration.c \
    src/worker_registration_client.c \
    src/worker_task_client.c \
    src/worker_connection.c \
    src/task_executor.c \
    src/task_metrics.c

CLIENT_SUBMIT_SRCS = \
    $(COMMON_SRCS) \
    src/log.c \
    tests/client_submit.c \
    src/client_connection.c

CLIENT_PERSISTENT_SUBMIT_SRCS = \
    $(COMMON_SRCS) \
    src/log.c \
    tests/client_persistent_submit.c \
    src/client_connection.c

CLIENT_QUERY_SRCS = \
    $(COMMON_SRCS) \
    src/log.c \
    tests/client_query.c

CLIENT_STATUS_SRCS = \
    $(COMMON_SRCS) \
    src/log.c \
    tests/client_status.c

IDRCTL_SRCS = \
    $(COMMON_SRCS) \
    src/log.c \
    src/wal.c \
    src/idrctl.c \
    src/client_connection.c

COORDINATOR_BIN   = $(BUILD)/runtime_server
WORKER_BIN        = $(BUILD)/worker_agent
CLIENT_SUB_BIN         = $(BUILD)/client_submit
CLIENT_PERSISTENT_BIN  = $(BUILD)/client_persistent_submit
CLIENT_QRY_BIN         = $(BUILD)/client_query
CLIENT_STATUS_BIN      = $(BUILD)/client_status
IDRCTL_BIN             = $(BUILD)/idrctl

ASAN_BUILD  = $(BUILD)/asan
ASAN_CFLAGS = $(CFLAGS) -g -O1 \
	      -fsanitize=address,undefined \
	      -fno-omit-frame-pointer

ASAN_COORDINATOR   = $(ASAN_BUILD)/runtime_server
ASAN_WORKER        = $(ASAN_BUILD)/worker_agent
ASAN_CLIENT_SUB    = $(ASAN_BUILD)/client_submit
ASAN_CLIENT_QRY    = $(ASAN_BUILD)/client_query
ASAN_CLIENT_STATUS = $(ASAN_BUILD)/client_status

UBSAN_BUILD  = $(BUILD)/ubsan
UBSAN_CFLAGS = $(CFLAGS) -g -O1 \
	       -fsanitize=undefined \
	       -fno-omit-frame-pointer

UBSAN_COORDINATOR   = $(UBSAN_BUILD)/runtime_server
UBSAN_WORKER        = $(UBSAN_BUILD)/worker_agent
UBSAN_CLIENT_SUB    = $(UBSAN_BUILD)/client_submit
UBSAN_CLIENT_QRY    = $(UBSAN_BUILD)/client_query
UBSAN_CLIENT_STATUS = $(UBSAN_BUILD)/client_status

ANALYZER_BUILD  = $(BUILD)/analyzer
ANALYZER_CFLAGS = $(CFLAGS) -g -O0 -fanalyzer

ANALYZER_COORDINATOR   = $(ANALYZER_BUILD)/runtime_server
ANALYZER_WORKER        = $(ANALYZER_BUILD)/worker_agent
ANALYZER_CLIENT_SUB    = $(ANALYZER_BUILD)/client_submit
ANALYZER_CLIENT_QRY    = $(ANALYZER_BUILD)/client_query
ANALYZER_CLIENT_STATUS = $(ANALYZER_BUILD)/client_status

.PHONY: all asan ubsan analyzer test sanitizers coverage fuzz clean help bench bench-single bench-runs soak soak-smoke release release-sign tag install

all: $(COORDINATOR_BIN) $(WORKER_BIN) \
     $(CLIENT_SUB_BIN) $(CLIENT_PERSISTENT_BIN) $(CLIENT_QRY_BIN) $(CLIENT_STATUS_BIN) \
     $(IDRCTL_BIN) $(BUILD)/raw_submit $(BUILD)/client_metrics $(BUILD)/idr-devices
	@echo ""
	@echo "Build complete:"
	@echo "  $(COORDINATOR_BIN)"
	@echo "  $(WORKER_BIN)"
	@echo "  $(CLIENT_SUB_BIN)"
	@echo "  $(CLIENT_PERSISTENT_BIN)"
	@echo "  $(CLIENT_QRY_BIN)"
	@echo "  $(CLIENT_STATUS_BIN)"
	@echo "  $(IDRCTL_BIN)"
	@echo "  $(BUILD)/idr-devices (experimental)"

$(BUILD)/idr-devices: src/idr_devices.c src/device_inventory.c src/device_inventory.h
	@mkdir -p $(BUILD)
	$(CC) $(CFLAGS) src/idr_devices.c src/device_inventory.c -o $@

.PHONY: test-device

test-device: $(BUILD)/idr-devices
	$(CC) $(CFLAGS) tests/device_research_test.c src/device_inventory.c src/device_cost.c -o $(BUILD)/device_research_test
	$(BUILD)/device_research_test
	$(BUILD)/idr-devices
	$(BUILD)/idr-devices --mock

$(BUILD)/raw_submit: tests/raw_submit.c $(COMMON_SRCS) src/log.c
	$(CC) $(CFLAGS) tests/raw_submit.c $(COMMON_SRCS) src/log.c -o $@

$(COORDINATOR_BIN): $(COORDINATOR_SRCS) VERSION
	@mkdir -p $(BUILD)
	$(CC) $(CFLAGS) $(TLS_CFLAGS) $(filter %.c,$^) $(TLS_LIBS) -o $@

$(WORKER_BIN): $(WORKER_SRCS) VERSION
	@mkdir -p $(BUILD)
	$(CC) $(CFLAGS) $(TLS_CFLAGS) $(filter %.c,$^) $(TLS_LIBS) -o $@

$(CLIENT_SUB_BIN): $(CLIENT_SUBMIT_SRCS) VERSION
	@mkdir -p $(BUILD)
	$(CC) $(CFLAGS) $(TLS_CFLAGS) $(filter %.c,$^) $(TLS_LIBS) -o $@

$(CLIENT_PERSISTENT_BIN): $(CLIENT_PERSISTENT_SUBMIT_SRCS) VERSION
	@mkdir -p $(BUILD)
	$(CC) $(CFLAGS) $(TLS_CFLAGS) $(filter %.c,$^) $(TLS_LIBS) -o $@

$(CLIENT_QRY_BIN): $(CLIENT_QUERY_SRCS) VERSION
	@mkdir -p $(BUILD)
	$(CC) $(CFLAGS) $(TLS_CFLAGS) $(filter %.c,$^) $(TLS_LIBS) -o $@

$(CLIENT_STATUS_BIN): $(CLIENT_STATUS_SRCS) VERSION
	@mkdir -p $(BUILD)
	$(CC) $(CFLAGS) $(TLS_CFLAGS) $(filter %.c,$^) $(TLS_LIBS) -o $@

$(IDRCTL_BIN): $(IDRCTL_SRCS) VERSION
	@mkdir -p $(BUILD)
	$(CC) $(CFLAGS) $(TLS_CFLAGS) $(filter %.c,$^) $(TLS_LIBS) -o $@

asan: $(ASAN_COORDINATOR) $(ASAN_WORKER) \
      $(ASAN_CLIENT_SUB) $(ASAN_CLIENT_QRY) $(ASAN_CLIENT_STATUS)
	@echo ""
	@echo "ASAN build complete: $(ASAN_BUILD)/"

$(ASAN_COORDINATOR): $(COORDINATOR_SRCS)
	@mkdir -p $(ASAN_BUILD)
	$(CC) $(ASAN_CFLAGS) $(TLS_CFLAGS) $^ $(TLS_LIBS) -o $@

$(ASAN_WORKER): $(WORKER_SRCS)
	@mkdir -p $(ASAN_BUILD)
	$(CC) $(ASAN_CFLAGS) $(TLS_CFLAGS) $^ $(TLS_LIBS) -o $@

$(ASAN_CLIENT_SUB): $(CLIENT_SUBMIT_SRCS)
	@mkdir -p $(ASAN_BUILD)
	$(CC) $(ASAN_CFLAGS) $(TLS_CFLAGS) $^ $(TLS_LIBS) -o $@

$(ASAN_CLIENT_QRY): $(CLIENT_QUERY_SRCS)
	@mkdir -p $(ASAN_BUILD)
	$(CC) $(ASAN_CFLAGS) $(TLS_CFLAGS) $^ $(TLS_LIBS) -o $@

$(ASAN_CLIENT_STATUS): $(CLIENT_STATUS_SRCS)
	@mkdir -p $(ASAN_BUILD)
	$(CC) $(ASAN_CFLAGS) $(TLS_CFLAGS) $^ $(TLS_LIBS) -o $@

ubsan: $(UBSAN_COORDINATOR) $(UBSAN_WORKER) \
       $(UBSAN_CLIENT_SUB) $(UBSAN_CLIENT_QRY) $(UBSAN_CLIENT_STATUS)
	@echo ""
	@echo "UBSan build complete: $(UBSAN_BUILD)/"
	@echo "Run these binaries directly; UBSan errors print to stderr."

$(UBSAN_COORDINATOR): $(COORDINATOR_SRCS)
	@mkdir -p $(UBSAN_BUILD)
	$(CC) $(UBSAN_CFLAGS) $(TLS_CFLAGS) $^ $(TLS_LIBS) -o $@

$(UBSAN_WORKER): $(WORKER_SRCS)
	@mkdir -p $(UBSAN_BUILD)
	$(CC) $(UBSAN_CFLAGS) $(TLS_CFLAGS) $^ $(TLS_LIBS) -o $@

$(UBSAN_CLIENT_SUB): $(CLIENT_SUBMIT_SRCS)
	@mkdir -p $(UBSAN_BUILD)
	$(CC) $(UBSAN_CFLAGS) $(TLS_CFLAGS) $^ $(TLS_LIBS) -o $@

$(UBSAN_CLIENT_QRY): $(CLIENT_QUERY_SRCS)
	@mkdir -p $(UBSAN_BUILD)
	$(CC) $(UBSAN_CFLAGS) $(TLS_CFLAGS) $^ $(TLS_LIBS) -o $@

$(UBSAN_CLIENT_STATUS): $(CLIENT_STATUS_SRCS)
	@mkdir -p $(UBSAN_BUILD)
	$(CC) $(UBSAN_CFLAGS) $(TLS_CFLAGS) $^ $(TLS_LIBS) -o $@

analyzer: $(ANALYZER_COORDINATOR) $(ANALYZER_WORKER) \
	  $(ANALYZER_CLIENT_SUB) $(ANALYZER_CLIENT_QRY) $(ANALYZER_CLIENT_STATUS)
	@echo ""
	@echo "Static analysis complete: $(ANALYZER_BUILD)/"
	@echo "If no diagnostics appeared above, the analysis found nothing."
	@echo "The binaries here are not intended to be run; see make asan or make ubsan."

# Run the unit and end-to-end tests under AddressSanitizer/UBSan.
sanitizers:
	@bash scripts/run_sanitizers.sh asan

# Run the suite with gcov and write build/coverage/coverage.xml.
coverage:
	@bash scripts/coverage.sh

# Build and run the libFuzzer targets for 60 seconds each (requires clang).
fuzz:
	@bash scripts/fuzz_smoke.sh 60

$(ANALYZER_COORDINATOR): $(COORDINATOR_SRCS)
	@mkdir -p $(ANALYZER_BUILD)
	$(CC) $(ANALYZER_CFLAGS) $(TLS_CFLAGS) $^ $(TLS_LIBS) -o $@

$(ANALYZER_WORKER): $(WORKER_SRCS)
	@mkdir -p $(ANALYZER_BUILD)
	$(CC) $(ANALYZER_CFLAGS) $(TLS_CFLAGS) $^ $(TLS_LIBS) -o $@

$(ANALYZER_CLIENT_SUB): $(CLIENT_SUBMIT_SRCS)
	@mkdir -p $(ANALYZER_BUILD)
	$(CC) $(ANALYZER_CFLAGS) $(TLS_CFLAGS) $^ $(TLS_LIBS) -o $@

$(ANALYZER_CLIENT_QRY): $(CLIENT_QUERY_SRCS)
	@mkdir -p $(ANALYZER_BUILD)
	$(CC) $(ANALYZER_CFLAGS) $(TLS_CFLAGS) $^ $(TLS_LIBS) -o $@

$(ANALYZER_CLIENT_STATUS): $(CLIENT_STATUS_SRCS)
	@mkdir -p $(ANALYZER_BUILD)
	$(CC) $(ANALYZER_CFLAGS) $(TLS_CFLAGS) $^ $(TLS_LIBS) -o $@



test-connection-pool:
	@mkdir -p $(BUILD)
	@echo "===== connection pool unit test ====="
	$(CC) $(CFLAGS) $(TLS_CFLAGS) tests/connection_pool_test.c \
	    src/connection_pool.c src/network_protocol.c src/runtime_endpoint.c src/log.c \
	    src/runtime_limits.c \
	    src/sha256.c src/hmac.c src/auth.c src/auth_config.c \
	    -o $(BUILD)/connection_pool_test
	$(BUILD)/connection_pool_test
	@echo ""
test-scheduler-order:
	@mkdir -p $(BUILD)
	$(CC) $(CFLAGS) tests/scheduler_order_test.c src/scheduler.c src/task_queue.c \
	    src/task_manager.c src/worker_pool.c src/worker_registry.c src/worker_resources.c src/task_metrics.c src/log.c \
	    -o $(BUILD)/scheduler_order_test
	$(BUILD)/scheduler_order_test

test-cuda-routing:
	@mkdir -p $(BUILD)
	$(CC) $(CFLAGS) -Werror tests/cuda_routing_test.c src/scheduler.c src/task_queue.c \
	    src/task_manager.c src/worker_pool.c src/worker_registry.c src/worker_resources.c \
	    src/worker_registration.c src/task_metrics.c src/log.c -o $(BUILD)/cuda_routing_test
	$(BUILD)/cuda_routing_test

test-auto-placement:
	@mkdir -p $(BUILD)
	$(CC) $(CFLAGS) -Werror tests/auto_placement_test.c src/scheduler.c src/task_queue.c \
	    src/task_manager.c src/worker_pool.c src/worker_registry.c src/worker_resources.c \
	    src/worker_registration.c src/task_metrics.c src/log.c -o $(BUILD)/auto_placement_test
	$(BUILD)/auto_placement_test

test-auto-adaptive:
	@mkdir -p $(BUILD)
	$(CC) $(CFLAGS) -Werror tests/auto_adaptive_test.c src/scheduler.c src/task_queue.c \
	    src/task_manager.c src/worker_pool.c src/worker_registry.c src/worker_resources.c \
	    src/task_metrics.c src/log.c -o $(BUILD)/auto_adaptive_test
	$(BUILD)/auto_adaptive_test

.PHONY: test-auto-adaptive
.PHONY: test-cuda-routing test-auto-placement
.PHONY: test-connection-pool test-scheduler-order

.PHONY: test-simulator test-confidence
test-simulator:
	python3 research/simulator/sweep.py --cc "$(CC)" --output "$(BUILD)/phase1b-smoke" --smoke

test-confidence:
	python3 research/simulator/confidence.py --cc "$(CC)" --output "$(BUILD)/phase2-smoke" --smoke

# Research-only executable workloads. CUDA is opt-in and never required by all/test.
NVCC ?= nvcc
CUDA_ARCH ?=
WORKLOAD_CFLAGS = -std=c11 -O3 -Wall -Wextra -Werror -Iresearch/workloads
WORKLOAD_DIR = research/workloads

.PHONY: workloads workloads-cuda test-workloads test-workloads-cuda test-workloads-runtime
workloads: $(BUILD)/idr-workload

$(BUILD)/idr-workload: $(WORKLOAD_DIR)/workload_main.c $(WORKLOAD_DIR)/workload_service.c $(WORKLOAD_DIR)/workload_cpu.c $(WORKLOAD_DIR)/workload_cuda_stub.c $(WORKLOAD_DIR)/workload.h $(WORKLOAD_DIR)/workload_service.h src/gpu_memory.h src/persistent_protocol.h
	@mkdir -p $(BUILD)
	$(CC) $(WORKLOAD_CFLAGS) $(filter %.c,$^) -o $@

$(BUILD)/workload_main.o: $(WORKLOAD_DIR)/workload_main.c $(WORKLOAD_DIR)/workload.h $(WORKLOAD_DIR)/workload_service.h src/gpu_memory.h
	@mkdir -p $(BUILD)
	$(CC) $(WORKLOAD_CFLAGS) -c $< -o $@

$(BUILD)/workload_cpu.o: $(WORKLOAD_DIR)/workload_cpu.c $(WORKLOAD_DIR)/workload.h
	@mkdir -p $(BUILD)
	$(CC) $(WORKLOAD_CFLAGS) -c $< -o $@

$(BUILD)/workload_service.o: $(WORKLOAD_DIR)/workload_service.c $(WORKLOAD_DIR)/workload.h $(WORKLOAD_DIR)/workload_service.h src/gpu_memory.h src/persistent_protocol.h
	@mkdir -p $(BUILD)
	$(CC) $(WORKLOAD_CFLAGS) -c $< -o $@

workloads-cuda: $(BUILD)/workload_main.o $(BUILD)/workload_cpu.o $(BUILD)/workload_service.o
	$(NVCC) -std=c++14 -O3 $(CUDA_ARCH) -I$(WORKLOAD_DIR) $(WORKLOAD_DIR)/workload_cuda.cu $(WORKLOAD_DIR)/workload_stream.cu $^ -o $(BUILD)/idr-workload-cuda

test-workloads: workloads
	$(CC) $(WORKLOAD_CFLAGS) tests/workload_test.c $(WORKLOAD_DIR)/workload_cpu.c -o $(BUILD)/workload-test
	$(BUILD)/workload-test
	python3 $(WORKLOAD_DIR)/benchmark.py --binary $(BUILD)/idr-workload --smoke

test-workloads-runtime: all workloads
	python3 $(WORKLOAD_DIR)/runtime_smoke.py --build $(BUILD)

test-cuda-routing-runtime: all workloads
	python3 $(WORKLOAD_DIR)/cuda_routing_smoke.py --build $(BUILD)

test-cuda-routing-native: all workloads workloads-cuda
	python3 $(WORKLOAD_DIR)/cuda_routing_smoke.py --build $(BUILD) --cuda

.PHONY: test-cuda-routing-runtime test-cuda-routing-native test-auto-placement-runtime test-auto-placement-native
test-auto-placement-runtime: all workloads
	python3 $(WORKLOAD_DIR)/auto_placement_experiment.py --build $(BUILD) --output $(BUILD)/auto-cpu-test --cpu-only-test

test-auto-placement-native: all workloads workloads-cuda
	python3 $(WORKLOAD_DIR)/auto_placement_experiment.py --build $(BUILD) --output $(BUILD)/auto-native

test-auto-adaptive-runtime: all workloads
	python3 $(WORKLOAD_DIR)/auto_concurrent_experiment.py --build $(BUILD) --output $(BUILD)/phase4c-cpu --cpu-only-test
	python3 $(WORKLOAD_DIR)/verify_concurrent_evidence.py $(BUILD)/phase4c-cpu --cpu-only-test

test-auto-adaptive-native: all workloads workloads-cuda
	python3 $(WORKLOAD_DIR)/auto_concurrent_experiment.py --build $(BUILD) --output $(BUILD)/phase4c-native
	python3 $(WORKLOAD_DIR)/verify_concurrent_evidence.py $(BUILD)/phase4c-native

.PHONY: test-auto-adaptive-runtime test-auto-adaptive-native
test-workloads-cuda: workloads workloads-cuda
	python3 $(WORKLOAD_DIR)/benchmark.py --binary $(BUILD)/idr-workload-cuda --cpu-reference $(BUILD)/idr-workload --backend cuda --smoke

test-phase5c:
	python3 $(WORKLOAD_DIR)/test_phase5c_analysis.py

.PHONY: test-phase5c

test: test-worker-transport-recovery test-metrics-isolation test-phase6b-concurrency-cpu test-stream-admission test-stream-runtime test-event-dispatch test-persistent-protocol test-gpu-memory test-connection-pool test-scheduler-order test-cuda-routing test-auto-placement test-auto-adaptive test-device test-simulator test-confidence test-workloads
	@echo "===== network protocol unit test ====="
	$(CC) $(CFLAGS) $(TLS_CFLAGS) src/network_protocol_test.c \
	    src/network_protocol.c src/runtime_endpoint.c -pthread \
	    -o $(BUILD)/network_protocol_test
	$(BUILD)/network_protocol_test
	@echo ""
	@echo "===== log_test.sh ====="
	bash tests/log_test.sh
	@echo ""
	@echo "===== sha256_test.sh ====="
	bash tests/sha256_test.sh
	@echo ""
	@echo "===== hmac_test.sh ====="
	bash tests/hmac_test.sh
	@echo ""
	@echo "===== auth_test.sh ====="
	bash tests/auth_test.sh
	@echo ""
	@echo "===== auth_replay_test.sh ====="
	bash tests/auth_replay_test.sh
	@echo ""
	@echo "===== auth_wrong_role_test.sh ====="
	bash tests/auth_wrong_role_test.sh
	@echo ""
	@echo "===== auth_missing_secret_test.sh ====="
	bash tests/auth_missing_secret_test.sh
	@echo ""
	@echo "===== auth_insecure_misuse_test.sh ====="
	bash tests/auth_insecure_misuse_test.sh
	@echo ""
	@echo "===== wal_test.sh ====="
	bash tests/wal_test.sh
	@echo ""
	@echo "===== wal_lifetime_test.sh ====="
	bash tests/wal_lifetime_test.sh
	@echo ""
	@echo "===== recovery_snapshot_test.sh ====="
	bash tests/recovery_snapshot_test.sh
	@echo ""
	@echo "===== raw_submit_test.sh ====="
	bash tests/raw_submit_test.sh
	@echo ""
	@echo "===== worker_reincarnation_test.sh ====="
	bash tests/worker_reincarnation_test.sh
	@echo ""
	@echo "===== scheduler_fairness_test.sh ====="
	bash tests/scheduler_fairness_test.sh
	@echo ""
	@echo "===== metrics_test.sh ====="
	bash tests/metrics_test.sh
	@echo ""
	@echo "===== metrics_http_test.sh ====="
	bash tests/metrics_http_test.sh
	@echo ""
	@echo "===== config_test.sh ====="
	bash tests/config_test.sh
	@echo ""
	@echo "===== admin_protocol_test.sh ====="
	bash tests/admin_protocol_test.sh
	@echo ""
	@echo "===== wal_meta_recovery_test.sh ====="
	bash tests/wal_meta_recovery_test.sh
	@echo ""
	@echo "===== wal_overflow_test.sh ====="
	bash tests/wal_overflow_test.sh
	@echo ""
	@echo "===== worker_resources_test.sh ====="
	bash tests/worker_resources_test.sh
	@echo ""
	@echo "===== cpu_monitor_test.sh ====="
	bash tests/cpu_monitor_test.sh
	@echo ""
	@echo "===== remote_exec_e2e_test.sh ====="
	bash tests/remote_exec_e2e_test.sh
	@echo ""
	@echo "===== fault_injection_test.sh ====="
	bash tests/fault_injection_test.sh
	@echo ""
	@echo "===== crash_recovery_test.sh ====="
	bash tests/crash_recovery_test.sh
	@echo ""
	@echo "===== namespace_isolation_test.sh ====="
	bash tests/namespace_isolation_test.sh
	@echo ""
	@echo "===== sandbox_failure_test.sh ====="
	bash tests/sandbox_failure_test.sh


	@echo ""
	@echo "===== wal_corruption_recovery_test.sh ====="
	bash tests/wal_corruption_recovery_test.sh

	@echo ""
	@echo "===== pull_model_test.sh ====="
	bash tests/pull_model_test.sh
	@echo ""
	@echo "===== hung_client_test.sh ====="
	bash tests/hung_client_test.sh
	@echo ""
	@echo "===== status_test.sh ====="
	bash tests/status_test.sh
	@echo ""
	@echo "===== worker_start_failure_test.sh ====="
	bash tests/worker_start_failure_test.sh
	@echo ""
	@echo "===== worker_supervisor_test.sh ====="
	bash tests/worker_supervisor_test.sh
	@echo ""
	@echo "===== dispatch_timeout_test.sh ====="
	bash tests/dispatch_timeout_test.sh
	@echo ""
	@echo "===== exec_timeout_test.sh ====="
	bash tests/exec_timeout_test.sh
	@echo ""
	@echo "===== endpoint_config_test.sh ====="
	bash tests/endpoint_config_test.sh
	@echo ""
	@echo "===== wal_recovery_test.sh ====="
	bash tests/wal_recovery_test.sh
	@echo ""
	@echo "===== ha_protocol_test.sh ====="
	bash tests/ha_protocol_test.sh
	@echo ""
	@echo "===== ha_config_test.sh ====="
	bash tests/ha_config_test.sh
	@echo ""
	@echo "All tests passed."

clean:
	rm -rf $(BUILD)

install: all
	install -d $(DESTDIR)$(PREFIX)/bin
	install -m 0755 $(COORDINATOR_BIN) $(DESTDIR)$(PREFIX)/bin/runtime_server
	install -m 0755 $(WORKER_BIN) $(DESTDIR)$(PREFIX)/bin/worker_agent
	install -m 0755 $(IDRCTL_BIN) $(DESTDIR)$(PREFIX)/bin/idrctl
	install -d $(DESTDIR)$(PREFIX)/share/idr/docs
	cp -r docs/. $(DESTDIR)$(PREFIX)/share/idr/docs/
	install -d $(DESTDIR)$(PREFIX)/share/idr/systemd
	install -m 0644 packaging/systemd/idr-coordinator.service \
	    $(DESTDIR)$(PREFIX)/share/idr/systemd/
	install -m 0644 packaging/systemd/idr-worker@.service \
	    $(DESTDIR)$(PREFIX)/share/idr/systemd/
	install -m 0644 packaging/systemd/idr.env.example \
	    $(DESTDIR)$(PREFIX)/share/idr/systemd/
	@echo "Installed runtime_server, worker_agent, and idrctl under $(DESTDIR)$(PREFIX)/bin"

release:
	@bash scripts/release.sh

release-sign:
	@bash scripts/release.sh --sign

tag:
	@bash scripts/tag.sh

help:
	@echo "Targets:"
	@echo "  make         build coordinator, worker, and three clients into $(BUILD)/"
	@echo "  make asan    build with AddressSanitizer + UBSan into $(ASAN_BUILD)/"
	@echo "  make ubsan   build with UndefinedBehaviorSanitizer into $(UBSAN_BUILD)/"
	@echo "  make analyzer  build with GCC -fanalyzer into $(ANALYZER_BUILD)/"
	@echo "  make test    run unit and integration tests"
	@echo "  make sanitizers  run unit and end-to-end tests under ASAN/UBSan"
	@echo "  make coverage  run tests under gcov and write build/coverage/"
	@echo "  make fuzz    run libFuzzer targets for 60s each (requires clang)"
	@echo "  make bench   run the 8-client benchmark against an isolated coordinator"
	@echo "  make bench-single  run the single-client benchmark"
	@echo "  make bench-runs  repeat the benchmark and report run-to-run variance"
	@echo "  make soak    run the 24-hour coordinator soak test"
	@echo "  make soak-smoke  run a 60-second soak smoke test"
	@echo "  make install    install binaries and docs under $(DESTDIR)$(PREFIX)"
	@echo "  make release    build source/binary archives and SHA256SUMS"
	@echo "  make release-sign  release plus a detached GPG signature"
	@echo "  make tag        create the annotated v<version> tag"
	@echo "  make clean   remove $(BUILD)/"
	@echo "  make help    this message"

bench: $(BUILD)/benchmark_phase3
	@bash tests/bench_phase3.sh 20000 8

bench-single: $(BUILD)/benchmark_phase3
	@bash tests/bench_phase3.sh 10000 1

bench-runs: $(COORDINATOR_BIN) $(BUILD)/benchmark_phase3
	@bash tests/bench_phase3_runs.sh 3 20000 8

soak: $(COORDINATOR_BIN) $(WORKER_BIN) $(BUILD)/soak_load \
      $(CLIENT_SUB_BIN) $(CLIENT_QRY_BIN)
	@bash tests/soak_test.sh

soak-smoke: $(COORDINATOR_BIN) $(WORKER_BIN) $(BUILD)/soak_load \
            $(CLIENT_SUB_BIN) $(CLIENT_QRY_BIN)
	@IDR_SOAK_SECONDS=60 IDR_SOAK_SAMPLE_SECONDS=5 bash tests/soak_test.sh



$(BUILD)/client_metrics: tests/client_metrics.c $(COMMON_SRCS) src/log.c | $(BUILD)
	$(CC) $(CFLAGS) $(TLS_CFLAGS) tests/client_metrics.c $(COMMON_SRCS) src/log.c $(TLS_LIBS) -o $@

BENCH_SRCS = \
    $(COMMON_SRCS) \
    src/log.c \
    tests/benchmark_phase3.c \
    src/client_connection.c

$(BUILD)/benchmark_phase3: $(BENCH_SRCS)
	$(CC) $(CFLAGS) $(TLS_CFLAGS) $^ $(TLS_LIBS) -o $@

SOAK_SRCS = \
    $(COMMON_SRCS) \
    src/log.c \
    tests/soak_load.c \
    src/client_connection.c

$(BUILD)/soak_load: $(SOAK_SRCS)
	$(CC) $(CFLAGS) $(TLS_CFLAGS) $^ $(TLS_LIBS) -o $@


.PHONY: test-gpu-memory test-gpu-memory-native
test-gpu-memory:
	@mkdir -p $(BUILD)
	$(CC) $(CFLAGS) -Werror tests/gpu_memory_test.c src/scheduler.c src/task_queue.c \
	    src/task_manager.c src/worker_pool.c src/worker_registry.c src/worker_resources.c \
	    src/worker_registration.c src/task_metrics.c src/log.c -o $(BUILD)/gpu_memory_test
	$(BUILD)/gpu_memory_test

test-gpu-memory-native: all workloads workloads-cuda
	python3 $(WORKLOAD_DIR)/gpu_memory_experiment.py --build $(BUILD) --output $(BUILD)/phase4d-native
	python3 $(WORKLOAD_DIR)/verify_gpu_memory_evidence.py $(BUILD)/phase4d-native

# Phase 4E experimental microbatch executable, deliberately separate from the
# coordinator's versioned one-slot worker contract.
.PHONY: workloads-pipeline test-workloads-pipeline
workloads-pipeline: $(BUILD)/workload_cpu.o
	$(NVCC) -std=c++14 -O3 $(CUDA_ARCH) -I$(WORKLOAD_DIR) $(WORKLOAD_DIR)/workload_pipeline.cu $(WORKLOAD_DIR)/workload_cuda.cu $^ -o $(BUILD)/idr-workload-pipeline

test-workloads-pipeline: workloads workloads-cuda workloads-pipeline
	python3 $(WORKLOAD_DIR)/pipeline_experiment.py --build $(BUILD) --output $(BUILD)/phase4e-native
	python3 $(WORKLOAD_DIR)/verify_pipeline_evidence.py $(BUILD)/phase4e-native

.PHONY: test-persistent-protocol test-persistent-runtime test-persistent-native
test-persistent-protocol:
	@mkdir -p $(BUILD)
	$(CC) $(WORKLOAD_CFLAGS) tests/persistent_protocol_test.c -o $(BUILD)/persistent-protocol-test
	$(BUILD)/persistent-protocol-test

test-persistent-runtime: all workloads
	python3 $(WORKLOAD_DIR)/persistent_experiment.py --build $(BUILD) --output $(BUILD)/phase4f-mock --mock

test-persistent-native: all workloads workloads-cuda
	python3 $(WORKLOAD_DIR)/persistent_experiment.py --build $(BUILD) --output $(BUILD)/phase4f-native
	python3 $(WORKLOAD_DIR)/verify_persistent_evidence.py $(BUILD)/phase4f-native

.PHONY: test-event-dispatch test-event-dispatch-native
test-event-dispatch: all workloads
	python3 $(WORKLOAD_DIR)/event_dispatch_experiment.py --build $(BUILD) --output $(BUILD)/phase4g-mock --mock

test-event-dispatch-native: all workloads workloads-cuda
	python3 $(WORKLOAD_DIR)/event_dispatch_experiment.py --build $(BUILD) --output $(BUILD)/phase4g-native
	python3 $(WORKLOAD_DIR)/verify_event_evidence.py $(BUILD)/phase4g-native

.PHONY: test-stream-admission test-stream-runtime test-stream-native
test-stream-admission:
	@mkdir -p $(BUILD)
	$(CC) $(CFLAGS) -Werror tests/stream_admission_test.c src/scheduler.c src/task_queue.c src/task_manager.c src/worker_pool.c src/worker_registry.c src/worker_resources.c src/worker_registration.c src/task_metrics.c src/log.c -o $(BUILD)/stream_admission_test
	$(BUILD)/stream_admission_test

test-stream-runtime: all workloads
	python3 $(WORKLOAD_DIR)/stream_experiment.py --build $(BUILD) --output $(BUILD)/phase4h-mock --mock

test-stream-native: all workloads workloads-cuda
	python3 $(WORKLOAD_DIR)/stream_experiment.py --build $(BUILD) --output $(BUILD)/phase4h-native
	python3 $(WORKLOAD_DIR)/verify_stream_evidence.py $(BUILD)/phase4h-native

# Synthetic single-task worker-pull benchmark (not a hardware scaling claim).
.PHONY: bench-phase5b-decision
bench-phase5b-decision: | $(BUILD)
	$(CC) $(CFLAGS) -O2 -Werror tests/phase5b_decision_bench.c src/scheduler.c src/task_queue.c \
	    src/task_manager.c src/worker_pool.c src/worker_registry.c src/worker_resources.c \
	    src/task_metrics.c src/log.c -o $(BUILD)/phase5b-decision-bench
	$(BUILD)/phase5b-decision-bench

.PHONY: test-metrics-isolation test-phase6b-concurrency-cpu test-phase6b-concurrency-native
test-metrics-isolation: all $(BUILD)/client_metrics
	python3 tests/metrics_isolation_test.py

test-phase6b-concurrency-cpu: all workloads
	python3 $(WORKLOAD_DIR)/phase6b_concurrency.py --build $(BUILD) --output "$$(mktemp -d)/cpu-control" --cpu-control

test-phase6b-concurrency-native: all workloads workloads-cuda
	python3 $(WORKLOAD_DIR)/phase6b_concurrency.py --build $(BUILD) --output "$$(mktemp -d)/native-control"

.PHONY: test-phase6c-auto-cpu test-phase6c-auto-native
test-phase6c-auto-cpu: all workloads
	python3 $(WORKLOAD_DIR)/phase6c_auto_control.py --build $(BUILD) --output "$$(mktemp -d)/cpu-control" --cpu-control

test-phase6c-auto-native: all workloads workloads-cuda
	python3 $(WORKLOAD_DIR)/phase6c_auto_control.py --build $(BUILD) --output "$$(mktemp -d)/native-control"

.PHONY: test-worker-transport-recovery
test-worker-transport-recovery: all workloads
	python3 tests/test_worker_transport_recovery.py

.PHONY: test-phase7c-cpu test-phase7c-native
test-phase7c-cpu: all workloads
	python3 tests/test_phase7a_worker_entrypoint.py
	python3 tests/phase7c_gpu_smoke.py

test-phase7c-native: all workloads workloads-cuda
	python3 tests/phase7c_gpu_smoke.py --native

# Same research grid and strict overlap verifier; distinct event transport.
.PHONY: test-phase7c-event-adaptive-native
test-phase7c-event-adaptive-native: all workloads workloads-cuda
	python3 tests/phase7c_event_adaptive_native.py --build $(BUILD) --output "$$(mktemp -d)/native-event"

# Phase 7D: isolated, bounded FP32 model-inference prototype.
.PHONY: inference inference-cuda test-phase7d-cpu test-phase7d-native
inference: $(BUILD)/idr-inference
$(BUILD)/idr-inference: inference/engine.cpp
	@mkdir -p $(BUILD)
	$(CXX) -std=c++14 -O3 -Wall -Wextra -Werror $< -o $@

inference-cuda: $(BUILD)/idr-inference-cuda
$(BUILD)/idr-inference-cuda: inference/engine.cpp
	@mkdir -p $(BUILD)
	$(NVCC) -x cu -std=c++14 -O3 $(CUDA_ARCH) -DIDR_INFERENCE_CUDA $< -o $@

test-phase7d-cpu: inference
	python3 inference/test_inference.py --binary $(BUILD)/idr-inference --backend cpu

test-phase7d-native: inference inference-cuda
	python3 inference/test_inference.py --binary $(BUILD)/idr-inference-cuda --backend cuda

# Phase 7E: checksum-pinned portable model checkpoint (native CPU/CUDA).
.PHONY: test-phase7e-cpu test-phase7e-native
test-phase7e-cpu: inference
	python3 inference/test_checkpoint.py --binary $(BUILD)/idr-inference --backend cpu

test-phase7e-native: inference-cuda
	python3 inference/test_checkpoint.py --binary $(BUILD)/idr-inference-cuda --backend cuda

# Phase 7F: pinned network serving lifecycle; same probe logic on CPU/CUDA.
.PHONY: test-phase7f-cpu test-phase7f-native
test-phase7f-cpu: inference
	python3 inference/test_serving.py --binary $(BUILD)/idr-inference --backend cpu

test-phase7f-native: inference-cuda
	python3 inference/test_serving.py --binary $(BUILD)/idr-inference-cuda --backend cuda

# Phase 7G: deadline-aware dynamic batching and paired inference benchmark.
.PHONY: test-phase7g-cpu test-phase7g-native
test-phase7g-cpu: inference
	python3 inference/test_batching.py --binary $(BUILD)/idr-inference --backend cpu

test-phase7g-native: inference-cuda
	python3 inference/test_batching.py --binary $(BUILD)/idr-inference-cuda --backend cuda

# Phase 7H: bounded Prometheus metrics on actual native inference.
.PHONY: test-phase7h-cpu test-phase7h-native
test-phase7h-cpu: inference
	python3 inference/test_metrics.py --binary $(BUILD)/idr-inference --backend cpu

test-phase7h-native: inference-cuda
	python3 inference/test_metrics.py --binary $(BUILD)/idr-inference-cuda --backend cuda
