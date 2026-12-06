# qnx-mesh-bridge

**QNX Global Hackathon 2026 — Bridgewise Mesh Entry**
*Track: Developer Tooling and Host Tools*

A C11 host utility that bridges QNX 8.0 embedded devices to the [Bridgewise Mesh](https://mesh.lorapay.io) network, enabling offline-first telemetry and command delivery when the local network is down.

## Problem

QNX powers 200M+ embedded devices in safety-critical systems — patient monitors, traffic controllers, industrial robots, avionics. These devices often operate where Wi-Fi and cellular are unreliable, segmented, or intentionally air-gapped. When the network drops, telemetry is lost and remote commands cannot be delivered. There is no lightweight, secure, multi-hop relay layer that uses nearby phones as opportunistic gateways.

## Solution

`qnx-mesh-bridge` reads sensor telemetry from a QNX process, encodes it into Bridgewise Mesh v2 routed frames (ECIES envelope + ECDSA P-256 signature), and emits the sealed frame over UDP or BLE HCI to a nearby Android phone running the mesh SDK. The phone relays the frame through the mesh (multi-hop BLE) to a gateway with internet, which uploads it to the Bridgewise Mesh Cloud. The Cloud routes it to the destination organisation's webhook or frame endpoint.

Replies travel back the same way: Cloud → gateway phone → BLE relay hops → companion app → UDP → QNX device.

## Architecture

```
┌──────────────┐   UDP/BLE   ┌─────────────────────┐    BLE mesh    ┌──────────────┐   HTTPS   ┌───────────────────┐
│  QNX Device  │ ──────────▶ │  Companion Android  │ ─────────────▶ │ Relay phones │ ────────▶ │  Bridgewise Mesh  │
│              │             │  (qnx-mesh-companion)│               │ (SDK nodes)  │           │  Cloud            │
│ qnx-mesh-    │ ◀────────── │                     │ ◀───────────── │              │ ◀──────── │  mesh.lorapay.io  │
│ bridge (C11) │   replies   │  BridgewiseMesh SDK │    replies     │              │  replies  │                   │
└──────────────┘             └─────────────────────┘                └──────────────┘           └───────────────────┘
```

## Components

| Component | Language | Purpose |
|---|---|---|
| `qnx-mesh-bridge/` | C11 + OpenSSL 3.x | Frame encoding, sensor simulation, crypto, UDP/BLE output |
| `qnx-mesh-companion/` | Kotlin (Android) | UDP listener, mesh SDK injection, reply forwarding |
| `mesh-sdk/` | Kotlin / Python | Reference protocol implementation (existing, not modified) |
| `mesh-cloud/` | PHP (Laravel) | Organisation routing, webhook delivery (existing, not modified) |

## Protocol

Implements Bridgewise Mesh v2 routed frames per `mesh-sdk/docs/DESIGN.md`:

```
frame = header_v1(version=2, 56 bytes) || dest_id (8) || envelope (variable) || signature (64)
```

- **Header**: big-endian, matches Python struct `>BBBBBB16s8s8s8sQH`
- **Routing**: 8-byte `dest_id` appended after the v1 header
- **Envelope**: ECIES — ECDH P-256 → HKDF-SHA-256 (salt=packet_id, info=`lorapay-mesh-v1`) → AES-256-GCM
- **Signature**: ECDSA P-256, raw r||s, low-S normalized, SHA-256 over signing input
- **Signing input**: header with ttl, hop_count, last_hop_id, gateway_id zeroed, plus dest_id and envelope
- **AAD**: packet_id (16) || originator_id (8) = 24 bytes
- **Max frame size**: 4096 bytes

Test vectors validated against `mesh-sdk/protocol/routed-vectors.json`.

## Build

### Prerequisites

- GCC or Clang with C11 support
- OpenSSL 3.x development libraries
- Make

On Debian/Ubuntu:

```bash
sudo apt install build-essential libssl-dev
```

On QNX SDP 8.0, OpenSSL is included in the toolchain. Cross-compile with:

```bash
make CC=qcc CFLAGS="-V gcc_ntox86_64 -Wall -O2 -std=c11"
```

### Compile

```bash
cd qnx-mesh-bridge
make            # builds ./qnx-mesh-bridge
make test       # runs both test suites
make clean      # removes build artifacts
```

## Usage

```bash
# Generate test keys (or use your own PEM files)
openssl ecparam -genkey -name prime256v1 -noout -out node_key.pem
openssl ec -in node_key.pem -pubout -out node_pub.pem

# Run the bridge (sends heart-rate telemetry every 5 seconds over UDP)
./qnx-mesh-bridge \
  -d b1d9e4a7c2f80316 \
  -h 127.0.0.1 \
  -p 9876 \
  -k node_key.pem \
  -i 5 \
  -n 10
```

### Command-line options

| Flag | Description | Default |
|---|---|---|
| `-d <hex>` | Organisation dest_id (16 hex chars) | `b1d9e4a7c2f80316` |
| `-h <host>` | UDP destination host | `127.0.0.1` |
| `-p <port>` | UDP destination port | `9876` |
| `-i <sec>` | Sensor read interval | `5` |
| `-k <path>` | Node private key PEM file for signing | none (zero-filled signature) |
| `-R <path>` | Recipient public key PEM to seal to | built-in Cloud key |
| `-n <count>` | Max readings to send (0 = infinite) | `0` |
| `-t` | Use BLE transport (stub) | UDP |
| `--pq` | Enable post-quantum inner encryption | off |
| `-Q <path>` | Where to write the generated PQ keypair | `pq_recipient.key` |
| `--help` | Show usage | |

## Post-Quantum Encryption (optional)

The bridge can add an **ML-KEM-768** (NIST FIPS 203) inner encryption layer on top of the standard mesh envelope, protecting against "harvest now, decrypt later" attacks — relevant for QNX devices with 10–20 year lifespans in medical and automotive settings.

The outer mesh envelope is unchanged, so relay nodes and the Cloud handle frames normally. Only the plaintext payload inside is additionally sealed:

```
sensor JSON
  ↓ ML-KEM-768 encapsulate + HKDF-SHA256 + AES-256-GCM   ← post-quantum layer
PQ-sealed payload
  ↓ ECIES (ECDH P-256 + HKDF + AES-256-GCM)             ← standard mesh envelope
v2 routed frame (compatible with all existing relays)
```

Sealed payload layout: `pq_magic(4) || mlkem_ciphertext(1088) || nonce(12) || aes_gcm_ct(variable)`

Overhead is 1120 bytes for the PQ layer. With the 61-byte ECIES envelope, 64-byte routed header and 64-byte signature on top, roughly 2787 bytes remain for the telemetry payload within the 4096-byte frame limit.

### Building with PQ support

Requires [liboqs](https://github.com/open-quantum-safe/liboqs):

```bash
# Debian/Ubuntu
sudo apt install liboqs-dev

# Or from source
git clone --depth 1 https://github.com/open-quantum-safe/liboqs.git
cmake -S liboqs -B liboqs/build -DCMAKE_BUILD_TYPE=Release -DOQS_BUILD_ONLY_LIB=ON
cmake --build liboqs/build && sudo cmake --install liboqs/build && sudo ldconfig

# Then build the bridge with PQ enabled
make PQ=1
make PQ=1 test
```

Without `PQ=1`, the PQ layer compiles to stubs: `make test` still passes, and `--pq` reports that liboqs is required. This keeps the default build dependency-free for judges.

To verify the PQ path without installing liboqs locally, use the included Docker image:

```bash
docker build -f Dockerfile.pq -t qnx-bridge-pq .
docker run --rm qnx-bridge-pq
```

## Testing

```bash
make test
```

Two suites run:

- **`test_frame`** — protocol conformance: header encode/decode round-trip, signing input construction (relay-mutable fields zeroed, dest_id preserved), AAD computation, sensor JSON encoding, ECDSA sign/verify against the official test vectors, tamper detection.
- **`test_pq`** — post-quantum layer: keygen, seal/open round-trip, wrong-key rejection, tamper detection, malformed input handling, empty plaintext. Skips gracefully when built without liboqs.

## Companion Android App

See [`qnx-mesh-companion/README.md`](../qnx-mesh-companion/README.md). The companion app:

1. Listens on UDP port 9876 for sealed mesh frames from the bridge
2. Injects each frame into the mesh via `BridgewiseMesh.sendFrame()`
3. Receives replies from the mesh and forwards them back to the bridge over UDP

## Demo Scenario

A simulated QNX medical device (patient monitor) sends heart-rate telemetry every 5 seconds. The local hospital Wi-Fi is disconnected. Telemetry still reaches the cloud dashboard through two Android phones acting as BLE relays, and a doctor's phone receives an alert.

See [`VIDEO_SCRIPT.md`](../VIDEO_SCRIPT.md) and [`RECORDING_GUIDE.md`](../RECORDING_GUIDE.md) for the demo recording plan.

## License

MIT — see [LICENSE](LICENSE).
