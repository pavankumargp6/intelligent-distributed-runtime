#ifndef LOG_H
#define LOG_H

typedef enum
{
    LOG_DEBUG = 0,
    LOG_INFO  = 1,
    LOG_WARN  = 2,
    LOG_ERROR = 3,
    LOG_NONE  = 4
} LogLevel;

/*
 * Read IDR_LOG_LEVEL from the environment and configure the
 * default level. Idempotent: calling twice has no effect.
 * If the env var is unset or unrecognized, INFO is used.
 */
void log_init(void);

void log_set_level(LogLevel level);
LogLevel log_get_level(void);

/*
 * Correlation ID support.
 *
 * set_correlation() attaches an opaque identifier (typically a
 * connection ID such as "c-1a2b3c") to subsequent log lines. Passing
 * NULL clears it. The ID is emitted as a "corr" JSON field when set.
 * Correlation IDs can be disabled with IDR_LOG_CORRELATION=0.
 */
void log_set_correlation(const char *id);
const char *log_get_correlation(void);

void log_debug(const char *event, const char *fmt, ...);
void log_info (const char *event, const char *fmt, ...);
void log_warn (const char *event, const char *fmt, ...);
void log_error(const char *event, const char *fmt, ...);

#endif
