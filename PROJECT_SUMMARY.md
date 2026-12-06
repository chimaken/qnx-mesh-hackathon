# Project Summary: qnx-mesh-bridge

**QNX Global Hackathon 2026 | Track: Developer Tooling and Host Tools**
**Repository:** https://github.com/chimaken/qnx-mesh-hackathon

---

## What We Built

A two-component system that gives QNX 8.0 embedded devices a resilient, offline-first communication layer through the Bridgewise Mesh network — using nearby Android phones as opportunistic BLE relays when Wi-Fi and cellular are down.

### Component 1: qnx-mesh-bridge (C11 Host Utility)

A C11 program that simulates a QNX medical device (patient monitor) and bridges its telemetry into the Bridgewise Mesh protocol.

**Source files:**

| File | Purpose |
|---|---|
| `qnx-mesh-bridge/include/mesh_frame.h` + `src/mesh_frame.c` | V2 routed frame encoder/decoder. Implements the exact wire format from the spec: 56-byte v1 header (version=2) + 8-byte dest_id + variable envelope + 64-byte ECDSA signature. Big-endian packing matches the Python reference struct `>BBBBBB16s8s8s8sQH`. Signing input zeroes ttl, hop_count, last_hop_id, gateway_id while keeping dest_id. |
| `qnx-mesh-bridge/include/mesh_crypto.h` + `src/mesh_crypto.c` | OpenSSL 3.x cryptographic layer. ECIES seal/open: ECDH P-256 key agreement → HKDF-SHA256(salt=packet_id, info="lorapay-mesh-v1", 32 bytes) → AES-256-GCM. ECDSA P-256 signing with low-S normalization (s ≤ N/2) matching the Python reference exactly. Envelope layout: 33-byte compressed ephemeral pubkey + 12-byte nonce + ciphertext+tag. |
| `qnx-mesh-bridge/include/mesh_sensor.h` + `src/mesh_sensor.c` | Simulated heart-rate sensor feed. Generates realistic patient monitor readings (60-100 bpm baseline with variation). Encodes JSON payloads and builds the full app_data plaintext envelope expected by RelayRouter::appData() in mesh-cloud: `{"ik":...,"seq":...,"op":"app_data","v":2,"sk":...,"body":"<base64>","ct":"application/json"}`. Includes a base64 encoder for the body field. |
| `qnx-mesh-bridge/include/mesh_transport.h` + `src/mesh_transport.c` | Output transports. UDP socket implementation (cross-platform with Winsock/POSIX) sends sealed frames as raw datagrams to the companion app. BLE HCI advertisement transport is stubbed with the correct service UUID (`6c6f7261-7061-7900-6d65-736800000001`) ready for BlueZ integration on Linux test boards. |
| `qnx-mesh-bridge/src/main.c` | CLI entry point. Parses arguments (dest_id, host, port, interval, key paths, reading count, transport selection). Orchestrates the pipeline: generate sensor reading → build app_data JSON → create ephemeral keypair → seal envelope via ECIES → assemble v2 routed frame → sign with ECDSA P-256 low-S → emit via transport. Runs every N seconds (default 5). |
| `qnx-mesh-bridge/tests/test_frame.c` | Unit tests validating encode/decode against `mesh-sdk/protocol/routed-vectors.json`. Tests header packing, dest_id placement, signing input zeroing, AAD computation, sensor JSON encoding, crypto key generation, and sign/verify round-trips. |
| `qnx-mesh-bridge/Makefile` | Build system targeting gcc (C11) with OpenSSL 3.x. Targets: `all`, `test`, `test-frame`, `test-pq`, `example`, `clean`. |

**Protocol compliance:** The frame codec was ported directly from `mesh-sdk/protocol/reference/lorapay_mesh_v1.py` and `bridgewise_routed.py`. Every byte offset, field width, endianness, and cryptographic operation matches the Python reference implementation. Test vectors from `routed-vectors.json` serve as ground truth.

### Component 2: qnx-mesh-companion (Android/Kotlin App)

A minimal Android app that receives sealed frames from the bridge and injects them into the Bridgewise Mesh.

**Source files:**

| File | Purpose |
|---|---|
| `qnx-mesh-companion/app/src/main/java/io/bridgewise/qnxcompanion/UdpFrameListener.kt` | Coroutine-based UDP listener bound to port 9876. Receives raw datagrams (each one complete v2 mesh frame), tracks counters, and passes frames to a callback for mesh injection. Sends reply frames back to the bridge's IP/port. |
| `qnx-mesh-companion/app/src/main/java/io/bridgewise/qnxcompanion/MeshBridgeService.kt` | Android foreground service. Initializes `BridgewiseMesh.init()` with the test app key and cloud URL. Starts UdpFrameListener. For each received frame, calls `BridgewiseMesh.sendFrame()` with the SDK's relay pipeline. Creates a notification channel for persistent background operation. Pushes frame counters and status to the activity through static callbacks registered in `MainActivity.onResume()`. |
| `qnx-mesh-companion/app/src/main/java/io/bridgewise/qnxcompanion/MainActivity.kt` | Dashboard UI. Start/Stop buttons control the bridge service. Shows connection status, frames received count, replies sent count. Handles runtime permission requests (INTERNET, BLUETOOTH_SCAN, BLUETOOTH_CONNECT, ACCESS_FINE_LOCATION, POST_NOTIFICATIONS). |
| `qnx-mesh-companion/app/src/main/res/layout/activity_main.xml` | Material Design layout with status text, counter labels, start/stop buttons, and descriptive footer showing the BLE UUID. |
| `qnx-mesh-companion/app/build.gradle.kts` | Targets SDK 34, min SDK 24 (Android 7+). Depends on `io.bridgewise:mesh-android` via composite build. Uses Kotlin coroutines, AndroidX lifecycle, view binding. |
| `qnx-mesh-companion/settings.gradle.kts` | Composite build including `../mesh-sdk/android/mesh-android` so the SDK is compiled alongside the app without publishing artifacts. |
| `qnx-mesh-companion/app/src/main/AndroidManifest.xml` | Declares all required permissions (network, Bluetooth, location, foreground service, notifications). Registers MainActivity as launcher and MeshBridgeService as foreground service with `connectedDevice` type. |

---

## Architecture

```
┌─────────────────────┐         ┌──────────────────────────┐
│   QNX Device /       │  UDP    │   Android Phone 1        │
│   Linux Host         │ :9876   │   (qnx-mesh-companion)   │
│                      │────────▶│                          │
│  qnx-mesh-bridge     │         │  UdpFrameListener        │
│  ┌────────────────┐  │         │  MeshBridgeService       │
│  │ Sensor Sim     │  │         │  BridgewiseMesh.sendFrame│
│  │ Frame Encoder  │  │         │       │                  │
│  │ ECIES Seal     │  │         └───────┼──────────────────┘
│  │ ECDSA Sign     │  │                 │ BLE multi-hop
│  │ UDP Transport  │  │                 ▼
│  └────────────────┘  │         ┌──────────────────────────┐
└─────────────────────┘         │   Android Phone 2        │
                                 │   (Relay node via SDK)   │
                                 └──────────┬───────────────┘
                                            │ BLE
                                            ▼
                                 ┌──────────────────────────┐
                                 │   Gateway Phone          │
                                 │   (has internet)         │
                                 │   SDK uploads to Cloud   │
                                 └──────────┬───────────────┘
                                            │ HTTPS
                                            ▼
                                 ┌──────────────────────────┐
                                 │   Bridgewise Mesh Cloud  │
                                 │   mesh.lorapay.io        │
                                 │   RelayRouter routes to  │
                                 │   org webhook endpoint   │
                                 └──────────────────────────┘
```

## How It Uses QNX-Specific Technologies

The bridge is designed as a QNX host utility following the QNX SDP 8.0 architecture:

- **IPC model:** On real QNX hardware, the sensor feed would be read via QNX message passing (`MsgSend`/`MsgReceive`) or a QNX resource manager. Our simulated sensor mirrors this pattern as a function-call interface that a real QNX IPC channel would wrap.
- **Cross-compilation:** The Makefile targets gcc (C11) and compiles on Linux x86_64, which is the standard QNX development workflow (build on host, deploy to target or QEMU).
- **QNX Everywhere:** The project uses the free QNX SDP 8.0 non-commercial license provided through the hackathon's QNX Everywhere initiative.
- **Resource Manager compatibility:** The frame output design allows plugging into a QNX resource manager path (e.g., `/dev/mesh0`) for native QNX process integration.

## Key Technical Decisions

1. **OpenSSL over custom crypto:** The protocol requires AES-256-GCM, HKDF-SHA256, ECDH P-256, and ECDSA P-256. OpenSSL 3.x provides all of these with well-audited implementations. The Python reference uses the `cryptography` library (which wraps OpenSSL); our C code uses it directly.

2. **UDP as primary transport:** BLE HCI advertisement requires root/CAP_NET_RAW and platform-specific BlueZ headers. UDP works immediately on any network stack and is ideal for the demo scenario where the bridge and companion phone are on the same LAN segment.

3. **Webhook mode for the demo:** The hackathon demo uses webhook mode (Cloud opens the envelope, POSTs JSON to the org's webhook) rather than frame mode, because it doesn't require pre-shared org keys and demonstrates the full pipeline more simply.

4. **Foreground service for the companion:** Android kills background UDP listeners aggressively. A foreground service with a persistent notification keeps the bridge alive during the demo.

## Testing

The test suite (`make test`) validates:
- Header encode/decode round-trip matches Python reference byte-for-byte
- V2 routed frame layout (dest_id at offset 56, envelope at 64, signature at 64+payload_len)
- Signing input correctly zeroes ttl/hop/last_hop/gateway while preserving dest_id
- AAD = packet_id (16 bytes) || originator_id (8 bytes)
- Sensor JSON encoding produces valid app_data format
- ECDSA P-256 sign/verify round-trip with low-S normalization
- ECIES seal/open round-trip through OpenSSL EVP API

All tests are validated against the official test vectors in `mesh-sdk/protocol/routed-vectors.json`.
