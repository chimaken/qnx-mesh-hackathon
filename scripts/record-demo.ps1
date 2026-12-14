<#
.SYNOPSIS
  Automated phone-screen demo recording for QNX Mesh Companion (Windows).

.DESCRIPTION
  Mirrors + records the Android phone screen with scrcpy (or falls back to
  `adb screenrecord`), taps Start Bridge, runs qnx-mesh-bridge in Docker
  sending frames to the phone over `adb reverse` (USB, no Wi-Fi needed),
  then taps Stop Bridge and saves the clip to recordings\.

  This is the PowerShell twin of scripts\record-demo.sh — same behavior.

.PARAMETER NoInstall
  Skip adb install (reuse the APK already on the phone).

.PARAMETER Seconds
  Recording length in seconds (default: 12; max 170 for adb recorder).

.PARAMETER Interval
  Bridge sensor interval in seconds (default: 5).

.PARAMETER Count
  Frames to send, 0 = until timer ends (default: 0).

.PARAMETER Pq
  Enable ML-KEM-768 post-quantum layer in the bridge.

.PARAMETER Recorder
  scrcpy (default) or adb (adb screenrecord fallback).

.PARAMETER Serial
  Target device serial (for multiple devices).

.EXAMPLE
  powershell -ExecutionPolicy Bypass -File scripts\record-demo.ps1
  powershell -ExecutionPolicy Bypass -File scripts\record-demo.ps1 -Seconds 12 -Count 6 -Pq

.NOTES
  Prerequisites: phone with USB debugging, Docker Desktop, scrcpy (optional),
  built APK at qnx-mesh-companion\app\build\outputs\apk\debug\app-debug.apk.

  Voiceover: record separately (see VIDEO_SCRIPT.md), then mux with ffmpeg:
    ffmpeg -i recordings\demo-YYYYMMDD-HHMMSS.mp4 -i voiceover.wav `
      -map 0:v -map 1:a -c:v copy -c:a aac -shortest recordings\demo-final.mp4
#>
[CmdletBinding()]
param(
    [switch]$NoInstall,
    [int]$Seconds = 12,
    [int]$Interval = 5,
    [int]$Count = 0,
    [switch]$Pq,
    [ValidateSet("scrcpy", "adb")]
    [string]$Recorder = "scrcpy",
    [string]$Serial = ""
)

$ErrorActionPreference = "Stop"

$Pkg      = "io.bridgewise.qnxcompanion"
$Activity = ".MainActivity"
$Port     = 9876

$RootDir  = (Resolve-Path (Join-Path $PSScriptRoot "..")).Path
$ApkPath  = if ($env:APK_PATH) { $env:APK_PATH } else { Join-Path $RootDir "qnx-mesh-companion\app\build\outputs\apk\debug\app-debug.apk" }
$OutDir   = Join-Path $RootDir "recordings"
New-Item -ItemType Directory -Force -Path $OutDir | Out-Null

$Stamp   = Get-Date -Format "yyyyMMdd-HHmmss"
$OutMp4  = Join-Path $OutDir "demo-$Stamp.mp4"
$LogDir  = Join-Path $OutDir "logs-$Stamp"
New-Item -ItemType Directory -Force -Path $LogDir | Out-Null

function Find-Tool {
    param([string]$Name, [string[]]$Candidates = @())
    $cmd = Get-Command $Name -ErrorAction SilentlyContinue
    if ($cmd) { return $cmd.Source }
    foreach ($c in $Candidates) {
        if ($c -and (Test-Path $c)) { return $c }
    }
    if ($Name -eq "scrcpy") {
        $hit = Get-ChildItem "$env:LOCALAPPDATA\Microsoft\WinGet\Packages\Genymobile.scrcpy_*\scrcpy-win64-*\scrcpy.exe" -ErrorAction SilentlyContinue | Select-Object -First 1
        if ($hit) { return $hit.FullName }
    }
    if ($Name -eq "python") {
        $hit = Get-ChildItem "$env:LOCALAPPDATA\Programs\Python\Python3*\python.exe" -ErrorAction SilentlyContinue | Select-Object -First 1
        if ($hit) { return $hit.FullName }
    }
    return $null
}

$AdbCandidates = @(
    (Join-Path $env:ANDROID_HOME "platform-tools\adb.exe"),
    "C:\Users\NEW USER\AppData\Local\Android\Sdk\platform-tools\adb.exe",
    (Join-Path $env:LOCALAPPDATA "Android\Sdk\platform-tools\adb.exe")
)
$Adb = Find-Tool "adb" $AdbCandidates
if (-not $Adb) { throw "adb not found. Install Android platform-tools." }

$Scrcpy = $null
if ($Recorder -eq "scrcpy") {
    $Scrcpy = Find-Tool "scrcpy"
    if (-not $Scrcpy) {
        Write-Warning "scrcpy not found - falling back to adb screenrecord."
        $Recorder = "adb"
    }
}

$Docker = Find-Tool "docker"
if (-not $Docker) { throw "docker not found (needed to run the C bridge)." }

$AdbArgs = @()
if ($Serial) { $AdbArgs += @("-s", $Serial) }

function Invoke-Adb {
    param([Parameter(ValueFromRemainingArguments = $true)][string[]]$Rest)
    & $Adb @AdbArgs @Rest
}

Write-Host "== QNX Mesh demo recorder =="
Write-Host "adb:      $Adb"
if ($Scrcpy) { Write-Host "recorder: $Recorder ($Scrcpy)" } else { Write-Host "recorder: $Recorder" }
Write-Host "output:   $OutMp4"
Write-Host "logs:     $LogDir"
Write-Host ""

# --- 1. Device check -------------------------------------------------------
Write-Host "[1/7] Checking for a connected device..."
& $Adb start-server 2>$null | Out-Null
$deviceLines = (& $Adb @AdbArgs devices) | Select-Object -Skip 1 | Where-Object { $_ -match "\tdevice$" }
if (-not $deviceLines) {
    throw "No authorized Android device found. Connect phone by USB with USB debugging (or adb tcpip/connect), then verify with: adb devices"
}
$deviceIds = $deviceLines | ForEach-Object { ($_ -split "\s+")[0] }
if (-not $Serial -and $deviceIds.Count -gt 1) {
    throw "Multiple devices found - pass -Serial. Detected: $($deviceIds -join ', ')"
}
$DeviceId = if ($Serial) { $Serial } else { $deviceIds[0] }
Write-Host "      device: $DeviceId"

# --- 2. Install APK + permissions ------------------------------------------
if (-not $NoInstall) {
    Write-Host "[2/7] Installing companion APK..."
    if (-not (Test-Path $ApkPath)) {
        throw "APK not found at $ApkPath. Build it first: (cd qnx-mesh-companion; .\gradlew.bat assembleDebug) or run with -NoInstall."
    }
    Invoke-Adb install -r $ApkPath | Select-Object -Last 2
} else {
    Write-Host "[2/7] Skipping APK install (-NoInstall)."
}

Write-Host "      Granting runtime permissions..."
$perms = @(
    "android.permission.INTERNET",
    "android.permission.ACCESS_FINE_LOCATION",
    "android.permission.ACCESS_COARSE_LOCATION",
    "android.permission.BLUETOOTH_SCAN",
    "android.permission.BLUETOOTH_ADVERTISE",
    "android.permission.BLUETOOTH_CONNECT",
    "android.permission.POST_NOTIFICATIONS",
    "android.permission.FOREGROUND_SERVICE_CONNECTED_DEVICE"
)
foreach ($p in $perms) { Invoke-Adb shell pm grant $Pkg $p 2>$null | Out-Null }

# --- 3. Launch + button centers ---------------------------------------------
Write-Host "[3/7] Launching $Pkg..."
Invoke-Adb shell am force-stop $Pkg 2>$null | Out-Null
Invoke-Adb shell am start -n "$Pkg/$Activity" 2>$null | Out-Null
Start-Sleep -Seconds 2

function Get-ButtonCenter {
    # Match by resource-id, not label: the layout uses textAllCaps, so the
    # on-device text is "START BRIDGE" while the XML attribute still holds
    # the original "Start Bridge". The id is stable across locales.
    param([string]$ResId)
    Invoke-Adb shell "timeout 15 uiautomator dump /data/local/tmp/ui.xml" 2>$null | Out-Null
    $xml = (Invoke-Adb exec-out cat /data/local/tmp/ui.xml 2>$null) -join "`n"
    if ($xml -match "resource-id=""$Pkg`:id/$ResId""[^>]*bounds=""\[(\d+),(\d+)\]\[(\d+),(\d+)\]""") {
        $x1, $y1, $x2, $y2 = [int]$Matches[1], [int]$Matches[2], [int]$Matches[3], [int]$Matches[4]
        return "$(($x1 + $x2) / 2) $(($y1 + $y2) / 2)"
    }
    return $null
}

$StartCenter = Get-ButtonCenter "btnStart"
if ($StartCenter) { Write-Host "      Start Bridge center: $StartCenter" }
else { Write-Warning "Start Bridge button not found (permission dialog open?). Grant permissions on the phone, then re-run." }

# --- 4. Start recording ------------------------------------------------------
Write-Host "[4/7] Starting $Recorder recording -> $OutMp4"
$RecProc = $null
if ($Recorder -eq "scrcpy") {
    $scrcpyArgs = @("--record", $OutMp4, "--no-audio", "--max-fps", "30", "--video-bit-rate", "8M")
    if ($Serial) { $scrcpyArgs += @("--serial", $Serial) }
    $RecProc = Start-Process -FilePath $Scrcpy -ArgumentList $scrcpyArgs `
        -RedirectStandardOutput (Join-Path $LogDir "scrcpy.log") `
        -RedirectStandardError (Join-Path $LogDir "scrcpy.err.log") -PassThru -NoNewWindow
    Start-Sleep -Seconds 3
    if ($RecProc.HasExited) {
        Write-Warning "scrcpy exited early - falling back to adb screenrecord. See $LogDir\scrcpy.err.log"
        $Recorder = "adb"; $RecProc = $null
    }
}

$RemoteMp4 = "/data/local/tmp/demo-$Stamp.mp4"
if ($Recorder -eq "adb") {
    if ($Seconds -gt 170) { throw "--Seconds must be <= 170 for adb recorder." }
    Invoke-Adb shell rm -f $RemoteMp4 2>$null | Out-Null
    $RecProc = Start-Process -FilePath $Adb -ArgumentList (@AdbArgs + @("shell", "screenrecord", "--time-limit", "$Seconds", $RemoteMp4)) `
        -RedirectStandardOutput (Join-Path $LogDir "screenrecord.log") `
        -RedirectStandardError (Join-Path $LogDir "screenrecord.err.log") -PassThru -NoNewWindow
    Start-Sleep -Seconds 1
}

# --- 5. Tap Start Bridge ------------------------------------------------------
Write-Host "[5/7] Tapping Start Bridge..."
if ($StartCenter) {
    $parts = $StartCenter -split " "
    Invoke-Adb shell input tap $parts[0] $parts[1]
    Start-Sleep -Seconds 2
} else {
    Write-Warning "(skipped - tap Start Bridge manually on the phone)"
}

# --- 6. Run bridge in Docker -> phone over the USB UDP forwarder -------------
#
# `adb reverse`/`adb forward` tunnel TCP only, so UDP frames cannot use them.
# scripts/udp-over-adb.py listens for UDP on the PC, base64-encodes each
# datagram and streams it into an `adb shell` session running the on-device
# helper UdpSend (dalvikvm + classes.dex), which re-sends it as UDP to
# 127.0.0.1:<port> on the phone. Docker reaches the PC listener through
# host.docker.internal.
Write-Host "[6/7] Starting qnx-mesh-bridge (Docker) -> phone over USB UDP forwarder..."

$DexSrc = Join-Path $RootDir "scripts\udp-send-src\classes.dex"
$DexDst = "/data/local/tmp/udp-send.dex"
if (-not (Test-Path $DexSrc)) { throw "Missing $DexSrc - build it with scripts\udp-send-src\run-d8.bat" }
$dexOnDevice = Invoke-Adb shell ls $DexDst 2>$null
if ($dexOnDevice -notmatch "udp-send.dex") {
    Write-Host "      Pushing UdpSend helper to the phone..."
    Invoke-Adb push $DexSrc $DexDst 2>$null | Out-Null
}

$Python = Find-Tool "python"
if (-not $Python) { throw "python not found - needed for the USB forwarder." }

$FwdPort  = $Port + 1
$FwdLog   = Join-Path $LogDir "forwarder.log"
$FwdProc  = Start-Process -FilePath $Python `
    -ArgumentList @((Join-Path $RootDir "scripts\udp-over-adb.py"),
        "--adb", $Adb, "--serial", $DeviceId,
        "--bind", "0.0.0.0", "--port", "$FwdPort", "--phone-port", "$Port",
        "--timeout", "$($Seconds + 30)") `
    -RedirectStandardOutput $FwdLog -RedirectStandardError (Join-Path $LogDir "forwarder.err.log") `
    -PassThru -NoNewWindow
Start-Sleep -Seconds 2
if ($FwdProc.HasExited) {
    throw "USB forwarder failed to start (see $FwdLog)"
}
Write-Host "      forwarder listening on udp 0.0.0.0:$FwdPort (pid $($FwdProc.Id))"

$BridgeDir = Join-Path $RootDir "qnx-mesh-bridge"
& $Docker image inspect qnx-mesh-bridge 2>$null | Out-Null
if ($LASTEXITCODE -ne 0) {
    Write-Host "      Building Docker image qnx-mesh-bridge (first run only)..."
    & $Docker build -f (Join-Path $BridgeDir "Dockerfile.pq") -t qnx-mesh-bridge $BridgeDir `
        *> (Join-Path $LogDir "docker-build.log")
    if ($LASTEXITCODE -ne 0) { throw "Docker build failed (see $LogDir\docker-build.log)" }
}

$PqFlag = if ($Pq) { "--pq" } else { "" }
$bridgeCmd = "set -e; make clean >/dev/null 2>&1 || true; make PQ=1 >/dev/null 2>&1; " +
    "openssl ecparam -genkey -name prime256v1 -noout -out /tmp/node_private.pem 2>/dev/null; " +
    "openssl ecparam -genkey -name prime256v1 -noout -out /tmp/cloud_private.pem 2>/dev/null; " +
    "openssl ec -in /tmp/cloud_private.pem -pubout -out /tmp/cloud_public.pem 2>/dev/null; " +
    "timeout ${Seconds}s ./qnx-mesh-bridge -k /tmp/node_private.pem -R /tmp/cloud_public.pem " +
    "-h host.docker.internal -p $FwdPort -i $Interval -n $Count $PqFlag -Q /tmp/pq_recipient.key 2>&1 || true"

# Bridge dir must be a path Docker-on-Windows accepts; use forward slashes.
$BridgeDirWin = $BridgeDir -replace "\\", "/"
& $Docker run --rm --name "qnx-mesh-demo-$Stamp" `
    --add-host=host.docker.internal:host-gateway `
    -v "${BridgeDirWin}:/work" -w /work `
    qnx-mesh-bridge bash -lc $bridgeCmd 2>&1 |
    Tee-Object -FilePath (Join-Path $LogDir "bridge.log")
Write-Host "      bridge finished (see $LogDir\bridge.log)"

# Stop the forwarder.
Stop-Process -Id $FwdProc.Id -Force -ErrorAction SilentlyContinue

# --- 7. Stop + finalize -----------------------------------------------------
Write-Host "[7/7] Tapping Stop Bridge and finishing recording..."
$StopCenter = Get-ButtonCenter "btnStop"
if ($StopCenter) {
    $parts = $StopCenter -split " "
    Invoke-Adb shell input tap $parts[0] $parts[1] 2>$null | Out-Null
    Start-Sleep -Seconds 1
}
Invoke-Adb shell am force-stop $Pkg 2>$null | Out-Null

if ($Recorder -eq "scrcpy" -and $RecProc) {
    # Closing scrcpy gracefully finalizes the MP4.
    $RecProc.CloseMainWindow() | Out-Null
    $RecProc.WaitForExit(15000) | Out-Null
    if (-not $RecProc.HasExited) { Stop-Process -Id $RecProc.Id -Force -ErrorAction SilentlyContinue }
} elseif ($Recorder -eq "adb" -and $RecProc) {
    $RecProc.WaitForExit() | Out-Null
    Write-Host "      Pulling $RemoteMp4..."
    Invoke-Adb pull $RemoteMp4 $OutMp4 2>$null | Out-Null
    Invoke-Adb shell rm -f $RemoteMp4 2>$null | Out-Null
}

Write-Host ""
if (Test-Path $OutMp4) {
    $size = "{0:N1} MB" -f ((Get-Item $OutMp4).Length / 1MB)
    Write-Host "Done. Recording saved to:"
    Write-Host "  $OutMp4 ($size)"
} else {
    throw "Recording file not found at $OutMp4. Check logs in $LogDir"
}
Write-Host "Logs: $LogDir"
Write-Host "Next: record voiceover (VIDEO_SCRIPT.md), then mux with ffmpeg (see script header)."
