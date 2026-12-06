/*
 * mesh_crypto.c — OpenSSL-based ECIES seal/open and ECDSA P-256 low-S signing
 *
 * Matches Python reference: lorapay_mesh_v1.py seal(), open_envelope(), raw_sign(), raw_verify()
 */

#include "mesh_crypto.h"
#include "mesh_frame.h"

#include <openssl/evp.h>
#include <openssl/ec.h>
#include <openssl/core_names.h>
#include <openssl/kdf.h>
#include <openssl/bn.h>
#include <openssl/rand.h>
#include <openssl/pem.h>
#include <openssl/bio.h>
#include <string.h>
#include <stdlib.h>

struct mesh_keypair {
    EVP_PKEY *pkey;
};

mesh_keypair_t *mesh_keypair_load_pem(const char *pem, size_t pem_len)
{
    mesh_keypair_t *kp = calloc(1, sizeof(*kp));
    if (!kp) return NULL;

    BIO *bio = BIO_new_mem_buf(pem, (int)pem_len);
    if (!bio) { free(kp); return NULL; }

    /* Try private key first, fall back to public */
    kp->pkey = PEM_read_bio_PrivateKey(bio, NULL, NULL, NULL);
    if (!kp->pkey) {
        BIO_free(bio);
        bio = BIO_new_mem_buf(pem, (int)pem_len);
        kp->pkey = PEM_read_bio_PUBKEY(bio, NULL, NULL, NULL);
    }
    BIO_free(bio);

    if (!kp->pkey) {
        free(kp);
        return NULL;
    }
    return kp;
}

mesh_keypair_t *mesh_keypair_generate(void)
{
    mesh_keypair_t *kp = calloc(1, sizeof(*kp));
    if (!kp) return NULL;

    EVP_PKEY_CTX *ctx = EVP_PKEY_CTX_new_id(EVP_PKEY_EC, NULL);
    if (!ctx) { free(kp); return NULL; }

    if (EVP_PKEY_keygen_init(ctx) <= 0 ||
        EVP_PKEY_CTX_set_ec_paramgen_curve_nid(ctx, NID_X9_62_prime256v1) <= 0 ||
        EVP_PKEY_keygen(ctx, &kp->pkey) <= 0) {
        EVP_PKEY_CTX_free(ctx);
        free(kp);
        return NULL;
    }
    EVP_PKEY_CTX_free(ctx);
    return kp;
}

void mesh_keypair_free(mesh_keypair_t *kp)
{
    if (kp) {
        EVP_PKEY_free(kp->pkey);
        free(kp);
    }
}

int mesh_keypair_compressed_pubkey(const mesh_keypair_t *kp, uint8_t out[33])
{
    size_t len = 33;
    if (EVP_PKEY_get_octet_string_param(kp->pkey, OSSL_PKEY_PARAM_PUB_KEY,
                                         out, 33, &len) != 1) {
        /* Fallback: use i2d */
        unsigned char *buf = NULL;
        int blen = i2d_PublicKey(kp->pkey, &buf);
        if (blen <= 0 || !buf) return -1;
        /* For P-256 compressed, we need the X9.62 form */
        OPENSSL_free(buf);

        /* Use EVP_PKEY_get_bn_param to extract X, then compress manually */
        BIGNUM *x = NULL, *y = NULL;
        EVP_PKEY_get_bn_param(kp->pkey, OSSL_PKEY_PARAM_EC_PUB_X, &x);
        EVP_PKEY_get_bn_param(kp->pkey, OSSL_PKEY_PARAM_EC_PUB_Y, &y);
        if (!x || !y) { BN_free(x); BN_free(y); return -1; }

        out[0] = BN_is_odd(y) ? 0x03 : 0x02;
        int xlen = BN_num_bytes(x);
        memset(out + 1, 0, 32 - xlen);
        BN_bn2bin(x, out + 1 + (32 - xlen));

        BN_free(x);
        BN_free(y);
        return 0;
    }
    return (len == 33) ? 0 : -1;
}

/* HKDF-SHA256 derive: salt=packet_id(16), info=hkdf_info, output=32 bytes */
static int derive_key(const uint8_t *shared_secret, size_t ss_len,
                      const uint8_t packet_id[16],
                      const char *hkdf_info,
                      uint8_t key_out[32])
{
    EVP_PKEY_CTX *ctx = EVP_PKEY_CTX_new_id(EVP_PKEY_HKDF, NULL);
    if (!ctx) return -1;

    int ret = -1;
    size_t out_len = 32;

    if (EVP_PKEY_derive_init(ctx) <= 0) goto done;
    if (EVP_PKEY_CTX_set_hkdf_md(ctx, EVP_sha256()) <= 0) goto done;
    if (EVP_PKEY_CTX_set1_hkdf_salt(ctx, packet_id, 16) <= 0) goto done;
    if (EVP_PKEY_CTX_set1_hkdf_key(ctx, shared_secret, (int)ss_len) <= 0) goto done;
    if (EVP_PKEY_CTX_add1_hkdf_info(ctx, (const unsigned char *)hkdf_info,
                                     (int)strlen(hkdf_info)) <= 0) goto done;
    if (EVP_PKEY_derive(ctx, key_out, &out_len) <= 0) goto done;

    ret = 0;
done:
    EVP_PKEY_CTX_free(ctx);
    return ret;
}

/* ECDH shared secret */
static int ecdh_shared(const mesh_keypair_t *priv, const mesh_keypair_t *pub,
                       uint8_t *secret, size_t *secret_len)
{
    EVP_PKEY_CTX *ctx = EVP_PKEY_CTX_new(priv->pkey, NULL);
    if (!ctx) return -1;

    int ret = -1;
    if (EVP_PKEY_derive_init(ctx) <= 0) goto done;
    if (EVP_PKEY_derive_set_peer(ctx, pub->pkey) <= 0) goto done;

    /* Get required length */
    if (EVP_PKEY_derive(ctx, NULL, secret_len) <= 0) goto done;
    if (*secret_len > 64) goto done;
    if (EVP_PKEY_derive(ctx, secret, secret_len) <= 0) goto done;

    ret = 0;
done:
    EVP_PKEY_CTX_free(ctx);
    return ret;
}

int mesh_seal(const uint8_t *plaintext, size_t pt_len,
              const mesh_keypair_t *recipient_pub,
              const mesh_keypair_t *ephemeral_priv,
              const uint8_t packet_id[16],
              const uint8_t *aad, size_t aad_len,
              const uint8_t nonce[12],
              const char *hkdf_info,
              uint8_t *envelope_out, size_t env_max)
{
    /* 0. Bounds check: envelope = eph_pub(33) + nonce(12) + ciphertext + tag(16).
     *    Without this, a large plaintext overflows envelope_out. */
    if (!plaintext || !envelope_out ||
        env_max < 33 + MESH_NONCE_LEN + pt_len + MESH_GCM_TAG_LEN) {
        return -1;
    }

    /* 1. Compressed ephemeral public key (33 bytes) */
    if (mesh_keypair_compressed_pubkey(ephemeral_priv, envelope_out) != 0)
        return -1;

    /* 2. ECDH shared secret */
    uint8_t shared[64];
    size_t shared_len = sizeof(shared);
    if (ecdh_shared(ephemeral_priv, recipient_pub, shared, &shared_len) != 0)
        return -1;

    /* 3. HKDF → AES-256 key */
    uint8_t aes_key[32];
    if (derive_key(shared, shared_len, packet_id, hkdf_info, aes_key) != 0)
        return -1;

    /* 4. Nonce into envelope */
    memcpy(envelope_out + 33, nonce, MESH_NONCE_LEN);

    /* 5. AES-256-GCM encrypt */
    EVP_CIPHER_CTX *ctx = EVP_CIPHER_CTX_new();
    if (!ctx) return -1;

    int ret = -1;
    int outlen = 0, tmplen = 0;
    uint8_t *ct = envelope_out + 33 + MESH_NONCE_LEN;

    if (EVP_EncryptInit_ex(ctx, EVP_aes_256_gcm(), NULL, NULL, NULL) != 1) goto seal_done;
    if (EVP_CIPHER_CTX_ctrl(ctx, EVP_CTRL_GCM_SET_IVLEN, MESH_NONCE_LEN, NULL) != 1) goto seal_done;
    if (EVP_EncryptInit_ex(ctx, NULL, NULL, aes_key, nonce) != 1) goto seal_done;

    /* AAD */
    if (aad_len > 0 && aad) {
        if (EVP_EncryptUpdate(ctx, NULL, &outlen, aad, (int)aad_len) != 1) goto seal_done;
    }

    /* Plaintext → ciphertext */
    if (EVP_EncryptUpdate(ctx, ct, &outlen, plaintext, (int)pt_len) != 1) goto seal_done;

    if (EVP_EncryptFinal_ex(ctx, ct + outlen, &tmplen) != 1) goto seal_done;
    outlen += tmplen;

    /* Append GCM tag (16 bytes) */
    if (EVP_CIPHER_CTX_ctrl(ctx, EVP_CTRL_GCM_GET_TAG, MESH_GCM_TAG_LEN, ct + outlen) != 1)
        goto seal_done;

    ret = 33 + MESH_NONCE_LEN + outlen + MESH_GCM_TAG_LEN;

seal_done:
    EVP_CIPHER_CTX_free(ctx);
    OPENSSL_cleanse(aes_key, sizeof(aes_key));
    OPENSSL_cleanse(shared, sizeof(shared));
    return ret;
}

int mesh_open(const uint8_t *envelope, size_t env_len,
              const mesh_keypair_t *recipient_priv,
              const uint8_t packet_id[16],
              const uint8_t *aad, size_t aad_len,
              const char *hkdf_info,
              uint8_t *plaintext_out, size_t pt_max)
{
    if (env_len < 33 + MESH_NONCE_LEN + MESH_GCM_TAG_LEN)
        return -1;

    /* 1. Extract ephemeral compressed pubkey and reconstruct */
    const uint8_t *ephem_compressed = envelope;
    const uint8_t *nonce = envelope + 33;
    const uint8_t *ct = envelope + 33 + MESH_NONCE_LEN;
    size_t ct_len = env_len - 33 - MESH_NONCE_LEN - MESH_GCM_TAG_LEN;
    const uint8_t *tag = envelope + env_len - MESH_GCM_TAG_LEN;

    /* Reconstruct ephemeral public key from compressed point */
    EVP_PKEY *ephem_pkey = NULL;
    OSSL_PARAM params[3];
    params[0] = OSSL_PARAM_construct_utf8_string(OSSL_PKEY_PARAM_GROUP_NAME,
                                                   (char *)"prime256v1", 0);
    params[1] = OSSL_PARAM_construct_octet_string(OSSL_PKEY_PARAM_PUB_KEY,
                                                    (void *)ephem_compressed, 33);
    params[2] = OSSL_PARAM_construct_end();

    EVP_PKEY_CTX *pctx = EVP_PKEY_CTX_new_from_name(NULL, "EC", NULL);
    if (!pctx) return -1;
    if (EVP_PKEY_fromdata_init(pctx) <= 0 ||
        EVP_PKEY_fromdata(pctx, &ephem_pkey, EVP_PKEY_PUBLIC_KEY, params) <= 0) {
        EVP_PKEY_CTX_free(pctx);
        return -1;
    }
    EVP_PKEY_CTX_free(pctx);

    /* Wrap in mesh_keypair_t for ecdh_shared */
    mesh_keypair_t eph_kp = { .pkey = ephem_pkey };

    /* 2. ECDH */
    uint8_t shared[64];
    size_t shared_len = sizeof(shared);
    if (ecdh_shared(recipient_priv, &eph_kp, shared, &shared_len) != 0) {
        EVP_PKEY_free(ephem_pkey);
        return -1;
    }
    EVP_PKEY_free(ephem_pkey);

    /* 3. HKDF → AES key */
    uint8_t aes_key[32];
    if (derive_key(shared, shared_len, packet_id, hkdf_info, aes_key) != 0)
        return -1;

    /* 4. AES-256-GCM decrypt */
    EVP_CIPHER_CTX *ctx = EVP_CIPHER_CTX_new();
    if (!ctx) return -1;

    int ret = -1;
    int outlen = 0, tmplen = 0;

    if (EVP_DecryptInit_ex(ctx, EVP_aes_256_gcm(), NULL, NULL, NULL) != 1) goto open_done;
    if (EVP_CIPHER_CTX_ctrl(ctx, EVP_CTRL_GCM_SET_IVLEN, MESH_NONCE_LEN, NULL) != 1) goto open_done;
    if (EVP_DecryptInit_ex(ctx, NULL, NULL, aes_key, nonce) != 1) goto open_done;

    if (aad_len > 0 && aad) {
        if (EVP_DecryptUpdate(ctx, NULL, &outlen, aad, (int)aad_len) != 1) goto open_done;
    }

    if (EVP_DecryptUpdate(ctx, plaintext_out, &outlen, ct, (int)ct_len) != 1) goto open_done;

    /* Set expected tag */
    if (EVP_CIPHER_CTX_ctrl(ctx, EVP_CTRL_GCM_SET_TAG, MESH_GCM_TAG_LEN, (void *)tag) != 1)
        goto open_done;

    if (EVP_DecryptFinal_ex(ctx, plaintext_out + outlen, &tmplen) != 1) goto open_done;
    outlen += tmplen;

    if ((size_t)outlen > pt_max) goto open_done;
    ret = outlen;

open_done:
    EVP_CIPHER_CTX_free(ctx);
    OPENSSL_cleanse(aes_key, sizeof(aes_key));
    OPENSSL_cleanse(shared, sizeof(shared));
    return ret;
}

int mesh_sign(const mesh_keypair_t *privkey,
              const uint8_t *data, size_t data_len,
              uint8_t sig_out[64])
{
    if (!privkey || !privkey->pkey || !data || !sig_out) return -1;

    EVP_MD_CTX *mdctx = EVP_MD_CTX_new();
    if (!mdctx) return -1;

    int ret = -1;
    uint8_t der_sig[128];
    size_t der_len = sizeof(der_sig);

    if (EVP_DigestSignInit(mdctx, NULL, EVP_sha256(), NULL, privkey->pkey) != 1) goto sign_done;
    if (EVP_DigestSign(mdctx, der_sig, &der_len, data, data_len) != 1) goto sign_done;

    /* Decode DER signature to raw r||s */
    const unsigned char *p = der_sig;
    ECDSA_SIG *ecsig = d2i_ECDSA_SIG(NULL, &p, (long)der_len);
    if (!ecsig) goto sign_done;

    const BIGNUM *r = NULL, *s = NULL;
    ECDSA_SIG_get0(ecsig, &r, &s);

    /* Low-S normalization: if s > N/2, s = N - s */
    BIGNUM *n = NULL, *half_n = NULL, *s_norm = NULL;
    BN_hex2bn(&n, "FFFFFFFF00000000FFFFFFFFFFFFFFFFBCE6FAADA7179E84F3B9CAC2FC632551");
    half_n = BN_new();
    BN_rshift1(half_n, n);
    s_norm = BN_dup(s);

    if (BN_cmp(s_norm, half_n) > 0) {
        BN_sub(s_norm, n, s_norm);
    }

    /* Write r||s as 32+32 big-endian bytes */
    memset(sig_out, 0, 64);
    int r_bytes = BN_num_bytes(r);
    int s_bytes = BN_num_bytes(s_norm);
    BN_bn2bin(r, sig_out + 32 - r_bytes);
    BN_bn2bin(s_norm, sig_out + 64 - s_bytes);

    BN_free(n);
    BN_free(half_n);
    BN_free(s_norm);
    ECDSA_SIG_free(ecsig);
    ret = 0;

sign_done:
    EVP_MD_CTX_free(mdctx);
    return ret;
}

int mesh_verify(const mesh_keypair_t *pubkey,
                const uint8_t *data, size_t data_len,
                const uint8_t sig[64])
{
    if (!pubkey || !pubkey->pkey || !data || !sig) return -1;

    /* Convert raw r||s to DER */
    BIGNUM *r = BN_bin2bn(sig, 32, NULL);
    BIGNUM *s = BN_bin2bn(sig + 32, 32, NULL);
    if (!r || !s) { BN_free(r); BN_free(s); return -1; }

    ECDSA_SIG *ecsig = ECDSA_SIG_new();
    ECDSA_SIG_set0(ecsig, r, s);

    uint8_t der_sig[128];
    unsigned char *p = der_sig;
    int der_len = i2d_ECDSA_SIG(ecsig, &p);
    ECDSA_SIG_free(ecsig);

    if (der_len <= 0) return -1;

    EVP_MD_CTX *mdctx = EVP_MD_CTX_new();
    if (!mdctx) return -1;

    int ret = -1;
    if (EVP_DigestVerifyInit(mdctx, NULL, EVP_sha256(), NULL, pubkey->pkey) == 1) {
        if (EVP_DigestVerify(mdctx, der_sig, (size_t)der_len, data, data_len) == 1) {
            ret = 0;
        }
    }
    EVP_MD_CTX_free(mdctx);
    return ret;
}
