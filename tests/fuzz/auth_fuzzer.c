/*
 * Auth Protocol Fuzzer
 * 
 * Targets the auth module's verification and signing functions.
 * Build with: gcc -fsanitize=fuzzer-no-link -I../src -o auth_fuzzer auth_fuzzer.c \
 *                            ../src/auth.c ../src/hmac.c ../src/sha256.c
 * 
 * Or use libFuzzer:
 *   gcc -fsanitize=fuzzer,address -I../src -o auth_fuzzer auth_fuzzer.c \
 *       ../src/auth.c ../src/hmac.c ../src/sha256.c
 */

#include <stdint.h>
#include <stddef.h>
#include <string.h>
#include <stdlib.h>
#include <time.h>

#include "auth.h"
#include "hmac.h"

/* Minimum secret for testing */
static const char *test_secret = "0123456789abcdef0123456789abcdef";

/*
 * Fuzzer entry point for libFuzzer.
 * The data input is treated as a potential signed message.
 */
int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    if (data == NULL || size == 0)
    {
        return 0;
    }

    /* Initialize auth module */
    auth_replay_cache_reset();

    /* Create a signed message from the input */
    char signed_buf[AUTH_MAX_SIGNED_SIZE];
    
    /* Create a simple test message */
    const char *test_message = "TEST";
    char unsigned_buf[AUTH_MAX_SIGNED_SIZE];
    
    /* Sign the test message */
    AuthResult sign_result = auth_sign(test_secret,
                                       AUTH_DIR_CLIENT_TO_COORD,
                                       AUTH_ROLE_CLIENT,
                                       test_message,
                                       signed_buf,
                                       sizeof(signed_buf));

    /* Try to verify various inputs */
    if (sign_result == AUTH_OK)
    {
        /* Verify our own signature */
        AuthResult verify_result = auth_verify(test_secret,
                                               AUTH_DIR_CLIENT_TO_COORD,
                                               AUTH_ROLE_CLIENT,
                                               signed_buf,
                                               unsigned_buf,
                                               sizeof(unsigned_buf));
        (void)verify_result;  /* Suppress unused warning */
    }

    /* Try to verify the fuzz input as a signed message */
    char *fuzz_input = malloc(size + 1);
    if (fuzz_input != NULL)
    {
        memcpy(fuzz_input, data, size);
        fuzz_input[size] = '\0';

        auth_verify(test_secret,
                    AUTH_DIR_CLIENT_TO_COORD,
                    AUTH_ROLE_CLIENT,
                    fuzz_input,
                    unsigned_buf,
                    sizeof(unsigned_buf));

        free(fuzz_input);
    }

    /* Verify with NULL inputs (should fail gracefully) */
    auth_verify(NULL, AUTH_DIR_CLIENT_TO_COORD, AUTH_ROLE_CLIENT, 
                "test", unsigned_buf, sizeof(unsigned_buf));
    auth_verify(test_secret, AUTH_DIR_CLIENT_TO_COORD, AUTH_ROLE_CLIENT,
                NULL, unsigned_buf, sizeof(unsigned_buf));

    return 0;
}

#ifdef STANDALONE
#include <stdio.h>
int main(int argc, char **argv)
{
    if (argc < 2)
    {
        fprintf(stderr, "Usage: %s <hex-input>\n", argv[0]);
        return 1;
    }

    /* Convert hex to binary */
    const char *hex = argv[1];
    size_t hex_len = strlen(hex);
    size_t data_len = hex_len / 2;
    uint8_t *data = malloc(data_len);
    if (!data) return 1;

    for (size_t i = 0; i < data_len; i++)
    {
        unsigned int byte;
        if (sscanf(hex + i * 2, "%2x", &byte) != 1)
        {
            free(data);
            return 1;
        }
        data[i] = (uint8_t)byte;
    }

    LLVMFuzzerTestOneInput(data, data_len);
    free(data);
    return 0;
}
#endif