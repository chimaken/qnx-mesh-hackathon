# qnx-meshNX SDP 8.0 —-bridge

** OpenSSL is included inQNX Global Hack the toolchain
athon 2026 — Bridg```

### Compile

```bash
cd qnx-mewise Mesh Entry**esh-bridge

*Track: Developer Tooling and Host Toolsmake            # builds ./*

A host-sideqnx-mesh-bridge
make C utility that bridges QNX 8. test       # runs unit tests against routed0 embedded devices to-vectors.json
make the [Bridgewise Mesh](https clean      # removes://mesh.lor build artifacts
```apay

### Run

.io) network,```bash
# enabling offline-first telemetry and command delivery Generate test keys first (or when the local network is down.

## Problem

QNX use your own PEM files powers 20)
openssl ecparam -genkey0M -name prime256v1+ embedded devices in safety -noout -out node_key.pem-critical systems (medical
openssl ec -in node_key.pem, automotive, avionics, industrial -pubout -out node_pub). These devices often operate where Wi-Fi/cellular is unreliable.pem

# Run the bridge (s or intentionally air-gends heart-rate telemetry every 5 secondsapped. When the network drops, telemetry is via UDP)
./qnx-m lost and remote commandsesh-bridge \
  -d cannot be delivered. There is no lightweight b1d9e4a7, secure, multi-hop relayc2f80316 layer that uses nearby phones as opportunistic gateways. \
  -

## Solution

h 127.0.0.1 \`qnx-mesh-bridge` reads sensor telemetry from a Q
  -p 987NX process, encodes it into Bridg6 \
 ewise Mesh -k v2 routed frames node_key.pem \ (ECIES envelope +
  -i ECDSA P-2 5 \
  -n 56 signature), and10
```

### emits them over UDP or BLE HCI to a nearby Command-line options

| Flag Android phone running the | Description | Default |
 Bridgewise Mesh|---|---|---|
 SDK. The phone relays the frame through the mesh (multi-hop| `-d <hex>` | Organisation BLE) to a dest_id (16 gateway with internet, which uploads it to the Mesh hex chars) | `b1d Cloud for routing to9e4a7c2f the destination organisation.80316` |


Replies travel back: Cloud →| `-h <host>` | UDP gateway phone → BLE relay hops → companion destination host | `127. app → UDP →0.0.1` |
 QNX device.

## Architecture

```
┌────────| `-p <port>` | UDP destination port | `9876──────────┐` |
| `-i <sec    UDP/BLE     ┌─────────────────────┐>` | Sensor read interval | `5` |    BLE mesh   
| `-k ┌──────────── <path>` |──┐   Node private HTTPS   ┌─────────────────── key PEM file |┐
│  (required QNX Device     ) |
| `-n <count │ ─────────>` | Max readings────▶ │  to send (0 = infinite) | `0` |
| `-t` Companion Android   │ | Use BLE transport (stub) | ─────────────▶ │  Relay UDP |
| `--help` | Show usage | phones │ ────────▶ │ — |

## Companion Android App

See  Bridgewise `qnx-m Mesh  │
│  (qnxesh-companion/-mesh-bridgeREADME.md` for build and setup instructions│ ◀─────────────. The companion app:

 │  (qnx-mesh-companion)1. Listens on UDP port │ ◀───────────── │ 9876 for sealed mesh (SDK nodes)  │ frames from the bridge
2. Inject ◀──────── │s each frame into the mesh  Cloud            │
│   C host via `BridgewiseMesh.send utilFrame()`
3. Receives replies)   │                │                      │                from the mesh and forwards │               │           them back to the bridge over UDP

 │  mesh.lorapay.io  │## Demo Scenario (3
└──────────────────┘-minute video)

1. **Setup                └────────:** QNX medical───────────── device simulator┘                └ running on Linux/QEMU,──────────────┘           └───────────────────┘
```

### Components

| two Android phones with
   the Component | Language | Purpose companion app and mesh |
|--- SDK installed,|---|---|
| ` hospital Wi-Fi routerqnx-mesh.
2. **Normal operation-bridge/` | C11 +:** Heart-rate telemetry flows OpenSSL 3.x | Frame every 5 seconds through Wi encoding, sensor simulation,-Fi → cloud
 UDP/BLE output   dashboard shows |
| `qnx-mesh-com live patient data.panion/` |
3 Kotlin. **Network failure (Android) |:** Disconnect the UDP Wi-Fi router. listener, mesh SDK The injection, reply forwarding |
| ` bridge detects no route andmesh-sdk/`
   switches to | Kotlin / Python | UDP output to the companion phone Reference protocol implementation (existing, not modified.
4. **Mesh relay:**) |
| ` Telemetry continues flowing through Phone Amesh-cloud/` | PHP (L →aravel BLE → Phone B → internet 13)
   → cloud | Organisation routing, webhook delivery (existing dashboard. No data loss) |

## Protocol

Implements.
5. **Reply Brid pathgewise Mesh v2:** Cloud sends an alert acknowledgement routed frames per ` back through the samemesh-sdk/docs/DES mesh path
   to the QIGN.md`:

```NX device.


frame = header## Protocol Details

This implementation follows the_v1(version=2, 5 Bridgewise Mesh6 bytes) || v2 routed frame specification exactly:

 dest- **Header_id (8 bytes:** 56) || envelope ( bytes (bigvariable) || signature (64 bytes-endian), version byte `0x)
```

02`
- **Header**: big-endian- **Routing:** 8-byte, matches Python struct `> `destBBBBBB16_id` appended after the v1 headers
- **Envelope8s8s8:** ECIES (ECDH P-sQH`
256 →- HKDF-SHA **Envelope**: ECIES256 → AES-25 — ECDH P-256-GCM)
- **Signature6 →:** ECDSA P HKDF-SHA-256256(salt raw r||s with low-S normalization=packet_id, info (=`lorapay-mesh-v1`) → AES-256-GCM
- **Signature**: ECDSA P-256 raw r||s with low-S normalization, SHA-256 over signing input
- **Signing input64 bytes)
- **Signing**: routed header (ttl input:** Header with ttl, hop_count, last/hop_count/last_hop_id_hop_id, gateway_id zeroed) ||/gateway_id zeroed + envelope
- ** dest_id + envelopeAAD**: packet_id (1
- **AAD:** packet_id (16 bytes6) || originator_id (8) = 24) || originator_id (8 bytes bytes
- **)
- **Max frame size**:Max frame size:** 40 4096 bytes

96 bytes

Test vectors validated against `meshTest vectors validated against `mesh-sdk/-sdk/protocol/routedprotocol/routed-vectors.json`.

-vectors.json`.

## Build

## Testing

```bash
make test
```

The### Prerequisites

- GCC or Clang (C11 support)
- OpenSSL 3.x development test suite validates:
- Frame libraries
- Make

On encode/decode round-trip
 Debian/Ubuntu:
```- Signing input constructionbash
sudo apt (zeroed relay install build-essential libssl-dev
```

On QNX SD fields)
- AP 8.0: OpenSSL isAD computation
- Sensor included in the tool JSON encoding
- ECDSA signchain. Cross-/verify with test vectorcompile with:
```bash
 keys
- Tampermake CC=qcc CFLAGS="-V gcc detection (modified dest_ntox86_id fails_64 -Wall - verification)

## LicenseO2 -std=c11"
```



MIT — see [### Compile

```bash
cd qLICENSE](LICENSE).

## Submission Checklist

- [nx-mesh-bridgex] Public GitHub
make
```

### repo with MIT license
- [ Run tests

Validx] README withates frame encode/decode setup and against the official Python demo instructions
- test vectors:

 [ ] Written summary (1```bash
make-2 pages) test
```

## Usage

```bash
./ — see `docs/SUMMARY.md`
- [ ] YouTube demo videoqnx-mesh-bridge [options]

Options under 3 minutes:
  -d <
- [x] Registered at Qdest_id>    Organisation routing ID (1NX Global Hack6 hexathon 20 chars)
 26 on Dev -h <hostpost
