#ifndef HA_CONFIG_H
#define HA_CONFIG_H

/*
 * High Availability configuration.
 *
 * These settings control the 3-node leader-follower HA mode.
 * When IDR_HA_ENABLED=0 (default), the coordinator runs in
 * single-node mode without any HA machinery.
 *
 * All HA settings have the prefix IDR_HA_.
 */

#define HA_ENABLED_DEFAULT 0
#define HA_NODE_ID_DEFAULT 0
#define HA_PEERS_DEFAULT ""              /* comma-separated host:port list */
#define HA_PEER_PORT_DEFAULT 5002        /* separate from client/worker port */
#define HA_ELECTION_TIMEOUT_MS_DEFAULT 2000
#define HA_HEARTBEAT_INTERVAL_MS_DEFAULT 500
#define HA_REPLICATION_TIMEOUT_MS_DEFAULT 1000
#define HA_MAX_LOG_ENTRIES_PER_MSG 50
#define HA_QUORUM_DEFAULT 2              /* majority of 3 */

#define HA_CONFIG_FILE_DEFAULT ""        /* optional peer config file */

int ha_config_init(int argc, char **argv);
int ha_config_load_file(const char *path);

const char *ha_get_peers(void);
int ha_get_node_id(void);
int ha_get_peer_port(void);
int ha_get_election_timeout_ms(void);
int ha_get_heartbeat_interval_ms(void);
int ha_get_replication_timeout_ms(void);
int ha_get_max_log_entries_per_msg(void);
int ha_get_quorum(void);
int ha_is_enabled(void);
const char *ha_get_bind_addr(void);

#endif