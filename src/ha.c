#define _GNU_SOURCE

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <errno.h>
#include <fcntl.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <poll.h>
#include <time.h>
#include <ctype.h>

#include "ha.h"
#include "ha_protocol.h"
#include "ha_config.h"
#include "wal.h"
#include "network_protocol.h"
#include "log.h"
#include "hmac.h"
#include "sha256.h"

#define HA_CONNECT_TIMEOUT_MS 2000
#define HA_MAX_MESSAGE_SIZE (64 * 1024)
#define HA_RECONNECT_DELAY_MS 1000

/* B1: Term/vote persistence file name */
#define HA_TERM_VOTE_FILE "ha_term_vote.dat"

/* B2: HKDF key derivation for peer plane */
#define HA_KEY_LABEL_PEER "idr-ha-peer-v1"
#define HA_KEY_LABEL_WORKER "idr-worker-v1"
#define HA_KEY_LABEL_CLIENT "idr-client-v1"
#define HA_KEY_LEN 32
#define HA_HMAC_LEN 32  /* SHA256 output */

/* B2: Add HMAC to peer message using existing hmac.c */
static int ha_add_hmac(const unsigned char *key, const char *msg, size_t msg_len,
                       unsigned char *hmac_out)
{
    return hmac_sha256(key, HA_KEY_LEN, msg, msg_len, hmac_out);
}

/* B2: Verify HMAC on peer message */
static int ha_verify_hmac(const unsigned char *key, const char *msg, size_t msg_len,
                          const unsigned char *hmac_in)
{
    unsigned char expected[HA_HMAC_LEN];
    if (!ha_add_hmac(key, msg, msg_len, expected))
        return 0;
    /* Constant-time comparison */
    int diff = 0;
    for (int i = 0; i < HA_HMAC_LEN; i++)
        diff |= expected[i] ^ hmac_in[i];
    return diff == 0;
}

/* B2: Send authenticated peer message */
static int ha_send_auth_message(struct HaContext *ha, int fd, const char *buf, size_t len)
{
    unsigned char hmac[HA_HMAC_LEN];
    ha_add_hmac(ha->peer_key, buf, len, hmac);

    /* Send: length + message + HMAC */
    uint32_t netlen = htonl(len + HA_HMAC_LEN);
    struct iovec iov[3] = {
        {.iov_base = &netlen, .iov_len = 4},
        {.iov_base = (void *)buf, .iov_len = len},
        {.iov_base = hmac, .iov_len = HA_HMAC_LEN}
    };
    struct msghdr msg = {.msg_iov = iov, .msg_iovlen = 3};

    ssize_t sent = sendmsg(fd, &msg, MSG_NOSIGNAL);
    return sent == (ssize_t)(len + HA_HMAC_LEN + 4) ? 1 : 0;
}

/* B2: Receive authenticated peer message */
static int ha_recv_auth_message(struct HaContext *ha, int fd, char *buf, size_t buf_size, int timeout_ms)
{
    uint32_t netlen;
    struct pollfd pfd = {.fd = fd, .events = POLLIN};

    if (poll(&pfd, 1, timeout_ms) <= 0)
        return -1;

    ssize_t n = recv(fd, &netlen, 4, MSG_WAITALL);
    if (n != 4)
        return -1;

    uint32_t total_len = ntohl(netlen);
    if (total_len < HA_HMAC_LEN || total_len > buf_size)
        return -1;

    /* Receive message + HMAC */
    char *msg_buf = buf;
    size_t remaining = total_len;
    while (remaining > 0)
    {
        n = recv(fd, msg_buf, remaining, 0);
        if (n <= 0)
            return -1;
        msg_buf += n;
        remaining -= n;
    }

    /* Verify HMAC */
    size_t msg_len = total_len - HA_HMAC_LEN;
    unsigned char *hmac_in = (unsigned char *)(buf + msg_len);
    if (!ha_verify_hmac(ha->peer_key, buf, msg_len, hmac_in))
    {
        log_warn("ha_auth_fail", "HMAC verification failed on peer message");
        return -1;
    }

    return (int)msg_len;
}

/* B2: Derive per-plane keys from IDR_SECRET_KEY using HKDF-SHA256 */
static int ha_derive_keys(struct HaContext *ha)
{
    const char *master_secret = getenv("IDR_SECRET_KEY");
    if (!master_secret || strlen(master_secret) != 64)
    {
        log_error("ha_derive_keys", "IDR_SECRET_KEY must be 64 hex chars (32 bytes)");
        return 0;
    }

    /* Decode hex master secret */
    unsigned char master[32];
    for (int i = 0; i < 32; i++)
    {
        sscanf(master_secret + 2 * i, "%2hhx", &master[i]);
    }

    /* B2: Derive peer key using HKDF-SHA256 */
    /* Extract: PRK = HMAC-SHA256(salt=zero, IKM=master) */
    unsigned char prk[32];
    unsigned char salt[32] = {0};
    if (!hmac_sha256(salt, 32, master, 32, prk))
    {
        log_error("ha_derive_keys", "HKDF extract failed");
        return 0;
    }

    /* Expand: peer_key = HMAC-SHA256(PRK, "idr-ha-peer-v1" || 0x01) */
    unsigned char info_peer[64];
    size_t info_len = snprintf((char *)info_peer, sizeof(info_peer), "%s%c", HA_KEY_LABEL_PEER, 0x01);
    if (!hmac_sha256(prk, 32, info_peer, info_len, ha->peer_key))
    {
        log_error("ha_derive_keys", "HKDF expand peer failed");
        return 0;
    }

    /* Expand: worker_key = HMAC-SHA256(PRK, "idr-worker-v1" || 0x01) */
    unsigned char info_worker[64];
    info_len = snprintf((char *)info_worker, sizeof(info_worker), "%s%c", HA_KEY_LABEL_WORKER, 0x01);
    if (!hmac_sha256(prk, 32, info_worker, info_len, ha->worker_key))
    {
        log_error("ha_derive_keys", "HKDF expand worker failed");
        return 0;
    }

    /* Expand: client_key = HMAC-SHA256(PRK, "idr-client-v1" || 0x01) */
    unsigned char info_client[64];
    info_len = snprintf((char *)info_client, sizeof(info_client), "%s%c", HA_KEY_LABEL_CLIENT, 0x01);
    if (!hmac_sha256(prk, 32, info_client, info_len, ha->client_key))
    {
        log_error("ha_derive_keys", "HKDF expand client failed");
        return 0;
    }

    log_info("ha_derive_keys", "Derived peer/worker/client keys from IDR_SECRET_KEY");
    return 1;
}

/* B1: Save current term and voted_for to disk */
static int ha_persist_term_vote(struct HaContext *ha)
{
    if (!ha || !ha->enabled || ha->wal_base_path[0] == '\0')
        return 0;

    char path[1100];
    snprintf(path, sizeof(path), "%s.%s", ha->wal_base_path, HA_TERM_VOTE_FILE);

    FILE *f = fopen(path, "w");
    if (!f)
    {
        log_warn("ha_persist_term_vote", "Failed to open %s for writing: %s",
                 path, strerror(errno));
        return 0;
    }

    int written = fprintf(f, "term=%lu\nvoted_for=%d\n", ha->current_term, ha->voted_for);
    if (written < 0)
    {
        log_warn("ha_persist_term_vote", "Failed to write term/vote: %s", strerror(errno));
        fclose(f);
        return 0;
    }

    fflush(f);
    int fd = fileno(f);
    if (fd >= 0)
        fsync(fd);
    fclose(f);

    log_debug("ha_persist_term_vote", "Saved term=%lu voted_for=%d", ha->current_term, ha->voted_for);
    return 1;
}

/* B1: Load current term and voted_for from disk */
static int ha_load_term_vote(struct HaContext *ha)
{
    if (!ha || ha->wal_base_path[0] == '\0')
        return 0;

    char path[1100];
    snprintf(path, sizeof(path), "%s.%s", ha->wal_base_path, HA_TERM_VOTE_FILE);

    FILE *f = fopen(path, "r");
    if (!f)
    {
        log_debug("ha_load_term_vote", "No persisted term/vote file (first start)");
        return 0;
    }

    uint64_t term = 0;
    int voted_for = -1;
    int read = 0;

    char line[128];
    while (fgets(line, sizeof(line), f))
    {
        if (strncmp(line, "term=", 5) == 0)
        {
            term = strtoull(line + 5, NULL, 10);
            read++;
        }
        else if (strncmp(line, "voted_for=", 10) == 0)
        {
            voted_for = atoi(line + 10);
            read++;
        }
    }

    fclose(f);

    if (read == 2)
    {
        ha->current_term = term;
        ha->voted_for = voted_for;
        log_info("ha_load_term_vote", "Loaded term=%lu voted_for=%d", term, voted_for);
        return 1;
    }

    log_warn("ha_load_term_vote", "Invalid term/vote file format");
    return 0;
}

static int ha_parse_peers(const char *csv, struct HaPeer *peers, int max_peers, int default_port)
{
    if (!csv || !*csv)
        return 0;

    int count = 0;
    char *copy = strdup(csv);
    if (!copy)
        return 0;

    char *token = strtok(copy, ",");
    while (token && count < max_peers)
    {
        char *colon = strrchr(token, ':');
        if (!colon)
        {
            token = strtok(NULL, ",");
            continue;
        }

        *colon = '\0';
        char *host = token;
        int port = atoi(colon + 1);
        if (port <= 0 || port > 65535)
            port = default_port;

        strncpy(peers[count].host, host, sizeof(peers[count].host) - 1);
        peers[count].host[sizeof(peers[count].host) - 1] = '\0';
        peers[count].port = port;
        peers[count].node_id = count;  // will be overridden by peer's actual ID on connect
        peers[count].fd = -1;
        peers[count].connected = 0;
        peers[count].last_contact = 0;
        peers[count].match_lsn = 0;
        peers[count].next_lsn = 0;
        peers[count].term = 0;
        peers[count].voted_for = -1;

        count++;
        token = strtok(NULL, ",");
    }

    free(copy);
    return count;
}

static int ha_create_listener(const char *bind_addr, int port)
{
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0)
    {
        log_error("ha_listener_failed", "socket: %s", strerror(errno));
        return -1;
    }

    int opt = 1;
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));

    struct sockaddr_in addr = {0};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(port);
    if (inet_pton(AF_INET, bind_addr, &addr.sin_addr) <= 0)
    {
        log_error("ha_listener_failed", "invalid bind address: %s", bind_addr);
        close(fd);
        return -1;
    }

    if (bind(fd, (struct sockaddr *)&addr, sizeof(addr)) < 0)
    {
        log_error("ha_listener_failed", "bind: %s", strerror(errno));
        close(fd);
        return -1;
    }

    if (listen(fd, 10) < 0)
    {
        log_error("ha_listener_failed", "listen: %s", strerror(errno));
        close(fd);
        return -1;
    }

    fcntl(fd, F_SETFL, fcntl(fd, F_GETFL, 0) | O_NONBLOCK);
    return fd;
}

static int ha_connect_peer(struct HaPeer *peer, int timeout_ms)
{
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0)
        return -1;

    fcntl(fd, F_SETFL, fcntl(fd, F_GETFL, 0) | O_NONBLOCK);

    struct sockaddr_in addr = {0};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(peer->port);
    if (inet_pton(AF_INET, peer->host, &addr.sin_addr) <= 0)
    {
        close(fd);
        return -1;
    }

    int rc = connect(fd, (struct sockaddr *)&addr, sizeof(addr));
    if (rc < 0 && errno != EINPROGRESS)
    {
        close(fd);
        return -1;
    }

    struct pollfd pfd = {.fd = fd, .events = POLLOUT};
    rc = poll(&pfd, 1, timeout_ms);
    if (rc <= 0)
    {
        close(fd);
        return -1;
    }

    int err = 0;
    socklen_t len = sizeof(err);
    if (getsockopt(fd, SOL_SOCKET, SO_ERROR, &err, &len) < 0 || err != 0)
    {
        close(fd);
        return -1;
    }

    fcntl(fd, F_SETFL, fcntl(fd, F_GETFL, 0) & ~O_NONBLOCK);
    return fd;
}

static void ha_notify_commit(struct HaContext *ha, uint64_t new_commit_lsn);

static int ha_send_message(int fd, const char *buf, size_t len)
{
    uint32_t netlen = htonl(len);
    struct iovec iov[2] = {
        {.iov_base = &netlen, .iov_len = 4},
        {.iov_base = (void *)buf, .iov_len = len}
    };
    struct msghdr msg = {.msg_iov = iov, .msg_iovlen = 2};

    ssize_t sent = sendmsg(fd, &msg, MSG_NOSIGNAL);
    return sent == (ssize_t)(len + 4) ? 1 : 0;
}

static int ha_recv_message(int fd, char *buf, size_t buf_size, int timeout_ms)
{
    uint32_t netlen;
    struct pollfd pfd = {.fd = fd, .events = POLLIN};

    if (poll(&pfd, 1, timeout_ms) <= 0)
        return -1;

    ssize_t n = recv(fd, &netlen, 4, MSG_WAITALL);
    if (n != 4)
        return -1;

    uint32_t len = ntohl(netlen);
    if (len > buf_size || len == 0)
        return -1;

    n = recv(fd, buf, len, MSG_WAITALL);
    return n == (ssize_t)len ? (int)len : -1;
}

static void ha_reset_election_timer(struct HaContext *ha)
{
    ha->election_deadline = time(NULL) + (ha->election_timeout_ms / 1000) + 1;
}

static void ha_become_follower(struct HaContext *ha, uint64_t term)
{
    if (term > ha->current_term)
    {
        ha->current_term = term;
        ha->voted_for = -1;
    }
    ha->state = HA_STATE_FOLLOWER;
    ha->leader_id = 0;
    ha->leader_term = 0;
    ha_reset_election_timer(ha);
    ha_persist_term_vote(ha);  /* B1: Persist on state change */
    log_info("ha_state_change", "state=follower term=%lu", ha->current_term);
}

static void ha_become_candidate(struct HaContext *ha)
{
    ha->current_term++;
    ha->state = HA_STATE_CANDIDATE;
    ha->voted_for = ha->node_id;
    ha->leader_id = 0;
    ha->leader_term = 0;
    ha_reset_election_timer(ha);
    ha_persist_term_vote(ha);  /* B1: Persist on state change */
    log_info("ha_state_change", "state=candidate term=%lu", ha->current_term);
}

static void ha_become_leader(struct HaContext *ha)
{
    ha->state = HA_STATE_LEADER;
    ha->leader_id = ha->node_id;
    ha->leader_term = ha->current_term;
    ha->repl.commit_lsn = ha->last_lsn;
    ha->repl.apply_lsn = ha->last_lsn;
    ha->repl.last_repl_activity = time(NULL);

    for (int i = 0; i < ha->peer_count; i++)
    {
        ha->peers[i].match_lsn = 0;
        ha->peers[i].next_lsn = ha->last_lsn + 1;
    }

    ha_persist_term_vote(ha);  /* B1: Persist on state change */
    log_info("ha_state_change", "state=leader term=%lu leader_id=%lu",
             ha->current_term, ha->leader_id);
}

static int ha_send_ping(struct HaContext *ha, struct HaPeer *peer)
{
    char buf[128];
    int len = ha_encode_ping(buf, sizeof(buf), ha->current_term, ha->last_lsn, ha->leader_id);
    if (len <= 0)
        return 0;

    return ha_send_auth_message(ha, peer->fd, buf, len);
}

static int ha_send_vote_req(struct HaContext *ha, struct HaPeer *peer)
{
    char buf[128];
    int len = ha_encode_vote_req(buf, sizeof(buf),
                                 ha->current_term, ha->node_id,
                                 ha->last_lsn, ha->last_term);
    if (len <= 0)
        return 0;

    return ha_send_auth_message(ha, peer->fd, buf, len);
}

struct HaReplCollect
{
    struct HaReplEntry *entries;
    char (*payloads)[WAL_LINE_MAX];
    int count;
    int max;
    uint64_t want_after;
};

static int ha_collect_repl_cb(enum WalRecordType type,
                              uint64_t lsn,
                              const char *payload,
                              void *user)
{
    struct HaReplCollect *c = user;

    if (lsn <= c->want_after)
        return 1;
    if (c->count >= c->max)
        return 0;

    struct HaReplEntry *e = &c->entries[c->count];
    e->lsn = lsn;
    e->type = (uint32_t)type;
    e->payload_len = (uint32_t)strlen(payload);
    e->payload = c->payloads[c->count];
    memcpy((void *)e->payload, payload, e->payload_len);
    e->crc32c = ha_crc32c(0, e->payload, e->payload_len);
    c->count++;
    return 1;
}

static int ha_send_repl(struct HaContext *ha, struct HaPeer *peer)
{
    if (peer->next_lsn > ha->last_lsn)
        return 1;

    int max_entries = ha->max_entries_per_msg;
    if (max_entries > 500)
        max_entries = 500;

    struct HaReplCollect collect;
    memset(&collect, 0, sizeof(collect));
    collect.entries = calloc((size_t)max_entries, sizeof(struct HaReplEntry));
    collect.payloads = calloc((size_t)max_entries, WAL_LINE_MAX);
    if (collect.entries == NULL || collect.payloads == NULL)
    {
        free(collect.entries);
        free(collect.payloads);
        return 0;
    }
    collect.max = max_entries;
    collect.want_after = peer->next_lsn > 0 ? peer->next_lsn - 1 : 0;

    int scanned = -1;
    if (ha->wal_base_path[0] != '\0')
    {
        scanned = wal_foreach_record(ha->wal_base_path,
                                     collect.want_after,
                                     ha_collect_repl_cb, &collect);
    }

    if (scanned < 0 || collect.count == 0)
    {
        free(collect.entries);
        free(collect.payloads);
        return scanned < 0 ? 0 : 1;
    }

    char *buf = malloc(HA_MAX_MESSAGE_SIZE);
    if (buf == NULL)
    {
        free(collect.entries);
        free(collect.payloads);
        return 0;
    }

    uint64_t send_lsn = collect.entries[collect.count - 1].lsn;
    int len = ha_encode_repl(buf, HA_MAX_MESSAGE_SIZE,
                             ha->current_term, send_lsn,
                             collect.entries, collect.count,
                             ha->repl.commit_lsn);
    int rc = 0;
    if (len > 0)
        rc = ha_send_auth_message(ha, peer->fd, buf, (size_t)len);

    free(buf);
    free(collect.entries);
    free(collect.payloads);
    return rc;
}

static int ha_handle_ping(struct HaContext *ha, struct HaPeer *peer,
                          uint64_t term, uint64_t lsn, uint64_t leader_id)
{
    (void)lsn;
    if (term > ha->current_term)
    {
        ha_become_follower(ha, term);
    }

    if (term >= ha->current_term && ha->state != HA_STATE_LEADER)
    {
        ha->leader_id = leader_id;
        ha->leader_term = term;
        ha_reset_election_timer(ha);
    }

    char buf[128];
    int len = ha_encode_pong(buf, sizeof(buf), ha->current_term, ha->last_lsn, ha->last_lsn);
    return ha_send_auth_message(ha, peer->fd, buf, len);
}

static int ha_handle_vote_req(struct HaContext *ha, struct HaPeer *peer,
                              uint64_t term, uint64_t candidate_id,
                              uint64_t last_lsn, uint64_t last_term)
{
    int granted = 0;

    if (term > ha->current_term)
    {
        ha_become_follower(ha, term);
    }

    if (term == ha->current_term &&
        (ha->voted_for == -1 || ha->voted_for == (int)candidate_id))
    {
        // Grant vote if candidate's log is at least as up-to-date
        int log_ok = (last_term > ha->last_term) ||
                     (last_term == ha->last_term && last_lsn >= ha->last_lsn);
        if (log_ok)
        {
            granted = 1;
            ha->voted_for = candidate_id;
            ha_reset_election_timer(ha);
        }
    }

    char buf[128];
    int len = ha_encode_vote_resp(buf, sizeof(buf), ha->current_term, granted, ha->node_id);
    return ha_send_auth_message(ha, peer->fd, buf, len);
}

static int ha_handle_vote_resp(struct HaContext *ha, struct HaPeer *peer,
                               uint64_t term, int granted, uint64_t voter_id)
{
    (void)peer;
    if (term > ha->current_term)
    {
        ha_become_follower(ha, term);
        return 1;
    }

    if (ha->state != HA_STATE_CANDIDATE || term != ha->current_term)
        return 1;

    if (granted)
    {
        // Record that this peer voted for us
        for (int i = 0; i < ha->peer_count; i++)
        {
            if (ha->peers[i].node_id == (int)voter_id)
            {
                ha->peers[i].voted_for = ha->node_id;
                break;
            }
        }

        int votes = 1;  // self vote
        for (int i = 0; i < ha->peer_count; i++)
        {
            if (ha->peers[i].voted_for == ha->node_id)
                votes++;
        }

        if (votes >= ha->quorum)
        {
            ha_become_leader(ha);
        }
    }
    return 1;
}

static int ha_handle_repl(struct HaContext *ha, struct HaPeer *peer,
                          uint64_t term, uint64_t lsn,
                          struct HaReplEntry *entries, int count,
                          uint64_t commit_lsn)
{
    (void)lsn;
    if (term > ha->current_term)
    {
        ha_become_follower(ha, term);
        return 1;
    }

    if (term < ha->current_term)
    {
        // Reject stale term
        char buf[128];
        int len = ha_encode_repl_ack(buf, sizeof(buf), ha->current_term, ha->last_lsn,
                                     ha->last_lsn, ha->last_lsn);
        return ha_send_auth_message(ha, peer->fd, buf, len);
    }

    // Apply entries to local WAL
    for (int i = 0; i < count; i++)
    {
        if (entries[i].lsn <= ha->last_lsn)
            continue;

        // Verify CRC
        uint32_t crc = ha_crc32c(0, entries[i].payload, entries[i].payload_len);
        if (crc != entries[i].crc32c)
        {
            log_warn("ha_repl_crc_mismatch", "lsn=%lu expected=%u got=%u",
                     entries[i].lsn, entries[i].crc32c, crc);
            break;
        }

        // Append to local WAL
        if (ha->wal)
        {
            if (!wal_append_typed(ha->wal, entries[i].type, entries[i].payload))
            {
                log_error("ha_repl_wal_append_failed", "lsn=%lu", entries[i].lsn);
                break;
            }
        }
        ha->last_lsn = entries[i].lsn;
        ha->last_term = term;
    }

    /* B3: Follower applies state machine through commit_lsn, not just in-flight table */
    if (commit_lsn > ha->repl.commit_lsn && ha->repl.apply_lsn < commit_lsn)
    {
        ha->repl.apply_lsn = commit_lsn;
        log_info("ha_repl_applied", "apply_lsn=%lu commit_lsn=%lu", ha->repl.apply_lsn, commit_lsn);
    }

    // Send ACK with applied_lsn
    char buf[128];
    int len = ha_encode_repl_ack(buf, sizeof(buf), ha->current_term, ha->last_lsn,
                                 ha->last_lsn, ha->repl.apply_lsn);
    return ha_send_auth_message(ha, peer->fd, buf, len);
}

static int ha_handle_repl_ack(struct HaContext *ha, struct HaPeer *peer,
                              uint64_t term, uint64_t lsn,
                              uint64_t acked_lsn, uint64_t applied_lsn)
{
    (void)lsn;
    if (term != ha->current_term || ha->state != HA_STATE_LEADER)
        return 1;

    if (acked_lsn > peer->match_lsn)
        peer->match_lsn = acked_lsn;
    if (applied_lsn > peer->match_lsn)
        peer->match_lsn = applied_lsn;
    peer->next_lsn = peer->match_lsn + 1;

    // Check if we can commit more
    int acked_count = 1;  // self
    for (int i = 0; i < ha->peer_count; i++)
    {
        if (ha->peers[i].match_lsn > ha->repl.commit_lsn)
            acked_count++;
    }

    if (acked_count >= ha->quorum && ha->repl.commit_lsn < peer->match_lsn)
    {
        uint64_t old_commit_lsn = ha->repl.commit_lsn;
        ha->repl.commit_lsn = peer->match_lsn;
        ha->repl.last_repl_activity = time(NULL);
        log_info("ha_repl_committed", "commit_lsn=%lu acked_count=%d quorum=%d",
                 ha->repl.commit_lsn, acked_count, ha->quorum);
        
        /* B5: Notify commit callback for pending SUBMIT ACKs */
        if (ha->repl.commit_lsn > old_commit_lsn)
        {
            ha_notify_commit(ha, ha->repl.commit_lsn);
        }
    }

    return 1;
}

static int ha_handle_stepdown(struct HaContext *ha, struct HaPeer *peer,
                              uint64_t term, uint64_t new_leader_id,
                              uint64_t new_term)
{
    (void)peer;
    if (term > ha->current_term)
    {
        ha_become_follower(ha, term);
    }

    if (new_term >= ha->current_term)
    {
        ha->leader_id = new_leader_id;
        ha->leader_term = new_term;
        ha_reset_election_timer(ha);
        log_info("ha_stepdown_received", "new_leader=%lu new_term=%lu",
                 new_leader_id, new_term);
    }
    return 1;
}

static int ha_process_peer_message(struct HaContext *ha, int peer_idx, const char *buf, int len)
{
    struct HaPeer *peer = &ha->peers[peer_idx];
    uint8_t type;
    uint64_t term, lsn;
    uint32_t sender_id32 = 0;
    uint64_t sender_id = 0;

    if (!ha_read_header(buf, len, &type, &term, &lsn, &sender_id32))
        return 0;
    sender_id = sender_id32;

    peer->node_id = (int)sender_id;
    peer->last_contact = time(NULL);
    peer->term = term;

    switch (type)
    {
    case HA_MSG_PING:
        {
            uint64_t leader_id, timestamp;
            if (!ha_decode_ping(buf, len, &term, &lsn, &leader_id, &sender_id, &timestamp))
                return 0;
            return ha_handle_ping(ha, peer, term, lsn, leader_id);
        }
    case HA_MSG_VOTE_REQ:
        {
            uint64_t candidate_id, last_lsn, last_term;
            if (!ha_decode_vote_req(buf, len, &term, &candidate_id, &last_lsn, &last_term, &sender_id))
                return 0;
            return ha_handle_vote_req(ha, peer, term, candidate_id, last_lsn, last_term);
        }
    case HA_MSG_VOTE_RESP:
        {
            int granted;
            uint64_t voter_id;
            if (!ha_decode_vote_resp(buf, len, &term, &granted, &voter_id, &sender_id))
                return 0;
            return ha_handle_vote_resp(ha, peer, term, granted, voter_id);
        }
    case HA_MSG_REPL:
        {
            struct HaReplEntry *entries = NULL;
            int count = 0;
            uint64_t commit_lsn = 0;
            if (!ha_decode_repl(buf, len, &term, &lsn, &entries, &count, &commit_lsn, &sender_id))
                return 0;
            int rc = ha_handle_repl(ha, peer, term, lsn, entries, count, commit_lsn);
            ha_free_repl_entries(entries);
            return rc;
        }
    case HA_MSG_REPL_ACK:
        {
            uint64_t acked_lsn, applied_lsn;
            if (!ha_decode_repl_ack(buf, len, &term, &lsn, &acked_lsn, &applied_lsn, &sender_id))
                return 0;
            return ha_handle_repl_ack(ha, peer, term, lsn, acked_lsn, applied_lsn);
        }
    case HA_MSG_STEPDOWN:
        {
            uint64_t new_leader_id, new_term;
            if (!ha_decode_stepdown(buf, len, &term, &new_leader_id, &new_term, &sender_id))
                return 0;
            return ha_handle_stepdown(ha, peer, term, new_leader_id, new_term);
        }
    default:
        log_warn("ha_unknown_msg_type", "type=%d from peer=%d", type, sender_id);
        return 1;
    }
}

static void ha_accept_connections(struct HaContext *ha)
{
    while (1)
    {
        struct sockaddr_in addr;
        socklen_t addrlen = sizeof(addr);
        int fd = accept(ha->peer_fd, (struct sockaddr *)&addr, &addrlen);
        if (fd < 0)
        {
            if (errno == EAGAIN || errno == EWOULDBLOCK)
                break;
            log_error("ha_accept_failed", "accept: %s", strerror(errno));
            break;
        }

        fcntl(fd, F_SETFL, fcntl(fd, F_GETFL, 0) | O_NONBLOCK);

        // Find a free peer slot or add new
        int slot = -1;
        for (int i = 0; i < ha->peer_count; i++)
        {
            if (ha->peers[i].fd < 0)
            {
                slot = i;
                break;
            }
        }

        if (slot == -1 && ha->peer_count < HA_MAX_PEERS)
        {
            slot = ha->peer_count++;
        }

        if (slot >= 0)
        {
            ha->peers[slot].fd = fd;
            ha->peers[slot].connected = 1;
            ha->peers[slot].last_contact = time(NULL);
            log_info("ha_peer_connected", "peer_idx=%d fd=%d", slot, fd);
        }
        else
        {
            close(fd);
        }
    }
}

static void ha_reconnect_peers(struct HaContext *ha)
{
    time_t now = time(NULL);
    for (int i = 0; i < ha->peer_count; i++)
    {
        struct HaPeer *peer = &ha->peers[i];
        if (peer->fd >= 0)
            continue;

        if (now - peer->last_contact < (HA_RECONNECT_DELAY_MS / 1000))
            continue;

        int fd = ha_connect_peer(peer, HA_CONNECT_TIMEOUT_MS);
        if (fd >= 0)
        {
            peer->fd = fd;
            peer->connected = 1;
            peer->last_contact = now;
            log_info("ha_peer_reconnected", "peer_idx=%d fd=%d", i, fd);
        }
    }
}

static void ha_send_heartbeats(struct HaContext *ha)
{
    time_t now = time(NULL);
    if (now - ha->last_heartbeat_sent < (ha->heartbeat_interval_ms / 1000))
        return;

    for (int i = 0; i < ha->peer_count; i++)
    {
        struct HaPeer *peer = &ha->peers[i];
        if (!peer->connected || peer->fd < 0)
            continue;

        ha_send_ping(ha, peer);
    }
    ha->last_heartbeat_sent = now;
}

static void ha_start_election(struct HaContext *ha)
{
    ha_become_candidate(ha);
    for (int i = 0; i < ha->peer_count; i++)
    {
        struct HaPeer *peer = &ha->peers[i];
        if (peer->fd >= 0 && peer->connected)
        {
            ha_send_vote_req(ha, peer);
        }
    }
}

static void ha_check_election_timeout(struct HaContext *ha)
{
    if (ha->state == HA_STATE_LEADER)
    {
        /* B4: Leader checks for quorum loss - step down if quorum lost */
        if (!ha_has_quorum(ha))
        {
            log_warn("ha_quorum_lost", "Leader lost quorum, stepping down");
            ha_become_follower(ha, ha->current_term);
        }
        return;
    }

    time_t now = time(NULL);
    if (now >= ha->election_deadline)
    {
        ha_start_election(ha);
    }
}

static void ha_replicate(struct HaContext *ha)
{
    if (ha->state != HA_STATE_LEADER)
        return;

    for (int i = 0; i < ha->peer_count; i++)
    {
        struct HaPeer *peer = &ha->peers[i];
        if (!peer->connected || peer->fd < 0)
            continue;

        if (peer->next_lsn <= ha->last_lsn)
        {
            ha_send_repl(ha, peer);
        }
    }
}

static void ha_poll_peers(struct HaContext *ha, int timeout_ms)
{
    struct pollfd fds[HA_MAX_PEERS + 1];
    int nfds = 0;

    fds[nfds++] = (struct pollfd){.fd = ha->peer_fd, .events = POLLIN};

    for (int i = 0; i < ha->peer_count; i++)
    {
        if (ha->peers[i].fd >= 0)
        {
            fds[nfds++] = (struct pollfd){.fd = ha->peers[i].fd, .events = POLLIN};
        }
    }

    int rc = poll(fds, nfds, timeout_ms);
    if (rc <= 0)
        return;

    if (fds[0].revents & POLLIN)
    {
        ha_accept_connections(ha);
    }

    for (int i = 1; i < nfds; i++)
    {
        if (!(fds[i].revents & POLLIN))
            continue;

        int peer_idx = -1;
        for (int j = 0; j < ha->peer_count; j++)
        {
            if (ha->peers[j].fd == fds[i].fd)
            {
                peer_idx = j;
                break;
            }
        }

        if (peer_idx < 0)
            continue;

        char buf[HA_MAX_MESSAGE_SIZE];
        int len = ha_recv_auth_message(ha, fds[i].fd, buf, sizeof(buf), 0);
        if (len <= 0)
        {
            log_warn("ha_peer_disconnected", "peer_idx=%d fd=%d", peer_idx, fds[i].fd);
            close(fds[i].fd);
            ha->peers[peer_idx].fd = -1;
            ha->peers[peer_idx].connected = 0;
            ha->peers[peer_idx].last_contact = time(NULL);
            continue;
        }

        ha_process_peer_message(ha, peer_idx, buf, len);
    }
}

int ha_init(struct HaContext *ha,
            struct Wal *wal,
            const char *wal_base_path,
            const char *bind_addr,
            int peer_port,
            int node_id,
            const char *peers_csv,
            int election_timeout_ms,
            int heartbeat_interval_ms,
            int replication_timeout_ms,
            int max_entries_per_msg,
            int quorum)
{
    memset(ha, 0, sizeof(*ha));

    ha->enabled = 1;
    ha->node_id = node_id;
    ha->state = HA_STATE_FOLLOWER;
    ha->current_term = 0;
    ha->voted_for = -1;
    ha->last_lsn = 0;
    ha->last_term = 0;
    ha->peer_port = peer_port;
    ha->peer_fd = -1;
    ha->election_timeout_ms = election_timeout_ms;
    ha->heartbeat_interval_ms = heartbeat_interval_ms;
    ha->replication_timeout_ms = replication_timeout_ms;
    ha->max_entries_per_msg = max_entries_per_msg;
    ha->quorum = quorum;
    ha->leader_id = 0;
    ha->leader_term = 0;
    ha->wal = wal;
    if (wal_base_path)
    {
        strncpy(ha->wal_base_path, wal_base_path, sizeof(ha->wal_base_path) - 1);
        ha->wal_base_path[sizeof(ha->wal_base_path) - 1] = '\0';
    }
    ha->election_deadline = time(NULL) + (election_timeout_ms / 1000) + 1;
    ha->last_heartbeat_sent = 0;

    /* B2: Derive per-plane keys from IDR_SECRET_KEY */
    if (!ha_derive_keys(ha))
    {
        log_error("ha_init_failed", "Failed to derive HA keys from IDR_SECRET_KEY");
        return 0;
    }

    ha->peer_count = ha_parse_peers(peers_csv, ha->peers, HA_MAX_PEERS, peer_port);
    if (ha->peer_count == 0)
    {
        log_error("ha_init_failed", "no valid peers configured");
        return 0;
    }

    // Include self in quorum calculation
    if (quorum > ha->peer_count + 1)
    {
        log_error("ha_init_failed", "quorum %d > cluster size %d",
                  quorum, ha->peer_count + 1);
        return 0;
    }

    ha->peer_fd = ha_create_listener(bind_addr, peer_port);
    if (ha->peer_fd < 0)
    {
        return 0;
    }

    /* B1: Load persisted term and voted_for from disk */
    ha_load_term_vote(ha);

    log_info("ha_init", "node_id=%d peer_port=%d peers=%d quorum=%d election_timeout=%d",
             node_id, peer_port, ha->peer_count, quorum, election_timeout_ms);

    return 1;
}

int ha_start(struct HaContext *ha)
{
    if (!ha->enabled)
        return 1;

    // Connect to all peers
    for (int i = 0; i < ha->peer_count; i++)
    {
        int fd = ha_connect_peer(&ha->peers[i], HA_CONNECT_TIMEOUT_MS);
        if (fd >= 0)
        {
            ha->peers[i].fd = fd;
            ha->peers[i].connected = 1;
            ha->peers[i].last_contact = time(NULL);
        }
    }

    log_info("ha_started", "peer_fd=%d", ha->peer_fd);
    return 1;
}

void ha_stop(struct HaContext *ha)
{
    if (!ha->enabled)
        return;

    if (ha->peer_fd >= 0)
    {
        close(ha->peer_fd);
        ha->peer_fd = -1;
    }

    for (int i = 0; i < ha->peer_count; i++)
    {
        if (ha->peers[i].fd >= 0)
        {
            close(ha->peers[i].fd);
            ha->peers[i].fd = -1;
        }
    }

    ha->enabled = 0;
    log_info("ha_stopped", "");
}

int ha_poll(struct HaContext *ha, int timeout_ms)
{
    if (!ha->enabled)
        return 1;

    ha_reconnect_peers(ha);
    ha_poll_peers(ha, timeout_ms);
    ha_check_election_timeout(ha);
    ha_send_heartbeats(ha);
    ha_replicate(ha);

    return 1;
}

void ha_wal_advanced(struct HaContext *ha, uint64_t new_lsn)
{
    if (!ha->enabled)
        return;

    ha->last_lsn = new_lsn;

    if (ha->state == HA_STATE_LEADER)
    {
        ha->repl.last_repl_activity = time(NULL);
    }
}

int ha_is_leader(const struct HaContext *ha)
{
    return ha->enabled && ha->state == HA_STATE_LEADER;
}

int ha_get_leader_info(const struct HaContext *ha,
                       uint64_t *leader_id,
                       uint64_t *leader_term)
{
    if (!ha->enabled || ha->leader_id == 0)
        return 0;

    *leader_id = ha->leader_id;
    *leader_term = ha->leader_term;
    return 1;
}

int ha_validate_fence(const struct HaContext *ha,
                      uint64_t msg_leader_id,
                      uint64_t msg_leader_term)
{
    if (!ha->enabled)
        return 1;  // Single-node mode: no fencing

    if (msg_leader_id != ha->leader_id || msg_leader_term != ha->leader_term)
    {
        log_warn("ha_fence_rejected", "msg_leader_id=%lu msg_term=%lu "
                 "cur_leader_id=%lu cur_term=%lu",
                 msg_leader_id, msg_leader_term, ha->leader_id, ha->leader_term);
        return 0;
    }
    return 1;
}

const char *ha_state_str(int state)
{
    switch (state)
    {
    case HA_STATE_FOLLOWER:  return "follower";
    case HA_STATE_CANDIDATE: return "candidate";
    case HA_STATE_LEADER:    return "leader";
    default:                 return "unknown";
    }
}

void ha_stepdown(struct HaContext *ha, uint64_t new_leader_id, uint64_t new_term)
{
    if (!ha->enabled || ha->state != HA_STATE_LEADER)
        return;

    ha->state = HA_STATE_FOLLOWER;
    ha->current_term = new_term;
    ha->voted_for = -1;
    ha->leader_id = new_leader_id;
    ha->leader_term = new_term;
    ha_reset_election_timer(ha);

    // Notify peers
    for (int i = 0; i < ha->peer_count; i++)
    {
        if (ha->peers[i].fd >= 0 && ha->peers[i].connected)
        {
            char buf[128];
            int len = ha_encode_stepdown(buf, sizeof(buf),
                                         ha->current_term, new_leader_id, new_term);
            ha_send_auth_message(ha, ha->peers[i].fd, buf, len);
        }
    }

    log_info("ha_stepdown", "new_leader=%lu new_term=%lu", new_leader_id, new_term);
}

void ha_on_wal_appended(struct HaContext *ha, uint64_t last_lsn)
{
    if (!ha->enabled || ha->state != HA_STATE_LEADER)
        return;

    ha->last_lsn = last_lsn;
    ha->last_term = ha->current_term;
    ha->repl.last_repl_activity = time(NULL);
}

void ha_seed_from_wal(struct HaContext *ha, struct Wal *wal)
{
    if (!ha || !wal)
        return;

    ha->wal = wal;
    ha->last_lsn = wal->next_lsn > 0 ? wal->next_lsn - 1 : 0;
    ha->repl.commit_lsn = ha->last_lsn;
    ha->repl.apply_lsn = ha->last_lsn;
}

uint64_t ha_commit_lsn(const struct HaContext *ha)
{
    if (!ha || !ha->enabled)
        return 0;
    return ha->repl.commit_lsn;
}

/* B4: Check if leader has quorum */
int ha_has_quorum(const struct HaContext *ha)
{
    if (!ha || !ha->enabled || ha->state != HA_STATE_LEADER)
        return 0;

    int acked_count = 1;  // self
    time_t now = time(NULL);
    for (int i = 0; i < ha->peer_count; i++)
    {
        struct HaPeer *peer = &ha->peers[i];
        if (peer->connected &&
            peer->match_lsn >= ha->repl.commit_lsn &&
            (now - peer->last_contact) < (ha->replication_timeout_ms / 1000 + 5))
        {
            acked_count++;
        }
    }
    return acked_count >= ha->quorum;
}

/* B5: Check if LSN is committed */
int ha_is_lsn_committed(const struct HaContext *ha, uint64_t lsn)
{
    if (!ha || !ha->enabled)
        return 0;
    return lsn <= ha->repl.commit_lsn;
}

/* Internal: notify commit callback */
void ha_notify_commit(struct HaContext *ha, uint64_t new_commit_lsn)
{
    if (ha->commit_callback)
    {
        ha->commit_callback(ha->commit_callback_arg, new_commit_lsn);
    }
}

/* B5: Set commit callback for pending SUBMIT ACKs */
void ha_set_commit_callback(struct HaContext *ha,
                            void (*callback)(void *arg, uint64_t new_commit_lsn),
                            void *arg)
{
    ha->commit_callback = callback;
    ha->commit_callback_arg = arg;
}