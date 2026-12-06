#!/usr/bin/env python3
"""scripts/aa-bridge-upload.py against loopback servers (a scripted stub for HTTP answers, the real tools/telemetry-receiver for a round trip), a stub nmcli and a
trips.db. AA_FIXTURE_DB=<dir written by `tripstore-test <dir>`> also runs it against the database the C++ code really writes (catches schema drift).
usage: python3 tests/upload_test.py   (prints "UPLOAD ALL PASSED")"""
import json, os, shutil, sqlite3, subprocess, sys, tempfile, threading, unittest
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, "tools", "telemetry-receiver"))
import receiver
UP = os.path.join(ROOT, "scripts", "aa-bridge-upload.py")
TOKEN = "SUPERSECRETTOKEN123"


NUM = ["coverage", "soc_start", "soc_end", "kwh_remaining_start", "kwh_remaining_end", "odo_start_km", "odo_end_km", "t_ext_start_c", "t_ext_end_c", "distance_km", "kwh_out",
       "kwh_regen", "max_kph", "t_pack_max_c", "kwh_pack", "kwh_by_counter", "peak_kw", "avg_kw", "charge_s", "precond_s", "soc_target", "evse_v_avg", "evse_a_max",
       "t_pack_start_c", "t_pack_end_c"]
SCHEMA = ("CREATE TABLE records(seq INTEGER PRIMARY KEY AUTOINCREMENT, id TEXT UNIQUE NOT NULL, kind TEXT NOT NULL, boot_id TEXT, start_mono_ms INTEGER, end_mono_ms INTEGER,"
          "wall_start INTEGER, wall_end INTEGER, wall_est INTEGER, flags INTEGER, end_reason TEXT, track_points INTEGER, " + ", ".join(n + " REAL" for n in NUM) + ", up INTEGER);"
          "CREATE TABLE points(seq INTEGER PRIMARY KEY AUTOINCREMENT, boot_id TEXT, mono_ms INTEGER, wall_s INTEGER, lat REAL, lon REAL, alt_m REAL, kph REAL, bearing REAL, soc REAL, kwh REAL);"
          "CREATE TABLE track(seq INTEGER NOT NULL, i INTEGER NOT NULL, t_s INTEGER, lat REAL, lon REAL, alt_m REAL, kph REAL, heading REAL, PRIMARY KEY(seq, i)) WITHOUT ROWID;")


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


class Base(unittest.TestCase):
    def setUp(self):
        self.d = tempfile.mkdtemp()
        self.db = os.path.join(self.d, "trips.db")
        sqlite3.connect(self.db).executescript(SCHEMA)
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

    def mk(self, *names, points=0, up=0, wall_end=None):
        c = sqlite3.connect(self.db)
        for n in names:
            kind = "charge" if n.startswith("c") else "trip"
            c.execute("INSERT INTO records(id,kind,boot_id,start_mono_ms,end_mono_ms,wall_start,wall_end,flags,end_reason,track_points,distance_km,soc_start,kwh_pack,up) VALUES(?,?,?,?,?,?,?,?,?,?,?,?,?,?)",
                      (n, kind, "boot1", 5000, 605000, None, wall_end, 2, "parked", points, 12.5, None, 31.2, up))
            seq = c.execute("SELECT seq FROM records WHERE id=?", (n,)).fetchone()[0]
            for i in range(points):
                c.execute("INSERT INTO track VALUES(?,?,?,?,?,?,?,?)", (seq, i, i * 2, 37.0 + i * 1e-5, -122.0, 12.34, 50.55, 90))
        c.commit()
        c.close()

    def run_up(self, **env):
        e = dict(os.environ, AA_TELEMETRY_CONF=os.path.join(self.d, "telemetry.conf"), AA_DB=self.db, AA_STATUS_FILE=os.path.join(self.d, "status.json"),
                 AA_LOG=os.path.join(self.d, "up.log"), AA_NMCLI=os.path.join(self.d, "nmcli"), AA_MAIN_CONF=os.path.join(self.d, "none.conf"), **env)
        subprocess.run([sys.executable, UP], env=e, check=True, timeout=60)
        return open(e["AA_LOG"]).read() if os.path.exists(e["AA_LOG"]) else ""

    def state(self):
        """{id: up} and the number of track rows left."""
        c = sqlite3.connect(self.db)
        r = dict(c.execute("SELECT id, up FROM records").fetchall())
        n = c.execute("SELECT count(*) FROM track").fetchone()[0]
        c.close()
        return r, n

    def pending(self):
        return sorted(k for k, v in self.state()[0].items() if v == 0)


class Upload(Base):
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
        self.assertEqual(self.pending(), ["a"])
        self.conf(extra="upload_during_session=1")
        self.run_up()
        self.assertEqual(len(Stub.seen), 1)

    # ---- happy path: order, headers, status, the track goes with the trip, no token in the log
    def test_send_and_mark(self):
        self.mk("t2", points=3)
        self.mk("t1", "c1")
        log = self.run_up()
        states, tracks = self.state()
        self.assertEqual(states, {"t2": 1, "t1": 1, "c1": 1})
        self.assertEqual(tracks, 3)                              # the GPS points stay once the server has them: the truck screen's trip map needs them
        self.assertEqual([s[2] for s in Stub.seen], ["t2", "t1", "c1"])          # oldest first
        self.assertTrue(all(s[0] == "/v1/ingest" and s[1] == "Bearer " + TOKEN for s in Stub.seen))
        self.assertNotIn("SUPERSECRET", log)
        self.assertIn("sent 3", log)
        self.run_up()
        self.assertEqual(len(Stub.seen), 3)                      # nothing queued: no request

    def test_the_newest_record_is_held_until_it_cannot_merge_any_more(self):
        now = 1800000000
        self.mk("t1", wall_end=now - 3600)                      # ended an hour ago, nothing newer: the next drive may still continue it
        self.run_up(AA_NOW=str(now)); self.assertEqual(self.pending(), ["t1"]); self.assertEqual(Stub.seen, [])
        self.mk("t2", wall_end=now - 600)                       # a newer record exists: t1 is final, t2 is the one held
        self.run_up(AA_NOW=str(now)); self.assertEqual(self.pending(), ["t2"]); self.assertEqual([s[2] for s in Stub.seen], ["t1"])
        self.run_up(AA_NOW=str(now + 4 * 3600)); self.assertEqual(self.pending(), [])           # more than 4 h after its end: sent
        self.assertEqual([s[2] for s in Stub.seen], ["t1", "t2"])
        self.mk("t3", wall_end=now + 4 * 3600 + 10); self.conf(extra="hold_s=60")              # hold_s shortens or (0) removes the hold
        self.run_up(AA_NOW=str(now + 4 * 3600 + 20)); self.assertEqual(self.pending(), ["t3"])
        self.run_up(AA_NOW=str(now + 4 * 3600 + 80)); self.assertEqual(self.pending(), [])

    def test_answers(self):
        self.mk("a", "b", "c", "d", points=2)
        Stub.answers = [409, 400, 422, 200]
        self.run_up()
        self.assertEqual(self.state(), ({"a": 1, "b": 2, "c": 2, "d": 1}, 8))     # 409 and 200: sent; 400 and 422: this document is bad, never retried (every track stays)

    def test_wrong_url_or_token_strands_nothing(self):          # the old script moved everything away on a 404
        for code in (401, 403, 404, 405, 413, 415, 429, 500, 503, 302):
            Stub.answers, Stub.seen = [code], []
            self.mk("a", "b", points=2)
            log = self.run_up()
            self.assertEqual(self.pending(), ["a", "b"], code)
            self.assertEqual(self.state()[1], 4, code)           # the tracks stay too
            self.assertEqual(len(Stub.seen), 1, code)            # the run stops at the first failure (and a redirect is not followed)
            self.assertIn("stopped: HTTP %d" % code, log)
            c = sqlite3.connect(self.db)
            c.executescript("DELETE FROM records; DELETE FROM track;")
            c.close()

    def test_no_answer_and_tls(self):
        self.mk("a")
        self.conf(url="https://127.0.0.1:%d" % self.stub.server_port)           # TLS to a plain-HTTP port: the handshake fails, verification is never skipped
        log = self.run_up()
        self.assertEqual(self.pending(), ["a"])
        self.assertEqual(Stub.seen, [])
        self.assertNotIn("SUPERSECRET", log)
        self.conf(url="http://127.0.0.1:1")                                       # nothing listening
        self.assertIn("stopped: no answer", self.run_up())
        self.assertEqual(self.pending(), ["a"])

    def test_not_queued_rows_are_never_sent(self):              # up IS NULL: recorded while telemetry was off
        self.mk("a", up=None)
        self.mk("b", up=1)
        self.run_up()
        self.assertEqual(Stub.seen, [])

    # ---- the real reference receiver, over loopback
    def test_round_trip(self):
        data = os.path.join(self.d, "received")
        srv = serve(receiver.make_handler(b"averysecrettoken0123456789", data))
        try:
            url = "http://127.0.0.1:%d" % srv.server_port
            self.conf(url=url, token="averysecrettoken0123456789")
            self.mk("b1-1", "c1", points=4)
            self.run_up()
            got = json.load(open(os.path.join(data, "trip", "b1-1.json")))
            self.assertEqual((got["v"], got["kind"], got["wall_start"], got["truncated"], got["sign_suspect"], got["duration_s"], got["data"]["distance_km"], got["data"]["soc_start"]),
                             (1, "trip", None, True, False, 600, 12.5, None))
            self.assertEqual(len(got["data"]["track"]["points"]), 4)
            self.assertEqual(got["data"]["track"]["points"][1], [2, 37.00001, -122.0, 12.3, 50.5, 90])
            self.assertEqual(json.load(open(os.path.join(data, "charge", "c1.json")))["data"]["kwh_pack"], 31.2)
            self.assertEqual(self.pending(), [])
            c = sqlite3.connect(self.db)                        # a crash between the POST and the status update: the next run sends it again and the server says 409
            c.execute("UPDATE records SET up=0 WHERE id='b1-1'")
            c.commit()
            c.close()
            self.run_up()
            self.assertEqual(self.state()[0]["b1-1"], 1)
            self.conf(url=url, token="wrongtokenwrongtoken")
            self.mk("b2-1")
            log = self.run_up()
            self.assertEqual(self.pending(), ["b2-1"])
            self.assertFalse(os.path.exists(os.path.join(data, "trip", "b2-1.json")))
            self.assertNotIn("wrongtoken", log)
        finally:
            srv.shutdown()

    @unittest.skipUnless(os.environ.get("AA_FIXTURE_DB"), "needs the database written by tripstore-test")
    def test_database_written_by_the_bridge(self):
        fx = os.environ["AA_FIXTURE_DB"]
        shutil.copy(os.path.join(fx, "trips.db"), self.db)
        data = os.path.join(self.d, "received")
        srv = serve(receiver.make_handler(b"averysecrettoken0123456789", data))
        try:
            self.conf(url="http://127.0.0.1:%d" % srv.server_port, token="averysecrettoken0123456789")
            self.run_up()
            self.assertEqual(self.pending(), [])
            self.assertEqual(sorted(os.listdir(os.path.join(data, "trip"))), ["abcd1234-1.json", "abcd1234-2.json"])
            t1 = json.load(open(os.path.join(data, "trip", "abcd1234-1.json")))
            self.assertEqual((t1["boot_id"], t1["wall_start"], t1["duration_s"], t1["data"]["distance_km"], len(t1["data"]["track"]["points"])), ("abcd1234ffff0000", 1700000001, 600, 13.3456, 5))
            self.assertIsNone(json.load(open(os.path.join(data, "trip", "abcd1234-2.json")))["data"]["soc_start"])           # unknown stays null
            c1 = json.load(open(os.path.join(data, "charge", "abcd1234-c1.json")))
            self.assertEqual((c1["data"]["kwh_pack"], c1["data"]["soc_target"], c1["data"]["evse_v_avg"], c1["end_reason"]), (31.234, 80.0, 240.0, "complete"))
        finally:
            srv.shutdown()



class Live(Base):
    """aa-bridge-upload live --once: the position sender (Traccar OsmAnd protocol)."""
    NOW = 1800000000.0

    def setUp(self):
        super().setUp()
        self.forms = []
        outer = self

        self.conns, self.drop_after = [], 0

        class H(BaseHTTPRequestHandler):
            protocol_version = "HTTP/1.1"                     # keep-alive: the sender keeps one connection open

            def do_POST(self):
                body = self.rfile.read(int(self.headers.get("Content-Length", 0))).decode()
                outer.conns.append(self.client_address[1])
                outer.forms.append((self.headers.get("Content-Type"), dict(p.split("=", 1) for p in body.split("&"))))
                code = Stub.answers.pop(0) if Stub.answers else 200
                self.send_response(code)
                if code in (301, 302, 307):
                    self.send_header("Location", "http://127.0.0.1:1/elsewhere")
                self.send_header("Content-Length", "0")
                self.end_headers()
                if outer.drop_after and len(outer.forms) % outer.drop_after == 0:
                    self.close_connection = True              # the server hangs up WITHOUT saying Connection: close (an idle timeout, a handoff)

            def log_message(self, *a):
                pass
        self.lsrv = serve(H)
        self.lurl = "http://127.0.0.1:%d/" % self.lsrv.server_port
        self.conf(extra="live_url=%s\nlive_id=truck-secret-id" % self.lurl)

    def tearDown(self):
        self.lsrv.shutdown()
        super().tearDown()

    def pt(self, n=1, boot="bootA", wall=None, mono0=1000, **kw):
        c = sqlite3.connect(self.db)
        for i in range(n):
            c.execute("INSERT INTO points(boot_id,mono_ms,wall_s,lat,lon,alt_m,kph,bearing,soc,kwh) VALUES(?,?,?,?,?,?,?,?,?,?)",
                      (boot, mono0 + i * 5000, None if wall is None else wall + i * 5, 37.0 + i * 1e-4, -122.0, kw.get("alt", 12.3), kw.get("kph", 74.08), kw.get("brg", 90.0), kw.get("soc", 95.5), kw.get("kwh", 89.43)))
        c.commit()
        c.close()

    def left(self):
        c = sqlite3.connect(self.db)
        n = c.execute("SELECT count(*) FROM points").fetchone()[0]
        c.close()
        return n

    def run_live(self, **env):
        e = dict(os.environ, AA_TELEMETRY_CONF=os.path.join(self.d, "telemetry.conf"), AA_DB=self.db, AA_LOG=os.path.join(self.d, "up.log"), AA_NMCLI=os.path.join(self.d, "nmcli"),
                 AA_MAIN_CONF=os.path.join(self.d, "none.conf"), AA_BOOT_ID="bootA", AA_NOW=str(self.NOW), AA_MONO="100000")
        e.update(env)
        subprocess.run([sys.executable, UP, "live", "--once"], env=e, check=True, timeout=60)
        return open(e["AA_LOG"]).read() if os.path.exists(e["AA_LOG"]) else ""

    def test_sends_form_with_knots_and_deletes(self):
        self.pt(2, wall=1799999000)
        self.run_live()
        self.assertEqual(self.left(), 0)
        ct, f = self.forms[0]
        self.assertEqual(ct, "application/x-www-form-urlencoded")
        self.assertEqual(f["id"], "truck-secret-id")
        self.assertEqual((f["timestamp"], f["speed"], f["batt"], f["kwh"], f["altitude"], f["bearing"]), ("1799999000", "40.0", "95.5", "89.43", "12.3", "90"))   # 74.08 km/h = 40 knots
        self.assertEqual(f["timestamp"], "1799999000"); self.assertEqual(self.forms[1][1]["timestamp"], "1799999005")        # oldest first

    def test_one_connection_for_all_the_points(self):       # a TLS handshake per position would cost mobile data every 5 s
        self.pt(4, wall=1799999000)
        self.run_live()
        self.assertEqual((self.left(), len(self.forms), len(set(self.conns))), (0, 4, 1))

    def test_a_dead_kept_connection_is_retried_on_a_fresh_one(self):
        self.pt(4, wall=1799999000)
        self.drop_after = 2                                  # the server drops the connection after every 2nd request, silently
        self.run_live()
        self.assertEqual(self.left(), 0)                     # nothing is stranded by the stale socket
        self.assertGreaterEqual(len(set(self.conns)), 2)

    def test_unknown_values_are_left_out(self):
        c = sqlite3.connect(self.db); c.execute("INSERT INTO points(boot_id,mono_ms,wall_s,lat,lon) VALUES('bootA',1,1799999000,37,-122)"); c.commit(); c.close()
        self.run_live()
        self.assertEqual(sorted(self.forms[0][1]), ["id", "lat", "lon", "timestamp"])

    def test_failure_keeps_rows_and_stops(self):
        self.pt(3, wall=1799999000)
        Stub.answers[:] = [200, 503]
        log = self.run_live()
        self.assertEqual((self.left(), len(self.forms)), (2, 2))
        self.assertIn("HTTP 503", log)
        self.run_live()
        self.assertEqual(self.left(), 0)

    def test_an_answer_of_400_keeps_the_rows(self):         # Traccar answers 400 for a device that is not created yet: the data must wait
        self.pt(2, wall=1799999000)
        Stub.answers[:] = [400]
        self.run_live()
        self.assertEqual(self.left(), 2)

    def test_gates(self):
        self.pt(1, wall=1799999000)
        for name, setup in (("no live_url", lambda: self.conf()), ("paused", lambda: self.conf(extra="live_url=%s\nlive_id=x\npause=1" % self.lurl)),
                            ("no track", lambda: self.conf(extra="live_url=%s\nlive_id=x\ninclude_track=0" % self.lurl)),
                            ("no id", lambda: self.conf(extra="live_url=%s" % self.lurl)),
                            ("plain http to a remote host", lambda: self.conf(extra="live_url=http://example.com/\nlive_id=x")),
                            ("wrong ssid", lambda: (self.conf(extra="live_url=%s\nlive_id=x" % self.lurl), self.net("wlan1:connected:cafe", "Cafe"))),
                            ("adapter down", lambda: (self.conf(extra="live_url=%s\nlive_id=x" % self.lurl), self.net("wlan1:disconnected:", "")))):
            self.net("wlan1:connected:home", "uno"); setup()
            self.run_live()
            self.assertEqual((self.left(), len(self.forms)), (1, 0), name)

    def test_during_a_phone_session(self):                  # unlike trips, positions are sent while Android Auto runs
        self.pt(1, wall=1799999000)
        open(os.path.join(self.d, "status.json"), "w").write('{"phone":true}')
        self.run_live(AA_STATUS_FILE=os.path.join(self.d, "status.json"))
        self.assertEqual((self.left(), len(self.forms)), (0, 1))

    def test_wall_time_from_the_monotonic_clock(self):      # same boot, the clock was not set when the point was stored: now(wall)=NOW at mono 100000 s
        self.pt(1, boot="bootA", wall=None, mono0=90000 * 1000)
        self.run_live()
        self.assertEqual(int(self.forms[0][1]["timestamp"]), int(self.NOW - 10000))

    def test_undatable_rows(self):
        self.pt(1, boot="oldboot", wall=None)                # an earlier boot without a wall time: dropped, never sent with a wrong time
        self.run_live()
        self.assertEqual((self.left(), len(self.forms)), (0, 0))
        self.pt(1, boot="bootA", wall=None)
        self.run_live(AA_NOW="1000")                         # this boot, but the clock is still unset: wait
        self.assertEqual((self.left(), len(self.forms)), (1, 0))

    def test_redirect_is_not_followed(self):
        self.pt(1, wall=1799999000)
        Stub.answers[:] = [302]
        self.run_live()
        self.assertEqual((self.left(), len(self.forms)), (1, 1))

    def test_nothing_without_the_table_or_db(self):
        os.remove(self.db)
        self.run_live()
        self.assertFalse(os.path.exists(self.db))


if __name__ == "__main__":
    r = unittest.main(exit=False, verbosity=0).result
    print("UPLOAD ALL PASSED" if r.wasSuccessful() else "UPLOAD FAILED")
    sys.exit(0 if r.wasSuccessful() else 1)
