# qnx-mesh-companion

Android companion app for the **QNX Global Hackathon 2026** Bridgewise Mesh entry.

Listens for sealed Bridgewise Mesh v2 frames from `qnx-mesh-bridge` over UDP, injects them into the mesh via the Bridgewise Mesh Android SDK, and forwards replies back to the QNX device.

## How It Works

```
qnx-mesh-bridge (C, Linux/QNX)          This App (Android/Kotlin)
┌──────────────────────┐    UDP 9876    ┌─────────────────────────┐
│ Simulated QNX sensor │ ─────────────▶ │ UdpFrameListener        │
│ Frame encoder (v2)   │                │   ↓                     │
│ UDP/BLE transport    │ ◀───────────── │ MeshBridgeService       │
└──────────────────────┘   UDP reply    │   ↓                     │
                                        │ BridgewiseMesh.sendFrame│
                                        │   ↓                     │
                                        │ BLE mesh relay          │
                                        └─────────────────────────┘
```

1. `qnx-mesh-bridge` encodes heart-rate telemetry into a v2 routed frame and sends it as a UDP datagram to this phone's IP on port 9876.
2. `UdpFrameListener` receives the datagram and passes the raw bytes to `MeshBridgeService`.
3. `MeshBridgeService` calls `BridgewiseMesh.sendFrame()` to inject the frame into the BLE mesh.
4. Nearby phones running any SDK-enabled app relay the frame hop-by-hop until one with internet uploads it to the Mesh Cloud.
5. When the cloud routes a reply back, the SDK delivers it to this app, which sends it back to the QNX bridge via UDP.

## Build

### Prerequisites

- Android Studio Hedgehog (2023.1.1) or later
- JDK 17+
- Android SDK 34
- The Bridgewise Mesh SDK at `../mesh-sdk/android/mesh-android` (composite build via `settings.gradle.kts`)

### Steps

```bash
# Open in Android Studio, or build from command line:
./gradlew assembleDebug

# Install on a connected device:
./gradlew installDebug
```

If Gradle can't find the mesh SDK, add to `gradle.properties`:
```
bridgewiseMeshSdkDir=../mesh-sdk/android/mesh-android
```

## Usage

1. Install the app on an Android phone.
2. Ensure the phone is on the same network as the machine running `qnx-mesh-bridge` (or use the phone's IP directly).
3. Open the app and tap **Start Bridge**.
4. Grant Bluetooth and Location permissions when prompted (required for BLE mesh relay).
5. Run `qnx-mesh-bridge -h <this-phone-ip> -p 9876` on the host machine.
6. Watch the frame counters increment as telemetry flows through the mesh.

## Demo Scenario

For the hackathon video: disconnect the QNX host machine from Wi-Fi. The telemetry still reaches `mesh.lorapay.io` because this phone relays it over BLE to other nearby phones, one of which has internet access.

## Project Structure

```
app/src/main/
├── AndroidManifest.xml                          # Permissions, service declaration
├── java/io/bridgewise/qnxcompanion/
│   ├── MainActivity.kt                          # UI: start/stop, status, counters
│   ├── UdpFrameListener.kt                      # UDP socket listener (port 9876)
│   └── MeshBridgeService.kt                     # Foreground service: SDK init + frame injection
└── res/layout/
    └── activity_main.xml                        # Dashboard layout
```

## License

MIT — see [LICENSE](LICENSE).
