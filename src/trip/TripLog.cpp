#include "TripLog.h"
#include "../vehicle/Merge.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <sstream>

namespace trip {

double Record::mi_per_kwh() const {
    const double net = net_kwh();
    return net > 0.05 && dist_km > 0 ? dist_km * 0.621371 / net : 0.0;
}

TripLog::TripLog(Cfg c) : cfg_(std::move(c)) {
    if (cfg_.boot_id.size() < 8) cfg_.boot_id += std::string(8 - cfg_.boot_id.size(), '0');
}

// ---- helpers -----------------------------------------------------------------------------------------------------------------------------------------
static double valOr(const obd::Field& f, int64_t now, int max_age, double dflt) { return f.fresh(now, max_age) ? f.v : dflt; }

Record TripLog::live(const Open& o, bool with_track) const {
    Record r = o.r;
    if (r.kind == Record::TRIP) {
        r.dist_km = o.dist_m / 1000.0;
    } else {
        r.kwh_pack = o.net_kwh_in;
        r.charge_s = o.chg_ms / 1000.0; r.precond_s = o.pre_ms / 1000.0;
        r.avg_kw = r.charge_s > 0 ? r.kwh_pack / (r.charge_s / 3600.0) : 0;
        r.evse_v_avg = o.evse_v_n ? o.evse_v_sum / (double)o.evse_v_n : 0;
        r.kwh_by_soc = (r.kwh_rem_start >= 0 && r.kwh_rem_end >= 0) ? r.kwh_rem_end - r.kwh_rem_start : 0;
    }
    const int64_t elapsed = std::max<int64_t>(1, r.end_mono_ms - r.start_mono_ms);
    r.coverage = std::min(1.0, (double)o.covered_ms / (double)elapsed);
    if (!with_track) r.track.clear();
    return r;
}

Record TripLog::currentTrip() const { return live(trip_, false); }
Record TripLog::currentCharge() const { return live(charge_, false); }

std::vector<Record> TripLog::drain() { std::vector<Record> v; v.swap(done_); return v; }

// ---- start / feed / finish -----------------------------------------------------------------------------------------------------------------------------
void TripLog::startTrip(const obd::Snapshot& s, int64_t wall_s) {
    const int64_t now = s.now_ms; Open o; o.active = true; Record& r = o.r;
    r.kind = Record::TRIP; r.boot_id = cfg_.boot_id;
    r.start_mono_ms = r.end_mono_ms = now - 3000;                        // movement had to hold for 3 s
    r.id = newId('t', r.start_mono_ms);
    r.start_wall_s = wall_s > 0 ? wall_s - 3 : 0; r.end_wall_s = wall_s;
    r.soc_start = r.soc_end = valOr(s.soc, now, 10000, -1);
    r.kwh_rem_start = r.kwh_rem_end = valOr(s.energy_kwh, now, 60000, -1);
    r.odo_start_km = r.odo_end_km = valOr(s.odo_km, now, 60000, -1);
    r.t_ext_start_c = r.t_ext_end_c = valOr(s.t_ext, now, 300000, -999);
    r.t_pack_start_c = r.t_pack_end_c = r.t_pack_max_c = valOr(s.t_pack, now, 60000, -999);
    o.last_tick_ms = now; o.last_move_ms = now; o.last_point_ms = now - 1000LL * cfg_.track_interval_s;
    o.dist_m = 3.0 * (s.speed_mps.fresh(now, 5000) ? s.speed_mps.v : 0.0);
    trip_ = o; asleep_since_ = plug_since_ = 0;
}

void TripLog::startCharge(const obd::Snapshot& s, int64_t wall_s) {
    const int64_t now = s.now_ms; Open o; o.active = true; Record& r = o.r;
    r.kind = Record::CHARGE; r.boot_id = cfg_.boot_id;
    r.start_mono_ms = chg_cand_since_; r.end_mono_ms = now;
    r.id = newId('c', r.start_mono_ms);
    r.start_wall_s = cand_wall_; r.end_wall_s = wall_s;
    r.soc_start = cand_soc_; r.soc_end = valOr(s.soc, now, 10000, cand_soc_);
    r.kwh_rem_start = cand_kwh_; r.kwh_rem_end = valOr(s.energy_kwh, now, 60000, cand_kwh_);
    r.t_pack_start_c = cand_tpack_; r.t_pack_end_c = valOr(s.t_pack, now, 60000, cand_tpack_); r.t_pack_max_c = std::max(cand_tpack_, r.t_pack_end_c);
    r.t_ext_start_c = r.t_ext_end_c = valOr(s.t_ext, now, 300000, -999);
    r.odo_start_km = r.odo_end_km = valOr(s.odo_km, now, 60000, -1);
    o.last_tick_ms = now; o.chg_ms = now - chg_cand_since_;             // the 10 s that held count as charging
    charge_ = o; unplug_since_ = done_since_ = fault_since_ = asleep_since_ = 0;
}

void TripLog::feed(Open& o, const obd::Snapshot& s, bool charge) {
    const int64_t now = s.now_ms; Record& r = o.r;
    // slow values: keep the latest as the "end" values
    if (s.soc.fresh(now, 10000)) r.soc_end = s.soc.v;
    if (s.energy_kwh.fresh(now, 60000)) r.kwh_rem_end = s.energy_kwh.v;
    if (s.t_ext.fresh(now, 300000)) r.t_ext_end_c = s.t_ext.v;
    if (s.t_pack.fresh(now, 60000)) { r.t_pack_end_c = s.t_pack.v; r.t_pack_max_c = std::max(r.t_pack_max_c, s.t_pack.v); }
    if (s.odo_km.fresh(now, 60000)) r.odo_end_km = s.odo_km.v;
    if (charge && s.soc_target.fresh(now, 120000)) r.soc_target = s.soc_target.v;
    // pack power: only NEW samples; a gap longer than max_gap_ms is not integrated at all (coverage drops instead)
    if (s.pack_kw.ok && s.pack_kw.at_ms > o.last_pack_at) {
        const double p = s.pack_kw.v * cfg_.pack_sign;                  // + = discharge
        if (o.last_pack_at > 0) {
            const int64_t delta = s.pack_kw.at_ms - o.last_pack_at;
            if (delta <= cfg_.max_gap_ms) {
                const double pm = (o.last_kw + p) / 2.0, h = (double)delta / 3600000.0;
                if (!charge) { if (pm > 0) r.kwh_out += pm * h; else r.kwh_regen += -pm * h; }
                else o.net_kwh_in += -pm * h;
                o.covered_ms += delta;
            }
        }
        o.last_kw = p; o.last_pack_at = s.pack_kw.at_ms;
        if (charge) r.peak_kw = std::max(r.peak_kw, -p);
    }
}

void TripLog::finish(Open& o, const obd::Snapshot*, int64_t wall_s, const char* reason, int64_t end_mono_ms) {
    if (!o.active) return;
    o.r.end_mono_ms = std::max(end_mono_ms, o.r.start_mono_ms);
    o.r.end_reason = reason;
    if (wall_s > 0) o.r.end_wall_s = wall_s - std::max<int64_t>(0, (last_now_ - o.r.end_mono_ms) / 1000);
    Record r = live(o, true);
    o.active = false;
    if (r.start_wall_s == 0 && r.end_wall_s > 0) { r.start_wall_s = r.end_wall_s - (int64_t)r.duration_s(); r.wall_est = true; }
    if (r.kind == Record::TRIP) {
        if (r.dist_km * 1000.0 < cfg_.min_trip_m) return;                // a move of the truck, not a trip
        if (r.odo_start_km >= 0 && r.odo_end_km >= 0 && r.dist_km > 5.0) {
            const double diff = r.odo_end_km - r.odo_start_km;
            if (diff > 0 && std::fabs(diff - r.dist_km) / std::max(diff, r.dist_km) > 0.15) r.flags |= F_DIST_MISMATCH;
        }
        if (r.kwh_regen > r.kwh_out && r.kwh_regen > 0.1) r.flags |= F_SIGN_SUSPECT;              // "net energy gained while driving": the sign is probably backwards
        if (r.coverage < 0.1 && r.kwh_rem_start >= 0 && r.kwh_rem_end >= 0) {                       // no pack power (no OBD adapter): the net energy is the change of the truck's own energy reading
            const double net = r.kwh_rem_start - r.kwh_rem_end; r.kwh_out = std::max(0.0, net); r.kwh_regen = std::max(0.0, -net);
        }
    } else {
        if (r.charge_s < 60) return;
        if (r.kwh_by_soc > 1.0 && r.kwh_pack < 0.2 * r.kwh_by_soc) r.flags |= F_SIGN_SUSPECT;     // the counter says energy went in, the integral says it did not
        if (r.soc_end >= 0 && r.soc_target > 0 && r.soc_end >= r.soc_target - 1.0 && !strcmp(reason, "unplugged")) r.end_reason = "complete";
    }
    if (r.coverage < 0.5) r.flags |= F_LOW_COVERAGE;
    done_.push_back(std::move(r));
}

void TripLog::flush(int64_t wall_s) {
    if (trip_.active) finish(trip_, nullptr, wall_s, "shutdown", last_now_);
    if (charge_.active) finish(charge_, nullptr, wall_s, "shutdown", last_now_);
}

// ---- the 1 Hz tick -----------------------------------------------------------------------------------------------------------------------------------
void TripLog::tick(const obd::Snapshot& obd_s, const vehicle::Snapshot* v, int64_t wall_s) {
    const obd::Snapshot s = vehicle::withVehicle(obd_s, v);              // no OBD adapter: battery, energy, outside temperature and "awake" come from the truck's own sensor data
    const int64_t now = s.now_ms;
    if (last_now_ != 0 && now <= last_now_) return;                      // the same snapshot again
    const int64_t dt = last_now_ ? now - last_now_ : 0;
    last_now_ = now;
    double speed = 0;
    if (s.speed_mps.fresh(now, 5000)) speed = s.speed_mps.v;
    else if (v && v->speed_mps.fresh(now, 5000)) speed = v->speed_mps.v;
    const bool awake = s.vehicle_awake, plugged = s.plugged(), charging = s.charging(), moving = awake && speed > 1.0;
    const bool state_ok = s.chg_state.fresh(now, 30000);

    // ---- start candidates (never without a trusted wall clock: see the header)
    if (!trip_.active && !charge_.active && wall_s <= 0) { move_ticks_ = 0; chg_cand_ = false; }
    else if (!trip_.active && !charge_.active) {
        move_ticks_ = (moving && !plugged) ? move_ticks_ + 1 : 0;
        if (move_ticks_ >= 3) { startTrip(s, wall_s); move_ticks_ = 0; chg_cand_ = false; }
        else if (plugged && charging) {
            if (!chg_cand_) { chg_cand_ = true; chg_cand_since_ = now; cand_soc_ = valOr(s.soc, now, 10000, -1); cand_kwh_ = valOr(s.energy_kwh, now, 60000, -1); cand_tpack_ = valOr(s.t_pack, now, 60000, -999); cand_wall_ = wall_s; }
            else if (now - chg_cand_since_ >= 10000) { startCharge(s, wall_s); chg_cand_ = false; }
        } else chg_cand_ = false;
    }

    // ---- an open trip
    if (trip_.active) {
        Open& o = trip_;
        feed(o, s, false);
        if (dt > 0 && dt <= cfg_.max_gap_ms) o.dist_m += speed * ((double)dt / 1000.0);
        o.r.max_kph = std::max(o.r.max_kph, speed * 3.6);
        if (moving) o.last_move_ms = now;
        o.r.end_mono_ms = now; if (wall_s > 0) o.r.end_wall_s = wall_s;
        if (v && v->lat.fresh(now, 10000) && v->lon.fresh(now, 10000) && now - o.last_point_ms >= 1000LL * cfg_.track_interval_s) {
            if (o.r.track.size() < cfg_.max_track_points) {
                Point p; p.t_s = (int)((now - o.r.start_mono_ms) / 1000); p.lat = v->lat.v; p.lon = v->lon.v;
                p.alt_m = v->alt_m.fresh(now, 10000) ? v->alt_m.v : 0; p.kph = speed * 3.6; p.hdg = v->bearing_deg.fresh(now, 10000) ? v->bearing_deg.v : 0;
                o.r.track.push_back(p); o.last_point_ms = now;
            } else o.r.flags |= F_TRACK_CUT;
        }
        asleep_since_ = awake ? 0 : (asleep_since_ ? asleep_since_ : now);
        plug_since_ = plugged ? (plug_since_ ? plug_since_ : now) : 0;
        if (now - o.last_move_ms >= 1000LL * cfg_.park_s) finish(o, &s, wall_s, "parked", o.last_move_ms);
        else if (asleep_since_ && now - asleep_since_ >= 60000) finish(o, nullptr, wall_s, "asleep", asleep_since_);
        else if (plug_since_ && now - plug_since_ >= 5000) finish(o, &s, wall_s, "plugged", now);
        return;
    }

    // ---- an open charge session
    if (charge_.active) {
        Open& o = charge_;
        feed(o, s, true);
        if (charging && dt > 0 && dt <= cfg_.max_gap_ms) o.chg_ms += dt;
        else if (!charging && s.preconditioning() && dt > 0 && dt <= cfg_.max_gap_ms) o.pre_ms += dt;
        if (s.evse_v.fresh(now, 30000)) { o.evse_v_sum += s.evse_v.v; ++o.evse_v_n; }
        if (s.evse_a.fresh(now, 30000)) o.r.evse_a_max = std::max(o.r.evse_a_max, s.evse_a.v);
        o.r.end_mono_ms = now; if (wall_s > 0) o.r.end_wall_s = wall_s;
        const bool done = state_ok && (int)s.chg_state.v == obd::CHG_DONE, fault = state_ok && (int)s.chg_state.v == obd::CHG_FAULT;
        unplug_since_ = (!plugged && state_ok) ? (unplug_since_ ? unplug_since_ : now) : 0;
        done_since_ = done ? (done_since_ ? done_since_ : now) : 0;
        fault_since_ = fault ? (fault_since_ ? fault_since_ : now) : 0;
        asleep_since_ = awake ? 0 : (asleep_since_ ? asleep_since_ : now);
        if (unplug_since_ && now - unplug_since_ >= 10000) finish(o, &s, wall_s, "unplugged", unplug_since_);
        else if (done_since_ && now - done_since_ >= 20000) finish(o, &s, wall_s, "complete", done_since_);
        else if (fault_since_ && now - fault_since_ >= 30000) finish(o, &s, wall_s, "fault", fault_since_);
        else if (asleep_since_ && now - asleep_since_ >= 600000) finish(o, nullptr, wall_s, "asleep", asleep_since_);
    }
}

// ---- merging consecutive records -----------------------------------------------------------------------------------------------------------------------
bool canMerge(const Record& a, const Record& b, int gap_s) {
    if (gap_s <= 0 || a.kind != b.kind || a.start_wall_s <= 0 || a.end_wall_s <= 0 || b.start_wall_s <= 0) return false;
    const int64_t gap = b.start_wall_s - a.end_wall_s;
    return gap >= 0 && gap <= gap_s;
}

Record mergeRecords(const Record& a, const Record& b) {
    auto later = [](double x, double y, double none) { return y > none ? y : x; };           // b's end value when b has one, else a's
    Record m = a;
    const double da = a.duration_s(), db = b.duration_s(), gap = (double)(b.start_wall_s - a.end_wall_s);
    m.end_mono_ms = a.start_mono_ms + (int64_t)((da + gap + db) * 1000.0);                    // one timeline for the whole record, the parked gap included (a restart changes the boot's clock)
    m.end_wall_s = b.end_wall_s; m.end_reason = b.end_reason; m.flags = a.flags | b.flags;
    m.soc_end = later(a.soc_end, b.soc_end, -0.5); m.kwh_rem_end = later(a.kwh_rem_end, b.kwh_rem_end, -0.5); m.odo_end_km = later(a.odo_end_km, b.odo_end_km, -0.5);
    m.t_ext_end_c = later(a.t_ext_end_c, b.t_ext_end_c, -900); m.t_pack_end_c = later(a.t_pack_end_c, b.t_pack_end_c, -900); m.t_pack_max_c = std::max(a.t_pack_max_c, b.t_pack_max_c);
    m.max_kph = std::max(a.max_kph, b.max_kph); m.peak_kw = std::max(a.peak_kw, b.peak_kw); m.evse_a_max = std::max(a.evse_a_max, b.evse_a_max);
    m.coverage = da + db > 0 ? (a.coverage * da + b.coverage * db) / (da + db) : a.coverage;   // of the time spent on the two parts, not the parked gap
    if (a.kind == Record::TRIP) {
        m.dist_km = a.dist_km + b.dist_km; m.kwh_out = a.kwh_out + b.kwh_out; m.kwh_regen = a.kwh_regen + b.kwh_regen;
        const int shift = (int)(b.start_wall_s - a.start_wall_s);
        for (Point p : b.track) { p.t_s += shift; m.track.push_back(p); }
    } else {
        m.kwh_pack = a.kwh_pack + b.kwh_pack; m.charge_s = a.charge_s + b.charge_s; m.precond_s = a.precond_s + b.precond_s;
        m.evse_v_avg = m.charge_s > 0 ? (a.evse_v_avg * a.charge_s + b.evse_v_avg * b.charge_s) / m.charge_s : a.evse_v_avg;
        m.avg_kw = m.charge_s > 0 ? m.kwh_pack / (m.charge_s / 3600.0) : 0;
        m.soc_target = b.soc_target > 0 ? b.soc_target : a.soc_target;
        m.kwh_by_soc = (m.kwh_rem_start >= 0 && m.kwh_rem_end >= 0) ? m.kwh_rem_end - m.kwh_rem_start : 0;
    }
    m.flags &= ~(F_SIGN_SUSPECT | F_DIST_MISMATCH | F_LOW_COVERAGE);                          // these follow the totals: decided again
    if (m.kind == Record::TRIP) {
        if (m.odo_start_km >= 0 && m.odo_end_km >= 0 && m.dist_km > 5.0) {
            const double diff = m.odo_end_km - m.odo_start_km;
            if (diff > 0 && std::fabs(diff - m.dist_km) / std::max(diff, m.dist_km) > 0.15) m.flags |= F_DIST_MISMATCH;
        }
        if (m.kwh_regen > m.kwh_out && m.kwh_regen > 0.1) m.flags |= F_SIGN_SUSPECT;
    } else if (m.kwh_by_soc > 1.0 && m.kwh_pack < 0.2 * m.kwh_by_soc) m.flags |= F_SIGN_SUSPECT;
    if (m.coverage < 0.5) m.flags |= F_LOW_COVERAGE;
    return m;
}

// ---- serialisation (the checkpoint) -------------------------------------------------------------------------------------------------------------------
static std::string g(double x) { char b[40]; std::snprintf(b, sizeof b, "%.9g", x); return b; }

std::string serializeRecord(const Record& r) {
    std::string o;
    auto kv = [&](const char* k, const std::string& v) { o += k; o += '='; o += v; o += '\n'; };
    kv("kind", r.kind == Record::TRIP ? "trip" : "charge"); kv("seq", std::to_string(r.seq)); kv("id", r.id); kv("boot", r.boot_id);
    kv("start_mono_ms", std::to_string(r.start_mono_ms)); kv("end_mono_ms", std::to_string(r.end_mono_ms));
    kv("start_wall_s", std::to_string(r.start_wall_s)); kv("end_wall_s", std::to_string(r.end_wall_s)); kv("wall_est", r.wall_est ? "1" : "0");
    kv("dist_km", g(r.dist_km)); kv("odo_start_km", g(r.odo_start_km)); kv("odo_end_km", g(r.odo_end_km));
    kv("kwh_out", g(r.kwh_out)); kv("kwh_regen", g(r.kwh_regen)); kv("kwh_pack", g(r.kwh_pack)); kv("kwh_by_soc", g(r.kwh_by_soc));
    kv("soc_start", g(r.soc_start)); kv("soc_end", g(r.soc_end)); kv("soc_target", g(r.soc_target));
    kv("kwh_rem_start", g(r.kwh_rem_start)); kv("kwh_rem_end", g(r.kwh_rem_end));
    kv("max_kph", g(r.max_kph)); kv("peak_kw", g(r.peak_kw)); kv("avg_kw", g(r.avg_kw)); kv("charge_s", g(r.charge_s)); kv("precond_s", g(r.precond_s));
    kv("evse_v_avg", g(r.evse_v_avg)); kv("evse_a_max", g(r.evse_a_max));
    kv("t_ext_start_c", g(r.t_ext_start_c)); kv("t_ext_end_c", g(r.t_ext_end_c)); kv("t_pack_start_c", g(r.t_pack_start_c)); kv("t_pack_end_c", g(r.t_pack_end_c)); kv("t_pack_max_c", g(r.t_pack_max_c));
    kv("coverage", g(r.coverage)); kv("flags", std::to_string(r.flags)); kv("end_reason", r.end_reason);
    for (const Point& p : r.track) { char b[160]; std::snprintf(b, sizeof b, "p=%d,%.7f,%.7f,%.1f,%.1f,%.0f\n", p.t_s, p.lat, p.lon, p.alt_m, p.kph, p.hdg); o += b; }
    return o;
}

bool parseRecord(const std::string& text, Record& r) {
    Record out; bool kind = false; std::istringstream in(text); std::string line;
    auto d = [](const std::string& s) { return std::strtod(s.c_str(), nullptr); };
    auto i64 = [](const std::string& s) { return (int64_t)std::strtoll(s.c_str(), nullptr, 10); };
    while (std::getline(in, line)) {
        const size_t eq = line.find('='); if (eq == std::string::npos) continue;
        const std::string k = line.substr(0, eq), v = line.substr(eq + 1);
        if (k == "kind") { out.kind = v == "charge" ? Record::CHARGE : Record::TRIP; kind = true; }
        else if (k == "seq") out.seq = i64(v); else if (k == "id") out.id = v; else if (k == "boot") out.boot_id = v;
        else if (k == "start_mono_ms") out.start_mono_ms = i64(v); else if (k == "end_mono_ms") out.end_mono_ms = i64(v);
        else if (k == "start_wall_s") out.start_wall_s = i64(v); else if (k == "end_wall_s") out.end_wall_s = i64(v); else if (k == "wall_est") out.wall_est = v == "1";
        else if (k == "dist_km") out.dist_km = d(v); else if (k == "odo_start_km") out.odo_start_km = d(v); else if (k == "odo_end_km") out.odo_end_km = d(v);
        else if (k == "kwh_out") out.kwh_out = d(v); else if (k == "kwh_regen") out.kwh_regen = d(v); else if (k == "kwh_pack") out.kwh_pack = d(v); else if (k == "kwh_by_soc") out.kwh_by_soc = d(v);
        else if (k == "soc_start") out.soc_start = d(v); else if (k == "soc_end") out.soc_end = d(v); else if (k == "soc_target") out.soc_target = d(v);
        else if (k == "kwh_rem_start") out.kwh_rem_start = d(v); else if (k == "kwh_rem_end") out.kwh_rem_end = d(v);
        else if (k == "max_kph") out.max_kph = d(v); else if (k == "peak_kw") out.peak_kw = d(v); else if (k == "avg_kw") out.avg_kw = d(v);
        else if (k == "charge_s") out.charge_s = d(v); else if (k == "precond_s") out.precond_s = d(v);
        else if (k == "evse_v_avg") out.evse_v_avg = d(v); else if (k == "evse_a_max") out.evse_a_max = d(v);
        else if (k == "t_ext_start_c") out.t_ext_start_c = d(v); else if (k == "t_ext_end_c") out.t_ext_end_c = d(v);
        else if (k == "t_pack_start_c") out.t_pack_start_c = d(v); else if (k == "t_pack_end_c") out.t_pack_end_c = d(v); else if (k == "t_pack_max_c") out.t_pack_max_c = d(v);
        else if (k == "coverage") out.coverage = d(v); else if (k == "flags") out.flags = (unsigned)i64(v); else if (k == "end_reason") out.end_reason = v;
        else if (k == "p") { Point p; if (std::sscanf(v.c_str(), "%d,%lf,%lf,%lf,%lf,%lf", &p.t_s, &p.lat, &p.lon, &p.alt_m, &p.kph, &p.hdg) == 6) out.track.push_back(p); }
    }
    if (!kind) return false;
    r = std::move(out);
    return true;
}

std::string TripLog::checkpoint() const {
    std::string o;
    if (trip_.active) o += "[record]\n" + serializeRecord(live(trip_, true)) + "[end]\n";
    if (charge_.active) o += "[record]\n" + serializeRecord(live(charge_, true)) + "[end]\n";
    return o;
}

bool TripLog::restore(const std::string& text) {
    bool any = false; size_t pos = 0;
    while ((pos = text.find("[record]\n", pos)) != std::string::npos) {
        pos += 9; const size_t end = text.find("[end]\n", pos); if (end == std::string::npos) break;
        Record r; if (parseRecord(text.substr(pos, end - pos), r)) {
            r.end_reason = "power-loss"; r.flags |= F_POWER_LOSS;
            if (r.kind == Record::TRIP ? r.dist_km * 1000.0 >= cfg_.min_trip_m : r.charge_s >= 60) { done_.push_back(std::move(r)); any = true; }
        }
        pos = end + 6;
    }
    return any;
}

}  // namespace trip
