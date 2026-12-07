#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "policy.h"
#include "log.h"

#define MAX_ALLOWED_COMMANDS 64
#define MAX_CLIENT_QUOTAS 256
#define MAX_QUOTA_ID_LEN 64

static int policy_initialized = 0;
static int command_allowlist_enabled = 0;
static int max_command_args = 32;
static size_t max_arg_length = 4096;
static size_t max_total_command_length = 8192;
static int max_concurrent_tasks = 100;

static char *allowed_commands[MAX_ALLOWED_COMMANDS];
static int allowed_command_count = 0;

/* Per-client quota tracking */
struct ClientQuota
{
    char client_id[MAX_QUOTA_ID_LEN];
    int max_concurrent_tasks;
    int current_tasks;
    time_t window_start;
    int tasks_in_window;
    int max_tasks_per_window;
    int window_seconds;
};

static struct ClientQuota client_quotas[MAX_CLIENT_QUOTAS];
static int client_quota_count = 0;

static const char *env_or_null(const char *name)
{
    const char *v = getenv(name);
    if (v == NULL || v[0] == '\0')
    {
        return NULL;
    }
    return v;
}

static int parse_int_env(const char *name, int default_val)
{
    const char *v = env_or_null(name);
    if (v == NULL)
    {
        return default_val;
    }
    return atoi(v);
}

static size_t parse_size_env(const char *name, size_t default_val)
{
    const char *v = env_or_null(name);
    if (v == NULL)
    {
        return default_val;
    }
    return (size_t)strtoull(v, NULL, 10);
}

int policy_init(void)
{
    if (policy_initialized)
    {
        return 1;
    }

    /* Command allowlist */
    const char *allowlist = env_or_null("IDR_ALLOWED_COMMANDS");
    if (allowlist != NULL)
    {
        command_allowlist_enabled = 1;
        char *copy = strdup(allowlist);
        if (!copy)
        {
            return 0;
        }
        char *token = strtok(copy, ",");
        while (token && allowed_command_count < MAX_ALLOWED_COMMANDS)
        {
            allowed_commands[allowed_command_count] = strdup(token);
            if (!allowed_commands[allowed_command_count])
            {
                free(copy);
                return 0;
            }
            allowed_command_count++;
            token = strtok(NULL, ",");
        }
        free(copy);
        log_info("policy_allowlist", "Command allowlist enabled with %d commands", allowed_command_count);
    }

    /* Size limits */
    max_command_args = parse_int_env("IDR_MAX_COMMAND_ARGS", 32);
    max_arg_length = parse_size_env("IDR_MAX_ARG_LENGTH", 4096);
    max_total_command_length = parse_size_env("IDR_MAX_COMMAND_LENGTH", 8192);

    /* Concurrency limits */
    max_concurrent_tasks = parse_int_env("IDR_MAX_CONCURRENT_TASKS", 100);

    /* Per-client quotas file */
    const char *quota_file = env_or_null("IDR_CLIENT_QUOTA_FILE");
    if (quota_file != NULL)
    {
        FILE *f = fopen(quota_file, "r");
        if (f != NULL)
        {
            char line[512];
            int line_num = 0;
            while (fgets(line, sizeof(line), f) != NULL && client_quota_count < MAX_CLIENT_QUOTAS)
            {
                line_num++;
                size_t len = strlen(line);
                if (len > 0 && line[len - 1] == '\n')
                {
                    line[len - 1] = '\0';
                }
                if (line[0] == '\0' || line[0] == '#')
                {
                    continue;
                }
                /* Format: client_id:max_concurrent:max_per_window:window_seconds */
                char *saveptr = NULL;
                char *client_id = strtok_r(line, ":", &saveptr);
                char *max_concurrent_str = strtok_r(NULL, ":", &saveptr);
                char *max_per_window_str = strtok_r(NULL, ":", &saveptr);
                char *window_seconds_str = strtok_r(NULL, ":", &saveptr);

                if (client_id && max_concurrent_str && max_per_window_str && window_seconds_str)
                {
                    struct ClientQuota *q = &client_quotas[client_quota_count];
                    strncpy(q->client_id, client_id, sizeof(q->client_id) - 1);
                    q->client_id[sizeof(q->client_id) - 1] = '\0';
                    q->max_concurrent_tasks = atoi(max_concurrent_str);
                    q->max_tasks_per_window = atoi(max_per_window_str);
                    q->window_seconds = atoi(window_seconds_str);
                    q->current_tasks = 0;
                    q->tasks_in_window = 0;
                    q->window_start = time(NULL);
                    client_quota_count++;
                }
            }
            fclose(f);
            log_info("policy_quotas", "Loaded %d client quotas from %s", client_quota_count, quota_file);
        }
    }

    policy_initialized = 1;
    return 1;
}

int policy_check_command(const char *command)
{
    if (!command_allowlist_enabled)
    {
        return 1; /* Allowlist not enabled, all commands allowed */
    }

    if (command == NULL)
    {
        return 0;
    }

    for (int i = 0; i < allowed_command_count; i++)
    {
        if (strcmp(allowed_commands[i], command) == 0)
        {
            return 1;
        }
    }

    log_warn("policy_command_rejected",
             "Command not in allowlist: %s", command);
    return 0;
}

int policy_check_command_args(int argc, const char **argv)
{
    if (argc > max_command_args)
    {
        log_warn("policy_args_exceeded",
                 "Too many arguments: %d > %d", argc, max_command_args);
        return 0;
    }

    size_t total_len = 0;
    for (int i = 0; i < argc; i++)
    {
        if (argv[i] == NULL)
        {
            continue;
        }
        size_t len = strlen(argv[i]);
        if (len > max_arg_length)
        {
            log_warn("policy_arg_too_long",
                     "Argument %d too long: %zu > %zu", i, len, max_arg_length);
            return 0;
        }
        total_len += len + 1; /* +1 for space */
    }

    if (total_len > max_total_command_length)
    {
        log_warn("policy_command_too_long",
                 "Total command length too long: %zu > %zu", total_len, max_total_command_length);
        return 0;
    }

    return 1;
}

int policy_acquire_task_slot(const char *client_id)
{
    if (!policy_initialized)
    {
        policy_init();
    }

    time_t now = time(NULL);

    /* Find or create quota entry for this client */
    struct ClientQuota *q = NULL;
    for (int i = 0; i < client_quota_count; i++)
    {
        if (strcmp(client_quotas[i].client_id, client_id) == 0)
        {
            q = &client_quotas[i];
            break;
        }
    }

    if (q == NULL)
    {
        /* Check global limit */
        return max_concurrent_tasks > 0;
    }

    /* Reset sliding window if needed */
    if (now - q->window_start >= q->window_seconds)
    {
        q->window_start = now;
        q->tasks_in_window = 0;
    }

    /* Check per-client concurrent limit */
    if (q->max_concurrent_tasks > 0 && q->current_tasks >= q->max_concurrent_tasks)
    {
        log_warn("policy_quota_exceeded",
                 "Client %s concurrent task limit: %d/%d",
                 client_id, q->current_tasks, q->max_concurrent_tasks);
        return 0;
    }

    /* Check per-client rate limit */
    if (q->max_tasks_per_window > 0 && q->tasks_in_window >= q->max_tasks_per_window)
    {
        log_warn("policy_rate_limit_exceeded",
                 "Client %s rate limit: %d/%d in window",
                 client_id, q->tasks_in_window, q->max_tasks_per_window);
        return 0;
    }

    q->current_tasks++;
    q->tasks_in_window++;
    return 1;
}

void policy_release_task_slot(const char *client_id)
{
    if (!policy_initialized)
    {
        return;
    }

    for (int i = 0; i < client_quota_count; i++)
    {
        if (strcmp(client_quotas[i].client_id, client_id) == 0)
        {
            if (client_quotas[i].current_tasks > 0)
            {
                client_quotas[i].current_tasks--;
            }
            break;
        }
    }
}

int policy_get_max_concurrent_tasks(void)
{
    if (!policy_initialized)
    {
        policy_init();
    }
    return max_concurrent_tasks;
}

void policy_destroy(void)
{
    for (int i = 0; i < allowed_command_count; i++)
    {
        free(allowed_commands[i]);
        allowed_commands[i] = NULL;
    }
    allowed_command_count = 0;
    command_allowlist_enabled = 0;
    client_quota_count = 0;
    policy_initialized = 0;
}