/*
 * mesh_crypto.h — ECIES envelope seal/open and ECDSA P-256 signing for Bridgewise Mesh v2
 *
 * Uses OpenSSL 3.x for:
 *   - ECDH P-256 key agreement
 *   - HKDF-SHA256 key derivation
 *   - AES-256-GCM authenticated encryption
 *   - ECDSA P-256 signing with low-S normalization
 */

#ifndef MESH_CRYPTO_H
#define MESH_CRYPTO_H

#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Opaque key handles (wraps OpenSSL EVP_PKEY) */
typedef struct mesh_keypair mesh_keypair_t;

/*
 * Load a PEM-encoded EC private key. Returns NULL on failure.
 */
mesh_keypair_t *mesh_keypair_load_pem(const char *pem, size_t pem_len);

/*
 * Generate a new ephemeral P-256 keypair.
 */
mesh_keypair_t *mesh_keypair_generate(void);

void mesh_keypair_free(mesh_keypair_t *kp);

/*
 * Get the compressed public key (33 bytes, X9.62).
 * Returns 0 on success, -1 on error.
 */
int mesh_keypair_compressed_pubkey(const mesh_keypair_t *kp, uint8_t out[33]);

/*
 * Seal plaintext into an envelope using ECIES:
 *   ECDH(ephemeral_private, recipient_public)
 *   → HKDF-SHA256(salt=packet_id, info=hkdf_info, 32 bytes)
 *   → AES-256-GCM(nonce, plaintext, aad)
 *
 * Envelope layout: compressed_ephemeral_pub(33) + nonce(12) + ciphertext+tag(variable)
 *
 * Returns envelope length, or -1 on error.
 */
int mesh_seal(const uint8_t *plaintext, size_t pt_len,
              const mesh_keypair_t *recipient_pub,
              const mesh_keypair_t *ephemeral_priv,
              const uint8_t packet_id[16],
              const uint8_t *aad, size_t aad_len,
              const uint8_t nonce[12],
              const char *hkdf_info,
              uint8_t *envelope_out, size_t env_max);

/*
 * Open an envelope: extract ephemeral pubkey, derive shared secret, decrypt.
 * Returns plaintext length, or -1 on error.
 */
int mesh_open(const uint8_t *envelope, size_t env_len,
              const mesh_keypair_t *recipient_priv,
              const uint8_t packet_id[16],
              const uint8_t *aad, size_t aad_len,
              const char *hkdf_info,
              uint8_t *plaintext_out, size_t pt_max);

/*
 * Sign data with ECDSA P-256, producing raw r||s (64 bytes) with low-S normalization.
 * Returns 0 on success, -1 on error.
 */
int mesh_sign(const mesh_keypair_t *privkey,
              const uint8_t *data, size_t data_len,
              uint8_t sig_out[64]);

/*
 * Verify an ECDSA P-256 signature (raw r||s, 64 bytes).
 * Returns 0 if valid, -1 if invalid or error.
 */
int mesh_verify(const mesh_keypair_t *pubkey,
                const uint8_t *data, size_t data_len,
                const uint8_t sig[64]);

#ifdef __cplusplus
}
#endif

#endif /* MESH_CRYPTO_H */
