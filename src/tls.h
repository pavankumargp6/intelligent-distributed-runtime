#ifndef TLS_H
#define TLS_H

#include <stddef.h>

/*
 * TLS abstraction layer for the IDR runtime.
 *
 * This module provides a thin wrapper around mbedTLS for TLS 1.3
 * support with optional mutual TLS. The abstraction allows the
 * rest of the codebase to use TLS without direct mbedTLS dependencies.
 *
 * Build with IDR_TLS=1 to enable TLS support.
 */

#ifdef __cplusplus
extern "C" {
#endif

/* Opaque TLS context for a connection */
struct TlsContext;

/* TLS configuration for the server (coordinator) */
struct TlsConfig
{
    /* Certificate and key files (PEM format) */
    const char *cert_file;
    const char *key_file;

    /* CA certificate for client verification (mTLS) */
    const char *ca_file;

    /* Require client certificate (mutual TLS) */
    int require_client_cert;

    /* Verify client certificate against CA */
    int verify_client;

    /* Allowed cipher suites (NULL for defaults) */
    const char *ciphers;
};

/* TLS configuration for the client */
struct TlsClientConfig
{
    /* Client certificate and key (for mTLS) */
    const char *cert_file;
    const char *key_file;

    /* CA certificate to verify server */
    const char *ca_file;

    /* Server name for SNI and hostname verification */
    const char *server_name;

    /* Skip certificate verification (testing only) */
    int insecure_skip_verify;
};

/*
 * Initialize the TLS library.
 * Must be called once before any other TLS functions.
 * Returns 1 on success, 0 on failure.
 */
int tls_library_init(void);

/*
 * Create a server TLS configuration.
 * Returns a config object that must be freed with tls_config_free(),
 * or NULL on failure.
 */
struct TlsConfig *tls_config_new_server(const char *cert_file,
                                         const char *key_file,
                                         const char *ca_file);

/*
 * Create a client TLS configuration.
 * Returns a config object that must be freed with tls_config_free(),
 * or NULL on failure.
 */
struct TlsConfig *tls_config_new_client(const char *cert_file,
                                         const char *key_file,
                                         const char *ca_file);

/*
 * Free a TLS configuration.
 */
void tls_config_free(struct TlsConfig *config);

/*
 * Create a TLS context for a new connection.
 * For servers, this is called after accept().
 * For clients, this is called after connect().
 *
 * The fd is the raw socket file descriptor.
 * Returns a context that must be freed with tls_context_free(),
 * or NULL on failure.
 */
struct TlsContext *tls_context_new(struct TlsConfig *config, int fd, int is_server);

/*
 * Perform the TLS handshake.
 * Returns 1 on success, 0 on failure (check errno for details).
 * May return 0 with errno=EAGAIN if the handshake needs more data.
 */
int tls_handshake(struct TlsContext *ctx);

/*
 * Read data from the TLS connection.
 * Returns number of bytes read, 0 on clean close, -1 on error.
 * May return -1 with errno=EAGAIN if no data is available.
 */
ssize_t tls_read(struct TlsContext *ctx, void *buf, size_t len);

/*
 * Write data to the TLS connection.
 * Returns number of bytes written, -1 on error.
 * May return -1 with errno=EAGAIN if the socket would block.
 */
ssize_t tls_write(struct TlsContext *ctx, const void *buf, size_t len);

/*
 * Shutdown the TLS connection cleanly.
 * Returns 1 on success, 0 on failure.
 */
int tls_shutdown(struct TlsContext *ctx);

/*
 * Free a TLS context and close the underlying socket.
 */
void tls_context_free(struct TlsContext *ctx);

/*
 * Get the peer certificate subject (for logging/authorization).
 * Returns a static string that is valid until the context is freed,
 * or NULL if no peer certificate or on error.
 */
const char *tls_get_peer_subject(struct TlsContext *ctx);

/*
 * Get the peer certificate SHA-256 fingerprint.
 * Returns a static string (hex) valid until context is freed,
 * or NULL on error.
 */
const char *tls_get_peer_fingerprint(struct TlsContext *ctx);

/*
 * Check if the connection is using TLS.
 * Returns 1 if TLS is active, 0 if plaintext.
 */
int tls_is_active(struct TlsContext *ctx);

/*
 * Get the TLS protocol version string (e.g., "TLSv1.3").
 * Returns a static string or NULL.
 */
const char *tls_get_version(struct TlsContext *ctx);

/*
 * Get the negotiated cipher suite name.
 * Returns a static string or NULL.
 */
const char *tls_get_cipher(struct TlsContext *ctx);

#ifdef __cplusplus
}
#endif

#endif /* TLS_H */