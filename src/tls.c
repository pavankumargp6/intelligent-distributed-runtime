#define _GNU_SOURCE

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <unistd.h>
#include <fcntl.h>
#include <sys/socket.h>

#include "tls.h"
#include "log.h"

#ifdef IDR_TLS_MBEDTLS

#include <mbedtls/ssl.h>
#include <mbedtls/entropy.h>
#include <mbedtls/ctr_drbg.h>
#include <mbedtls/x509_crt.h>
#include <mbedtls/pk.h>
#include <mbedtls/error.h>
#include <mbedtls/debug.h>
#include <mbedtls/net_sockets.h>

struct TlsConfig
{
    mbedtls_ssl_config conf;
    mbedtls_x509_crt ca_cert;
    mbedtls_x509_crt own_cert;
    mbedtls_pk_context own_key;
    int is_server;
    int require_client_cert;
    int verify_client;
    mbedtls_entropy_context entropy;
    mbedtls_ctr_drbg_context ctr_drbg;
};

struct TlsContext
{
    mbedtls_ssl_context ssl;
    int fd;
    int is_server;
    int handshake_done;
    char peer_subject[256];
    char peer_fingerprint[65];
    char version[32];
    char cipher[64];
};

static int tls_rng(void *ctx, unsigned char *out, size_t len)
{
    (void)ctx;
    mbedtls_ctr_drbg_context *ctr_drbg = (mbedtls_ctr_drbg_context *)ctx;
    return mbedtls_ctr_drbg_random(ctr_drbg, out, len);
}

static void tls_debug(void *ctx, int level, const char *file, int line, const char *str)
{
    (void)ctx;
    (void)level;
    log_debug("mbedtls", "%s:%04d: %s", file, line, str);
}

int tls_library_init(void)
{
    /* mbedTLS doesn't need global init in newer versions */
    return 1;
}

struct TlsConfig *tls_config_new_server(const char *cert_file,
                                         const char *key_file,
                                         const char *ca_file)
{
    struct TlsConfig *cfg = calloc(1, sizeof(*cfg));
    if (!cfg)
        return NULL;

    mbedtls_ssl_config_init(&cfg->conf);
    mbedtls_x509_crt_init(&cfg->ca_cert);
    mbedtls_x509_crt_init(&cfg->own_cert);
    mbedtls_pk_init(&cfg->own_key);
    mbedtls_entropy_init(&cfg->entropy);
    mbedtls_ctr_drbg_init(&cfg->ctr_drbg);

    cfg->is_server = 1;
    cfg->require_client_cert = 0;
    cfg->verify_client = 0;

    int ret = mbedtls_ctr_drbg_seed(&cfg->ctr_drbg, mbedtls_entropy_func, &cfg->entropy, NULL, 0);
    if (ret != 0)
    {
        log_error("tls_config", "mbedtls_ctr_drbg_seed failed: -0x%x", -ret);
        goto fail;
    }

    /* Load own certificate and key */
    ret = mbedtls_x509_crt_parse_file(&cfg->own_cert, cert_file);
    if (ret != 0)
    {
        log_error("tls_config", "Failed to load cert %s: -0x%x", cert_file, -ret);
        goto fail;
    }

    ret = mbedtls_pk_parse_keyfile(&cfg->own_key, key_file, NULL, mbedtls_ctr_drbg_random, &cfg->ctr_drbg);
    if (ret != 0)
    {
        log_error("tls_config", "Failed to load key %s: -0x%x", key_file, -ret);
        goto fail;
    }

    ret = mbedtls_ssl_conf_own_cert(&cfg->conf, &cfg->own_cert, &cfg->own_key);
    if (ret != 0)
    {
        log_error("tls_config", "Failed to set own cert: -0x%x", -ret);
        goto fail;
    }

    /* Load CA for client verification if provided */
    if (ca_file && ca_file[0])
    {
        ret = mbedtls_x509_crt_parse_file(&cfg->ca_cert, ca_file);
        if (ret != 0)
        {
            log_error("tls_config", "Failed to load CA %s: -0x%x", ca_file, -ret);
            goto fail;
        }
        mbedtls_ssl_conf_ca_chain(&cfg->conf, &cfg->ca_cert, NULL);
    }

    /* Configure for server */
    ret = mbedtls_ssl_config_defaults(&cfg->conf,
                                       MBEDTLS_SSL_IS_SERVER,
                                       MBEDTLS_SSL_TRANSPORT_STREAM,
                                       MBEDTLS_SSL_PRESET_DEFAULT);
    if (ret != 0)
    {
        log_error("tls_config", "ssl_config_defaults failed: -0x%x", -ret);
        goto fail;
    }

    mbedtls_ssl_conf_authmode(&cfg->conf, MBEDTLS_SSL_VERIFY_OPTIONAL);
    mbedtls_ssl_conf_rng(&cfg->conf, mbedtls_ctr_drbg_random, &cfg->ctr_drbg);
    mbedtls_ssl_conf_dbg(&cfg->conf, tls_debug, NULL);

    /* Enable TLS 1.3 */
    mbedtls_ssl_conf_min_tls_version(&cfg->conf, MBEDTLS_SSL_VERSION_TLS1_3);
    mbedtls_ssl_conf_max_tls_version(&cfg->conf, MBEDTLS_SSL_VERSION_TLS1_3);

    return cfg;

fail:
    tls_config_free(cfg);
    return NULL;
}

struct TlsConfig *tls_config_new_client(const char *cert_file,
                                         const char *key_file,
                                         const char *ca_file)
{
    struct TlsConfig *cfg = calloc(1, sizeof(*cfg));
    if (!cfg)
        return NULL;

    mbedtls_ssl_config_init(&cfg->conf);
    mbedtls_x509_crt_init(&cfg->ca_cert);
    mbedtls_x509_crt_init(&cfg->own_cert);
    mbedtls_pk_init(&cfg->own_key);
    mbedtls_entropy_init(&cfg->entropy);
    mbedtls_ctr_drbg_init(&cfg->ctr_drbg);

    cfg->is_server = 0;
    cfg->require_client_cert = 0;
    cfg->verify_client = 1;

    int ret = mbedtls_ctr_drbg_seed(&cfg->ctr_drbg, mbedtls_entropy_func, &cfg->entropy, NULL, 0);
    if (ret != 0)
    {
        log_error("tls_config", "mbedtls_ctr_drbg_seed failed: -0x%x", -ret);
        goto fail;
    }

    /* Load client cert/key if provided (for mTLS) */
    if (cert_file && cert_file[0] && key_file && key_file[0])
    {
        ret = mbedtls_x509_crt_parse_file(&cfg->own_cert, cert_file);
        if (ret != 0)
        {
            log_error("tls_config", "Failed to load client cert %s: -0x%x", cert_file, -ret);
            goto fail;
        }

        ret = mbedtls_pk_parse_keyfile(&cfg->own_key, key_file, NULL, mbedtls_ctr_drbg_random, &cfg->ctr_drbg);
        if (ret != 0)
        {
            log_error("tls_config", "Failed to load client key %s: -0x%x", key_file, -ret);
            goto fail;
        }

        ret = mbedtls_ssl_conf_own_cert(&cfg->conf, &cfg->own_cert, &cfg->own_key);
        if (ret != 0)
        {
            log_error("tls_config", "Failed to set client cert: -0x%x", -ret);
            goto fail;
        }
    }

    /* Load CA for server verification */
    if (ca_file && ca_file[0])
    {
        ret = mbedtls_x509_crt_parse_file(&cfg->ca_cert, ca_file);
        if (ret != 0)
        {
            log_error("tls_config", "Failed to load CA %s: -0x%x", ca_file, -ret);
            goto fail;
        }
        mbedtls_ssl_conf_ca_chain(&cfg->conf, &cfg->ca_cert, NULL);
    }

    /* Configure for client */
    ret = mbedtls_ssl_config_defaults(&cfg->conf,
                                       MBEDTLS_SSL_IS_CLIENT,
                                       MBEDTLS_SSL_TRANSPORT_STREAM,
                                       MBEDTLS_SSL_PRESET_DEFAULT);
    if (ret != 0)
    {
        log_error("tls_config", "ssl_config_defaults failed: -0x%x", -ret);
        goto fail;
    }

    mbedtls_ssl_conf_authmode(&cfg->conf, cfg->verify_client ? MBEDTLS_SSL_VERIFY_REQUIRED : MBEDTLS_SSL_VERIFY_OPTIONAL);
    mbedtls_ssl_conf_rng(&cfg->conf, mbedtls_ctr_drbg_random, &cfg->ctr_drbg);
    mbedtls_ssl_conf_dbg(&cfg->conf, tls_debug, NULL);

    mbedtls_ssl_conf_min_tls_version(&cfg->conf, MBEDTLS_SSL_VERSION_TLS1_3);
    mbedtls_ssl_conf_max_tls_version(&cfg->conf, MBEDTLS_SSL_VERSION_TLS1_3);

    return cfg;

fail:
    tls_config_free(cfg);
    return NULL;
}

void tls_config_free(struct TlsConfig *config)
{
    if (!config)
        return;

    mbedtls_ssl_config_free(&config->conf);
    mbedtls_x509_crt_free(&config->ca_cert);
    mbedtls_x509_crt_free(&config->own_cert);
    mbedtls_pk_free(&config->own_key);
    mbedtls_entropy_free(&config->entropy);
    mbedtls_ctr_drbg_free(&config->ctr_drbg);
    free(config);
}

struct TlsContext *tls_context_new(struct TlsConfig *config, int fd, int is_server)
{
    if (!config || fd < 0)
        return NULL;

    struct TlsContext *ctx = calloc(1, sizeof(*ctx));
    if (!ctx)
        return NULL;

    ctx->fd = fd;
    ctx->is_server = is_server;
    ctx->handshake_done = 0;

    int ret = mbedtls_ssl_setup(&ctx->ssl, &config->conf);
    if (ret != 0)
    {
        log_error("tls_context", "mbedtls_ssl_setup failed: -0x%x", -ret);
        free(ctx);
        return NULL;
    }

    /* Set the file descriptor for I/O */
    mbedtls_ssl_set_bio(&ctx->ssl, &ctx->fd, mbedtls_net_send, mbedtls_net_recv, NULL);

    if (is_server && config->require_client_cert)
    {
        mbedtls_ssl_conf_authmode(&config->conf, MBEDTLS_SSL_VERIFY_REQUIRED);
    }

    return ctx;
}

int tls_handshake(struct TlsContext *ctx)
{
    if (!ctx || ctx->handshake_done)
        return 1;

    int ret = mbedtls_ssl_handshake(&ctx->ssl);
    if (ret == 0)
    {
        ctx->handshake_done = 1;

        /* Get peer certificate info */
        const mbedtls_x509_crt *peer_cert = mbedtls_ssl_get_peer_cert(&ctx->ssl);
        if (peer_cert)
        {
            mbedtls_x509_crt_info(ctx->peer_subject, sizeof(ctx->peer_subject), "* ", peer_cert);
            /* Extract just the subject line */
            char *subj = strstr(ctx->peer_subject, "subject");
            if (subj)
            {
                char *end = strchr(subj, '\n');
                if (end) *end = '\0';
                memmove(ctx->peer_subject, subj, strlen(subj) + 1);
            }

            /* Compute SHA-256 fingerprint */
            unsigned char sha256[32];
            mbedtls_sha256_context sha256_ctx;
            mbedtls_sha256_init(&sha256_ctx);
            mbedtls_sha256_starts_ret(&sha256_ctx, 0);
            mbedtls_sha256_update_ret(&sha256_ctx, peer_cert->raw.p, peer_cert->raw.len);
            mbedtls_sha256_finish_ret(&sha256_ctx, sha256);
            mbedtls_sha256_free(&sha256_ctx);

            for (int i = 0; i < 32; i++)
            {
                snprintf(ctx->peer_fingerprint + i * 2, 3, "%02x", sha256[i]);
            }
            ctx->peer_fingerprint[64] = '\0';
        }

        /* Get version and cipher */
        const char *ver = mbedtls_ssl_get_version(&ctx->ssl);
        if (ver) strncpy(ctx->version, ver, sizeof(ctx->version) - 1);

        const char *ciph = mbedtls_ssl_get_ciphersuite(&ctx->ssl);
        if (ciph) strncpy(ctx->cipher, ciph, sizeof(ctx->cipher) - 1);

        return 1;
    }
    else if (ret == MBEDTLS_ERR_SSL_WANT_READ || ret == MBEDTLS_ERR_SSL_WANT_WRITE)
    {
        errno = EAGAIN;
        return 0;
    }
    else
    {
        char errbuf[128];
        mbedtls_strerror(ret, errbuf, sizeof(errbuf));
        log_error("tls_handshake", "Handshake failed: %s (-0x%x)", errbuf, -ret);
        errno = EIO;
        return 0;
    }
}

ssize_t tls_read(struct TlsContext *ctx, void *buf, size_t len)
{
    if (!ctx || !ctx->handshake_done)
    {
        errno = EINVAL;
        return -1;
    }

    int ret = mbedtls_ssl_read(&ctx->ssl, buf, len);
    if (ret >= 0)
        return ret;

    if (ret == MBEDTLS_ERR_SSL_WANT_READ || ret == MBEDTLS_ERR_SSL_WANT_WRITE)
    {
        errno = EAGAIN;
        return -1;
    }
    else if (ret == MBEDTLS_ERR_SSL_PEER_CLOSE_NOTIFY)
    {
        return 0; /* Clean close */
    }
    else
    {
        char errbuf[128];
        mbedtls_strerror(ret, errbuf, sizeof(errbuf));
        log_error("tls_read", "Read failed: %s (-0x%x)", errbuf, -ret);
        errno = EIO;
        return -1;
    }
}

ssize_t tls_write(struct TlsContext *ctx, const void *buf, size_t len)
{
    if (!ctx || !ctx->handshake_done)
    {
        errno = EINVAL;
        return -1;
    }

    int ret = mbedtls_ssl_write(&ctx->ssl, buf, len);
    if (ret >= 0)
        return ret;

    if (ret == MBEDTLS_ERR_SSL_WANT_READ || ret == MBEDTLS_ERR_SSL_WANT_WRITE)
    {
        errno = EAGAIN;
        return -1;
    }
    else
    {
        char errbuf[128];
        mbedtls_strerror(ret, errbuf, sizeof(errbuf));
        log_error("tls_write", "Write failed: %s (-0x%x)", errbuf, -ret);
        errno = EIO;
        return -1;
    }
}

int tls_shutdown(struct TlsContext *ctx)
{
    if (!ctx)
        return 0;

    int ret;
    do
    {
        ret = mbedtls_ssl_close_notify(&ctx->ssl);
    } while (ret == MBEDTLS_ERR_SSL_WANT_WRITE);

    if (ret < 0 && ret != MBEDTLS_ERR_SSL_PEER_CLOSE_NOTIFY)
    {
        char errbuf[128];
        mbedtls_strerror(ret, errbuf, sizeof(errbuf));
        log_error("tls_shutdown", "Close notify failed: %s (-0x%x)", errbuf, -ret);
        return 0;
    }

    return 1;
}

void tls_context_free(struct TlsContext *ctx)
{
    if (!ctx)
        return;

    if (ctx->handshake_done)
    {
        tls_shutdown(ctx);
    }

    mbedtls_ssl_free(&ctx->ssl);

    if (ctx->fd >= 0)
    {
        close(ctx->fd);
    }

    free(ctx);
}

const char *tls_get_peer_subject(struct TlsContext *ctx)
{
    if (!ctx || !ctx->handshake_done || !ctx->peer_subject[0])
        return NULL;
    return ctx->peer_subject;
}

const char *tls_get_peer_fingerprint(struct TlsContext *ctx)
{
    if (!ctx || !ctx->handshake_done || !ctx->peer_fingerprint[0])
        return NULL;
    return ctx->peer_fingerprint;
}

int tls_is_active(struct TlsContext *ctx)
{
    return ctx && ctx->handshake_done;
}

const char *tls_get_version(struct TlsContext *ctx)
{
    if (!ctx || !ctx->handshake_done)
        return NULL;
    return ctx->version;
}

const char *tls_get_cipher(struct TlsContext *ctx)
{
    if (!ctx || !ctx->handshake_done)
        return NULL;
    return ctx->cipher;
}

#else /* !IDR_TLS_MBEDTLS */

int tls_library_init(void)
{
    log_warn("tls", "TLS support not compiled in (IDR_TLS_MBEDTLS not defined)");
    return 0;
}

struct TlsConfig *tls_config_new_server(const char *cert_file, const char *key_file, const char *ca_file)
{
    (void)cert_file; (void)key_file; (void)ca_file;
    return NULL;
}

struct TlsConfig *tls_config_new_client(const char *cert_file, const char *key_file, const char *ca_file)
{
    (void)cert_file; (void)key_file; (void)ca_file;
    return NULL;
}

void tls_config_free(struct TlsConfig *config)
{
    (void)config;
}

struct TlsContext *tls_context_new(struct TlsConfig *config, int fd, int is_server)
{
    (void)config; (void)fd; (void)is_server;
    return NULL;
}

int tls_handshake(struct TlsContext *ctx)
{
    (void)ctx;
    return 0;
}

ssize_t tls_read(struct TlsContext *ctx, void *buf, size_t len)
{
    (void)ctx; (void)buf; (void)len;
    return -1;
}

ssize_t tls_write(struct TlsContext *ctx, const void *buf, size_t len)
{
    (void)ctx; (void)buf; (void)len;
    return -1;
}

int tls_shutdown(struct TlsContext *ctx)
{
    (void)ctx;
    return 0;
}

void tls_context_free(struct TlsContext *ctx)
{
    (void)ctx;
}

const char *tls_get_peer_subject(struct TlsContext *ctx)
{
    (void)ctx;
    return NULL;
}

const char *tls_get_peer_fingerprint(struct TlsContext *ctx)
{
    (void)ctx;
    return NULL;
}

int tls_is_active(struct TlsContext *ctx)
{
    (void)ctx;
    return 0;
}

const char *tls_get_version(struct TlsContext *ctx)
{
    (void)ctx;
    return NULL;
}

const char *tls_get_cipher(struct TlsContext *ctx)
{
    (void)ctx;
    return NULL;
}

#endif /* IDR_TLS_MBEDTLS */