#!/usr/bin/env python3
"""aa-bridge-upload -- send the queued trip and charge records (trips.db) to the user's server. Separate from the bridge on purpose: the bridge has no network code,
the Pi is powered off with the truck at any moment, and an upload that fails must never touch Android Auto.

Runs from a systemd timer and from the NetworkManager dispatcher (when the USB Wi-Fi adapter connects). It does nothing unless ALL of these hold:
  * /etc/aa-bridge/telemetry.conf exists, has url= and token=, and does not say pause=1
  * the adapter (iface=, default wlan1) is connected to an SSID listed in ssids= (an allowlist: empty/missing means "never")
  * no Android Auto session is running (the phone is connected), unless upload_during_session=1
Per record (trips.db rows with up=0, oldest first): POST <url>/v1/ingest with Authorization: Bearer <token> and Idempotency-Key: <the record id>.
  2xx or 409 (already stored) -> up=1 and the GPS track rows are deleted.  400 or 422 (the server says THIS document is bad) -> up=2 (kept, never retried) and carry on.
  Anything else (401, 404, 5xx, redirects, no network, TLS failure ...) -> keep every file and stop; the next timer run retries.
  A wrong URL or token therefore never strands data. TLS verification is never disabled, redirects are never followed (the token would go along).
The URL must be https:// (plain http only for 127.0.0.1/localhost/::1, for testing). The token is never logged.
Tests redirect paths and nmcli: AA_TELEMETRY_CONF AA_MAIN_CONF AA_DB AA_STATUS_FILE AA_LOG AA_NMCLI.
"""
import json, os, sqlite3, ssl, subprocess, sys, time, urllib.error, urllib.parse, urllib.request

CONF = os.environ.get("AA_TELEMETRY_CONF", "/etc/aa-bridge/telemetry.conf")
MAIN_CONF = os.environ.get("AA_MAIN_CONF", "/etc/aa-bridge/aa-bridge.conf")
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


def main():
    if not os.path.exists(CONF):
        return                                                      # telemetry was never configured: stay silent
    c = readconf(CONF)
    if c.get("pause") == "1":
        return log("paused (pause=1)")
    url, token = c.get("url", "").rstrip("/"), c.get("token", "")
    if not url or not token:
        return log("telemetry.conf needs url= and token=")
    u = urllib.parse.urlparse(url)
    if not (u.scheme == "https" or (u.scheme == "http" and u.hostname in LOOPBACK)):
        return log("refusing to upload to a non-https url")
    ssids = [s.strip() for s in c.get("ssids", "").split(",") if s.strip()]
    if not ssids:
        return log("ssids= is empty: no network is allowed (set it to the home network name)")

    dbfile = os.environ.get("AA_DB") or os.path.join(readconf(MAIN_CONF).get("trip_log_dir") or "/var/lib/aa-bridge", "trips.db")
    if not os.path.exists(dbfile):                                  # connect() would create it
        return
    db = sqlite3.connect(dbfile, timeout=30)
    db.row_factory = sqlite3.Row
    rows = db.execute("SELECT * FROM records WHERE up = 0 ORDER BY seq").fetchall()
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
        with db:                                                    # one transaction: the status and the end of the GPS track together
            db.execute("UPDATE records SET up = ? WHERE seq = ?", (up, r["seq"]))
            db.execute("DELETE FROM track WHERE seq = ?", (r["seq"],))
        sent, bad = sent + (up == 1), bad + (up == 2)
    log("sent %d, rejected %d%s" % (sent, bad, ", stopped: " + stopped if stopped else ""))


if __name__ == "__main__":
    main()
