#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <netdb.h>

#include "client_connection.h"
#include "network_protocol.h"
#include "auth.h"
#include "auth_config.h"

int client_connect(struct ClientConnection *conn,
                   const char *host,
                   int port)
{
    if (conn == NULL || host == NULL || port <= 0)
    {
        return 0;
    }

    /* Reuse existing connection if already connected */
    if (conn->connected && conn->fd >= 0)
    {
        return 1;
    }

    memset(conn, 0, sizeof(*conn));
    conn->host = host;
    conn->port = port;

    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0)
    {
        return 0;
    }

    struct sockaddr_in addr = {0};
    addr.sin_family = AF_INET;
    addr.sin_port = htons((unsigned short)port);

    if (inet_pton(AF_INET, host, &addr.sin_addr) <= 0)
    {
        close(fd);
        return 0;
    }

    if (connect(fd, (struct sockaddr *)&addr, sizeof(addr)) < 0)
    {
        close(fd);
        return 0;
    }

    conn->fd = fd;
    conn->connected = 1;
    return 1;
}

void client_disconnect(struct ClientConnection *conn)
{
    if (conn == NULL)
    {
        return;
    }

    if (conn->fd >= 0)
    {
        close(conn->fd);
        conn->fd = -1;
    }
    conn->connected = 0;
}

int client_is_connected(struct ClientConnection *conn)
{
    if (conn == NULL)
    {
        return 0;
    }
    return conn->connected && conn->fd >= 0;
}

int client_submit_request(struct ClientConnection *conn,
                          const char *message,
                          char *final_response,
                          size_t response_size)
{
    if (conn == NULL || message == NULL ||
        final_response == NULL || response_size == 0)
    {
        return 0;
    }

    /* Ensure we're connected */
    const char *host = conn->host;
    int port = conn->port;

    if (!conn->connected || conn->fd < 0)
    {
        if (!client_connect(conn, host, port))
        {
            return 0;
        }
    }

    /* Sign the request when secure mode is enabled */
    const char *payload = message;

    if (auth_config_is_secure())
    {
        AuthResult r = auth_sign(
            auth_config_client_secret(),
            AUTH_DIR_CLIENT_TO_COORD,
            AUTH_ROLE_CLIENT,
            message,
            conn->signed_buffer,
            sizeof(conn->signed_buffer));

        if (r != AUTH_OK)
        {
            fprintf(stderr, "auth_sign failed: %s\n",
                    auth_result_name(r));
            return 0;
        }

        payload = conn->signed_buffer;
        conn->signed_length = strlen(payload);
    }

    if (!send_message(conn->fd, payload))
    {
        fprintf(stderr, "send failed\n");
        client_disconnect(conn);
        return 0;
    }

    /* Receive the coordinator response */
    char response[AUTH_MAX_SIGNED_SIZE];

    if (!receive_message(conn->fd, response, sizeof(response)))
    {
        fprintf(stderr, "receive failed\n");
        client_disconnect(conn);
        return 0;
    }

    /* Verify the response when secure mode is enabled */
    char verified_buffer[AUTH_MAX_SIGNED_SIZE];
    const char *verified = response;

    if (auth_config_is_secure())
    {
        AuthResult r = auth_verify(
            auth_config_client_secret(),
            AUTH_DIR_COORD_TO_CLIENT,
            AUTH_ROLE_COORDINATOR,
            response,
            verified_buffer,
            sizeof(verified_buffer));

        if (r != AUTH_OK)
        {
            fprintf(stderr, "auth_verify failed: %s\n",
                    auth_result_name(r));
            client_disconnect(conn);
            return 0;
        }

        verified = verified_buffer;
    }

    strncpy(final_response, verified, response_size - 1);
    final_response[response_size - 1] = '\0';

    return 1;
}