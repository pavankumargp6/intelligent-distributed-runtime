#ifndef CLIENT_CONNECTION_H
#define CLIENT_CONNECTION_H

#include <stddef.h>

#include "network_protocol.h"
#include "auth.h"
#include "auth_config.h"

/*
 * Client connection state for persistent connections.
 *
 * This structure holds a persistent connection to the coordinator
 * that can be reused for multiple requests, reducing TCP connection
 * overhead from ~50 connections per task to 1 connection per client.
 */
struct ClientConnection
{
    int fd;
    int connected;

    /*
     * Host and port being connected to.
     */
    const char *host;
    int port;

    /*
     * Authentication state.
     */
    char signed_buffer[AUTH_MAX_SIGNED_SIZE];
    size_t signed_length;
};

/*
 * Connect to the coordinator (or reuse existing connection).
 *
 * Returns 1 on success, 0 on failure.
 */
int client_connect(struct ClientConnection *conn,
                   const char *host,
                   int port);

/*
 * Disconnect and clean up connection state.
 * Safe to call on an already-disconnected connection.
 */
void client_disconnect(struct ClientConnection *conn);

/*
 * Submit a request and receive the response.
 *
 * The message is signed if secure mode is enabled, then sent.
 * The response is verified if secure mode is enabled.
 *
 * On success, final_response points to the verified response buffer.
 *
 * Returns 1 on success, 0 on failure.
 */
int client_submit_request(struct ClientConnection *conn,
                          const char *message,
                          char *final_response,
                          size_t response_size);

/*
 * Check if the connection is currently connected.
 */
int client_is_connected(struct ClientConnection *conn);

#endif