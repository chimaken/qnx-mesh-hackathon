# qnx-mesh-bridge — Bridgewise Mesh Bridge for QNX 8.0

**QNX Global Hackathon 2026 | Track: Developer Tooling and Host Tools**

A host-side developer tool that bridges QNX 8.0 embedded devices to the [Bridgewise Mesh](https://mesh.lorapay.io) network, enabling offline-first telemetry and command delivery when the local network is down.

## Repository Structure

```
qnx-mesh-hackathon/
├── qnx-mesh-bridge/          # C11 host utility (frame encoder, sensor sim, UDP/BLE transport)
│   ├── include/              # Public headers
│   ├── src/                  # Implementation + main entry point
│   ├── tests/                # Unit tests against protocol test vectors
│   ├── Makefile              # Build system (gcc/g++, OpenSSL 3.x)
│   ├── LICENSE               # MIT
│   └── README.md             # Detailed bridge documentation
├── qnx-mesh-companion/       # Android companion app (Kotlin)
│   ├── app/
│   │   ├── build.gradle.kts
│   │   └── src/main/
│   │       ├── AndroidManifest.xml
│   │       ├── java/io/bridgewise/qnxcompanion/
│   │       │   ├── MainActivity.kt         # UI dashboard
│   │       │   ├── UdpFrameListener.kt     # UDP socket listener (port 9876)
│   │       │   └── MeshBridgeService.kt    # Foreground service: SDK init + mesh injection
│   │       └── res/layout/activity_main.xml
│   ├── settings.gradle.kts
│   ├── LICENSE               # MIT
│   └── README.md             # Detailed companion documentation
└── README.md                 # This file
```

## Problem

QNX Neutrino RTOS powers 200M+ embedded devices in safety-critical systems (medical monitors, automotive clusters, avionics, industrial robots). These devices often operate where Wi-Fi/cellular are unreliable or air-gapped. When the network drops, telemetry is lost and remote commands cannot be delivered. There is no lightweight, secure, multi-hop relay layer using nearby phones as opportunistic gateways.

## Solution

This project provides two components:

1. **qnx-mesh-bridge** — A C11 host utility that reads simulated QNX sensor telemetry (heart-rate from a patient monitor), encodes it into Bridgewise Mesh v2 routed frames (56-byte header + 8-byte dest_id + ECIES envelope + 64-byte ECDSA P-256 signature), and emits them over UDP or BLE HCI to a nearby Android phone.

2. **qnx-mesh-companion** — A minimal Android app that listens for frames from the bridge on UDP port 9876, injects them into the Bridgewise Mesh via the existing `@bridgewise/mesh-android` SDK, and forwards replies back.

The mesh relays frames through nearby phones via BLE multi-hop until one with internet uploads them to the Bridgewise Mesh Cloud at `mesh.lorapay.io`.

## Demo Scenario

A simulated QNX medical device sends heart-rate telemetry every 5 seconds. The hospital Wi-Fi is down. The telemetry reaches the cloud dashboard through two Android phones acting as BLE relays. A doctor's phone receives an alert.

## Quick Start

### Build the bridge (Linux / WSL / QEMU)

```bash
cd qnx-mesh-bridge
make
./qnx-mesh-bridge -h 127.0.0.1 -p 9876 -i 5 -n 10
```

Requires OpenSSL 3.x (`sudo apt install libssl-dev`).

### Run tests against protocol vectors

```bash
cd qnx-mesh-bridge
make test
```

### Build the companion app

Open `qnx-mesh-companion/` in Android Studio, sync Gradle, and run on an Android device (API 24+).

## Protocol Compliance

Implements the Bridgewise Mesh v2 routed frame specification exactly as documented in `mesh-sdk/docs/DESIGN.md` and `mesh-sdk/protocol/reference/`. Wire format verified against `mesh-sdk/protocol/routed-vectors.json`.

## License

MIT — see individual LICENSE files in each subdirectory.
