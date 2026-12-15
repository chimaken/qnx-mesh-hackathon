#!/usr/bin/env bash
# record-demo.sh — Automated phone-screen demo recording for QNX Mesh Companion
#
# Mirrors + records the Android phone screen with scrcpy (or falls back to
# `adb screenrecord`), taps Start Bridge, runs qnx-mesh-bridge in Docker
# sending frames to the phone over `adb reverse` (USB, no Wi-Fi needed),
# then taps Stop Bridge and saves the clip to recordings/.
#
# Usage:
#   bash scripts/record-demo.sh [--no-install] [--seconds N] [--interval N]
#                               [--count N] [--pq] [--recorder scrcpy|adb]
#                               [--serial SERIAL] [--help]
#
# Examples:
#   bash scripts/record-demo.sh
#   bash scripts/record-demo.sh --seconds 12 --count 6 --pq
#   ./scripts/record-demo.sh --recorder adb    # no scrcpy needed
#
# Prerequisites:
#   - Phone connected via USB with USB debugging enabled (or Wi-Fi debugging)
#   - Docker (runs the C bridge; see qnx-mesh-bridge/Dockerfile.pq)
#   - scrcpy (optional; --recorder adb uses only adb)
#   - Built APK (qnx-mesh-companion/app/build/outputs/apk/debug/app-debug.apk)
#     or set APK_PATH / build it with: cd qnx-mesh-companion && ./gradlew assembleDebug
#
# Voiceover: record separately (see VIDEO_SCRIPT.md), then mux with ffmpeg:
#   ffmpeg -i recordings/demo-YYYYMMDD-HHMMSS.mp4 -i voiceover.wav \
#     -map 0:v -map 1:a -c:v copy -c:a aac -shortest recordings/demo-final.mp4

set -euo pipefail

# Git Bash (MSYS) rewrites arguments that look like absolute POSIX paths
# (e.g. /sdcard/ui.xml -> C:/Program Files/Git/sdcard/ui.xml), which makes
# on-device commands fail or hang. Disable that path mangling.
export MSYS_NO_PATHCONV=1
export MSYS2_ARG_CONV_EXCL="*"

# --------------------------------------------------------------------------
# Config / args
# --------------------------------------------------------------------------
PKG="io.bridgewise.qnxcompanion"
ACTIVITY=".MainActivity"
PORT=9876
# NOTE: deliberately not called SECONDS — that is a bash special variable
# (seconds since shell start) that auto-increments after the first use.
# Storing the clip length in it made every later use drift, stretching the
# run (a "30 second" recording forwarded 60+ frames).
DURATION=12
INTERVAL=5
COUNT=0          # 0 = send continuously until the recording window ends
USE_PQ=0
# Organisation routing ID the frames are addressed to. Override with
# --dest-id when the Cloud routes to a different organisation.
DEST_ID="b1d9e4a7c2f80316"
# Cloud registration. When APP_KEY is set the bridge registers itself with the
# Cloud, which is what lets the Cloud route frames for it and seal replies
# back. APP_KEY is public by design (it ships in the app).
APP_KEY="${MESH_APP_KEY:-}"
CLOUD_URL="${MESH_CLOUD_URL:-https://mesh.lorapay.io}"
INSTALL_ID="${MESH_INSTALL_ID:-qnx-bridge-demo}"
PACKAGE_NAME="${MESH_PACKAGE_NAME:-io.bridgewise.qnxbridge}"
# The organisation's webhook, shown as a panel in the video.
WEBHOOK_URL="${MESH_WEBHOOK_URL:-}"
RECORDER="adb"    # adb screenrecord: reliable on two phones at once
                  # (scrcpy's MediaCodec/SDL contexts clash and segfault)
SERIAL=""
GATEWAY_SERIAL=""     # second phone (relay/gateway) to record side by side
INSTALL_APK=1
ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
APK_PATH="${APK_PATH:-$ROOT_DIR/qnx-mesh-companion/app/build/outputs/apk/debug/app-debug.apk}"
OUT_DIR="$ROOT_DIR/recordings"

# Windows-native path for tools that don't understand POSIX paths
# (scrcpy's --record target, python script arguments, docker volume mounts).
win_path() {
  if command -v cygpath >/dev/null 2>&1; then cygpath -w "$1" 2>/dev/null || echo "$1"; else echo "$1"; fi
}

# Same, but in the form ffmpeg's filter parser accepts: a drive letter
# followed by a colon has to be escaped, and backslashes become slashes.
# Only for values INSIDE a filtergraph (fontfile=, textfile=, ...). Output
# and -i paths take the plain native form instead.
ff_path() {
  # Produce a path ffmpeg's filter parser accepts:
  #   C\:/Users/... (drive colon escaped, backslashes as forward slashes)
  # Bash's ${p//\\//} does not replace inside double quotes, so use tr,
  # and escape the colon character by character.
  local p out="" ch i
  p="$(win_path "$1")"
  p="$(printf '%s' "$p" | tr '\\\\' '/' 2>/dev/null)"
  for ((i = 0; i < ${#p}; i++)); do
    ch="${p:i:1}"
    if [ "$ch" = ":" ]; then out="${out}\\:"; else out="${out}${ch}"; fi
  done
  printf '%s' "$out"
}

usage() {
  cat <<'EOF'
Usage: record-demo.sh [options]

  --no-install         Skip adb install (reuse the APK already on the phone)
  --seconds N          Recording length in seconds (default: 12)
  --interval N         Bridge sensor interval in seconds (default: 5)
  --count N            Frames to send, 0 = until screen ends (default: 0)
  --pq                 Enable ML-KEM-768 post-quantum layer in the bridge
  --recorder NAME      scrcpy (default) or adb (adb screenrecord fallback)
  --serial SERIAL      Companion phone (the one the bridge talks to)
  --gateway SERIAL     Second phone (relay/gateway) to record side by side
  --help               Show this help

Both phones are cast into one frame: the companion on the left, the relay on
the right, with the bridge's terminal output underneath.
EOF
}

while [ $# -gt 0 ]; do
  case "$1" in
    --no-install) INSTALL_APK=0; shift ;;
    --seconds)    DURATION="$2"; shift 2 ;;
    --interval)   INTERVAL="$2"; shift 2 ;;
    --count)      COUNT="$2"; shift 2 ;;
    --pq)         USE_PQ=1; shift ;;
    --recorder)   RECORDER="$2"; shift 2 ;;
    --dest-id)    DEST_ID="$2"; shift 2 ;;
    --app-key)    APP_KEY="$2"; shift 2 ;;
    --cloud-url)  CLOUD_URL="$2"; shift 2 ;;
    --install-id) INSTALL_ID="$2"; shift 2 ;;
    --package-name) PACKAGE_NAME="$2"; shift 2 ;;
    --webhook-url) WEBHOOK_URL="$2"; shift 2 ;;
    --serial)     SERIAL="$2"; shift 2 ;;
    --gateway)    GATEWAY_SERIAL="$2"; shift 2 ;;
    --help|-h)    usage; exit 0 ;;
    *) echo "Unknown option: $1" >&2; usage >&2; exit 2 ;;
  esac
done

# The phone recordings start before the bridge is launched (taps, forwarder
# startup and container startup eat a few seconds) and must still be running
# when the bridge finishes, so they record longer than the bridge itself.
RECORD_SECONDS=$((DURATION + 15))

mkdir -p "$OUT_DIR"
STAMP="$(date +%Y%m%d-%H%M%S)"
OUT_MP4="$OUT_DIR/demo-$STAMP.mp4"
LOG_DIR="$OUT_DIR/logs-$STAMP"
mkdir -p "$LOG_DIR"

# --------------------------------------------------------------------------
# Tool discovery: adb / scrcpy / docker
# Resolve adb from PATH first, then common Android SDK locations
# (Windows Git Bash: %LOCALAPPDATA%\Android\Sdk\platform-tools\adb.exe).
# --------------------------------------------------------------------------
find_tool() {
  local name="$1"; shift
  if command -v "$name" >/dev/null 2>&1; then command -v "$name"; return 0; fi
  local c
  for c in "$@"; do
    [ -n "$c" ] && [ -x "$c" ] && { echo "$c"; return 0; }
  done
  # winget scrcpy (Genymobile.scrcpy) lives under this glob on Windows
  if [ "$name" = "scrcpy" ]; then
    c="$(ls "$LOCALAPPDATA/Microsoft/WinGet/Packages/Genymobile.scrcpy_"*/scrcpy-win64-*/scrcpy.exe 2>/dev/null | head -1 || true)"
    [ -n "$c" ] && [ -x "$c" ] && { echo "$c"; return 0; }
  fi
  # winget Python (Python.Python.3.13) lives under this glob on Windows
  if [ "$name" = "python3" ] || [ "$name" = "python" ]; then
    c="$(ls "$LOCALAPPDATA/Programs/Python/Python3"*/python.exe 2>/dev/null | head -1 || true)"
    [ -n "$c" ] && [ -x "$c" ] && { echo "$c"; return 0; }
  fi
  # winget ffmpeg (Gyan.FFmpeg) lives under this glob on Windows
  if [ "$name" = "ffmpeg" ]; then
    c="$(ls "$LOCALAPPDATA/Microsoft/WinGet/Packages/Gyan.FFmpeg_"*/ffmpeg-*/bin/ffmpeg.exe 2>/dev/null | head -1 || true)"
    [ -n "$c" ] && [ -x "$c" ] && { echo "$c"; return 0; }
  fi
  return 1
}

ADB_CANDIDATES=(
  "${ANDROID_HOME:-}/platform-tools/adb.exe"
  "${ANDROID_HOME:-}/platform-tools/adb"
  "/c/Users/NEW USER/AppData/Local/Android/Sdk/platform-tools/adb.exe"
  "$HOME/AppData/Local/Android/Sdk/platform-tools/adb.exe"
  "$HOME/Android/Sdk/platform-tools/adb"
  "/usr/lib/android-sdk/platform-tools/adb"
)
ADB="$(find_tool adb "${ADB_CANDIDATES[@]}" || true)"
[ -n "$ADB" ] || { echo "ERROR: adb not found. Install Android platform-tools." >&2; exit 1; }

SCRCPY=""
if [ "$RECORDER" = "scrcpy" ]; then
  SCRCPY_CANDIDATES=(
    "${LOCALAPPDATA:-}/Microsoft/WinGet/Packages/Genymobile.scrcpy_Microsoft.Winget.Source_8wekyb3d8bbwe/scrcpy-win64-v5.0.1/scrcpy.exe"
  )
  SCRCPY="$(find_tool scrcpy "${SCRCPY_CANDIDATES[@]}" || true)"
  if [ -z "$SCRCPY" ]; then
    echo "WARNING: scrcpy not found — falling back to adb screenrecord." >&2
    RECORDER="adb"
  fi
fi

DOCKER="$(find_tool docker || true)"
[ -n "$DOCKER" ] || { echo "ERROR: docker not found (needed to run the C bridge)." >&2; exit 1; }

FFMPEG="$(find_tool ffmpeg || true)"
if [ -z "$FFMPEG" ]; then
  FFMPEG="$(ls "$LOCALAPPDATA/Microsoft/WinGet/Packages/Gyan.FFmpeg_"*/ffmpeg-*/bin/ffmpeg.exe 2>/dev/null | head -1 || true)"
fi
[ -n "$FFMPEG" ] || echo "WARNING: ffmpeg not found — the final video will not be composited." >&2

# ffprobe sits next to ffmpeg; used to validate captured segments.
FFPROBE="$(find_tool ffprobe || true)"
if [ -z "$FFPROBE" ] && [ -n "$FFMPEG" ]; then
  FFPROBE="$(dirname "$FFMPEG")/ffprobe.exe"
  [ -x "$FFPROBE" ] || FFPROBE=""
fi

# Forward $SERIAL to adb when set
ADB_CMD=("$ADB")
[ -n "$SERIAL" ] && ADB_CMD+=(-s "$SERIAL")

echo "== QNX Mesh demo recorder =="
echo "adb:      $ADB"
echo "recorder: $RECORDER ${SCRCPY:+($SCRCPY)}"
echo "output:   $OUT_MP4"
echo "logs:     $LOG_DIR"
echo

# --------------------------------------------------------------------------
# 1. Device check
# --------------------------------------------------------------------------
echo "[1/7] Checking for a connected device..."
"$ADB" start-server >/dev/null 2>&1 || true
DEVICES="$("${ADB_CMD[@]}" devices | awk 'NR>1 && $2=="device" {print $1}')"
if [ -z "$DEVICES" ]; then
  cat >&2 <<'EOF'
ERROR: No authorized Android device found.
  1. Connect the phone by USB and enable USB debugging
     (Settings > Developer options > USB debugging), then accept the prompt.
  2. Or use Wi-Fi debugging: adb tcpip 5555, then adb connect <phone-ip>:5555
  3. Verify with: adb devices
EOF
  exit 1
fi
if [ -z "$SERIAL" ] && [ "$(printf '%s\n' "$DEVICES" | wc -l)" -gt 1 ]; then
  echo "Multiple devices found — pass --serial <id>. Detected:" >&2
  echo "$DEVICES" >&2
  exit 1
fi
DEVICE_ID="${SERIAL:-$(printf '%s\n' "$DEVICES" | head -1)}"
echo "      device: $DEVICE_ID"

# --------------------------------------------------------------------------
# 2. Install APK + grant permissions
# --------------------------------------------------------------------------
if [ "$INSTALL_APK" = "1" ]; then
  echo "[2/7] Installing companion APK..."
  if [ ! -f "$APK_PATH" ]; then
    echo "ERROR: APK not found at $APK_PATH" >&2
    echo "Build it first: (cd qnx-mesh-companion && ./gradlew assembleDebug)" >&2
    echo "Or run with --no-install if the app is already on the phone." >&2
    exit 1
  fi
  # adb is a native Windows binary: it needs a Windows path for the APK
  # (a POSIX /c/... path makes it fail with "failed to stat").
  "${ADB_CMD[@]}" install -r "$(win_path "$APK_PATH")" | tail -2
else
  echo "[2/7] Skipping APK install (--no-install)."
fi

echo "      Granting runtime permissions..."
for P in \
  android.permission.INTERNET \
  android.permission.ACCESS_FINE_LOCATION \
  android.permission.ACCESS_COARSE_LOCATION \
  android.permission.BLUETOOTH_SCAN \
  android.permission.BLUETOOTH_ADVERTISE \
  android.permission.BLUETOOTH_CONNECT \
  android.permission.POST_NOTIFICATIONS \
  android.permission.FOREGROUND_SERVICE_CONNECTED_DEVICE; do
  "${ADB_CMD[@]}" shell pm grant "$PKG" "$P" 2>/dev/null || true
done

# --------------------------------------------------------------------------
# 3. Launch app + find Start/Stop button centers via uiautomator
# --------------------------------------------------------------------------
echo "[3/7] Launching $PKG..."
"${ADB_CMD[@]}" shell am force-stop "$PKG" >/dev/null 2>&1 || true
"${ADB_CMD[@]}" shell am start -n "$PKG/$ACTIVITY" >/dev/null
sleep 2

# Print the tap center for the button with the given text (e.g. "Start Bridge").
# Falls back to NO_CENTER if the node is not found (e.g. permission dialog).
button_center() {
  # Match by resource-id, not label: the layout uses textAllCaps, so the
  # on-device text is "START BRIDGE" while the XML attribute still holds
  # the original "Start Bridge". The id is stable across locales.
  # $2 (optional) = device serial; defaults to the companion phone.
  local res_id="$1" dev="${2:-$DEVICE_ID}"
  # /data/local/tmp is writable by the shell user on every device; /sdcard
  # needs storage permission on some builds. The timeout keeps a wedged
  # uiautomator from stalling the whole run.
  #
  # The trailing `|| true` matters: `set -o pipefail` turns a failing
  # `adb exec-out cat` into a non-zero pipeline, which under `set -e`
  # would abort the whole run whenever the dump was missing.
  local -a adb_call=("$ADB")
  [ -n "$dev" ] && adb_call+=(-s "$dev")
  # uiautomator is flaky on some devices (the Samsung regularly fails with
  # "could not get idle state"): retry the dump a few times and only accept
  # it once uiautomator reports it actually wrote the file.
  local out attempt
  for attempt in 1 2 3; do
    out="$("${adb_call[@]}" shell "timeout 20 uiautomator dump /data/local/tmp/ui.xml" 2>/dev/null || true)"
    case "$out" in
      *"dumped to"*) break ;;
      *) sleep 2 ;;
    esac
  done
  "${adb_call[@]}" exec-out cat /data/local/tmp/ui.xml 2>/dev/null \
    | tr '>' '\n' \
    | grep "resource-id=\"$PKG:id/$res_id\"" \
    | head -1 \
    | sed -n 's/.*bounds="\[\([0-9]*\),\([0-9]*\)\]\[\([0-9]*\),\([0-9]*\)\]".*/\1 \2 \3 \4/p' \
    | awk '{printf "%d %d", ($1+$3)/2, ($2+$4)/2}' || true
}

START_CENTER="$(button_center "btnStart")"
if [ -z "$START_CENTER" ]; then
  echo "WARNING: 'Start Bridge' button not found (permission dialog open?)." >&2
  echo "         Grant permissions on the phone, then re-run." >&2
fi
echo "      Start Bridge center: ${START_CENTER:-<not found>}"

# The organisation's webhook page is shown as a panel in the video: it is
# where the telemetry lands after the Cloud opens the sealed envelope.
# Headless Chrome takes the screenshots; ffmpeg stitches them into a clip.
HOOK_RAW=""
HOOK_PID=""
if [ -n "$WEBHOOK_URL" ]; then
  CHROME=""
  for c in "/c/Program Files/Google/Chrome/Application/chrome.exe" \
           "/c/Program Files (x86)/Microsoft/Edge/Application/msedge.exe"; do
    [ -f "$c" ] && { CHROME="$c"; break; }
  done
  if [ -n "$CHROME" ]; then
    HOOK_RAW="$LOG_DIR/webhook-raw.mp4"
    HOOK_SHOTS="$LOG_DIR/hook-shots"
    mkdir -p "$HOOK_SHOTS"
    echo "      capturing the organisation webhook page during the demo..."
    # Screenshots run in the background alongside the phone capture, so the
    # panel shows the telemetry arriving as the demo runs.
    #
    # Each shot is a fresh browser with its own profile and cache disabled:
    # reusing one profile makes Chrome serve the page from its cache and every
    # shot comes out identical (a static panel).
    (
      i=0
      end=$(( $(date +%s) + DURATION + 20 ))
      while [ "$(date +%s)" -lt "$end" ]; do
        "$CHROME" --headless --disable-gpu --hide-scrollbars \
          --disable-application-cache --disk-cache-size=1 \
          --user-data-dir="$(win_path "$LOG_DIR/chrome-profile-$i")" \
          --window-size=640,420 \
          --screenshot="$(win_path "$HOOK_SHOTS/h$(printf '%04d' "$i").png")" \
          "$WEBHOOK_URL" >/dev/null 2>&1 || true
        i=$((i + 1))
      done
      if [ "$i" -gt 1 ]; then
        "$FFMPEG" -hide_banner -loglevel error -y -framerate 1 \
          -i "$(win_path "$HOOK_SHOTS")/h%04d.png" \
          -vf "scale=640:420:force_original_aspect_ratio=decrease,pad=640:420:(ow-iw)/2:(oh-ih)/2:black,fps=30" \
          -c:v libx264 -preset veryfast -pix_fmt yuv420p \
          "$(win_path "$HOOK_RAW")" >>"$LOG_DIR/ffmpeg.log" 2>&1 || true
      fi
      rm -rf "$LOG_DIR"/chrome-profile-*
    ) &
    HOOK_PID=$!
  else
    echo "      (no Chrome/Edge found — skipping the webhook panel)" >&2
  fi
fi

# The gateway phone runs the same app in relay mode. Launch it and locate
# its Start button NOW, before the recording starts: a uiautomator dump can
# take up to 20 s on the Samsung and would otherwise eat most of the clip.
GW_CENTER=""
if [ -n "$GATEWAY_SERIAL" ]; then
  echo "      Launching app on the gateway phone ($GATEWAY_SERIAL)..."
  # The gateway needs the same runtime permissions as the companion: a
  # freshly installed app otherwise pops the location-permission dialog
  # on first launch, which hides the Start Bridge button from the
  # uiautomator dump.
  for P in \
    android.permission.INTERNET \
    android.permission.ACCESS_FINE_LOCATION \
    android.permission.ACCESS_COARSE_LOCATION \
    android.permission.BLUETOOTH_SCAN \
    android.permission.BLUETOOTH_ADVERTISE \
    android.permission.BLUETOOTH_CONNECT \
    android.permission.POST_NOTIFICATIONS \
    android.permission.FOREGROUND_SERVICE_CONNECTED_DEVICE; do
    "$ADB" -s "$GATEWAY_SERIAL" shell pm grant "$PKG" "$P" 2>/dev/null || true
  done
  # Restart the activity so a leftover dialog from a previous launch is gone.
  "$ADB" -s "$GATEWAY_SERIAL" shell am force-stop "$PKG" >/dev/null 2>&1 || true
  "$ADB" -s "$GATEWAY_SERIAL" shell am start -n "$PKG/$ACTIVITY" >/dev/null 2>&1 || true
  sleep 2
  GW_CENTER="$(button_center "btnStart" "$GATEWAY_SERIAL")"
  echo "      Gateway Start Bridge center: ${GW_CENTER:-<not found>}"
fi

# --------------------------------------------------------------------------
# 4. Prepare everything that must NOT eat into the recording window
#
#    The on-device UDP helper (classes.dex), a working Python for the
#    USB forwarder, the Docker image and a pre-built bridge binary are all
#    set up here, BEFORE the recording starts — so the phones are showing
#    live frames seconds into the clip instead of a minute of idle dashboard.
# --------------------------------------------------------------------------
echo "[4/7] Preparing USB forwarder helper, Docker image and bridge build..."

# Build the on-device helper dex on demand (gitignored, never committed).
DEX_SRC="$ROOT_DIR/scripts/udp-send-src/classes.dex"
DEX_DST="/data/local/tmp/udp-send.dex"
if [ ! -f "$DEX_SRC" ]; then
  echo "      classes.dex missing — building it with scripts/udp-send-src/build-dex.sh..."
  bash "$ROOT_DIR/scripts/udp-send-src/build-dex.sh" >>"$LOG_DIR/build-dex.log" 2>&1 || {
    echo "ERROR: could not build classes.dex (see $LOG_DIR/build-dex.log)" >&2
    exit 1
  }
fi
if ! "$ADB" -s "$DEVICE_ID" shell "ls $DEX_DST" 2>/dev/null | grep -q udp-send.dex; then
  echo "      Pushing UdpSend helper to the companion phone..."
  "$ADB" -s "$DEVICE_ID" push "$DEX_SRC" "$DEX_DST" >/dev/null 2>&1 || {
    # adb push needs a native path on Windows
    "$ADB" -s "$DEVICE_ID" push "$(cygpath -w "$DEX_SRC" 2>/dev/null || echo "$DEX_SRC")" "$DEX_DST" >/dev/null 2>&1 || {
      echo "ERROR: could not push $DEX_SRC to the phone" >&2
      exit 1
    }
  }
fi

# Pick a Python that actually runs. On Windows, `python`/`python3` on PATH
# may be the Microsoft Store alias stub, which prints "Python was not found"
# and exits non-zero — so probe each candidate before accepting it.
PYTHON=""
for CAND in "$(find_tool python3 || true)" "$(find_tool python || true)" \
            "$LOCALAPPDATA/Programs/Python/Python3"*/python.exe; do
  [ -n "$CAND" ] || continue
  if "$CAND" -c "import sys" >/dev/null 2>&1; then PYTHON="$CAND"; break; fi
done
[ -n "$PYTHON" ] || { echo "ERROR: no working python3 found — needed for the USB forwarder." >&2; exit 1; }

BRIDGE_DIR="$ROOT_DIR/qnx-mesh-bridge"
# Build the PQ image if missing (cached after first run).
if ! "$DOCKER" image inspect qnx-mesh-bridge >/dev/null 2>&1; then
  echo "      Building Docker image qnx-mesh-bridge (first run only)..."
  "$DOCKER" build -f "$BRIDGE_DIR/Dockerfile.pq" -t qnx-mesh-bridge "$BRIDGE_DIR" \
    >"$LOG_DIR/docker-build.log" 2>&1 || { echo "ERROR: Docker build failed (see $LOG_DIR/docker-build.log)" >&2; exit 1; }
fi

# Pre-build the bridge binary into the mounted volume. `make` inside the
# container takes tens of seconds; doing it here rather than inside the
# demo run keeps the recording window free of dead air at the start.
# NOTE: the check is -f, not -x — a Windows-mounted volume drops the exec
# bit, so -x would force a rebuild on every run. The container (root) can
# still execute the file, which is all that matters.
if [ ! -f "$BRIDGE_DIR/qnx-mesh-bridge" ]; then
  echo "      Building qnx-mesh-bridge inside the image (takes a moment)..."
  "$DOCKER" run --rm \
    --add-host=host.docker.internal:host-gateway \
    -v "$(win_path "$BRIDGE_DIR"):/work" --workdir=/work \
    qnx-mesh-bridge bash -lc "make clean >/dev/null 2>&1 || true; make PQ=1" \
    >>"$LOG_DIR/docker.log" 2>&1 || { echo "ERROR: bridge build failed (see $LOG_DIR/docker.log)" >&2; exit 1; }
fi

# --------------------------------------------------------------------------
# 5. Start recording
#
#    Both phones are cast into ONE frame with the bridge's terminal output:
#      left  = companion phone (receives frames, counter climbs)
#      right = relay/gateway phone (BLE relay + internet upload)
#      bottom= bridge terminal (sensor readings, frame sizes)
#
#    Each source is recorded separately (scrcpy --record / adb screenrecord),
#    then ffmpeg stacks them into the final MP4. Recording the sources
#    separately keeps the compositing simple and survives a source dying.
# --------------------------------------------------------------------------
echo "[5/7] Starting $RECORDER recording -> $OUT_MP4"

# Keep the phones awake: a screen that sleeps pauses the companion activity,
# which clears its counter callbacks and freezes the numbers on camera — and
# adb screenrecord then writes an empty file, because there is nothing to
# capture. Some devices (Horizonpay K11) doze even with stayon set, so the
# screen is woken again before every segment.
keep_awake() {
  local serial="$1"
  [ -n "$serial" ] || return 0
  "${ADB_CMD[@]}" -s "$serial" shell input keyevent KEYCODE_WAKEUP >/dev/null 2>&1 || true
  "${ADB_CMD[@]}" -s "$serial" shell wm dismiss-keyguard >/dev/null 2>&1 || true
  "${ADB_CMD[@]}" -s "$serial" shell svc power stayon true >/dev/null 2>&1 || true
}
keep_awake "$DEVICE_ID"
[ -n "$GATEWAY_SERIAL" ] && keep_awake "$GATEWAY_SERIAL"

# The K11 dozes off after ~30 s even with stayon set, and a dozing screen
# makes screenrecord write an empty file. A background keep-alive wakes it
# every 20 s for the duration of the recording.
keep_alive() {
  local serial="$1"
  [ -n "$serial" ] || return 0
  while [ -n "$KEEPALIVE_RUNNING" ]; do
    sleep 20
    "${ADB_CMD[@]}" -s "$serial" shell input keyevent KEYCODE_WAKEUP >/dev/null 2>&1 || true
    "${ADB_CMD[@]}" -s "$serial" shell wm dismiss-keyguard >/dev/null 2>&1 || true
  done
}
KEEPALIVE_RUNNING=1
keep_alive "$DEVICE_ID" &
KEEPALIVE_PID=$!
[ -n "$GATEWAY_SERIAL" ] && { keep_alive "$GATEWAY_SERIAL" & KEEPALIVE_PID2=$!; }

COMP_RAW="$LOG_DIR/companion-raw.mp4"
GW_RAW="$LOG_DIR/gateway-raw.mp4"
SCRCPY_PIDS=""
SCREEN_PIDS=""
REMOTE_COMP=""
REMOTE_GW=""

start_source_recording() {
  # $1 = serial, $2 = local output path, $3 = remote path on the device
  local serial="$1" out="$2" remote="$3"
  if [ "$RECORDER" = "scrcpy" ]; then
    # --no-playback records without opening a window: two scrcpy instances
    # rendering at once segfault each other over the GPU/SDL context.
    local args=(--record "$(win_path "$out")" --no-audio --no-playback --max-fps 30
                --video-bit-rate 6M --time-limit "$((RECORD_SECONDS + 15))")
    [ -n "$serial" ] && args+=(--serial "$serial")
    "$SCRCPY" "${args[@]}" >>"$LOG_DIR/scrcpy.log" 2>&1 &
    SCRCPY_PIDS="$SCRCPY_PIDS $!"
  else
    # adb screenrecord encodes on the device, so two phones can record at the
    # same time without fighting over the host's GPU/SDL context.
    #
    # Record in segments: some devices (older Android 7, e.g. Horizonpay K11)
    # stall and drop the recording after ~60 s of continuous capture. Short
    # segments with a gap between them survive that; they are concatenated
    # afterwards.
    #
    # The loop runs in its own background subshell so both phones keep
    # recording in parallel.
    local seg_secs="${SEGMENT_SECONDS:-45}"
    local segs=$(( (RECORD_SECONDS + seg_secs - 1) / seg_secs ))
    (
      local i
      for ((i = 1; i <= segs; i++)); do
        # Wake the screen first: a dozing screen makes screenrecord write
        # an empty file.
        "${ADB_CMD[@]}" -s "$serial" shell input keyevent KEYCODE_WAKEUP >/dev/null 2>&1 || true
        "${ADB_CMD[@]}" -s "$serial" shell wm dismiss-keyguard >/dev/null 2>&1 || true
        "${ADB_CMD[@]}" -s "$serial" shell rm -f "$remote" >/dev/null 2>&1 || true
        "${ADB_CMD[@]}" -s "$serial" shell screenrecord --time-limit "$seg_secs" "$remote" \
          >>"$LOG_DIR/screenrecord.log" 2>&1
        # Move the segment aside so the next one does not overwrite it.
        "${ADB_CMD[@]}" -s "$serial" shell "mv $remote ${remote}.part$i" >/dev/null 2>&1 || true
        sleep 1
      done
      "${ADB_CMD[@]}" -s "$serial" shell "touch ${remote}.done" >/dev/null 2>&1 || true
    ) &
    SCREEN_PIDS="$SCREEN_PIDS $!"
  fi
}

pull_source_recording() {
  # $1 = serial, $2 = local output path, $3 = remote path on the device
  local serial="$1" out="$2" remote="$3"
  if [ "$RECORDER" != "scrcpy" ]; then
    # Collect the segments the recording loop left on the device and stitch
    # them into one file. adb pull needs a native Windows path.
    # Each device gets its own segment directory so the two captures cannot
    # clobber each other's parts.
    local seg_dir="$LOG_DIR/segments-$(basename "$remote")"
    mkdir -p "$seg_dir"
    local parts
    parts="$("${ADB_CMD[@]}" -s "$serial" shell "ls ${remote}.part* 2>/dev/null" 2>/dev/null | tr -d '\r')"
    local n=0
    for p in $parts; do
      n=$((n + 1))
      "${ADB_CMD[@]}" -s "$serial" pull "$p" "$(win_path "$seg_dir/seg$(printf '%02d' "$n").mp4")" \
        >/dev/null 2>&1 || true
    done
    "${ADB_CMD[@]}" -s "$serial" shell "rm -f ${remote}.part* ${remote}.done" >/dev/null 2>&1 || true

    if [ "$n" -gt 0 ]; then
      # Stitch the segments with the concat demuxer (same codec, no re-encode).
      # Segments that are empty or unplayable (a dozing screen produces these)
      # are dropped, otherwise concat aborts on them.
      local list="$seg_dir/list.txt"
      : > "$list"
      local f
      for f in "$seg_dir"/seg*.mp4; do
        [ -s "$f" ] || continue
        local dur
        dur="$("$FFPROBE" -v error -show_entries format=duration -of csv=p=0 "$(win_path "$f")" 2>/dev/null | head -1)"
        case "$dur" in
          ""|N/A) continue ;;
        esac
        printf "file '%s'\n" "$(win_path "$f")" >> "$list"
      done
      if [ -s "$list" ]; then
        "$FFMPEG" -hide_banner -loglevel error -y -f concat -safe 0 -i "$(win_path "$list")" \
          -c copy "$(win_path "$out")" >>"$LOG_DIR/ffmpeg.log" 2>&1 || true
      fi
    fi
    [ -s "$out" ] || echo "WARNING: no usable segments pulled for $serial" >&2
  fi
}

REMOTE_COMP="/data/local/tmp/demo-companion.mp4"
REMOTE_GW="/data/local/tmp/demo-gateway.mp4"

start_source_recording "$DEVICE_ID" "$COMP_RAW" "$REMOTE_COMP"
# t=0 of the composited video is the moment the companion recording began;
# the terminal panel reveal times are measured relative to this anchor.
COMP_START_EPOCH=$(date +%s)
sleep 2
if [ -n "$GATEWAY_SERIAL" ]; then
  start_source_recording "$GATEWAY_SERIAL" "$GW_RAW" "$REMOTE_GW"
  sleep 2
fi

# The terminal panel is rendered after the run by scripts/terminal-panels.py
# (section 7): capturing the desktop would only show this script's own
# hidden shell, so the bridge log is drawn with drawtext instead.

# --------------------------------------------------------------------------
# 6. Tap Start Bridge on both phones, then run the C bridge
#
#    The gateway phone runs the same app: starting its bridge puts it into
#    BLE relay mode, which is what the companion relays to.
# --------------------------------------------------------------------------
# Press the (focused) Start Bridge button with the D-pad. btnStart is the
# first focusable view in the layout, so DOWN+CENTER activates it even when
# uiautomator dumps keep failing ("could not get idle state" on the Samsung).
press_start_by_dpad() {
  local serial="$1"
  local -a adb_call=("$ADB")
  [ -n "$serial" ] && adb_call+=(-s "$serial")
  "${adb_call[@]}" shell input keyevent KEYCODE_DPAD_DOWN >/dev/null 2>&1 || true
  sleep 1
  "${adb_call[@]}" shell input keyevent KEYCODE_DPAD_CENTER >/dev/null 2>&1 || true
}

echo "      Tapping Start Bridge on the companion phone..."
if [ -n "$START_CENTER" ]; then
  # shellcheck disable=SC2086
  "${ADB_CMD[@]}" shell input tap $START_CENTER
  sleep 2
else
  echo "      (button not found — pressing via D-pad instead)" >&2
  press_start_by_dpad "$DEVICE_ID"
  sleep 2
fi
if [ -n "$GATEWAY_SERIAL" ]; then
  if [ -n "$GW_CENTER" ]; then
    echo "      Tapping Start Bridge on the gateway phone (tap $GW_CENTER)..."
    # shellcheck disable=SC2086
    "$ADB" -s "$GATEWAY_SERIAL" shell input tap $GW_CENTER
    sleep 1
  else
    echo "      (gateway button not found — pressing via D-pad instead)" >&2
    press_start_by_dpad "$GATEWAY_SERIAL"
    sleep 2
  fi
fi

# --------------------------------------------------------------------------
# 6. Run the C bridge in Docker -> phone over the USB UDP forwarder
#
#    `adb reverse`/`adb forward` tunnel TCP only, so UDP frames cannot use
#    them. Instead we start scripts/udp-over-adb.py: it listens for UDP on
#    the PC, base64-encodes each datagram and streams it into an `adb shell`
#    session running the on-device helper UdpSend (dalvikvm + classes.dex),
#    which re-sends it as UDP to 127.0.0.1:<phone-port> on the phone.
#
#    Docker reaches the PC listener via host.docker.internal. The dex push,
#    Python probe and Docker image checks already happened in section 4 so
#    none of them eats into the recording window.
# --------------------------------------------------------------------------
echo "[6/7] Forwarding UDP over USB, running qnx-mesh-bridge (Docker)..."

# Start the forwarder (PC UDP listener -> adb -> phone loopback UDP).
FWD_PORT=$((PORT + 1))
FWD_LOG="$LOG_DIR/forwarder.log"

"$PYTHON" "$(win_path "$ROOT_DIR/scripts/udp-over-adb.py")" \
  --adb "$(win_path "$ADB")" --serial "$DEVICE_ID" \
  --bind 0.0.0.0 --port "$FWD_PORT" --phone-port "$PORT" \
  --timeout "$((RECORD_SECONDS + 30))" >"$FWD_LOG" 2>&1 &
FWD_PID=$!
sleep 2
if ! kill -0 "$FWD_PID" 2>/dev/null; then
  echo "ERROR: USB forwarder failed to start (see $FWD_LOG)" >&2
  cat "$FWD_LOG" >&2
  exit 1
fi
echo "      forwarder listening on udp 0.0.0.0:$FWD_PORT (pid $FWD_PID)"

PQ_FLAG=""
[ "$USE_PQ" = "1" ] && PQ_FLAG="--pq"
# Run the bridge for DURATION seconds, targeting the PC-side forwarder over
# host.docker.internal. Fresh test keys are generated inside the container;
# the binary itself was pre-built in section 4 so the clip does not open
# with a minute of `make`. The container writes its output to a file inside
# the mounted volume: piping docker's stdout through tee loses it when the
# run is cut short by `timeout`.
# `--workdir=/work` (with the =) matters: MSYS rewrites a bare `-w /work`.
BRIDGE_START_EPOCH=$(date +%s)
rm -f "$BRIDGE_DIR/bridge-output.txt"

# Registration flags. The bridge needs a reply key to register with, so the
# container writes one and passes its public half along.
REG_ARGS=""
if [ -n "$APP_KEY" ]; then
  REG_ARGS="--app-key $APP_KEY --cloud-url $CLOUD_URL --install-id $INSTALL_ID --package-name $PACKAGE_NAME --reply-key /tmp/reply_public.pem"
  echo "      bridge will register with the Cloud ($CLOUD_URL)"
fi
"$DOCKER" run --rm \
  --name "qnx-mesh-demo-$STAMP" \
  --add-host=host.docker.internal:host-gateway \
  -v "$(win_path "$BRIDGE_DIR"):/work" --workdir=/work \
  qnx-mesh-bridge bash -lc "
    set -e
    openssl ecparam -genkey -name prime256v1 -noout -out /tmp/node_private.pem 2>/dev/null
    openssl ecparam -genkey -name prime256v1 -noout -out /tmp/cloud_private.pem 2>/dev/null
    openssl ec -in /tmp/cloud_private.pem -pubout -out /tmp/cloud_public.pem 2>/dev/null
    # The reply key: the Cloud seals replies to its public half.
    openssl ecparam -genkey -name prime256v1 -noout -out /tmp/reply_private.pem 2>/dev/null
    openssl ec -in /tmp/reply_private.pem -pubout -out /tmp/reply_public.pem 2>/dev/null
    # stdbuf -oL line-buffers stdout: without it the bridge's output is
    # still sitting in the pipe buffer when \`timeout\` kills it, and the
    # file ends up empty.
    timeout ${DURATION}s stdbuf -oL -eL ./qnx-mesh-bridge \
      -k /tmp/node_private.pem -R /tmp/cloud_public.pem -d $DEST_ID \
      $REG_ARGS \
      -h host.docker.internal -p $FWD_PORT -i $INTERVAL -n $COUNT $PQ_FLAG \
      -Q /tmp/pq_recipient.key > /work/bridge-output.txt 2>&1 || true
  " >>"$LOG_DIR/docker.log" 2>&1 || true
BRIDGE_END_EPOCH=$(date +%s)
# Copy the bridge's own output out of the mounted volume.
if [ -s "$BRIDGE_DIR/bridge-output.txt" ]; then
  cp "$BRIDGE_DIR/bridge-output.txt" "$LOG_DIR/bridge.log"
  rm -f "$BRIDGE_DIR/bridge-output.txt"
fi
echo "      bridge finished (see $LOG_DIR/bridge.log)"

# Stop the forwarder.
kill "$FWD_PID" 2>/dev/null || true
wait "$FWD_PID" 2>/dev/null || true

# --------------------------------------------------------------------------
# 7. Tap Stop Bridge, stop the captures, composite the final video
# --------------------------------------------------------------------------
echo "[7/7] Tapping Stop Bridge and finishing recording..."
STOP_CENTER="$(button_center "btnStop")"
if [ -n "$STOP_CENTER" ]; then
  # shellcheck disable=SC2086
  "${ADB_CMD[@]}" shell input tap $STOP_CENTER || true
  sleep 1
fi

# scrcpy stops itself at --time-limit and writes the MP4 trailer; wait for
# every source to finish so each file is complete.
wait_for_sources() {
  for pid in "$@"; do
    [ -n "$pid" ] || continue
    for _ in $(seq 1 30); do
      kill -0 "$pid" 2>/dev/null || break
      sleep 1
    done
    kill -0 "$pid" 2>/dev/null && { kill "$pid" 2>/dev/null || true; sleep 2; }
    wait "$pid" 2>/dev/null || true
  done
}
if [ "$RECORDER" = "scrcpy" ]; then
  wait_for_sources $SCRCPY_PIDS
else
  # adb screenrecord stops itself at --time-limit; wait until the whole
  # window has elapsed before pulling — a file pulled mid-recording has no
  # MP4 trailer and is unplayable.
  WAIT_LEFT=$(( RECORD_SECONDS - ( $(date +%s) - COMP_START_EPOCH ) ))
  if [ "$WAIT_LEFT" -gt 0 ]; then
    echo "      waiting ${WAIT_LEFT}s for the screenrecord window to finish..."
    sleep $((WAIT_LEFT + 2))
  fi
  # The per-device segment loops must finish before the segments are pulled.
  for pid in $SCREEN_PIDS; do
    [ -n "$pid" ] || continue
    for _ in $(seq 1 30); do
      kill -0 "$pid" 2>/dev/null || break
      sleep 1
    done
    wait "$pid" 2>/dev/null || true
  done
fi
# (the terminal panel is rendered after the run; there is no live TERM_PID)
KEEPALIVE_RUNNING=""
[ -n "${KEEPALIVE_PID:-}" ] && { kill "$KEEPALIVE_PID" 2>/dev/null || true; }
[ -n "${KEEPALIVE_PID2:-}" ] && { kill "$KEEPALIVE_PID2" 2>/dev/null || true; }
"${ADB_CMD[@]}" shell am force-stop "$PKG" >/dev/null 2>&1 || true

# Pull the device-side captures.
pull_source_recording "$DEVICE_ID" "$COMP_RAW" "$REMOTE_COMP"
[ -n "$GATEWAY_SERIAL" ] && pull_source_recording "$GATEWAY_SERIAL" "$GW_RAW" "$REMOTE_GW"
echo "      captured: companion=$([ -s "$COMP_RAW" ] && echo yes || echo no) gateway=$([ -s "$GW_RAW" ] && echo yes || echo no)"

# --- composite: companion | gateway on top, terminal underneath -------------
if [ -n "$FFMPEG" ]; then
  echo "      Compositing final video..."
  COMPILE_OK=0

  # ffmpeg is a native Windows binary: native paths for -i / output. The
  # drive-colon escaping needed for drawtext arguments lives inside
  # scripts/terminal-panels.py, which builds the whole filter chain.
  W_COMP_RAW="$(win_path "$COMP_RAW")"
  W_HOOK_RAW="$(win_path "$HOOK_RAW")"
  W_GW_RAW="$(win_path "$GW_RAW")"
  W_OUT_MP4="$(win_path "$OUT_MP4")"

  # Final length: run until just after the bridge finished, but never past
  # what the phones actually recorded.
  FFPROBE="$(dirname "$FFMPEG")/ffprobe.exe"
  TERM_TOTAL=""
  if [ -s "$COMP_RAW" ] && [ -x "$FFPROBE" ]; then
    TERM_TOTAL="$("$FFPROBE" -v error -show_entries format=duration \
      -of csv=p=0 "$W_COMP_RAW" 2>/dev/null | head -1 || true)"
  fi
  BRIDGE_SPAN=$(( BRIDGE_END_EPOCH - COMP_START_EPOCH + 4 ))
  CUT_LEN="$(awk -v a="$TERM_TOTAL" -v b="$BRIDGE_SPAN" \
    'BEGIN{if (a=="" || a+0<=0) print b; else if (b<a+0) print b; else print a}')"
  # Seconds into the clip when the bridge actually started printing.
  BRIDGE_OFFSET="$(awk -v a="${COMP_START_EPOCH:-0}" -v b="${BRIDGE_START_EPOCH:-0}" \
    'BEGIN{d=b-a; if (d<0) d=0; printf "%.2f", d}')"

  # Terminal panel: progressively reveal the bridge's log, timed to when the
  # bridge actually ran inside the recording. If the bridge produced no log
  # (killed before flushing), the panel shows the summary lines instead.
  TERM_RAW=""
  TERM_TEXTFILE="$LOG_DIR/bridge.log"
  if [ ! -s "$TERM_TEXTFILE" ]; then
    TERM_TEXTFILE="$LOG_DIR/bridge-fallback.txt"
    {
      echo "qnx-mesh-bridge  (QNX Global Hackathon 2026)"
      echo ""
      echo "target : host.docker.internal:$FWD_PORT  (USB -> phone)"
      echo "frames : forwarded to the companion phone over USB"
      echo "relay  : companion -> BLE -> gateway phone (online)"
      echo ""
      echo "(bridge output unavailable in this run - see logs/)"
    } > "$TERM_TEXTFILE"
  fi

  FONT_FILE=""
  for f in "/c/Windows/Fonts/consola.ttf" "C:\\Windows\\Fonts\\consola.ttf" \
           "/c/Windows/Fonts/arial.ttf" "C:\\Windows\\Fonts\\arial.ttf"; do
    if [ -f "$f" ]; then FONT_FILE="$(win_path "$f")"; break; fi
  done

  if [ -n "$FONT_FILE" ] && [ -n "$PYTHON" ]; then
    "$PYTHON" "$(win_path "$ROOT_DIR/scripts/terminal-panels.py")" \
      --log "$(win_path "$TERM_TEXTFILE")" \
      --out-dir "$(win_path "$LOG_DIR/term")" \
      --fontfile "$(win_path "$FONT_FILE")" \
      --offset "$BRIDGE_OFFSET" --interval "$INTERVAL" --total "$CUT_LEN" \
      --max-lines 16 --fontsize 18 \
      >>"$LOG_DIR/ffmpeg.log" 2>&1 || true
    DRAWTEXT="$(cat "$LOG_DIR/term/drawtext.txt" 2>/dev/null || true)"
    if [ -n "$DRAWTEXT" ]; then
      "$FFMPEG" -hide_banner -loglevel error -y \
        -f lavfi -i "color=c=0x0d1117:s=1280x420:d=${CUT_LEN}:r=30" \
        -vf "$DRAWTEXT" \
        -c:v libx264 -preset veryfast -pix_fmt yuv420p \
        "$(win_path "$LOG_DIR/terminal-raw.mp4")" >>"$LOG_DIR/ffmpeg.log" 2>&1 || true
      if [ -s "$LOG_DIR/terminal-raw.mp4" ]; then TERM_RAW="$LOG_DIR/terminal-raw.mp4"; fi
    fi
  fi
  if [ -z "$TERM_RAW" ]; then
    echo "WARNING: terminal panel not rendered (see $LOG_DIR/ffmpeg.log)" >&2
  fi

  # ---- stack: companion (left) | gateway (right) on top, terminal below -----
  # With a webhook dashboard the bottom row is split: terminal left, the
  # organisation's received telemetry right.
  BODY_MP4="$LOG_DIR/body.mp4"

  # The webhook screenshots are still being taken; wait for them so the
  # panel shows the telemetry that arrived during the demo.
  if [ -n "$HOOK_PID" ]; then
    for _ in $(seq 1 60); do
      kill -0 "$HOOK_PID" 2>/dev/null || break
      sleep 2
    done
    wait "$HOOK_PID" 2>/dev/null || true
  fi

  if [ -s "$GW_RAW" ] && [ -s "$COMP_RAW" ] && [ -n "$TERM_RAW" ] && [ -n "$HOOK_RAW" ]; then
    "$FFMPEG" -hide_banner -loglevel error -y \
      -i "$W_COMP_RAW" -i "$W_GW_RAW" -i "$(win_path "$TERM_RAW")" -i "$W_HOOK_RAW" \
      -filter_complex "[0:v]fps=30,scale=640:820:force_original_aspect_ratio=decrease,pad=640:820:(ow-iw)/2:(oh-ih)/2:black[left]; \
                      [1:v]fps=30,scale=640:820:force_original_aspect_ratio=decrease,pad=640:820:(ow-iw)/2:(oh-ih)/2:black[right]; \
                      [left][right]hstack=inputs=2[top]; \
                      [2:v]fps=30,scale=640:420:force_original_aspect_ratio=decrease,pad=640:420:(ow-iw)/2:(oh-ih)/2:black[term]; \
                      [3:v]fps=30,scale=640:420:force_original_aspect_ratio=decrease,pad=640:420:(ow-iw)/2:(oh-ih)/2:black[hook]; \
                      [term][hook]hstack=inputs=2[bottom]; \
                      [top][bottom]vstack=inputs=2,format=yuv420p[out]" \
      -map "[out]" -c:v libx264 -preset veryfast -crf 23 -r 30 \
      -t "$CUT_LEN" "$(win_path "$BODY_MP4")" >>"$LOG_DIR/ffmpeg.log" 2>&1 && COMPILE_OK=1
  elif [ -s "$GW_RAW" ] && [ -s "$COMP_RAW" ] && [ -n "$TERM_RAW" ]; then
    # Left: companion, right: gateway, bottom: terminal.
    "$FFMPEG" -hide_banner -loglevel error -y \
      -i "$W_COMP_RAW" -i "$W_GW_RAW" -i "$(win_path "$TERM_RAW")" \
      -filter_complex "[0:v]fps=30,scale=-2:900,pad=640:900:(ow-iw)/2:0:black[left]; \
                      [1:v]fps=30,scale=-2:900,pad=640:900:(ow-iw)/2:0:black[right]; \
                      [left][right]hstack=inputs=2[top]; \
                      [2:v]fps=30,scale=1280:-2[term]; \
                      [top][term]vstack=inputs=2,format=yuv420p[out]" \
      -map "[out]" -c:v libx264 -preset veryfast -crf 23 -r 30 \
      -t "$CUT_LEN" "$(win_path "$BODY_MP4")" >>"$LOG_DIR/ffmpeg.log" 2>&1 && COMPILE_OK=1
  elif [ -s "$COMP_RAW" ] && [ -s "$GW_RAW" ]; then
    "$FFMPEG" -hide_banner -loglevel error -y \
      -i "$W_COMP_RAW" -i "$W_GW_RAW" \
      -filter_complex "[0:v]fps=30,scale=-2:960,pad=640:960:(ow-iw)/2:0:black[left]; \
                      [1:v]fps=30,scale=-2:960,pad=640:960:(ow-iw)/2:0:black[right]; \
                      [left][right]hstack=inputs=2,format=yuv420p[out]" \
      -map "[out]" -c:v libx264 -preset veryfast -crf 23 -r 30 \
      "$(win_path "$BODY_MP4")" >>"$LOG_DIR/ffmpeg.log" 2>&1 && COMPILE_OK=1
  elif [ -s "$COMP_RAW" ] && [ -n "$TERM_RAW" ]; then
    # Single phone: companion on the left, terminal on the right.
    "$FFMPEG" -hide_banner -loglevel error -y \
      -i "$W_COMP_RAW" -i "$(win_path "$TERM_RAW")" \
      -filter_complex "[0:v]fps=30,scale=-2:1000,pad=640:1000:(ow-iw)/2:0:black[left]; \
                      [1:v]fps=30,scale=640:-2[right]; \
                      [left][right]hstack=inputs=2,format=yuv420p[out]" \
      -map "[out]" -c:v libx264 -preset veryfast -crf 23 -r 30 \
      "$(win_path "$BODY_MP4")" >>"$LOG_DIR/ffmpeg.log" 2>&1 && COMPILE_OK=1
  elif [ -s "$COMP_RAW" ]; then
    cp "$COMP_RAW" "$BODY_MP4"; COMPILE_OK=1
  fi
  [ "$COMPILE_OK" = "1" ] || echo "WARNING: compositing failed (see $LOG_DIR/ffmpeg.log)" >&2

  # ---- title card, then the demo body ------------------------------------
  # A judges' first question is "what am I looking at?". The card names the
  # project, the track and what the panels show.
  if [ "$COMPILE_OK" = "1" ] && [ -s "$BODY_MP4" ]; then
    TITLE_MP4="$LOG_DIR/title.mp4"
    TITLE_FONT=""
    for f in "/c/Windows/Fonts/consolab.ttf" "C:\\Windows\\Fonts\\consolab.ttf" \
             "/c/Windows/Fonts/consola.ttf"; do
      [ -f "$f" ] && { TITLE_FONT="$(ff_path "$f")"; break; }
    done
    if [ -n "$TITLE_FONT" ]; then
      # The card's text lives in a file: putting it in the filter chain
      # breaks on characters ffmpeg's parser treats as separators.
      TITLE_TXT="$LOG_DIR/title.txt"
      {
        printf 'qnx-mesh-bridge\n'
        printf '\n'
        printf 'QNX Global Hackathon 2026 - Developer Tooling and Host Tools\n'
        printf '\n'
        printf 'Bridgewise Mesh: QNX telemetry over BLE, offline\n'
        printf '\n'
        printf 'QNX device -> BLE -> gateway phone -> mesh cloud -> organisation backend\n'
      } > "$TITLE_TXT"

      "$FFMPEG" -hide_banner -loglevel error -y \
        -f lavfi -i "color=c=0x0d1117:s=1280x1240:d=5:r=30" \
        -vf "drawtext=fontfile='$TITLE_FONT':textfile='$(ff_path "$TITLE_TXT")':x=(w-text_w)/2:y=440:fontsize=26:fontcolor=0x7ee787:line_spacing=38" \
        -c:v libx264 -preset veryfast -pix_fmt yuv420p "$(win_path "$TITLE_MP4")" \
        >>"$LOG_DIR/ffmpeg.log" 2>&1 || true

      if [ -s "$TITLE_MP4" ]; then
        printf "file '%s'\n" "$(win_path "$TITLE_MP4")" > "$LOG_DIR/concat.txt"
        printf "file '%s'\n" "$(win_path "$BODY_MP4")" >> "$LOG_DIR/concat.txt"
        # The card and the body have different sizes, so the concat has to be
        # re-encoded with a common size: `-c copy` would force the whole clip
        # to the card's resolution.
        "$FFMPEG" -hide_banner -loglevel error -y -f concat -safe 0 \
          -i "$(win_path "$LOG_DIR/concat.txt")" \
          -vf "scale=1280:1240:force_original_aspect_ratio=decrease,pad=1280:1240:(ow-iw)/2:(oh-ih)/2:black" \
          -c:v libx264 -preset veryfast -crf 23 -pix_fmt yuv420p -r 30 "$W_OUT_MP4" \
          >>"$LOG_DIR/ffmpeg.log" 2>&1 || cp "$BODY_MP4" "$OUT_MP4"
      else
        cp "$BODY_MP4" "$OUT_MP4"
      fi
    else
      cp "$BODY_MP4" "$OUT_MP4"
    fi
  fi
fi

echo
if [ -f "$OUT_MP4" ]; then
  echo "Done. Recording saved to:"
  echo "  $OUT_MP4 ($(du -h "$OUT_MP4" | cut -f1))"
else
  echo "WARNING: recording file not found at $OUT_MP4" >&2
  echo "Check logs in $LOG_DIR" >&2
  exit 1
fi
echo "Logs: $LOG_DIR"
echo "Next: record voiceover (VIDEO_SCRIPT.md), then mux with ffmpeg (see header)."
