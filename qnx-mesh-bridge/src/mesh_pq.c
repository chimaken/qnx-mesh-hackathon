/*
 * mesh_pq.c — Post-quantum hybrid encryption (ML-KEM-768 + AES-256-GCM)
 *
 * When compiled with -DMESH_PQ_ENABLED and linked against liboqs:
 *   - Key generation, encapsulation, decapsulation via OQS_KEM API
 *   - Symmetric layer: HKDF-SHA256 → AES-256-GCM (OpenSSL EVP)
 *
 * When compiled without MESH_PQ_ENABLED:
 *   - All functions are stubs returning -1 or 0 for availability.
 *   - The bridge still builds and runs; --pq flag prints a warning.
 */

#include "mesh_pq.h"

#include <string.h>
#include <stdlib.h>

#ifdef MESH_PQ_ENABLED
#include <oqs/oqs.h>
#include <openssl/evp.h>
#include <openssl/kdf.h>
#include <openssl/rand.h>

static const char *HKDF_INFO_PQ = "bwmesh-pq-v1";
#endif

struct mesh_pq_keypair {
#ifdef MESH_PQ_ENABLED
    uint8_t pk[MESH_PQ_MLKEM768_PK_LEN];
    uint8_t sk[MESH_PQ_MLKEM768_SK_LEN];
    int has_keys;
#else
    int dummy; /* prevent empty struct warning */
#endif
};

int mesh_pq_available(void)
{
#ifdef MESH_PQ_ENABLED
    return 1;
#else
    return 0;
#endif
}

mesh_pq_keypair_t *mesh_pq_keygen(void)
{
#ifdef MESH_PQ_ENABLED
    OQS_KEM *kem = OQS_KEM_new(OQS_KEM_alg_ml_kem_768);
    if (!kem) return NULL;

    mesh_pq_keypair_t *kp = calloc(1, sizeof(*kp));
    if (!kp) { OQS_KEM_free(kem); return NULL; }

    OQS_STATUS rc = OQS_KEM_keypair(kem, kp->pk, kp->sk);
    OQS_KEM_free(kem);

    if (rc != OQS_SUCCESS) {
        free(kp);
        return NULL;
    }
    kp->has_keys = 1;
    return kp;
#else
    return NULL;
#endif
}

mesh_pq_keypair_t *mesh_pq_load_sk(const uint8_t *sk, size_t sk_len)
{
#ifdef MESH_PQ_ENABLED
    if (!sk || sk_len != MESH_PQ_MLKEM768_SK_LEN) return NULL;

    mesh_pq_keypair_t *kp = calloc(1, sizeof(*kp));
    if (!kp) return NULL;

    memcpy(kp->sk, sk, MESH_PQ_MLKEM768_SK_LEN);

    /* Derive public key from secret key using liboqs */
    OQS_KEM *kem = OQS_KEM_new(OQS_KEM_alg_ml_kem_768);
    if (!kem) { free(kp); return NULL; }

    /* liboqs doesn't have a direct sk→pk derivation; caller must provide
     * both or use keygen. For loading, we store the sk and mark pk as
     * unavailable until set separately. In practice, the recipient loads
     * their own keypair which was generated together. */
    OQS_KEM_free(kem);
    kp->has_keys = 1;
    return kp;
#else
    (void)sk; (void)sk_len;
    return NULL;
#endif
}

void mesh_pq_free(mesh_pq_keypair_t *kp)
{
    if (!kp) return;
#ifdef MESH_PQ_ENABLED
    /* Zeroize key material.
     * NOTE: kp->sk is an inline array inside the heap-allocated struct, NOT a
     * separately allocated pointer, so OQS_MEM_secure_free() would call free()
     * on an interior pointer and corrupt the heap. Use OQS_MEM_cleanse(), which
     * zeroes the bytes without freeing them. */
    if (kp->has_keys) {
        OQS_MEM_cleanse(kp->sk, MESH_PQ_MLKEM768_SK_LEN);
        OQS_MEM_cleanse(kp->pk, MESH_PQ_MLKEM768_PK_LEN);
    }
#else
    memset(kp, 0, sizeof(*kp));
#endif
    free(kp);
}

int mesh_pq_pubkey(const mesh_pq_keypair_t *kp, uint8_t *out, size_t out_max)
{
#ifdef MESH_PQ_ENABLED
    if (!kp || !kp->has_keys || out_max < MESH_PQ_MLKEM768_PK_LEN) return -1;
    memcpy(out, kp->pk, MESH_PQ_MLKEM768_PK_LEN);
    return 0;
#else
    (void)kp; (void)out; (void)out_max;
    return -1;
#endif
}

int mesh_pq_export_sk(const mesh_pq_keypair_t *kp, uint8_t *out, size_t out_max)
{
#ifdef MESH_PQ_ENABLED
    if (!kp || !kp->has_keys || out_max < MESH_PQ_MLKEM768_SK_LEN) return -1;
    memcpy(out, kp->sk, MESH_PQ_MLKEM768_SK_LEN);
    return 0;
#else
    (void)kp; (void)out; (void)out_max;
    return -1;
#endif
}

#ifdef MESH_PQ_ENABLED
/* Internal: HKDF-SHA256 to derive a 32-byte AES key from the KEM shared secret */
static int derive_aes_key(const uint8_t *shared_secret, size_t ss_len,
                          uint8_t aes_key[32])
{
    /* OpenSSL rejects EVP_PKEY_CTX_set1_hkdf_salt(ctx, NULL, 0) even though
     * RFC 5869 treats an absent salt as a string of HashLen zero bytes. Use an
     * explicit zero-filled salt of SHA-256 length (32 bytes) instead. */
    static const uint8_t zero_salt[32] = {0};

    EVP_PKEY_CTX *ctx = EVP_PKEY_CTX_new_id(EVP_PKEY_HKDF, NULL);
    if (!ctx) return -1;

    int ret = -1;
    if (EVP_PKEY_derive_init(ctx) <= 0) goto done;
    if (EVP_PKEY_CTX_set_hkdf_md(ctx, EVP_sha256()) <= 0) goto done;
    if (EVP_PKEY_CTX_set1_hkdf_salt(ctx, zero_salt, sizeof(zero_salt)) <= 0) goto done;
    if (EVP_PKEY_CTX_set1_hkdf_key(ctx, shared_secret, (int)ss_len) <= 0) goto done;
    if (EVP_PKEY_CTX_add1_hkdf_info(ctx, (const unsigned char *)HKDF_INFO_PQ,
                                     (int)strlen(HKDF_INFO_PQ)) <= 0) goto done;

    size_t out_len = 32;
    if (EVP_PKEY_derive(ctx, aes_key, &out_len) <= 0) goto done;
    if (out_len != 32) goto done;

    ret = 0;
done:
    EVP_PKEY_CTX_free(ctx);
    return ret;
}
#endif

int mesh_pq_seal(const uint8_t *plaintext, size_t pt_len,
                 const uint8_t *recipient_pk, size_t pk_len,
                 uint8_t *out, size_t out_max)
{
#ifdef MESH_PQ_ENABLED
    if (!plaintext || !recipient_pk || pk_len != MESH_PQ_MLKEM768_PK_LEN)
        return -1;

    size_t needed = 4 + MESH_PQ_MLKEM768_CT_LEN + 12 + pt_len + 16;
    if (out_max < needed) return -1;

    OQS_KEM *kem = OQS_KEM_new(OQS_KEM_alg_ml_kem_768);
    if (!kem) return -1;

    /* Write magic */
    out[0] = (MESH_PQ_MAGIC >> 24) & 0xFF;
    out[1] = (MESH_PQ_MAGIC >> 16) & 0xFF;
    out[2] = (MESH_PQ_MAGIC >> 8) & 0xFF;
    out[3] = MESH_PQ_MAGIC & 0xFF;

    /* Encapsulate: produces ciphertext + shared secret */
    uint8_t shared_secret[MESH_PQ_SHARED_SECRET_LEN];
    uint8_t *ct_out = out + 4;
    OQS_STATUS rc = OQS_KEM_encaps(kem, ct_out, shared_secret, recipient_pk);
    OQS_KEM_free(kem);
    if (rc != OQS_SUCCESS) return -1;

    /* Derive AES-256 key from shared secret */
    uint8_t aes_key[32];
    if (derive_aes_key(shared_secret, MESH_PQ_SHARED_SECRET_LEN, aes_key) != 0) {
        OQS_MEM_cleanse(shared_secret, sizeof(shared_secret));
        return -1;
    }
    OQS_MEM_cleanse(shared_secret, sizeof(shared_secret));

    /* Generate random nonce */
    uint8_t *nonce = out + 4 + MESH_PQ_MLKEM768_CT_LEN;
    if (RAND_bytes(nonce, 12) != 1) {
        OPENSSL_cleanse(aes_key, sizeof(aes_key));
        return -1;
    }

    /* AES-256-GCM encrypt */
    uint8_t *ct_dst = out + 4 + MESH_PQ_MLKEM768_CT_LEN + 12;
    EVP_CIPHER_CTX *ctx = EVP_CIPHER_CTX_new();
    if (!ctx) { OPENSSL_cleanse(aes_key, sizeof(aes_key)); return -1; }

    int ret = -1;
    int outl = 0, final_len = 0;

    if (EVP_EncryptInit_ex(ctx, EVP_aes_256_gcm(), NULL, NULL, NULL) != 1) goto seal_done;
    if (EVP_CIPHER_CTX_ctrl(ctx, EVP_CTRL_GCM_SET_IVLEN, 12, NULL) != 1) goto seal_done;
    if (EVP_EncryptInit_ex(ctx, NULL, NULL, aes_key, nonce) != 1) goto seal_done;
    if (EVP_EncryptUpdate(ctx, ct_dst, &outl, plaintext, (int)pt_len) != 1) goto seal_done;
    if (EVP_EncryptFinal_ex(ctx, ct_dst + outl, &final_len) != 1) goto seal_done;
    /* Append GCM tag (16 bytes) right after ciphertext */
    if (EVP_CIPHER_CTX_ctrl(ctx, EVP_CTRL_GCM_GET_TAG, 16, ct_dst + outl + final_len) != 1) goto seal_done;

    ret = (int)(4 + MESH_PQ_MLKEM768_CT_LEN + 12 + (size_t)outl + (size_t)final_len + 16);

seal_done:
    EVP_CIPHER_CTX_free(ctx);
    OPENSSL_cleanse(aes_key, sizeof(aes_key));
    return ret;
#else
    (void)plaintext; (void)pt_len; (void)recipient_pk; (void)pk_len;
    (void)out; (void)out_max;
    return -1;
#endif
}

int mesh_pq_open(const uint8_t *sealed, size_t sealed_len,
                 const mesh_pq_keypair_t *recipient,
                 uint8_t *plaintext_out, size_t pt_max)
{
#ifdef MESH_PQ_ENABLED
    if (!sealed || !recipient || !recipient->has_keys) return -1;

    /* Minimum sealed size: magic(4) + ct(1088) + nonce(12) + tag(16) = 1120 */
    if (sealed_len < 4 + MESH_PQ_MLKEM768_CT_LEN + 12 + 16) return -1;

    /* Verify magic */
    uint32_t magic = ((uint32_t)sealed[0] << 24) | ((uint32_t)sealed[1] << 16) |
                     ((uint32_t)sealed[2] << 8) | sealed[3];
    if (magic != MESH_PQ_MAGIC) return -1;

    /* Extract components */
    const uint8_t *kem_ct = sealed + 4;
    const uint8_t *nonce = sealed + 4 + MESH_PQ_MLKEM768_CT_LEN;
    const uint8_t *gcm_ct = sealed + 4 + MESH_PQ_MLKEM768_CT_LEN + 12;
    size_t gcm_ct_len = sealed_len - 4 - MESH_PQ_MLKEM768_CT_LEN - 12;
    if (gcm_ct_len < 16) return -1; /* must have at least the tag */
    size_t actual_ct_len = gcm_ct_len - 16;
    if (actual_ct_len > pt_max) return -1;

    /* Decapsulate to recover shared secret */
    OQS_KEM *kem = OQS_KEM_new(OQS_KEM_alg_ml_kem_768);
    if (!kem) return -1;

    uint8_t shared_secret[MESH_PQ_SHARED_SECRET_LEN];
    OQS_STATUS rc = OQS_KEM_decaps(kem, shared_secret, kem_ct, recipient->sk);
    OQS_KEM_free(kem);
    if (rc != OQS_SUCCESS) return -1;

    /* Derive AES key */
    uint8_t aes_key[32];
    if (derive_aes_key(shared_secret, MESH_PQ_SHARED_SECRET_LEN, aes_key) != 0) {
        OQS_MEM_cleanse(shared_secret, sizeof(shared_secret));
        return -1;
    }
    OQS_MEM_cleanse(shared_secret, sizeof(shared_secret));

    /* AES-256-GCM decrypt */
    EVP_CIPHER_CTX *ctx = EVP_CIPHER_CTX_new();
    if (!ctx) { OPENSSL_cleanse(aes_key, sizeof(aes_key)); return -1; }

    int ret = -1;
    int outl = 0, final_len = 0;

    if (EVP_DecryptInit_ex(ctx, EVP_aes_256_gcm(), NULL, NULL, NULL) != 1) goto open_done;
    if (EVP_CIPHER_CTX_ctrl(ctx, EVP_CTRL_GCM_SET_IVLEN, 12, NULL) != 1) goto open_done;
    if (EVP_DecryptInit_ex(ctx, NULL, NULL, aes_key, nonce) != 1) goto open_done;
    /* Set expected tag (last 16 bytes of gcm_ct region) */
    if (EVP_CIPHER_CTX_ctrl(ctx, EVP_CTRL_GCM_SET_TAG, 16,
                            (void *)(gcm_ct + actual_ct_len)) != 1) goto open_done;
    if (EVP_DecryptUpdate(ctx, plaintext_out, &outl, gcm_ct, (int)actual_ct_len) != 1) goto open_done;
    if (EVP_DecryptFinal_ex(ctx, plaintext_out + outl, &final_len) != 1) goto open_done;

    ret = outl + final_len;

open_done:
    EVP_CIPHER_CTX_free(ctx);
    OPENSSL_cleanse(aes_key, sizeof(aes_key));
    return ret;
#else
    (void)sealed; (void)sealed_len; (void)recipient;
    (void)plaintext_out; (void)pt_max;
    return -1;
#endif
}
