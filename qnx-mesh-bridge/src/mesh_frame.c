/*
 * mesh_frame.c - Bridgewise Mesh v2 routed frame encode/decode
 *
 * Wire layout (big-endian):
 *   [0..55]  v1 header: version(1) type(1) flags(1) ttl(1) hop(1) frag(1)
 *            packet_id(16) originator(8) last_hop(8) gateway(8) created_ms(8) payload_len(2)
 *   [56..63] dest_id(8)
 *   [64..64+payload_len-1] envelope
 *   [64+payload_len..] signature(64)
 */

#include "mesh_frame.h"
#include <string.h>

/* Pack the 56-byte v1 header into buf. If for_signing, zero ttl/hop/last/gw. */
static void pack_header(const mesh_frame_t *f, uint8_t *buf, int for_signing)
{
    uint8_t ttl   = for_signing ? 0 : f->ttl;
    uint8_t hop   = for_signing ? 0 : f->hop_count;
    uint8_t frag  = (uint8_t)(((f->frag_index & 0x0F) << 4) | (f->frag_total & 0x0F));

    buf[0] = f->version;
    buf[1] = f->msg_type;
    buf[2] = f->flags;
    buf[3] = ttl;
    buf[4] = hop;
    buf[5] = frag;

    memcpy(buf + 6,  f->packet_id,     MESH_PACKET_ID_LEN);
    memcpy(buf + 22, f->originator_id, MESH_NODE_ID_LEN);

    if (for_signing) {
        memset(buf + 30, 0, MESH_NODE_ID_LEN);
        memset(buf + 38, 0, MESH_NODE_ID_LEN);
    } else {
        memcpy(buf + 30, f->last_hop_id, MESH_NODE_ID_LEN);
        memcpy(buf + 38, f->gateway_id,  MESH_NODE_ID_LEN);
    }

    /* created_at_ms: big-endian uint64 */
    uint64_t ts = f->created_at_ms;
    buf[46] = (ts >> 56) & 0xFF;
    buf[47] = (ts >> 48) & 0xFF;
    buf[48] = (ts >> 40) & 0xFF;
    buf[49] = (ts >> 32) & 0xFF;
    buf[50] = (ts >> 24) & 0xFF;
    buf[51] = (ts >> 16) & 0xFF;
    buf[52] = (ts >>  8) & 0xFF;
    buf[53] = (ts >>  0) & 0xFF;

    /* payload_len: big-endian uint16 */
    buf[54] = (f->envelope_len >> 8) & 0xFF;
    buf[55] = (f->envelope_len >> 0) & 0xFF;
}

static void unpack_header(const uint8_t *buf, mesh_frame_t *f)
{
    f->version    = buf[0];
    f->msg_type   = buf[1];
    f->flags      = buf[2];
    f->ttl        = buf[3];
    f->hop_count  = buf[4];
    f->frag_index = (buf[5] >> 4) & 0x0F;
    f->frag_total = buf[5] & 0x0F;

    memcpy(f->packet_id,     buf + 6,  MESH_PACKET_ID_LEN);
    memcpy(f->originator_id, buf + 22, MESH_NODE_ID_LEN);
    memcpy(f->last_hop_id,   buf + 30, MESH_NODE_ID_LEN);
    memcpy(f->gateway_id,    buf + 38, MESH_NODE_ID_LEN);

    f->created_at_ms = ((uint64_t)buf[46] << 56) | ((uint64_t)buf[47] << 48) |
                       ((uint64_t)buf[48] << 40) | ((uint64_t)buf[49] << 32) |
                       ((uint64_t)buf[50] << 24) | ((uint64_t)buf[51] << 16) |
                       ((uint64_t)buf[52] <<  8) | ((uint64_t)buf[53]);

    f->envelope_len = ((uint16_t)buf[54] << 8) | buf[55];
}

int mesh_frame_encode(const mesh_frame_t *f, uint8_t *out, size_t out_max)
{
    size_t total = MESH_ROUTED_HEADER_LEN + f->envelope_len + MESH_SIG_LEN;

    if (total > out_max || total > MESH_MAX_FRAME_LENGTH) {
        return -1;
    }
    if (f->version != MESH_VERSION_ROUTED) {
        return -1;
    }

    pack_header(f, out, 0);
    memcpy(out + MESH_HEADER_LEN, f->dest_id, MESH_DEST_ID_LEN);
    memcpy(out + MESH_ROUTED_HEADER_LEN, f->envelope, f->envelope_len);
    memcpy(out + MESH_ROUTED_HEADER_LEN + f->envelope_len, f->signature, MESH_SIG_LEN);

    return (int)total;
}

int mesh_frame_decode(const uint8_t *data, size_t len, mesh_frame_t *f)
{
    if (len < MESH_ROUTED_HEADER_LEN + MESH_SIG_LEN) {
        return -1;
    }

    memset(f, 0, sizeof(*f));
    unpack_header(data, f);

    if (f->version != MESH_VERSION_ROUTED) {
        return -1;
    }

    size_t expected = MESH_ROUTED_HEADER_LEN + f->envelope_len + MESH_SIG_LEN;
    if (len != expected || len > MESH_MAX_FRAME_LENGTH) {
        return -1;
    }

    memcpy(f->dest_id, data + MESH_HEADER_LEN, MESH_DEST_ID_LEN);

    if (f->envelope_len > 0) {
        memcpy(f->envelope, data + MESH_ROUTED_HEADER_LEN, f->envelope_len);
    }

    memcpy(f->signature, data + MESH_ROUTED_HEADER_LEN + f->envelope_len, MESH_SIG_LEN);

    return 0;
}

int mesh_frame_signing_input(const mesh_frame_t *f, uint8_t *out, size_t out_max)
{
    size_t needed = MESH_ROUTED_HEADER_LEN + f->envelope_len;
    if (needed > out_max) {
        return -1;
    }

    pack_header(f, out, 1);
    memcpy(out + MESH_HEADER_LEN, f->dest_id, MESH_DEST_ID_LEN);
    memcpy(out + MESH_ROUTED_HEADER_LEN, f->envelope, f->envelope_len);

    return (int)needed;
}

void mesh_frame_aad(const mesh_frame_t *f, uint8_t aad[24])
{
    memcpy(aad,      f->packet_id,     MESH_PACKET_ID_LEN);
    memcpy(aad + 16, f->originator_id, MESH_NODE_ID_LEN);
}