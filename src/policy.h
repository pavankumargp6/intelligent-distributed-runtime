#ifndef POLICY_H
#define POLICY_H

/*
 * Policy enforcement for command allowlists, size limits, and quotas.
 *
 * Environment variables:
 *
 *   IDR_ALLOWED_COMMANDS     Comma-separated list of allowed command names.
 *                            If set, command allowlist is enabled.
 *                            Example: "echo,ls,cat,python3"
 *
 *   IDR_MAX_COMMAND_ARGS     Maximum number of arguments per command (default: 32)
 *
 *   IDR_MAX_ARG_LENGTH       Maximum length of a single argument in bytes (default: 4096)
 *
 *   IDR_MAX_COMMAND_LENGTH   Maximum total command line length in bytes (default: 8192)
 *
 *   IDR_MAX_CONCURRENT_TASKS Global maximum concurrent tasks (default: 100)
 *
 *   IDR_CLIENT_QUOTA_FILE    Path to a file containing per-client quotas.
 *                            Format (one per line):
 *                              client_id:max_concurrent:max_per_window:window_seconds
 *                            Example:
 *                              alice:10:100:60
 *                              bob:5:50:60
 *                            Lines starting with # are comments.
 *
 * Functions:
 */

int policy_init(void);

/* Check if a command name is in the allowlist */
int policy_check_command(const char *command);

/* Check command arguments against size limits */
int policy_check_command_args(int argc, const char **argv);

/* Try to acquire a task slot for the given client.
 * Returns 1 if allowed, 0 if quota exceeded. */
int policy_acquire_task_slot(const char *client_id);

/* Release a task slot when a task completes */
void policy_release_task_slot(const char *client_id);

/* Get the global max concurrent tasks limit */
int policy_get_max_concurrent_tasks(void);

/* Cleanup */
void policy_destroy(void);

#endif