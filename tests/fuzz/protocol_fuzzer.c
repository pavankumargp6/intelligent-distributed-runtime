/*
 * Network framing fuzzer.
 *
 * The fuzz input is written into one end of a socketpair and then
 * fed to receive_message(), which must never read past the buffer,
 * block indefinitely, or accept an oversized frame. The same input
 * is also passed through send_message() and read back, covering the
 * framing encoder with arbitrary payloads.
 *
 * Build (libFuzzer):
 *   clang -g -O1 -fsanitize=fuzzer,address,undefined -Isrc \
 *       tests/fuzz/protocol_fuzzer.c src/network_protocol.c \
 *       src/log.c -o protocol_fuzzer
 */

#include <stdint.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#include "network_protocol.h"
#include "log.h"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    log_set_level(LOG_NONE);

    if (data == NULL || size == 0 || size > 8192)
    {
        return 0;
    }

    int sv[2];
    if (socketpair(AF_UNIX, SOCK_STREAM, 0, sv) != 0)
    {
        return 0;
    }

    /* Decoder: raw bytes in, framed message out. */
    if (send_all(sv[0], data, size) != 1)
    {
        close(sv[0]);
        close(sv[1]);
        return 0;
    }
    shutdown(sv[0], SHUT_WR);

    char buffer[NETWORK_MAX_MESSAGE_SIZE + 8];
    (void)receive_message(sv[1], buffer, sizeof(buffer));

    /* Encoder: arbitrary text payload through the framing writer. */
    char *message = malloc(size + 1);
    if (message != NULL)
    {
        memcpy(message, data, size);
        message[size] = '\0';

        if (send_message(sv[1], message) == 1)
        {
            char echoed[NETWORK_MAX_MESSAGE_SIZE + 8];
            (void)receive_message(sv[0], echoed, sizeof(echoed));
        }
        free(message);
    }

    close(sv[0]);
    close(sv[1]);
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
    if (len < 0 || len > 8192)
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
