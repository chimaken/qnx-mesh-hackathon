# Video Recording Guide — Step-by-Step

This guide walks you through setting up, recording, and editing the hackathon demo video. Follow it in order. The script is in `VIDEO_SCRIPT.md`.

---

## Automated recording (recommended — three panels in one clip)

If you have at least one Android phone, you don't need OBS for the phone shot.
The scripts in `scripts/` do the whole flow for you and produce a single
composited MP4 with three panels:

```
+----------------+----------------+
| companion phone| gateway phone  |
| (receives      | (BLE relay,    |
|  frames over   |  has internet) |
|  USB, counter  |                |
|  climbs)       |                |
+----------------+----------------+
| bridge terminal output          |
+---------------------------------+
```

Flow: install APK → grant permissions → launch app on both phones → prepare
the USB forwarder helper, Docker image and bridge binary (none of this eats
into the clip) → start recording → tap **Start Bridge** → run the C bridge
(Docker) sending frames to the phone over USB → tap **Stop Bridge** →
composite the three panels with ffmpeg → save
`recordings/demo-<timestamp>.mp4`. Logs land in
`recordings/logs-<timestamp>/` (`bridge.log`, `forwarder.log`, `ffmpeg.log`).

**How frames reach the phone over USB.** `adb reverse` and `adb forward`
tunnel TCP only, so the bridge's UDP frames cannot travel that way.
`scripts/udp-over-adb.py` solves it: it listens for UDP on the PC,
base64-encodes each datagram and streams it into an `adb shell` session
running the on-device helper `UdpSend` (`dalvikvm` + `classes.dex`), which
re-sends it as UDP to `127.0.0.1:9876` on the phone. Docker reaches the PC
listener via `host.docker.internal`. No Wi-Fi, no LAN, no root needed.

**How the terminal panel is made.** The bridge log is a static file by the
time the video is composited, so `scripts/terminal-panels.py` turns it into
a sequence of terminal "states" (banner first, then each sensor reading as
it happened) and an ffmpeg `drawtext` chain that reveals them in step with
the bridge run — the bottom panel reads like a live terminal. Note: panel
text files must not end with a blank line, or ffmpeg drawtext silently
renders nothing (the generator takes care of this).

**One-time tool install (already done on the dev machine):**

```powershell
winget install --id Genymobile.scrcpy -e   # scrcpy 5.0.1 (optional recorder)
winget install --id Gyan.FFmpeg -e         # ffmpeg 9.1 (compositing / export)
winget install --id Python.Python.3.13 -e  # python 3.13 (USB forwarder)
```

`adb` ships with the Android SDK (`%LOCALAPPDATA%\Android\Sdk\platform-tools\`);
the scripts find it automatically. `--recorder adb` (the default) records with
on-device `adb screenrecord`, which works reliably on two phones at once —
two scrcpy instances crash each other's GPU/SDL context on this machine.

The on-device helper (`classes.dex`) is built on demand by the recording
script — no manual step needed. It needs a JDK 17 and Android SDK
build-tools (`scripts/udp-send-src/build-dex.sh`).

**Before recording:** connect both phones by USB, enable USB debugging
(Settings → Developer options), accept the RSA prompts, wake the screens.
Verify:

```
adb devices        # both phones listed as "device"
```

> If a phone still has an app build from another machine, `adb install -r`
> fails with `INSTALL_FAILED_UPDATE_INCOMPATIBLE` (different debug
> keystore). Fix: `adb uninstall io.bridgewise.qnxcompanion` once, then let
> the script install.

**Record (Git Bash — recommended on this machine):**

```bash
# companion = the offline phone that receives frames over USB
# gateway   = the online phone the companion relays to over BLE
bash scripts/record-demo.sh \
  --serial <companion-serial> \
  --gateway <gateway-serial> \
  --seconds 30 --interval 3 --count 0
```

**Record (Windows PowerShell):**

```powershell
powershell -ExecutionPolicy Bypass -File scripts\record-demo.ps1
# options: -Seconds 30 -Interval 3 -Count 0 -Pq -Recorder adb -NoInstall
```

**What ends up where:**

| Output | Path |
|---|---|
| Final composited clip (3 panels) | `recordings/demo-<timestamp>.mp4` |
| Bridge + recorder + ffmpeg logs | `recordings/logs-<timestamp>/` |

The clip shows the companion dashboard with the **Frames received** counter
climbing as frames arrive, the gateway relaying them, and the bridge's
terminal output underneath — Scenes 3 and 4 of `VIDEO_SCRIPT.md` in one
shot. Record the voiceover separately (Phase 3.3), then mux:

```bash
ffmpeg -i recordings/demo-<ts>.mp4 -i voiceover.wav \
  -map 0:v -map 1:a -c:v copy -c:a aac -shortest recordings/demo-final.mp4
```

**Verify the result instead of trusting the exit code:**

```bash
FF="/c/Users/<user>/AppData/Local/Microsoft/WinGet/Packages/Gyan.FFmpeg_Microsoft.Winget.Source_8wekyb3d8bbwe/ffmpeg-9.1-full_build/bin/ffmpeg.exe"
"$FF" -hide_banner -i recordings/demo-<ts>.mp4 2>&1 | grep -E "Duration|Stream"
mkdir -p recordings/frames
"$FF" -hide_banner -loglevel error -i recordings/demo-<ts>.mp4 \
  -vf "fps=1/15,scale=600:-1" -frames:v 3 recordings/frames/v%02d.png
# inspect v01..v03: all three panels visible, counter climbing on the left
```

> The automated flow uses USB only, so it works with the machine's Wi-Fi off
> — which matches the demo narrative (companion offline, gateway online).

---

## Phase 1: Environment Setup (30–60 minutes before recording)

### 1.1 Build the bridge

On your Linux machine or WSL2 terminal (the one that will simulate the QNX device):

```bash
cd qnx-mesh-bridge
make
./qnx-mesh-bridge --help   # verify it runs
```

If OpenSSL headers are missing:
```bash
sudo apt install libssl-dev   # Debian/Ubuntu
```

### 1.2 Install the companion app

Open Android Studio, open the `qnx-mesh-companion/` project, sync Gradle, and build/run on **Phone A** (your primary Android test device). The app should show the dashboard with "Status: Ready" and counters at 0.

### 1.3 Prepare the relay phone

Take **Phone B** (a second Android device). Install any app that embeds the Bridgewise Mesh SDK — the Lorapay app works if you have a test build. Note that `mesh-sdk/android/mesh-android` is an SDK library module, not a runnable app, so it cannot be installed directly; you need an app that embeds it. Enable Bluetooth and ensure the mesh relay service is running.

### 1.4 Open the cloud dashboard

On a laptop or third phone (**Device C**), open a browser to your webhook receiver or the mesh-cloud admin portal at `https://mesh.lorapay.io`. Log in so you can see incoming telemetry frames. If you don't have a live webhook endpoint yet, run a simple HTTP listener:

```bash
# Quick webhook receiver for demo purposes (Python 3)
python3 -c "
from http.server import HTTPServer, BaseHTTPRequestHandler
import json, sys

class Handler(BaseHTTPRequestHandler):
    def do_POST(self):
        length = int(self.headers.get('Content-Length', 0))
        body = self.rfile.read(length)
        data = json.loads(body)
        print(json.dumps(data, indent=2))
        self.send_response(200)
        self.send_header('Content-Type', 'application/json')
        self.end_headers()
        self.wfile.write(json.dumps({'status': 'delivered'}).encode())
    def log_message(self, *args): pass

HTTPServer(('0.0.0.0', 8080), Handler).serve_forever()
" &
echo "Webhook receiver running on port 8080"
```

Configure your test organisation's webhook URL in the mesh-cloud portal to point to this receiver (or use ngrok to expose it if the cloud needs a public URL).

### 1.5 Disconnect Wi-Fi on the bridge machine

This is critical for the demo narrative. On the machine running `qnx-mesh-bridge`:
- **Linux:** `nmcli radio wifi off` or click the network icon and disconnect.
- **Windows/WSL:** Disable the Wi-Fi adapter in Network Settings.
- Verify: `ping -c 1 8.8.8.8` should fail.

The UDP connection between the bridge and Phone A still works because they're on the same LAN segment (or use USB tethering / a local hotspot from Phone A itself so UDP traffic flows without internet).

**Recommended topology for the demo:**
```
Bridge machine ──USB tether──▶ Phone A (companion, has IP on tether)
                                   │ BLE
                                   ▼
                              Phone B (relay)
                                   │ BLE
                                   ▼
                              Phone C (gateway, has cellular)
                                   │ HTTPS
                                   ▼
                              mesh.lorapay.io
                                   │
                                   ▼
                              Webhook receiver
```

USB tethering gives the bridge machine a direct UDP path to Phone A without needing Wi-Fi. Phone A's cellular is off; it only has BLE. Phone C is the only device with internet.

### 1.6 Set up screen capture

Install and configure OBS Studio (free, cross-platform):

1. **Source 1 — Desktop Capture:** Your bridge machine's terminal window.
2. **Source 2 — scrcpy (Phone A):** Run `scrcpy --serial <phone_a_serial>` to mirror Phone A's screen into a window. Add that window as a source in OBS.
3. **Source 3 — scrcpy (Phone B):** Same for the relay phone.
4. **Source 4 — Browser (Dashboard):** Capture the browser window showing the webhook receiver or cloud portal.

Arrange them in a 2x2 grid in OBS. Resize so text is readable at 1080p.

Alternatively, if you only have one computer screen, record scenes sequentially (terminal first, then switch to phone screens) and edit them together afterward.

---

## Phase 2: Dry Run (do this before recording)

Run through the entire flow once without recording:

1. Start the companion app on Phone A. Tap "Start Bridge". Verify status changes to "Listening on :9876".
2. In the terminal, run:
   ```bash
   ./qnx-mesh-bridge -d b1d9e4a7c2f80316 -h <phone_a_tether_ip> -p 9876 -i 5 -n 3
   ```
3. Watch the terminal output. You should see a `[sensor] HR=...` line every 5 seconds, each followed by `[bridge] Sent v2 frame: N bytes (seq=N)`.
4. Check Phone A's companion app. The "Frames Received" counter should increment.
5. Check Phone B. If the SDK relay is active, it should show relay activity in logs.
6. Check Device C (dashboard/webhook receiver). You should see incoming JSON payloads with base64-encoded heart-rate data.
7. If any step fails, debug it now. Common issues:
   - **UDP not reaching Phone A:** Wrong IP address. Use `ip addr` on the tether interface to find Phone A's IP.
   - **Companion crashes:** Check `adb logcat | grep qnxcompanion` for stack traces. The SDK init may fail if the app key is invalid — use a real test key from the mesh-cloud portal.
   - **No frames at dashboard:** The cloud may reject frames signed by unknown keys. For the demo, register your test node key in the portal or use webhook mode where the cloud opens the envelope itself.

---

## Phase 3: Recording

### 3.1 Audio setup

- Use a quiet room. A USB microphone or headset mic is fine; built-in laptop mics pick up too much keyboard noise.
- Record audio in OBS as a separate track, or use Audacity alongside OBS. Separate tracks make it easy to re-record narration without redoing the screen capture.
- Do a 10-second test recording. Play it back. If there's hiss or echo, move closer to the mic or add a blanket behind your screen to dampen reflections.

### 3.2 Record the screen capture

1. Hit "Start Recording" in OBS.
2. Perform the demo steps from the dry run. Don't narrate yet — just capture clean screen footage of each scene:
   - Terminal idle (5 seconds)
   - Running the bridge command (capture at least 3 frame cycles = 15 seconds)
   - Phone A companion counter incrementing (10 seconds)
   - Phone B relay activity (10 seconds)
   - Dashboard receiving telemetry (10 seconds)
   - Reply arriving back at terminal (10 seconds)
   - Scrolling the GitHub repo README (10 seconds)
3. Stop recording.

### 3.3 Record the voiceover

Open `VIDEO_SCRIPT.md` and read each scene's narration aloud. Tips:

- Read slowly. The script is written for ~2:50 total. Rushing makes it sound nervous.
- Pause for 1 second between scenes. This gives you edit points.
- If you flub a line, pause, go back to the start of that sentence, and read it again. You'll cut the bad take in editing.
- Don't ad-lib. The script is timed precisely. Stick to the words.

Record all six scenes in one take. Total raw audio should be about 3–4 minutes (you'll trim pauses in editing).

---

## Phase 4: Editing

Use any editor: DaVinci Resolve (free), Kdenlive (free), CapCut, or iMovie.

### 4.1 Assembly order

1. Import the OBS screen recording and the voiceover audio.
2. Lay down the voiceover first on the timeline.
3. Cut the screen footage to match each scene's narration. Trim dead air.
4. Scene timing targets (from `VIDEO_SCRIPT.md`):

| Scene | Target | What to show |
|-------|--------|-------------|
| 1 | 0:00–0:25 | Terminal idle + Wi-Fi disconnected icon |
| 2 | 0:25–0:55 | Architecture diagram or slide |
| 3 | 0:55–1:30 | Terminal running bridge + Phone A counter |
| 4 | 1:30–2:05 | Phone B relay + Dashboard receiving data |
| 5 | 2:05–2:25 | Reply arriving in terminal |
| 6 | 2:25–2:50 | GitHub repo scrolling + fade to black |

### 4.2 Text overlays

Add these as lower-thirds or full-screen text cards:

- **0:00:** "QNX Global Hackathon 2026 — Developer Tooling Track"
- **0:25:** "Architecture: qnx-mesh-bridge → Companion App → BLE Relay → Mesh Cloud"
- **0:55:** "Live Demo: Simulated Patient Monitor (Heart Rate Telemetry)"
- **2:25:** "github.com/chimaken/qnx-mesh-hackathon"
- **2:45:** Fade to black with repo URL + "MIT License"

### 4.3 Export settings

- Resolution: 1920x1080
- Frame rate: 30 fps
- Codec: H.264
- Bitrate: 8–12 Mbps (YouTube compresses heavily; give it a good source)
- Audio: AAC, 192 kbps, stereo
- Format: MP4

### 4.4 Final check

- Play the exported video from start to finish.
- Verify total runtime is under 3:00. If it's 3:01, trim a pause somewhere. Devpost enforces the limit.
- Verify no secrets are visible (private keys, production app keys, passwords).
- Verify audio is synced with visuals.

---

## Phase 5: Upload and Submit

1. Upload to YouTube. Set visibility to **Unlisted** (or Public). Copy the URL.
2. Go to your Devpost submission page for the QNX Global Hackathon 2026.
3. Fill in:
   - **Project title:** qnx-mesh-bridge
   - **Description:** Paste the summary from `PROJECT_SUMMARY.md` (trim to fit Devpost's character limit if needed).
   - **Repository URL:** https://github.com/chimaken/qnx-mesh-hackathon
   - **Demo video URL:** Your YouTube link
   - **Written summary:** Attach `PROJECT_SUMMARY.md` or paste its contents into the submission form's text field.
   - **Track:** Developer Tooling and Host Tools
4. Submit before **15 December 2026, 2:00 PM ET**. Don't wait until the last hour — Devpost can be slow under load.

---

## Troubleshooting quick reference

| Problem | Fix |
|---------|-----|
| Bridge won't compile | Install `libssl-dev`. Ensure `gcc` and `make` are available. |
| UDP frames not reaching companion | Verify IP with `ip addr` on tether interface. Check Phone A's firewall isn't blocking port 9876. |
| Companion app crashes on start | Check `adb logcat`. Likely SDK init failure — verify app key format (`mk_test_...`). |
| No telemetry on dashboard | Cloud may reject unsigned/unknown-key frames. Register test keys or use webhook mode. |
| Video over 3 minutes | Cut Scene 2 shorter. The architecture overview can be 15 seconds instead of 30. |
| Audio out of sync | Re-export with constant frame rate (not variable). Some editors default to VFR which drifts. |