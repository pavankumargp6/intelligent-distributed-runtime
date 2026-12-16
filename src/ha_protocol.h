#ifndef HA_PROTOCOL_H
#define HA_PROTOCOL_H

#include <stddef.h>
#include <stdint.h>
#include <time.h>

/*
 * HA Peer Protocol.
 *
 * Messages exchanged between HA nodes on the peer channel (IDR_HA_PEER_PORT).
 * All messages are length-prefixed using the standard network framing.
 *
 * Message types:
 *   HA_PING        Leader -> Follower: heartbeat with term and last LSN
 *   HA_PONG        Follower -> Leader: acknowledgment with last applied LSN
 *   HA_VOTE_REQ    Candidate -> All: request for vote in election
 *   HA_VOTE_RESP   Voter -> Candidate: vote granted/denied
 *   HA_REPL        Leader -> Follower: replicate WAL records
 *   HA_REPL_ACK    Follower -> Leader: replication acknowledged
 *   HA_STEPDOWN    Leader -> Follower: leader stepping down (new leader elected)
 *   HA_STATUS      Any -> Client/Worker: current leader info for redirect
 */

#define HA_PROTO_VERSION 1

enum HaMsgType
{
    HA_MSG_PING        = 1,
    HA_MSG_PONG        = 2,
    HA_MSG_VOTE_REQ    = 3,
    HA_MSG_VOTE_RESP   = 4,
    HA_MSG_REPL        = 5,
    HA_MSG_REPL_ACK    = 6,
    HA_MSG_STEPDOWN    = 7,
    HA_MSG_STATUS      = 8,
};

#define HA_MSG_TYPE_MAX 8

struct HaMsgHeader
{
    uint8_t version;
    uint8_t type;
    uint16_t reserved;
    uint32_t node_id;
    uint64_t term;
    uint64_t lsn;
};

#define HA_MSG_HEADER_SIZE 24

struct HaPing
{
    struct HaMsgHeader hdr;
    uint64_t leader_id;
    uint64_t timestamp_ms;
};

struct HaPong
{
    struct HaMsgHeader hdr;
    uint64_t applied_lsn;
    uint64_t timestamp_ms;
};

struct HaVoteReq
{
    struct HaMsgHeader hdr;
    uint64_t candidate_id;
    uint64_t last_lsn;
    uint64_t last_term;
};

struct HaVoteResp
{
    struct HaMsgHeader hdr;
    uint8_t granted;
    uint8_t reserved[7];
    uint64_t voter_id;
};

struct HaReplEntry
{
    uint64_t lsn;
    uint32_t type;
    uint32_t payload_len;
    uint32_t crc32c;
    const char *payload;   /* not owned; points to caller or decode buffer */
};

struct HaRepl
{
    struct HaMsgHeader hdr;
    uint32_t entry_count;
    uint32_t reserved;
    uint64_t commit_lsn;  /* B3: leader's commit_lsn for follower apply */
    struct HaReplEntry entries[];
};

struct HaReplAck
{
    struct HaMsgHeader hdr;
    uint64_t acked_lsn;
    uint64_t applied_lsn;
};

struct HaStepdown
{
    struct HaMsgHeader hdr;
    uint64_t new_leader_id;
    uint64_t new_term;
};

struct HaStatus
{
    struct HaMsgHeader hdr;
    uint64_t leader_id;
    uint64_t leader_term;
    uint8_t is_leader;
    uint8_t reserved[7];
};

/*
 * Encode/decode helpers.
 */
int ha_encode_ping(char *buf, size_t buf_size,
                   uint64_t term, uint64_t lsn, uint64_t leader_id);

int ha_decode_ping(const char *buf, size_t len,
                   uint64_t *term, uint64_t *lsn, uint64_t *leader_id,
                   uint64_t *sender_id, uint64_t *timestamp_ms);

int ha_encode_pong(char *buf, size_t buf_size,
                   uint64_t term, uint64_t lsn, uint64_t applied_lsn);

int ha_decode_pong(const char *buf, size_t len,
                   uint64_t *term, uint64_t *lsn, uint64_t *applied_lsn,
                   uint64_t *sender_id, uint64_t *timestamp_ms);

int ha_encode_vote_req(char *buf, size_t buf_size,
                       uint64_t term, uint64_t candidate_id,
                       uint64_t last_lsn, uint64_t last_term);

int ha_decode_vote_req(const char *buf, size_t len,
                       uint64_t *term, uint64_t *candidate_id,
                       uint64_t *last_lsn, uint64_t *last_term,
                       uint64_t *sender_id);

int ha_encode_vote_resp(char *buf, size_t buf_size,
                        uint64_t term, int granted, uint64_t voter_id);

int ha_decode_vote_resp(const char *buf, size_t len,
                        uint64_t *term, int *granted, uint64_t *voter_id,
                        uint64_t *sender_id);

int ha_encode_repl(char *buf, size_t buf_size,
                   uint64_t term, uint64_t lsn,
                   const struct HaReplEntry *entries, int count,
                   uint64_t commit_lsn);

int ha_decode_repl(const char *buf, size_t len,
                   uint64_t *term, uint64_t *lsn,
                   struct HaReplEntry **entries, int *count,
                   uint64_t *commit_lsn,
                   uint64_t *sender_id);

int ha_encode_repl_ack(char *buf, size_t buf_size,
                       uint64_t term, uint64_t lsn,
                       uint64_t acked_lsn, uint64_t applied_lsn);

int ha_decode_repl_ack(const char *buf, size_t len,
                       uint64_t *term, uint64_t *lsn,
                       uint64_t *acked_lsn, uint64_t *applied_lsn,
                       uint64_t *sender_id);

int ha_encode_stepdown(char *buf, size_t buf_size,
                       uint64_t term, uint64_t new_leader_id,
                       uint64_t new_term);

int ha_decode_stepdown(const char *buf, size_t len,
                       uint64_t *term, uint64_t *new_leader_id,
                       uint64_t *new_term, uint64_t *sender_id);

int ha_encode_status(char *buf, size_t buf_size,
                     uint64_t term, uint64_t lsn,
                     uint64_t leader_id, uint64_t leader_term,
                     int is_leader);

int ha_decode_status(const char *buf, size_t len,
                     uint64_t *term, uint64_t *lsn,
                     uint64_t *leader_id, uint64_t *leader_term,
                     int *is_leader, uint64_t *sender_id);

/*
 * CRC32C for replication entries.
 */
uint32_t ha_crc32c(uint32_t seed, const void *data, size_t length);

/*
 * Parse and validate the message header of any HA peer message.
 * Returns 1 on success, 0 on a short or malformed message.
 */
int ha_read_header(const char *buf, size_t len,
                   uint8_t *type, uint64_t *term, uint64_t *lsn,
                   uint32_t *node_id);

/*
 * Free entries returned by ha_decode_repl.
 */
void ha_free_repl_entries(struct HaReplEntry *entries);

#endif