#!/usr/bin/env python3
"""aa-bridge-upload -- send the queued trip and charge records (trips.db) to the user's server. Separate from the bridge on purpose: the bridge has no network code,
the Pi is powered off with the truck at any moment, and an upload that fails must never touch Android Auto.

Runs from a systemd timer and from the NetworkManager dispatcher (when the USB Wi-Fi adapter connects). It does nothing unless ALL of these hold:
  * /etc/aa-bridge/telemetry.conf exists, has url= and token=, and does not say pause=1
  * the adapter (iface=, default wlan1) is connected to an SSID listed in ssids= (an allowlist: empty/missing means "never")
  * no Android Auto session is running (the phone is connected), unless upload_during_session=1
Per record (trips.db rows with up=0, oldest first): POST <url>/v1/ingest with Authorization: Bearer <token> and Idempotency-Key: <the record id>.
  2xx or 409 (already stored) -> up=1 (the GPS track stays: the truck screen's trip map needs it).  400 or 422 (the server says THIS document is bad) -> up=2 (kept, never retried) and carry on.
  Anything else (401, 404, 5xx, redirects, no network, TLS failure ...) -> keep every file and stop; the next timer run retries.
  A wrong URL or token therefore never strands data. TLS verification is never disabled, redirects are never followed (the token would go along).
The URL must be https:// (plain http only for 127.0.0.1/localhost/::1, for testing). The token is never logged.

"aa-bridge-upload live" is the position sender (run by aa-bridge-live.service, a loop): every 10 s it sends the rows of the `points` table (one position per 5 s, written by the
bridge only while telemetry.conf has live_url=) to a Traccar server using its OsmAnd protocol (an HTTP POST of id, lat, lon, timestamp, speed in knots, bearing, altitude, batt = the truck's battery %,
plus kwh as an attribute). Same gates as above (allowlisted SSID, https, pause=1, include_track=0), except that it also runs during a phone session: that is the point of it.
telemetry.conf: live_url= (the OsmAnd endpoint, https) and live_id= (the Traccar device identifier: the only secret that protocol has, keep it long and random).
The connection is kept open between positions (a new TLS handshake every 5 s costs mobile data) but never trusted: short timeouts, dropped after 30 s idle and whenever the
SSID changes (a handoff kills it silently), and a request that fails on a REUSED connection is retried once on a fresh one.
A row is deleted once the server answered 2xx; any other answer keeps it and stops (retry in 10 s). The Pi has no clock battery: a row's wall time is the one the bridge stored,
or (same boot, clock now set) derived from its monotonic time; a row from an earlier boot with no wall time cannot be dated and is dropped.
Tests redirect paths and nmcli: AA_TELEMETRY_CONF AA_MAIN_CONF AA_DB AA_STATUS_FILE AA_LOG AA_NMCLI (and AA_BOOT_ID AA_NOW AA_MONO for the live mode).
"""
import http.client, json, os, sqlite3, ssl, subprocess, sys, time, urllib.error, urllib.parse, urllib.request

CONF = os.environ.get("AA_TELEMETRY_CONF", "/etc/aa-bridge/telemetry.conf")
MAIN_CONF = os.environ.get("AA_MAIN_CONF", "/etc/aa-bridge/aa-bridge.conf")
HOLD_S = 14400
STATUS = os.environ.get("AA_STATUS_FILE", "/run/aa-bridge/status.json")
LOG = os.environ.get("AA_LOG", "/var/log/aa-bridge-upload.log")
NMCLI = os.environ.get("AA_NMCLI", "nmcli")
LOOPBACK = {"127.0.0.1", "localhost", "::1"}


def log(msg):
    try:
        with open(LOG, "a") as f:
            f.write("%s %s\n" % (time.strftime("%F %T"), msg))
    except OSError:
        pass


def readconf(path):
    out = {}
    try:
        for line in open(path):
            k, eq, v = line.strip().partition("=")
            if eq and not k.lstrip().startswith("#"):
                out.setdefault(k.strip(), v.strip())
    except OSError:
        pass
    return out


def nm(*args):
    try:
        return subprocess.run([NMCLI, *args], capture_output=True, text=True, timeout=10).stdout
    except (OSError, subprocess.SubprocessError):
        return ""


def current_ssid(iface):
    for line in nm("-t", "-f", "DEVICE,STATE,CONNECTION", "device").splitlines():
        dev, _, rest = line.partition(":")
        state, _, conn = rest.partition(":")
        if dev == iface:
            if state != "connected":
                return None
            out = nm("-g", "802-11-wireless.ssid", "connection", "show", conn.replace("\\:", ":").replace("\\\\", "\\")).splitlines()
            return out[0] if out else ""
    return None


def phone_connected():
    try:
        return json.load(open(STATUS)).get("phone") is True
    except (OSError, ValueError, AttributeError):
        return False


class NoRedirect(urllib.request.HTTPRedirectHandler):
    def redirect_request(self, *a, **k):
        return None


COMMON = ["coverage", "soc_start", "soc_end", "kwh_remaining_start", "kwh_remaining_end", "odo_start_km", "odo_end_km", "t_ext_start_c", "t_ext_end_c"]
FIELDS = {"trip": COMMON + ["distance_km", "kwh_out", "kwh_regen", "max_kph", "t_pack_max_c", "track_points"],
          "charge": COMMON + ["kwh_pack", "kwh_by_counter", "peak_kw", "avg_kw", "charge_s", "precond_s", "soc_target", "evse_v_avg", "evse_a_max", "t_pack_start_c", "t_pack_end_c"]}


def document(db, r, device, with_track):
    """The protocol-v1 JSON for one trips.db row. SI units; NULL (unknown) stays null, never a made-up number."""
    data = {k: r[k] for k in FIELDS[r["kind"]]}
    if r["kind"] == "trip" and with_track:
        pts = db.execute("SELECT t_s,lat,lon,alt_m,kph,heading FROM track WHERE seq=? ORDER BY i", (r["seq"],)).fetchall()
        if pts:
            data["track"] = {"columns": ["t_s", "lat", "lon", "alt_m", "kph", "heading"],
                             "points": [[p[0], round(p[1], 7), round(p[2], 7), round(p[3], 1), round(p[4], 1), round(p[5])] for p in pts]}
    return {"v": 1, "id": r["id"], "kind": r["kind"], "device": device, "boot_id": r["boot_id"], "seq": r["seq"], "units": "si",
            "start_mono_s": r["start_mono_ms"] // 1000, "duration_s": round((r["end_mono_ms"] - r["start_mono_ms"]) / 1000),
            "wall_start": r["wall_start"], "wall_end": r["wall_end"], "wall_est": bool(r["wall_est"]), "truncated": bool(r["flags"] & 2),
            "sign_suspect": bool(r["flags"] & 1), "flags": r["flags"], "end_reason": r["end_reason"], "data": data}


def send(opener, url, token, doc):
    """Returns the HTTP status, or None when there was no answer (network, TLS, timeout)."""
    req = urllib.request.Request(url + "/v1/ingest", data=json.dumps(doc).encode(), method="POST", headers={
        "Authorization": "Bearer " + token, "Idempotency-Key": doc["id"], "Content-Type": "application/json"})
    try:
        with opener.open(req, timeout=30) as r:
            return r.status
    except urllib.error.HTTPError as e:
        return e.code
    except (urllib.error.URLError, OSError, ValueError) as e:       # the exception text has no token: the URL is not logged with headers
        log("no answer: %s" % getattr(e, "reason", e))
        return None


def dbpath():
    return os.environ.get("AA_DB") or os.path.join(readconf(MAIN_CONF).get("trip_log_dir") or "/var/lib/aa-bridge", "trips.db")


def https_ok(url):
    u = urllib.parse.urlparse(url)
    return u.scheme == "https" or (u.scheme == "http" and u.hostname in LOOPBACK)


def wall_clock():
    return float(os.environ.get("AA_NOW") or time.time())


def boot_id():
    try:
        return os.environ.get("AA_BOOT_ID") or open("/proc/sys/kernel/random/boot_id").read().strip().replace("-", "")
    except OSError:
        return ""


def wall_of(row, boot, now_wall, now_mono):
    """Unix time of a points row, or None. The bridge stores the wall time when the clock was set; else a row of THIS boot is dated from its monotonic time once the clock is set."""
    if row["wall_s"]:
        return row["wall_s"]
    if row["boot_id"] == boot and now_wall > 1735689600:         # 2025-01-01: before that the clock is just the Pi's default
        return now_wall - (now_mono - row["mono_ms"] / 1000.0)
    return None


_last = [""]


def once(msg):
    """Log a message only when it differs from the last one (the live loop runs every 10 s)."""
    if msg != _last[0]:
        _last[0] = msg
        log(msg)


class Link:
    """One kept-open connection to the live endpoint. Aggressive on purpose: a phone hotspot hands the Pi over between towers and the old socket then dies without a FIN."""
    TIMEOUT_S, IDLE_S = 8, 30

    def __init__(self):
        self.conn, self.key, self.used, self.ssid = None, None, 0.0, None

    def close(self):
        if self.conn:
            try:
                self.conn.close()
            except OSError:
                pass
        self.conn = None

    def post(self, url, cafile, body):
        """POST and return the HTTP status (redirects are never followed). Raises OSError / HTTPException when there is no answer."""
        u = urllib.parse.urlsplit(url)
        key = (u.scheme, u.hostname, u.port, cafile)
        if self.conn and (key != self.key or time.monotonic() - self.used > self.IDLE_S):
            self.close()
        path = (u.path or "/") + ("?" + u.query if u.query else "")
        for _ in range(2):
            fresh = self.conn is None
            if fresh:
                if u.scheme == "https":
                    self.conn = http.client.HTTPSConnection(u.hostname, u.port, timeout=self.TIMEOUT_S, context=ssl.create_default_context(cafile=cafile or None))
                else:                                                   # plain http only for loopback tests (https_ok)
                    self.conn = http.client.HTTPConnection(u.hostname, u.port, timeout=self.TIMEOUT_S)
                self.key = key
            try:
                self.conn.request("POST", path, body, {"Content-Type": "application/x-www-form-urlencoded"})
                resp = self.conn.getresponse()
                resp.read()
                self.used = time.monotonic()
                if resp.will_close:
                    self.close()
                return resp.status
            except (OSError, http.client.HTTPException):
                self.close()
                if fresh:
                    raise
                # a reused connection was dead (idle timeout, handoff): try again once on a new one; the worst case is a duplicate position, which Traccar tolerates
        raise OSError("unreachable")


link = Link()


def live_pass():
    c = readconf(CONF)
    if not os.path.exists(CONF) or c.get("pause") == "1" or c.get("include_track") == "0":
        return
    url, ident, ssids = c.get("live_url", ""), c.get("live_id", ""), [s.strip() for s in c.get("ssids", "").split(",") if s.strip()]
    if not url or not ident:
        return
    if not https_ok(url):
        return once("live: refusing a non-https live_url")
    if not ssids:
        return once("live: ssids= is empty: no network is allowed")
    dbfile = dbpath()
    if not os.path.exists(dbfile):
        return
    ssid = current_ssid(c.get("iface", "wlan1"))
    if ssid is None:
        return
    if ssid not in ssids:
        return once("live: connected to '%s', not in the allowlist: not sending" % ssid)
    if ssid != link.ssid:                                           # a different network (or the first pass): whatever socket there was is dead or wrong
        link.close(); link.ssid = ssid
    db = sqlite3.connect(dbfile, timeout=30)
    db.row_factory = sqlite3.Row
    rows = db.execute("SELECT * FROM points ORDER BY seq LIMIT 200").fetchall()
    if not rows:
        return
    boot, now_w, now_m = boot_id(), wall_clock(), float(os.environ.get("AA_MONO") or time.monotonic())
    done, dropped, stopped = [], 0, ""
    for r in rows:
        ts = wall_of(r, boot, now_w, now_m)
        if ts is None:
            if r["boot_id"] != boot:
                done.append(r["seq"]); dropped += 1; continue      # an earlier boot, the clock was never set: it can never be dated
            stopped = "waiting for the clock"; break
        f = {"id": ident, "lat": "%.7f" % r["lat"], "lon": "%.7f" % r["lon"], "timestamp": str(int(ts))}
        for k, v, fmt in (("speed", None if r["kph"] is None else r["kph"] / 1.852, "%.1f"), ("bearing", r["bearing"], "%.0f"), ("altitude", r["alt_m"], "%.1f"),
                          ("batt", r["soc"], "%.1f"), ("kwh", r["kwh"], "%.2f")):
            if v is not None:
                f[k] = fmt % v
        try:
            code = link.post(url, c.get("cacert"), urllib.parse.urlencode(f).encode())
        except (OSError, http.client.HTTPException, ValueError) as e:
            stopped = "no answer: %s" % e; break
        if not 200 <= code < 300:
            stopped = "HTTP %d" % code; break
        done.append(r["seq"])
    if done:
        with db:
            db.executemany("DELETE FROM points WHERE seq = ?", [(q,) for q in done])
    if stopped or dropped:
        once("live: sent %d, dropped %d undatable%s" % (len(done) - dropped, dropped, ", stopped: " + stopped if stopped else ""))
    else:
        _last[0] = ""


def live(run_once):
    while True:
        try:
            live_pass()
        except (sqlite3.Error, OSError) as e:                       # a busy or missing database must not end the service
            once("live: %s" % e)
        if run_once:
            return
        time.sleep(10)


def main():
    if not os.path.exists(CONF):
        return                                                      # telemetry was never configured: stay silent
    c = readconf(CONF)
    if c.get("pause") == "1":
        return log("paused (pause=1)")
    url, token = c.get("url", "").rstrip("/"), c.get("token", "")
    if not url or not token:
        return log("telemetry.conf needs url= and token=")
    if not https_ok(url):
        return log("refusing to upload to a non-https url")
    ssids = [s.strip() for s in c.get("ssids", "").split(",") if s.strip()]
    if not ssids:
        return log("ssids= is empty: no network is allowed (set it to the home network name)")

    dbfile = dbpath()
    if not os.path.exists(dbfile):                                  # connect() would create it
        return
    db = sqlite3.connect(dbfile, timeout=30)
    db.row_factory = sqlite3.Row
    # The newest record is held back until it can no longer be merged with the next one (the bridge folds a trip or charge that starts within trip_merge_gap_s of the
    # previous one into it, and the server keeps the first copy of an id): sent once a newer record exists, or it ended more than hold_s ago (telemetry.conf, default
    # 4 h = the bridge's default). A record with no end time is sent at once.
    try:
        hold = max(0, int(c.get("hold_s", HOLD_S)))
    except ValueError:
        hold = HOLD_S
    rows = db.execute("SELECT * FROM records r WHERE up = 0 AND (EXISTS (SELECT 1 FROM records n WHERE n.seq > r.seq) OR wall_end IS NULL OR wall_end + ? <= ?) ORDER BY seq",
                      (hold, int(wall_clock()))).fetchall()
    if not rows:
        return

    ssid = current_ssid(c.get("iface", "wlan1"))
    if ssid is None:
        return                                                      # adapter not connected
    if ssid not in ssids:
        return log("connected to '%s', not in the allowlist: not uploading" % ssid)
    if c.get("upload_during_session") != "1" and phone_connected():
        return                                                      # do not compete with a running Android Auto session

    ctx = ssl.create_default_context(cafile=c.get("cacert") or None)
    opener = urllib.request.build_opener(NoRedirect, urllib.request.HTTPSHandler(context=ctx))
    sent = bad = 0
    stopped = ""
    for r in rows:
        code = send(opener, url, token, document(db, r, c.get("device", "aa-bridge"), c.get("include_track") != "0"))
        if code is not None and (200 <= code < 300 or code == 409):
            up = 1
        elif code in (400, 422):
            up = 2
            log("HTTP %d: rejected %s" % (code, r["id"]))
        else:
            stopped = "HTTP %d on %s" % (code, r["id"]) if code else "no answer"
            break
        with db:                                                    # the status only: the GPS track stays for the trip's map on the truck screen (the bridge keeps it within a size cap)
            db.execute("UPDATE records SET up = ? WHERE seq = ?", (up, r["seq"]))
        sent, bad = sent + (up == 1), bad + (up == 2)
    log("sent %d, rejected %d%s" % (sent, bad, ", stopped: " + stopped if stopped else ""))


if __name__ == "__main__":
    if sys.argv[1:2] == ["live"]:
        live("--once" in sys.argv)
    else:
        main()
