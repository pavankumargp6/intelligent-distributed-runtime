/*
 * WAL (Write-Ahead Log) Fuzzer
 * 
 * Targets WAL parsing and recovery functions.
 * Build with: gcc -fsanitize=fuzzer -I../src -o wal_fuzzer wal_fuzzer.c \
 *                            ../src/wal.c ../src/sha256.c ../src/hmac.c \
 *                            ../src/auth.c ../src/auth_config.c
 */

#include <stdint.h>
#include <stddef.h>
#include <string.h>
#include <stdlib.h>
#include <stdio.h>

#include "wal.h"

/* Fuzzer entry point */
int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    if (data == NULL || size == 0)
    {
        return 0;
    }

    /* Create a temporary WAL file with the fuzz data */
    FILE *f = fopen("/tmp/idr_fuzz_wal.log", "wb");
    if (f != NULL)
    {
        fwrite(data, 1, size, f);
        fclose(f);

        /* Try to parse the WAL */
        struct WAL wal;
        wal.fd = -1;
        
        /* wal_parse_segment should handle malformed input gracefully */
        wal_parse_segment(&wal, "/tmp/idr_fuzz_wal.log");

        /* Try recovery with the fuzz data */
        struct InFlightTable in_flight;
        coordinator_tasks_init(&in_flight, 100, 100, 100, 0);
        
        struct Runtime runtime;
        memset(&runtime, 0, sizeof(runtime));
        runtime.wal.fd = -1;
        
        recovery_start(&runtime, &in_flight, "/tmp/idr_fuzz_wal.log");
        
        coordinator_tasks_destroy(&in_flight);
        wal_close(&wal);
    }

    return 0;
}

#ifdef STANDALONE
#include <stdio.h>
int main(int argc, char **argv)
{
    if (argc < 2)
    {
        fprintf(stderr, "Usage: %s <input-file>\n", argv[0]);
        return 1;
    }

    FILE *f = fopen(argv[1], "rb");
    if (!f) return 1;

    fseek(f, 0, SEEK_END);
    long size = ftell(f);
    fseek(f, 0, SEEK_SET);

    uint8_t *data = malloc(size);
    if (!data) { fclose(f); return 1; }

    fread(data, 1, size, f);
    fclose(f);

    LLVMFuzzerTestOneInput(data, size);
    free(data);
    return 0;
}
#endif