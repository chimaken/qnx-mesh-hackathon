/*
 * Bridgewise Mesh v2 Routed Frame Protocol — C implementation
 *
 * Wire format (matches mesh-sdk/protocol/reference/bridgewise_routed.py):
 *   header v1 layout with version=2 (56 bytes) || dest_id (8) || envelope || signature (64)
 *
 * Header struct (big-endian, 56 bytes):
 *   >BBBBBB16s8s8s8sQH
 *   version(1) msg_type(1) flags(1) ttl(1) hop_count(1) frag(1)
 *   packet_id(16) originator_id(8) last_hop_id(8) gateway_id(8)
 *   created_at_ms(8) payload_len(2)
 *
 * Envelope (ECIES):
 *   compressed ephemeral pubkey (33) + nonce (12) + AES-256-GCM ciphertext
 *
 * Signature:
 *   ECDSA P-256 raw r||s (low-S), SHA-256 over signing input
 *
 * Signing input = routed_header(for_signing=true) || envelope
 *   (ttl, hop_count, last_hop_id, gateway_id zeroed; dest_id kept)
 */

#ifndef MESH_FRAME_H
#define MESH_FRAME_H

#include <stdint.h>
#include <stddef.h>
#include <string.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Protocol constants */
#define MESH_VERSION_ROUTED     0x02

/* Message types. The bridge only ever emits REQUEST; the others are part of
 * the wire protocol and are kept so this header documents the enum in full.
 * They are not used by this bridge. */
#define MESH_TYPE_REQUEST       0x01
#define MESH_TYPE_RESPONSE      0x02  /* reserved: emitted by the Cloud, not here */
#define MESH_TYPE_ACK           0x03  /* reserved */
#define MESH_TYPE_BEACON        0x04  /* reserved */

#define MESH_HEADER_LEN         56
#define MESH_DEST_ID_LEN        8
#define MESH_ROUTED_HEADER_LEN  64  /* HEADER + dest_id */
#define MESH_SIG_LEN            64
#define MESH_PACKET_ID_LEN      16
#define MESH_NODE_ID_LEN        8
#define MESH_MAX_FRAME_LENGTH   4096

#define MESH_FLAG_APP_DATA      0x01

/* HKDF info strings (wire format, unchanged from v1) */
#define MESH_HKDF_INFO          "lorapay-mesh-v1"
/* Used by the Cloud when it seals a reply to a node that sent "v": 2.
 * The bridge is send-only, so it does not use this constant. */
#define MESH_HKDF_INFO_REPLY_V2 "lorapay-mesh-v2/reply"

/* Envelope layout */
#define MESH_EPHEM_PUBKEY_LEN   33
#define MESH_NONCE_LEN          12
#define MESH_GCM_TAG_LEN        16

/*
 * V2 Routed Frame structure.
 * All multi-byte integers are big-endian on the wire.
 */
typedef struct {
    uint8_t  version;           /* Must be 0x02 */
    uint8_t  msg_type;          /* REQUEST=1, RESPONSE=2, ACK=3, BEACON=4 */
    uint8_t  flags;
    uint8_t  ttl;
    uint8_t  hop_count;
    uint8_t  frag_index;        /* Upper 4 bits of frag byte */
    uint8_t  frag_total;        /* Lower 4 bits of frag byte */
    uint8_t  packet_id[MESH_PACKET_ID_LEN];
    uint8_t  originator_id[MESH_NODE_ID_LEN];
    uint8_t  last_hop_id[MESH_NODE_ID_LEN];
    uint8_t  gateway_id[MESH_NODE_ID_LEN];
    uint64_t created_at_ms;
    uint8_t  dest_id[MESH_DEST_ID_LEN];

    /* Envelope: ephemeral_pubkey(33) + nonce(12) + ciphertext(variable) */
    uint8_t  envelope[MESH_MAX_FRAME_LENGTH];
    uint16_t envelope_len;      /* payload_len in the header */

    /* ECDSA P-256 signature (raw r||s, low-S) */
    uint8_t  signature[MESH_SIG_LEN];
} mesh_frame_t;

/*
 * Encode a mesh_frame_t into its wire-format bytes.
 * Returns total frame length, or -1 on error.
 * out must have at least MESH_ROUTED_HEADER_LEN + f->envelope_len + MESH_SIG_LEN bytes.
 */
int mesh_frame_encode(const mesh_frame_t *f, uint8_t *out, size_t out_max);

/*
 * Decode wire-format bytes into a mesh_frame_t.
 * Returns 0 on success, -1 on error.
 */
int mesh_frame_decode(const uint8_t *data, size_t len, mesh_frame_t *f);

/*
 * Build the signing input for a routed frame.
 * Zeros ttl, hop_count, last_hop_id, gateway_id; keeps dest_id.
 * Returns length of signing_input written, or -1 on error.
 */
int mesh_frame_signing_input(const mesh_frame_t *f, uint8_t *out, size_t out_max);

/*
 * Compute AAD for envelope crypto: packet_id || originator_id (24 bytes).
 */
void mesh_frame_aad(const mesh_frame_t *f, uint8_t aad[24]);

#ifdef __cplusplus
}
#endif

#endif /* MESH_FRAME_H */
