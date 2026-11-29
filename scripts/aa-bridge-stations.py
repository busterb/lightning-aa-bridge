#!/usr/bin/env python3
"""aa-bridge-stations: fill the radio page's "Nearby" list from the Radio Browser directory (https://www.radio-browser.info).

    aa-bridge-stations.py [--conf FILE] [--country US] [--region Texas] [--name text] [--limit 40] [--out FILE] [--from-file FILE]

Writes one station per line, "Name | https://stream-url", the format the bridge reads (src/radio/Stations.h). Standard library only; the bridge itself has no network
code, so it runs this as a separate process when the user taps "Nearby". Nothing about the truck is sent: only the country code, region name or search text given
above, in the query string of one HTTPS request to the directory.

Why a region name and not coordinates: the directory has coordinates for only about one station in ten, so a radius search misses most local stations.

Never leaves a half-written or emptied list behind: the output is replaced atomically, and only when at least one usable station was found.
Exit status: 0 written, 1 the directory could not be reached or answered badly, 2 nothing to search for / bad arguments, 3 no usable station in the answer.
"""
import argparse
import json
import re
import time
import os
import random
import sys
import tempfile
import threading
import urllib.error
import urllib.parse
import urllib.request

USER_AGENT = "aa-bridge-stations/1"
SERVERS_URL = "https://all.api.radio-browser.info/json/servers"
FALLBACK_SERVERS = ["https://de1.api.radio-browser.info", "https://de2.api.radio-browser.info", "https://nl1.api.radio-browser.info"]
MAX_ANSWER = 4 << 20            # bytes read from the directory
MAX_NAME_BYTES = 60             # same cut as radio::cleanName in src/radio/Stations.h
CODECS = {"MP3", "AAC", "AAC+"}  # what the bridge's player decodes (libav in the runtime bundle); HLS streams are accepted whatever they carry
DEFAULT_CONF = "/etc/aa-bridge/aa-bridge.conf"
DEFAULT_OUT = "/var/lib/aa-bridge/stations.nearby"
# Stations the Nearby lookup leaves out: any of these words (lower case) in a station's name, tags, homepage or stream URL. Only a word list: it can not tell politics from a name,
# so it is deliberately plain. Add more with radio_exclude=word,word in the config (or --exclude); the user's own stations file is never filtered.
DEFAULT_EXCLUDE = ("infowars", "info wars", "alex jones", "newsmax", "limbaugh", "hannity", "glenn beck", "ben shapiro", "fox news",
                   "conservative", "right wing", "right-wing", "rightwing", "republican")
EXCLUDE = list(DEFAULT_EXCLUDE)
DEFAULT_ART = "/etc/aa-bridge/art"
DEFAULT_MINE = "/etc/aa-bridge/stations.conf"
MAX_ICON = 512 << 10            # bytes of one logo file
ICON_BUDGET = 35.0              # seconds for all logos together: the bridge kills this process after 60 s, and the list is already written by then


def clean_name(name):
    """Control characters, the '|' separator and spaces collapse to single spaces; trimmed; cut to MAX_NAME_BYTES without splitting a UTF-8 character."""
    out, space = [], True
    for ch in str(name or ""):
        bad = ord(ch) < 0x20 or ord(ch) == 0x7F or ch in "| "
        if bad:
            if not space:
                out.append(" ")
            space = True
        else:
            out.append(ch)
            space = False
    text = "".join(out).strip()
    raw = text.encode("utf-8")
    if len(raw) > MAX_NAME_BYTES:
        text = raw[:MAX_NAME_BYTES].decode("utf-8", "ignore").strip()
    return text


def valid_url(url):
    """Same policy as radio::validStreamUrl: http(s) with a host, no spaces / control characters / '|', at most 2048 bytes."""
    if not isinstance(url, str) or len(url) > 2048:
        return False
    if url.startswith("http://"):
        p = 7
    elif url.startswith("https://"):
        p = 8
    else:
        return False
    if len(url) <= p or url[p] in "/?#":
        return False
    return not any(ord(c) <= 0x20 or ord(c) == 0x7F or c == "|" for c in url)


def excluded(rec):
    text = " ".join(str(rec.get(k) or "") for k in ("name", "tags", "homepage", "url", "url_resolved")).lower()
    return any(w in text for w in EXCLUDE)


def pick(rec):
    """(name, url) for a directory record the bridge can play, else None."""
    if not isinstance(rec, dict):
        return None
    if rec.get("lastcheckok") in (0, "0"):                 # the directory's own probe says it does not play
        return None
    url = rec.get("url_resolved") or rec.get("url")
    if not valid_url(url):
        return None
    if excluded(rec):
        return None
    hls = rec.get("hls") in (1, "1", True)
    if not hls and str(rec.get("codec", "")).upper() not in CODECS:
        return None
    name = clean_name(rec.get("name"))
    if not name:
        return None
    return name, url


def to_lines(records, limit):
    """Up to `limit` "Name | URL" lines, in the order given (the directory sorts by popularity), one per URL and per name."""
    seen_url, seen_name, lines = set(), set(), []
    for rec in records:
        got = pick(rec)
        if not got:
            continue
        name, url = got
        if url in seen_url or name.lower() in seen_name:   # the same station is often listed several times
            continue
        seen_url.add(url)
        seen_name.add(name.lower())
        lines.append("%s | %s" % (name, url))
        if len(lines) >= limit:
            break
    return lines


def get_json(url, timeout):
    req = urllib.request.Request(url, headers={"User-Agent": USER_AGENT, "Accept": "application/json"})
    with urllib.request.urlopen(req, timeout=timeout) as r:
        data = r.read(MAX_ANSWER + 1)
    if len(data) > MAX_ANSWER:
        raise ValueError("answer too large")
    return json.loads(data.decode("utf-8", "replace"))


def servers(timeout):
    """The directory's mirrors, in random order (it asks clients to spread the load); the built-in list if the lookup fails."""
    try:
        names = [s.get("name") for s in get_json(SERVERS_URL, timeout) if isinstance(s, dict) and s.get("name")]
        found = ["https://" + n for n in names if n.replace(".", "").replace("-", "").isalnum()]
    except Exception:
        found = []
    random.shuffle(found)
    return found + [s for s in FALLBACK_SERVERS if s not in found]


def query(country, region, name, limit):
    p = {"hidebroken": "true", "order": "clickcount", "reverse": "true", "limit": str(min(max(limit * 4, 20), 400))}
    if country:
        p["countrycode"] = country.upper()
    if region:
        p["state"] = region
    if name:
        p["name"] = name
    return "/json/stations/search?" + urllib.parse.urlencode(p)


def read_conf(path):
    """key=value lines of the bridge's config; missing file = {}."""
    out = {}
    try:
        with open(path, encoding="utf-8", errors="replace") as f:
            for line in f:
                line = line.strip()
                if line and not line.startswith("#") and "=" in line:
                    k, v = line.split("=", 1)
                    out[k.strip()] = v.strip()
    except OSError:
        pass
    return out


def write_atomic(path, lines):
    d = os.path.dirname(os.path.abspath(path))
    os.makedirs(d, exist_ok=True)
    fd, tmp = tempfile.mkstemp(prefix=".stations-", dir=d)
    try:
        with os.fdopen(fd, "w", encoding="utf-8") as f:
            f.write("# written by aa-bridge-stations.py from the Radio Browser directory; replaced on every Nearby lookup\n")
            f.write("\n".join(lines) + "\n")
            f.flush()
            os.fsync(f.fileno())
        os.chmod(tmp, 0o644)
        os.replace(tmp, path)
    except BaseException:
        try:
            os.unlink(tmp)
        except OSError:
            pass
        raise


def art_slug(name):
    """Logo file name for a station: the same rule as ui::stationArtName in src/ui/Image.cpp (ASCII letters and digits, runs of anything else -> '-')."""
    slug = "-".join(re.findall(r"[a-z0-9]+", name.lower().encode("ascii", "replace").decode()))
    return "station-" + slug if slug else ""


def sniff(data):
    """'.png' / '.jpg' when `data` is one (the only formats the bridge's decoder reads), else None."""
    if data[:8] == b"\x89PNG\r\n\x1a\n":
        return ".png"
    if data[:3] == b"\xff\xd8\xff":
        return ".jpg"
    return None


def to_png(data):
    """PNG bytes for a logo in some other format (WebP, GIF, ICO, BMP...), using Pillow when the system has it (python3-pil; the installer adds it). None if not possible."""
    try:
        import io
        from PIL import Image
        Image.MAX_IMAGE_PIXELS = 4096 * 4096                  # untrusted file: refuse decompression bombs
        im = Image.open(io.BytesIO(data))
        im.load()
        if im.width > 4096 or im.height > 4096:
            return None
        im.thumbnail((512, 512))
        out = io.BytesIO()
        im.convert("RGBA").save(out, "PNG")
        return out.getvalue()
    except Exception:
        return None


def fetch_bytes(url, timeout):
    req = urllib.request.Request(url, headers={"User-Agent": USER_AGENT})
    with urllib.request.urlopen(req, timeout=timeout) as r:
        data = r.read(MAX_ICON + 1)
    if len(data) > MAX_ICON:
        raise ValueError("logo too large")
    return data


def have_icon(art_dir, slug):
    return any(os.path.exists(os.path.join(art_dir, slug + e)) for e in (".png", ".jpg"))


def bounded_map(fn, entries, end, workers=6):
    """fn(entry) for every entry on a few daemon threads, results (not None) in finish order. Gives up at monotonic time `end` and returns what is done: a host that hangs
    (DNS, a slow trickle: socket timeouts do not cover those) can not hold the process, because daemon threads do not block exit."""
    todo, out, lock = list(entries), [], threading.Lock()

    def work():
        while time.monotonic() < end:
            with lock:
                if not todo:
                    return
                e = todo.pop(0)
            try:
                r = fn(e)
            except Exception:
                r = None
            if r is not None:
                with lock:
                    out.append(r)

    ts = [threading.Thread(target=work, daemon=True) for _ in range(workers)]
    for t in ts:
        t.start()
    for t in ts:
        t.join(max(0.0, end - time.monotonic()))
    with lock:
        return list(out)


def save_icon(item, art_dir, timeout):
    """item: (station name, logo URL). 1 when a new logo file was written. Only a real PNG or JPEG is kept; nothing here may fail the run."""
    name, url = item
    slug = art_slug(name)
    if not slug or not valid_url(url) or have_icon(art_dir, slug):
        return None
    try:
        data = fetch_bytes(url, timeout)
        ext = sniff(data)
        if not ext:                                           # not a format the bridge reads: convert it, or skip it (SVG is not handled)
            data = to_png(data)
            ext = data and sniff(data)
            if not ext:
                return None
        os.makedirs(art_dir, exist_ok=True)
        fd, tmp = tempfile.mkstemp(prefix=".logo-", dir=art_dir)
        with os.fdopen(fd, "wb") as f:
            f.write(data)
        os.chmod(tmp, 0o644)
        os.replace(tmp, os.path.join(art_dir, slug + ext))
        return 1
    except (urllib.error.URLError, OSError, ValueError):
        return None


def save_icons(items, art_dir, timeout, end):
    return len(bounded_map(lambda it: save_icon(it, art_dir, timeout), items, end))


def logo_of(records, name, url):
    """The logo URL of the directory record that is this station (same stream URL, or - when looked up by name - the same name), else None."""
    for rec in records if isinstance(records, list) else []:
        if not isinstance(rec, dict) or not valid_url(rec.get("favicon")):
            continue
        if url in (rec.get("url"), rec.get("url_resolved")) or clean_name(rec.get("name")).lower() == name.lower():
            return rec["favicon"]
    return None


def my_logos(mine_path, bases, timeout, art_dir, end):
    """Logos for the user's own list: ask the directory about each station not yet drawn (by stream URL, then by name)."""
    try:
        with open(mine_path, encoding="utf-8", errors="replace") as f:
            lines = f.read().splitlines()
    except OSError:
        return []
    mine = []
    for line in lines:
        if "|" not in line or line.lstrip().startswith("#"):
            continue
        name, url = clean_name(line.split("|", 1)[0]), line.split("|", 1)[1].strip()
        if name and valid_url(url) and not have_icon(art_dir, art_slug(name)):
            mine.append((name, url))

    def one(e):
        name, url = e
        for path in ("/json/stations/byurl?" + urllib.parse.urlencode({"url": url}), "/json/stations/byname/" + urllib.parse.quote(name, safe="") + "?limit=10"):
            try:
                logo = logo_of(get_json(bases[0] + path, timeout), name, url)
            except (urllib.error.URLError, OSError, ValueError):
                logo = None
            if logo:
                return name, logo
        return None

    return bounded_map(one, mine, end)


def main(argv=None):
    ap = argparse.ArgumentParser(description="Fill the aa-bridge radio page's Nearby list from the Radio Browser directory.")
    ap.add_argument("--conf", default=DEFAULT_CONF, help="bridge config to read radio_country / radio_region / radio_nearby from (default %s)" % DEFAULT_CONF)
    ap.add_argument("--country", help="ISO 3166-1 country code, e.g. US (default: radio_country from the config)")
    ap.add_argument("--region", help="state / region name, e.g. Texas (default: radio_region)")
    ap.add_argument("--name", help="search by station name instead of / as well as region")
    ap.add_argument("--limit", type=int, default=40, help="most stations to write (1..100)")
    ap.add_argument("--out", help="output file (default: radio_nearby from the config, else %s)" % DEFAULT_OUT)
    ap.add_argument("--from-file", help="read the directory's JSON answer from this file instead of the network (offline use and tests)")
    ap.add_argument("--art-dir", help="where station logos are saved as station-<name>.png (default: art_dir from the config, else %s)" % DEFAULT_ART)
    ap.add_argument("--mine", help="the user's own station list, to fetch logos for too (default: radio_stations from the config)")
    ap.add_argument("--exclude", help="more words to leave out (comma separated), besides the built-in list and radio_exclude from the config")
    ap.add_argument("--no-icons", action="store_true", help="do not fetch station logos")
    ap.add_argument("--timeout", type=float, default=10.0, help="seconds per request")
    a = ap.parse_args(argv)
    conf = read_conf(a.conf)
    country = a.country if a.country is not None else conf.get("radio_country", "")
    region = a.region if a.region is not None else conf.get("radio_region", "")
    out = a.out or conf.get("radio_nearby") or DEFAULT_OUT
    EXCLUDE[:] = list(DEFAULT_EXCLUDE) + [w.strip().lower() for w in ((conf.get("radio_exclude") or "") + "," + (a.exclude or "")).split(",") if w.strip()]
    limit = min(max(a.limit, 1), 100)
    if not (country or region or a.name):
        print("nothing to search for: give --country / --region / --name, or set radio_country / radio_region in the config", file=sys.stderr)
        return 2
    if country and not (len(country) == 2 and country.isalpha()):
        print("--country must be a two-letter ISO code", file=sys.stderr)
        return 2

    records, err = None, None
    if a.from_file:
        try:
            with open(a.from_file, encoding="utf-8") as f:
                records = json.load(f)
        except (OSError, ValueError) as e:
            err = e
    else:
        path = query(country, region, a.name, limit)
        for base in servers(a.timeout)[:4]:
            try:
                records = get_json(base + path, a.timeout)
                break
            except (urllib.error.URLError, OSError, ValueError) as e:
                err = e
    if not isinstance(records, list):
        print("could not get a station list from the directory: %s" % (err or "unexpected answer"), file=sys.stderr)
        return 1
    lines = to_lines(records, limit)
    if not lines:
        print("the directory answered, but no station in it is usable here; the existing list is kept", file=sys.stderr)
        return 3
    write_atomic(out, lines)
    print("wrote %d stations to %s" % (len(lines), out))
    if not a.no_icons and not a.from_file:               # logos last and best effort: the list above is already safe
        art_dir = a.art_dir or conf.get("art_dir") or DEFAULT_ART
        mine = a.mine or conf.get("radio_stations") or DEFAULT_MINE
        end = time.monotonic() + ICON_BUDGET
        items = my_logos(mine, servers(a.timeout)[:1], a.timeout, art_dir, end)
        names = {l.split(" | ")[0] for l in lines}
        items += [(clean_name(r.get("name")), r["favicon"]) for r in records if isinstance(r, dict) and valid_url(r.get("favicon")) and pick(r) and clean_name(r.get("name")) in names]
        print("saved %d station logos to %s" % (save_icons(items, art_dir, a.timeout, end), art_dir))
    return 0


if __name__ == "__main__":
    sys.exit(main())
