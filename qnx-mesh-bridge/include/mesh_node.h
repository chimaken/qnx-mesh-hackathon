/*
 * mesh_node.h — Bridgewise Mesh Cloud node registration
 *
 * Registers this device as a mesh node so the Cloud can route frames for it
 * and seal replies back to its key. Without registration the Cloud refuses
 * the frame ("unknown device"): the frame's originator id must match a node
 * it knows, and its signature must verify against that node's public key.
 *
 * The registration request (POST /api/v1/nodes) carries:
 *   install_id      : stable id for this installation
 *   public_key      : PEM of the key that signs frames
 *   reply_public_key: PEM of the key the Cloud seals replies to
 *   timestamp       : milliseconds since the epoch
 *   proof           : ECDSA P-256 signature over
 *                      "bwmesh-node-register-v1\n{app_key}\n{install_id}\n{ts}\n{sha256(reply key DER)}"
 *
 * The reply carries the node id (8 bytes hex), the organisation's dest_id,
 * the Cloud's keys and the signers it trusts.
 */

#ifndef MESH_NODE_H
#define MESH_NODE_H

#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/* What the Cloud returns after a successful registration. */
typedef struct {
    char node_id[17];        /* 8 bytes hex */
    char dest_id[17];        /* organisation routing id, 8 bytes hex */
    char cloud_public_key[4096];  /* PEM, may be empty */
} mesh_node_info_t;

/*
 * Register with the Cloud.
 *
 *   app_key    : the app's key from the portal (public, ships in the app)
 *   base_url   : the Cloud URL, e.g. "https://mesh.lorapay.io"
 *   install_id : stable id for this installation
 *   sign_pem   : PEM of the private key that signs frames
 *   reply_pem  : PEM of the public key the Cloud seals replies to
 *   package_name : the app/package the Cloud has registered for this app key
 *                  (the Cloud refuses a package it does not know)
 *
 * Returns 0 on success and fills *out. Returns -1 on failure and prints the
 * reason to stderr.
 */
int mesh_node_register(const char *app_key,
                       const char *base_url,
                       const char *install_id,
                       const char *sign_pem,
                       const char *reply_pem,
                       const char *package_name,
                       mesh_node_info_t *out);

/* Parse "8 bytes hex" into 8 bytes. Returns 0 on success. */
int mesh_node_parse_hex8(const char *hex, uint8_t out[8]);

#ifdef __cplusplus
}
#endif

#endif /* MESH_NODE_H */
