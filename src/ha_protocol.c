#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <arpa/inet.h>
#include <time.h>

#include "ha_protocol.h"
#include "wal.h"

static const uint32_t CRC32C_POLY = 0x82F63B78;
static uint32_t crc32c_table[256];
static int crc32c_table_init = 0;

static void crc32c_init_table(void)
{
    if (crc32c_table_init)
        return;
    for (uint32_t i = 0; i < 256; i++)
    {
        uint32_t crc = i;
        for (int j = 0; j < 8; j++)
        {
            if (crc & 1)
                crc = (crc >> 1) ^ CRC32C_POLY;
            else
                crc >>= 1;
        }
        crc32c_table[i] = crc;
    }
    crc32c_table_init = 1;
}

uint32_t ha_crc32c(uint32_t seed, const void *data, size_t length)
{
    crc32c_init_table();
    uint32_t crc = ~seed;
    const unsigned char *p = (const unsigned char *)data;
    for (size_t i = 0; i < length; i++)
    {
        crc = crc32c_table[(crc ^ p[i]) & 0xFF] ^ (crc >> 8);
    }
    return ~crc;
}

static void write_u64(char *buf, uint64_t val)
{
    val = htobe64(val);
    memcpy(buf, &val, 8);
}

static void write_u32(char *buf, uint32_t val)
{
    val = htonl(val);
    memcpy(buf, &val, 4);
}

static uint64_t read_u64(const char *buf)
{
    uint64_t val;
    memcpy(&val, buf, 8);
    return be64toh(val);
}

static uint32_t read_u32(const char *buf)
{
    uint32_t val;
    memcpy(&val, buf, 4);
    return ntohl(val);
}

static int write_header(char *buf, size_t buf_size,
                        uint8_t type, uint64_t term, uint64_t lsn,
                        uint32_t node_id)
{
    if (buf_size < HA_MSG_HEADER_SIZE)
        return 0;

    buf[0] = HA_PROTO_VERSION;
    buf[1] = type;
    buf[2] = 0;
    buf[3] = 0;
    write_u32(buf + 4, node_id);
    write_u64(buf + 8, term);
    write_u64(buf + 16, lsn);
    return HA_MSG_HEADER_SIZE;
}

static int read_header(const char *buf, size_t len,
                       uint8_t *type, uint64_t *term, uint64_t *lsn,
                       uint64_t *node_id)
{
    if (len < HA_MSG_HEADER_SIZE)
        return 0;

    if (buf[0] != HA_PROTO_VERSION)
        return 0;

    *type = buf[1];
    *node_id = read_u32(buf + 4);
    *term = read_u64(buf + 8);
    *lsn = read_u64(buf + 16);
    return 1;
}

int ha_encode_ping(char *buf, size_t buf_size,
                   uint64_t term, uint64_t lsn, uint64_t leader_id)
{
    if (buf_size < HA_MSG_HEADER_SIZE + 16)
        return 0;

    int off = write_header(buf, buf_size, HA_MSG_PING, term, lsn, 0);
    write_u64(buf + off, leader_id);
    off += 8;
    uint64_t now = (uint64_t)time(NULL) * 1000;
    write_u64(buf + off, now);
    return off + 8;
}

int ha_decode_ping(const char *buf, size_t len,
                   uint64_t *term, uint64_t *lsn, uint64_t *leader_id,
                   uint64_t *sender_id, uint64_t *timestamp_ms)
{
    uint8_t type;
    if (!read_header(buf, len, &type, term, lsn, sender_id))
        return 0;
    if (type != HA_MSG_PING)
        return 0;
    if (len < HA_MSG_HEADER_SIZE + 16)
        return 0;
    *leader_id = read_u64(buf + HA_MSG_HEADER_SIZE);
    *timestamp_ms = read_u64(buf + HA_MSG_HEADER_SIZE + 8);
    return 1;
}

int ha_encode_pong(char *buf, size_t buf_size,
                   uint64_t term, uint64_t lsn, uint64_t applied_lsn)
{
    if (buf_size < HA_MSG_HEADER_SIZE + 16)
        return 0;

    int off = write_header(buf, buf_size, HA_MSG_PONG, term, lsn, 0);
    write_u64(buf + off, applied_lsn);
    off += 8;
    uint64_t now = (uint64_t)time(NULL) * 1000;
    write_u64(buf + off, now);
    return off + 8;
}

int ha_decode_pong(const char *buf, size_t len,
                   uint64_t *term, uint64_t *lsn, uint64_t *applied_lsn,
                   uint64_t *sender_id, uint64_t *timestamp_ms)
{
    uint8_t type;
    if (!read_header(buf, len, &type, term, lsn, sender_id))
        return 0;
    if (type != HA_MSG_PONG)
        return 0;
    if (len < HA_MSG_HEADER_SIZE + 16)
        return 0;
    *applied_lsn = read_u64(buf + HA_MSG_HEADER_SIZE);
    *timestamp_ms = read_u64(buf + HA_MSG_HEADER_SIZE + 8);
    return 1;
}

int ha_encode_vote_req(char *buf, size_t buf_size,
                       uint64_t term, uint64_t candidate_id,
                       uint64_t last_lsn, uint64_t last_term)
{
    if (buf_size < HA_MSG_HEADER_SIZE + 24)
        return 0;

    int off = write_header(buf, buf_size, HA_MSG_VOTE_REQ, term, 0, 0);
    write_u64(buf + off, candidate_id);
    off += 8;
    write_u64(buf + off, last_lsn);
    off += 8;
    write_u64(buf + off, last_term);
    return off + 8;
}

int ha_decode_vote_req(const char *buf, size_t len,
                       uint64_t *term, uint64_t *candidate_id,
                       uint64_t *last_lsn, uint64_t *last_term,
                       uint64_t *sender_id)
{
    uint8_t type;
    uint64_t dummy_lsn;
    if (!read_header(buf, len, &type, term, &dummy_lsn, sender_id))
        return 0;
    if (type != HA_MSG_VOTE_REQ)
        return 0;
    if (len < HA_MSG_HEADER_SIZE + 24)
        return 0;
    *candidate_id = read_u64(buf + HA_MSG_HEADER_SIZE);
    *last_lsn = read_u64(buf + HA_MSG_HEADER_SIZE + 8);
    *last_term = read_u64(buf + HA_MSG_HEADER_SIZE + 16);
    return 1;
}

int ha_encode_vote_resp(char *buf, size_t buf_size,
                        uint64_t term, int granted, uint64_t voter_id)
{
    if (buf_size < HA_MSG_HEADER_SIZE + 16)
        return 0;

    int off = write_header(buf, buf_size, HA_MSG_VOTE_RESP, term, 0, 0);
    buf[off] = granted ? 1 : 0;
    memset(buf + off + 1, 0, 7);
    off += 8;
    write_u64(buf + off, voter_id);
    return off + 8;
}

int ha_decode_vote_resp(const char *buf, size_t len,
                        uint64_t *term, int *granted, uint64_t *voter_id,
                        uint64_t *sender_id)
{
    uint8_t type;
    uint64_t dummy_lsn;
    if (!read_header(buf, len, &type, term, &dummy_lsn, sender_id))
        return 0;
    if (type != HA_MSG_VOTE_RESP)
        return 0;
    if (len < HA_MSG_HEADER_SIZE + 16)
        return 0;
    *granted = buf[HA_MSG_HEADER_SIZE] ? 1 : 0;
    *voter_id = read_u64(buf + HA_MSG_HEADER_SIZE + 8);
    return 1;
}

int ha_encode_repl(char *buf, size_t buf_size,
                   uint64_t term, uint64_t lsn,
                   const struct HaReplEntry *entries, int count,
                   uint64_t commit_lsn)
{
    size_t needed = HA_MSG_HEADER_SIZE + 16;
    for (int i = 0; i < count; i++)
    {
        needed += 24 + entries[i].payload_len;
    }
    if (buf_size < needed)
        return 0;

    int off = write_header(buf, buf_size, HA_MSG_REPL, term, lsn, 0);
    write_u32(buf + off, count);
    write_u32(buf + off + 4, 0);
    off += 8;
    write_u64(buf + off, commit_lsn);
    off += 8;

    for (int i = 0; i < count; i++)
    {
        write_u64(buf + off, entries[i].lsn);
        off += 8;
        write_u32(buf + off, entries[i].type);
        off += 4;
        write_u32(buf + off, entries[i].payload_len);
        off += 4;
        write_u32(buf + off, entries[i].crc32c);
        off += 4;
        memcpy(buf + off, entries[i].payload, entries[i].payload_len);
        off += entries[i].payload_len;
    }
    return off;
}

int ha_decode_repl(const char *buf, size_t len,
                   uint64_t *term, uint64_t *lsn,
                   struct HaReplEntry **entries, int *count,
                   uint64_t *commit_lsn,
                   uint64_t *sender_id)
{
    uint8_t type;
    if (!read_header(buf, len, &type, term, lsn, sender_id))
        return 0;
    if (type != HA_MSG_REPL)
        return 0;
    if (len < HA_MSG_HEADER_SIZE + 16)
        return 0;

    int entry_count = read_u32(buf + HA_MSG_HEADER_SIZE);
    if (entry_count < 0 || entry_count > 500)
        return 0;

    *commit_lsn = read_u64(buf + HA_MSG_HEADER_SIZE + 8);

    // Allocate entries plus payload storage. Payloads sit after the array.
    size_t array_bytes = entry_count * sizeof(struct HaReplEntry);
    struct HaReplEntry *e = malloc(array_bytes + (size_t)len);
    if (!e)
        return 0;

    char *payload_buf = (char *)e + array_bytes;
    size_t payload_off = 0;
    size_t off = HA_MSG_HEADER_SIZE + 16;

    for (int i = 0; i < entry_count; i++)
    {
        if (off + 24 > len)
        {
            free(e);
            return 0;
        }
        e[i].lsn = read_u64(buf + off);
        off += 8;
        e[i].type = read_u32(buf + off);
        off += 4;
        e[i].payload_len = read_u32(buf + off);
        off += 4;
        e[i].crc32c = read_u32(buf + off);
        off += 4;

        // Note: entry_count is a uint32 read; reject negative (huge) counts.
        if ((long)entry_count < 0 || e[i].payload_len > 8192 ||
            off + e[i].payload_len > len)
        {
            free(e);
            return 0;
        }
        e[i].payload = payload_buf + payload_off;
        memcpy((void *)e[i].payload, buf + off, e[i].payload_len);
        ((char *)e[i].payload)[e[i].payload_len] = '\0';
        payload_off += e[i].payload_len + 1;
        off += e[i].payload_len;
    }

    *entries = e;
    *count = entry_count;
    return 1;
}

void ha_free_repl_entries(struct HaReplEntry *entries)
{
    free(entries);
}

int ha_encode_repl_ack(char *buf, size_t buf_size,
                       uint64_t term, uint64_t lsn,
                       uint64_t acked_lsn, uint64_t applied_lsn)
{
    if (buf_size < HA_MSG_HEADER_SIZE + 24)
        return 0;

    int off = write_header(buf, buf_size, HA_MSG_REPL_ACK, term, lsn, 0);
    write_u64(buf + off, acked_lsn);
    off += 8;
    write_u64(buf + off, applied_lsn);
    off += 8;
    return off;
}

int ha_decode_repl_ack(const char *buf, size_t len,
                       uint64_t *term, uint64_t *lsn,
                       uint64_t *acked_lsn, uint64_t *applied_lsn,
                       uint64_t *sender_id)
{
    uint8_t type;
    if (!read_header(buf, len, &type, term, lsn, sender_id))
        return 0;
    if (type != HA_MSG_REPL_ACK)
        return 0;
    if (len < HA_MSG_HEADER_SIZE + 16)
        return 0;
    *acked_lsn = read_u64(buf + HA_MSG_HEADER_SIZE);
    *applied_lsn = read_u64(buf + HA_MSG_HEADER_SIZE + 8);
    return 1;
}

int ha_encode_stepdown(char *buf, size_t buf_size,
                       uint64_t term, uint64_t new_leader_id,
                       uint64_t new_term)
{
    if (buf_size < HA_MSG_HEADER_SIZE + 16)
        return 0;

    int off = write_header(buf, buf_size, HA_MSG_STEPDOWN, term, 0, 0);
    write_u64(buf + off, new_leader_id);
    off += 8;
    write_u64(buf + off, new_term);
    return off + 8;
}

int ha_decode_stepdown(const char *buf, size_t len,
                       uint64_t *term, uint64_t *new_leader_id,
                       uint64_t *new_term, uint64_t *sender_id)
{
    uint8_t type;
    uint64_t dummy_lsn;
    if (!read_header(buf, len, &type, term, &dummy_lsn, sender_id))
        return 0;
    if (type != HA_MSG_STEPDOWN)
        return 0;
    if (len < HA_MSG_HEADER_SIZE + 16)
        return 0;
    *new_leader_id = read_u64(buf + HA_MSG_HEADER_SIZE);
    *new_term = read_u64(buf + HA_MSG_HEADER_SIZE + 8);
    return 1;
}

int ha_encode_status(char *buf, size_t buf_size,
                     uint64_t term, uint64_t lsn,
                     uint64_t leader_id, uint64_t leader_term,
                     int is_leader)
{
    if (buf_size < HA_MSG_HEADER_SIZE + 24)
        return 0;

    int off = write_header(buf, buf_size, HA_MSG_STATUS, term, lsn, 0);
    write_u64(buf + off, leader_id);
    off += 8;
    write_u64(buf + off, leader_term);
    off += 8;
    buf[off] = is_leader ? 1 : 0;
    memset(buf + off + 1, 0, 7);
    return off + 8;
}

int ha_decode_status(const char *buf, size_t len,
                     uint64_t *term, uint64_t *lsn,
                     uint64_t *leader_id, uint64_t *leader_term,
                     int *is_leader, uint64_t *sender_id)
{
    uint8_t type;
    if (!read_header(buf, len, &type, term, lsn, sender_id))
        return 0;
    if (type != HA_MSG_STATUS)
        return 0;
    if (len < HA_MSG_HEADER_SIZE + 24)
        return 0;
    *leader_id = read_u64(buf + HA_MSG_HEADER_SIZE);
    *leader_term = read_u64(buf + HA_MSG_HEADER_SIZE + 8);
    *is_leader = buf[HA_MSG_HEADER_SIZE + 16] ? 1 : 0;
    return 1;
}

int ha_read_header(const char *buf, size_t len,
                   uint8_t *type, uint64_t *term, uint64_t *lsn,
                   uint32_t *node_id)
{
    uint64_t node = 0;

    if (!read_header(buf, len, type, term, lsn, &node))
        return 0;

    *node_id = (uint32_t)node;
    return 1;
}