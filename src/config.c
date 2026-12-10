#define _POSIX_C_SOURCE 200809L

#include <arpa/inet.h>
#include <ctype.h>
#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "config.h"
#include "log.h"

#ifndef IDR_VERSION
#define IDR_VERSION "dev"
#endif

#define CONFIG_MAX_OVERRIDES 32
#define CONFIG_LINE_MAX 4096
#define CONFIG_DEFAULT_PATH "/etc/idr/idr.conf"

enum SettingKind
{
    SETTING_INT,
    SETTING_BOOL,
    SETTING_IPV4,
    SETTING_LOG_LEVEL,
    SETTING_NON_EMPTY,
    SETTING_ANY
};

struct SettingSpec
{
    const char *name;
    enum SettingKind kind;
    long long minimum;
    long long maximum;
};

/*
 * Every IDR_* variable the coordinator or worker reads. Values are
 * validated when present. Unknown IDR_* keys in a configuration file
 * are reported (likely typos) but not rejected, so a shared config
 * file can carry worker-only keys.
 */
static const struct SettingSpec g_settings[] = {
    {"IDR_PORT",                   SETTING_INT,      1, 65535},
    {"IDR_METRICS_PORT",           SETTING_INT,      0, 65535},
    {"IDR_METRICS_BIND",           SETTING_IPV4,     0, 0},
    {"IDR_BIND_ADDR",              SETTING_IPV4,     0, 0},
    {"IDR_WAL_PATH",               SETTING_NON_EMPTY, 0, 0},
    {"IDR_LOG_LEVEL",              SETTING_LOG_LEVEL, 0, 0},
    {"IDR_LOG_CORRELATION",        SETTING_BOOL,     0, 0},
    {"IDR_INSECURE",               SETTING_BOOL,     0, 0},
    {"IDR_DRAIN_TIMEOUT_SECONDS",  SETTING_INT,      0, 3600},
    {"IDR_WORKER_REGISTRY_CAPACITY", SETTING_INT,    1, 100000},
    {"IDR_TASK_QUEUE_CAPACITY",    SETTING_INT,      1, 1000000},
    {"IDR_INFLIGHT_CAPACITY",      SETTING_INT,      1, 100000},
    {"IDR_COMPLETED_CAPACITY",     SETTING_INT,      1, 100000},
    {"IDR_CONNECTION_POOL_CAPACITY", SETTING_INT,    1, 10000},
    {"IDR_WORKER_POOL_CAPACITY",   SETTING_INT,      1, 100000},
    {"IDR_RESULT_RETENTION",       SETTING_INT,      0, 10000000},
    {"IDR_SEGMENT_BYTES",          SETTING_INT,      4096, 1099511627776LL},
    {"IDR_MIN_FREE_BYTES",         SETTING_INT,      0, 1099511627776LL},
    {"IDR_SNAPSHOT_EVERY",         SETTING_INT,      1, 1000000000LL},
    {"IDR_SNAPSHOT_SECONDS",       SETTING_INT,      1, 31536000LL},
    {"IDR_ALLOWED_COMMANDS",       SETTING_ANY,      0, 0},
    {"IDR_MAX_COMMAND_ARGS",       SETTING_INT,      1, 256},
    {"IDR_MAX_ARG_LENGTH",         SETTING_INT,      1, 65536},
    {"IDR_MAX_COMMAND_LENGTH",     SETTING_INT,      1, 65536},
    {"IDR_MAX_CONCURRENT_TASKS",   SETTING_INT,      0, 1000000},
    {"IDR_CLIENT_QUOTA_FILE",      SETTING_NON_EMPTY, 0, 0},
    {"IDR_WORKER_CREDENTIALS_FILE", SETTING_NON_EMPTY, 0, 0},
    {"IDR_CLIENT_CREDENTIALS_FILE", SETTING_NON_EMPTY, 0, 0},
    {"IDR_WORKER_SECRET",          SETTING_ANY,      0, 0},
    {"IDR_CLIENT_SECRET",          SETTING_ANY,      0, 0},
    {"IDR_TLS_CERT_FILE",          SETTING_NON_EMPTY, 0, 0},
    {"IDR_TLS_KEY_FILE",           SETTING_NON_EMPTY, 0, 0},
    {"IDR_TLS_CA_FILE",            SETTING_NON_EMPTY, 0, 0},
    {"IDR_TLS_REQUIRE_CLIENT_CERT", SETTING_BOOL,    0, 0},
    {"IDR_TLS_SERVER_NAME",        SETTING_NON_EMPTY, 0, 0},
    {"IDR_SANDBOX_DIR",            SETTING_NON_EMPTY, 0, 0},
    {"IDR_SANDBOX_MODE",           SETTING_NON_EMPTY, 0, 0},
    {"IDR_SECCOMP",                SETTING_BOOL,     0, 0},
    {"IDR_RLIMITS",                SETTING_BOOL,     0, 0},
    {"IDR_CGROUP_PATH",            SETTING_NON_EMPTY, 0, 0},
    {"IDR_AGENT_INTERVAL_SECONDS", SETTING_ANY,      0, 0},
    {"IDR_WORKER_MAX_TASKS",       SETTING_INT,      1, 100000},
    {"IDR_COORDINATOR_HOST",       SETTING_NON_EMPTY, 0, 0},
    {"IDR_COORDINATOR_PORT",       SETTING_INT,      1, 65535},
    {"IDR_HA_ENABLED",             SETTING_BOOL,      0, 0},
    {"IDR_HA_NODE_ID",             SETTING_INT,      0, 255},
    {"IDR_HA_PEERS",               SETTING_ANY,      0, 0},
    {"IDR_HA_PEER_PORT",           SETTING_INT,      1, 65535},
    {"IDR_HA_BIND_ADDR",           SETTING_IPV4,      0, 0},
    {"IDR_HA_ELECTION_TIMEOUT_MS", SETTING_INT,      100, 60000},
    {"IDR_HA_HEARTBEAT_INTERVAL_MS", SETTING_INT,    100, 60000},
    {"IDR_HA_REPLICATION_TIMEOUT_MS", SETTING_INT,   100, 60000},
    {"IDR_HA_MAX_LOG_ENTRIES_PER_MSG", SETTING_INT,  1, 500},
    {"IDR_HA_QUORUM",              SETTING_INT,      1, 5},
};

static char g_config_path[PATH_MAX];
static int g_have_config_path = 0;

struct CliOverride
{
    const char *name;
    const char *value;
};

static struct CliOverride g_overrides[CONFIG_MAX_OVERRIDES];
static int g_override_count = 0;

static const struct SettingSpec *find_setting(const char *name)
{
    for (size_t i = 0; i < sizeof(g_settings) / sizeof(g_settings[0]); i++)
    {
        if (strcmp(g_settings[i].name, name) == 0)
        {
            return &g_settings[i];
        }
    }
    return NULL;
}

static int parse_long(const char *value, long long *out)
{
    if (value == NULL || value[0] == '\0')
    {
        return 0;
    }

    errno = 0;
    char *end = NULL;
    long long parsed = strtoll(value, &end, 10);

    if (errno != 0 || end == value || end == NULL || *end != '\0')
    {
        return 0;
    }

    *out = parsed;
    return 1;
}

static int valid_ipv4(const char *value)
{
    struct in_addr addr;
    return value != NULL && inet_pton(AF_INET, value, &addr) == 1;
}

static int validate_setting(const char *name,
                            const char *value,
                            char *error,
                            size_t error_size)
{
    const struct SettingSpec *spec = find_setting(name);

    if (spec == NULL)
    {
        snprintf(error, error_size, "unknown setting '%s'", name);
        return 0;
    }

    long long number = 0;

    switch (spec->kind)
    {
        case SETTING_INT:
            if (!parse_long(value, &number))
            {
                snprintf(error, error_size,
                         "IDR_PORT must be an integer between 1 and 65535 (got '%s')",
                         value);
                return 0;
            }
            if (number < spec->minimum || number > spec->maximum)
            {
                snprintf(error, error_size,
                         "IDR_PORT must be between %lld and %lld (got %lld)",
                         spec->minimum, spec->maximum, number);
                return 0;
            }
            break;

        case SETTING_BOOL:
            if (value != NULL && value[0] != '\0' &&
                strcmp(value, "0") != 0 && strcmp(value, "1") != 0)
            {
                snprintf(error, error_size,
                         "%s must be 0 or 1 (got '%s')", name, value);
                return 0;
            }
            break;

        case SETTING_IPV4:
            if (!valid_ipv4(value))
            {
                snprintf(error, error_size,
                         "IDR_BIND_ADDR must be an IPv4 address (got '%s')", value);
                return 0;
            }
            break;

        case SETTING_LOG_LEVEL:
            if (value == NULL ||
                (strcmp(value, "debug") != 0 && strcmp(value, "info") != 0 &&
                 strcmp(value, "warn") != 0 && strcmp(value, "error") != 0))
            {
                snprintf(error, error_size,
                         "%s must be debug, info, warn, or error (got '%s')",
                         name, value == NULL ? "" : value);
                return 0;
            }
            break;

        case SETTING_NON_EMPTY:
            if (value == NULL || value[0] == '\0')
            {
                snprintf(error, error_size, "%s must not be empty", name);
                return 0;
            }
            break;

        case SETTING_ANY:
            break;
    }

    return 1;
}

static int is_valid_key_syntax(const char *key)
{
    if (key == NULL || strncmp(key, "IDR_", 4) != 0)
    {
        return 0;
    }

    for (const char *p = key; *p != '\0'; p++)
    {
        if (!(isalnum((unsigned char)*p) || *p == '_'))
        {
            return 0;
        }
    }

    return 1;
}

static char *trim(char *text)
{
    while (*text != '\0' && isspace((unsigned char)*text))
    {
        text++;
    }

    char *end = text + strlen(text);

    while (end > text && isspace((unsigned char)end[-1]))
    {
        end--;
    }

    *end = '\0';
    return text;
}

static void warn_config_permissions(const char *path)
{
    struct stat st;

    if (stat(path, &st) != 0)
    {
        return;
    }

    if ((st.st_mode & (S_IROTH | S_IRGRP)) != 0)
    {
        fprintf(stderr,
                "idr: warning: configuration file %s is readable by "
                "group or other users; secrets in it may leak\n",
                path);
    }
}

/*
 * Load a configuration file and export its values into the
 * environment. Existing (non-empty) environment variables win.
 *
 * Returns 1 on success, 0 on error.
 */
static int load_config_file(const char *path, int explicit_path)
{
    FILE *file = fopen(path, "r");

    if (file == NULL)
    {
        if (explicit_path)
        {
            log_error("config_file_missing",
                      "cannot open configuration file %s: %s",
                      path, strerror(errno));
            return 0;
        }
        return 1;
    }

    warn_config_permissions(path);

    char line[CONFIG_LINE_MAX];
    int line_number = 0;
    int ok = 1;

    while (fgets(line, sizeof(line), file) != NULL)
    {
        line_number++;

        size_t length = strlen(line);

        if (length == sizeof(line) - 1 && line[length - 1] != '\n')
        {
            log_error("config_line_too_long",
                      "file %s line %d: line too long (maximum %d bytes)",
                      path, line_number, CONFIG_LINE_MAX - 1);
            ok = 0;
            break;
        }

        char *content = trim(line);

        if (content[0] == '\0' || content[0] == '#')
        {
            continue;
        }

        char *equals = strchr(content, '=');

        if (equals == NULL)
        {
            fprintf(stderr,
                    "idr: %s:%d: expected KEY=VALUE, got '%s'\n",
                    path, line_number, content);
            ok = 0;
            continue;
        }

        *equals = '\0';

        char *key = trim(content);
        char *value = trim(equals + 1);

        if (!is_valid_key_syntax(key))
        {
            log_error("config_invalid_key",
                      "file %s line %d: invalid key '%s' "
                      "(keys start with IDR_ and use A-Z, 0-9, _)",
                      path, line_number, key);
            ok = 0;
            continue;
        }

        if (find_setting(key) == NULL)
        {
            log_warn("config_unknown_key",
                     "file %s line %d: unknown setting '%s' ignored",
                     path, line_number, key);
            continue;
        }

        char error[256];

        if (!validate_setting(key, value, error, sizeof(error)))
        {
            log_error("config_invalid_value",
                      "file %s line %d: %s",
                      path, line_number, error);
            ok = 0;
            continue;
        }

        const char *existing = getenv(key);

        if (existing != NULL && existing[0] != '\0')
        {
            /* Environment wins over the file. */
            continue;
        }

        if (setenv(key, value, 1) != 0)
        {
            log_error("config_env_failed",
                      "file %s line %d: could not apply %s: %s",
                      path, line_number, key, strerror(errno));
            ok = 0;
        }
    }

    if (ferror(file))
    {
        log_error("config_read_failed", "error reading %s", path);
        ok = 0;
    }

    fclose(file);
    return ok;
}

static void add_override(const char *name, const char *value,
                         int *failed, const char *flag)
{
    if (*failed)
    {
        return;
    }

    if (g_override_count >= CONFIG_MAX_OVERRIDES)
    {
        log_error("config_too_many_overrides", "too many command-line overrides");
        *failed = 1;
        return;
    }

    if (find_setting(name) == NULL)
    {
        log_error("config_unknown_option", "unknown option %s", flag);
        *failed = 1;
        return;
    }

    char error[256];

    if (!validate_setting(name, value, error, sizeof(error)))
    {
        log_error("config_invalid_value", "%s", error);
        *failed = 1;
        return;
    }

    g_overrides[g_override_count].name = name;
    g_overrides[g_override_count].value = value;
    g_override_count++;
}

static int apply_overrides(void)
{
    for (int i = 0; i < g_override_count; i++)
    {
        if (setenv(g_overrides[i].name, g_overrides[i].value, 1) != 0)
        {
            log_error("config_env_failed",
                      "could not apply %s: %s",
                      g_overrides[i].name, strerror(errno));
            return 0;
        }
    }

    return 1;
}

static int validate_environment(void)
{
    int ok = 1;

    for (size_t i = 0; i < sizeof(g_settings) / sizeof(g_settings[0]); i++)
    {
        const char *value = getenv(g_settings[i].name);

        if (value == NULL)
        {
            continue;
        }

        /* Empty values keep the existing "unset or default" behavior. */
        if (value[0] == '\0')
        {
            continue;
        }

        char error[256];

        if (!validate_setting(g_settings[i].name, value, error,
                              sizeof(error)))
        {
            /* Special-case IDR_PORT validation for the "__port_invalid" event name. */
            if (strcmp(g_settings[i].name, "IDR_PORT") == 0)
            {
                log_error("coordinator_port_invalid", "%s", error);
            }
            else
            {
                log_error("config_invalid_value", "%s", error);
            }
            ok = 0;
        }
    }

    /* The metrics listener must not collide with the task listener. */
    const char *port = getenv("IDR_PORT");
    const char *metrics_port = getenv("IDR_METRICS_PORT");

    if (port != NULL && metrics_port != NULL &&
        port[0] != '\0' && metrics_port[0] != '\0' &&
        strcmp(port, metrics_port) == 0 && strcmp(port, "0") != 0)
    {
        fprintf(stderr,
                "idr: IDR_METRICS_PORT must differ from IDR_PORT (%s)\n",
                port);
        ok = 0;
    }

    return ok;
}

const char *config_file_path(void)
{
    return g_have_config_path ? g_config_path : NULL;
}

void config_print_usage(const char *program)
{
    printf("Usage: %s [OPTIONS]\n\n", program);
    printf("Options:\n");
    printf("  --config PATH        Load configuration file\n");
    printf("                       (default: $IDR_CONFIG_FILE or %s)\n",
           CONFIG_DEFAULT_PATH);
    printf("  --port N             Task listener port (IDR_PORT)\n");
    printf("  --bind ADDR          Task listener address (IDR_BIND_ADDR)\n");
    printf("  --wal PATH           WAL base path (IDR_WAL_PATH)\n");
    printf("  --metrics-port N     Metrics/HTTP port, 0 disables "
           "(IDR_METRICS_PORT)\n");
    printf("  --metrics-bind ADDR  Metrics/HTTP address (IDR_METRICS_BIND)\n");
    printf("  --log-level LEVEL    debug, info, warn, or error "
           "(IDR_LOG_LEVEL)\n");
    printf("  --drain-timeout N    Seconds to wait for in-flight tasks "
           "on shutdown\n");
    printf("                       (IDR_DRAIN_TIMEOUT_SECONDS, default 30)\n");
    printf("  --insecure           Disable authentication "
           "(loopback only; IDR_INSECURE=1)\n");
    printf("  --set KEY=VALUE      Override any IDR_* setting\n");
    printf("  --check-config       Validate configuration and exit\n");
    printf("  --help, -h           Show this help\n");
    printf("  --version, -V        Show the version\n\n");
    printf("Precedence: command line > environment > configuration file "
           "> default.\n");
    printf("Configuration file format: one KEY=VALUE pair per line; "
           "# starts a comment.\n");
}

static int handle_flag_value(const char *flag,
                             const char *inline_value,
                             int argc,
                             char **argv,
                             int *index,
                             const char *setting)
{
    const char *value = inline_value;

    if (value == NULL)
    {
        if (*index + 1 >= argc)
        {
            fprintf(stderr, "idr: option %s requires a value\n", flag);
            return 0;
        }

        (*index)++;
        value = argv[*index];
    }

    int failed = 0;
    add_override(setting, value, &failed, flag);
    return failed ? 0 : 1;
}

int config_init(int argc, char **argv)
{
    log_init();

    const char *cli_config_path = NULL;
    int failed = 0;
    int check_only = 0;

    /*
     * Pass 1: parse command-line flags. The configuration file is
     * loaded afterwards so its values can be overridden by every
     * flag we saw.
     */
    for (int i = 1; i < argc; i++)
    {
        const char *arg = argv[i];

        if (arg == NULL)
        {
            continue;
        }

        if (strcmp(arg, "--help") == 0 || strcmp(arg, "-h") == 0)
        {
            config_print_usage("runtime_server");
            return CONFIG_EXIT;
        }

        if (strcmp(arg, "--version") == 0 || strcmp(arg, "-V") == 0)
        {
            printf("runtime_server (IDR) %s\n", IDR_VERSION);
            return CONFIG_EXIT;
        }

        if (strcmp(arg, "--check-config") == 0)
        {
            check_only = 1;
            continue;
        }

        if (strncmp(arg, "--", 2) != 0)
        {
            fprintf(stderr, "idr: unexpected argument '%s'\n", arg);
            fprintf(stderr, "idr: run with --help for usage\n");
            return CONFIG_ERROR;
        }

        char flag[128];
        const char *inline_value = NULL;
        const char *equals = strchr(arg, '=');

        if (equals != NULL)
        {
            size_t length = (size_t)(equals - arg);

            if (length >= sizeof(flag))
            {
                fprintf(stderr, "idr: option name too long\n");
                return CONFIG_ERROR;
            }

            memcpy(flag, arg, length);
            flag[length] = '\0';
            inline_value = equals + 1;
        }
        else
        {
            if (strlen(arg) >= sizeof(flag))
            {
                fprintf(stderr, "idr: option name too long\n");
                return CONFIG_ERROR;
            }

            strcpy(flag, arg);
        }

        if (strcmp(flag, "--config") == 0)
        {
            if (inline_value != NULL)
            {
                cli_config_path = inline_value;
            }
            else
            {
                if (i + 1 >= argc)
                {
                    fprintf(stderr,
                            "idr: option --config requires a value\n");
                    return CONFIG_ERROR;
                }
                cli_config_path = argv[++i];
            }
            continue;
        }

        if (strcmp(flag, "--insecure") == 0)
        {
            add_override("IDR_INSECURE", "1", &failed, flag);
            continue;
        }

        if (strcmp(flag, "--port") == 0)
        {
            if (!handle_flag_value(flag, inline_value, argc, argv, &i,
                                   "IDR_PORT"))
            {
                return CONFIG_ERROR;
            }
            continue;
        }

        if (strcmp(flag, "--bind") == 0)
        {
            if (!handle_flag_value(flag, inline_value, argc, argv, &i,
                                   "IDR_BIND_ADDR"))
            {
                return CONFIG_ERROR;
            }
            continue;
        }

        if (strcmp(flag, "--wal") == 0)
        {
            if (!handle_flag_value(flag, inline_value, argc, argv, &i,
                                   "IDR_WAL_PATH"))
            {
                return CONFIG_ERROR;
            }
            continue;
        }

        if (strcmp(flag, "--metrics-port") == 0)
        {
            if (!handle_flag_value(flag, inline_value, argc, argv, &i,
                                   "IDR_METRICS_PORT"))
            {
                return CONFIG_ERROR;
            }
            continue;
        }

        if (strcmp(flag, "--metrics-bind") == 0)
        {
            if (!handle_flag_value(flag, inline_value, argc, argv, &i,
                                   "IDR_METRICS_BIND"))
            {
                return CONFIG_ERROR;
            }
            continue;
        }

        if (strcmp(flag, "--log-level") == 0)
        {
            if (!handle_flag_value(flag, inline_value, argc, argv, &i,
                                   "IDR_LOG_LEVEL"))
            {
                return CONFIG_ERROR;
            }
            continue;
        }

        if (strcmp(flag, "--drain-timeout") == 0)
        {
            if (!handle_flag_value(flag, inline_value, argc, argv, &i,
                                   "IDR_DRAIN_TIMEOUT_SECONDS"))
            {
                return CONFIG_ERROR;
            }
            continue;
        }

        if (strcmp(flag, "--set") == 0)
        {
            const char *pair = inline_value;

            if (pair == NULL)
            {
                if (i + 1 >= argc)
                {
                    fprintf(stderr, "idr: option --set requires KEY=VALUE\n");
                    return CONFIG_ERROR;
                }
                pair = argv[++i];
            }

            const char *pair_equals = strchr(pair, '=');

            if (pair_equals == NULL)
            {
                fprintf(stderr,
                        "idr: --set expects KEY=VALUE, got '%s'\n", pair);
                return CONFIG_ERROR;
            }

            size_t key_length = (size_t)(pair_equals - pair);

            if (key_length == 0 || key_length >= 128)
            {
                fprintf(stderr, "idr: --set has an invalid key\n");
                return CONFIG_ERROR;
            }

            char key[128];
            memcpy(key, pair, key_length);
            key[key_length] = '\0';

            const struct SettingSpec *spec = find_setting(key);

            if (spec == NULL)
            {
                fprintf(stderr, "idr: unknown setting '%s'\n", key);
                return CONFIG_ERROR;
            }

            add_override(spec->name, pair_equals + 1, &failed, "--set");
            continue;
        }

        fprintf(stderr, "idr: unknown option '%s'\n", flag);
        fprintf(stderr, "idr: run with --help for usage\n");
        return CONFIG_ERROR;
    }

    if (failed)
    {
        return CONFIG_ERROR;
    }

    /*
     * Resolve the configuration file path:
     *   --config PATH > IDR_CONFIG_FILE > /etc/idr/idr.conf (if present)
     */
    const char *config_path = cli_config_path;

    if (config_path == NULL)
    {
        const char *env_path = getenv("IDR_CONFIG_FILE");

        if (env_path != NULL && env_path[0] != '\0')
        {
            config_path = env_path;
        }
    }

    int explicit_path = config_path != NULL;

    if (config_path == NULL)
    {
        struct stat st;

        if (stat(CONFIG_DEFAULT_PATH, &st) == 0 && S_ISREG(st.st_mode))
        {
            config_path = CONFIG_DEFAULT_PATH;
        }
    }

    if (config_path != NULL)
    {
        if (strlen(config_path) >= sizeof(g_config_path))
        {
            fprintf(stderr, "idr: configuration path is too long\n");
            return CONFIG_ERROR;
        }

        strcpy(g_config_path, config_path);
        g_have_config_path = 1;

        if (!load_config_file(config_path, explicit_path))
        {
            return CONFIG_ERROR;
        }
    }

    if (!apply_overrides())
    {
        return CONFIG_ERROR;
    }

    if (!validate_environment())
    {
        return CONFIG_ERROR;
    }

    if (check_only)
    {
        if (g_have_config_path)
        {
            printf("configuration OK (file: %s)\n", g_config_path);
        }
        else
        {
            printf("configuration OK (no configuration file)\n");
        }

        return CONFIG_EXIT;
    }

    return CONFIG_CONTINUE;
}
