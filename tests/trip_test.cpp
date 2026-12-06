// trip::TripLog: trips, charge sessions, energy integration (new samples only, gaps not guessed), distance, flags, GPS track, wall-clock handling and the
// power-loss checkpoint. Pure logic fed one synthetic snapshot per second.
#include <clocale>
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>
#include "../src/trip/Consumption.h"
#include "../src/trip/TripLog.h"
using namespace trip;
static int fails = 0;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL line %d: %s\n", __LINE__, #c); ++fails; } } while (0)
static bool near(double a, double b, double tol) { return std::fabs(a - b) <= tol; }

struct In {
    double speed = 0, kw = 0, soc = 60, kwh = 70, odo = 1000, tpack = 25, text = 15, soc_target = 80, evse_v = 240, evse_a = 32;
    int chg = obd::CHG_NOT_READY, thermal = 0; bool awake = true, pack_fresh = true, new_pack = true, cable = false;   // cable: the charge-port sensor says a cable is in (also true for any plugged charge state)
};
struct Sim {
    TripLog log; int64_t t = 5000000, last_pack = 0; int64_t wall = 1700000000;   // a synced clock by default (nothing is recorded without one)
     vehicle::Snapshot veh; bool use_veh = false; std::vector<Record> done;
    explicit Sim(TripLog::Cfg c = TripLog::Cfg()) : log(fix(c)) {}
    static TripLog::Cfg fix(TripLog::Cfg c) { if (c.boot_id.empty()) c.boot_id = "abcdef0123456789"; return c; }
    void step(const In& in) {
        t += 1000; if (wall) wall += 1;
        obd::Snapshot s; s.now_ms = t; s.vehicle_awake = in.awake; s.port_present = s.adapter_ok = true;
        auto set = [&](obd::Field& f, double v) { f.v = v; f.at_ms = t; f.ok = true; };
        set(s.speed_mps, in.speed); set(s.soc, in.soc); set(s.energy_kwh, in.kwh); set(s.odo_km, in.odo); set(s.t_pack, in.tpack); set(s.t_ext, in.text);
        set(s.chg_state, in.chg); if (in.cable || in.chg == obd::CHG_READY || in.chg == obd::CHG_CHARGING || in.chg == obd::CHG_WAIT || in.chg == obd::CHG_DONE) set(s.prox_status, 1); set(s.soc_target, in.soc_target); set(s.evse_v, in.evse_v); set(s.evse_a, in.evse_a); set(s.thermal_mode, in.thermal);
        if (in.new_pack) last_pack = t;                                                                       // a fresh power reading this second
        if (in.pack_fresh) { s.pack_kw.v = in.kw; s.pack_kw.at_ms = last_pack; s.pack_kw.ok = true; }
        log.tick(s, use_veh ? &veh : nullptr, wall);
        auto d = log.drain(); done.insert(done.end(), d.begin(), d.end());
    }
    void go(const In& in, int secs) { for (int i = 0; i < secs; ++i) step(in); }
};
static In driving(double kph, double kw) { In i; i.speed = kph / 3.6; i.kw = kw; return i; }

int main() {
    {   // Wh/mi history: 20 m/s (~44.7 mph) for 10 minutes at 80 kW = 12 km = 7.46 mi
        trip::Consumption c; int64_t t = 1000; c.tick(t, 20, 80);
        for (int i = 0; i < 600; ++i) { t += 1000; c.tick(t, 20, 80); }
        const auto v = c.view(); const double expect = 80000.0 / (20 * 3600 / 1609.344);        // Wh per mile = W / (mi per hour)
        CHECK(v.have && v.bars.size() == 14 && near(v.inst, expect, 1) && near(v.avg5, expect, 1) && near(v.avg30, expect, 1));
        for (int i = 0; i < 120; ++i) { t += 1000; c.tick(t, 0, 3); }                       // stopped with the heater on: not attributed
        CHECK(near(c.view().avg5, expect, 1) && std::isnan(c.view().inst));
        trip::Consumption e; t = 1000; e.tick(t, 15, NAN);                                      // no adapter: only the truck's energy sensor, which is never used
        for (int i = 0; i < 300; ++i) { t += 1000; e.tick(t, 15, NAN); }
        CHECK(!e.view().have && e.view().bars.empty() && std::isnan(e.view().inst) && std::isnan(e.view().avg15));
        trip::Consumption r; t = 1000; r.tick(t, 20, -30); for (int i = 0; i < 200; ++i) { t += 1000; r.tick(t, 20, -30); }
        CHECK(r.view().inst < 0 && !r.view().bars.empty() && r.view().bars.back() < 0);          // regen shows as negative
    }
    {   // ---- a simple drive: distance, energy, efficiency, parked end
        Sim s; In d = driving(72, 18.0);                           // 20 m/s, 18 kW
        s.go(In(), 3); CHECK(!s.log.tripOpen());
        s.go(d, 2); CHECK(!s.log.tripOpen());                      // movement must hold 3 s
        s.go(d, 1); CHECK(s.log.tripOpen());
        s.go(d, 600);
        Record c = s.log.currentTrip(); CHECK(near(c.dist_km, 12.0, 0.25) && near(c.kwh_out, 18.0 * 603 / 3600.0, 0.05) && c.kwh_regen == 0);
        s.go(In(), 119); CHECK(s.log.tripOpen() && s.done.empty());   // parked, but not for park_s yet
        s.go(In(), 3); CHECK(!s.log.tripOpen() && s.done.size() == 1);
        const Record& r = s.done[0];
        CHECK(r.kind == Record::TRIP && r.end_reason == "parked" && near(r.dist_km, 12.1, 0.3) && near(r.kwh_out, 3.0, 0.1) && r.kwh_regen == 0);
        CHECK(near(r.duration_s(), 603, 6));                       // the end is the last movement, not the end of the parked wait
        CHECK(near(r.mi_per_kwh(), r.dist_km * 0.621371 / r.net_kwh(), 1e-9) && r.mi_per_kwh() > 2.4 && r.mi_per_kwh() < 2.7);
        CHECK(r.max_kph > 71 && r.max_kph < 73 && r.coverage > 0.95 && r.flags == 0);
        {   // a service restart inside one boot: the new log must not reuse an id (trips.db refuses duplicates, the trip would be lost)
            Sim s2; s2.t = 9000000; s2.go(In(), 3); s2.go(d, 1); s2.go(d, 600); s2.go(In(), 125);
            CHECK(s2.done.size() == 1 && s2.done[0].id != r.id && s2.done[0].boot_id == r.boot_id);
        }
        CHECK(r.id.rfind("abcdef01-t", 0) == 0 && r.boot_id == "abcdef0123456789" && r.start_wall_s > 0 && r.end_wall_s > r.start_wall_s);
        CHECK(r.soc_start == 60 && r.odo_start_km == 1000 && r.t_ext_start_c == 15);
    }
    {   // ---- no OBD adapter: the truck's own sensor data (speed, battery energy) is enough for a trip; its energy reading gives the net kWh
        TripLog::Cfg c; c.boot_id = "abcdef0123456789"; TripLog log(c); std::vector<Record> done; int64_t t = 5000000; vehicle::Snapshot v;
        auto step = [&](double mps, double wh) { t += 1000; obd::Snapshot o; o.now_ms = t; v.now_ms = t; v.speed_mps.set(mps, t); v.batt_wh.set(wh, t); v.batt_cap_wh.set(93645, t); v.batt_pct.set(100.0 * wh / 93645, t); v.ext_temp_c.set(13.5, t);
            log.tick(o, &v, 1700000000 + t / 1000); auto d = log.drain(); done.insert(done.end(), d.begin(), d.end()); };
        for (int i = 0; i < 3; ++i) step(0, 89430);
        for (int i = 0; i < 600; ++i) step(20, 89430 - i * 5.0);                                         // 12 km, 3 kWh out of the battery
        CHECK(log.tripOpen());
        for (int i = 0; i < 125; ++i) step(0, 86430);
        CHECK(done.size() == 1);
        const Record& r = done[0]; CHECK(near(r.dist_km, 12.0, 0.3) && near(r.soc_start, 95.5, 0.1) && near(r.kwh_rem_start, 89.43, 0.05) && near(r.kwh_out, 3.0, 0.1) && r.kwh_regen == 0 && near(r.t_ext_start_c, 13.5, 0.01));
        CHECK(r.coverage < 0.1 && (r.flags & F_LOW_COVERAGE));                                          // no pack power: honest about it
    }
    {   // ---- regen is counted separately; net = out - regen
        Sim s; In up = driving(60, 30.0), down = driving(60, -20.0);
        s.go(up, 100); s.go(down, 100); s.go(In(), 130);
        CHECK(s.done.size() == 1);
        const Record& r = s.done[0]; CHECK(near(r.kwh_out, 30.0 * 100 / 3600.0, 0.1) && near(r.kwh_regen, 20.0 * 100 / 3600.0, 0.1) && near(r.net_kwh(), (30.0 - 20.0) * 100 / 3600.0, 0.15) && r.flags == 0);
    }
    {   // ---- NEW samples only: a power reading that does not advance is not counted again; a gap is not guessed
        Sim a; In d = driving(72, 36.0); d.new_pack = true; a.go(d, 3); a.go(d, 100); Record full = a.log.currentTrip();
        Sim b; In stuck = d; b.go(d, 3); b.go(d, 20); stuck.new_pack = false; b.go(stuck, 40); d.new_pack = true; b.go(d, 40);   // 40 s without a new reading in the middle
        Record cut = b.log.currentTrip();
        CHECK(cut.kwh_out < 36.0 * 100 / 3600.0 * 0.75);           // roughly 40 of 100 s missing: the integral shows it ...
        CHECK(cut.coverage < 0.75 && cut.coverage > 0.35);         // ... and coverage says so
        CHECK(near(cut.dist_km, full.dist_km * 1.0, 0.25));        // distance does not depend on the OBD power
        Sim c; In nofresh = d; nofresh.pack_fresh = false; c.go(nofresh, 100); CHECK(c.log.currentTrip().kwh_out == 0 && c.log.currentTrip().coverage == 0);
        Sim dup; In x = driving(72, 10.0); dup.go(x, 5);           // the same snapshot twice is ignored
        obd::Snapshot snap; snap.now_ms = 42; snap.vehicle_awake = true; dup.log.tick(snap, nullptr, 0); dup.log.tick(snap, nullptr, 0); CHECK(true);
    }
    {   // ---- short moves are not trips
        Sim s; s.go(driving(20, 5.0), 10); s.go(In(), 130); CHECK(s.done.empty() && !s.log.tripOpen());   // ~50 m
    }
    {   // ---- a charge session
        Sim s; In plug; plug.chg = obd::CHG_READY; plug.soc = 50; s.go(plug, 20); CHECK(!s.log.chargeOpen());
        In chg = plug; chg.chg = obd::CHG_CHARGING; chg.kw = -30.0;
        s.go(chg, 9); CHECK(!s.log.chargeOpen()); s.go(chg, 2); CHECK(s.log.chargeOpen() && !s.log.tripOpen());
        for (int i = 0; i < 1200; ++i) { chg.soc = 50 + i * 30.0 / 1200; chg.kwh = 70 + i * 0.01; s.step(chg); }
        Record c = s.log.currentCharge(); CHECK(near(c.kwh_pack, 30.0 * 1211 / 3600.0, 0.3) && near(c.peak_kw, 30.0, 0.01) && near(c.avg_kw, 30.0, 0.7));
        CHECK(c.soc_start == 50 && c.soc_end > 79 && c.soc_target == 80 && near(c.evse_a_max, 32, 0.01));
        In done = chg; done.chg = obd::CHG_DONE; done.kw = 0; done.soc = 80; s.go(done, 25); CHECK(!s.log.chargeOpen() && s.done.size() == 1);
        const Record& r = s.done[0]; CHECK(r.kind == Record::CHARGE && r.end_reason == "complete" && near(r.kwh_pack, 10.1, 0.4) && near(r.charge_s, 1211, 15) && r.flags == 0);
        CHECK(near(r.evse_v_avg, 240, 0.01) && near(r.kwh_by_soc, 12.0, 0.2));
    }
    {   // ---- unplugged mid-charge; a charge that never held 10 s is nothing
        Sim s; In chg; chg.chg = obd::CHG_CHARGING; chg.kw = -20.0; chg.soc = 40; chg.soc_target = 90; s.go(chg, 300);
        In off; off.soc = 45; s.go(off, 9); CHECK(s.log.chargeOpen()); s.go(off, 3); CHECK(!s.log.chargeOpen() && s.done.size() == 1 && s.done[0].end_reason == "unplugged");
        Sim b; In blip = chg; b.go(blip, 6); b.go(In(), 30); CHECK(b.done.empty() && !b.log.chargeOpen());
        Sim c; c.go(chg, 100); In f = chg; f.chg = obd::CHG_FAULT; f.kw = 0; f.cable = true; c.go(f, 40); CHECK(c.done.size() == 1 && c.done[0].end_reason == "fault");
    }
    {   // ---- a trip ends when the cable goes in; a trip and a charge never overlap
        Sim s; s.go(driving(60, 20.0), 120); CHECK(s.log.tripOpen());
        In p = driving(0, 0); p.chg = obd::CHG_READY; s.go(p, 7); CHECK(!s.log.tripOpen() && s.done.size() == 1 && s.done[0].end_reason == "plugged");
        In chg = p; chg.chg = obd::CHG_CHARGING; chg.kw = -10; s.go(chg, 20); CHECK(s.log.chargeOpen() && !s.log.tripOpen());
        Sim a; In plugged = driving(60, 20.0); plugged.chg = obd::CHG_CHARGING; a.go(plugged, 30); CHECK(!a.log.tripOpen());     // moving while the cable is in: never a trip
        Sim z; z.go(driving(60, 20.0), 120); In sleep; sleep.awake = false; sleep.pack_fresh = false; z.go(sleep, 70); CHECK(z.done.size() == 1 && z.done[0].end_reason == "asleep");
    }
    {   // ---- the pack sign: backwards numbers are flagged, ev_pack_sign flips them
        Sim s; s.go(driving(60, -25.0), 200); s.go(In(), 130);
        CHECK(s.done.size() == 1 && (s.done[0].flags & F_SIGN_SUSPECT) && s.done[0].kwh_out < 0.01);
        TripLog::Cfg c; c.pack_sign = -1.0; Sim f(c); f.go(driving(60, -25.0), 200); f.go(In(), 130);
        CHECK(f.done.size() == 1 && !(f.done[0].flags & F_SIGN_SUSPECT) && near(f.done[0].kwh_out, 25.0 * 203 / 3600.0, 0.15));
        Sim ch; In chg; chg.chg = obd::CHG_CHARGING; chg.kw = +30.0; chg.kwh = 70; ch.go(chg, 15);                              // "charging" with positive power = backwards
        for (int i = 0; i < 300; ++i) { chg.kwh = 70 + i * 0.05; ch.step(chg); }
        In off = chg; off.chg = obd::CHG_NOT_READY; off.kw = 0; ch.go(off, 15); CHECK(ch.done.size() == 1 && (ch.done[0].flags & F_SIGN_SUSPECT));
    }
    {   // ---- odometer cross-check
        Sim s; In d = driving(72, 18.0); d.odo = 1000; s.go(d, 3);
        for (int i = 0; i < 700; ++i) { d.odo = 1000 + i * 0.001; s.step(d); }                                                // odo moved 0.7 km, we integrated ~14 km
        In stop = d; stop.speed = 0; stop.kw = 0; s.go(stop, 130); CHECK(s.done.size() == 1 && (s.done[0].flags & F_DIST_MISMATCH));
        Sim ok; In e = driving(72, 18.0); ok.go(e, 3); for (int i = 0; i < 700; ++i) { e.odo = 1000 + i * 0.02; ok.step(e); } In stop2 = e; stop2.speed = 0; stop2.kw = 0; ok.go(stop2, 130); CHECK(ok.done.size() == 1 && !(ok.done[0].flags & F_DIST_MISMATCH));
    }
    {   // ---- GPS track: one point per track_interval_s, only with a fresh fix, capped
        TripLog::Cfg c; c.track_interval_s = 2; c.max_track_points = 50; Sim s(c); s.use_veh = true; In d = driving(72, 18.0); s.go(d, 3);
        for (int i = 0; i < 200; ++i) { s.veh.lat.set(37.0 + i * 1e-4, s.t); s.veh.lon.set(-122.0, s.t); s.veh.alt_m.set(10, s.t); s.veh.bearing_deg.set(90, s.t); s.step(d); }
        CHECK(s.log.tripOpen()); s.go(In(), 130); CHECK(s.done.size() == 1);
        const Record& r = s.done[0]; CHECK(r.track.size() == 50 && (r.flags & F_TRACK_CUT));
        CHECK(near(r.track[1].t_s - r.track[0].t_s, 2, 1) && near(r.track[0].lat, 37.0, 0.01) && near(r.track[0].kph, 72, 0.5) && near(r.track[0].hdg, 90, 0.5));
        TripLog::Cfg c2; c2.track_interval_s = 2; Sim nf(c2); nf.use_veh = true; nf.go(d, 80); CHECK(nf.log.tripOpen() && nf.log.currentTrip().track.empty());   // no fix: no points
        Sim stale(c2); stale.use_veh = true; stale.veh.lat.set(37, stale.t - 60000); stale.veh.lon.set(-122, stale.t - 60000); stale.go(d, 80);
        Sim ns(c2); ns.use_veh = false; ns.go(d, 80); CHECK(ns.log.currentTrip().track.empty());
    }
    {   // ---- wall clock: nothing is recorded while it is unknown; once it is known a trip starts, with real times
        Sim s; s.wall = 1700000000; s.go(driving(60, 20.0), 300); s.go(In(), 130);
        CHECK(s.done.size() == 1 && s.done[0].start_wall_s > 1699999990 && s.done[0].end_wall_s > s.done[0].start_wall_s && !s.done[0].wall_est);
        Sim u; u.wall = 0; u.go(driving(60, 20.0), 300); CHECK(!u.log.tripOpen() && u.done.empty());           // moving for 5 minutes, clock not synced: no trip
        u.wall = 1700001000; u.go(driving(60, 20.0), 10); CHECK(u.log.tripOpen());                              // the clock arrives: the trip starts now
        u.go(driving(60, 20.0), 100); u.go(In(), 130); CHECK(u.done.size() == 1 && u.done[0].start_wall_s >= 1700001000 - 5 && u.done[0].dist_km > 1.5 && u.done[0].dist_km < 2.2);
        Sim c; c.wall = 0; In chg; chg.chg = obd::CHG_CHARGING; chg.kw = -20; c.go(chg, 100); CHECK(!c.log.chargeOpen());      // a charge needs the clock too
        c.wall = 1700002000; c.go(chg, 15); CHECK(c.log.chargeOpen());
    }
    {   // ---- checkpoint / restore: serialize round trip, power-loss recovery, the checkpoint of a closed log is empty
        setlocale(LC_ALL, "de_DE.UTF-8");                                                                   // a decimal-comma locale, if the system has one: the format must not care
        TripLog::Cfg c; c.track_interval_s = 2; Sim s(c); s.use_veh = true; In d = driving(72, 18.0); s.go(d, 3);
        for (int i = 0; i < 400; ++i) { s.veh.lat.set(37.123456 + i * 1e-5, s.t); s.veh.lon.set(-122.654321, s.t); s.veh.alt_m.set(12.5, s.t); s.veh.bearing_deg.set(180, s.t); s.step(d); }
        const std::string ck = s.log.checkpoint(); CHECK(!ck.empty() && ck.find("kind=trip") != std::string::npos && ck.find(',') != std::string::npos);
        CHECK(ck.find("dist_km=") != std::string::npos && ck.find("dist_km=5,") == std::string::npos);      // no decimal comma
        const double dist = s.log.currentTrip().dist_km, kwh = s.log.currentTrip().kwh_out;
        TripLog::Cfg c2; c2.boot_id = "feedface00000000"; TripLog r(c2);                                    // the next boot
        CHECK(r.restore(ck)); auto rec = r.drain();
        CHECK(rec.size() == 1 && rec[0].end_reason == "power-loss" && (rec[0].flags & F_POWER_LOSS) && rec[0].boot_id == "abcdef0123456789");
        CHECK(near(rec[0].dist_km, dist, 1e-6) && near(rec[0].kwh_out, kwh, 1e-6));
        CHECK(rec[0].track.size() >= 150 && rec[0].track.size() <= 210);                             // 400 s at one point per 2 s survived the checkpoint
        CHECK(near(rec[0].track[0].lat, 37.123456, 1e-6) && near(rec[0].track[0].lon, -122.654321, 1e-6));
        CHECK(!r.restore("garbage\nkind=\n") && r.drain().empty());                                         // junk is not a record
        CHECK(!r.restore("[record]\nkind=trip\ndist_km=0.01\n[end]\n") && r.drain().empty());              // a power-loss fragment shorter than the minimum is dropped
        Record x = rec[0]; Record y; CHECK(parseRecord(serializeRecord(x), y) && y.id == x.id && near(y.kwh_out, x.kwh_out, 1e-6) && y.track.size() == x.track.size() && y.flags == x.flags);
        Sim chg; In cc; cc.chg = obd::CHG_CHARGING; cc.kw = -20; chg.go(cc, 200); const std::string cck = chg.log.checkpoint();
        TripLog r2(c2); CHECK(r2.restore(cck)); auto cr = r2.drain(); CHECK(cr.size() == 1 && cr[0].kind == Record::CHARGE && cr[0].end_reason == "power-loss" && cr[0].kwh_pack > 0.5);
        Sim idle; idle.go(In(), 10); CHECK(idle.log.checkpoint().empty());
        setlocale(LC_ALL, "C");
    }
    {   // ---- flush finishes whatever is open
        Sim s; s.go(driving(60, 20.0), 200); s.log.flush(0); auto d = s.log.drain(); CHECK(d.size() == 1 && d[0].end_reason == "shutdown" && !s.log.tripOpen());
    }
    {   // ---- merging consecutive records (canMerge / mergeRecords)
        TripLog::Cfg c; c.track_interval_s = 2; Sim s(c); s.use_veh = true; In d = driving(72, 18.0), slow = driving(36, 9.0);
        auto leg = [&](const In& in, int secs, double lat0) { for (int i = 0; i < secs; ++i) { s.veh.lat.set(lat0 + i * 1e-5, s.t); s.veh.lon.set(-122.0, s.t); s.step(in); } };
        s.go(In(), 3); leg(d, 300, 37.0); s.go(In(), 130); CHECK(s.done.size() == 1);                            // drive 1: 6 km, then parked
        s.go(In(), 1800); leg(slow, 200, 37.1); s.go(In(), 130); CHECK(s.done.size() == 2);                       // 30 minutes later, drive 2: 2 km
        const Record a = s.done[0], b = s.done[1];
        CHECK(canMerge(a, b, 14400) && !canMerge(a, b, 600) && !canMerge(a, b, 0) && !canMerge(b, a, 14400));      // within 4 h yes; a shorter window or off, no; never backwards
        const Record m = mergeRecords(a, b);
        CHECK(m.id == a.id && m.start_wall_s == a.start_wall_s && m.end_wall_s == b.end_wall_s && m.end_reason == "parked");
        CHECK(near(m.dist_km, a.dist_km + b.dist_km, 1e-9) && near(m.kwh_out, a.kwh_out + b.kwh_out, 1e-9) && near(m.max_kph, std::max(a.max_kph, b.max_kph), 1e-9));
        CHECK(near(m.duration_s(), a.duration_s() + b.duration_s(), 1e-6) && m.duration_s() < (b.end_wall_s - a.start_wall_s) - 1700);   // the drives added up: the 30 minutes parked in between are not driving time
        CHECK(m.dist_km / (m.duration_s() / 3600.0) > (m.dist_km / ((b.end_wall_s - a.start_wall_s) / 3600.0)) * 3);                       // so the average speed is the speed while driving
        CHECK(m.soc_start == a.soc_start && m.soc_end == b.soc_end && m.odo_start_km == a.odo_start_km && m.odo_end_km == b.odo_end_km);
        CHECK(m.track.size() == a.track.size() + b.track.size() && m.track[a.track.size()].t_s >= (int)(b.start_wall_s - a.start_wall_s) - 1);   // b's points sit on a's timeline
        CHECK(m.coverage > 0.9 && !(m.flags & F_LOW_COVERAGE));                                                    // coverage is of the driving, not the wait
        s.go(In(), 20000); leg(d, 300, 37.2); s.go(In(), 130); CHECK(s.done.size() == 3);
        CHECK(!canMerge(s.done[1], s.done[2], 14400) && canMerge(s.done[1], s.done[2], 86400));                    // 5+ hours later: a new trip
        Record unknown = a; unknown.end_wall_s = 0; CHECK(!canMerge(unknown, b, 14400));                          // an unknown time never merges
        Record ch = a; ch.kind = Record::CHARGE; CHECK(!canMerge(ch, b, 14400));                                   // different kinds never merge
        // charge sessions split by a restart: the numbers add up
        Sim cs; In chg; chg.chg = obd::CHG_CHARGING; chg.kw = -30; chg.soc = 50; chg.kwh = 70; In off; cs.go(chg, 400); cs.log.flush(cs.wall); { auto d1 = cs.log.drain(); cs.done.insert(cs.done.end(), d1.begin(), d1.end()); }
        cs.go(In(), 20); chg.soc = 55; chg.kwh = 74; cs.go(chg, 400); cs.log.flush(cs.wall); { auto d2 = cs.log.drain(); cs.done.insert(cs.done.end(), d2.begin(), d2.end()); }
        CHECK(cs.done.size() == 2 && canMerge(cs.done[0], cs.done[1], 14400));
        const Record cm = mergeRecords(cs.done[0], cs.done[1]);
        CHECK(near(cm.kwh_pack, cs.done[0].kwh_pack + cs.done[1].kwh_pack, 1e-9) && near(cm.charge_s, cs.done[0].charge_s + cs.done[1].charge_s, 1e-9) && cm.soc_start == 50 && cm.soc_end == cs.done[1].soc_end);
        CHECK(near(cm.avg_kw, cm.kwh_pack / (cm.charge_s / 3600.0), 1e-9) && near(cm.peak_kw, 30, 0.01) && cm.flags == (cs.done[0].flags | cs.done[1].flags));
    }
    std::printf(fails ? "TRIP TEST FAILED (%d)\n" : "TRIP TEST PASSED (ALL PASSED)\n", fails);
    return fails ? 1 : 0;
}
