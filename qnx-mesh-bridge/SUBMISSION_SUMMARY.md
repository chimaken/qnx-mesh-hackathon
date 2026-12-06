# Bridgewise Mesh Bridge for QNX 8.0 — Written Summary

**QNX Global Hackathon 2026 | Track: Developer Tooling and Host Tools**

## Problem

QNX Neutrino RTOS powers over 200 million embedded devices in safety-critical environments: automotive instrument clusters, medical patient monitors, traffic signal controllers, industrial robotics, and avionics. These systems frequently operate in environments where Wi-Fi and cellular connectivity are unreliable, intentionally segmented for security, or fully air-gapped. When the network drops, telemetry data is silently lost and remote commands cannot be delivered until connectivity returns. There is no lightweight, cryptographically secure, multi-hop relay layer that allows nearby consumer devices (phones, tablets) to serve as opportunistic gateways for QNX-hosted embedded systems.

## Solution

We built **qnx-mesh-bridge**, a C11 host utility that bridges QNX 8.0 embedded devices to the Bridgewise Mesh network. It reads sensor telemetry from a QNX process, encodes each reading into a Bridgewise Mesh v2 routed frame with end-to-end encryption and authentication, and emits the sealed frame over UDP or BLE HCI advertisement to a nearby Android phone running our companion app (**qnx-mesh-companion**). That phone injects the frame into the mesh, where it is relayed hop-by-hop through other SDK-enabled phones via Bluetooth Low Energy until it reaches a gateway device with internet access. The gateway uploads the frame to the Bridgewise Mesh Cloud (mesh.lorapay.io), which routes it to the destination organisation's webhook or frame endpoint. Replies travel the reverse path back to the QNX device.

The entire relay chain works offline. No infrastructure is required beyond the phones already carried by people in the vicinity.

## Architecture

```
┌─────────────────┐         ┌──────────────────────┐         ┌────────────────┐         ┌────────────────────┐         ┌──────────────────┐
│   QNX 8.0       │  UDP /  │   Companion App      │   BLE   │   Relay Phones │   BLE   │   Gateway Phone    │  HTTPS  │   Bridgewise     │
│   Device        │  BLE    │   (Android/Kotlin)   │  Mesh   │   (SDK nodes)  │  Mesh   │   (internet)       │ ───────▶│   Mesh Cloud     │
│                 │ ──────▶ │                      │ ──────▶ │                │ ──────▶ │                    │         │                  │
│ qnx-mesh-bridge │ ◀────── │ qnx-mesh-companion   │ ◀────── │  (any app w/   │ ◀────── │  (uploads frames)  │ ◀───────│  Routes to org   │
│ (C11 + OpenSSL) │ replies │ (UDP listener + SDK) │ replies │   mesh SDK)    │ replies │                    │ replies │  webhook/frames  │
└─────────────────┘         └──────────────────────┘         └────────────────┘         └────────────────────┘         └──────────────────┘
```

### Data Flow

1. **Sensor Read**: `qnx-mesh-bridge` generates or reads telemetry (e.g., heart-rate BPM from a simulated patient monitor). On real QNX hardware, this would come from a QNX resource manager or IPC message channel (`MsgSend`/`MsgReceive`).
2. **Frame Encoding**: The telemetry JSON is base64-encoded into an `app_data` body, then wrapped in the Bridgewise Mesh v2 envelope plaintext format (`{"ik":"...","seq":N,"op":"app_data","v":2,"sk":"...","body":"...","ct":"application/json"}`).
3. **ECIES Seal**: An ephemeral P-256 keypair is generated. ECDH key agreement with the recipient's public key produces a shared secret. HKDF-SHA256 (salt=packet_id, info=`lorapay-mesh-v1`) derives a 256-bit AES key. AES-256-GCM encrypts the plaintext with AAD = packet_id || originator_id.
4. **Envelope Assembly**: compressed ephemeral pubkey (33 bytes) || nonce (12 bytes) || ciphertext+tag.
5. **Frame Header**: 56-byte v1 header with version byte set to 0x02, followed by 8-byte dest_id (organisation routing ID).
6. **ECDSA Signature**: SHA-256 hash of the signing input (header with ttl/hop_count/last_hop_id/gateway_id zeroed || envelope), signed with ECDSA P-256. The signature is normalized to low-S form (s <= N/2) per protocol requirements. Raw r||s encoding, 64 bytes.
7. **Transport**: The complete frame (header + dest_id + envelope + signature, max 4096 bytes) is sent via UDP socket to the companion app's listening port (default 9876), or emitted as a BLE HCI advertisement.
8. **Mesh Injection**: The companion app receives the frame and calls `BridgewiseMesh.sendFrame()` from the Android SDK, which broadcasts it over BLE using the mesh service UUID `6c6f7261-7061-7900-6d65-736800000001`.
9. **Relay & Upload**: Nearby phones running any SDK-enabled app pick up the frame and relay it. A phone with internet uploads it to `POST /api/v1/relay/submit` on the Mesh Cloud.
10. **Cloud Routing**: The Cloud's `RelayRouter` identifies the destination organisation by `dest_id`, verifies the node signature, and either opens the envelope (webhook mode) or forwards the sealed frame (frame mode) to the organisation's endpoint.
11. **Reply Path**: The organisation's response is sealed back to the node's reply key, travels through the Cloud → gateway phone → BLE relay hops → companion app → UDP → QNX device.

## How It Uses QNX-Specific Technologies

- **QNX SDP 8.0 Compilation**: The bridge compiles with `qcc` (QNX C Compiler) targeting x86_64 for QEMU testing, and can be cross-compiled for ARM targets (Raspberry Pi 5 dev boards commonly used with QNX).
- **QNX IPC Integration Point**: The sensor feed module (`mesh_sensor.h/c`) is designed as a drop-in replacement. On real QNX hardware, the `mesh_sensor_next_heart_rate()` function would be replaced with a `MsgReceive()` call on a QNX channel attached to a resource manager exposing `/dev/sensor/hr`.
- **POSIX Compatibility**: QNX Neutrino is POSIX-certified. The bridge uses standard POSIX sockets, pthreads-compatible sleep, and OpenSSL 3.x (included in QNX SDP 8.0's third-party packages).
- **Deterministic Timing**: QNX's microkernel architecture provides deterministic scheduling. The 5-second telemetry interval in our demo maps directly to QNX timer APIs (`timer_create`/`timer_settime`) in production use.
- **BLE HCI on Dev Boards**: QNX-supported hardware with Bluetooth stacks can emit HCI advertisements directly. The transport layer (`mesh_transport.c`) abstracts UDP and BLE behind a common interface.

## Cryptographic Security

All cryptographic operations match the reference Python implementation in `mesh-sdk/protocol/reference/`:

| Operation | Algorithm | Implementation |
|---|---|---|
| Key agreement | ECDH P-256 (secp256r1) | OpenSSL EVP_PKEY_derive |
| Key derivation | HKDF-SHA256 | OpenSSL EVP_PKEY_CTX (KDF) |
| Encryption | AES-256-GCM | OpenSSL EVP_CIPHER (aes-256-gcm) |
| Signing | ECDSA P-256 + SHA-256, low-S | OpenSSL EVP_DigestSign + BN normalization |
| Verification | ECDSA P-256 raw r\|\|s → DER | OpenSSL EVP_DigestVerify |

End-to-end encryption ensures relay phones cannot read or forge frame contents. The low-S signature normalization prevents malleability attacks. The HKDF salt (packet_id) binds each encryption key to its specific frame.

## Demo Scenario

A simulated QNX medical patient monitor sends heart-rate telemetry every 5 seconds. The test machine's network is disconnected to simulate a hospital Wi-Fi outage. Two Android phones act as BLE relay nodes. The telemetry reaches the Bridgewise Mesh Cloud dashboard through the mesh despite the QNX device having no direct internet connection. A doctor's phone receives an alert notification. This is demonstrated in the submission video.

## Submission Checklist

- [x] Public GitHub repo with MIT license
- [x] README with setup instructions (build on Linux/QEMU, run demo)
- [x] Written summary (this document)
- [ ] YouTube demo video under 3 minutes
- [x] Registered at QNX hackathon page on Devpost
