#!/usr/bin/env python3
"""Webhook receiver for the QNX mesh demo — the organisation's backend.

Stands in for the destination organisation's server. The Bridgewise Mesh
Cloud opens the sealed envelope, POSTs the telemetry here, and seals this
receiver's answer back to the originating phone.

Shows what arrived (heart rate, frame id, hop count) on a page so the demo
video can show the round trip: bridge -> BLE -> gateway phone -> cloud ->
this receiver -> reply sealed back down the same path.

Run:
    python webhook_receiver.py --port 8080 --secret <webhook secret>

Cloud configuration (the organisation row):
    integration_mode = webhook
    webhook_url      = http://<host>:8080/
    webhook_secret   = <the same secret>

Signature check (Cloud -> organisation):
    Mesh-Signature: t=<unix seconds>,v1=<hex HMAC-SHA256(secret, "<t>.<raw body>")>
"""
import argparse
import base64
import hashlib
import hmac
import json
import time
from http.server import BaseHTTPRequestHandler, HTTPServer

STATE = {
    "messages": [],      # newest first
    "count": 0,
    "last_hr": None,
    "last_reply": None,
}


def verify(secret: str, header: str, body: bytes, tolerance: int = 300) -> bool:
    """Mirror of the Cloud's MeshSignature::verify()."""
    if not header:
        return False
    parts = dict(p.split("=", 1) for p in header.split(",") if "=" in p)
    t = parts.get("t")
    v1 = parts.get("v1")
    if not t or not v1:
        return False
    if abs(int(time.time()) - int(t)) > tolerance:
        return False
    expected = hmac.new(secret.encode(), f"{t}.".encode() + body, hashlib.sha256).hexdigest()
    return hmac.compare_digest(expected, v1)


def page() -> str:
    msgs = STATE["messages"]
    rows = []
    for m in msgs[:8]:
        hr = m.get("heart_rate", "?")
        rows.append(
            f"<tr><td>{m['seq']}</td><td class='hr'>{hr} bpm</td>"
            f"<td>{m['packet']}</td><td>{m['hops']}</td><td>{m['at']}</td></tr>"
        )
    body = "\n".join(rows) or "<tr><td colspan='5' class='empty'>waiting for telemetry…</td></tr>"
    hr = STATE["last_hr"] if STATE["last_hr"] is not None else "—"
    return f"""<!doctype html>
<html><head><meta charset="utf-8">
<meta http-equiv="refresh" content="2">
<style>
 body {{ font-family: ui-monospace, Menlo, Consolas, monospace; background:#0d1117;
        color:#e6edf3; margin:0; padding:24px; }}
 h1 {{ font-size:16px; color:#7ee787; margin:0 0 4px; letter-spacing:.08em; }}
 .sub {{ font-size:12px; color:#8b949e; margin-bottom:18px; }}
 .cards {{ display:flex; gap:14px; margin-bottom:18px; }}
 .card {{ background:#161b22; border:1px solid #30363d; border-radius:8px; padding:14px 20px; }}
 .card .k {{ font-size:11px; color:#8b949e; text-transform:uppercase; letter-spacing:.08em; }}
 .card .v {{ font-size:30px; font-weight:700; color:#7ee787; margin-top:4px; }}
 table {{ width:100%; border-collapse:collapse; font-size:13px; }}
 th {{ text-align:left; color:#8b949e; font-weight:500; font-size:11px; text-transform:uppercase;
      border-bottom:1px solid #30363d; padding:6px 8px; }}
 td {{ padding:6px 8px; border-bottom:1px solid #21262d; }}
 .hr {{ color:#ffa657; font-weight:700; }}
 .empty {{ color:#8b949e; text-align:center; padding:22px; }}
 .reply {{ margin-top:16px; font-size:12px; color:#8b949e; }}
</style></head><body>
<h1>BRIDGEWISE MESH — ORGANISATION BACKEND</h1>
<div class="sub">webhook mode · destination org QNX Hackathon · reply sealed back to the device</div>
<div class="cards">
  <div class="card"><div class="k">messages</div><div class="v">{STATE['count']}</div></div>
  <div class="card"><div class="k">last heart rate</div><div class="v">{hr}</div></div>
</div>
<table><thead><tr><th>#</th><th>telemetry</th><th>packet id</th><th>hops</th><th>received</th></tr></thead>
<tbody>{body}</tbody></table>
<div class="reply">last reply sent: {STATE['last_reply'] or '—'}</div>
</body></html>"""


class Handler(BaseHTTPRequestHandler):
    secret = ""

    def log_message(self, *args):
        pass

    def _send(self, code, body, ctype="application/json"):
        data = body.encode() if isinstance(body, str) else body
        self.send_response(code)
        self.send_header("Content-Type", ctype)
        self.send_header("Content-Length", str(len(data)))
        self.end_headers()
        self.wfile.write(data)

    def do_GET(self):
        self._send(200, page(), "text/html; charset=utf-8")

    def do_POST(self):
        length = int(self.headers.get("Content-Length", 0))
        raw = self.rfile.read(length)
        signature = self.headers.get("Mesh-Signature")
        print(f"[webhook] POST {len(raw)} bytes sig={'yes' if signature else 'no'}", flush=True)

        if not verify(self.secret, signature, raw):
            print("[webhook] signature rejected", flush=True)
            self._send(401, json.dumps({"error": "bad signature"}))
            return

        try:
            event = json.loads(raw)
        except ValueError:
            self._send(400, json.dumps({"error": "bad json"}))
            return

        if event.get("type") != "mesh.message":
            self._send(204, "")
            return

        # The body is the base64 app_data the bridge produced.
        payload = {}
        try:
            payload = json.loads(base64.b64decode(event.get("body") or ""))
        except Exception:
            pass

        heart_rate = None
        inner = payload.get("body")
        if inner:
            try:
                heart_rate = json.loads(base64.b64decode(inner)).get("value")
            except Exception:
                pass

        STATE["count"] += 1
        STATE["last_hr"] = heart_rate
        STATE["messages"].insert(0, {
            "seq": STATE["count"],
            "heart_rate": heart_rate,
            "packet": (event.get("id") or "")[:8],
            "hops": event.get("hop_count"),
            "at": time.strftime("%H:%M:%S"),
        })

        # The Cloud seals this answer back to the phone that sent the frame.
        # The Cloud reads the reply from a "body" field (base64) — a flat JSON
        # answer is delivered but carries nothing back.
        reply_payload = json.dumps({
            "status": "ok",
            "received_ik": event.get("ik"),
            "received_body_bytes": len(base64.b64decode(event.get("body") or "")),
            "demo_org": "QNX Hackathon",
            "message": "Telemetry received through the mesh.",
            "server_time_ms": int(time.time() * 1000),
        }, separators=(",", ":"))

        reply = {
            "body": base64.b64encode(reply_payload.encode()).decode("ascii"),
            "ct": "application/json",
        }
        STATE["last_reply"] = f"delivered · {event.get('ik')}"
        self._send(200, json.dumps(reply))


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--port", type=int, default=8080)
    ap.add_argument("--host", default="0.0.0.0")
    ap.add_argument("--secret", required=True, help="the organisation's webhook secret")
    args = ap.parse_args()

    Handler.secret = args.secret
    server = HTTPServer((args.host, args.port), Handler)
    print(f"webhook receiver on http://{args.host}:{args.port}/ (secret set)", flush=True)
    server.serve_forever()


if __name__ == "__main__":
    main()
