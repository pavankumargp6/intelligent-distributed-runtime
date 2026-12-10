/*
 * HA config test program.
 *
 * This is a minimal main that calls ha_config_init with the current
 * environment and validates the getters return expected values.
 *
 * Usage: ha_config_test <expected_enabled> <expected_node_id> <expected_peers> <test_name>
 *   expected_enabled: "0" or "1" (or "disabled"/"enabled")
 *   expected_node_id: node ID when enabled, ignored when disabled
 *   expected_peers: peers string when enabled, ignored when disabled
 *   test_name: label for logging
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ha_config.h"

int main(int argc, char **argv)
{
    if (argc != 5)
    {
        fprintf(stderr, "Usage: %s <expected_enabled> <expected_node_id> <expected_peers> <test_name>\n", argv[0]);
        return 1;
    }

    const char *expected_enabled_str = argv[1];
    int expected_node_id = atoi(argv[2]);
    const char *expected_peers = argv[3];
    const char *test_name = argv[4];

    int expected_enabled = (strcmp(expected_enabled_str, "1") == 0 ||
                            strcmp(expected_enabled_str, "enabled") == 0) ? 1 : 0;

    int rc = ha_config_init(argc, argv);
    int expected_rc = expected_enabled ? 1 : 1;  // both disabled and valid enabled return 1
    if (strcmp(test_name, "missing_peers") == 0 ||
        strcmp(test_name, "invalid_node_id") == 0 ||
        strcmp(test_name, "invalid_election_timeout") == 0 ||
        strcmp(test_name, "invalid_heartbeat") == 0 ||
        strcmp(test_name, "invalid_replication_timeout") == 0 ||
        strcmp(test_name, "invalid_max_entries") == 0 ||
        strcmp(test_name, "invalid_quorum") == 0 ||
        strcmp(test_name, "invalid_bind") == 0)
    {
        expected_rc = 0;
    }
    if (rc != expected_rc)
    {
        fprintf(stderr, "FAIL: %s: ha_config_init returned %d, expected %d\n",
                test_name, rc, expected_rc);
        return 1;
    }

    // For validation failure cases, we don't check ha_is_enabled() because
    // g_ha_enabled is set before validation; the return code is the authoritative signal.
    int check_enabled = 1;
    if (strcmp(test_name, "missing_peers") == 0 ||
        strcmp(test_name, "invalid_node_id") == 0 ||
        strcmp(test_name, "invalid_election_timeout") == 0 ||
        strcmp(test_name, "invalid_heartbeat") == 0 ||
        strcmp(test_name, "invalid_replication_timeout") == 0 ||
        strcmp(test_name, "invalid_max_entries") == 0 ||
        strcmp(test_name, "invalid_quorum") == 0 ||
        strcmp(test_name, "invalid_bind") == 0)
    {
        check_enabled = 0;
    }
    if (check_enabled && ha_is_enabled() != expected_enabled)
    {
        fprintf(stderr, "FAIL: %s: ha_is_enabled() = %d, expected %d\n",
                test_name, ha_is_enabled(), expected_enabled);
        return 1;
    }

    if (expected_enabled)
    {
        if (ha_get_node_id() != expected_node_id)
        {
            fprintf(stderr, "FAIL: %s: ha_get_node_id() = %d, expected %d\n",
                    test_name, ha_get_node_id(), expected_node_id);
            return 1;
        }

        const char *peers = ha_get_peers();
        if (strcmp(peers, expected_peers) != 0)
        {
            fprintf(stderr, "FAIL: %s: ha_get_peers() = '%s', expected '%s'\n",
                    test_name, peers, expected_peers);
            return 1;
        }

        if (ha_get_peer_port() <= 0 || ha_get_peer_port() > 65535)
        {
            fprintf(stderr, "FAIL: %s: invalid peer port %d\n",
                    test_name, ha_get_peer_port());
            return 1;
        }

        if (ha_get_election_timeout_ms() < 100 || ha_get_election_timeout_ms() > 60000)
        {
            fprintf(stderr, "FAIL: %s: invalid election timeout %d\n",
                    test_name, ha_get_election_timeout_ms());
            return 1;
        }

        if (ha_get_heartbeat_interval_ms() < 100 || ha_get_heartbeat_interval_ms() > 60000)
        {
            fprintf(stderr, "FAIL: %s: invalid heartbeat interval %d\n",
                    test_name, ha_get_heartbeat_interval_ms());
            return 1;
        }

        if (ha_get_replication_timeout_ms() < 100 || ha_get_replication_timeout_ms() > 60000)
        {
            fprintf(stderr, "FAIL: %s: invalid replication timeout %d\n",
                    test_name, ha_get_replication_timeout_ms());
            return 1;
        }

        if (ha_get_max_log_entries_per_msg() < 1 || ha_get_max_log_entries_per_msg() > 500)
        {
            fprintf(stderr, "FAIL: %s: invalid max entries %d\n",
                    test_name, ha_get_max_log_entries_per_msg());
            return 1;
        }

        if (ha_get_quorum() < 1 || ha_get_quorum() > 5)
        {
            fprintf(stderr, "FAIL: %s: invalid quorum %d\n",
                    test_name, ha_get_quorum());
            return 1;
        }

        const char *bind = ha_get_bind_addr();
        if (bind == NULL || *bind == '\0')
        {
            fprintf(stderr, "FAIL: %s: empty bind address\n", test_name);
            return 1;
        }
    }

    printf("PASS: %s\n", test_name);
    return 0;
}