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
    t.write("[door gate]\nhost=127.0.0.1\nport=%d\napi_secret_key=%s\napi_auth_key=%s\n" % (f.port, SEC.hex(), AUTH.hex()))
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
import math, time
GLAT, GLON = 30.0, -97.0
def at(east_m, north_m=0.0): return (GLAT + north_m / 110574.0, GLON + east_m / (111320.0 * math.cos(math.radians(GLAT))))
def fence(): return door.Fence(GLAT, GLON, 22.86, 300)
f1 = fence(); fired = [f1.feed(*at(x), 1000 + i * 5) for i, x in enumerate([200, 140, 80, 20, -40])]
check(fired[:4] == [None, None, None, "open"] and "close" not in fired, "approach from the east: opens on the first fix inside 75 ft (%s)" % fired)
f2 = fence(); f2.feed(*at(100), 0); check(f2.feed(*at(-100), 5) == "open", "a fix pair that jumps across the circle still fires (segment test)")
f3 = fence(); check(not f3.feed(*at(5), 0) and not f3.feed(*at(8), 5) and not f3.feed(*at(2), 10), "parked inside at start: never fires")
f3.feed(*at(60), 15); check(f3.feed(*at(10), 20) == "open", "... until it has been seen outside and comes back in")
f4 = fence(); f4.feed(*at(60), 0); check(f4.feed(*at(10), 5) == "open", "fires"); f4.done("open", 5); f4.feed(*at(60), 10); check(not f4.feed(*at(10), 15), "cooldown: no second fire")
f4.feed(*at(60), 400); check(f4.feed(*at(10), 405) == "open", "after the cooldown it fires again")
f5 = fence(); f5.feed(*at(60), 0); check(f5.feed(*at(10), 5) == "open" and f5.feed(*at(8), 10) == "open", "a failed open (no done) is retried on the next fix inside")
f6 = fence(); f6.feed(*at(60), 0); f6.feed(*at(10), 5); f6.done("open", 5); f6.feed(*at(60), 400); check(not f6.feed(*at(0, 80), 401), "far off to the side: no fire")
# leaving (close_on_exit): a garage door that does not close itself
def gfence(): return door.Fence(GLAT, GLON, 15.24, 300, True)
g1 = gfence(); g1.feed(*at(5), 0); check(g1.feed(*at(10), 5) is None and g1.feed(*at(40), 10) == "close", "parked inside, then driving out: closes once it is outside 50 ft")
g1.done("close", 10); check(g1.feed(*at(60), 15) is None and g1.feed(*at(90), 20) is None, "... once; the next fixes outside do nothing")
g2 = gfence(); g2.feed(*at(40), 0); check(g2.feed(*at(60), 5) is None and g2.feed(*at(90), 10) is None, "never inside: no close")
g3 = gfence(); g3.feed(*at(5), 0); check(g3.feed(*at(40), 5) == "close" and g3.feed(*at(44), 10) == "close", "a failed close is retried on the next fix")
check(g3.feed(*at(55), 15) is None and g3.feed(*at(40), 20) == "close", "... but not beyond 50 m (three radii would be 45.7 m)")
g8 = door.Fence(GLAT, GLON, 6.096, 300, True); g8.feed(*at(2), 0); check(g8.feed(*at(30), 5) == "close", "a tight 20 ft circle: the first fix 30 m out still closes (fixes can be far apart after a signal dropout)")
g4 = gfence(); g4.feed(*at(60), 0); check(g4.feed(*at(10), 5) == "open" and g4.feed(*at(5), 10) == "open", "enter: opens (the exit trigger is armed by being inside now)")
g4.done("open", 10); check(g4.feed(*at(5), 12) is None and g4.feed(*at(30), 15) == "close", "arrive, park, leave: open, then close")
g5 = gfence(); g5.feed(*at(5), 0); g5.done("open", 0); check(g5.feed(*at(40), 2) == "close", "the opening cooldown does not hold back the close")
g6 = door.Fence(GLAT, GLON, 15.24, 300, False); g6.feed(*at(5), 0); check(g6.feed(*at(40), 5) is None, "close_on_exit off (the gate): never closes")
f7 = fence(); f7.feed(*at(-60), 0); check(f7.feed(*at(-5), 5) == "open", "from the west it works too")

# ---- watcher: points table -> countdown on the FIFO -> open (or cancel) ----
door.WIDGET_DEFAULT = "0"                                             # the older sections count every request their fake devices get: no extra state polling
class Bridge:
    """The bridge's door socket as the script sees it: the lines the script pushes are recorded, and requests / cancels are sent down like the pane's buttons do."""
    def __init__(self, path):
        self.srv = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM); self.srv.bind(path); self.srv.listen(1); self.conn = None; self.lines = []; self.cv = threading.Condition(); self.connects = 0
        threading.Thread(target=self._accept, daemon=True).start()
    def _accept(self):
        while True:
            c, _ = self.srv.accept()
            with self.cv: self.conn = c; self.connects += 1; self.cv.notify_all()
            threading.Thread(target=self._read, args=(c,), daemon=True).start()
    def _read(self, c):
        buf = b""
        while True:
            try: d = c.recv(4096)
            except OSError: d = b""
            if not d: break
            buf += d
            while b"\n" in buf:
                l, buf = buf.split(b"\n", 1)
                with self.cv: self.lines.append(l.decode()); self.cv.notify_all()
    def wait_for(self, pred, timeout=3.0):
        end = time.time() + timeout
        with self.cv:
            while not pred(self):
                left = end - time.time()
                if left <= 0: return False
                self.cv.wait(left)
        return True
    def send(self, line):
        with self.cv: c = self.conn
        c.sendall(line.encode())
    def drop(self):
        with self.cv: c, self.conn = self.conn, None
        if c: c.close()

tmp = tempfile.mkdtemp(); door.FIFO = os.path.join(tmp, "control"); door.SOCKET = os.path.join(tmp, "door.sock")
bridge = Bridge(door.SOCKET); door.LINK = door.Link(door.SOCKET); bridge.wait_for(lambda b: b.conn is not None)
os.mkfifo(door.FIFO); rfd = os.open(door.FIFO, os.O_RDONLY | os.O_NONBLOCK)
def push(line):                                                        # a line from the bridge: sent down, and in the script's inbox before it looks
    bridge.send(line)
    with door.LINK.cv:
        end = time.time() + 2
        while line.strip() not in door.LINK.inbox and time.time() < end: door.LINK.cv.wait(0.05)
_Watcher = door.Watcher
def _fresh_watcher(conf):                                              # a watcher starts from now, as in production (the link is made with it): fixes sent before it existed are not its
    door.LINK.take(); return _Watcher(conf)
door.Watcher = _fresh_watcher
def fixat(lat, lon): push("fix\t%.7f\t%.7f\n" % (lat, lon))
def fix(east): fixat(*at(east))
def fifo_lines():
    try: return os.read(rfd, 4096).decode().split("\n")[:-1]
    except BlockingIOError: return []

dev = Fake(SEC, AUTH, "closed"); wc = conf(dev.port); wc.update(gate_lat=str(GLAT), gate_lon=str(GLON), gate_delay_s="1", gate_cooldown_s="300")
fix(300); w = door.Watcher(wc)                       # an old fix before start-up
fix(120); w.poll(); fix(40); w.poll(); check(not dev.log and not fifo_lines(), "outside the circle: nothing happens")
fix(10); t0 = time.time(); w.poll()
check(fifo_lines() == ["door gate 1 opening"] and dev.log == ["QUERY", "QUERY", "OPEN"] and time.time() - t0 >= 0.9, "entering: countdown shown on the FIFO, then the gate opens after the delay")
fix(5); w.poll(); check(dev.log == ["QUERY", "QUERY", "OPEN"], "inside afterwards / cooldown: no second open")

def latched(c):                                       # a watcher that has taken its start-up look at the table
    fix(300); w = door.Watcher(c); w.poll(); return w
dev2 = Fake(SEC, AUTH, "closed"); w2 = latched(dict(wc, gate_port=str(dev2.port), gate_delay_s="3"))      # 3 s: the state check runs before the countdown starts
fix(200); w2.poll(); fifo_lines(); fix(15)
threading.Timer(1.5, lambda: bridge.send("cancel gate\n")).start(); w2.poll()
check(dev2.log == ["QUERY"] and fifo_lines()[-1:] == ["door gate 3 opening"], "Cancel during the countdown: the gate does not open")
fix(200); w2.poll(); fix(15); w2.poll(); check(dev2.log == ["QUERY"], "... and stays quiet for the cooldown")

dead = socket.socket(); dead.bind(("127.0.0.1", 0)); dport = dead.getsockname()[1]; dead.close()
w3 = latched(dict(wc, gate_port=str(dport))); fix(200); w3.poll(); fix(15); w3.poll()
dev3 = Fake(SEC, AUTH, "closed"); w3.conf["gate_port"] = str(dev3.port); fix(12); w3.poll()
check(dev3.log == ["QUERY", "QUERY", "OPEN"], "unreachable at first: retried on the next fix and then opens")
dev4 = Fake(SEC, AUTH, "closed"); w4 = latched(dict(wc, gate_port=str(dev4.port))); fix(200); w4.poll(); push("fix\tx\ty\n"); push("fix\t30\n"); push("fix\n"); fix(15 + 1000); w4.poll()
check(not dev4.log, "malformed fixes (not numbers, too few fields) are ignored, and a fix far away does not open the gate")
wc5 = dict(wc, gate_port=str(dev4.port), gate_auto="0"); check(not door.Watcher(wc5).doors, "gate_auto=0 switches a door off")

# ---- Ryobi (TiwiConnect cloud) against a fake: HTTP login + device state, WebSocket command ----
class FakeRyobi(threading.Thread):
    def __init__(self, state="0", age_s=60, module="garageDoor_7"):
        super().__init__(daemon=True)
        self.srv = socket.socket(); self.srv.bind(("127.0.0.1", 0)); self.srv.listen(4); self.port = self.srv.getsockname()[1]
        self.state, self.age_s, self.module = state, age_s, module; self.cmds = []; self.auth = None; self.logins = 0; self.ack = "OK"
        self.start()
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
        line = head.split(b"\r\n")[0].decode(); method, path = line.split()[:2]
        n = [int(l.split(b": ")[1]) for l in head.split(b"\r\n") if l.lower().startswith(b"content-length")]
        if n: c.recv(n[0])
        def reply(obj):
            b = json.dumps(obj).encode(); c.sendall(b"HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nContent-Length: %d\r\nConnection: close\r\n\r\n" % len(b) + b)
        if path.startswith("/api/login"):
            self.logins += 1; reply({"result": {"metaData": {"wskAuthAttempts": [{"apiKey": "KEY123"}]}}})
        elif path.startswith("/api/devices/"):
            reply({"result": [{"varName": "dev1", "deviceTypeMap": {"masterUnit": {"at": {"lastSeen": {"value": int((time.time() - self.age_s) * 1000)}}}, self.module: {"at": {"doorState": {"value": int(self.state)}}}}}]})
        elif path.startswith("/api/wsrpc"):
            key = [l.split(b": ")[1] for l in head.split(b"\r\n") if l.lower().startswith(b"sec-websocket-key")][0].decode()
            acc = base64.b64encode(hashlib.sha1((key + "258EAFA5-E914-47DA-95CA-C5AB0DC85B11").encode()).digest()).decode()
            c.sendall(("HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Accept: %s\r\n\r\n" % acc).encode())
            helper = Fake.__new__(Fake)                                  # reuse the framing helpers of the Remootio fake
            while True:
                op, t = Fake._read(helper, c)
                if op == 8: return
                m = json.loads(t)
                if m["method"] == "srvWebSocketAuth":
                    self.auth = m["params"]; Fake._write(helper, c, json.dumps({"jsonrpc": "2.0", "method": "authorizedWebSocket", "params": {"authorized": True}}))
                elif m["method"] == "gdoModuleCommand":
                    self.cmds.append(m["params"])
                    if self.ack: Fake._write(helper, c, json.dumps({"jsonrpc": "2.0", "result": {"result": self.ack}}))
        else:
            c.sendall(b"HTTP/1.1 404 Not Found\r\nContent-Length: 0\r\n\r\n")

def rconf(**kw):
    c = {"ryobi_user": "me@example.com", "ryobi_password": "hunter2-secret", "garage_type": "ryobi", "garage_device": "dev1"}; c.update(kw); return c
ry = FakeRyobi("0"); door.RYOBI = "http://127.0.0.1:%d" % ry.port
r = door.run(rconf(), "garage", "query"); check(r["ok"] and r["state"] == "closed" and not r["triggered"] and not ry.cmds and ry.logins == 0, "ryobi query: state only, no login, nothing sent")
r = door.run(rconf(), "garage", "open")
check(r["ok"] and r["triggered"] and ry.cmds == [{"msgType": 16, "moduleType": 5, "portId": 7, "moduleMsg": {"doorCommand": 1}, "topic": "dev1"}] and ry.auth == {"varName": "me@example.com", "apiKey": "KEY123"}, "ryobi open on a closed door sends doorCommand 1 with the right port / topic / auth")
r = door.run(rconf(), "garage", "close"); check(r["ok"] and not r["triggered"] and len(ry.cmds) == 1 and r["state"] == "closed", "close on a closed door is left alone")
ry.state = "1"; r = door.run(rconf(), "garage", "close"); check(r["ok"] and r["triggered"] and ry.cmds[-1]["moduleMsg"] == {"doorCommand": 0}, "close on an open door sends doorCommand 0")
n = len(ry.cmds); r = door.run(rconf(), "garage", "open"); check(r["ok"] and not r["triggered"] and len(ry.cmds) == n, "open on an open door is left alone")
ry.state = "2"; r = door.run(rconf(), "garage", "open"); check(len(ry.cmds) == n, "a moving door (closing) is not commanded")
ry.state = "0"; ry.age_s = 4000; n = len(ry.cmds); r = door.run(rconf(), "garage", "open")
check(r["ok"] and r["triggered"] and len(ry.cmds) == n + 1 and r["connected_s"] >= 4000, "an opener that connected long ago is still commanded (lastSeen is not a heartbeat)")
ry.age_s = 60; ry.ack = "NO"; r = door.run(rconf(), "garage", "open"); check(not r["ok"] and r["triggered"] is False and "refused" in r["error"], "a command the cloud refuses is reported as failed")
ry.ack = None; ry.state = "0"; t0 = time.time(); r = door.run(rconf(), "garage", "open")
check(not r["ok"] and r["triggered"] and "did not move" in r["error"] and time.time() - t0 > 12, "no ack and the door never moves: failed (after waiting for it)")
ry.ack = None; ry.state = "0"; threading.Timer(1.0, lambda: setattr(ry, "state", "3")).start(); r = door.run(rconf(), "garage", "open")
check(r["ok"] and r["triggered"] and r["state"] == "opening", "no ack but the door starts opening: success")
ry.ack = "OK"; ry.module = "garageLight_7"
try: door.run(rconf(), "garage", "query"); check(False, "a device with no door module must fail")
except IOError: pass
try: door.run({"garage_type": "ryobi"}, "garage", "query"); check(False, "missing credentials must fail")
except SystemExit: pass
out = io.StringIO()
with tempfile.NamedTemporaryFile("w", suffix=".conf", delete=False) as t2: t2.write("[ryobi]\nuser=me@example.com\npassword=hunter2-secret\n\n[door garage]\ntype=ryobi\ndevice=dev1\n")
door.CONF = t2.name; ry.module = "garageDoor_7"
with contextlib.redirect_stdout(out): rc = door.main(["x", "garage", "query"])
check(rc == 0 and "hunter2-secret" not in out.getvalue() and "KEY123" not in out.getvalue(), "CLI: no password or api key in the output"); os.unlink(t2.name)

# ---- watcher with a Ryobi garage: opens on the way in, closes on the way out, each with its own countdown ----
ry2 = FakeRyobi("0"); door.RYOBI = "http://127.0.0.1:%d" % ry2.port
gc = rconf(garage_lat=str(GLAT), garage_lon=str(GLON), garage_radius_m="15.24", garage_delay_s="1", garage_close_on_exit="1", garage_cooldown_s="300")
fix(300); wg = door.Watcher(gc); wg.poll(); fifo_lines()
fix(60); wg.poll(); fix(10); wg.poll()
check(ry2.cmds and ry2.cmds[-1]["moduleMsg"] == {"doorCommand": 1} and fifo_lines()[-1:] == ["door garage 1 opening"], "garage: entering shows 'opening' and sends the open command")
ry2.state = "1"; n = len(ry2.cmds)
fix(5); wg.poll(); check(len(ry2.cmds) == n, "parked inside: nothing")
fix(40); wg.poll()
check(len(ry2.cmds) == n + 1 and ry2.cmds[-1]["moduleMsg"] == {"doorCommand": 0} and fifo_lines()[-1:] == ["door garage 1 closing"], "garage: driving out shows 'closing' and sends the close command")
ry3 = FakeRyobi("1"); door.RYOBI = "http://127.0.0.1:%d" % ry3.port
fix(300); wg3 = door.Watcher(dict(gc, garage_delay_s="3")); wg3.poll(); fix(5); wg3.poll(); fifo_lines()
threading.Timer(1.5, lambda: bridge.send("cancel garage\n")).start(); fix(40); wg3.poll()
check(not ry3.cmds and fifo_lines()[-1:] == ["door garage 3 closing"], "garage: Cancel during the closing countdown: it stays open")

# ---- a door that is already where we want it is left alone, and nothing is shown ----
ry4 = FakeRyobi("1"); door.RYOBI = "http://127.0.0.1:%d" % ry4.port           # open
fix(300); w4a = door.Watcher(gc); w4a.poll(); fifo_lines(); fix(60); w4a.poll(); fix(10); w4a.poll()
check(not ry4.cmds and not fifo_lines(), "drive up to an OPEN garage: no countdown, no command (it stays open)")
fix(8); w4a.poll(); check(not ry4.cmds and not fifo_lines(), "... and it does not look again on every fix (quiet time)")
fix(40); w4a.poll(); check(len(ry4.cmds) == 1 and ry4.cmds[0]["moduleMsg"] == {"doorCommand": 0} and fifo_lines() == ["door garage 1 closing"], "... but leaving closes it as asked")
ry5 = FakeRyobi("0"); door.RYOBI = "http://127.0.0.1:%d" % ry5.port           # closed
fix(300); w5 = door.Watcher(gc); w5.poll(); fix(5); w5.poll(); fifo_lines(); fix(40); w5.poll()
check(not ry5.cmds and not fifo_lines(), "drive away from a CLOSED garage: no countdown, no command (it stays closed)")
ry6 = FakeRyobi("2"); door.RYOBI = "http://127.0.0.1:%d" % ry6.port           # closing
fix(300); w6 = door.Watcher(gc); w6.poll(); fix(60); w6.poll(); fix(10); w6.poll()
check(not ry6.cmds and not fifo_lines(), "a door that is moving is not commanded and nothing is shown")
ry6.state = "0"; fix(9); w6.poll(); check(len(ry6.cmds) == 1 and ry6.cmds[0]["moduleMsg"] == {"doorCommand": 1}, "... it looks again on the next fix and opens once it is closed")
dead = socket.socket(); dead.bind(("127.0.0.1", 0)); dport = dead.getsockname()[1]; dead.close(); door.RYOBI = "http://127.0.0.1:%d" % dport
fix(300); w7 = door.Watcher(gc); w7.poll(); fix(60); w7.poll(); fifo_lines(); fix(10); w7.poll()
check(not fifo_lines(), "state unreadable (no network): no countdown for a command that cannot be sent")

# ---- the nearest door for the truck screen, and its Open / Close button ----
def status():                                                          # what the script last pushed: None for "near" alone (no door near)
    time.sleep(0.05)
    with bridge.cv: near = [l for l in bridge.lines if l.split("\t")[0] == "near"]
    f = near[-1].split("\t") if near else ["near"]
    return dict(zip(("name", "label", "state", "auto", "dist_m"), f[1:])) if len(f) == 6 else None
ask = push                                                             # (a request from the pane's button comes down the same way)
door.WIDGET_DEFAULT = "1"
ry8 = FakeRyobi("1"); door.RYOBI = "http://127.0.0.1:%d" % ry8.port                     # open
two = rconf(garage_lat=str(GLAT), garage_lon=str(GLON), garage_radius_m="30", garage_delay_s="1", garage_auto="0")                   # no automatic opening: still listed
two.update(far_type="ryobi", far_device="dev1", far_lat=str(GLAT + 0.002), far_lon=str(GLON), far_radius_m="30")                      # ~220 m north
fix(300); wn = door.Watcher(two); wn.poll(); fix(40); wn.poll(); time.sleep(0.3); wn.poll()
s1 = status(); check(s1 and s1["name"] == "garage" and 30 < float(s1["dist_m"]) < 50 and s1["state"] in ("unknown", "open"), "pushed state: the nearest door (not the one 220 m away), its distance")
time.sleep(0.5); wn.poll(); s1 = status(); check(s1 and s1["state"] == "open", "... and its state, read from the opener")
la, lo = GLAT + 0.002, GLON; fixat(la, lo + 0.00002); wn.poll()
check(status() and status()["name"] == "far", "moving next to the other door: it becomes the nearest")
fixat(GLAT + 0.05, GLON); wn.poll()
check(status() is None, "far from every door: no widget (it sends near alone)")
fix(100); wn.poll(); check(status() is None, "100 m from a door with a 30 m radius (more than twice): no widget")
fix(55); wn.poll(); check(status() and status()["name"] == "garage", "within twice the radius (60 m): the widget")
fix(64); wn.poll(); check(status() and status()["name"] == "garage", "... and it stays a little beyond that (hysteresis, 66 m), so it does not flicker")
fix(70); wn.poll(); check(status() is None, "... but not beyond 2.2 radii")
fix(40); wn.poll()
ask("close garage\n"); fifo_lines(); wn.poll(); time.sleep(3.5)
check(ry8.cmds and ry8.cmds[-1]["moduleMsg"] == {"doorCommand": 0} and "door garage 1 closing" in fifo_lines(), "the button's request: countdown + chime on the FIFO, then the door is closed")
ask("open nowhere\n"); n = len(ry8.cmds); wn.poll(); time.sleep(0.5); check(len(ry8.cmds) == n, "a request for an unknown door is ignored")
ask("explode garage\n"); wn.poll(); time.sleep(0.5); check(len(ry8.cmds) == n, "... and so is an unknown action")

# ---- no delay by default (chime and go), and the Skip button: cancel the next automatic action in advance ----
ry9 = FakeRyobi("0"); door.RYOBI = "http://127.0.0.1:%d" % ry9.port
nd = {k: v for k, v in gc.items() if k != "garage_delay_s"}                                                    # no delay configured
fix(300); wk = door.Watcher(nd); wk.poll(); fifo_lines(); fix(30); wk.poll(); time.sleep(0.7); wk.poll()
s9 = status(); check(s9 and s9["auto"] == "open" and s9["state"] == "closed", "approaching a closed door: the status says the automatic open is pending")
ask("skip garage\n"); wk.poll(); s9 = status(); check(s9 and s9["auto"] == "skipped" and "garage" in wk.skip, "Skip: the status says skipped")
fix(8); t0 = time.time(); wk.poll(); check(not ry9.cmds and not fifo_lines() and "garage" not in wk.skip, "entering after a skip: nothing happens, and only that one action is skipped")
fix(40); wk.poll(); fix(8); t0 = time.time(); wk.poll()
check(len(ry9.cmds) == 1 and ry9.cmds[0]["moduleMsg"] == {"doorCommand": 1} and time.time() - t0 < 2.5 and fifo_lines()[-1:] == ["door garage 0 opening"], "the next visit opens at once (no countdown, no cooldown after a skip): chime on the FIFO, then the command")
ry9.state = "1"; fix(5); wk.poll(); time.sleep(0.7); wk.poll(); s9 = status(); check(s9 and s9["auto"] == "close", "inside with the door open: the automatic close on leaving is pending")
ask("skip garage\n"); wk.poll(); fix(40); n = len(ry9.cmds); wk.poll()
check(len(ry9.cmds) == n and "garage" not in wk.skip, "a skipped close: leaving does nothing")
ask("skip garage\n"); wk.poll(); ask("unskip garage\n"); wk.poll(); check("garage" not in wk.skip, "unskip re-enables it")
ask("skip garage\n"); wk.poll(); fix(200); wk.poll(); check("garage" not in wk.skip, "a skip ends when the truck is well clear of the door (2.2 radii)")
ask("skip nowhere\n"); wk.poll(); ask("skip garage now\n"); wk.poll(); check(not wk.skip, "bad skip requests are ignored")

# ---- the config file: [ryobi] and [door <Label>] sections, labels -> ids ----
with tempfile.NamedTemporaryFile("w", suffix=".conf", delete=False) as t3:
    t3.write("""# a comment
[ryobi]
user=me@example.com
password=pw

[door Side Gate]
type=remootio
host=10.0.0.5
api_secret_key=aa
api_auth_key=bb
lat=30.0
lon=-97.0
radius_m=30.48

[door Home Garage]
type=ryobi
device=abc123
lat=30.1

[door  Home   Garage!]
type=ryobi
device=second
""")
pc = door.readconf(t3.name); os.unlink(t3.name)
check(pc["ryobi_user"] == "me@example.com" and pc["ryobi_password"] == "pw", "config: [ryobi] keys")
check(pc["side_gate_label"] == "Side Gate" and pc["side_gate_host"] == "10.0.0.5" and pc["side_gate_api_secret_key"] == "aa" and pc["side_gate_radius_m"] == "30.48", "config: a [door <Label>] section becomes <id>_<key>, id = the label as a slug")
check(pc["home_garage_label"] == "Home Garage" and pc["home_garage_device"] == "abc123" and pc["home_garage_2_device"] == "second" and pc["home_garage_2_label"].split() == ["Home", "Garage!"], "config: two doors whose labels give the same id get distinct ids")
check(door.slug("Side Gate", []) == "side_gate" and door.slug("  Ünï!! Gate #1  ", []) == "n_gate_1" or door.slug("  Ünï!! Gate #1  ", [])[:1].isalnum(), "slug: lower case, other characters collapse to one underscore")
check(len(door.slug("A" * 80, [])) <= 24 and door.slug("!!!", []) == "door", "slug: at most 24 characters (the FIFO), never empty")
check(door.find_door(pc, "side_gate") == "side_gate" and door.find_door(pc, "SIDE gate") == "side_gate" and door.find_door(pc, "nothing") == "nothing", "a door on the command line: by id or by label (any case)")
for bad in ("[nonsense]\nx=1\n", "[door]\nx=1\n"):
    with tempfile.NamedTemporaryFile("w", suffix=".conf", delete=False) as t4: t4.write(bad)
    try: door.readconf(t4.name); check(False, "an unknown section must be an error")
    except ValueError: pass
    os.unlink(t4.name)
with tempfile.NamedTemporaryFile("w", suffix=".conf", delete=False) as t5: t5.write("gate_host=1.2.3.4\ngate_lat=30\n")
try: door.readconf(t5.name); check(False, "a key outside any section must be an error")
except ValueError as e: check("outside any section" in str(e), "config: a key outside any section is an error with a line number")
os.unlink(t5.name)
# the label goes to the screen: on the FIFO and in the status file
ry10 = FakeRyobi("1"); door.RYOBI = "http://127.0.0.1:%d" % ry10.port
lc = rconf(garage_lat=str(GLAT), garage_lon=str(GLON), garage_radius_m="15", garage_label="Home Garage", garage_auto="0")
fix(300); wl = door.Watcher(lc); wl.poll(); fix(20); wl.poll(); time.sleep(0.6); wl.poll()
check(status() and status()["label"] == "Home Garage" and status()["name"] == "garage", "pushed state: id and label")
fifo_lines(); ask("close garage\n"); wl.poll(); time.sleep(0.5); check("door garage 0 closing Home Garage" in fifo_lines(), "FIFO: id, seconds, verb, label")

# ---- the link: it survives the bridge dropping the connection (a restart), pushes again after reconnecting, and repeats its state as a heartbeat ----
wl.poll(); check(status() is not None, "a door is near before the drop")
with bridge.cv: bridge.lines.clear(); n0 = bridge.connects
bridge.drop(); check(bridge.wait_for(lambda b: b.connects > n0, 5), "the script reconnects after the bridge drops the connection")
check(bridge.wait_for(lambda b: any(l.startswith("near\t") for l in b.lines), 3), "... and pushes its state again at once")
with bridge.cv: bridge.lines.clear()
wl.poll(); time.sleep(0.1); with_same = len(bridge.lines)
door.LINK.sent_at -= 6; wl.poll(); time.sleep(0.1)
check(with_same == 0 and len(bridge.lines) == 1, "an unchanged state is not repeated, until 5 s have passed (the heartbeat the bridge's 20 s timeout relies on)")

print("FAILED: %d" % fails if fails else "ALL PASSED"); sys.exit(1 if fails else 0)
