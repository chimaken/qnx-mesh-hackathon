/*
 * qnx-mesh-bridge — Main entry point
 *
 * Simulates a QNX 8.0 medical device (patient monitor) that reads heart-rate
 * telemetry every 5 seconds, encodes it into Bridgewise Mesh v2 routed frames,
 * and emits them over UDP to a companion Android phone running the mesh SDK.
 *
 * Usage:
 *   qnx-mesh-bridge [options]
 *
 * Options:
 *   -d <dest_id>    Organisation routing ID (16 hex chars, default: test org)
 *   -h <host>       UDP destination host (default: 127.0.0.1)
 *   -p <port>       UDP destination port (default: 9876)
 *   -i <interval>   Sensor read interval in seconds (default: 5)
 *   -k <key_pem>    Path to node private key PEM file (for signing)
 *   -n <count>      Number of readings to send (0 = infinite, default: 0)
 *   -t              Use BLE transport instead of UDP (stub)
 *   --pq            Enable post-quantum inner encryption (ML-KEM-768, requires liboqs)
 *   --help          Show this help
 *
 * Demo scenario (QNX Global Hackathon 2026):
 *   A simulated patient monitor sends heart-rate telemetry through the
 *   Bridgewise Mesh when hospital Wi-Fi is down. The companion Android app
 *   receives these UDP frames and injects them into the mesh via
 *   BridgewiseMesh.sendFrame().
 */

#include "mesh_frame.h"
#include "mesh_crypto.h"
#include "mesh_transport.h"
#include "mesh_sensor.h"
#include "mesh_pq.h"
#include "mesh_node.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <openssl/rand.h>

#ifdef _WIN32
  #include <windows.h>
  #define SLEEP_SEC(s) Sleep((s) * 1000)
#else
  #include <unistd.h>
  #define SLEEP_SEC(s) sleep(s)
#endif

/* Default test dest_id from routed-vectors.json */
#define DEFAULT_DEST_ID "b1d9e4a7c2f80316"
#define DEFAULT_HOST    "127.0.0.1"
#define DEFAULT_PORT    9876
#define DEFAULT_INTERVAL 5

typedef struct {
    char dest_id_hex[17];
    char host[64];
    uint16_t port;
    int interval_sec;
    char key_pem_path[256];
    char recipient_pem_path[256];
    char pq_key_path[256];
    int max_readings;
    int use_ble;
    int use_pq;
    /* Cloud registration (optional). */
    char app_key[128];
    char cloud_url[256];
    char install_id[64];
    char reply_key_pem_path[256];
    char package_name[128];
    /* Where the Cloud's public key (from registration) is written. */
    char cloud_key_path[256];
    /* Node id the Cloud assigned at registration (empty when unregistered). */
    char node_id_hex[17];
} bridge_config_t;

static void print_usage(const char *prog)
{
    printf("Usage: %s [options]\n\n", prog);
    printf("Bridgewise Mesh QNX Bridge — routes embedded telemetry through the mesh.\n\n");
    printf("Options:\n");
    printf("  -d <dest_id>    Organisation routing ID (16 hex, default: %s)\n", DEFAULT_DEST_ID);
    printf("  -h <host>       UDP destination (default: %s)\n", DEFAULT_HOST);
    printf("  -p <port>       UDP port (default: %d)\n", DEFAULT_PORT);
    printf("  -i <interval>   Seconds between readings (default: %d)\n", DEFAULT_INTERVAL);
    printf("  -k <key_pem>    Node private key PEM file for signing\n");
    printf("  -R <key_pem>    Recipient public key PEM (default: built-in Cloud key)\n");
    printf("  -n <count>      Max readings to send (0=infinite)\n");
    printf("  -t              Use BLE transport (stub)\n");
    printf("  --pq            Enable post-quantum inner encryption (ML-KEM-768)\n");
    printf("  -Q <path>       Where to write the generated PQ keypair (pk+sk)\n");
    printf("\nCloud registration (needed for the Cloud to route frames for this device\n");
    printf("and seal replies back to it):\n");
    printf("  --app-key <key>     App key from the portal (mk_test_... / mk_live_...)\n");
    printf("  --cloud-url <url>   Cloud URL (default: https://mesh.lorapay.io)\n");
    printf("  --install-id <id>   Stable id for this installation\n");
    printf("  --reply-key <pem>   Public key the Cloud seals replies to\n");
    printf("  --package-name <n>  Package/app name registered with the app key\n");
    printf("  --help          Show this help\n");
}

static int parse_hex(const char *hex, uint8_t *out, size_t out_max)
{
    size_t len = strlen(hex);
    if (len % 2 != 0 || len / 2 > out_max) return -1;
    for (size_t i = 0; i < len / 2; i++) {
        unsigned int byte;
        if (sscanf(hex + 2 * i, "%2x", &byte) != 1) return -1;
        out[i] = (uint8_t)byte;
    }
    return (int)(len / 2);
}

static int parse_args(int argc, char **argv, bridge_config_t *cfg)
{
    memset(cfg, 0, sizeof(*cfg));
    strncpy(cfg->dest_id_hex, DEFAULT_DEST_ID, sizeof(cfg->dest_id_hex) - 1);
    strncpy(cfg->host, DEFAULT_HOST, sizeof(cfg->host) - 1);
    cfg->port = DEFAULT_PORT;
    cfg->interval_sec = DEFAULT_INTERVAL;
    cfg->max_readings = 0;
    strncpy(cfg->pq_key_path, "pq_recipient.key", sizeof(cfg->pq_key_path) - 1);
    strncpy(cfg->cloud_url, "https://mesh.lorapay.io", sizeof(cfg->cloud_url) - 1);
    strncpy(cfg->install_id, "qnx-bridge-001", sizeof(cfg->install_id) - 1);

    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--help") == 0) {
            print_usage(argv[0]);
            exit(0);
        } else if (strcmp(argv[i], "-d") == 0 && i + 1 < argc) {
            strncpy(cfg->dest_id_hex, argv[++i], sizeof(cfg->dest_id_hex) - 1);
        } else if (strcmp(argv[i], "-h") == 0 && i + 1 < argc) {
            strncpy(cfg->host, argv[++i], sizeof(cfg->host) - 1);
        } else if (strcmp(argv[i], "-p") == 0 && i + 1 < argc) {
            cfg->port = (uint16_t)atoi(argv[++i]);
        } else if (strcmp(argv[i], "-i") == 0 && i + 1 < argc) {
            cfg->interval_sec = atoi(argv[++i]);
        } else if (strcmp(argv[i], "-k") == 0 && i + 1 < argc) {
            strncpy(cfg->key_pem_path, argv[++i], sizeof(cfg->key_pem_path) - 1);
        } else if (strcmp(argv[i], "-R") == 0 && i + 1 < argc) {
            strncpy(cfg->recipient_pem_path, argv[++i], sizeof(cfg->recipient_pem_path) - 1);
        } else if (strcmp(argv[i], "-n") == 0 && i + 1 < argc) {
            cfg->max_readings = atoi(argv[++i]);
        } else if (strcmp(argv[i], "-t") == 0) {
            cfg->use_ble = 1;
        } else if (strcmp(argv[i], "--pq") == 0) {
            cfg->use_pq = 1;
        } else if (strcmp(argv[i], "-Q") == 0 && i + 1 < argc) {
            strncpy(cfg->pq_key_path, argv[++i], sizeof(cfg->pq_key_path) - 1);
        } else if (strcmp(argv[i], "--app-key") == 0 && i + 1 < argc) {
            strncpy(cfg->app_key, argv[++i], sizeof(cfg->app_key) - 1);
        } else if (strcmp(argv[i], "--cloud-url") == 0 && i + 1 < argc) {
            strncpy(cfg->cloud_url, argv[++i], sizeof(cfg->cloud_url) - 1);
        } else if (strcmp(argv[i], "--install-id") == 0 && i + 1 < argc) {
            strncpy(cfg->install_id, argv[++i], sizeof(cfg->install_id) - 1);
        } else if (strcmp(argv[i], "--reply-key") == 0 && i + 1 < argc) {
            strncpy(cfg->reply_key_pem_path, argv[++i], sizeof(cfg->reply_key_pem_path) - 1);
        } else if (strcmp(argv[i], "--package-name") == 0 && i + 1 < argc) {
            strncpy(cfg->package_name, argv[++i], sizeof(cfg->package_name) - 1);
        } else {
            fprintf(stderr, "Unknown option: %s\n", argv[i]);
            print_usage(argv[0]);
            return -1;
        }
    }
    return 0;
}

/*
 * Build and seal a complete v2 routed frame from a sensor reading.
 * This is the core pipeline: sensor JSON → app_data envelope → ECIES seal → sign → wire bytes.
 *
 * When cfg->use_pq is set, the app_data plaintext is first sealed with ML-KEM-768
 * (post-quantum) before entering the standard ECIES envelope. The outer mesh
 * envelope is unchanged, so relay nodes and the Cloud handle the frame normally.
 */
static int build_sealed_frame(const mesh_sensor_reading_t *reading,
                              const bridge_config_t *cfg,
                              mesh_keypair_t *node_key,
                              mesh_keypair_t *cloud_pubkey,
                              const uint8_t *pq_recipient_pk,
                              uint64_t seq,
                              uint8_t *frame_out, size_t frame_max)
{
    /* 1. Build the app_data plaintext */
    char app_data[1024];
    int ad_len = mesh_sensor_build_app_data(reading, "qnx_bridge_001", seq, "sess_key_01",
                                            app_data, sizeof(app_data));
    if (ad_len < 0) {
        fprintf(stderr, "[bridge] Failed to build app_data\n");
        return -1;
    }

    /* 1b. Optional post-quantum inner layer: seal the plaintext with ML-KEM-768
     *     before it enters the mesh ECIES envelope. */
    uint8_t pq_sealed[MESH_MAX_FRAME_LENGTH];
    const uint8_t *payload_to_seal = (const uint8_t *)app_data;
    size_t payload_len = (size_t)ad_len;

    if (cfg->use_pq) {
        if (!pq_recipient_pk) {
            fprintf(stderr, "[bridge] --pq requested but no recipient PQ key available\n");
            return -1;
        }
        int pq_len = mesh_pq_seal((const uint8_t *)app_data, (size_t)ad_len,
                                  pq_recipient_pk, MESH_PQ_MLKEM768_PK_LEN,
                                  pq_sealed, sizeof(pq_sealed));
        if (pq_len < 0) {
            fprintf(stderr, "[bridge] PQ sealing failed\n");
            return -1;
        }
        payload_to_seal = pq_sealed;
        payload_len = (size_t)pq_len;
    }

    /* 2. Prepare the frame header fields */
    mesh_frame_t frame;
    memset(&frame, 0, sizeof(frame));
    frame.version = MESH_VERSION_ROUTED;
    frame.msg_type = MESH_TYPE_REQUEST;
    frame.flags = MESH_FLAG_APP_DATA;
    frame.ttl = 0;
    frame.hop_count = 0;
    frame.frag_index = 0;
    frame.frag_total = 1;

    /* Generate a cryptographically random packet_id (16 bytes).
     * Must not use rand(): packet_id is the HKDF salt and part of the AAD,
     * so predictable values weaken the envelope encryption. */
    if (RAND_bytes(frame.packet_id, MESH_PACKET_ID_LEN) != 1) {
        fprintf(stderr, "[bridge] Failed to generate packet_id\n");
        return -1;
    }

    /* Originator: the node id the Cloud gave us at registration, or the
     * placeholder when running unregistered (the local loopback demo). */
    if (cfg->node_id_hex[0]) {
        if (mesh_node_parse_hex8(cfg->node_id_hex, frame.originator_id) != 0) {
            fprintf(stderr, "[bridge] Invalid node id: %s\n", cfg->node_id_hex);
            return -1;
        }
    } else {
        memset(frame.originator_id, 0xAB, MESH_NODE_ID_LEN);
    }

    memset(frame.last_hop_id, 0, MESH_NODE_ID_LEN);
    memset(frame.gateway_id, 0, MESH_NODE_ID_LEN);
    frame.created_at_ms = (uint64_t)time(NULL) * 1000;

    /* Parse dest_id from hex */
    if (parse_hex(cfg->dest_id_hex, frame.dest_id, MESH_DEST_ID_LEN) != MESH_DEST_ID_LEN) {
        fprintf(stderr, "[bridge] Invalid dest_id: %s\n", cfg->dest_id_hex);
        return -1;
    }

    /* 3. Seal the envelope (ECIES: ECDH → HKDF → AES-256-GCM) */
    uint8_t nonce[12];
    if (RAND_bytes(nonce, sizeof(nonce)) != 1) {
        fprintf(stderr, "[bridge] Failed to generate nonce\n");
        return -1;
    }

    mesh_keypair_t *ephemeral = mesh_keypair_generate();
    if (!ephemeral) {
        fprintf(stderr, "[bridge] Failed to generate ephemeral key\n");
        return -1;
    }

    uint8_t aad[24];
    mesh_frame_aad(&frame, aad);

    uint8_t envelope[MESH_MAX_FRAME_LENGTH];
    int env_len = mesh_seal(payload_to_seal, payload_len,
                            cloud_pubkey, ephemeral,
                            frame.packet_id, aad, sizeof(aad),
                            nonce, MESH_HKDF_INFO,
                            envelope, sizeof(envelope));
    mesh_keypair_free(ephemeral);

    if (env_len < 0) {
        fprintf(stderr, "[bridge] Envelope sealing failed\n");
        return -1;
    }

    memcpy(frame.envelope, envelope, (size_t)env_len);
    frame.envelope_len = (uint16_t)env_len;

    /* 4. Sign the frame */
    uint8_t signing_input[MESH_MAX_FRAME_LENGTH];
    int si_len = mesh_frame_signing_input(&frame, signing_input, sizeof(signing_input));
    if (si_len < 0) {
        fprintf(stderr, "[bridge] Signing input construction failed\n");
        return -1;
    }

    if (node_key) {
        if (mesh_sign(node_key, signing_input, (size_t)si_len, frame.signature) != 0) {
            fprintf(stderr, "[bridge] ECDSA signing failed\n");
            return -1;
        }
    } else {
        /* No key provided: zero-fill signature (for testing only) */
        memset(frame.signature, 0, MESH_SIG_LEN);
    }

    /* 5. Encode to wire format */
    int wire_len = mesh_frame_encode(&frame, frame_out, frame_max);
    if (wire_len < 0) {
        fprintf(stderr, "[bridge] Frame encoding failed\n");
        return -1;
    }

    return wire_len;
}

int main(int argc, char **argv)
{
    bridge_config_t cfg;
    if (parse_args(argc, argv, &cfg) != 0) return 1;

    printf("=== Bridgewise Mesh QNX Bridge ===\n");
    printf("Track: Developer Tooling and Host Tools\n");
    printf("Dest ID:  %s\n", cfg.dest_id_hex);
    printf("Transport: %s\n", cfg.use_ble ? "BLE HCI (stub)" : "UDP");
    if (!cfg.use_ble) {
        printf("Target:    %s:%d\n", cfg.host, cfg.port);
    }
    printf("Interval:  %ds\n", cfg.interval_sec);
    printf("==================================\n\n");

    /* Load signing key if provided */
    mesh_keypair_t *node_key = NULL;
    char *node_pem = NULL;   /* kept: the registration proof is signed with it */
    if (cfg.key_pem_path[0]) {
        FILE *f = fopen(cfg.key_pem_path, "rb");
        if (!f) {
            fprintf(stderr, "[bridge] Cannot open key file: %s\n", cfg.key_pem_path);
            return 1;
        }
        fseek(f, 0, SEEK_END);
        long fsize = ftell(f);
        fseek(f, 0, SEEK_SET);
        char *pem = malloc((size_t)fsize + 1);
        if (!pem) { fclose(f); return 1; }
        fread(pem, 1, (size_t)fsize, f);
        pem[fsize] = '\0';
        fclose(f);

        node_key = mesh_keypair_load_pem(pem, (size_t)fsize);
        if (!node_key) {
            fprintf(stderr, "[bridge] Failed to load node key\n");
            free(pem);
            return 1;
        }
        node_pem = pem;
        printf("[bridge] Node key loaded from %s\n", cfg.key_pem_path);
    } else {
        printf("[bridge] WARNING: No signing key (-k). Using zero-filled signatures.\n");
    }

    mesh_keypair_t *cloud_key = NULL;

    /*
     * Cloud registration.
     *
     * The Cloud refuses frames whose originator it does not know
     * ("unknown device"), so a device that wants the Cloud to route for it
     * must register first. Registration gives us the node id that goes into
     * the frame's originator field, the organisation's dest_id and the
     * Cloud's public key — the envelope must be sealed to the Cloud's key
     * because the Cloud is the one that opens it.
     */
    char node_id_hex[17] = {0};
    char cloud_pub_pem[4096] = {0};
    if (cfg.app_key[0] && cfg.reply_key_pem_path[0]) {
        FILE *rk = fopen(cfg.reply_key_pem_path, "rb");
        if (!rk) {
            fprintf(stderr, "[bridge] Cannot open reply key: %s\n",
                    cfg.reply_key_pem_path);
            mesh_keypair_free(node_key);
            return 1;
        }
        fseek(rk, 0, SEEK_END); long rsz = ftell(rk); fseek(rk, 0, SEEK_SET);
        char *rpem = malloc((size_t)rsz + 1);
        if (!rpem) { fclose(rk); mesh_keypair_free(node_key); return 1; }
        if (fread(rpem, 1, (size_t)rsz, rk) != (size_t)rsz) {
            fclose(rk); free(rpem); mesh_keypair_free(node_key);
            fprintf(stderr, "[bridge] Failed to read reply key\n");
            return 1;
        }
        fclose(rk);
        rpem[rsz] = '\0';

        mesh_node_info_t info;
        if (mesh_node_register(cfg.app_key, cfg.cloud_url, cfg.install_id,
                               node_pem ? node_pem : "", rpem,
                               cfg.package_name, &info) != 0) {
            fprintf(stderr, "[bridge] Cloud registration failed\n");
            free(rpem);
            mesh_keypair_free(node_key);
            return 1;
        }
        free(rpem);

        snprintf(node_id_hex, sizeof(node_id_hex), "%s", info.node_id);
        /* The frame builder reads the node id from the config. */
        strncpy(cfg.node_id_hex, info.node_id, sizeof(cfg.node_id_hex) - 1);
        printf("[bridge] Registered with the Cloud as node %s\n", node_id_hex);
        if (info.dest_id[0] && strcmp(info.dest_id, cfg.dest_id_hex) != 0) {
            printf("[bridge] Organisation dest_id from the Cloud: %s\n", info.dest_id);
            strncpy(cfg.dest_id_hex, info.dest_id, sizeof(cfg.dest_id_hex) - 1);
        }
        snprintf(cloud_pub_pem, sizeof(cloud_pub_pem), "%s", info.cloud_public_key);
    }

    /*
     * Recipient public key: the Cloud's key, which seals the envelope.
     * Defaults to the Cloud key from routed-vectors.json so the bridge runs
     * out of the box; override with -R to seal to your own key pair (required
     * for the examples/gateway_sim.c end-to-end demo).
     */
    const char *default_cloud_pub_pem =
        "-----BEGIN PUBLIC KEY-----\n"
        "MFkwEwYHKoZIzj0CAQYIKoZIzj0DAQcDQgAEUadYCDOJjqGxg8vXNQpAmQeMbvHB\n"
        "4Y6XDNdoMDXyXn0BEFInErC1p8/wgWhUhphKlOaDHtrEbnNg+p2DSnqBoQ==\n"
        "-----END PUBLIC KEY-----\n";

    if (cloud_pub_pem[0]) {
        /* Registration returned the Cloud's own key: use it. */
        cloud_key = mesh_keypair_load_pem(cloud_pub_pem, strlen(cloud_pub_pem));
        if (!cloud_key) {
            fprintf(stderr, "[bridge] Failed to parse the Cloud public key\n");
            mesh_keypair_free(node_key);
            return 1;
        }
        printf("[bridge] Sealing to the Cloud key from registration\n");
    } else if (cfg.recipient_pem_path[0]) {
        FILE *rf = fopen(cfg.recipient_pem_path, "rb");
        if (!rf) {
            fprintf(stderr, "[bridge] Cannot open recipient key: %s\n", cfg.recipient_pem_path);
            mesh_keypair_free(node_key);
            return 1;
        }
        fseek(rf, 0, SEEK_END); long rsz = ftell(rf); fseek(rf, 0, SEEK_SET);
        char *rpem = malloc((size_t)rsz + 1);
        if (!rpem) { fclose(rf); mesh_keypair_free(node_key); return 1; }
        if (fread(rpem, 1, (size_t)rsz, rf) != (size_t)rsz) {
            fclose(rf); free(rpem); mesh_keypair_free(node_key);
            fprintf(stderr, "[bridge] Failed to read recipient key\n");
            return 1;
        }
        rpem[rsz] = '\0';
        fclose(rf);
        cloud_key = mesh_keypair_load_pem(rpem, (size_t)rsz);
        free(rpem);
        if (!cloud_key) {
            fprintf(stderr, "[bridge] Failed to parse recipient key: %s\n",
                    cfg.recipient_pem_path);
            mesh_keypair_free(node_key);
            return 1;
        }
        printf("[bridge] Recipient key loaded from %s\n", cfg.recipient_pem_path);
    } else {
        cloud_key = mesh_keypair_load_pem(default_cloud_pub_pem,
                                          strlen(default_cloud_pub_pem));
        if (!cloud_key) {
            fprintf(stderr, "[bridge] Failed to load default cloud public key\n");
            mesh_keypair_free(node_key);
            return 1;
        }
        printf("[bridge] Using built-in Cloud public key (override with -R)\n");
    }

    /* Optional post-quantum recipient key.
     *
     * The bridge seals payloads to the recipient's ML-KEM public key. For the
     * demo we generate a keypair and persist BOTH halves via -Q <file>, so the
     * recipient can load the secret key with mesh_pq_load_sk() and open the
     * payloads. Writing only the public key would make every frame permanently
     * undecryptable.
     *
     * File layout: pk(1184) || sk(2400)
     */
    uint8_t pq_pubkey[MESH_PQ_MLKEM768_PK_LEN];
    uint8_t pq_secretkey[MESH_PQ_MLKEM768_SK_LEN];
    const uint8_t *pq_pk_ptr = NULL;
    mesh_pq_keypair_t *pq_kp = NULL;

    if (cfg.use_pq) {
        if (!mesh_pq_available()) {
            fprintf(stderr, "[bridge] ERROR: --pq requires liboqs. Rebuild with: make PQ=1\n");
            mesh_keypair_free(node_key);
            mesh_keypair_free(cloud_key);
            return 1;
        }

        pq_kp = mesh_pq_keygen();
        if (!pq_kp ||
            mesh_pq_pubkey(pq_kp, pq_pubkey, sizeof(pq_pubkey)) != 0 ||
            mesh_pq_export_sk(pq_kp, pq_secretkey, sizeof(pq_secretkey)) != 0) {
            fprintf(stderr, "[bridge] Failed to generate PQ keypair\n");
            mesh_pq_free(pq_kp);
            mesh_keypair_free(node_key);
            mesh_keypair_free(cloud_key);
            return 1;
        }
        pq_pk_ptr = pq_pubkey;

        /* Persist pk || sk so the recipient can decapsulate. */
        FILE *kf = fopen(cfg.pq_key_path, "wb");
        if (kf) {
            size_t pk_w = fwrite(pq_pubkey, 1, sizeof(pq_pubkey), kf);
            size_t sk_w = fwrite(pq_secretkey, 1, sizeof(pq_secretkey), kf);
            if (pk_w != sizeof(pq_pubkey) || sk_w != sizeof(pq_secretkey)) {
                fprintf(stderr, "[bridge] WARNING: incomplete PQ keypair written to %s\n",
                        cfg.pq_key_path);
            }
            fclose(kf);
            printf("[bridge] PQ keypair (pk+sk) written to %s\n", cfg.pq_key_path);
        } else {
            fprintf(stderr, "[bridge] WARNING: cannot write %s; "
                            "recipient will not be able to open payloads\n",
                    cfg.pq_key_path);
        }

        /* The secret key is no longer needed in this process. */
        OPENSSL_cleanse(pq_secretkey, sizeof(pq_secretkey));

        printf("[bridge] Post-quantum layer enabled (ML-KEM-768 + AES-256-GCM)\n");
        printf("[bridge] PQ overhead per frame: %d bytes\n", MESH_PQ_OVERHEAD);
    }

    /* Open transport */
    mesh_transport_t *transport = NULL;
    if (cfg.use_ble) {
        transport = mesh_transport_ble_open(0);
    } else {
        transport = mesh_transport_udp_open(cfg.host, cfg.port);
    }
    if (!transport) {
        fprintf(stderr, "[bridge] Failed to open transport\n");
        mesh_keypair_free(node_key);
        mesh_keypair_free(cloud_key);
        return 1;
    }

    /* Initialize sensor simulator */
    mesh_sensor_init("QNX-PATIENT-001");

    /* Main loop: read sensor → seal → emit */
    uint64_t seq = 1;
    int sent = 0;

    printf("[bridge] Starting telemetry loop...\n\n");

    while (1) {
        mesh_sensor_reading_t reading;
        if (mesh_sensor_next_heart_rate(&reading) != 0) {
            fprintf(stderr, "[bridge] Sensor read error\n");
            break;
        }

        /* Log the reading */
        char json_buf[512];
        mesh_sensor_encode_json(&reading, json_buf, sizeof(json_buf));
        printf("[sensor] HR=%.1f bpm | ts=%llu | %s\n",
               reading.value,
               (unsigned long long)reading.timestamp_ms,
               (reading.value > 100.0 || reading.value < 60.0) ? "*** ALERT ***" : "normal");

        /* Build and seal the v2 frame */
        uint8_t frame_buf[MESH_MAX_FRAME_LENGTH];
        int frame_len = build_sealed_frame(&reading, &cfg, node_key, cloud_key,
                                           pq_pk_ptr, seq++, frame_buf, sizeof(frame_buf));
        if (frame_len < 0) {
            fprintf(stderr, "[bridge] Frame build failed\n");
            continue;
        }

        /* Send over transport */
        if (mesh_transport_send(transport, frame_buf, (size_t)frame_len) == 0) {
            printf("[bridge] Sent v2 frame: %d bytes (seq=%llu)\n\n",
                   frame_len, (unsigned long long)(seq - 1));
            sent++;
        } else {
            fprintf(stderr, "[bridge] Transport send failed\n\n");
        }

        /* Check if we've reached the max readings */
        if (cfg.max_readings > 0 && sent >= cfg.max_readings) {
            printf("[bridge] Reached max readings (%d). Stopping.\n", cfg.max_readings);
            break;
        }

        SLEEP_SEC(cfg.interval_sec);
    }

    /* Cleanup */
    mesh_transport_close(transport);
    mesh_keypair_free(node_key);
    mesh_keypair_free(cloud_key);
    mesh_pq_free(pq_kp);

    printf("[bridge] Total frames sent: %d\n", sent);
    return 0;
}