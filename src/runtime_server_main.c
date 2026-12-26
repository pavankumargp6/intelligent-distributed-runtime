#include <stdio.h>
#include <stdlib.h>

#include "runtime.h"
#include "runtime_server.h"
#include "runtime_endpoint.h"
#include "runtime_limits.h"
#include "log.h"
#include "config.h"
#include "ha_config.h"

int main(int argc, char **argv)
{
    /*
     * Force line-buffered stdout so redirected logs are
     * flushed promptly and survive SIGTERM.
     */
    setvbuf(stdout, NULL, _IOLBF, 0);

    log_init();

    /*
     * Resolve the configuration before anything else reads the
     * environment. config_init() merges the configuration file,
     * environment variables, and command-line flags, and validates
     * the result.
     */
    int config_result = config_init(argc, argv);

    if (config_result == CONFIG_EXIT)
    {
        return 0;
    }

    if (config_result == CONFIG_ERROR)
    {
        return 1;
    }

    log_init();

    /*
     * Phase 6: resolve High Availability settings from the merged
     * environment. Disabled by default (single-node mode).
     */
    if (!ha_config_init(argc, argv))
    {
        return 1;
    }

    /*
     * Resolve the listening port before touching any durable
     * state. An invalid IDR_PORT is a configuration error we
     * want to reject before opening the WAL.
     */
    int port = runtime_listen_port();

    if (port < 0)
    {
        log_error("coordinator_port_invalid",
                  "IDR_PORT must be an integer between 1 and 65535.");
        return 1;
    }

    if (config_file_path() != NULL)
    {
        log_info("config_loaded",
                 "Configuration loaded from %s",
                 config_file_path());
    }

    struct TaskManager task_manager;
    struct WorkerPool worker_pool;
    struct Scheduler scheduler;
    struct Runtime runtime;

    /*
     * Initialize runtime subsystems.
     */
    if (!initialize_worker_pool(&worker_pool, runtime_worker_pool_capacity()))
    {
        log_error("worker_pool_init_failed", "Failed to allocate worker pool.");
        return 1;
    }

    initialize_task_manager(&task_manager, runtime_task_queue_capacity());

    initialize_scheduler(
        &scheduler,
        &task_manager,
        &worker_pool
    );

    const char *auto_profile=getenv("IDR_AUTO_PROFILE");
    if (auto_profile && *auto_profile) {
        if (!idr_auto_load(&scheduler.auto_profile,auto_profile)) {
            log_error("auto_profile_invalid","Invalid or incomplete IDR_AUTO_PROFILE; refusing startup.");
            return 1;
        }
        log_info("auto_profile_loaded","Loaded %zu paired calibration rows.",scheduler.auto_profile.count);
    }

    const char *auto_policy=getenv("IDR_AUTO_POLICY");
    if (auto_policy && (!idr_auto_policy_parse(auto_policy,&scheduler.auto_policy) || !scheduler.auto_profile.count)) {
        log_error("auto_policy_invalid","IDR_AUTO_POLICY requires a valid policy and profile; refusing startup.");
        return 1;
    }
    const char *sample_seed=getenv("IDR_AUTO_SAMPLE_SEED");
    if (sample_seed) {
        if (!idr_positive_decimal(sample_seed,1,UINT64_MAX)) {
            log_error("auto_sample_seed_invalid","Expected a positive uint64 IDR_AUTO_SAMPLE_SEED.");
            return 1;
        }
        scheduler.auto_sample_seed=strtoull(sample_seed,NULL,10);
    }
    const char *trace=getenv("IDR_AUTO_DECISION_TRACE");
    if (trace && strcmp(trace,"0") && strcmp(trace,"1")) {
        log_error("auto_trace_invalid","Expected IDR_AUTO_DECISION_TRACE=0 or 1.");
        return 1;
    }
    scheduler.auto_decision_trace=trace && !strcmp(trace,"1");
    if (scheduler.auto_profile.count)
        log_info("auto_policy_loaded","Policy: %s",idr_auto_policy_name(scheduler.auto_policy));

    initialize_runtime(
        &runtime,
        &task_manager,
        &scheduler,
        &worker_pool
    );

    log_info("coordinator_starting", "Starting runtime coordinator...");

    /*
     * Start the TCP coordinator.
     */
    if (!start_runtime_server(
            &runtime,
            port))
    {
        log_error("coordinator_start_failed", "Runtime server failed.");

        return 1;
    }

    return 0;
}
