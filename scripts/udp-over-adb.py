#!/usr/bin/env python3
"""UDP-over-USB forwarder: PC UDP listener -> adb shell -> phone loopback UDP.

Why this exists: `adb reverse`/`adb forward` tunnel TCP only. The QNX bridge
sends UDP frames, and the companion phone may have no usable Wi-Fi IP (e.g.
K11 offline demo). This forwarder listens for UDP on the PC, base64-encodes
each datagram, streams it into a persistent `adb shell` session running the
on-device helper `UdpSend` (dalvikvm + classes.dex, see udp-send-src/), which
sends it to 127.0.0.1:<phone-port> on the device.

Flow:
  qnx-mesh-bridge (Docker, host network or published port)
    --UDP--> 127.0.0.1:<listen-port>  (this script, on the PC)
    --stdin--> adb shell "dalvikvm -cp /data/local/tmp/udp-send.dex UdpSend ..."
    --UDP--> companion app on the phone

Usage:
  python udp-over-adb.py --adb <path-to-adb> --serial <serial> [--port 9876]
                         [--phone-port 9876] [--count N] [--timeout SEC]
  python udp-over-adb.py --dry-run   # print the adb command, send nothing

Frames stay byte-identical: base64 over adb stdin is lossless for binary data.

Exit codes: 0 = clean (--count reached or Ctrl-C), 1 = error.
Stdlib only. Requires: adb + authorized device, UdpSend dex pushed to device
(/data/local/tmp/udp-send.dex — see scripts/udp-send-src/).
"""
import argparse
import base64
import os
import signal
import subprocess
import sys
import time

# If the adb pipe dies mid-run we restart it once per failure; the bridge
# sends repeatedly (every few seconds), so a dropped frame is harmless.
RETRY_BACKOFF_S = 1.0


def build_phone_cmd(phone_port: int, host: str = "127.0.0.1",
                    dex: str = "/data/local/tmp/udp-send.dex") -> str:
    """Command run inside `adb shell`: UdpSend reads base64 lines on stdin,
    decodes each to binary and forwards it as one UDP datagram.

    Uses dalvikvm (app_process aborts with SIGABRT on some API 25 builds,
    e.g. Horizonpay K11: register_android_util_SeempLog failure).
    """
    return f"dalvikvm -cp {dex} UdpSend {host} {phone_port}"


def log(msg: str) -> None:
    print(f"[udp-over-adb] {msg}", flush=True)


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--adb", default=os.environ.get("ADB", "adb"),
                    help="path to adb (default: $ADB or 'adb' on PATH)")
    ap.add_argument("--serial", default="",
                    help="device serial (required if multiple devices)")
    ap.add_argument("--port", type=int, default=9876,
                    help="UDP port to listen on on the PC (default: 9876)")
    ap.add_argument("--phone-port", type=int, default=9876,
                    help="UDP port on the phone (default: 9876)")
    ap.add_argument("--count", type=int, default=0,
                    help="stop after N datagrams (0 = run until timeout/Ctrl-C)")
    ap.add_argument("--timeout", type=float, default=0.0,
                    help="stop after N seconds (0 = no timeout)")
    ap.add_argument("--bind", default="127.0.0.1",
                    help="PC bind address (default: 127.0.0.1)")
    ap.add_argument("--host", default="127.0.0.1",
                    help="destination host on the phone (default: loopback)")
    ap.add_argument("--dex", default="/data/local/tmp/udp-send.dex",
                    help="UdpSend dex path on device (default: /data/local/tmp/udp-send.dex)")
    ap.add_argument("--dry-run", action="store_true",
                    help="print the adb command and exit without sending")
    args = ap.parse_args()

    adb_cmd = [args.adb]
    if args.serial:
        adb_cmd += ["-s", args.serial]
    adb_cmd += ["shell", build_phone_cmd(args.phone_port, args.host, args.dex)]

    if args.dry_run:
        log(f"would run: {' '.join(adb_cmd)}")
        log(f"listening on udp {args.bind}:{args.port} -> phone 127.0.0.1:{args.phone_port}")
        return 0

    import socket

    # --- start adb shell pipe (persistent) --------------------------------
    log(f"starting: {' '.join(adb_cmd)}")
    try:
        proc = subprocess.Popen(
            adb_cmd,
            stdin=subprocess.PIPE,
            stdout=subprocess.DEVNULL,
            stderr=subprocess.STDOUT,
            text=True,
            bufsize=1,
        )
    except FileNotFoundError:
        log(f"ERROR: adb not found at {args.adb!r} — pass --adb <path>")
        return 1

    stop = {"flag": False}

    def _handler(signum, frame):  # noqa: ARG001
        stop["flag"] = True

    signal.signal(signal.SIGINT, _handler)
    signal.signal(signal.SIGTERM, _handler)

    sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    sock.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    try:
        sock.bind((args.bind, args.port))
    except OSError as e:
        log(f"ERROR: cannot bind {args.bind}:{args.port} ({e})")
        proc.kill()
        return 1
    sock.settimeout(0.5)
    log(f"listening on udp {args.bind}:{args.port} -> phone 127.0.0.1:{args.phone_port}")
    log("waiting for bridge frames (Ctrl-C to stop)...")

    forwarded = 0
    started = time.monotonic()
    try:
        while not stop["flag"]:
            if args.timeout and (time.monotonic() - started) > args.timeout:
                log(f"timeout reached ({args.timeout}s), stopping")
                break
            try:
                data, addr = sock.recvfrom(65535)
            except socket.timeout:
                continue
            except OSError as e:
                log(f"recv error: {e}")
                break

            if proc.poll() is not None:
                log("adb shell pipe died — restarting")
                time.sleep(RETRY_BACKOFF_S)
                try:
                    proc = subprocess.Popen(
                        adb_cmd, stdin=subprocess.PIPE,
                        stdout=subprocess.DEVNULL, stderr=subprocess.STDOUT,
                        text=True, bufsize=1,
                    )
                except OSError as e:
                    log(f"ERROR: cannot restart adb pipe: {e}")
                    break

            b64 = base64.b64encode(data).decode("ascii")
            try:
                proc.stdin.write(b64 + "\n")
                proc.stdin.flush()
            except (BrokenPipeError, OSError) as e:
                log(f"pipe write failed ({e}); frame dropped, will retry on next")
                continue

            forwarded += 1
            log(f"#{forwarded} {len(data)} bytes from {addr[0]}:{addr[1]} -> phone:{args.phone_port}")
            if args.count and forwarded >= args.count:
                log(f"reached --count {args.count}, stopping")
                break
    finally:
        sock.close()
        try:
            if proc.stdin:
                proc.stdin.close()
        except OSError:
            pass
        try:
            proc.wait(timeout=3)
        except subprocess.TimeoutExpired:
            proc.kill()
        log(f"done: forwarded {forwarded} datagram(s)")

    return 0


if __name__ == "__main__":
    raise SystemExit(main())
