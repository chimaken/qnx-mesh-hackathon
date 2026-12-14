#!/usr/bin/env bash
# build-dex.sh — compile UdpSend.java into classes.dex for the on-device helper.
#
# Produces scripts/udp-send-src/classes.dex, which record-demo.* pushes to
# /data/local/tmp/udp-send.dex on the phone.
#
# Needs: a JDK (javac) and Android SDK build-tools (d8).
#   Git Bash / Linux:  bash scripts/udp-send-src/build-dex.sh
#   Windows (PS):      powershell -File scripts/udp-send-src/build-dex.ps1
#
# Portable on purpose: no absolute paths, so it works on any machine.

set -euo pipefail

HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
cd "$HERE"

find_tool() {
  local name="$1"; shift
  if command -v "$name" >/dev/null 2>&1; then command -v "$name"; return 0; fi
  local c
  for c in "$@"; do
    [ -n "$c" ] && [ -x "$c" ] && { echo "$c"; return 0; }
  done
  return 1
}

JDK_CANDIDATES=(
  "${JAVA_HOME:-}/bin/javac"
  "/c/Program Files/Microsoft/jdk-17.0.21.103-hotspot/bin/javac.exe"
  "$HOME/AppData/Local/Programs/Java"/jdk-*/bin/javac.exe
  "/usr/lib/jvm/java-17-openjdk-amd64/bin/javac"
)
JAVAC="$(find_tool javac "${JDK_CANDIDATES[@]}" || true)"
[ -n "$JAVAC" ] || { echo "ERROR: javac not found (install a JDK 17)." >&2; exit 1; }

# d8 ships with Android SDK build-tools; try the newest versions first.
# ANDROID_HOME on Windows is a native path (C:\...), which does not glob in
# Git Bash — convert it to a POSIX path first.
SDK_ROOTS=()
[ -n "${ANDROID_HOME:-}" ] && SDK_ROOTS+=("$(cygpath -u "$ANDROID_HOME" 2>/dev/null || echo "$ANDROID_HOME")")
[ -n "${ANDROID_SDK_ROOT:-}" ] && SDK_ROOTS+=("$(cygpath -u "$ANDROID_SDK_ROOT" 2>/dev/null || echo "$ANDROID_SDK_ROOT")")
SDK_ROOTS+=("$HOME/AppData/Local/Android/Sdk" "/c/Users/NEW USER/AppData/Local/Android/Sdk" "/opt/android-sdk")

D8_CANDIDATES=()
for root in "${SDK_ROOTS[@]}"; do
  [ -d "$root/build-tools" ] || continue
  for d in "$root"/build-tools/*/d8 "$root"/build-tools/*/d8.bat; do
    [ -f "$d" ] && D8_CANDIDATES+=("$d")
  done
done
[ "${#D8_CANDIDATES[@]}" -gt 0 ] || { echo "ERROR: d8 not found (install Android SDK build-tools)." >&2; exit 1; }

# d8.bat runs on a JDK it finds via JAVA_HOME; some versions need 17+.
# The batch file gets a native Windows path (cygpath -w) — a POSIX path
# there is silently ignored and d8 falls back to a wrong JDK.
JDK_HOME="$(dirname "$(dirname "$JAVAC")")"
JDK_HOME_WIN="$(cygpath -w "$JDK_HOME" 2>/dev/null || echo "$JDK_HOME")"

echo "javac: $JAVAC"

rm -f UdpSend.class classes.dex

"$JAVAC" -source 8 -target 8 UdpSend.java 2>&1 | grep -v "bootstrap class path" || true
[ -f UdpSend.class ] || { echo "ERROR: javac produced no UdpSend.class" >&2; exit 1; }

# Run each d8 candidate until one produces classes.dex. d8.bat is a Windows
# batch file and paths contain spaces, so drive it through a temp .bat file
# rather than `cmd /c "..."` (whose quoting breaks on spaces).
built=0
for D8 in "${D8_CANDIDATES[@]}"; do
  rm -f classes.dex
  case "$D8" in
    *.bat)
      BAT="$(mktemp -d)/d8run.bat"
      {
        echo "@echo off"
        echo "set \"JAVA_HOME=$JDK_HOME_WIN\""
        echo "cd /d \"$(cygpath -w "$HERE")\""
        echo "\"$(cygpath -w "$D8")\" --output . UdpSend.class"
      } > "$BAT"
      cmd //c "$(cygpath -w "$BAT")" >/dev/null 2>&1 || true
      ;;
    *)
      "$D8" --output . UdpSend.class >/dev/null 2>&1 || true
      ;;
  esac
  if [ -f classes.dex ]; then
    echo "d8   : $D8"
    built=1
    break
  fi
done

[ "$built" = "1" ] || { echo "ERROR: d8 produced no classes.dex" >&2; exit 1; }
echo "built: $HERE/classes.dex ($(wc -c < classes.dex) bytes)"
