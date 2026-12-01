#!/usr/bin/env python3
"""aa-bridge-door against a fake Remootio device (WebSocket + the v3 frame crypto). Needs python3-cryptography.
Checks: the query/open/trigger flows, the strictly sequential action ids, a closed gate opens and an open one is left alone, the swapped key
assignment is found, wrong keys and an unreachable device fail without a hang, and the secrets never reach stdout.  Run: python3 tests/door_test.py"""
import base64, hashlib, importlib.util, json, os, socket, struct, sys, tempfile, threading

spec = importlib.util.spec_from_file_location("door", os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "scripts", "aa-bridge-door.py"))
door = importlib.util.module_from_spec(spec); spec.loader.exec_module(door)

fails = 0
def check(c, what):
    global fails
    if not c: print("FAIL:", what); fails += 1

SEC, AUTH = os.urandom(32), os.urandom(32)


class Fake(threading.Thread):
    """One device. challenge_aes / mac pick which key does what; `state` is 'closed'/'open'/'no sensor'."""
    def __init__(self, challenge_aes, mac, state="closed"):
        super().__init__(daemon=True)
        self.srv = socket.socket(); self.srv.bind(("127.0.0.1", 0)); self.srv.listen(4)
        self.port = self.srv.getsockname()[1]
        self.c_aes, self.mac, self.state = challenge_aes, mac, state
        self.session = os.urandom(32); self.next_id = 424242; self.log = []; self.bad_id = False
        self.start()

    def _rx(self, c, n):
        b = b""
        while len(b) < n:
            d = c.recv(n - len(b))
            if not d: raise IOError("eof")
            b += d
        return b

    def _read(self, c):
        b0, b1 = self._rx(c, 2); n = b1 & 0x7F
        if n == 126: n = struct.unpack(">H", self._rx(c, 2))[0]
        m = self._rx(c, 4); d = bytes(x ^ m[i % 4] for i, x in enumerate(self._rx(c, n)))
        return b0 & 0x0F, d.decode("latin1")

    def _write(self, c, text):
        d = text.encode(); n = len(d)
        c.sendall(bytes([0x81]) + (bytes([n]) if n < 126 else bytes([126]) + struct.pack(">H", n)) + d)

    def run(self):
        while True:
            try: c, _ = self.srv.accept()
            except OSError: return
            try: self.serve(c)
            except Exception: pass
            finally: c.close()

    def serve(self, c):
        head = b""
        while b"\r\n\r\n" not in head: head += c.recv(1)
        key = [l.split(b": ")[1] for l in head.split(b"\r\n") if l.lower().startswith(b"sec-websocket-key")][0].decode()
        acc = base64.b64encode(hashlib.sha1((key + "258EAFA5-E914-47DA-95CA-C5AB0DC85B11").encode()).digest()).decode()
        c.sendall(("HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Accept: %s\r\n\r\n" % acc).encode())
        op, t = self._read(c)
        if json.loads(t).get("type") != "AUTH": return
        self._write(c, door.seal({"type": "CHALLENGE", "challenge": {"sessionKey": base64.b64encode(self.session).decode(), "initialActionId": self.next_id}}, self.c_aes, self.mac))
        while True:
            op, t = self._read(c)
            if op == 8: return
            try: a = door.unseal(t, self.session, self.mac)["action"]
            except Exception: self._write(c, '{"type":"ERROR","errorMessage":"authentication error"}'); return
            self.next_id += 1
            if a["id"] != self.next_id or self.bad_id:
                self._write(c, '{"type":"ERROR","errorMessage":"authentication error"}'); return
            self.log.append(a["type"]); r = {"type": a["type"], "id": a["id"], "success": True, "state": self.state, "relayTriggered": False, "errorCode": ""}
            if a["type"] == "OPEN" and self.state == "closed": r["relayTriggered"] = True
            if a["type"] == "OPEN" and self.state == "no sensor": r.update(success=False, errorCode="ERR_NO_SENSOR")
            if a["type"] == "TRIGGER": r["relayTriggered"] = True
            self._write(c, door.seal({"event": {"cnt": 1, "type": "StateChange", "state": self.state}}, self.session, self.mac))   # an event first: must be skipped
            self._write(c, door.seal({"response": r}, self.session, self.mac))


def conf(port, sec=SEC, auth=AUTH):
    return {"gate_host": "127.0.0.1", "gate_port": str(port), "gate_api_secret_key": sec.hex(), "gate_api_auth_key": auth.hex()}

# what a real Multiconnect does: the secret key encrypts the challenge, the auth key signs
f = Fake(SEC, AUTH, "closed")
r = door.run(conf(f.port), "gate", "query"); check(r["ok"] and r["state"] == "closed" and not r["triggered"] and f.log == ["QUERY"], "query reports the state and moves nothing")
r = door.run(conf(f.port), "gate", "open"); check(r["ok"] and r["triggered"] and f.log == ["QUERY", "QUERY", "OPEN"], "open on a closed gate triggers the relay")
r = door.run(conf(f.port), "gate", "trigger"); check(r["ok"] and r["triggered"] and f.log[-2:] == ["QUERY", "TRIGGER"], "trigger toggles")
f.state = "open"; n = len(f.log)
r = door.run(conf(f.port), "gate", "open"); check(r["ok"] and not r["triggered"] and f.log[n:] == ["QUERY", "OPEN"], "an open gate is left alone")
n = len(f.log); r = door.run(conf(f.port), "gate", "close"); check(r["ok"] and f.log[n:] == ["QUERY", "CLOSE"], "close sends CLOSE")
f.state = "no sensor"; r = door.run(conf(f.port), "gate", "open"); check(not r["ok"] and r["error"] == "ERR_NO_SENSOR", "no sensor: open fails with the device's code")
f.bad_id = True
try: door.run(conf(f.port), "gate", "query"); check(False, "a rejected action id must fail")
except IOError: pass

# the other assignment (auth key encrypts the challenge): found by the second try
g = Fake(AUTH, SEC, "closed")
r = door.run(conf(g.port), "gate", "query"); check(r["ok"] and "auth-key" in r["keys"], "swapped key assignment is found")

# wrong keys: fail, quickly
h = Fake(SEC, AUTH)
try: door.run(conf(h.port, sec=os.urandom(32), auth=os.urandom(32)), "gate", "query"); check(False, "wrong keys must fail")
except (IOError, OSError, ValueError): pass
s = socket.socket(); s.bind(("127.0.0.1", 0)); dead = s.getsockname()[1]; s.close()
try: door.run(conf(dead), "gate", "query"); check(False, "unreachable device must fail")
except OSError: pass

# command line: json on stdout, no secrets anywhere, exit codes
with tempfile.NamedTemporaryFile("w", suffix=".conf", delete=False) as t:
    t.write("\n".join("%s=%s" % kv for kv in conf(f.port).items()) + "\n")
f.state = "closed"; f.bad_id = False; door.CONF = t.name
import io, contextlib
out = io.StringIO()
with contextlib.redirect_stdout(out): rc = door.main(["x", "gate", "query"])
line = out.getvalue()
check(rc == 0 and json.loads(line)["state"] == "closed" and SEC.hex() not in line and AUTH.hex() not in line, "CLI: exit 0, one JSON line, no keys in it")
out = io.StringIO()
with contextlib.redirect_stdout(out): rc = door.main(["x", "gate", "explode"])
check(rc == 2, "CLI: unknown action is a usage error")
os.unlink(t.name)

# ---- geofence ----
import math, sqlite3, time
GLAT, GLON = 30.0, -97.0
def at(east_m, north_m=0.0): return (GLAT + north_m / 110574.0, GLON + east_m / (111320.0 * math.cos(math.radians(GLAT))))
def fence(): return door.Fence(GLAT, GLON, 22.86, 300)
f1 = fence(); fired = [f1.feed(*at(x), 1000 + i * 5) for i, x in enumerate([200, 140, 80, 20, -40])]
check(fired == [False, False, False, True, False] or fired == [False, False, False, True, True], "approach from the east: fires on the first fix inside 75 ft (%s)" % fired)
f2 = fence(); f2.feed(*at(100), 0); check(f2.feed(*at(-100), 5), "a fix pair that jumps across the circle still fires (segment test)")
f3 = fence(); check(not f3.feed(*at(5), 0) and not f3.feed(*at(8), 5) and not f3.feed(*at(2), 10), "parked inside at start: never fires")
f3.feed(*at(60), 15); check(f3.feed(*at(10), 20), "... until it has been seen outside and comes back in")
f4 = fence(); f4.feed(*at(60), 0); check(f4.feed(*at(10), 5), "fires"); f4.done(5); f4.feed(*at(60), 10); check(not f4.feed(*at(10), 15), "cooldown: no second fire")
f4.feed(*at(60), 400); check(f4.feed(*at(10), 405), "after the cooldown it fires again")
f5 = fence(); f5.feed(*at(60), 0); check(f5.feed(*at(10), 5) and f5.feed(*at(8), 10), "a failed open (no done) is retried on the next fix inside")
f6 = fence(); f6.feed(*at(60), 0); f6.feed(*at(10), 5); f6.done(5); f6.feed(*at(60), 400); check(f6.feed(*at(0, 80), 401) is False, "far off to the side: no fire")
f7 = fence(); f7.feed(*at(-60), 0); check(f7.feed(*at(-5), 5), "from the west it works too")

# ---- watcher: points table -> countdown on the FIFO -> open (or cancel) ----
tmp = tempfile.mkdtemp(); door.DB = os.path.join(tmp, "trips.db"); door.FIFO = os.path.join(tmp, "control"); door.CANCEL = os.path.join(tmp, "door-cancel")
os.mkfifo(door.FIFO); rfd = os.open(door.FIFO, os.O_RDONLY | os.O_NONBLOCK)
db = sqlite3.connect(door.DB); db.execute("CREATE TABLE points(seq INTEGER PRIMARY KEY AUTOINCREMENT, boot_id TEXT, mono_ms INTEGER, wall_s INTEGER, lat REAL, lon REAL, alt_m REAL, kph REAL, bearing REAL, soc REAL, kwh REAL)"); db.commit()
def fix(east, wall=None):
    la, lo = at(east); db.execute("INSERT INTO points(wall_s,lat,lon) VALUES(?,?,?)", (int(time.time()) if wall is None else wall, la, lo)); db.commit()
def fifo_lines():
    try: return os.read(rfd, 4096).decode().split("\n")[:-1]
    except BlockingIOError: return []

dev = Fake(SEC, AUTH, "closed"); wc = conf(dev.port); wc.update(gate_lat=str(GLAT), gate_lon=str(GLON), gate_delay_s="1", gate_cooldown_s="300")
fix(300); w = door.Watcher(wc)                       # an old fix before start-up
fix(120); w.poll(); fix(40); w.poll(); check(not dev.log and not fifo_lines(), "outside the circle: nothing happens")
fix(10); t0 = time.time(); w.poll()
check(fifo_lines() == ["door gate 1"] and dev.log == ["QUERY", "OPEN"] and time.time() - t0 >= 0.9, "entering: countdown shown on the FIFO, then the gate opens after the delay")
fix(5); w.poll(); check(dev.log == ["QUERY", "OPEN"], "inside afterwards / cooldown: no second open")

def latched(c):                                       # a watcher that has taken its start-up look at the table
    fix(300); w = door.Watcher(c); w.poll(); return w
dev2 = Fake(SEC, AUTH, "closed"); w2 = latched(dict(wc, gate_port=str(dev2.port)))
fix(200); w2.poll(); fifo_lines(); fix(15)
threading.Timer(0.3, lambda: open(door.CANCEL, "w").write("gate\n")).start(); w2.poll()
check(not dev2.log and fifo_lines()[-1:] == ["door gate 1"], "Cancel during the countdown: the gate does not open")
fix(200); w2.poll(); fix(15); w2.poll(); check(not dev2.log, "... and stays quiet for the cooldown")

dead = socket.socket(); dead.bind(("127.0.0.1", 0)); dport = dead.getsockname()[1]; dead.close()
w3 = latched(dict(wc, gate_port=str(dport))); fix(200); w3.poll(); fix(15); w3.poll()
dev3 = Fake(SEC, AUTH, "closed"); w3.conf["gate_port"] = str(dev3.port); fix(12); w3.poll()
check(dev3.log == ["QUERY", "OPEN"], "unreachable at first: retried on the next fix and then opens")
dev4 = Fake(SEC, AUTH, "closed"); w4 = latched(dict(wc, gate_port=str(dev4.port))); fix(200, wall=1); w4.poll(); fix(15, wall=1); w4.poll()
check(not dev4.log, "a stale fix (old timestamp) never opens the gate")
wc5 = dict(wc, gate_port=str(dev4.port), gate_auto="0"); check(not door.Watcher(wc5).doors, "gate_auto=0 switches a door off")

print("FAILED: %d" % fails if fails else "ALL PASSED"); sys.exit(1 if fails else 0)
