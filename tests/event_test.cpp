// trip::EventDetector: debounce, hysteresis, first-sample baseline, stale fields, the per-event mask. Pure logic, one synthetic OBD snapshot per second.
#include <cstdio>
#include <string>
#include <vector>
#include "../src/trip/EventDetector.h"
using namespace trip;
static int fails = 0;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL line %d: %s\n", __LINE__, #c); ++fails; } } while (0)

struct In {
    double soc = 60, soc_target = 80, t_max = 30, lv = 13.8, pack_kw = 0, speed = 0;
    int chg = obd::CHG_NOT_READY, thermal = 0;
    bool awake = true, state_ok = true, soc_ok = true, tmax_ok = true, lv_ok = true, speed_ok = true;
};
static obd::Snapshot make(const In& in, int64_t t) {
    obd::Snapshot s; s.now_ms = t; s.vehicle_awake = in.awake; s.port_present = s.adapter_ok = true;
    auto set = [&](obd::Field& f, double v, bool ok) { f.v = v; f.at_ms = t; f.ok = ok; };
    set(s.chg_state, in.chg, in.state_ok); set(s.soc, in.soc, in.soc_ok); set(s.soc_target, in.soc_target, in.soc_ok); set(s.t_max, in.t_max, in.tmax_ok); set(s.lv_v, in.lv, in.lv_ok);
    set(s.pack_kw, in.pack_kw, true); set(s.speed_mps, in.speed, in.speed_ok); set(s.thermal_mode, in.thermal, true);
    return s;
}
struct Run {
    EventDetector d; int64_t t = 1000000; std::vector<Event> ev;
    explicit Run(EventConfig c = EventConfig()) : d(c) {}
    void go(const In& in, int secs) { for (int i = 0; i < secs; ++i) { t += 1000; auto e = d.tick(make(in, t)); ev.insert(ev.end(), e.begin(), e.end()); } }
    int n(EventType ty) const { int c = 0; for (const auto& e : ev) if (e.type == ty) ++c; return c; }
    void clear() { ev.clear(); }
};

int main() {
    {   // parseLevels
        auto v = parseLevels("20,10,5"); CHECK(v == std::vector<int>({20, 10, 5}));
        v = parseLevels(" 5, 20 ,x,10,20,0,100,-3,33"); CHECK(v == std::vector<int>({33, 20, 10, 5}));   // junk and out-of-range ignored, unique, high to low
        CHECK(parseLevels("").empty());
        Config c; c.ev_batt_levels = "30,15"; c.ev_pack_temp_hi_c = 50; EventConfig e = EventConfig::from(c); CHECK(e.batt_levels == std::vector<int>({30, 15}) && e.pack_temp_hi_c == 50);
    }
    {   // a normal plug-in and charge session, with the texts; the first sample only sets the baseline
        Run r; In in; r.go(in, 3); CHECK(r.ev.empty());
        in.chg = obd::CHG_READY; r.go(in, 4); CHECK(r.n(EV_PLUGGED) == 0);                      // not yet: debounce is 5 s
        r.go(in, 2); CHECK(r.n(EV_PLUGGED) == 1 && r.ev.back().text == "Plugged in");
        in.chg = obd::CHG_CHARGING; in.pack_kw = -23.7; r.go(in, 9); CHECK(r.n(EV_CHARGE_STARTED) == 0);
        r.go(in, 2); CHECK(r.n(EV_CHARGE_STARTED) == 1);
        for (const auto& e : r.ev) if (e.type == EV_CHARGE_STARTED) CHECK(e.text == "Charging  23.7 kW" && e.severity == 0);
        in.chg = obd::CHG_DONE; in.pack_kw = 0; in.soc = 80; r.go(in, 8); CHECK(r.n(EV_CHARGE_COMPLETE) == 1);
        for (const auto& e : r.ev) if (e.type == EV_CHARGE_COMPLETE) CHECK(e.text == "Charging complete  80%");
        in.chg = obd::CHG_NOT_READY; r.go(in, 9); CHECK(r.n(EV_UNPLUGGED) == 0); r.go(in, 3); CHECK(r.n(EV_UNPLUGGED) == 1);
        const size_t total = r.ev.size(); r.go(in, 60); CHECK(r.ev.size() == total);             // nothing repeats
    }
    {   // booting while already plugged in and charging announces nothing; the end of that charge still does
        Run r; In in; in.chg = obd::CHG_CHARGING; in.pack_kw = -30; in.soc = 55; r.go(in, 30); CHECK(r.ev.empty());
        in.chg = obd::CHG_DONE; in.soc = 80; r.go(in, 10); CHECK(r.n(EV_CHARGE_COMPLETE) == 1);
    }
    {   // a plug-in blip shorter than the debounce is ignored; so is a charge-state flicker
        Run r; In in; r.go(in, 3);
        in.chg = obd::CHG_READY; r.go(in, 3); in.chg = obd::CHG_NOT_READY; r.go(in, 10); CHECK(r.ev.empty());
        in.chg = obd::CHG_READY; r.go(in, 8); CHECK(r.n(EV_PLUGGED) == 1);
        in.chg = obd::CHG_CHARGING; in.pack_kw = -10; r.go(in, 12); CHECK(r.n(EV_CHARGE_STARTED) == 1);
        in.chg = obd::CHG_WAIT; r.go(in, 3); in.chg = obd::CHG_CHARGING; r.go(in, 12); CHECK(r.n(EV_CHARGE_STARTED) == 1 && r.n(EV_CHARGE_COMPLETE) == 0);   // a 3 s pause is not a new session
    }
    {   // an interrupted charge that did not reach the target says nothing; reaching the target does
        Run r; In in; r.go(in, 2); in.chg = obd::CHG_CHARGING; in.pack_kw = -20; in.soc = 40; r.go(in, 20);
        in.chg = obd::CHG_WAIT; in.pack_kw = 0; r.go(in, 10); CHECK(r.n(EV_CHARGE_COMPLETE) == 0);
        in.chg = obd::CHG_CHARGING; in.pack_kw = -20; r.go(in, 20); in.chg = obd::CHG_WAIT; in.pack_kw = 0; in.soc = 79.5; r.go(in, 10); CHECK(r.n(EV_CHARGE_COMPLETE) == 1);
    }
    {   // fault: once per fault, 5 s debounce, re-arms after a minute without one
        Run r; In in; r.go(in, 2); in.chg = obd::CHG_FAULT; r.go(in, 4); CHECK(r.n(EV_CHARGE_FAULT) == 0); r.go(in, 3); CHECK(r.n(EV_CHARGE_FAULT) == 1 && r.ev.back().severity == 2);
        r.go(in, 120); CHECK(r.n(EV_CHARGE_FAULT) == 1);                                       // staying in fault does not repeat
        in.chg = obd::CHG_READY; r.go(in, 30); in.chg = obd::CHG_FAULT; r.go(in, 10); CHECK(r.n(EV_CHARGE_FAULT) == 1);   // back too soon: still the same fault
        in.chg = obd::CHG_READY; r.go(in, 70); in.chg = obd::CHG_FAULT; r.go(in, 10); CHECK(r.n(EV_CHARGE_FAULT) == 2);
    }
    {   // battery hot: hottest module, 10 s hold, hysteresis
        Run r; In in; r.go(in, 3);
        in.t_max = 46; r.go(in, 9); CHECK(r.n(EV_HIGH_PACK_TEMP) == 0); r.go(in, 3); CHECK(r.n(EV_HIGH_PACK_TEMP) == 1);
        for (const auto& e : r.ev) if (e.type == EV_HIGH_PACK_TEMP) CHECK(e.text == "Battery hot  115\xc2\xb0" "F" && e.severity == 1);
        in.t_max = 42; r.go(in, 30); in.t_max = 47; r.go(in, 30); CHECK(r.n(EV_HIGH_PACK_TEMP) == 1);   // 42 is not below the 40 re-arm line
        in.t_max = 38; r.go(in, 5); in.t_max = 47; r.go(in, 15); CHECK(r.n(EV_HIGH_PACK_TEMP) == 2);
        Run b; In hot; hot.t_max = 50; b.go(hot, 40); CHECK(b.ev.empty());                         // already hot when we started: baseline, no toast
        Run st; In s2; st.go(s2, 3); s2.t_max = 60; s2.tmax_ok = false; st.go(s2, 60); CHECK(st.ev.empty());   // stale field never fires
    }
    {   // 12 V low: awake, not charging, 30 s hold, re-arm above 12.3
        Run r; In in; r.go(in, 3);
        in.lv = 11.5; r.go(in, 29); CHECK(r.n(EV_LOW_LV) == 0); r.go(in, 3); CHECK(r.n(EV_LOW_LV) == 1);
        for (const auto& e : r.ev) if (e.type == EV_LOW_LV) CHECK(e.text == "12 V battery low  11.5 V");
        in.lv = 12.0; r.go(in, 60); in.lv = 11.5; r.go(in, 60); CHECK(r.n(EV_LOW_LV) == 1);        // 12.0 does not re-arm
        in.lv = 12.6; r.go(in, 5); in.lv = 11.5; r.go(in, 35); CHECK(r.n(EV_LOW_LV) == 2);
        Run a; In sleep; a.go(sleep, 3); sleep.lv = 11.0; sleep.awake = false; a.go(sleep, 90); CHECK(a.ev.empty());   // asleep: 12 V sags, ignored
        Run c; In chg; c.go(chg, 2); chg.chg = obd::CHG_CHARGING; chg.pack_kw = -10; c.go(chg, 15); c.clear(); chg.lv = 11.5; c.go(chg, 60); CHECK(c.n(EV_LOW_LV) == 0);   // charging: ignored
        Run k; In dip; k.go(dip, 3); dip.lv = 11.5; k.go(dip, 20); dip.lv = 13.8; k.go(dip, 5); dip.lv = 11.5; k.go(dip, 20); CHECK(k.ev.empty());   // a start-up sag shorter than the hold
    }
    {   // battery level: each level once, only the lowest of a jump, re-armed clearly above, never while plugged in
        Run r; In in; in.soc = 50; r.go(in, 3);
        in.soc = 19; r.go(in, 2); CHECK(r.n(EV_LOW_BATTERY) == 1 && r.ev.back().text == "Battery  19%" && r.ev.back().severity == 0);
        in.soc = 18; r.go(in, 5); CHECK(r.n(EV_LOW_BATTERY) == 1);
        in.soc = 9.5; r.go(in, 2); CHECK(r.n(EV_LOW_BATTERY) == 2 && r.ev.back().severity == 1);
        in.soc = 4; r.go(in, 2); CHECK(r.n(EV_LOW_BATTERY) == 3);
        in.soc = 22; r.go(in, 3); in.soc = 19; r.go(in, 2); CHECK(r.n(EV_LOW_BATTERY) == 3);        // 22 is not clearly above 20 (needs 23): still the same low spell
        in.soc = 24; r.go(in, 3); in.soc = 19; r.go(in, 2); CHECK(r.n(EV_LOW_BATTERY) == 4);        // 24 >= 20+3: the 20 level re-armed
        Run j; In big; big.soc = 60; j.go(big, 3); big.soc = 4; j.go(big, 2); CHECK(j.n(EV_LOW_BATTERY) == 1 && j.ev.back().text == "Battery  4%");   // a jump past all three: one toast
        Run s; In low; low.soc = 8; s.go(low, 5); CHECK(s.ev.empty());                              // started already low: the crossed levels are baseline
        low.soc = 4; s.go(low, 2); CHECK(s.n(EV_LOW_BATTERY) == 1);                                  // but the next one still fires
        Run p; In pl; pl.soc = 50; pl.chg = obd::CHG_READY; p.go(pl, 12); p.clear(); pl.soc = 15; p.go(pl, 5); CHECK(p.n(EV_LOW_BATTERY) == 0);   // plugged in: no toast
    }
    {   // preconditioning: only parked and not charging; thermal modes while driving do not count
        Run r; In in; r.go(in, 3);
        in.thermal = obd::THM_HEAT; r.go(in, 19); CHECK(r.n(EV_PRECOND_STARTED) == 0); r.go(in, 3); CHECK(r.n(EV_PRECOND_STARTED) == 1);
        in.thermal = 0; r.go(in, 19); CHECK(r.n(EV_PRECOND_DONE) == 0); r.go(in, 3); CHECK(r.n(EV_PRECOND_DONE) == 1);
        Run d; In drive; drive.speed = 20; d.go(drive, 3); drive.thermal = obd::THM_COOLANT_MAX; d.go(drive, 120); CHECK(d.ev.empty());
        Run c; In chg; c.go(chg, 2); chg.chg = obd::CHG_CHARGING; chg.pack_kw = -80; c.go(chg, 15); c.clear(); chg.thermal = obd::THM_COOLANT_MODERATE; c.go(chg, 120); CHECK(c.n(EV_PRECOND_STARTED) == 0);   // cooling during a fast charge
        Run q; In pq; q.go(pq, 3); pq.chg = obd::CHG_PRE_COND; q.go(pq, 30); CHECK(q.n(EV_PRECOND_STARTED) == 1);                       // the charge state itself
    }
    {   // stale charge state: nothing about plugging fires, and nothing breaks when it comes back
        Run r; In in; r.go(in, 3); in.state_ok = false; in.chg = obd::CHG_CHARGING; r.go(in, 60); CHECK(r.ev.empty());
    }
    {   // the per-event mask and the precondition switch
        EventConfig c; c.mask = ~((1 << EV_PLUGGED) | (1 << EV_UNPLUGGED)); Run r(c); In in; r.go(in, 3); in.chg = obd::CHG_CHARGING; in.pack_kw = -10; r.go(in, 30);
        CHECK(r.n(EV_PLUGGED) == 0 && r.n(EV_CHARGE_STARTED) == 1);
        EventConfig z; z.mask = 0; Run n(z); In i2; n.go(i2, 3); i2.chg = obd::CHG_CHARGING; i2.pack_kw = -10; n.go(i2, 30); CHECK(n.ev.empty());
        EventConfig p; p.precond = false; Run q(p); In i3; q.go(i3, 3); i3.thermal = obd::THM_HEAT; q.go(i3, 60); CHECK(q.n(EV_PRECOND_STARTED) == 0);
    }
    {   // reset() forgets the baseline
        Run r; In in; in.chg = obd::CHG_CHARGING; in.pack_kw = -10; r.go(in, 20); r.d.reset(); in.chg = obd::CHG_NOT_READY; r.go(in, 30); CHECK(r.ev.empty());
    }
    std::printf(fails ? "EVENT TEST FAILED (%d)\n" : "EVENT TEST PASSED (ALL PASSED)\n", fails);
    return fails ? 1 : 0;
}
