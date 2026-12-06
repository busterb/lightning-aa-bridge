#!/usr/bin/env python3
"""merge-existing-trips: fold consecutive trips (and consecutive charge sessions) that are already in trips.db into one record each, the way the bridge now does for new
records (src/trip/TripLog.cpp mergeRecords): a record continues the one before it when it has the same kind, nothing else lies between them, neither was sent to the server
(up = 1 or 2), and its start is at most --gap seconds after the other's end. Inside one boot the gap is measured on the bridge's monotonic clock; across boots on the wall
clock, where records saved before the NTP rule may be off by a minute or two, hence --tolerance (an overlap up to that many seconds still counts).

    merge-existing-trips.py --db /var/lib/aa-bridge/trips.db            dry run: prints the plan, changes nothing
    merge-existing-trips.py --db ... --apply                            stop aa-bridge first; writes <db>.before-merge, then rebuilds the records and tracks

The first record of a group keeps its id and sequence number; the group's queued GPS tracks are joined on one timeline. A one-off tool: the bridge merges new records itself."""
import argparse, os, shutil, sqlite3, sys

SENT = (1, 2)


def num(x):
    return 0.0 if x is None else float(x)


def later(a, b):                                   # b's end value when it has one, else a's
    return b if b is not None else a


def mx(a, b):
    return b if a is None else a if b is None else max(a, b)


def gap_s(a, b, tol):
    """Seconds from the end of a to the start of b, or None when they do not belong together."""
    if a["boot_id"] and a["boot_id"] == b["boot_id"] and a["end_mono_ms"] is not None and b["start_mono_ms"] is not None:
        g = (b["start_mono_ms"] - a["end_mono_ms"]) / 1000.0
    elif a["wall_end"] and b["wall_start"]:
        g = float(b["wall_start"] - a["wall_end"])
    else:
        return None
    return g if g >= -tol else None


def merge(a, b, g, shift):
    """a and b are row dicts (a earlier); returns the merged row. g: the gap in seconds (clamped at 0), shift: seconds to add to b's track times."""
    g = max(0.0, g)
    m = dict(a)
    da, db = (a["end_mono_ms"] - a["start_mono_ms"]) / 1000.0, (b["end_mono_ms"] - b["start_mono_ms"]) / 1000.0
    m["end_mono_ms"] = int(a["start_mono_ms"] + (da + db) * 1000)       # the drives added up: the time parked in between is not driving (the wall times still span it)
    m["wall_end"] = later(a["wall_end"], b["wall_end"]); m["end_reason"] = b["end_reason"]; m["flags"] = (a["flags"] or 0) | (b["flags"] or 0)
    for k in ("soc_end", "kwh_remaining_end", "odo_end_km", "t_ext_end_c", "t_pack_end_c"):
        m[k] = later(a[k], b[k])
    for k in ("t_pack_max_c", "max_kph", "peak_kw", "evse_a_max"):
        m[k] = mx(a[k], b[k])
    m["coverage"] = (num(a["coverage"]) * da + num(b["coverage"]) * db) / (da + db) if da + db > 0 else a["coverage"]
    if a["kind"] == "trip":
        for k in ("distance_km", "kwh_out", "kwh_regen"):
            m[k] = num(a[k]) + num(b[k])
    else:
        for k in ("kwh_pack", "charge_s", "precond_s"):
            m[k] = num(a[k]) + num(b[k])
        m["evse_v_avg"] = (num(a["evse_v_avg"]) * num(a["charge_s"]) + num(b["evse_v_avg"]) * num(b["charge_s"])) / m["charge_s"] if m["charge_s"] > 0 else a["evse_v_avg"]
        m["avg_kw"] = m["kwh_pack"] / (m["charge_s"] / 3600.0) if m["charge_s"] > 0 else 0.0
        m["soc_target"] = b["soc_target"] if num(b["soc_target"]) > 0 else a["soc_target"]
        m["kwh_by_counter"] = (m["kwh_remaining_end"] - m["kwh_remaining_start"]) if m["kwh_remaining_start"] is not None and m["kwh_remaining_end"] is not None else 0.0
    m["up"] = 0 if a["up"] == 0 or b["up"] == 0 else a["up"]
    f = m["flags"] & ~(1 | 4 | 16)                                      # sign suspect, odometer mismatch, low coverage: decided again from the totals
    if m["kind"] == "trip":
        if m["odo_start_km"] is not None and m["odo_end_km"] is not None and num(m["distance_km"]) > 5.0:
            diff = m["odo_end_km"] - m["odo_start_km"]
            if diff > 0 and abs(diff - m["distance_km"]) / max(diff, m["distance_km"]) > 0.15:
                f |= 4
        if num(m["kwh_regen"]) > num(m["kwh_out"]) and num(m["kwh_regen"]) > 0.1:
            f |= 1
    elif num(m["kwh_by_counter"]) > 1.0 and num(m["kwh_pack"]) < 0.2 * num(m["kwh_by_counter"]):
        f |= 1
    if num(m["coverage"]) < 0.5:
        f |= 16
    m["flags"] = f
    return m


def plan(rows, gap, tol):
    """Groups of consecutive rows to fold together: [[row, row, ...], ...] in order."""
    groups = []
    for r in rows:
        if groups:
            cur = groups[-1][-1]
            g = gap_s(cur, r, tol)
            if r["kind"] == cur["kind"] and g is not None and g <= gap and cur["up"] not in SENT and r["up"] not in SENT:
                groups[-1].append(r); continue
        groups.append([r])
    return groups


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--db", required=True); ap.add_argument("--gap", type=int, default=14400); ap.add_argument("--tolerance", type=int, default=300)
    ap.add_argument("--apply", action="store_true", help="write the merged records (default: only show the plan)")
    a = ap.parse_args(argv)
    db = sqlite3.connect(a.db); db.row_factory = sqlite3.Row
    rows = [dict(r) for r in db.execute("SELECT * FROM records ORDER BY seq")]
    tracks = {}
    for t in db.execute("SELECT * FROM track ORDER BY seq, i"):
        tracks.setdefault(t["seq"], []).append(tuple(t)[2:])             # (t_s, lat, lon, alt_m, kph, heading)
    groups = plan(rows, a.gap, a.tolerance)
    merged, new_tracks = [], {}
    for grp in groups:
        m, trk = grp[0], list(tracks.get(grp[0]["seq"], []))
        for nxt in grp[1:]:
            g = gap_s(m, nxt, a.tolerance)
            shift = int(max((nxt["wall_start"] - m["wall_start"]), 0)) if m["wall_start"] and nxt["wall_start"] else int(round(((m["end_mono_ms"] - m["start_mono_ms"]) / 1000.0) + max(0.0, g)))
            last = trk[-1][0] if trk else 0
            shift = max(shift, last + 1 if trk else 0)
            trk += [(p[0] + shift,) + p[1:] for p in tracks.get(nxt["seq"], [])]
            m = merge(m, nxt, g, shift)
        m["track_points"] = len(trk); merged.append(m); new_tracks[m["seq"]] = trk
    for grp, m in zip(groups, merged):
        if len(grp) > 1:
            print("%s %s: %d records -> 1 (seq %s)  %s" % (m["kind"], m["id"][:20], len(grp), ",".join(str(r["seq"]) for r in grp),
                  ("%.1f km" % m["distance_km"]) if m["kind"] == "trip" else ("%.1f kWh, %.0f min" % (m["kwh_pack"], m["charge_s"] / 60.0))))
    print("%d records -> %d" % (len(rows), len(merged)))
    if not a.apply or len(merged) == len(rows):
        return 0
    shutil.copy2(a.db, a.db + ".before-merge")
    cols = [c[1] for c in db.execute("PRAGMA table_info(records)")]
    with db:
        db.execute("DELETE FROM track"); db.execute("DELETE FROM records")
        for m in merged:
            db.execute("INSERT INTO records(%s) VALUES(%s)" % (",".join(cols), ",".join("?" * len(cols))), [m[c] for c in cols])
            for i, p in enumerate(new_tracks[m["seq"]]):
                db.execute("INSERT INTO track(seq,i,t_s,lat,lon,alt_m,kph,heading) VALUES(?,?,?,?,?,?,?,?)", (m["seq"], i) + p)
    print("integrity:", db.execute("PRAGMA integrity_check").fetchone()[0], "- backup:", a.db + ".before-merge")
    return 0


if __name__ == "__main__":
    sys.exit(main())
