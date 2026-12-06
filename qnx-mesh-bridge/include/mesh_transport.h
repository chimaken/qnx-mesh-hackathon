/*
 * mesh_transport.h — Output transports for sealed mesh frames
 *
 * Supports:
 *   - UDP socket (primary, for companion Android app on same LAN)
 *   - BLE HCI advertisement (Linux BlueZ, for direct mesh relay)
 */

#ifndef MESH_TRANSPORT_H
#define MESH_TRANSPORT_H

#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/* BLE service UUID for Bridgewise Mesh.
 * Documentation only: the BLE transport is a stub, so nothing references this
 * constant yet. The Android companion's GATT server uses the same UUID. */
#define MESH_BLE_SERVICE_UUID "6c6f7261-7061-7900-6d65-736800000001"

/* Transport type */
typedef enum {
    MESH_TRANSPORT_UDP,
    MESH_TRANSPORT_BLE_ADV,
} mesh_transport_type_t;

/* Opaque transport handle */
typedef struct mesh_transport mesh_transport_t;

/*
 * Open a UDP transport to send frames.
 * host: destination IP (e.g., "255.255.255.255" for broadcast, or specific IP)
 * port: destination UDP port
 * Returns NULL on failure.
 */
mesh_transport_t *mesh_transport_udp_open(const char *host, uint16_t port);

/*
 * Open a BLE HCI advertisement transport.
 * hci_dev: HCI device index (e.g., 0 for hci0)
 * Returns NULL on failure. Requires root/CAP_NET_RAW on Linux.
 */
mesh_transport_t *mesh_transport_ble_open(int hci_dev);

/*
 * Send a sealed frame through the transport.
 * Returns 0 on success, -1 on error.
 */
int mesh_transport_send(mesh_transport_t *t, const uint8_t *frame, size_t frame_len);

/*
 * Close and free the transport.
 */
void mesh_transport_close(mesh_transport_t *t);

#ifdef __cplusplus
}
#endif

#endif /* MESH_TRANSPORT_H */
