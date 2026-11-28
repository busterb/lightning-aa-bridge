#!/usr/bin/env python3
"""scripts/aa-bridge-upload.py against loopback servers (a scripted stub for HTTP answers, the real tools/telemetry-receiver for a round trip) and a stub nmcli.
usage: python3 tests/upload_test.py   (prints "UPLOAD ALL PASSED")"""
import json, os, shutil, stat, subprocess, sys, tempfile, threading, unittest
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, "tools", "telemetry-receiver"))
import receiver
UP = os.path.join(ROOT, "scripts", "aa-bridge-upload.py")
TOKEN = "SUPERSECRETTOKEN123"


class Stub(BaseHTTPRequestHandler):
    answers, seen = [], []                                    # class-level: one stub server per test

    def do_POST(self):
        self.rfile.read(int(self.headers.get("Content-Length", 0)))
        self.seen.append((self.path, self.headers.get("Authorization"), self.headers.get("Idempotency-Key")))
        code = self.answers.pop(0) if self.answers else 200
        self.send_response(code)
        if code in (301, 302, 307):
            self.send_header("Location", "http://127.0.0.1:1/elsewhere")
        self.send_header("Content-Length", "0")
        self.end_headers()

    def log_message(self, *a):
        pass


def serve(handler):
    srv = ThreadingHTTPServer(("127.0.0.1", 0), handler)
    threading.Thread(target=srv.serve_forever, daemon=True).start()
    return srv


class Upload(unittest.TestCase):
    def setUp(self):
        self.d = tempfile.mkdtemp()
        self.spool = os.path.join(self.d, "spool")
        os.makedirs(self.spool)
        self.nm_line, self.nm_ssid = "wlan1:connected:home", "uno"
        nmcli = os.path.join(self.d, "nmcli")
        with open(nmcli, "w") as f:
            f.write('#!/bin/sh\ncase "$*" in\n *"DEVICE,STATE,CONNECTION"*) cat "%s/nm.line";;\n *802-11-wireless.ssid*) cat "%s/nm.ssid";;\nesac\n' % (self.d, self.d))
        os.chmod(nmcli, 0o755)
        self.net("wlan1:connected:home", "uno")
        Stub.answers, Stub.seen = [], []
        self.stub = serve(Stub)
        self.url = "http://127.0.0.1:%d" % self.stub.server_port
        self.conf()

    def tearDown(self):
        self.stub.shutdown()
        shutil.rmtree(self.d)

    def net(self, line, ssid):
        open(os.path.join(self.d, "nm.line"), "w").write(line + "\n")
        open(os.path.join(self.d, "nm.ssid"), "w").write(ssid + "\n")

    def conf(self, url=None, extra="", ssids="uno, Guest Net", token=TOKEN):
        open(os.path.join(self.d, "telemetry.conf"), "w").write("url=%s\ntoken=%s\nssids=%s\n%s\n" % (url or self.url, token, ssids, extra))

    def mk(self, *names):
        for i, n in enumerate(names):
            p = os.path.join(self.spool, n + ".json")
            open(p, "w").write(json.dumps({"v": 1, "id": n, "kind": "trip"}) + "\n")
            os.utime(p, (1000 + i, 1000 + i))                 # distinct mtimes: a deterministic oldest-first order

    def run_up(self, **env):
        e = dict(os.environ, AA_TELEMETRY_CONF=os.path.join(self.d, "telemetry.conf"), AA_SPOOL_DIR=self.d, AA_STATUS_FILE=os.path.join(self.d, "status.json"),
                 AA_LOG=os.path.join(self.d, "up.log"), AA_NMCLI=os.path.join(self.d, "nmcli"), AA_MAIN_CONF=os.path.join(self.d, "none.conf"), **env)
        subprocess.run([sys.executable, UP], env=e, check=True, timeout=60)
        return open(e["AA_LOG"]).read() if os.path.exists(e["AA_LOG"]) else ""

    def left(self):
        return sorted(n[:-5] for n in os.listdir(self.spool) if n.endswith(".json"))

    def bad(self):
        p = os.path.join(self.spool, "bad")
        return sorted(os.listdir(p)) if os.path.isdir(p) else []

    # ---- nothing happens unless everything is in place
    def test_gates(self):
        self.mk("a")
        os.remove(os.path.join(self.d, "telemetry.conf"))
        self.run_up()
        self.conf(token="")
        self.run_up()
        self.conf(extra="pause=1")
        self.run_up()
        self.conf(ssids="")
        self.assertIn("ssids= is empty", self.run_up())
        self.conf(url="http://example.invalid/aa")
        self.assertIn("non-https", self.run_up())
        self.conf()
        self.net("wlan1:disconnected:", "")
        self.run_up()
        self.net("wlan1:connected:cafe", "CoffeeShop")
        self.assertIn("not in the allowlist", self.run_up())
        self.net("wlan1:connected:home", "uno")
        open(os.path.join(self.d, "status.json"), "w").write('{"mode":"aa","phone":true}')
        self.run_up()
        self.assertEqual(Stub.seen, [])                        # not one request in any of those cases
        self.assertEqual(self.left(), ["a"])
        self.conf(extra="upload_during_session=1")
        self.run_up()
        self.assertEqual(len(Stub.seen), 1)

    # ---- happy path: order, headers, deletion, no token in the log, no redirect following
    def test_send_and_delete(self):
        self.mk("t2", "t1", "c1")
        log = self.run_up()
        self.assertEqual(self.left(), [])
        self.assertEqual([s[2] for s in Stub.seen], ["t2", "t1", "c1"])          # oldest mtime first
        self.assertTrue(all(s[0] == "/v1/ingest" and s[1] == "Bearer " + TOKEN for s in Stub.seen))
        self.assertNotIn("SUPERSECRET", log)
        self.assertIn("sent 3", log)

    def test_answers(self):
        self.mk("a", "b", "c", "d")
        Stub.answers = [409, 400, 422, 200]
        self.run_up()
        self.assertEqual(self.left(), [])                       # 409 deleted, 200 deleted
        self.assertEqual(self.bad(), ["b.json", "c.json"])      # 400 and 422: this document is bad

    def test_wrong_url_or_token_strands_nothing(self):          # the old script moved everything to bad/ on a 404
        for code in (401, 403, 404, 405, 413, 415, 429, 500, 503, 302):
            Stub.answers, Stub.seen = [code], []
            self.mk("a", "b")
            log = self.run_up()
            self.assertEqual(self.left(), ["a", "b"], code)
            self.assertEqual(self.bad(), [], code)
            self.assertEqual(len(Stub.seen), 1, code)           # the run stops at the first failure (and a redirect is not followed)
            self.assertIn("stopped: HTTP %d" % code, log)
            for n in self.left():
                os.remove(os.path.join(self.spool, n + ".json"))

    def test_no_answer_and_tls(self):
        self.mk("a")
        self.conf(url="https://127.0.0.1:%d" % self.stub.server_port)           # TLS to a plain-HTTP port: the handshake fails, verification is never skipped
        log = self.run_up()
        self.assertEqual(self.left(), ["a"])
        self.assertEqual(Stub.seen, [])
        self.assertNotIn("SUPERSECRET", log)
        self.conf(url="http://127.0.0.1:1")                                       # nothing listening
        self.assertIn("stopped: no answer", self.run_up())
        self.assertEqual(self.left(), ["a"])

    # ---- the real reference receiver, over loopback
    def test_round_trip(self):
        data = os.path.join(self.d, "received")
        srv = serve(receiver.make_handler(b"averysecrettoken0123456789", data))
        try:
            url = "http://127.0.0.1:%d" % srv.server_port
            self.conf(url=url, token="averysecrettoken0123456789")
            self.mk("b1-1", "b1-c1")
            open(os.path.join(self.spool, "garbage.json"), "w").write("not json at all\n")
            self.run_up()
            self.assertTrue(os.path.exists(os.path.join(data, "trip", "b1-1.json")))
            self.assertEqual(self.left(), [])
            self.assertEqual(self.bad(), ["garbage.json"])
            self.mk("b1-1")                                       # same id again: 409, deleted, stored once
            open(os.path.join(self.spool, "b1-1.json"), "w").write('{"v":1,"id":"b1-1","kind":"trip","data":{"x":99}}')
            self.run_up()
            self.assertEqual(self.left(), [])
            self.assertNotIn("99", open(os.path.join(data, "trip", "b1-1.json")).read())
            self.conf(url=url, token="wrongtokenwrongtoken")
            self.mk("b2-1")
            log = self.run_up()
            self.assertEqual(self.left(), ["b2-1"])
            self.assertFalse(os.path.exists(os.path.join(data, "trip", "b2-1.json")))
            self.assertNotIn("wrongtoken", log)
        finally:
            srv.shutdown()


if __name__ == "__main__":
    r = unittest.main(exit=False, verbosity=0).result
    print("UPLOAD ALL PASSED" if r.wasSuccessful() else "UPLOAD FAILED")
    sys.exit(0 if r.wasSuccessful() else 1)
