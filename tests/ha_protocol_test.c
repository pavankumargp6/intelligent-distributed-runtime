/*
 * Unit tests for the HA peer protocol codec.
 *
 * Verifies encode/decode round-trips for every message type,
 * CRC32C correctness against a known vector, and rejection of
 * malformed input.
 */

#include <stdio.h>
#include <string.h>
#include <stdint.h>

#include "ha_protocol.h"

static int g_passed = 0;
static int g_failed = 0;

#define CHECK(cond, msg)                                        \
    do {                                                        \
        if (cond) {                                             \
            printf("PASS: %s\n", msg);                          \
            g_passed++;                                         \
        } else {                                                \
            printf("FAIL: %s\n", msg);                          \
            g_failed++;                                         \
        }                                                       \
    } while (0)

static void test_crc32c(void)
{
    /* Standard CRC32C check value for "123456789". */
    uint32_t crc = ha_crc32c(0, "123456789", 9);
    CHECK(crc == 0xE3069283u, "crc32c known vector");

    /* Empty input with a zero seed is zero. */
    CHECK(ha_crc32c(0, "", 0) == 0, "crc32c empty input");

    /* Chaining: crc(seed=crc(first), second) equals crc(all). */
    uint32_t a = ha_crc32c(0, "1234", 4);
    uint32_t b = ha_crc32c(a, "56789", 5);
    CHECK(b == 0xE3069283u, "crc32c chained seed equals full input");
}

static void test_ping(void)
{
    char buf[128];
    int len = ha_encode_ping(buf, sizeof(buf), 7, 42, 3);
    CHECK(len > 0, "encode ping");

    uint64_t term = 0, lsn = 0, leader = 0, sender = 0, ts = 0;
    CHECK(ha_decode_ping(buf, (size_t)len, &term, &lsn, &leader,
                         &sender, &ts) == 1,
          "decode ping");
    CHECK(term == 7, "ping term round-trip");
    CHECK(lsn == 42, "ping lsn round-trip");
    CHECK(leader == 3, "ping leader round-trip");
    CHECK(ts > 0, "ping timestamp present");

    /* Truncated buffer must be rejected. */
    CHECK(ha_decode_ping(buf, HA_MSG_HEADER_SIZE - 1, &term, &lsn,
                         &leader, &sender, &ts) == 0,
          "ping rejects truncated header");

    /* Bad version byte must be rejected. */
    buf[0] = 99;
    CHECK(ha_decode_ping(buf, (size_t)len, &term, &lsn, &leader,
                         &sender, &ts) == 0,
          "ping rejects bad version");
}

static void test_pong(void)
{
    char buf[128];
    int len = ha_encode_pong(buf, sizeof(buf), 9, 100, 90);
    CHECK(len > 0, "encode pong");

    uint64_t term = 0, lsn = 0, applied = 0, sender = 0, ts = 0;
    CHECK(ha_decode_pong(buf, (size_t)len, &term, &lsn, &applied,
                         &sender, &ts) == 1,
          "decode pong");
    CHECK(term == 9 && lsn == 100 && applied == 90,
          "pong fields round-trip");
}

static void test_vote(void)
{
    char buf[128];
    int len = ha_encode_vote_req(buf, sizeof(buf), 11, 2, 55, 10);
    CHECK(len > 0, "encode vote_req");

    uint64_t term = 0, cand = 0, last_lsn = 0, last_term = 0, sender = 0;
    CHECK(ha_decode_vote_req(buf, (size_t)len, &term, &cand,
                             &last_lsn, &last_term, &sender) == 1,
          "decode vote_req");
    CHECK(term == 11 && cand == 2 && last_lsn == 55 && last_term == 10,
          "vote_req fields round-trip");

    char resp[128];
    len = ha_encode_vote_resp(resp, sizeof(resp), 11, 1, 5);
    CHECK(len > 0, "encode vote_resp granted");

    uint64_t rterm = 0, voter = 0;
    int granted = -1;
    CHECK(ha_decode_vote_resp(resp, (size_t)len, &rterm, &granted,
                              &voter, &sender) == 1,
          "decode vote_resp");
    CHECK(rterm == 11 && granted == 1 && voter == 5,
          "vote_resp granted round-trip");

    len = ha_encode_vote_resp(resp, sizeof(resp), 12, 0, 6);
    CHECK(ha_decode_vote_resp(resp, (size_t)len, &rterm, &granted,
                              &voter, &sender) == 1 &&
          rterm == 12 && granted == 0 && voter == 6,
          "vote_resp denied round-trip");
}

static void test_repl(void)
{
    struct HaReplEntry entries[3];
    const char *payloads[3] = {
        "SUBMIT|1|echo|1|hi",
        "DISPATCH|1|2|1",
        "RESULT|1|2|0|0"
    };

    memset(entries, 0, sizeof(entries));
    for (int i = 0; i < 3; i++)
    {
        entries[i].lsn = (uint64_t)(i + 1);
        entries[i].type = (uint32_t)(i + 1);
        entries[i].payload = payloads[i];
        entries[i].payload_len = (uint32_t)strlen(payloads[i]);
        entries[i].crc32c = ha_crc32c(0, payloads[i], entries[i].payload_len);
    }

    char buf[1024];
    int len = ha_encode_repl(buf, sizeof(buf), 5, 3, entries, 3, 10);  /* commit_lsn=10 */
    CHECK(len > 0, "encode repl");

    uint64_t term = 0, lsn = 0, sender = 0, commit_lsn = 0;
    struct HaReplEntry *decoded = NULL;
    int count = 0;

    CHECK(ha_decode_repl(buf, (size_t)len, &term, &lsn,
                         &decoded, &count, &commit_lsn, &sender) == 1,
          "decode repl");
    CHECK(term == 5 && lsn == 3, "repl header round-trip");
    CHECK(commit_lsn == 10, "repl commit_lsn round-trip");
    CHECK(count == 3, "repl entry count");

    int match = (decoded != NULL && count == 3);
    if (match)
    {
        for (int i = 0; i < 3; i++)
        {
            if (decoded[i].lsn != entries[i].lsn ||
                decoded[i].type != entries[i].type ||
                decoded[i].payload_len != entries[i].payload_len ||
                decoded[i].crc32c != entries[i].crc32c ||
                strcmp(decoded[i].payload, payloads[i]) != 0)
            {
                match = 0;
                break;
            }
        }
    }
    CHECK(match, "repl entries round-trip");
    ha_free_repl_entries(decoded);

    /* A buffer truncated mid-payload must be rejected. */
    CHECK(ha_decode_repl(buf, (size_t)len - 5, &term, &lsn,
                         &decoded, &count, &commit_lsn, &sender) == 0,
          "repl rejects truncated payload");
}

static void test_repl_ack(void)
{
    char buf[128];
    int len = ha_encode_repl_ack(buf, sizeof(buf), 3, 77, 70, 65);
    CHECK(len > 0, "encode repl_ack");

    uint64_t term = 0, lsn = 0, acked = 0, applied = 0, sender = 0;
    CHECK(ha_decode_repl_ack(buf, (size_t)len, &term, &lsn, &acked,
                             &applied, &sender) == 1,
          "decode repl_ack");
    CHECK(term == 3 && lsn == 77 && acked == 70 && applied == 65,
          "repl_ack fields round-trip");
}

static void test_stepdown(void)
{
    char buf[128];
    int len = ha_encode_stepdown(buf, sizeof(buf), 4, 2, 5);
    CHECK(len > 0, "encode stepdown");

    uint64_t term = 0, leader = 0, new_term = 0, sender = 0;
    CHECK(ha_decode_stepdown(buf, (size_t)len, &term, &leader,
                             &new_term, &sender) == 1,
          "decode stepdown");
    CHECK(term == 4 && leader == 2 && new_term == 5,
          "stepdown fields round-trip");
}

static void test_status(void)
{
    char buf[128];
    int len = ha_encode_status(buf, sizeof(buf), 6, 12, 2, 6, 1);
    CHECK(len > 0, "encode status");

    uint64_t term = 0, lsn = 0, leader = 0, leader_term = 0, sender = 0;
    int is_leader = -1;
    CHECK(ha_decode_status(buf, (size_t)len, &term, &lsn, &leader,
                           &leader_term, &is_leader, &sender) == 1,
          "decode status");
    CHECK(term == 6 && lsn == 12 && leader == 2 &&
          leader_term == 6 && is_leader == 1,
          "status fields round-trip");
}

static void test_header_and_capacity(void)
{
    char small[8];
    CHECK(ha_encode_ping(small, sizeof(small), 1, 2, 3) == 0,
          "encode rejects undersized buffer");

    char buf[128];
    int len = ha_encode_ping(buf, sizeof(buf), 1, 2, 3);

    uint8_t type = 0;
    uint64_t term = 0, lsn = 0;
    uint32_t node = 0;

    CHECK(ha_read_header(buf, (size_t)len, &type, &term, &lsn, &node) == 1,
          "read_header accepts valid message");
    CHECK(type == HA_MSG_PING && term == 1 && lsn == 2,
          "read_header exposes type and term");

    char bad[HA_MSG_HEADER_SIZE] = {0};
    bad[0] = HA_PROTO_VERSION + 1;
    CHECK(ha_read_header(bad, sizeof(bad), &type, &term, &lsn, &node) == 0,
          "read_header rejects bad version");

    CHECK(ha_read_header(buf, 3, &type, &term, &lsn, &node) == 0,
          "read_header rejects short buffer");
}

int main(void)
{
    printf("===== HA protocol unit test =====\n");

    test_crc32c();
    test_ping();
    test_pong();
    test_vote();
    test_repl();
    test_repl_ack();
    test_stepdown();
    test_header_and_capacity();

    printf("\n%d passed, %d failed\n", g_passed, g_failed);
    return g_failed == 0 ? 0 : 1;
}
