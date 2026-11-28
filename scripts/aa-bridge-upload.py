#!/usr/bin/env python3
"""aa-bridge-upload -- send the spooled trip/charge JSON files to the user's server. Separate from the bridge on purpose: the bridge has no network code,
the Pi is powered off with the truck at any moment, and an upload that fails must never touch Android Auto.

Runs from a systemd timer and from the NetworkManager dispatcher (when the USB Wi-Fi adapter connects). It does nothing unless ALL of these hold:
  * /etc/aa-bridge/telemetry.conf exists, has url= and token=, and does not say pause=1
  * the adapter (iface=, default wlan1) is connected to an SSID listed in ssids= (an allowlist: empty/missing means "never")
  * no Android Auto session is running (the phone is connected), unless upload_during_session=1
Per file, oldest first: POST <url>/v1/ingest with Authorization: Bearer <token> and Idempotency-Key: <the record id>.
  2xx or 409 (already stored) -> delete the file.  400 or 422 (the server says THIS document is bad) -> move it to spool/bad/ and carry on.
  Anything else (401, 404, 5xx, redirects, no network, TLS failure ...) -> keep every file and stop; the next timer run retries.
  A wrong URL or token therefore never strands data. TLS verification is never disabled, redirects are never followed (the token would go along).
The URL must be https:// (plain http only for 127.0.0.1/localhost/::1, for testing). The token is never logged.
Tests redirect paths and nmcli: AA_TELEMETRY_CONF AA_MAIN_CONF AA_SPOOL_DIR AA_STATUS_FILE AA_LOG AA_NMCLI.
"""
import glob, json, os, shutil, ssl, subprocess, sys, time, urllib.error, urllib.parse, urllib.request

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


def send(opener, url, token, path):
    """Returns the HTTP status, or None when there was no answer (network, TLS, timeout)."""
    with open(path, "rb") as f:
        body = f.read()
    try:
        doc = json.loads(body)
        rid = doc["id"] if isinstance(doc, dict) and isinstance(doc.get("id"), str) else None
    except ValueError:
        rid = None
    req = urllib.request.Request(url + "/v1/ingest", data=body, method="POST", headers={
        "Authorization": "Bearer " + token, "Idempotency-Key": rid or os.path.basename(path)[:-5], "Content-Type": "application/json"})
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

    spool = os.environ.get("AA_SPOOL_DIR") or readconf(MAIN_CONF).get("trip_log_dir") or "/var/lib/aa-bridge"
    spool = os.path.join(spool, "spool")
    files = sorted(glob.glob(os.path.join(spool, "*.json")), key=os.path.getmtime)
    if not files:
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
    for f in files:
        code = send(opener, url, token, f)
        if code is not None and (200 <= code < 300 or code == 409):
            os.unlink(f)
            sent += 1
        elif code in (400, 422):
            os.makedirs(os.path.join(spool, "bad"), exist_ok=True)
            shutil.move(f, os.path.join(spool, "bad", os.path.basename(f)))
            bad += 1
            log("HTTP %d: moved %s to bad/" % (code, os.path.basename(f)))
        else:
            stopped = "HTTP %d on %s" % (code, os.path.basename(f)) if code else "no answer"
            break
    log("sent %d, rejected %d%s" % (sent, bad, ", stopped: " + stopped if stopped else ""))


if __name__ == "__main__":
    main()
