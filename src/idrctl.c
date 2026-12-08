/*
 * idrctl - operator command-line tool for the IDR coordinator.
 *
 * Online commands talk to the coordinator over the authenticated
 * client protocol:
 *
 *   idrctl status
 *   idrctl workers
 *   idrctl tasks [TASK_ID]
 *   idrctl metrics
 *   idrctl drain
 *   idrctl resume
 *   idrctl snapshot
 *
 * Offline commands operate on the durable files directly and must
 * be run while the coordinator is stopped:
 *
 *   idrctl verify --wal PATH
 *   idrctl restore --backup DIR --wal PATH [--force]
 *
 * Connection defaults come from IDR_COORDINATOR_HOST and
 * IDR_COORDINATOR_PORT, or from --host/--port.
 */

#define _POSIX_C_SOURCE 200809L

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <libgen.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "auth_config.h"
#include "client_connection.h"
#include "runtime_endpoint.h"
#include "wal.h"

#ifndef IDR_VERSION
#define IDR_VERSION "dev"
#endif

#define IDRCTL_RESPONSE_MAX 8192

static const char *g_host = NULL;
static int g_port = -1;
static const char *g_wal_path = NULL;
static const char *g_backup_dir = NULL;
static int g_force = 0;
static int g_json = 0;

static void usage(FILE *out)
{
    fprintf(out,
        "Usage: idrctl [OPTIONS] COMMAND [ARGS]\n"
        "\n"
        "Online commands (coordinator must be running):\n"
        "  status              Cluster summary (workers, queue, counters)\n"
        "  workers             Per-worker status, load, capacity, epoch\n"
        "  tasks [TASK_ID]     List queued/in-flight tasks, or query one ID\n"
        "  metrics             Runtime metrics reply\n"
        "  drain               Reject new submissions; keep serving reads\n"
        "  resume              Leave draining mode\n"
        "  snapshot            Force a WAL snapshot and segment rotation\n"
        "\n"
        "Offline commands (coordinator must be stopped):\n"
        "  verify              Scan the WAL and snapshots for corruption\n"
        "  restore             Copy a backup into the WAL directory\n"
        "\n"
        "Options:\n"
        "  --host ADDR         Coordinator address (IDR_COORDINATOR_HOST)\n"
        "  --port N            Coordinator port (IDR_COORDINATOR_PORT)\n"
        "  --wal PATH          WAL base path (verify, restore)\n"
        "  --backup DIR        Backup directory (restore)\n"
        "  --force             Overwrite existing files (restore)\n"
        "  --json              Print status/workers/tasks as JSON\n"
        "  --help, -h          Show this help\n"
        "  --version, -V       Show the version\n");
}

static int parse_port(const char *text)
{
    if (text == NULL || text[0] == '\0')
    {
        return -1;
    }

    char *end = NULL;
    long value = strtol(text, &end, 10);

    if (end == text || *end != '\0' || value < 1 || value > 65535)
    {
        return -1;
    }

    return (int)value;
}

static int parse_task_id(const char *text)
{
    if (text == NULL || text[0] == '\0')
    {
        return -1;
    }

    char *end = NULL;
    long value = strtol(text, &end, 10);

    if (end == text || *end != '\0' || value < 1 || value > 2147483647L)
    {
        return -1;
    }

    return (int)value;
}

static int print_workers_json(const char *reply)
{
    const char *prefix = "WORKERS_REPLY|";
    size_t prefix_len = strlen(prefix);

    if (strncmp(reply, prefix, prefix_len) != 0)
    {
        fprintf(stderr, "idrctl: unexpected reply: %s\n", reply);
        return 0;
    }

    const char *cursor = reply + prefix_len;

    /* Skip the "count=N" summary field. */
    const char *first_sep = strchr(cursor, '|');

    if (first_sep == NULL)
    {
        printf("[]\n");
        return 1;
    }

    cursor = first_sep + 1;
    int first = 1;

    printf("[");

    while (*cursor != '\0')
    {
        const char *end = strchr(cursor, '|');

        if (end == NULL)
        {
            end = cursor + strlen(cursor);
        }

        printf("%s{", first ? "" : ",");
        first = 0;

        const char *field = cursor;
        int first_field = 1;

        while (field < end)
        {
            const char *comma = memchr(field, ',', (size_t)(end - field));

            if (comma == NULL)
            {
                comma = end;
            }

            const char *equals = memchr(field, '=',
                                        (size_t)(comma - field));

            if (equals != NULL)
            {
                printf("%s\"%.*s\":", first_field ? "" : ",",
                       (int)(equals - field), field);

                const char *value = equals + 1;
                int is_number = 1;

                for (const char *p = value; p < comma; p++)
                {
                    if (!isdigit((unsigned char)*p) && *p != '-')
                    {
                        is_number = 0;
                        break;
                    }
                }

                if (is_number && value < comma)
                {
                    printf("%.*s", (int)(comma - value), value);
                }
                else
                {
                    printf("\"%.*s\"", (int)(comma - value), value);
                }

                first_field = 0;
            }

            field = (*comma == ',') ? comma + 1 : comma;
        }

        printf("}");

        cursor = (*end == '|') ? end + 1 : end;
    }

    printf("]\n");
    return 1;
}

/*
 * Split "KEY=VALUE|KEY=VALUE|..." into lines, or into a JSON object
 * when --json is active. Returns 1 on success.
 */
static int print_key_values(const char *reply, const char *prefix)
{
    size_t prefix_len = strlen(prefix);

    if (strncmp(reply, prefix, prefix_len) != 0)
    {
        fprintf(stderr, "idrctl: unexpected reply: %s\n", reply);
        return 0;
    }

    const char *cursor = reply + prefix_len;

    if (*cursor == '|')
    {
        cursor++;
    }

    if (g_json)
    {
        printf("{");

        int first = 1;

        while (*cursor != '\0')
        {
            const char *end = strchr(cursor, '|');

            if (end == NULL)
            {
                end = cursor + strlen(cursor);
            }

            const char *equals = memchr(cursor, '=', (size_t)(end - cursor));

            if (equals != NULL)
            {
                printf("%s\"%.*s\":", first ? "" : ",",
                       (int)(equals - cursor), cursor);

                const char *value = equals + 1;
                int is_number = 1;

                for (const char *p = value; p < end; p++)
                {
                    if (!isdigit((unsigned char)*p) && *p != '-' && *p != '.')
                    {
                        is_number = 0;
                        break;
                    }
                }

                if (is_number && value < end)
                {
                    printf("%.*s", (int)(end - value), value);
                }
                else
                {
                    printf("\"%.*s\"", (int)(end - value), value);
                }

                first = 0;
            }

            cursor = (*end == '|') ? end + 1 : end;
        }

        printf("}\n");
        return 1;
    }

    while (*cursor != '\0')
    {
        const char *end = strchr(cursor, '|');

        if (end == NULL)
        {
            end = cursor + strlen(cursor);
        }

        printf("%.*s\n", (int)(end - cursor), cursor);
        cursor = (*end == '|') ? end + 1 : end;
    }

    return 1;
}

static int online_request(const char *request)
{
    const char *host = g_host != NULL ? g_host : runtime_connect_host();
    int port = g_port >= 0 ? g_port : runtime_connect_port();

    if (port < 0)
    {
        fprintf(stderr,
                "idrctl: IDR_COORDINATOR_PORT must be an integer "
                "between 1 and 65535.\n");
        return 1;
    }

    if (!auth_config_init())
    {
        fprintf(stderr,
                "idrctl: authentication config invalid. Set "
                "IDR_CLIENT_SECRET (or IDR_WORKER_SECRET for insecure "
                "development), or IDR_INSECURE=1.\n");
        return 1;
    }

    struct ClientConnection conn;
    memset(&conn, 0, sizeof(conn));
    conn.fd = -1;

    if (!client_connect(&conn, host, port))
    {
        fprintf(stderr, "idrctl: cannot connect to %s:%d: %s\n",
                host, port, strerror(errno));
        return 1;
    }

    char response[IDRCTL_RESPONSE_MAX];
    int ok = client_submit_request(&conn, request,
                                   response, sizeof(response));

    client_disconnect(&conn);

    if (!ok)
    {
        fprintf(stderr, "idrctl: request failed or response was not "
                        "authentic\n");
        return 1;
    }

    int result = 1;

    if (strncmp(request, "STATUS", 6) == 0)
    {
        result = print_key_values(response, "STATUS_REPLY|");
    }
    else if (strcmp(request, "METRICS") == 0)
    {
        result = print_key_values(response, "METRICS_REPLY|");
    }
    else if (strcmp(request, "WORKERS") == 0)
    {
        if (g_json)
        {
            result = print_workers_json(response);
        }
        else
        {
            printf("%s\n", response);
            result = strncmp(response, "WORKERS_REPLY|", 14) == 0;
        }
    }
    else if (strcmp(request, "TASKS") == 0)
    {
        printf("%s\n", response);
        result = strncmp(response, "TASKS_REPLY|", 12) == 0;
    }
    else if (strncmp(request, "QUERY|", 6) == 0)
    {
        printf("%s\n", response);
        result = strncmp(response, "QUERY_", 6) == 0;
    }
    else
    {
        printf("%s\n", response);
        result = strstr(response, "_ACK") != NULL;
    }

    return result ? 0 : 1;
}

struct VerifyStats
{
    unsigned long long records;
    unsigned long long submits;
    unsigned long long dispatches;
    unsigned long long accepts;
    unsigned long long results;
    unsigned long long last_lsn;
};

static int verify_record(enum WalRecordType type,
                         uint64_t lsn,
                         const char *payload,
                         void *user)
{
    (void)payload;

    struct VerifyStats *stats = user;

    stats->records++;
    stats->last_lsn = lsn;

    switch (type)
    {
        case WAL_RECORD_SUBMIT:   stats->submits++; break;
        case WAL_RECORD_DISPATCH: stats->dispatches++; break;
        case WAL_RECORD_ACCEPT:   stats->accepts++; break;
        case WAL_RECORD_RESULT:   stats->results++; break;
    }

    return 1;
}

static int command_verify(void)
{
    if (g_wal_path == NULL)
    {
        fprintf(stderr, "idrctl: verify requires --wal PATH\n");
        return 1;
    }

    struct VerifyStats stats;
    memset(&stats, 0, sizeof(stats));

    printf("Verifying WAL at %s (coordinator must be stopped)\n",
           g_wal_path);

    int scanned = wal_foreach_record(g_wal_path, 0, verify_record, &stats);

    if (scanned < 0)
    {
        fprintf(stderr,
                "idrctl: WAL verification FAILED: corruption detected. "
                "See docs/runbooks/corruption.md.\n");
        return 1;
    }

    printf("OK: %llu records (submit=%llu dispatch=%llu accept=%llu "
           "result=%llu), last_lsn=%llu\n",
           stats.records, stats.submits, stats.dispatches,
           stats.accepts, stats.results, stats.last_lsn);

    if (scanned != (int)stats.records)
    {
        printf("note: %d records scanned after the snapshot boundary\n",
               scanned);
    }

    return 0;
}

static int copy_file(const char *source, const char *destination)
{
    FILE *in = fopen(source, "rb");

    if (in == NULL)
    {
        fprintf(stderr, "idrctl: cannot open %s: %s\n",
                source, strerror(errno));
        return 0;
    }

    struct stat st;

    if (stat(destination, &st) == 0 && !g_force)
    {
        fprintf(stderr,
                "idrctl: %s already exists; pass --force to overwrite\n",
                destination);
        fclose(in);
        return 0;
    }

    FILE *out = fopen(destination, "wb");

    if (out == NULL)
    {
        fprintf(stderr, "idrctl: cannot create %s: %s\n",
                destination, strerror(errno));
        fclose(in);
        return 0;
    }

    char buffer[65536];
    size_t received;
    int ok = 1;

    while ((received = fread(buffer, 1, sizeof(buffer), in)) > 0)
    {
        if (fwrite(buffer, 1, received, out) != received)
        {
            fprintf(stderr, "idrctl: write failed for %s: %s\n",
                    destination, strerror(errno));
            ok = 0;
            break;
        }
    }

    if (ferror(in))
    {
        fprintf(stderr, "idrctl: read failed for %s\n", source);
        ok = 0;
    }

    if (fflush(out) != 0 || fsync(fileno(out)) != 0)
    {
        fprintf(stderr, "idrctl: fsync failed for %s: %s\n",
                destination, strerror(errno));
        ok = 0;
    }

    fclose(out);
    fclose(in);

    if (ok)
    {
        printf("restored %s -> %s\n", source, destination);
    }

    return ok;
}

static int has_prefix(const char *text, const char *prefix)
{
    return strncmp(text, prefix, strlen(prefix)) == 0;
}

static int command_restore(void)
{
    if (g_wal_path == NULL || g_backup_dir == NULL)
    {
        fprintf(stderr,
                "idrctl: restore requires --backup DIR and --wal PATH\n");
        return 1;
    }

    char wal_copy[WAL_PATH_MAX];

    if (strlen(g_wal_path) >= sizeof(wal_copy))
    {
        fprintf(stderr, "idrctl: WAL path is too long\n");
        return 1;
    }

    strcpy(wal_copy, g_wal_path);

    char *base = basename(wal_copy);
    char directory_copy[WAL_PATH_MAX];

    if (strlen(g_wal_path) >= sizeof(directory_copy))
    {
        return 1;
    }

    strcpy(directory_copy, g_wal_path);
    char *directory = dirname(directory_copy);

    DIR *dir = opendir(g_backup_dir);

    if (dir == NULL)
    {
        fprintf(stderr, "idrctl: cannot open backup directory %s: %s\n",
                g_backup_dir, strerror(errno));
        return 1;
    }

    int copied = 0;
    int failed = 0;
    struct dirent *entry;

    while ((entry = readdir(dir)) != NULL)
    {
        if (strcmp(entry->d_name, ".") == 0 ||
            strcmp(entry->d_name, "..") == 0)
        {
            continue;
        }

        /*
         * Backups hold the WAL base plus its snapshots, manifest,
         * and segments. Only restore files that belong to this base
         * so a shared backup directory cannot inject unrelated files.
         */
        if (!has_prefix(entry->d_name, base))
        {
            continue;
        }

        if (entry->d_name[strlen(base)] != '\0' &&
            entry->d_name[strlen(base)] != '.')
        {
            continue;
        }

        char source[WAL_PATH_MAX * 2];
        char destination[WAL_PATH_MAX * 2];

        int source_len = snprintf(source, sizeof(source), "%s/%s",
                                  g_backup_dir, entry->d_name);
        int dest_len = snprintf(destination, sizeof(destination), "%s/%s",
                                directory, entry->d_name);

        if (source_len < 0 || (size_t)source_len >= sizeof(source) ||
            dest_len < 0 || (size_t)dest_len >= sizeof(destination))
        {
            fprintf(stderr, "idrctl: path too long for %s\n",
                    entry->d_name);
            failed = 1;
            continue;
        }

        if (copy_file(source, destination))
        {
            copied++;
        }
        else
        {
            failed = 1;
        }
    }

    closedir(dir);

    if (copied == 0)
    {
        fprintf(stderr,
                "idrctl: no backup files matching '%s*' in %s\n",
                base, g_backup_dir);
        return 1;
    }

    printf("Restore %s: %d file(s) copied\n",
           failed ? "incomplete" : "complete", copied);

    return failed ? 1 : 0;
}

int main(int argc, char **argv)
{
    const char *command = NULL;
    const char *argument = NULL;

    for (int i = 1; i < argc; i++)
    {
        const char *arg = argv[i];

        if (strcmp(arg, "--help") == 0 || strcmp(arg, "-h") == 0)
        {
            usage(stdout);
            return 0;
        }

        if (strcmp(arg, "--version") == 0 || strcmp(arg, "-V") == 0)
        {
            printf("idrctl (IDR) %s\n", IDR_VERSION);
            return 0;
        }

        if (strcmp(arg, "--host") == 0)
        {
            if (++i >= argc)
            {
                fprintf(stderr, "idrctl: --host requires a value\n");
                return 1;
            }
            g_host = argv[i];
            continue;
        }

        if (strcmp(arg, "--port") == 0)
        {
            if (++i >= argc)
            {
                fprintf(stderr, "idrctl: --port requires a value\n");
                return 1;
            }
            g_port = parse_port(argv[i]);
            if (g_port < 0)
            {
                fprintf(stderr, "idrctl: invalid --port value\n");
                return 1;
            }
            continue;
        }

        if (strcmp(arg, "--wal") == 0)
        {
            if (++i >= argc)
            {
                fprintf(stderr, "idrctl: --wal requires a value\n");
                return 1;
            }
            g_wal_path = argv[i];
            continue;
        }

        if (strcmp(arg, "--backup") == 0)
        {
            if (++i >= argc)
            {
                fprintf(stderr, "idrctl: --backup requires a value\n");
                return 1;
            }
            g_backup_dir = argv[i];
            continue;
        }

        if (strcmp(arg, "--force") == 0)
        {
            g_force = 1;
            continue;
        }

        if (strcmp(arg, "--json") == 0)
        {
            g_json = 1;
            continue;
        }

        if (strncmp(arg, "--", 2) == 0)
        {
            fprintf(stderr, "idrctl: unknown option '%s'\n", arg);
            fprintf(stderr, "idrctl: run with --help for usage\n");
            return 1;
        }

        if (command == NULL)
        {
            command = arg;
        }
        else if (argument == NULL)
        {
            argument = arg;
        }
        else
        {
            fprintf(stderr, "idrctl: unexpected argument '%s'\n", arg);
            return 1;
        }
    }

    if (command == NULL)
    {
        usage(stderr);
        return 1;
    }

    if (strcmp(command, "version") == 0)
    {
        printf("idrctl (IDR) %s\n", IDR_VERSION);
        return 0;
    }

    if (strcmp(command, "verify") == 0)
    {
        return command_verify();
    }

    if (strcmp(command, "restore") == 0)
    {
        return command_restore();
    }

    if (argument != NULL && strcmp(command, "tasks") != 0)
    {
        fprintf(stderr, "idrctl: '%s' takes no arguments\n", command);
        return 1;
    }

    if (g_json)
    {
        fprintf(stderr,
                "idrctl: note: --json applies to status, workers, and "
                "metrics; other replies print raw\n");
    }

    if (strcmp(command, "status") == 0)
    {
        return online_request("STATUS");
    }

    if (strcmp(command, "workers") == 0)
    {
        return online_request("WORKERS");
    }

    if (strcmp(command, "tasks") == 0)
    {
        if (argument != NULL)
        {
            char request[64];

            if (parse_task_id(argument) < 0)
            {
                fprintf(stderr, "idrctl: task ID must be a positive "
                                "integer\n");
                return 1;
            }

            snprintf(request, sizeof(request), "QUERY|%s", argument);
            return online_request(request);
        }

        return online_request("TASKS");
    }

    if (strcmp(command, "metrics") == 0)
    {
        return online_request("METRICS");
    }

    if (strcmp(command, "drain") == 0)
    {
        return online_request("DRAIN");
    }

    if (strcmp(command, "resume") == 0)
    {
        return online_request("RESUME");
    }

    if (strcmp(command, "snapshot") == 0)
    {
        return online_request("SNAPSHOT");
    }

    fprintf(stderr, "idrctl: unknown command '%s'\n", command);
    fprintf(stderr, "idrctl: run with --help for usage\n");

    return 1;
}
