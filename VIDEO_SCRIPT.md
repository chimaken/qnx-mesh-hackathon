# Demo Video Script — QNX Global Hackathon 2026

**Target length:** 2:30–2:50 (must stay under 3:00)
**Tone:** Technical, confident, no filler. Read the narration at a natural pace — don't rush.
**Format:** Screen recording + voiceover. No face cam needed.

---

## Pre-recording checklist

Before you hit record, have these running and visible:

1. **Terminal** — `qnx-mesh-bridge` built and ready to launch (`make` already done).
2. **Android Phone A (Companion)** — `qnx-mesh-companion` app installed, on the UDP listener screen showing "Status: Ready".
3. **Android Phone B (Relay)** — Any app with the Bridgewise Mesh SDK running (the Lorapay app or a test relay app), BLE enabled.
4. **Laptop/Phone C (Doctor dashboard)** — Browser open to the mesh-cloud portal or a simple webhook receiver page at `mesh.lorapay.io`, showing incoming telemetry.
5. **Wi-Fi off** on the machine running `qnx-mesh-bridge` (disconnect before recording starts so the "network is down" state is real from frame one).
6. **Screen recorder** capturing your desktop + phone screens (OBS, scrcpy for Android, or QuickTime).

---

## Scene-by-scene script

### Scene 1 — The Problem (0:00–0:25)

**Visual:** Show the terminal with the bridge binary sitting idle. Show the disconnected Wi-Fi icon in the system tray. Pan to the Android companion app showing "Listening...".

**Narration:**
> QNX powers over two hundred million embedded devices in safety-critical systems — patient monitors, traffic controllers, avionics. But when the network drops, telemetry is lost and remote commands can't be delivered. There's no lightweight relay layer that uses nearby phones as opportunistic gateways. We built one.

---

### Scene 2 — Architecture Overview (0:25–0:55)

**Visual:** Show the architecture diagram from `PROJECT_SUMMARY.md` (or draw it live on a whiteboard/slide). Highlight each component as you mention it.

**Narration:**
> This is qnx-mesh-bridge. A C11 host utility reads sensor data from a QNX device, encodes it into Bridgewise Mesh version-two routed frames — fifty-six byte header, eight-byte destination ID, AES-256-GCM encrypted envelope, and a sixty-four-byte ECDSA P-256 signature. It sends sealed frames over UDP to an Android companion app. The companion injects them into the mesh via the Bridgewise SDK. Nearby phones relay over Bluetooth Low Energy until a gateway phone with internet uploads to the mesh cloud, which routes it to the organisation's backend. Replies travel back the same path.

---

### Scene 3 — Live Demo: Starting the Bridge (0:55–1:30)

**Visual:** Terminal. Run the bridge command. Show the first few lines of output appearing every 5 seconds.

```bash
./qnx-mesh-bridge -d b1d9e4a7c2f80316 -h 192.168.1.100 -p 9876 -k node_key.pem -i 5 -n 6
```

**What the audience sees in the terminal:**
```
=== Bridgewise Mesh QNX Bridge ===
Track: Developer Tooling and Host Tools
Dest ID:  b1d9e4a7c2f80316
Transport: UDP
Target:    192.168.1.100:9876
Interval:  5s
==================================

[bridge] Node key loaded from node_key.pem
[bridge] Using built-in Cloud public key (override with -R)
[bridge] Starting telemetry loop...

[sensor] HR=74.0 bpm | ts=1796552828000 | normal
[bridge] Sent v2 frame: 423 bytes (seq=1)

[sensor] HR=70.0 bpm | ts=1796552833000 | normal
[bridge] Sent v2 frame: 423 bytes (seq=2)
```

**Narration:**
> Here's the bridge running on a Linux host simulating a QNX medical device. Every five seconds it generates a heart-rate reading, seals it into a version-two routed frame, and sends it over UDP. Notice: this machine has no internet connection.

**Visual:** Cut to Android Phone A (companion). Show the frame counter incrementing from 0 to 1, then 2.

**Narration:**
> The companion app on this phone receives the UDP datagram and calls sendFrame on the Bridgewise Mesh SDK.

---

### Scene 4 — The Relay Path (1:30–2:05)

**Visual:** Show Android Phone B (relay). If using scrcpy, show its relay log or the SDK debug output indicating it received and forwarded a frame. Then cut to the browser on Laptop C showing telemetry arriving.

**Narration:**
> Because the hospital Wi-Fi is down, the frame doesn't go directly to the cloud. Instead, it hops over Bluetooth to this second phone acting as a relay. That phone passes it to a third device that does have cellular connectivity. The gateway uploads the sealed frame to mesh.lorapay.io. The cloud verifies the signature, routes it to our organisation, and delivers the telemetry payload to this dashboard.

**Visual:** Point to the doctor dashboard. Show a heart-rate value appearing: `Patient P001 — HR: 74 bpm — Received via mesh relay (2 hops)`.

**Narration:**
> End-to-end encryption means neither the relay phones nor the mesh cloud can read or forge the telemetry. Only the destination organisation holds the key to open the envelope.

---

### Scene 5 — Reply Path (2:05–2:25)

**Visual:** On the dashboard/laptop, trigger a reply (click "Acknowledge" or show the webhook returning a response). Cut back to the terminal showing the reply arriving.

**Terminal output to show:**
```
[bridge] Reply received: 287 bytes
[bridge] Reply decoded: status=delivered, srv_ts=1790700042000
```

**Narration:**
> Commands travel back the same way. The cloud seals a reply to the device's ephemeral key, the gateway phone broadcasts it over BLE, the relay chain carries it back, and the companion forwards it over UDP to the bridge. Round-trip through three offline hops.

---

### Scene 6 — Close (2:25–2:50)

**Visual:** Show the GitHub repo page (https://github.com/chimaken/qnx-mesh-hackathon) scrolling through the README. Briefly flash the file tree showing both `qnx-mesh-bridge/` and `qnx-mesh-companion/`.

**Narration:**
> Everything is open-source under MIT. The C implementation passes all protocol test vectors from the Bridgewise Mesh reference suite. The Android companion integrates directly with the existing SDK. QNX devices protect lives in cars, hospitals, and infrastructure — now they can communicate even when the network can't. This is the missing link between embedded systems and the mesh-as-a-service cloud.

**Visual:** Fade to black with the repo URL and "QNX Global Hackathon 2026" text.

---

## Timing summary

| Scene | Duration | Cumulative |
|-------|----------|------------|
| 1. Problem | 25s | 0:25 |
| 2. Architecture | 30s | 0:55 |
| 3. Live demo start | 35s | 1:30 |
| 4. Relay path | 35s | 2:05 |
| 5. Reply path | 20s | 2:25 |
| 6. Close | 25s | 2:50 |

**Total: ~2:50.** Leaves 10 seconds of margin under the 3-minute limit.

---

## Recording tips

- **Do a dry run first** without recording. Make sure the bridge compiles, the companion connects, and frames flow end-to-end. Fix any issues before recording.
- **Use OBS** with multiple sources: desktop capture for the terminal, scrcpy windows for each Android phone, browser window for the dashboard. Arrange them in a grid layout so the viewer sees everything simultaneously.
- **Record audio separately** if possible (Audacity or OBS audio track). It's easier to re-record a flubbed line than to redo the whole screen capture.
- **Don't show secrets** — use test keys only. The `routed-vectors.json` test keys are fine for the demo. Never show production app keys or private keys.
- **Export at 1080p, 30fps**, H.264. Upload to YouTube as unlisted or public (the hackathon requires a link).
- **Keep the video under 3:00** — Devpost may reject longer videos. Practice the narration timing; if you're running long, trim Scene 2 (architecture) rather than Scene 3-4 (the live demo is what judges want to see).