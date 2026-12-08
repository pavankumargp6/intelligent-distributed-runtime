#ifndef METRICS_JSON_H
#define METRICS_JSON_H

#include <stddef.h>

struct Runtime;
struct InFlightTable;

/*
 * Build a complete HTTP/1.1 JSON metrics response.
 *
 * Returns 1 on success, 0 when the buffer is too small.
 */
int build_metrics_http_response(struct Runtime *runtime,
                                struct InFlightTable *table,
                                char *buffer,
                                size_t max_len);

/*
 * Same as build_metrics_http_response, with an explicit draining
 * flag included in the body.
 */
int build_metrics_http_response_ex(struct Runtime *runtime,
                                   struct InFlightTable *table,
                                   int draining,
                                   char *buffer,
                                   size_t max_len);

/*
 * Build a complete HTTP/1.1 Prometheus text-format response.
 *
 * Returns 1 on success, 0 when the buffer is too small.
 */
int build_prometheus_http_response(struct Runtime *runtime,
                                   struct InFlightTable *table,
                                   int draining,
                                   char *buffer,
                                   size_t max_len);

/*
 * Liveness response: 200 while the process is running.
 */
int build_health_http_response(char *buffer, size_t max_len);

/*
 * Readiness response: 200 when the coordinator can accept work,
 * 503 otherwise. Draining or an unopened WAL makes it unready.
 */
int build_ready_http_response(int ready,
                              int draining,
                              char *buffer,
                              size_t max_len);

/*
 * Generic small HTTP responses used by the metrics listener.
 */
int build_not_found_http_response(char *buffer, size_t max_len);

int build_bad_request_http_response(char *buffer, size_t max_len);

#endif
