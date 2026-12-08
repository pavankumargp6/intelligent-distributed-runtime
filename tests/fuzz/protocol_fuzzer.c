/*
 * Network Protocol Fuzzer
 * 
 * Targets the network protocol framing and parsing functions.
 * Build with: gcc -fsanitize=fuzzer -I../src -o protocol_fuzzer protocol_fuzzer.c \
 *                            ../src/network_protocol.c ../src/runtime_endpoint.c
 */

#include <stdint.h>
#include <stddef.h>
#include <string.h>
#include <stdlib.h>
#include <stdio.h>

#include "network_protocol.h"

/* Fuzzer entry point */
int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    if (data == NULL || size == 0)
    {
        return 0;
    }

    /* Test frame parsing with fuzz data */
    char buffer[NETWORK_MAX_MESSAGE_SIZE + 4];
    size_t copy_size = size < sizeof(buffer) ? size : sizeof(buffer);
    memcpy(buffer, data, copy_size);

    /* Try to parse as a network frame */
    uint32_t network_length = 0;
    if (copy_size >= 4)
    {
        memcpy(&network_length, buffer, 4);
        uint32_t payload_length = ntohl(network_length);
        
        /* Check bounds - should not exceed max message size */
        if (payload_length <= NETWORK_MAX_MESSAGE_SIZE)
        {
            /* Try to parse the payload */
            parse_network_message(buffer, copy_size);
        }
    }

    /* Test framing functions with fuzz data */
    char frame_buf[NETWORK_MAX_MESSAGE_SIZE + 4];
    if (copy_size > 4)
    {
        frame_message(buffer + 4, copy_size - 4, frame_buf, sizeof(frame_buf));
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