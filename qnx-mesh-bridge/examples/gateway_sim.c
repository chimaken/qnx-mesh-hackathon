/*
 * gateway_sim.c — Example receiver for qnx-mesh-bridge frames
 *
 * Stands in for the Android companion + relay + gateway phone + Mesh Cloud, so
 * the demo can be run end-to-end on a single Linux machine with no phones.
 *
 * For each UDP datagram it does exactly what the real chain does:
 *   1. Decode the v2 routed frame (header || dest_id || envelope || signature)
 *   2. Verify the ECDSA P-256 signature over the signing input
 *   3. Open the ECIES envelope with the recipient (Cloud) private key
 *   4. Print the recovered app_data JSON (the telemetry)
 *
 * This proves the bridge emits well-formed, correctly signed, decryptable
 * frames — not just bytes that look plausible.
 *
 * Build:  make example
 * Run:    ./gateway_sim -k cloud_private.pem -p 9876
 *
 * Then, in another terminal:
 *         ./qnx-mesh-bridge -k node_private.pem -h 127.0.0.1 -p 9876 -i 5 -n 3
 *
 * Keys: use the test keys from mesh-sdk/protocol/routed-vectors.json, or
 * generate your own pair with:
 *   openssl ecparam -genkey -name prime256v1 -noout -out node_private.pem
 *   openssl ecparam -genkey -name prime256v1 -noout -out cloud_private.pem
 */

#include "mesh_frame.h"
#include "mesh_crypto.h"
#include "mesh_pq.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
  #include <winsock2.h>
  #include <ws2tcpip.h>
  #pragma comment(lib, "ws2_32.lib")
  typedef SOCKET socket_t;
  #define CLOSE_SOCKET closesocket
#else
  #include <unistd.h>
  #include <sys/socket.h>
  #include <netinet/in.h>
  #include <arpa/inet.h>
  typedef int socket_t;
  #define CLOSE_SOCKET close
#endif

static void hex_dump(const char *label, const uint8_t *data, size_t len, size_t max)
{
    printf("  %s (%zu bytes): ", label, len);
    size_t show = len < max ? len : max;
    for (size_t i = 0; i < show; i++) printf("%02x", data[i]);
    if (len > show) printf("... (+%zu more)", len - show);
    printf("\n");
}

static void print_usage(const char *prog)
{
    printf("Usage: %s [options]\n\n", prog);
    printf("Example receiver for qnx-mesh-bridge v2 frames.\n");
    printf("Decodes, verifies and decrypts each frame, then prints the telemetry.\n\n");
    printf("Options:\n");
    printf("  -k <pem>   Recipient (Cloud) private key PEM  [required]\n");
    printf("  -v <pem>   Sender (node) public key PEM for signature verification\n");
    printf("  -p <port>  UDP port to listen on (default: 9876)\n");
    printf("  -n <count> Stop after N frames (0 = infinite, default: 0)\n");
    printf("  --help     Show this help\n\n");
    printf("The bridge must have been built with the SAME recipient key: it seals\n");
    printf("to the Cloud public key, so -k here must be the matching private key.\n");
}

/*
 * Process one received frame: decode -> verify -> open -> print.
 * Returns 0 on success, -1 if the frame is not a valid v2 routed frame.
 */
static int process_frame(const uint8_t *data, size_t len,
                         mesh_keypair_t *recipient_key,
                         mesh_keypair_t *sender_pubkey,
                         int frame_no)
{
    mesh_frame_t f;
    if (mesh_frame_decode(data, len, &f) != 0) {
        printf("  [FAIL] not a valid v2 routed frame (%zu bytes)\n", len);
        return -1;
    }

    printf("\n--- frame #%d ---\n", frame_no);
    printf("  version      : %u\n", f.version);
    printf("  msg_type     : %u (%s)\n", f.msg_type,
           f.msg_type == MESH_TYPE_REQUEST ? "REQUEST" : "other");
    printf("  flags        : 0x%02x%s\n", f.flags,
           (f.flags & MESH_FLAG_APP_DATA) ? " (APP_DATA)" : "");
    printf("  ttl / hops   : %u / %u\n", f.ttl, f.hop_count);
    hex_dump("packet_id", f.packet_id, MESH_PACKET_ID_LEN, MESH_PACKET_ID_LEN);
    hex_dump("originator_id", f.originator_id, MESH_NODE_ID_LEN, MESH_NODE_ID_LEN);
    hex_dump("dest_id", f.dest_id, MESH_DEST_ID_LEN, MESH_DEST_ID_LEN);
    printf("  created_at_ms: %llu\n", (unsigned long long)f.created_at_ms);
    printf("  envelope_len : %u\n", f.envelope_len);

    /* --- Signature verification -----------------------------------------
     * A real relay only forwards frames it can attribute, and the Cloud
     * rejects frames whose signature does not match the registered node.
     * Without -v we cannot check the signature, so we say so rather than
     * implying it was verified. */
    uint8_t signing_input[MESH_MAX_FRAME_LENGTH];
    int si_len = mesh_frame_signing_input(&f, signing_input, sizeof(signing_input));
    if (si_len < 0) {
        printf("  [FAIL] could not build signing input\n");
        return -1;
    }

    if (sender_pubkey) {
        if (mesh_verify(sender_pubkey, signing_input, (size_t)si_len, f.signature) == 0) {
            printf("  signature    : OK (ECDSA P-256 verified against sender key)\n");
        } else {
            printf("  signature    : INVALID - frame would be dropped by the Cloud\n");
            return -1;
        }
    } else {
        printf("  signature    : not checked (pass -v <sender pubkey> to verify)\n");
    }

    /* --- Envelope decryption --------------------------------------------
     * ECIES: compressed ephemeral pubkey (33) + nonce (12) + ciphertext.
     * The recipient's private key recovers the shared secret that the bridge
     * derived from the recipient's public key. */
    uint8_t plaintext[MESH_MAX_FRAME_LENGTH];
    uint8_t aad[24];
    mesh_frame_aad(&f, aad);

    int pt_len = mesh_open(f.envelope, f.envelope_len,
                           recipient_key,
                           f.packet_id, aad, sizeof(aad),
                           "lorapay-mesh-v1",
                           plaintext, sizeof(plaintext));
    if (pt_len < 0) {
        printf("  [FAIL] envelope could not be opened (wrong recipient key?)\n");
        printf("         the bridge seals to the Cloud PUBLIC key; -k must be\n");
        printf("         the matching Cloud PRIVATE key.\n");
        return -1;
    }

    printf("  envelope     : OK (%d bytes recovered)\n", pt_len);

    /* --- Optional post-quantum inner layer ------------------------------
     * If the bridge ran with --pq, the plaintext is itself a PQ-sealed blob:
     * magic(4) || mlkem_ct(1088) || nonce(12) || aes_gcm_ct.
     * We detect it and report; opening it needs the recipient ML-KEM secret
     * key, which the Cloud would hold in production. */
    if ((size_t)pt_len >= MESH_PQ_OVERHEAD) {
        uint32_t magic = ((uint32_t)plaintext[0] << 24) | ((uint32_t)plaintext[1] << 16) |
                         ((uint32_t)plaintext[2] << 8) | plaintext[3];
        if (magic == MESH_PQ_MAGIC) {
            printf("  pq layer     : present (ML-KEM-768 sealed, %d bytes)\n", pt_len);
            printf("                 opening it requires the recipient's ML-KEM secret key\n");
            return 0;
        }
    }

    /* Plain app_data JSON from the bridge's sensor feed. */
    plaintext[pt_len < (int)sizeof(plaintext) - 1 ? pt_len : (int)sizeof(plaintext) - 1] = '\0';
    printf("  app_data     : %s\n", (char *)plaintext);
    return 0;
}

int main(int argc, char **argv)
{
    const char *recipient_pem_path = NULL;
    const char *sender_pem_path = NULL;
    uint16_t port = 9876;
    int max_frames = 0;

    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--help") == 0) { print_usage(argv[0]); return 0; }
        else if (strcmp(argv[i], "-k") == 0 && i + 1 < argc) recipient_pem_path = argv[++i];
        else if (strcmp(argv[i], "-v") == 0 && i + 1 < argc) sender_pem_path = argv[++i];
        else if (strcmp(argv[i], "-p") == 0 && i + 1 < argc) port = (uint16_t)atoi(argv[++i]);
        else if (strcmp(argv[i], "-n") == 0 && i + 1 < argc) max_frames = atoi(argv[++i]);
        else {
            fprintf(stderr, "Unknown option: %s\n\n", argv[i]);
            print_usage(argv[0]);
            return 1;
        }
    }

    if (!recipient_pem_path) {
        fprintf(stderr, "ERROR: -k <recipient private key PEM> is required.\n\n");
        print_usage(argv[0]);
        return 1;
    }

    /* Load the recipient private key (the Cloud's key in the real system). */
    mesh_keypair_t *recipient_key = NULL;
    {
        FILE *fp = fopen(recipient_pem_path, "rb");
        if (!fp) {
            fprintf(stderr, "Cannot open recipient key: %s\n", recipient_pem_path);
            return 1;
        }
        fseek(fp, 0, SEEK_END); long sz = ftell(fp); fseek(fp, 0, SEEK_SET);
        char *pem = malloc((size_t)sz + 1);
        if (!pem) { fclose(fp); return 1; }
        if (fread(pem, 1, (size_t)sz, fp) != (size_t)sz) { fclose(fp); free(pem); return 1; }
        pem[sz] = '\0';
        fclose(fp);
        recipient_key = mesh_keypair_load_pem(pem, (size_t)sz);
        free(pem);
        if (!recipient_key) {
            fprintf(stderr, "Failed to parse recipient key: %s\n", recipient_pem_path);
            return 1;
        }
    }

    /* Optional: sender public key for signature verification. */
    mesh_keypair_t *sender_pubkey = NULL;
    if (sender_pem_path) {
        FILE *fp = fopen(sender_pem_path, "rb");
        if (!fp) {
            fprintf(stderr, "Cannot open sender key: %s\n", sender_pem_path);
            mesh_keypair_free(recipient_key);
            return 1;
        }
        fseek(fp, 0, SEEK_END); long sz = ftell(fp); fseek(fp, 0, SEEK_SET);
        char *pem = malloc((size_t)sz + 1);
        if (!pem) { fclose(fp); mesh_keypair_free(recipient_key); return 1; }
        if (fread(pem, 1, (size_t)sz, fp) != (size_t)sz) { fclose(fp); free(pem); mesh_keypair_free(recipient_key); return 1; }
        pem[sz] = '\0';
        fclose(fp);
        sender_pubkey = mesh_keypair_load_pem(pem, (size_t)sz);
        free(pem);
        if (!sender_pubkey) {
            fprintf(stderr, "Failed to parse sender key: %s\n", sender_pem_path);
            mesh_keypair_free(recipient_key);
            return 1;
        }
    }

#ifdef _WIN32
    WSADATA wsa;
    if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) {
        fprintf(stderr, "WSAStartup failed\n");
        mesh_keypair_free(recipient_key); mesh_keypair_free(sender_pubkey);
        return 1;
    }
#endif

    socket_t sock = socket(AF_INET, SOCK_DGRAM, 0);
#ifdef _WIN32
    if (sock == INVALID_SOCKET) {
#else
    if (sock < 0) {
#endif
        perror("socket");
        mesh_keypair_free(recipient_key); mesh_keypair_free(sender_pubkey);
        return 1;
    }

    int reuse = 1;
    setsockopt(sock, SOL_SOCKET, SO_REUSEADDR, (const char *)&reuse, sizeof(reuse));

    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    addr.sin_port = htons(port);

    if (bind(sock, (struct sockaddr *)&addr, sizeof(addr)) != 0) {
        perror("bind");
        CLOSE_SOCKET(sock);
        mesh_keypair_free(recipient_key); mesh_keypair_free(sender_pubkey);
        return 1;
    }

    printf("=== qnx-mesh-bridge example receiver ===\n");
    printf("Listening on UDP port %u\n", port);
    printf("Recipient key : %s\n", recipient_pem_path);
    printf("Sender key    : %s\n", sender_pem_path ? sender_pem_path : "(none - signatures not verified)");
    printf("Waiting for frames from qnx-mesh-bridge...\n");

    int frame_no = 0, ok = 0, bad = 0;
    uint8_t buf[MESH_MAX_FRAME_LENGTH];

    while (1) {
        struct sockaddr_in from;
#ifdef _WIN32
        int from_len = (int)sizeof(from);
#else
        socklen_t from_len = sizeof(from);
#endif
        int n = (int)recvfrom(sock, (char *)buf, (int)sizeof(buf), 0,
                              (struct sockaddr *)&from, &from_len);
        if (n <= 0) continue;

        frame_no++;
        if (process_frame(buf, (size_t)n, recipient_key, sender_pubkey, frame_no) == 0) ok++;
        else bad++;

        if (max_frames > 0 && frame_no >= max_frames) {
            printf("\n=== received %d frame(s): %d valid, %d invalid ===\n",
                   frame_no, ok, bad);
            break;
        }
    }

    CLOSE_SOCKET(sock);
    mesh_keypair_free(recipient_key);
    mesh_keypair_free(sender_pubkey);
    return (bad == 0) ? 0 : 1;
}
