#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ha_config.h"
#include "log.h"

static int g_ha_enabled = 0;
static int g_ha_node_id = 0;
static char g_ha_peers[1024] = "";
static int g_ha_peer_port = HA_PEER_PORT_DEFAULT;
static int g_ha_election_timeout_ms = HA_ELECTION_TIMEOUT_MS_DEFAULT;
static int g_ha_heartbeat_interval_ms = HA_HEARTBEAT_INTERVAL_MS_DEFAULT;
static int g_ha_replication_timeout_ms = HA_REPLICATION_TIMEOUT_MS_DEFAULT;
static int g_ha_max_log_entries_per_msg = HA_MAX_LOG_ENTRIES_PER_MSG;
static int g_ha_quorum = HA_QUORUM_DEFAULT;
static char g_ha_bind_addr[64] = "127.0.0.1";

static int env_int(const char *name, int defval)
{
    const char *v = getenv(name);
    if (v == NULL || *v == '\0')
        return defval;
    char *end = NULL;
    long n = strtol(v, &end, 10);
    if (end == v || *end != '\0')
        return defval;
    return (int)n;
}

static int env_bool(const char *name, int defval)
{
    const char *v = getenv(name);
    if (v == NULL || *v == '\0')
        return defval;
    if (strcmp(v, "1") == 0)
        return 1;
    if (strcmp(v, "true") == 0 || strcmp(v, "TRUE") == 0 ||
        strcmp(v, "yes") == 0 || strcmp(v, "YES") == 0)
        return 1;
    if (strcmp(v, "0") == 0)
        return 0;
    if (strcmp(v, "false") == 0 || strcmp(v, "FALSE") == 0 ||
        strcmp(v, "no") == 0 || strcmp(v, "NO") == 0)
        return 0;
    return defval;
}

static const char *env_str(const char *name, const char *defval)
{
    const char *v = getenv(name);
    if (v == NULL || *v == '\0')
        return defval;
    return v;
}

static int is_valid_ipv4(const char *addr)
{
    if (addr == NULL || *addr == '\0')
        return 0;
    int octets = 0;
    const char *p = addr;
    while (*p)
    {
        if (*p < '0' || *p > '9')
        {
            if (*p != '.')
                return 0;
            octets++;
            if (octets > 3)
                return 0;
        }
        p++;
    }
    return octets == 3;
}

int ha_config_init(int argc, char **argv)
{
    (void)argc;
    (void)argv;

    g_ha_enabled = env_bool("IDR_HA_ENABLED", HA_ENABLED_DEFAULT);

    if (!g_ha_enabled)
        return 1;

    g_ha_node_id = env_int("IDR_HA_NODE_ID", HA_NODE_ID_DEFAULT);
    if (g_ha_node_id < 0 || g_ha_node_id > 255)
    {
        log_error("ha_config_invalid", "IDR_HA_NODE_ID must be in [0, 255]");
        return 0;
    }

    const char *peers = env_str("IDR_HA_PEERS", HA_PEERS_DEFAULT);
    if (strlen(peers) == 0)
    {
        log_error("ha_config_invalid", "IDR_HA_PEERS required when HA enabled");
        return 0;
    }
    if (strlen(peers) >= sizeof(g_ha_peers))
    {
        log_error("ha_config_invalid", "IDR_HA_PEERS too long");
        return 0;
    }
    strcpy(g_ha_peers, peers);

    g_ha_peer_port = env_int("IDR_HA_PEER_PORT", HA_PEER_PORT_DEFAULT);
    if (g_ha_peer_port < 1 || g_ha_peer_port > 65535)
    {
        log_error("ha_config_invalid", "IDR_HA_PEER_PORT must be in [1, 65535]");
        return 0;
    }

    g_ha_election_timeout_ms = env_int("IDR_HA_ELECTION_TIMEOUT_MS",
                                       HA_ELECTION_TIMEOUT_MS_DEFAULT);
    if (g_ha_election_timeout_ms < 100 || g_ha_election_timeout_ms > 60000)
    {
        log_error("ha_config_invalid",
                  "IDR_HA_ELECTION_TIMEOUT_MS must be in [100, 60000]");
        return 0;
    }

    g_ha_heartbeat_interval_ms = env_int("IDR_HA_HEARTBEAT_INTERVAL_MS",
                                         HA_HEARTBEAT_INTERVAL_MS_DEFAULT);
    if (g_ha_heartbeat_interval_ms < 100 || g_ha_heartbeat_interval_ms > 60000)
    {
        log_error("ha_config_invalid",
                  "IDR_HA_HEARTBEAT_INTERVAL_MS must be in [100, 60000]");
        return 0;
    }

    g_ha_replication_timeout_ms = env_int("IDR_HA_REPLICATION_TIMEOUT_MS",
                                          HA_REPLICATION_TIMEOUT_MS_DEFAULT);
    if (g_ha_replication_timeout_ms < 100 || g_ha_replication_timeout_ms > 60000)
    {
        log_error("ha_config_invalid",
                  "IDR_HA_REPLICATION_TIMEOUT_MS must be in [100, 60000]");
        return 0;
    }

    g_ha_max_log_entries_per_msg = env_int("IDR_HA_MAX_LOG_ENTRIES_PER_MSG",
                                           HA_MAX_LOG_ENTRIES_PER_MSG);
    if (g_ha_max_log_entries_per_msg < 1 || g_ha_max_log_entries_per_msg > 500)
    {
        log_error("ha_config_invalid",
                  "IDR_HA_MAX_LOG_ENTRIES_PER_MSG must be in [1, 500]");
        return 0;
    }

    g_ha_quorum = env_int("IDR_HA_QUORUM", HA_QUORUM_DEFAULT);
    if (g_ha_quorum < 1 || g_ha_quorum > 5)
    {
        log_error("ha_config_invalid", "IDR_HA_QUORUM must be in [1, 5]");
        return 0;
    }

    const char *bind_addr = env_str("IDR_HA_BIND_ADDR", "127.0.0.1");
    if (strlen(bind_addr) >= sizeof(g_ha_bind_addr))
    {
        log_error("ha_config_invalid", "IDR_HA_BIND_ADDR too long");
        return 0;
    }
    if (!is_valid_ipv4(bind_addr))
    {
        log_error("ha_config_invalid", "IDR_HA_BIND_ADDR must be a valid IPv4 address");
        return 0;
    }
    strcpy(g_ha_bind_addr, bind_addr);

    log_info("ha_config_loaded",
             "enabled=%d node_id=%d peers=%s peer_port=%d election_timeout_ms=%d "
             "heartbeat_ms=%d repl_timeout_ms=%d max_entries=%d quorum=%d bind=%s",
             g_ha_enabled, g_ha_node_id, g_ha_peers, g_ha_peer_port,
             g_ha_election_timeout_ms, g_ha_heartbeat_interval_ms,
             g_ha_replication_timeout_ms, g_ha_max_log_entries_per_msg,
             g_ha_quorum, g_ha_bind_addr);

    return 1;
}

int ha_config_load_file(const char *path)
{
    (void)path;
    return 1;
}

const char *ha_get_peers(void)
{
    if (g_ha_peers[0] != '\0')
        return g_ha_peers;
    return getenv("IDR_HA_PEERS");
}

int ha_get_node_id(void)
{
    return g_ha_node_id;
}

int ha_get_peer_port(void)
{
    return g_ha_peer_port;
}

int ha_get_election_timeout_ms(void)
{
    return g_ha_election_timeout_ms;
}

int ha_get_heartbeat_interval_ms(void)
{
    return g_ha_heartbeat_interval_ms;
}

int ha_get_replication_timeout_ms(void)
{
    return g_ha_replication_timeout_ms;
}

int ha_get_max_log_entries_per_msg(void)
{
    return g_ha_max_log_entries_per_msg;
}

int ha_get_quorum(void)
{
    return g_ha_quorum;
}

int ha_is_enabled(void)
{
    return g_ha_enabled;
}

const char *ha_get_bind_addr(void)
{
    return g_ha_bind_addr;
}