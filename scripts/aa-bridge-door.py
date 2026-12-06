#!/usr/bin/env python3
"""aa-bridge-door -- query / open / close gates and garage doors (Remootio-based openers such as Ghost Controls Multiconnect, and Ryobi garage door openers), and open or close them
by themselves when the truck drives up to them or away from them.

  aa-bridge-door.py "<label>" query     what state is it in (open / closed / ...); never moves anything          (the label or the id; see below)
  aa-bridge-door.py "<label>" open      open it, only if it is closed (an open door is left alone)
  aa-bridge-door.py "<label>" close     close it, only if it is open
  aa-bridge-door.py "<label>" trigger   toggle the relay whatever the state is (Remootio openers without a sensor)
  aa-bridge-door.py watch               the geofence loop (aa-bridge-door.service)

One line of JSON on stdout, exit 0 only when the device answered success. Separate from the bridge on purpose: it needs a network, the bridge never does.

/etc/aa-bridge/door.conf (root only, mode 600; AA_DOOR_CONF overrides the path): a [ryobi] section for the Ryobi account and one [door <Label>] section per opener. The label is what the
truck screen shows; the id used internally and on the control FIFO is the label in lower case ("Side Gate" -> side_gate). See systemd/door.conf.example.
  [door Side Gate]                       type=remootio (the default) | ryobi
  host=192.168.1.50  port=8080           Remootio: the opener's address on the network that can reach it (port 8080 is the default)
  api_secret_key=<64 hex>  api_auth_key=<64 hex>        Remootio: the app's Websocket API screen
  device=<device id>                     Ryobi: the opener's "varName" in the Ryobi cloud (the account is [ryobi] user= / password=)
  lat=  lon=  radius_m=22.86             where it is and how close before it acts (22.86 m = 75 ft); no lat/lon = by hand only
  close_on_exit=1  auto=1  delay_s=0  cooldown_s=300    close when driving away / automatic at all / wait before acting / quiet time after acting
Which of the two Remootio keys encrypts the challenge and which signs the frames is documented two ways in Remootio's spec (a real Multiconnect: the secret key encrypts the challenge,
the auth key signs), so both assignments are tried in turn (a device that gets the wrong one just answers with an error or closes the session). The one that worked is reported as "keys".

Ryobi openers go through the TiwiConnect cloud. `open` / `close` only move a door that is closed / open, never one that is moving. The cloud has no online flag, so an opener that dropped
off the network is only noticed when a command gets no acknowledgement and the door does not move within ~12 s (reported as a failure).

Geofence (watch): a door with lat and lon is opened when the truck ENTERS (or drives across) its circle, judged on the truck's GPS fixes, which the bridge sends over the door socket ("fix<TAB>lat<TAB>lon", one per
~0.5 s while the position is fresh, whatever the telemetry settings: so a segment between two fixes is tested, not only the fixes). It only fires after a fix OUTSIDE the circle (a truck parked inside never opens it), then plays a chime on the truck
speakers (`door <id> <s> opening|closing <label>` on the bridge's control FIFO) and acts at once. With delay_s=N it waits N seconds first, and with door_prompt=1 in aa-bridge.conf the
truck screen shows "Opening <label> in N s" with a Cancel button (the bridge sends "cancel <id>" over the door socket); the default is to cancel IN ADVANCE with the widget's Skip button (below).
Acted on or skipped, it stays quiet for cooldown_s. With close_on_exit=1 it is also CLOSED when the truck drives out of the circle again (for openers that do not close themselves). A failed
open or close (no network) is retried on the next fix, while the truck is inside / within three radii (at least 50 m). auto=0 turns the automatic part off for that door.
The truck screen's combined Energy + Radio pane (and a strip along the bottom of its window) shows the NEAREST door with one button: while the truck has a fix less than 90 s old, watch pushes
its id, label, state and distance to the bridge over the door socket (/run/aa-bridge/door.sock: the bridge listens, watch connects and reconnects; /run is a tmpfs, so the socket is gone after any
power loss) whenever they change and every 5 s (the state is re-read every 10 s), and only while the truck is within TWICE that door's radius; farther away
it sends "near" alone and so there is no widget. Driving, the button is Skip: "skip <id>" / "unskip <id>" from the bridge cancels the next AUTOMATIC action of the door in advance (rain:
you do not want the door open); the pushed auto field says what is pending (open / close / skipped), and a skip ends when the truck is more than 2.2 radii away again. Stopped, the
button is Open / Close ("open <id>" / "close <id>"), done at once with the chime. Only doors with lat / lon are considered.
Tests redirect: AA_DOOR_CONF AA_DOOR_FIFO AA_DOOR_SOCKET.
Keys are never printed or logged. Needs python3-cryptography.
"""
import base64, hashlib, hmac, json, math, os, socket, ssl, struct, sys, threading, time, urllib.error, urllib.parse, urllib.request

CONF = os.environ.get("AA_DOOR_CONF", "/etc/aa-bridge/door.conf")
DEADLINE_S = 10.0
RYOBI = os.environ.get("AA_RYOBI_BASE", "https://tti.tiwiconnect.com")   # tests point this at a fake (http:// -> ws://)
FIFO = os.environ.get("AA_DOOR_FIFO", "/run/aa-bridge/control")
SOCKET = os.environ.get("AA_DOOR_SOCKET", "/run/aa-bridge/door.sock")   # the bridge listens here (a tmpfs path: gone after a power loss); see Link


def slug(label, taken):
    """The internal id of a door: its label in lower case with every run of other characters as one "_" (at most 24 characters: it goes through the bridge's control FIFO), made unique."""
    base = "_".join("".join(ch if ch.isalnum() else " " for ch in label.lower()).split())[:24].strip("_") or "door"
    i, d = 2, base
    while d in taken:
        d = "%s_%d" % (base[:22], i); i += 1
    return d


def readconf(path):
    """door.conf: [ryobi] (the account) and one [door <Label>] section per opener, plain keys inside. Returns the flat dict the rest of the script works on:
    ryobi_user ... and <id>_type, <id>_lat, <id>_label ... where <id> = slug(<Label>)."""
    out = {}; cur = None; ids = []
    for n, line in enumerate(open(path), 1):
        line = line.strip()
        if not line or line.startswith("#"): continue
        if line.startswith("[") and line.endswith("]"):
            kind, _, label = line[1:-1].strip().partition(" "); kind = kind.lower(); label = label.strip()
            if kind == "ryobi" and not label: cur = "ryobi"
            elif kind == "door" and label:
                cur = slug(label, ids); ids.append(cur); out[cur + "_label"] = label
            else: raise ValueError("%s line %d: unknown section [%s] (use [ryobi] or [door <Label>])" % (path, n, line[1:-1]))
            continue
        k, eq, v = line.partition("=")
        if eq and cur is None: raise ValueError("%s line %d: %s is outside any section (start with [ryobi] or [door <Label>])" % (path, n, k.strip()))
        if eq: out.setdefault(cur + "_" + k.strip(), v.strip())
    return out


def find_door(conf, name):
    """A door given on the command line: its id, or its label (any case)."""
    ids = {k[:-4] for k in conf if k.endswith("_lat")} | {k[:-5] for k in conf if k.endswith("_type")} | {k[:-5] for k in conf if k.endswith("_host")}
    if name in ids: return name
    for d in ids:
        if conf.get(d + "_label", "").lower() == name.lower(): return d
    return name


# ---- minimal WebSocket client (RFC 6455, text frames only: all this API uses) ----
class WS:
    def __init__(self, host, port, deadline, path="/", tls=False):
        self.deadline = deadline
        self.s = socket.create_connection((host, port), timeout=self._left())
        if tls:
            self.s = ssl.create_default_context().wrap_socket(self.s, server_hostname=host)    # verification stays on
        key = base64.b64encode(os.urandom(16)).decode()
        self.s.sendall(("GET %s HTTP/1.1\r\nHost: %s:%d\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Key: %s\r\nSec-WebSocket-Version: 13\r\n\r\n" % (path, host, port, key)).encode())
        head = b""
        while b"\r\n\r\n" not in head:
            head += self._recv(1)
        want = base64.b64encode(hashlib.sha1((key + "258EAFA5-E914-47DA-95CA-C5AB0DC85B11").encode()).digest()).decode()
        if not head.startswith(b"HTTP/1.1 101") or want.lower() not in head.decode("latin1").lower():
            raise IOError("websocket upgrade refused")

    def _left(self):
        t = self.deadline - time.monotonic()
        if t <= 0:
            raise TimeoutError("timed out")
        return t

    def _recv(self, n):
        buf = b""
        while len(buf) < n:
            self.s.settimeout(self._left())
            c = self.s.recv(n - len(buf))
            if not c:
                raise IOError("connection closed")
            buf += c
        return buf

    def _send(self, op, payload):
        n = len(payload)
        hdr = bytes([0x80 | op]) + (bytes([0x80 | n]) if n < 126 else bytes([0x80 | 126]) + struct.pack(">H", n) if n < 65536 else bytes([0x80 | 127]) + struct.pack(">Q", n))
        mask = os.urandom(4)
        self.s.settimeout(self._left())
        self.s.sendall(hdr + mask + bytes(b ^ mask[i % 4] for i, b in enumerate(payload)))

    def send(self, text):
        self._send(1, text.encode())

    def recv(self):
        """The next text message (control frames are answered / skipped)."""
        msg = b""
        while True:
            b0, b1 = self._recv(2)
            n = b1 & 0x7F
            if n == 126:
                n = struct.unpack(">H", self._recv(2))[0]
            elif n == 127:
                n = struct.unpack(">Q", self._recv(8))[0]
            data = self._recv(n)                     # the server never masks
            op = b0 & 0x0F
            if op == 9:
                self._send(10, data)
            elif op == 8:
                raise IOError("closed by the device")
            elif op in (1, 0):
                msg += data
                if b0 & 0x80:
                    return msg.decode("latin1")

    def close(self):
        try:
            self._send(8, b"")
        except Exception:
            pass
        self.s.close()


# ---- Remootio API v3 frames: AES-CBC + PKCS7, HMAC-SHA256 over the JSON of "data" ----
def _aes(key, iv, data, encrypt):
    from cryptography.hazmat.primitives import padding
    from cryptography.hazmat.primitives.ciphers import Cipher, algorithms, modes
    c = Cipher(algorithms.AES(key), modes.CBC(iv))
    if encrypt:
        p = padding.PKCS7(128).padder(); e = c.encryptor()
        return e.update(p.update(data) + p.finalize()) + e.finalize()
    d = c.decryptor(); u = padding.PKCS7(128).unpadder()
    return u.update(d.update(data) + d.finalize()) + u.finalize()


def seal(obj, aes_key, mac_key):
    iv = os.urandom(16)
    data = json.dumps({"iv": base64.b64encode(iv).decode(), "payload": base64.b64encode(_aes(aes_key, iv, json.dumps(obj, separators=(",", ":")).encode("latin1"), True)).decode()}, separators=(",", ":"))
    mac = base64.b64encode(hmac.new(mac_key, data.encode(), hashlib.sha256).digest()).decode()
    return '{"type":"ENCRYPTED","data":%s,"mac":"%s"}' % (data, mac)


def unseal(text, aes_key, mac_key):
    f = json.loads(text)
    if f.get("type") != "ENCRYPTED":
        raise IOError("device said: %s" % (f.get("errorMessage") or f.get("type")))
    data = json.dumps(f["data"], separators=(",", ":"))
    if not hmac.compare_digest(base64.b64decode(f["mac"]), hmac.new(mac_key, data.encode(), hashlib.sha256).digest()):
        raise IOError("bad MAC")
    return json.loads(_aes(aes_key, base64.b64decode(f["data"]["iv"]), base64.b64decode(f["data"]["payload"]), False).decode("latin1"))


class Session:
    def __init__(self, host, port, aes0, mac_key, deadline):
        self.ws = WS(host, port, deadline)
        self.mac = mac_key
        try:
            self.ws.send('{"type":"AUTH"}')
            ch = unseal(self.ws.recv(), aes0, mac_key)
            if ch.get("type") != "CHALLENGE":
                raise IOError("no challenge")
            self.key = base64.b64decode(ch["challenge"]["sessionKey"])
            self.last = int(ch["challenge"]["initialActionId"])
        except Exception:
            self.ws.close()                                # the device serves one connection at a time: a failed try must let go of it
            raise

    def act(self, kind):
        self.last = (self.last + 1) % 0x7FFFFFFF           # exactly +1 per action or the device drops the session
        self.ws.send(seal({"action": {"type": kind, "id": self.last}}, self.key, self.mac))
        while True:                                        # events (state changes) may arrive first
            m = unseal(self.ws.recv(), self.key, self.mac)
            r = m.get("response")
            if r and r.get("id") == self.last:
                return r


# ---- Ryobi garage door openers (TiwiConnect cloud): HTTPS login / state, secure WebSocket for the open / close command ----
RYOBI_STATES = {"0": "closed", "1": "open", "2": "closing", "3": "opening", "4": "fault"}


def _ryobi_url(path, query=None):
    return RYOBI + "/" + path + (("?" + urllib.parse.urlencode(query)) if query else "")


def _ryobi_json(req):
    try:
        return json.load(urllib.request.urlopen(req, timeout=max(1.0, DEADLINE_S)))
    except urllib.error.HTTPError as e:
        raise IOError("Ryobi cloud said HTTP %d" % e.code)


def run_ryobi(conf, door, action):
    user, pw, dev = conf.get("ryobi_user"), conf.get("ryobi_password"), conf.get(door + "_device")
    if not (user and pw and dev):
        raise SystemExit("door.conf: [ryobi] needs user and password, and the [door] section of %s needs device" % door)
    cred = {"username": user, "password": pw}
    d = _ryobi_json(_ryobi_url("api/devices/" + dev, cred))["result"][0]
    mods = d.get("deviceTypeMap") or {}
    key = next((k for k in mods if k.startswith("garageDoor_")), None)
    if not key:
        raise IOError("device %s has no garage door module" % dev)
    port = int(key.split("_")[1])
    seen = (mods.get("masterUnit", {}).get("at", {}).get("lastSeen") or {}).get("value")
    age = time.time() - int(seen) / 1000.0 if seen else None
    state = RYOBI_STATES.get(str((mods[key]["at"].get("doorState") or {}).get("value")), "fault")
    out = {"ok": True, "door": door, "action": action, "state": state, "triggered": False, "keys": "ryobi", "connected_s": None if age is None else int(age)}   # lastSeen is when the opener last CONNECTED to the cloud, not a heartbeat: no use as an online test
    want = {"open": "closed", "close": "open"}.get(action)     # only move it when it is in the state the command makes sense for; trigger has no such check
    if action == "query" or (want and state != want):
        return out
    if action == "trigger" or want:
        ack = _ryobi_command(user, cred, dev, port, 0 if action == "close" else 1)
        out["triggered"] = ack is not False
        if ack is False:
            out.update(ok=False, error="the opener's cloud refused the command")
        elif ack is None:                                    # the cloud often sends no ack at all: judge by what the door does (first change of state, up to ~12 s)
            end = time.monotonic() + 12
            while time.monotonic() < end and out["state"] == state:
                time.sleep(2)
                try:
                    now = _ryobi_json(_ryobi_url("api/devices/" + dev, cred))["result"][0]["deviceTypeMap"][key]["at"].get("doorState") or {}
                    out["state"] = RYOBI_STATES.get(str(now.get("value")), "fault")
                except (OSError, KeyError, ValueError, IndexError):
                    pass
            if out["state"] == state:
                out.update(ok=False, error="no acknowledgement and the door did not move")
    return out


def _ryobi_command(user, cred, dev, port, value):
    j = _ryobi_json(urllib.request.Request(_ryobi_url("api/login"), urllib.parse.urlencode(cred).encode()))
    api_key = j["result"]["metaData"]["wskAuthAttempts"][0]["apiKey"]
    u = urllib.parse.urlparse(RYOBI); tls = u.scheme == "https"
    ws = WS(u.hostname, u.port or (443 if tls else 80), time.monotonic() + DEADLINE_S, "/api/wsrpc", tls)
    try:
        ws.send(json.dumps({"jsonrpc": "2.0", "id": 3, "method": "srvWebSocketAuth", "params": {"varName": user, "apiKey": api_key}}))
        while True:
            m = json.loads(ws.recv())
            if m.get("method") == "authorizedWebSocket":
                if not (m.get("params") or {}).get("authorized"): raise IOError("Ryobi websocket login refused")
                break
        ws.send(json.dumps({"jsonrpc": "2.0", "method": "gdoModuleCommand", "params": {"msgType": 16, "moduleType": 5, "portId": port, "moduleMsg": {"doorCommand": value}, "topic": dev}}))
        ws.deadline = time.monotonic() + 3                   # the ack carries no id (and a real cloud often sends none): wait briefly for the first result
        try:
            while True:
                r = json.loads(ws.recv()).get("result")
                if isinstance(r, dict) and "result" in r:
                    return r["result"] == "OK"
        except (TimeoutError, socket.timeout):
            return None                                      # sent, not acknowledged: the caller checks the door
    finally:
        ws.close()


DEV_LOCK = threading.Lock()                                  # the openers take one connection at a time: the automatic action, the button and the state refresh take turns
WIDGET_DEFAULT = "1"                                          # door_widget=0 in door.conf stops the nearest-door status for the truck screen (and its state polling)


def run(conf, door, action):
    with DEV_LOCK:
        return _run(conf, door, action)


def _run(conf, door, action):
    if conf.get(door + "_type") == "ryobi":
        return run_ryobi(conf, door, action)
    host = conf.get(door + "_host"); sec = conf.get(door + "_api_secret_key"); auth = conf.get(door + "_api_auth_key")
    if not (host and sec and auth):
        raise SystemExit("door.conf: the [door] section of %s needs host, api_secret_key and api_auth_key" % door)
    port = int(conf.get(door + "_port", "8080"))
    deadline = time.monotonic() + DEADLINE_S
    last = None
    for name, aes0, mac in (("secret-key encrypts the challenge", sec, auth), ("auth-key encrypts the challenge", auth, sec)):   # the first is what a real Multiconnect uses (checked on the device)
        try:
            s = Session(host, port, bytes.fromhex(aes0), bytes.fromhex(mac), deadline)
        except (IOError, ValueError, KeyError) as e:
            last = e; continue                             # wrong assignment: the device answers with an ERROR or closes
        try:
            q = s.act("QUERY")
            out = {"ok": bool(q.get("success")), "door": door, "action": action, "state": q.get("state"), "triggered": False, "keys": name}
            if q.get("success") and action != "query":
                r = s.act(action.upper())
                out.update(ok=bool(r.get("success")), triggered=bool(r.get("relayTriggered")), error=r.get("errorCode") or None)
            elif not q.get("success"):
                out["error"] = q.get("errorCode") or None
            return out
        finally:
            s.ws.close()
    raise IOError("could not authenticate (%s)" % last)


class Fence:
    """Enter / leave detector on a stream of fixes. feed() returns "open" (the truck drove into the circle), "close" (it drove out again; only with close_on_exit) or None.
    Entering only counts after a fix OUTSIDE, leaving only after a fix INSIDE (a truck that starts inside never opens it; one that starts outside never closes it).
    done(event, now) starts that event's quiet time; a failed attempt stays armed and is retried on the next fix (leaving: only within 3 radii or 50 m, whichever is more, then it gives up)."""
    def __init__(self, lat, lon, radius_m, cooldown_s, close_on_exit=False):
        self.lat, self.lon, self.r, self.cool, self.close_on_exit = lat, lon, radius_m, cooldown_s, close_on_exit
        self.prev = None; self.armed = False; self.exit_armed = False; self.quiet_until = {"open": 0.0, "close": 0.0}
        self.exit_limit = max(3 * radius_m, 50.0)           # a close is tried out to here: a tight circle (6 m) with fixes 0.5 s apart (2.5 m at driveway speed, more after a dropout) must not step over it

    def _xy(self, lat, lon):                                # metres east / north of the door (flat earth: fine over a few hundred metres)
        return ((lon - self.lon) * 111320.0 * math.cos(math.radians(self.lat)), (lat - self.lat) * 110574.0)

    @staticmethod
    def _seg_dist(a, b):                                    # distance from the origin to the segment a-b
        dx, dy = b[0] - a[0], b[1] - a[1]; n = dx * dx + dy * dy
        t = 0.0 if n == 0 else max(0.0, min(1.0, -(a[0] * dx + a[1] * dy) / n))
        return math.hypot(a[0] + t * dx, a[1] + t * dy)

    def feed(self, lat, lon, now):
        cur = self._xy(lat, lon); d = math.hypot(*cur); inside = d <= self.r
        near = inside or (self.prev is not None and self._seg_dist(self.prev, cur) <= self.r)
        ev = None
        if self.armed and near and now >= self.quiet_until["open"]:
            ev = "open"
        elif self.close_on_exit and self.exit_armed and not inside and d <= self.exit_limit and now >= self.quiet_until["close"]:
            ev = "close"
        if not inside: self.armed = True                    # seen outside: the next entry counts
        else: self.exit_armed = True                        # seen inside: the next exit counts
        self.prev = cur
        return ev

    def done(self, ev, now, cool=None):                     # cool: the quiet time after it (default: the door's cooldown; a skipped action leaves none)
        if ev == "open": self.armed = False
        else: self.exit_armed = False
        self.quiet_until[ev] = now + (self.cool if cool is None else cool)


class Link:
    """The connection to the bridge. A reader thread connects to the bridge's socket (and again, every second, whenever it drops: the bridge may not be up yet, or restarts), and puts the
    lines the bridge sends - "skip|unskip|open|close <door>" from the pane's buttons, "cancel <door>" from the prompt's Cancel - in an inbox. update() pushes the state line ("near", or
    "near<TAB>id<TAB>label<TAB>state<TAB>auto<TAB>dist_m") when it changes and at least every 5 s (the bridge takes 20 s of silence as a service that is gone), and again after a reconnect."""
    def __init__(self, path):
        self.path = path; self.cv = threading.Condition(); self.inbox = []; self.lock = threading.Lock(); self.s = None; self.want = None; self.sent = None; self.sent_at = 0.0
        threading.Thread(target=self._run, daemon=True).start()

    def _run(self):
        while True:
            s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
            try: s.connect(self.path)
            except OSError:
                s.close(); time.sleep(1); continue
            with self.lock: self.s = s; self.sent = None; self._flush()
            buf = b""
            try:
                while True:
                    d = s.recv(4096)
                    if not d: break
                    buf += d
                    while b"\n" in buf:
                        line, buf = buf.split(b"\n", 1)
                        with self.cv: self.inbox.append(line.decode("utf-8", "replace").strip()); self.cv.notify_all()
                    if len(buf) > 4096: break                         # no newline in 4 kB: not the bridge
            except OSError:
                pass
            with self.lock: self.s = None
            s.close(); time.sleep(1)

    def _flush(self):                                                # caller holds self.lock
        if self.s is None or self.want is None: return
        if self.want == self.sent and time.monotonic() - self.sent_at < 5: return
        try: self.s.sendall((self.want + "\n").encode()); self.sent = self.want; self.sent_at = time.monotonic()
        except OSError: pass                                         # the reader sees the break and reconnects

    def update(self, line):
        with self.lock: self.want = line; self._flush()

    def take(self):
        with self.cv: out, self.inbox = self.inbox, []
        return out

    def wait(self, timeout):                                         # sleep until the bridge sends something (or nudge()), at most timeout
        with self.cv:
            if not self.inbox: self.cv.wait(timeout)

    def nudge(self):                                                 # wake whoever is in wait(): something new to report
        with self.cv: self.cv.notify_all()

    def cancelled(self, door, timeout):                              # True as soon as the bridge says "cancel <door>" (within timeout); other lines stay for take()
        end = time.monotonic() + timeout
        with self.cv:
            while True:
                if "cancel " + door in self.inbox: self.inbox.remove("cancel " + door); return True
                left = end - time.monotonic()
                if left <= 0: return False
                self.cv.wait(left)

    def forget_cancels(self, door):
        with self.cv: self.inbox = [l for l in self.inbox if l != "cancel " + door]


LINK = None                                                          # set by watch(); one-shot commands have no bridge to talk to


def prompt(door, delay, verb="opening", label=""):
    """Show the countdown on the truck screen and wait it out; False if the driver cancelled. No bridge / no screen: nobody can cancel, so it just waits."""
    if LINK: LINK.forget_cancels(door)
    try:
        fd = os.open(FIFO, os.O_WRONLY | os.O_NONBLOCK)
        try: os.write(fd, ("door %s %d %s%s\n" % (door, delay, verb, (" " + label.replace("\n", " ")) if label else "")).encode())
        finally: os.close(fd)
    except OSError:
        pass
    end = time.monotonic() + max(0, delay)               # delay 0 (the default): chime and go, nothing to wait for; the driver cancels in advance with the widget's Skip button
    while True:
        left = end - time.monotonic()
        if left <= 0: return True
        if LINK:
            if LINK.cancelled(door, min(left, 1.0)): return False
        else: time.sleep(min(left, 0.2))


def dist_m(lat1, lon1, lat2, lon2):
    return math.hypot((lon2 - lon1) * 111320.0 * math.cos(math.radians(lat1)), (lat2 - lat1) * 110574.0)


class Watcher:
    def __init__(self, conf):
        self.conf = conf; self.doors = {}
        self.spots = {k[:-4]: (float(conf[k]), float(conf[k[:-4] + "_lon"]), float(conf.get(k[:-4] + "_radius_m", "22.86"))) for k in conf if k.endswith("_lat") and conf.get(k[:-4] + "_lon")}   # every door we know the place of, and its activation radius
        self.skip = set()                                   # doors whose NEXT automatic action the driver cancelled in advance (the widget's Skip button)
        self.shown = None; self.pos = None; self.pos_t = 0.0; self.states = {}; self.refreshing = set(); self.manual = set()
        for k in conf:
            if k.endswith("_lat") and conf.get(k[:-4] + "_lon") and conf.get(k[:-4] + "_auto", "1") != "0":
                d = k[:-4]
                self.doors[d] = (Fence(float(conf[k]), float(conf[d + "_lon"]), float(conf.get(d + "_radius_m", "22.86")), float(conf.get(d + "_cooldown_s", "300")), conf.get(d + "_close_on_exit", "0") == "1"), int(conf.get(d + "_delay_s", "0")))

    def poll(self):
        """Act on what the bridge sent since the last call: position fixes (the geofences; returns after any countdown / open attempt) and the pane's requests; then report what the screen shows."""
        fixes, reqs = [], []
        for line in (LINK.take() if LINK else []):
            f = line.split("\t")
            if f[0] == "fix" and len(f) == 3:
                try: fixes.append((float(f[1]), float(f[2])))
                except ValueError: pass
            else: reqs.append(line)
        self._scan(fixes)
        self.housekeeping(reqs)

    def _scan(self, rows):
        """The truck's fixes (lat, lon) since the last call, oldest first: feed the geofences."""
        for i, (lat, lon) in enumerate(rows):
            if lat is None or lon is None: continue
            self.pos = (lat, lon); self.pos_t = time.time()
            now = time.time(); last = i == len(rows) - 1
            for d, (fence, delay) in self.doors.items():
                ev = fence.feed(lat, lon, now)
                if not (ev and last): continue                                              # act on the newest fix only (a fix is live: the bridge sends it as it arrives)
                if d in self.skip:                                                          # cancelled in advance (rain ...): this one is not done, the next is
                    print("[Door] %s: %s SKIPPED (cancelled in advance by the driver)" % (d, ev), flush=True); self.skip.discard(d); fence.done(ev, now, 0); continue
                print("[Door] %s: %s the circle (fix %.6f,%.6f) -> %s" % (d, "entering" if ev == "open" else "leaving", lat, lon, ev), flush=True)
                try: st = run(self.conf, d, "query")
                except (OSError, ValueError, KeyError, TimeoutError) as e: st = {"ok": False, "error": str(e)}
                state = st.get("state") if st.get("ok") else None
                if state == ("open" if ev == "open" else "closed"):                          # already where we want it: nothing to do, nothing to show (unlike an RF remote, which sends blindly)
                    print("[Door] %s: already %s: leaving it" % (d, state), flush=True); fence.done(ev, now); continue
                if state != ("closed" if ev == "open" else "open"):                          # unreadable / moving / fault / no sensor: nothing sensible to command; the next fix looks again
                    print("[Door] %s: state is %s: not %s" % (d, state or st.get("error"), ev), flush=True); continue
                if not prompt(d, delay, "opening" if ev == "open" else "closing", self.conf.get(d + "_label", "")):
                    print("[Door] %s: %s CANCELLED by the driver" % (d, ev), flush=True); fence.done(ev, now); continue
                try: out = run(self.conf, d, ev)
                except (OSError, ValueError, KeyError, TimeoutError) as e: out = {"ok": False, "error": str(e)}
                print("[Door] %s: %s -> %s" % (d, ev, json.dumps({k: v for k, v in out.items() if k != "keys"})), flush=True)
                if out.get("ok"):
                    fence.done(ev, time.time())                                             # else: stays armed, retried on the next fix
                    self.states[d] = ("opening" if ev == "open" else "closing", time.time() - 11)  # the widget shows it moving for a moment, and the real state is read again at the next poll


    # ---- the nearest door for the truck screen ----
    def nearest(self):
        """The nearest door that is within TWICE its own activation radius (the widget only appears when you are about to be at a door, not a mile away); one already showing
        stays until 2.2 radii, so the widget does not flicker at the edge."""
        self.shown_prev = self.shown; best = None
        if self.pos and time.time() - self.pos_t <= 90:
            for d, (la, lo, r) in self.spots.items():
                dist = dist_m(self.pos[0], self.pos[1], la, lo)
                if dist <= r * (2.2 if d == self.shown else 2.0) and (best is None or dist < best[1]): best = (d, dist)
        self.shown = best[0] if best else None
        return best

    def auto_pending(self, d, dist, st):
        """What the automatic part is about to do for this door: "open" (closed, truck approaching), "close" (open, truck inside and will leave), "skipped" (the driver cancelled it), or ""."""
        if d in self.skip: return "skipped"
        if d not in self.doors: return ""
        f = self.doors[d][0]
        if f.armed and dist > f.r and st == "closed": return "open"
        if f.close_on_exit and f.exit_armed and dist <= f.r and st == "open": return "close"
        return ""

    def _read_state(self, d):
        try: st = run(self.conf, d, "query").get("state")
        except (OSError, ValueError, KeyError, TimeoutError): st = None
        self.states[d] = (st if st in ("open", "closed", "opening", "closing") else "unknown", time.time())
        self.refreshing.discard(d)
        if LINK: LINK.nudge()                                  # the new state goes to the screen now, not at the next tick

    def _manual(self, d, action):
        try:
            verb = "opening" if action == "open" else "closing"
            self.states[d] = (verb, time.time())
            if LINK: LINK.nudge()
            if not prompt(d, int(self.conf.get(d + "_delay_s", "0")), verb, self.conf.get(d + "_label", "")):
                print("[Door] %s: %s CANCELLED by the driver" % (d, action), flush=True)
            else:
                try: out = run(self.conf, d, action)
                except (OSError, ValueError, KeyError, TimeoutError) as e: out = {"ok": False, "error": str(e)}
                print("[Door] %s: %s (button) -> %s" % (d, action, json.dumps({k: v for k, v in out.items() if k != "keys"})), flush=True)
                time.sleep(4)
            self._read_state(d)
        finally:
            self.manual.discard(d)

    def housekeeping(self, reqs=()):
        """The bridge's requests (the pane's buttons), then the state of the nearest door, pushed to the bridge. Runs once a second and whenever the bridge sends something."""
        if self.conf.get("door_widget", WIDGET_DEFAULT) != "1" or not LINK: return
        for line in reqs:
            req = line.split()
            if len(req) == 2 and req[1] in self.doors and req[0] in ("skip", "unskip"):
                (self.skip.add if req[0] == "skip" else self.skip.discard)(req[1]); print("[Door] %s: automatic action %s by the driver" % (req[1], "CANCELLED in advance" if req[0] == "skip" else "re-enabled"), flush=True)
            elif len(req) == 2 and req[1] in self.spots and req[0] in ("open", "close") and req[1] not in self.manual:
                self.manual.add(req[1]); threading.Thread(target=self._manual, args=(req[1], req[0]), daemon=True).start()
        if self.pos:                                                                 # a skip lasts for one visit: it ends once the truck is clear of the door again
            for d, (la, lo, r) in self.spots.items():
                if d in self.skip and dist_m(self.pos[0], self.pos[1], la, lo) > r * 2.2: self.skip.discard(d)
        n = self.nearest()
        if not n:
            LINK.update("near"); return
        d, dist = n
        st, t = self.states.get(d, ("unknown", 0.0))
        if time.time() - t > 10 and d not in self.refreshing and d not in self.manual:
            self.refreshing.add(d); threading.Thread(target=self._read_state, args=(d,), daemon=True).start()
        label = self.conf.get(d + "_label", d.replace("_", " ")).replace("\n", " ").replace("\t", " ")
        LINK.update("near\t%s\t%s\t%s\t%s\t%.1f" % (d, label, st, self.auto_pending(d, dist, st), dist))


def watch(conf):
    w = Watcher(conf)
    print("[Door] watching: %s" % (", ".join(sorted(w.doors)) or "nothing (no door has _lat / _lon)"), flush=True)
    global LINK
    LINK = Link(SOCKET)
    while True:
        w.poll(); LINK.wait(1.0)


def main(argv):
    if len(argv) == 2 and argv[1] == "watch":
        try: watch(readconf(CONF))
        except KeyboardInterrupt: pass
        return 0
    if len(argv) != 3 or argv[2] not in ("query", "open", "close", "trigger"):
        print(__doc__.split("\n\n")[0], file=sys.stderr); return 2
    try:
        conf = readconf(CONF); out = run(conf, find_door(conf, argv[1]), argv[2])
    except (OSError, ValueError, KeyError, TimeoutError) as e:
        print(json.dumps({"ok": False, "door": argv[1], "action": argv[2], "error": str(e)})); return 1
    print(json.dumps(out)); return 0 if out["ok"] else 1


if __name__ == "__main__":
    sys.exit(main(sys.argv))
