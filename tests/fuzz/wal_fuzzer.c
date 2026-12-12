/*
 * WAL parser/recovery fuzzer.
 *
 * The fuzz input is appended to a valid segment header and the
 * public recovery scanner (wal_foreach_record) is run over it. The
 * goal is to prove that arbitrary bytes at any record boundary are
 * rejected or truncated without crashes, unbounded allocation, or
 * reads past the buffer.
 *
 * Build (libFuzzer):
 *   clang -g -O1 -fsanitize=fuzzer,address,undefined -Isrc \
 *       tests/fuzz/wal_fuzzer.c src/wal.c src/log.c -o wal_fuzzer
 */

#include <stdint.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "wal.h"
#include "log.h"

static void put_u16_le(unsigned char *out, uint16_t value)
{
    out[0] = (unsigned char)(value & 0xff);
    out[1] = (unsigned char)((value >> 8) & 0xff);
}

static void put_u32_le(unsigned char *out, uint32_t value)
{
    out[0] = (unsigned char)(value & 0xff);
    out[1] = (unsigned char)((value >> 8) & 0xff);
    out[2] = (unsigned char)((value >> 16) & 0xff);
    out[3] = (unsigned char)((value >> 24) & 0xff);
}

static void put_u64_le(unsigned char *out, uint64_t value)
{
    for (int i = 0; i < 8; i++)
    {
        out[i] = (unsigned char)((value >> (8 * i)) & 0xff);
    }
}

static void build_segment_header(unsigned char *header)
{
    memcpy(header, "IDRS", 4);
    put_u16_le(header + 4, WAL_FORMAT_VERSION);
    put_u16_le(header + 6, WAL_SEGMENT_HEADER_SIZE);
    put_u64_le(header + 8, 1);
    put_u64_le(header + 16, 0);
    put_u32_le(header + 20, wal_crc32c(0, header, 20));
}

static int record_cb(enum WalRecordType type, uint64_t lsn,
                     const char *payload, void *user)
{
    (void)type;
    (void)lsn;
    (void)payload;
    (void)user;
    return 1;
}

static int line_cb(const char *line, void *user)
{
    (void)line;
    (void)user;
    return 1;
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    log_set_level(LOG_NONE);

    if (data == NULL || size == 0 || size > 64 * 1024)
    {
        return 0;
    }

    char dir[] = "/tmp/idr_fuzz_wal_XXXXXX";
    if (mkdtemp(dir) == NULL)
    {
        return 0;
    }

    char base[512];
    char segment[600];
    char legacy[520];
    snprintf(base, sizeof(base), "%s/wal.log", dir);
    snprintf(segment, sizeof(segment), "%s.seg.%020llu",
             base, 1ULL);
    snprintf(legacy, sizeof(legacy), "%s/legacy.log", dir);

    FILE *f = fopen(segment, "wb");
    if (f != NULL)
    {
        unsigned char header[WAL_SEGMENT_HEADER_SIZE];
        build_segment_header(header);
        fwrite(header, 1, sizeof(header), f);
        fwrite(data, 1, size, f);
        fclose(f);

        /* Segment scanner: exercises record framing, CRC32C, and
         * torn-tail truncation over arbitrary bytes after a valid
         * segment header. */
        (void)wal_foreach_record(base, 0, record_cb, NULL);
    }

    f = fopen(legacy, "wb");
    if (f != NULL)
    {
        fwrite(data, 1, size, f);
        fclose(f);

        /* Legacy line reader: exercises the pre-v2 import path. */
        (void)wal_foreach_line(legacy, line_cb, NULL);
    }

    /* Exercise the record-type prefix parser directly. */
    enum WalRecordType type;
    char *payload = malloc(size + 1);
    if (payload != NULL)
    {
        memcpy(payload, data, size);
        payload[size] = '\0';
        (void)wal_parse_record_type(payload, &type);
        free(payload);
    }

    unlink(segment);
    unlink(legacy);
    rmdir(dir);
    return 0;
}

#ifdef STANDALONE
int main(int argc, char **argv)
{
    if (argc < 2)
    {
        fprintf(stderr, "usage: %s <file>\n", argv[0]);
        return 2;
    }

    FILE *f = fopen(argv[1], "rb");
    if (f == NULL)
    {
        perror("fopen");
        return 1;
    }
    fseek(f, 0, SEEK_END);
    long len = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (len < 0 || len > 64 * 1024)
    {
        fclose(f);
        return 1;
    }

    uint8_t *buf = malloc((size_t)len + 1);
    if (buf == NULL)
    {
        fclose(f);
        return 1;
    }
    size_t got = fread(buf, 1, (size_t)len, f);
    fclose(f);

    LLVMFuzzerTestOneInput(buf, got);
    free(buf);
    return 0;
}
#endif
