/*
 * mesh_node.c — Bridgewise Mesh Cloud node registration
 *
 * Registers this device with the Cloud so it can route frames for it and seal
 * replies back to its key. Mirrors the SDK's SdkApi.registerNode():
 *
 *   proof = ECDSA-P256 over
 *     "bwmesh-node-register-v1\n{app_key}\n{install_id}\n{ts_ms}\n{hex sha256(reply key SPKI DER)}"
 *
 * The reply is JSON; only the fields we need are parsed (no JSON library in
 * the bridge, and the Cloud's shape is stable).
 */

#include "mesh_node.h"
#include "mesh_crypto.h"

#include <openssl/evp.h>
#include <openssl/pem.h>
#include <openssl/bio.h>
#include <openssl/sha.h>
#include <openssl/err.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#ifdef _WIN32
  #include <winsock2.h>
  #include <ws2tcpip.h>
  typedef SOCKET socket_t;
  #define INVALID_SOCK INVALID_SOCKET
  #define CLOSE_SOCKET closesocket
#else
  #include <unistd.h>
  #include <sys/socket.h>
  #include <netinet/in.h>
  #include <netdb.h>
  #include <arpa/inet.h>
  typedef int socket_t;
  #define INVALID_SOCK (-1)
  #define CLOSE_SOCKET close
#endif

/* --- small helpers ------------------------------------------------------ */

static int hex_val(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

int mesh_node_parse_hex8(const char *hex, uint8_t out[8])
{
    if (!hex || strlen(hex) != 16) return -1;
    for (int i = 0; i < 8; i++) {
        int hi = hex_val(hex[2 * i]), lo = hex_val(hex[2 * i + 1]);
        if (hi < 0 || lo < 0) return -1;
        out[i] = (uint8_t)((hi << 4) | lo);
    }
    return 0;
}

static void hex_encode(const uint8_t *in, size_t len, char *out)
{
    static const char *T = "0123456789abcdef";
    for (size_t i = 0; i < len; i++) {
        out[2 * i] = T[in[i] >> 4];
        out[2 * i + 1] = T[in[i] & 0x0F];
    }
    out[2 * len] = '\0';
}

/* Read a whole PEM file. Returns the buffer (caller frees) or NULL. */
static char *read_file(const char *path)
{
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (n <= 0 || n > 1000000) { fclose(f); return NULL; }
    char *buf = malloc((size_t)n + 1);
    if (!buf) { fclose(f); return NULL; }
    size_t got = fread(buf, 1, (size_t)n, f);
    fclose(f);
    buf[got] = '\0';
    return buf;
}

/* SPKI DER of a PEM public key, for the proof hash. */
static int public_key_der(const char *pem, uint8_t **der_out, size_t *len_out)
{
    BIO *bio = BIO_new_mem_buf(pem, -1);
    if (!bio) return -1;
    EVP_PKEY *pkey = PEM_read_bio_PUBKEY(bio, NULL, NULL, NULL);
    BIO_free(bio);
    if (!pkey) return -1;
    unsigned char *der = NULL;
    int len = i2d_PUBKEY(pkey, &der);
    EVP_PKEY_free(pkey);
    if (len <= 0 || !der) return -1;
    *der_out = der;
    *len_out = (size_t)len;
    return 0;
}

/* The public half of a PEM private key, as PEM. The Cloud checks the frame
 * signature against this key, so it must be the public key, not the private
 * one the frames are signed with. */
static char *public_key_pem(const char *priv_pem)
{
    BIO *bio = BIO_new_mem_buf(priv_pem, -1);
    if (!bio) return NULL;
    EVP_PKEY *pkey = PEM_read_bio_PrivateKey(bio, NULL, NULL, NULL);
    BIO_free(bio);
    if (!pkey) return NULL;

    BIO *out = BIO_new(BIO_s_mem());
    if (!out) { EVP_PKEY_free(pkey); return NULL; }
    if (!PEM_write_bio_PUBKEY(out, pkey)) {
        BIO_free(out);
        EVP_PKEY_free(pkey);
        return NULL;
    }
    EVP_PKEY_free(pkey);

    char *data = NULL;
    long len = BIO_get_mem_data(out, &data);
    char *pem = NULL;
    if (len > 0 && data) {
        pem = malloc((size_t)len + 1);
        if (pem) {
            memcpy(pem, data, (size_t)len);
            pem[len] = '\0';
        }
    }
    BIO_free(out);
    return pem;
}

/* Escape a JSON string value. PEM keys contain newlines, and a raw newline
 * inside a JSON string makes the whole document unparseable. */
static void json_escape(const char *in, char *out, size_t out_max)
{
    size_t o = 0;
    for (size_t i = 0; in[i] && o + 3 < out_max; i++) {
        char c = in[i];
        if (c == '"' || c == '\\') {
            out[o++] = '\\';
            out[o++] = c;
        } else if (c == '\n') {
            out[o++] = '\\'; out[o++] = 'n';
        } else if (c == '\r') {
            out[o++] = '\\'; out[o++] = 'r';
        } else if (c == '\t') {
            out[o++] = '\\'; out[o++] = 't';
        } else {
            out[o++] = c;
        }
    }
    out[o] = '\0';
}

/* Find a JSON key exactly: the match must not be the tail of a longer key
 * ("data" must not match inside "data_enabled"). Returns the position of the
 * key's opening quote, or NULL. */
static const char *json_str_ptr(const char *json, const char *key)
{
    char pat[64];
    snprintf(pat, sizeof(pat), "\"%s\"", key);
    const char *p = json;
    while ((p = strstr(p, pat)) != NULL) {
        if (p == json || p[-1] != '_') return p;
        p += strlen(pat);
    }
    return NULL;
}

/* Pull a string field out of a flat JSON object: "key":"value".
 * The key must match exactly: "node_id" must not match inside "mesh_node_id".
 * JSON escapes a forward slash as "\/", which is common inside PEM keys. */
static int json_str(const char *json, const char *key, char *out, size_t out_max)
{
    const char *p = json_str_ptr(json, key);
    if (!p) return -1;
    p = strchr(p + strlen(key) + 2, '"');
    if (!p) return -1;
    p++;
    size_t o = 0;
    while (*p && *p != '"' && o + 1 < out_max) {
        if (*p == '\\' && p[1]) {
            switch (p[1]) {
                case '/': case '"': case '\\':
                    p++;              /* keep the character as-is */
                    break;
                case 'n': out[o++] = '\n'; p += 2; continue;
                case 'r': out[o++] = '\r'; p += 2; continue;
                case 't': out[o++] = '\t'; p += 2; continue;
                default: p++; break;
            }
        }
        out[o++] = *p++;
    }
    out[o] = '\0';
    return 0;
}

/* --- HTTP POST ---------------------------------------------------------- */

/* Split "http://host:port/path" into host, port and path. */
static int split_url(const char *url, char *host, size_t host_max,
                     char *port, size_t port_max, char *path, size_t path_max)
{
    const char *p = strstr(url, "://");
    p = p ? p + 3 : url;
    const char *slash = strchr(p, '/');
    const char *host_end = slash ? slash : p + strlen(p);

    const char *colon = memchr(p, ':', (size_t)(host_end - p));
    if (colon) {
        size_t hl = (size_t)(colon - p);
        if (hl >= host_max) return -1;
        memcpy(host, p, hl);
        host[hl] = '\0';
        snprintf(port, port_max, "%.*s", (int)(host_end - colon - 1), colon + 1);
    } else {
        size_t hl = (size_t)(host_end - p);
        if (hl >= host_max) return -1;
        memcpy(host, p, hl);
        host[hl] = '\0';
        snprintf(port, port_max, "80");
    }
    if (slash) snprintf(path, path_max, "%s", slash);
    else snprintf(path, path_max, "/");
    return 0;
}

static int http_post(const char *base_url, const char *path_suffix,
                     const char *app_key, const char *body,
                     char *resp, size_t resp_max)
{
    char host[256], port[16], path[1024];
    if (split_url(base_url, host, sizeof(host), port, sizeof(port),
                  path, sizeof(path)) != 0) {
        fprintf(stderr, "[node] Invalid cloud URL: %s\n", base_url);
        return -1;
    }
    /* Join the base path and the suffix with exactly one slash: a double
     * slash makes Laravel answer 404. */
    {
        size_t plen = strlen(path);
        while (plen > 0 && path[plen - 1] == '/') path[--plen] = '\0';
        const char *sfx = path_suffix;
        while (*sfx == '/') sfx++;
        if (plen == 0) {
            snprintf(path, sizeof(path), "/%s", sfx);
        } else {
            snprintf(path + plen, sizeof(path) - plen, "/%s", sfx);
        }
    }

    struct addrinfo hints = {0}, *res = NULL;
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    if (getaddrinfo(host, port, &hints, &res) != 0 || !res) {
        fprintf(stderr, "[node] Cannot resolve %s:%s\n", host, port);
        return -1;
    }

    socket_t s = socket(res->ai_family, res->ai_socktype, res->ai_protocol);
    if (s == INVALID_SOCK) { freeaddrinfo(res); return -1; }
    if (connect(s, res->ai_addr, (int)res->ai_addrlen) != 0) {
        fprintf(stderr, "[node] Cannot connect to %s:%s\n", host, port);
        CLOSE_SOCKET(s);
        freeaddrinfo(res);
        return -1;
    }
    freeaddrinfo(res);

    size_t blen = strlen(body);
    char header[1024];
    int hlen = snprintf(header, sizeof(header),
        "POST %s HTTP/1.1\r\n"
        "Host: %s:%s\r\n"
        "X-Mesh-App-Key: %s\r\n"
        "Content-Type: application/json\r\n"
        "Content-Length: %zu\r\n"
        "Connection: close\r\n"
        "\r\n", path, host, port, app_key, blen);

    if (send(s, header, (size_t)hlen, 0) < 0 ||
        send(s, body, blen, 0) < 0) {
        fprintf(stderr, "[node] Failed to send request\n");
        CLOSE_SOCKET(s);
        return -1;
    }
    fprintf(stderr, "[node] POST %s%s (%zu byte body)\n", host, path, blen);

    size_t off = 0;
    while (off + 1 < resp_max) {
        int n = (int)recv(s, resp + off, (int)(resp_max - off - 1), 0);
        if (n <= 0) break;
        off += (size_t)n;
    }
    resp[off] = '\0';
    CLOSE_SOCKET(s);
    return 0;
}

/* --- registration ------------------------------------------------------- */

int mesh_node_register(const char *app_key,
                       const char *base_url,
                       const char *install_id,
                       const char *sign_pem,
                       const char *reply_pem,
                       const char *package_name,
                       mesh_node_info_t *out)
{
    if (!app_key || !base_url || !install_id || !sign_pem || !reply_pem || !out) {
        fprintf(stderr, "[node] Missing registration arguments\n");
        return -1;
    }
    memset(out, 0, sizeof(*out));

    /* The reply key's SPKI DER is hashed into the proof message. */
    uint8_t *der = NULL;
    size_t der_len = 0;
    if (public_key_der(reply_pem, &der, &der_len) != 0) {
        fprintf(stderr, "[node] Cannot read the reply public key (PEM expected)\n");
        return -1;
    }
    uint8_t digest[SHA256_DIGEST_LENGTH];
    SHA256(der, der_len, digest);
    free(der);

    char reply_hash[65];
    hex_encode(digest, sizeof(digest), reply_hash);

    /* The proof is signed by the key that signs frames. */
    mesh_keypair_t *signer = mesh_keypair_load_pem(sign_pem, strlen(sign_pem));
    if (!signer) {
        fprintf(stderr, "[node] Cannot read the signing key (PEM expected)\n");
        return -1;
    }

    uint64_t ts = (uint64_t)time(NULL) * 1000;
    char msg[1024];
    int mlen = snprintf(msg, sizeof(msg),
        "bwmesh-node-register-v1\n%s\n%s\n%llu\n%s",
        app_key, install_id, (unsigned long long)ts, reply_hash);
    if (mlen <= 0 || (size_t)mlen >= sizeof(msg)) {
        mesh_keypair_free(signer);
        fprintf(stderr, "[node] Proof message too long\n");
        return -1;
    }

    uint8_t sig[64];
    if (mesh_sign(signer, (const uint8_t *)msg, (size_t)mlen, sig) != 0) {
        mesh_keypair_free(signer);
        fprintf(stderr, "[node] Failed to sign the registration proof\n");
        return -1;
    }
    mesh_keypair_free(signer);

    char sig_b64[128];
    {
        static const char *T = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
        size_t o = 0;
        for (size_t i = 0; i < sizeof(sig); i += 3) {
            uint32_t v = (uint32_t)sig[i] << 16;
            int have = 1;
            if (i + 1 < sizeof(sig)) { v |= (uint32_t)sig[i + 1] << 8; have++; }
            if (i + 2 < sizeof(sig)) { v |= (uint32_t)sig[i + 2]; have++; }
            sig_b64[o++] = T[(v >> 18) & 0x3F];
            sig_b64[o++] = T[(v >> 12) & 0x3F];
            sig_b64[o++] = have > 1 ? T[(v >> 6) & 0x3F] : '=';
            sig_b64[o++] = have > 2 ? T[v & 0x3F] : '=';
        }
        sig_b64[o] = '\0';
    }

    char esc_sign[3000], esc_reply[3000];
    /* The Cloud verifies frame signatures against the node's PUBLIC key, and
     * the registration proof is signed with the PRIVATE one. */
    char *sign_pub_pem = public_key_pem(sign_pem);
    if (!sign_pub_pem) {
        fprintf(stderr, "[node] Cannot derive the public key from the signing key\n");
        return -1;
    }
    json_escape(sign_pub_pem, esc_sign, sizeof(esc_sign));
    free(sign_pub_pem);
    json_escape(reply_pem, esc_reply, sizeof(esc_reply));

    char body[9000];
    int blen = snprintf(body, sizeof(body),
        "{\"install_id\":\"%s\",\"public_key\":\"%s\",\"reply_public_key\":\"%s\","
        "\"timestamp\":%llu,\"proof\":\"%s\",\"package_name\":\"%s\"}",
        install_id, esc_sign, esc_reply, (unsigned long long)ts, sig_b64,
        package_name ? package_name : "");
    if (blen <= 0 || (size_t)blen >= sizeof(body)) {
        fprintf(stderr, "[node] Registration request too long\n");
        return -1;
    }

    char resp[8192];
    if (http_post(base_url, "/api/v1/nodes", app_key, body, resp, sizeof(resp)) != 0) {
        return -1;
    }

    /* The body starts after the HTTP headers. */
    char *json = strstr(resp, "\r\n\r\n");
    json = json ? json + 4 : resp;

    /* The Cloud wraps the reply in a "data" object. Match the key exactly:
     * "data" must not match inside "data_enabled". */
    char *data = json_str_ptr(json, "data");
    if (data) {
        char *brace = strchr(data, '{');
        if (brace) json = brace;
    }

    if (json_str(json, "node_id", out->node_id, sizeof(out->node_id)) != 0) {
        /* The Cloud also uses "mesh_node_id". */
        if (json_str(json, "mesh_node_id", out->node_id, sizeof(out->node_id)) != 0) {
            fprintf(stderr, "[node] Registration failed: %.200s\n", json);
            return -1;
        }
    }
    json_str(json, "dest_id", out->dest_id, sizeof(out->dest_id));
    json_str(json, "cloud_public_key", out->cloud_public_key, sizeof(out->cloud_public_key));
    fprintf(stderr, "[node] reply: node_id=%s dest_id=%s cloud_key_len=%zu\n",
            out->node_id, out->dest_id, strlen(out->cloud_public_key));
    return 0;
}
