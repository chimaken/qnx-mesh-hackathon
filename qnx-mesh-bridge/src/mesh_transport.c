/*
 * mesh_transport.c — UDP and BLE HCI advertisement transports for sealed mesh frames
 */

#include "mesh_transport.h"
#include "mesh_frame.h"  /* MESH_MAX_FRAME_LENGTH */

#include <stdlib.h>
#include <string.h>
#include <stdio.h>

#ifdef _WIN32
  #include <winsock2.h>
  #include <ws2tcpip.h>
  #pragma comment(lib, "ws2_32.lib")
  typedef SOCKET socket_t;
  #define INVALID_SOCK INVALID_SOCKET
  #define CLOSE_SOCKET closesocket
#else
  #include <unistd.h>
  #include <sys/socket.h>
  #include <netinet/in.h>
  #include <arpa/inet.h>
  #include <netdb.h>
  typedef int socket_t;
  #define INVALID_SOCK (-1)
  #define CLOSE_SOCKET close
#endif

struct mesh_transport {
    mesh_transport_type_t type;
    /* UDP fields */
    socket_t sock;
    struct sockaddr_in dest_addr;
    /* BLE fields (placeholder for BlueZ HCI) */
    int hci_dev;
};

mesh_transport_t *mesh_transport_udp_open(const char *host, uint16_t port)
{
#ifdef _WIN32
    WSADATA wsa;
    if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) {
        return NULL;
    }
#endif

    mesh_transport_t *t = calloc(1, sizeof(*t));
    if (!t) return NULL;

    t->type = MESH_TRANSPORT_UDP;
    t->sock = socket(AF_INET, SOCK_DGRAM, 0);
    if (t->sock == INVALID_SOCK) {
        free(t);
        return NULL;
    }

    /* Enable broadcast if sending to broadcast address */
    int broadcast = 1;
    setsockopt(t->sock, SOL_SOCKET, SO_BROADCAST, (const char *)&broadcast, sizeof(broadcast));

    memset(&t->dest_addr, 0, sizeof(t->dest_addr));
    t->dest_addr.sin_family = AF_INET;
    t->dest_addr.sin_port = htons(port);

    if (inet_pton(AF_INET, host, &t->dest_addr.sin_addr) <= 0) {
        /* Try resolving hostname */
        struct addrinfo hints = {0}, *res = NULL;
        hints.ai_family = AF_INET;
        hints.ai_socktype = SOCK_DGRAM;
        if (getaddrinfo(host, NULL, &hints, &res) == 0 && res) {
            t->dest_addr.sin_addr = ((struct sockaddr_in *)res->ai_addr)->sin_addr;
            freeaddrinfo(res);
        } else {
            if (res) freeaddrinfo(res);
            CLOSE_SOCKET(t->sock);
            free(t);
            return NULL;
        }
    }

    return t;
}

mesh_transport_t *mesh_transport_ble_open(int hci_dev)
{
    /*
     * BLE HCI advertisement transport.
     * On Linux with BlueZ, this would open a raw HCI socket:
     *   socket(AF_BLUETOOTH, SOCK_RAW, BTPROTO_HCI)
     * and configure LE advertising with the Bridgewise Mesh service UUID
     * (6c6f7261-7061-7900-6d65-736800000001).
     *
     * For QNX dev boards running Linux (e.g., Raspberry Pi 5), BlueZ is used.
     * On actual QNX 8.0, the Bluetooth stack API differs.
     *
     * This is a placeholder that stores the HCI device index.
     * Full implementation requires platform-specific BLE stack integration.
     */
    mesh_transport_t *t = calloc(1, sizeof(*t));
    if (!t) return NULL;

    t->type = MESH_TRANSPORT_BLE_ADV;
    t->hci_dev = hci_dev;
    t->sock = INVALID_SOCK;

    fprintf(stderr, "[mesh_transport] BLE HCI transport opened for hci%d (stub)\n", hci_dev);
    return t;
}

int mesh_transport_send(mesh_transport_t *t, const uint8_t *frame, size_t frame_len)
{
    if (!t || !frame || frame_len == 0) return -1;

    if (frame_len > MESH_MAX_FRAME_LENGTH) {
        fprintf(stderr, "[mesh_transport] frame too large: %zu bytes\n", frame_len);
        return -1;
    }

    switch (t->type) {
    case MESH_TRANSPORT_UDP: {
        ssize_t sent = sendto(t->sock, (const char *)frame, (int)frame_len, 0,
                              (struct sockaddr *)&t->dest_addr, sizeof(t->dest_addr));
        if (sent < 0 || (size_t)sent != frame_len) {
            perror("[mesh_transport] UDP sendto failed");
            return -1;
        }
        return 0;
    }
    case MESH_TRANSPORT_BLE_ADV: {
        /*
         * BLE advertisement: frame data goes into the manufacturer-specific
         * or service data AD structures. For frames > 31 bytes (standard ADV),
         * use extended advertising or GATT characteristic writes with chunking
         * as documented in the SDK.
         *
         * Stub: log the frame that would be advertised.
         */
        fprintf(stderr, "[mesh_transport] BLE adv: would send %zu bytes on hci%d\n",
                frame_len, t->hci_dev);
        return 0;
    }
    default:
        return -1;
    }
}

void mesh_transport_close(mesh_transport_t *t)
{
    if (!t) return;

    if (t->type == MESH_TRANSPORT_UDP && t->sock != INVALID_SOCK) {
        CLOSE_SOCKET(t->sock);
    }

    free(t);
}