/*
 * mesh_pq.h — Post-quantum hybrid encryption layer for Bridgewise Mesh frames
 *
 * Adds ML-KEM-768 (FIPS 203) key encapsulation as an inner encryption layer
 * inside the standard ECIES envelope. This protects against "harvest now,
 * decrypt later" attacks on QNX devices with 10-20 year lifespans.
 *
 * Wire format of a PQ-sealed payload:
 *   pq_magic(4) || mlkem_ciphertext(1088) || nonce(12) || aes_gcm_ct(variable)
 *
 * The outer mesh envelope still uses ECDH P-256 + HKDF + AES-256-GCM as
 * specified by the v2 protocol. This module only transforms the plaintext
 * before it enters mesh_seal(), so relay compatibility is preserved.
 *
 * Requires liboqs (https://github.com/open-quantum-safe/liboqs).
 * Compile with -DMESH_PQ_ENABLED and link -loqs.
 */

#ifndef MESH_PQ_H
#define MESH_PQ_H

#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Magic bytes identifying a PQ-sealed payload (avoids accidental misparse) */
#define MESH_PQ_MAGIC 0x50514D48  /* "PQMH" in big-endian */

/* ML-KEM-768 constants from FIPS 203 */
#define MESH_PQ_MLKEM768_PK_LEN    1184
#define MESH_PQ_MLKEM768_CT_LEN    1088
#define MESH_PQ_MLKEM768_SK_LEN    2400
#define MESH_PQ_SHARED_SECRET_LEN  32

/* Fixed overhead added by PQ sealing (magic + KEM ciphertext + nonce + GCM tag) */
#define MESH_PQ_OVERHEAD (4 + MESH_PQ_MLKEM768_CT_LEN + 12 + 16)

/* Opaque key handles */
typedef struct mesh_pq_keypair mesh_pq_keypair_t;

/*
 * Generate an ML-KEM-768 keypair.
 * Returns NULL on failure or if PQ support is not compiled in.
 */
mesh_pq_keypair_t *mesh_pq_keygen(void);

/*
 * Load an ML-KEM-768 secret key from raw bytes.
 * sk must be exactly MESH_PQ_MLKEM768_SK_LEN bytes.
 */
mesh_pq_keypair_t *mesh_pq_load_sk(const uint8_t *sk, size_t sk_len);

void mesh_pq_free(mesh_pq_keypair_t *kp);

/*
 * Extract the public key (encapsulation key) as raw bytes.
 * out must be at least MESH_PQ_MLKEM768_PK_LEN bytes.
 * Returns 0 on success, -1 on error.
 */
int mesh_pq_pubkey(const mesh_pq_keypair_t *kp, uint8_t *out, size_t out_max);

/*
 * Extract the secret key (decapsulation key) as raw bytes.
 * out must be at least MESH_PQ_MLKEM768_SK_LEN bytes.
 * Returns 0 on success, -1 on error or if PQ not compiled in.
 */
int mesh_pq_export_sk(const mesh_pq_keypair_t *kp, uint8_t *out, size_t out_max);

/*
 * Seal plaintext with hybrid PQ + symmetric encryption:
 *   1. ML-KEM-768 encapsulate to recipient's public key → shared_secret + ciphertext
 *   2. HKDF-SHA256(salt=NULL, info="bwmesh-pq-v1", ikm=shared_secret) → 32-byte AES key
 *   3. AES-256-GCM encrypt(plaintext, nonce, aad=NULL)
 *
 * Output layout: pq_magic(4) || kem_ct(1088) || nonce(12) || gcm_ct+tag(variable)
 *
 * Returns total sealed length, or -1 on error.
 */
int mesh_pq_seal(const uint8_t *plaintext, size_t pt_len,
                 const uint8_t *recipient_pk, size_t pk_len,
                 uint8_t *out, size_t out_max);

/*
 * Open a PQ-sealed payload:
 *   1. Verify magic bytes
 *   2. ML-KEM-768 decapsulate → shared_secret
 *   3. Derive AES key via HKDF
 *   4. AES-256-GCM decrypt
 *
 * Returns plaintext length, or -1 on error (bad magic, decap failure, auth failure).
 */
int mesh_pq_open(const uint8_t *sealed, size_t sealed_len,
                 const mesh_pq_keypair_t *recipient,
                 uint8_t *plaintext_out, size_t pt_max);

/*
 * Check if PQ support was compiled in.
 * Returns 1 if available, 0 otherwise.
 */
int mesh_pq_available(void);

#ifdef __cplusplus
}
#endif

#endif /* MESH_PQ_H */
