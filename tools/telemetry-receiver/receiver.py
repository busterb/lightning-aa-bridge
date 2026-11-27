#!/usr/bin/env python3
"""Reference receiver for the aa-bridge telemetry upload (protocol v1). Standard library only.

  POST /v1/ingest   body: one JSON document produced by the bridge (kind: trip | charge | track | event)
                    headers: Authorization: Bearer <token>, Idempotency-Key: <the document's id>
                    200 {"status":"stored"}     the document was written
                    409 {"status":"duplicate"}  that id is already stored (the bridge then deletes its copy)
                    400 bad JSON / missing id, kind or v      401 wrong or missing token      413 too large      415 not JSON
  GET  /healthz     200 ok

Documents are stored as <data_dir>/<kind>/<id>.json, written atomically. The id is the idempotency key: the same document sent twice is stored once.
This script speaks plain HTTP on 127.0.0.1 by default: put it behind your web server's TLS (a reverse proxy at https://your.host/aa-bridge/ -> 127.0.0.1:8099).
The bridge refuses non-https URLs and never disables certificate checks.

  AA_RECEIVER_TOKEN=... ./receiver.py --data /srv/aa-bridge --port 8099
  (or --token-file /etc/aa-bridge-receiver.token)
"""
import argparse, hmac, json, os, re, sys, tempfile
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

MAX_BODY = 8 * 1024 * 1024
SAFE = re.compile(r"[^A-Za-z0-9._-]")
KINDS = {"trip", "charge", "track", "event"}


def make_handler(token: bytes, data_dir: str):
    class Handler(BaseHTTPRequestHandler):
        server_version = "aa-bridge-receiver/1"

        def log_message(self, fmt, *args):                       # never log headers (the token) or bodies (locations)
            sys.stderr.write("%s %s\n" % (self.log_date_time_string(), fmt % args))

        def _send(self, code, obj):
            body = (json.dumps(obj) + "\n").encode()
            self.send_response(code)
            self.send_header("Content-Type", "application/json")
            self.send_header("Content-Length", str(len(body)))
            self.end_headers()
            self.wfile.write(body)

        def do_GET(self):
            if self.path == "/healthz":
                self._send(200, {"status": "ok"})
            else:
                self._send(404, {"error": "not found"})

        def do_POST(self):
            if self.path.rstrip("/") != "/v1/ingest":
                return self._send(404, {"error": "not found"})
            auth = self.headers.get("Authorization", "")
            if not auth.startswith("Bearer ") or not hmac.compare_digest(auth[7:].encode(), token):
                return self._send(401, {"error": "bad token"})
            if "json" not in (self.headers.get("Content-Type") or ""):
                return self._send(415, {"error": "content-type must be application/json"})
            try:
                n = int(self.headers.get("Content-Length", "-1"))
            except ValueError:
                n = -1
            if n < 0:
                return self._send(400, {"error": "content-length required"})
            if n > MAX_BODY:
                return self._send(413, {"error": "too large"})
            raw = self.rfile.read(n)
            try:
                doc = json.loads(raw)
            except ValueError:
                return self._send(400, {"error": "invalid json"})
            if not isinstance(doc, dict) or not all(k in doc for k in ("id", "kind", "v")) or doc["kind"] not in KINDS or not isinstance(doc["id"], str) or not doc["id"]:
                return self._send(400, {"error": "need id, kind (trip|charge|track|event) and v"})
            key = self.headers.get("Idempotency-Key")
            if key is not None and key != doc["id"]:
                return self._send(400, {"error": "Idempotency-Key does not match the document id"})
            kind_dir = os.path.join(data_dir, doc["kind"])
            os.makedirs(kind_dir, exist_ok=True)
            final = os.path.join(kind_dir, SAFE.sub("_", doc["id"]) + ".json")
            if os.path.exists(final):
                return self._send(409, {"status": "duplicate"})
            fd, tmp = tempfile.mkstemp(dir=kind_dir, suffix=".tmp")
            with os.fdopen(fd, "wb") as f:
                f.write(raw)
                f.flush()
                os.fsync(f.fileno())
            try:
                os.link(tmp, final)                              # atomic and refuses to overwrite: two simultaneous posts of one id store it once
            except FileExistsError:
                os.unlink(tmp)
                return self._send(409, {"status": "duplicate"})
            os.unlink(tmp)
            self._send(200, {"status": "stored"})

    return Handler


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--data", default="./telemetry-data")
    ap.add_argument("--host", default="127.0.0.1")
    ap.add_argument("--port", type=int, default=8099)
    ap.add_argument("--token-file")
    a = ap.parse_args()
    tok = open(a.token_file).read().strip() if a.token_file else os.environ.get("AA_RECEIVER_TOKEN", "")
    if len(tok) < 16:
        sys.exit("set AA_RECEIVER_TOKEN (or --token-file) to a random secret of at least 16 characters, e.g. `openssl rand -hex 24`")
    os.makedirs(a.data, exist_ok=True)
    srv = ThreadingHTTPServer((a.host, a.port), make_handler(tok.encode(), a.data))
    print("receiving on http://%s:%d/v1/ingest, storing in %s" % (a.host, a.port, a.data), file=sys.stderr)
    srv.serve_forever()


if __name__ == "__main__":
    main()
