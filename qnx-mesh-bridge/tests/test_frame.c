/*
 * test_frame.c - Unit tests for v2 routed frame encode/decode against test vectors
 *
 * Validates the C implementation against mesh-sdk/protocol/routed-vectors.json.
 */

#include "mesh_frame.h"
#include "mesh_crypto.h"
#include "mesh_sensor.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int tests_run = 0;
static int tests_passed = 0;

#define ASSERT(cond, msg) do { \
    tests_run++; \
    if (!(cond)) { \
        fprintf(stderr, "  FAIL: %s (line %d)\n", msg, __LINE__); \
    } else { \
        tests_passed++; \
        printf("  PASS: %s\n", msg); \
    } \
} while(0)

static int hex_to_bytes(const char *hex, uint8_t *out, size_t max_out)
{
    size_t len = strlen(hex);
    if (len / 2 > max_out) return -1;
    for (size_t i = 0; i < len / 2; i++) {
        unsigned int b;
        if (sscanf(hex + 2 * i, "%2x", &b) != 1) return -1;
        out[i] = (uint8_t)b;
    }
    return (int)(len / 2);
}

static void bytes_to_hex(const uint8_t *data, size_t len, char *out)
{
    for (size_t i = 0; i < len; i++)
        sprintf(out + 2 * i, "%02x", data[i]);
    out[2 * len] = '\0';
}

static void test_decode_request_vector(void)
{
    printf("\n[test_decode_request_vector]\n");

    const char *frame_hex =
        "0201120300010193a1b2c3d4e5f60718293a4b5c6d7e5a5b5c5d5e5f60615a5b5c5d5e5f6061"
        "0000000000000000000001a0ee09930000cfb1d9e4a7c2f80316025b36890dacbd7c9a96bb74"
        "a1ee28b3d2d75b72e09a20ef25cf8e6fd8a9f0350da0a1a2a3a4a5a6a7a8a9aaab04e9594024"
        "9849bfd7b226f98690c8fae0747e15e7dc1ff15e0ce43c5c760126f6c49a686cec00f767c6d7"
        "1aa95f3f1ebe5680a8a460bb8e8fddb2a069da311f3a0a32d95a114db31adf203980c001bbf1"
        "6e74df7620fd74ee962aa4f91bd63006b9939c5622c173ebd24b7a07adc7ec769c8cd5e66bb3"
        "b3770c824f20ca9dcede0f26bf4fb1105e4429afb3a117b7d2ac1997051d3d104824f483d5190"
        "09ba74a486bac9f294987ee5e462079128e696a10d5ce9c16d4d4a3240378f1be3b945c4a06b"
        "d75a850d915f7cda5da7f808fe4331f0f364c969343770d04e1707f3eb8c2";

    uint8_t frame_bytes[MESH_MAX_FRAME_LENGTH];
    int frame_len = hex_to_bytes(frame_hex, frame_bytes, sizeof(frame_bytes));
    ASSERT(frame_len > 0, "hex decode succeeds");

    mesh_frame_t f;
    int rc = mesh_frame_decode(frame_bytes, (size_t)frame_len, &f);
    ASSERT(rc == 0, "mesh_frame_decode returns 0");
    ASSERT(f.version == 0x02, "version is 2");
    ASSERT(f.msg_type == MESH_TYPE_REQUEST, "msg_type is REQUEST");
    ASSERT(f.flags == 0x12, "flags match vector");
    ASSERT(f.ttl == 3, "ttl matches vector");
    ASSERT(f.hop_count == 0, "hop_count matches vector");
    ASSERT(f.frag_index == 0, "frag_index matches vector");
    ASSERT(f.frag_total == 1, "frag_total matches vector");

    char dest_hex[17];
    bytes_to_hex(f.dest_id, MESH_DEST_ID_LEN, dest_hex);
    ASSERT(strcmp(dest_hex, "b1d9e4a7c2f80316") == 0, "dest_id matches vector");

    char orig_hex[17];
    bytes_to_hex(f.originator_id, MESH_NODE_ID_LEN, orig_hex);
    ASSERT(strcmp(orig_hex, "5a5b5c5d5e5f6061") == 0, "originator_id matches vector");

    char pid_hex[33];
    bytes_to_hex(f.packet_id, MESH_PACKET_ID_LEN, pid_hex);
    ASSERT(strcmp(pid_hex, "0193a1b2c3d4e5f60718293a4b5c6d7e") == 0, "packet_id matches vector");

    ASSERT(f.envelope_len == 207, "payload_len matches vector (207)");

    uint8_t re_encoded[MESH_MAX_FRAME_LENGTH];
    int re_len = mesh_frame_encode(&f, re_encoded, sizeof(re_encoded));
    ASSERT(re_len == frame_len, "re-encoded length matches original");
    ASSERT(memcmp(re_encoded, frame_bytes, (size_t)frame_len) == 0, "re-encoded bytes match original");
}

static void test_signing_input(void)
{
    printf("\n[test_signing_input]\n");

    mesh_frame_t f;
    memset(&f, 0, sizeof(f));
    f.version = MESH_VERSION_ROUTED;
    f.msg_type = MESH_TYPE_REQUEST;
    f.flags = 0x12;
    f.ttl = 5;
    f.hop_count = 3;
    f.frag_total = 1;
    memset(f.packet_id, 0xAA, MESH_PACKET_ID_LEN);
    memset(f.originator_id, 0xBB, MESH_NODE_ID_LEN);
    memset(f.last_hop_id, 0xCC, MESH_NODE_ID_LEN);
    memset(f.gateway_id, 0xDD, MESH_NODE_ID_LEN);
    memset(f.dest_id, 0xEE, MESH_DEST_ID_LEN);
    f.created_at_ms = 1790700000000ULL;

    uint8_t envelope[] = {0x01, 0x02, 0x03};
    memcpy(f.envelope, envelope, sizeof(envelope));
    f.envelope_len = sizeof(envelope);

    uint8_t si[MESH_MAX_FRAME_LENGTH];
    int si_len = mesh_frame_signing_input(&f, si, sizeof(si));
    ASSERT(si_len == 64 + 3, "signing input is 64-byte header + 3-byte envelope");
    ASSERT(si[3] == 0, "ttl zeroed in signing input");
    ASSERT(si[4] == 0, "hop_count zeroed in signing input");

    int last_zero = 1;
    for (int i = 32; i < 40; i++) { if (si[i] != 0) last_zero = 0; }
    ASSERT(last_zero, "last_hop_id zeroed in signing input");

    int gw_zero = 1;
    for (int i = 40; i < 48; i++) { if (si[i] != 0) gw_zero = 0; }
    ASSERT(gw_zero, "gateway_id zeroed in signing input");
    ASSERT(si[56] == 0xEE, "dest_id preserved in signing input");
}

static void test_sensor_json(void)
{
    printf("\n[test_sensor_json]\n");

    mesh_sensor_init("TEST-PATIENT");

    mesh_sensor_reading_t reading;
    int rc = mesh_sensor_next_heart_rate(&reading);
    ASSERT(rc == 0, "sensor read succeeds");
    ASSERT(reading.value >= 30.0 && reading.value <= 200.0, "HR in valid range");
    ASSERT(strcmp(reading.unit, "bpm") == 0, "unit is bpm");
    ASSERT(strcmp(reading.patient_id, "TEST-PATIENT") == 0, "patient_id matches");

    char json[512];
    int jlen = mesh_sensor_encode_json(&reading, json, sizeof(json));
    ASSERT(jlen > 0, "JSON encoding succeeds");
    ASSERT(strstr(json, "sensor") != NULL, "JSON contains sensor field");
    ASSERT(strstr(json, "TEST-PATIENT") != NULL, "JSON contains patient ID");
}

static void test_crypto_keygen(void)
{
    printf("\n[test_crypto_keygen]\n");

    mesh_keypair_t *kp = mesh_keypair_generate();
    ASSERT(kp != NULL, "keypair generation succeeds");

    uint8_t pub[33];
    int rc = mesh_keypair_compressed_pubkey(kp, pub);
    ASSERT(rc == 0, "compressed pubkey extraction succeeds");
    ASSERT(pub[0] == 0x02 || pub[0] == 0x03, "compressed key starts with 02 or 03");

    mesh_keypair_free(kp);
}

static void test_sign_verify_vectors(void)
{
    printf("\n[test_sign_verify_vectors]\n");

    const char *priv_pem =
        "-----BEGIN PRIVATE KEY-----\n"
        "MIGHAgEAMBMGByqGSM49AgEGCCqGSM49AwEHBG0wawIBAQQgERERERERERERERER\n"
        "ERERERERERERERERERERERERERGhRANCAAQCF+YX8LZEOSgnj5aZnmmiOk8sFSvf\n"
        "bWzfZuW4AoLU7RlKfevLl3EtLdo8qFqodlpW9F/HWFmWUvKJfGUwbleU\n"
        "-----END PRIVATE KEY-----\n";

    const char *pub_pem =
        "-----BEGIN PUBLIC KEY-----\n"
        "MFkwEwYHKoZIzj0CAQYIKoZIzj0DAQcDQgAEAhfmF/C2RDkoJ4+WmZ5pojpPLBUr\n"
        "321s32bluAKC1O0ZSn3ry5dxLS3aPKhaqHZaVvRfx1hZllLyiXxlMG5XlA==\n"
        "-----END PUBLIC KEY-----\n";

    mesh_keypair_t *priv = mesh_keypair_load_pem(priv_pem, strlen(priv_pem));
    mesh_keypair_t *pub = mesh_keypair_load_pem(pub_pem, strlen(pub_pem));
    ASSERT(priv != NULL, "load private key from vector");
    ASSERT(pub != NULL, "load public key from vector");

    uint8_t msg[] = "test message for signing";
    uint8_t sig[64];
    int rc = mesh_sign(priv, msg, sizeof(msg) - 1, sig);
    ASSERT(rc == 0, "ECDSA sign succeeds");

    rc = mesh_verify(pub, msg, sizeof(msg) - 1, sig);
    ASSERT(rc == 0, "ECDSA verify succeeds with correct key");

    msg[0] ^= 0xFF;
    rc = mesh_verify(pub, msg, sizeof(msg) - 1, sig);
    ASSERT(rc != 0, "ECDSA verify fails with tampered message");

    mesh_keypair_free(priv);
    mesh_keypair_free(pub);
}

/* Test: seal then open round-trips, and the decrypt path rejects tampering.
 * mesh_open() is the reply path's decryptor; the bridge itself only seals, so
 * without this test the decrypt code has no coverage at all. */
static void test_seal_open_roundtrip(void)
{
    printf("\n[test_seal_open_roundtrip]\n");

    /* Recipient keypair: mesh_open() needs its private key, mesh_seal() its
     * public key. Load the same pair for both roles. */
    const char *priv_pem =
        "-----BEGIN PRIVATE KEY-----\n"
        "MIGHAgEAMBMGByqGSM49AgEGCCqGSM49AwEHBG0wawIBAQQgERERERERERERERER\n"
        "ERERERERERERERERERERERERERGhRANCAAQCF+YX8LZEOSgnj5aZnmmiOk8sFSvf\n"
        "bWzfZuW4AoLU7RlKfevLl3EtLdo8qFqodlpW9F/HWFmWUvKJfGUwbleU\n"
        "-----END PRIVATE KEY-----\n";
    const char *pub_pem =
        "-----BEGIN PUBLIC KEY-----\n"
        "MFkwEwYHKoZIzj0CAQYIKoZIzj0DAQcDQgAEAhfmF/C2RDkoJ4+WmZ5pojpPLBUr\n"
        "321s32bluAKC1O0ZSn3ry5dxLS3aPKhaqHZaVvRfx1hZllLyiXxlMG5XlA==\n"
        "-----END PUBLIC KEY-----\n";

    mesh_keypair_t *recipient_priv = mesh_keypair_load_pem(priv_pem, strlen(priv_pem));
    mesh_keypair_t *recipient_pub = mesh_keypair_load_pem(pub_pem, strlen(pub_pem));
    ASSERT(recipient_priv != NULL, "load recipient private key");
    ASSERT(recipient_pub != NULL, "load recipient public key");
    if (!recipient_priv || !recipient_pub) {
        mesh_keypair_free(recipient_priv);
        mesh_keypair_free(recipient_pub);
        return;
    }

    mesh_keypair_t *ephemeral = mesh_keypair_generate();
    ASSERT(ephemeral != NULL, "generate ephemeral keypair");
    if (!ephemeral) {
        mesh_keypair_free(recipient_priv);
        mesh_keypair_free(recipient_pub);
        return;
    }

    /* Realistic app_data payload, as mesh_sensor_build_app_data() produces. */
    const char *plaintext =
        "{\"ik\":\"qnx_bridge_001\",\"seq\":1,\"op\":\"app_data\",\"v\":2,"
        "\"sk\":\"sess_key_01\",\"body\":\"eyJ2YWx1ZSI6NzQuNX0=\","
        "\"ct\":\"application/json\"}";
    size_t pt_len = strlen(plaintext);

    uint8_t packet_id[16];
    memset(packet_id, 0x42, sizeof(packet_id));
    uint8_t aad[24];
    memset(aad, 0x11, sizeof(aad));
    uint8_t nonce[12];
    memset(nonce, 0x7A, sizeof(nonce));

    uint8_t envelope[MESH_MAX_FRAME_LENGTH];
    int env_len = mesh_seal((const uint8_t *)plaintext, pt_len,
                            recipient_pub, ephemeral,
                            packet_id, aad, sizeof(aad),
                            nonce, "lorapay-mesh-v1",
                            envelope, sizeof(envelope));
    ASSERT(env_len > 0, "mesh_seal succeeds");
    ASSERT((size_t)env_len == pt_len + MESH_EPHEM_PUBKEY_LEN +
                               MESH_NONCE_LEN + MESH_GCM_TAG_LEN,
           "envelope length = plaintext + 33 + 12 + 16");

    /* Round-trip: the recipient recovers the exact plaintext. */
    uint8_t recovered[MESH_MAX_FRAME_LENGTH];
    int rec_len = mesh_open(envelope, (size_t)env_len, recipient_priv,
                            packet_id, aad, sizeof(aad),
                            "lorapay-mesh-v1",
                            recovered, sizeof(recovered));
    ASSERT(rec_len == (int)pt_len, "mesh_open returns original length");
    ASSERT(memcmp(recovered, plaintext, pt_len) == 0,
           "mesh_open recovers the exact plaintext");

    /* Wrong AAD must fail: it is bound into the GCM tag. */
    uint8_t bad_aad[24];
    memcpy(bad_aad, aad, sizeof(aad));
    bad_aad[0] ^= 0xFF;
    int bad_len = mesh_open(envelope, (size_t)env_len, recipient_priv,
                            packet_id, bad_aad, sizeof(bad_aad),
                            "lorapay-mesh-v1",
                            recovered, sizeof(recovered));
    ASSERT(bad_len < 0, "mesh_open rejects a wrong AAD");

    /* Wrong HKDF info must fail: it changes the derived AES key. */
    int wrong_info = mesh_open(envelope, (size_t)env_len, recipient_priv,
                               packet_id, aad, sizeof(aad),
                               "lorapay-mesh-v2/reply",
                               recovered, sizeof(recovered));
    ASSERT(wrong_info < 0, "mesh_open rejects a wrong HKDF info string");

    /* Tampered ciphertext must fail GCM authentication. */
    uint8_t tampered[MESH_MAX_FRAME_LENGTH];
    memcpy(tampered, envelope, (size_t)env_len);
    tampered[MESH_EPHEM_PUBKEY_LEN + MESH_NONCE_LEN + 4] ^= 0xFF;
    int tamper_len = mesh_open(tampered, (size_t)env_len, recipient_priv,
                               packet_id, aad, sizeof(aad),
                               "lorapay-mesh-v1",
                               recovered, sizeof(recovered));
    ASSERT(tamper_len < 0, "mesh_open rejects tampered ciphertext");

    /* A different recipient key must not decrypt. */
    mesh_keypair_t *mallory = mesh_keypair_generate();
    if (mallory) {
        int mallory_len = mesh_open(envelope, (size_t)env_len, mallory,
                                    packet_id, aad, sizeof(aad),
                                    "lorapay-mesh-v1",
                                    recovered, sizeof(recovered));
        ASSERT(mallory_len < 0, "mesh_open rejects the wrong recipient key");
        mesh_keypair_free(mallory);
    }

    mesh_keypair_free(ephemeral);
    mesh_keypair_free(recipient_priv);
    mesh_keypair_free(recipient_pub);
}

int main(void)
{
    printf("=== Bridgewise Mesh QNX Bridge - Test Suite ===\n");

    test_decode_request_vector();
    test_signing_input();
    test_sensor_json();
    test_crypto_keygen();
    test_sign_verify_vectors();
    test_seal_open_roundtrip();

    printf("\n===================================\n");
    printf("Results: %d/%d passed\n", tests_passed, tests_run);
    printf("===================================\n");

    return (tests_passed == tests_run) ? 0 : 1;
}
