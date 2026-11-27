#include "EventDetector.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <sstream>

namespace trip {

const char* eventName(EventType t) {
    static const char* n[] = {"charge-started", "charge-complete", "charge-fault", "plugged", "unplugged", "high-pack-temp", "low-12v", "low-battery", "precondition-started", "precondition-done"};
    return t >= 0 && t < EV_COUNT ? n[t] : "?";
}

EventConfig EventConfig::from(const Config& c) {
    EventConfig e;
    e.pack_temp_hi_c = c.ev_pack_temp_hi_c; e.pack_temp_rearm_c = c.ev_pack_temp_rearm_c;
    e.lv_low_v = c.ev_lv_low_v; e.lv_rearm_v = c.ev_lv_rearm_v; e.lv_hold_s = c.ev_lv_hold_s;
    e.batt_levels = parseLevels(c.ev_batt_levels); e.precond = c.ev_precond_toast; e.mask = c.ev_events_mask;
    return e;
}

std::vector<int> parseLevels(const std::string& s) {
    std::vector<int> v; std::stringstream ss(s); std::string tok;
    while (std::getline(ss, tok, ',')) {
        char* end = nullptr; const long x = std::strtol(tok.c_str(), &end, 10);
        if (end != tok.c_str() && x >= 1 && x <= 99 && std::find(v.begin(), v.end(), (int)x) == v.end()) v.push_back((int)x);
    }
    std::sort(v.begin(), v.end(), [](int a, int b) { return a > b; });
    return v;
}

EventDetector::EventDetector(EventConfig c) : cfg_(std::move(c)) { level_fired_.assign(cfg_.batt_levels.size(), false); }

void EventDetector::reset() {
    baseline_ = false; plugged_ = charging_ = pre_ = false; fault_armed_ = hot_armed_ = lv_armed_ = true;
    for (Hold* h : {&plug_on_, &plug_off_, &chg_on_, &chg_off_, &fault_on_, &fault_off_, &hot_, &lv_, &pre_on_, &pre_off_}) h->clear();
    level_fired_.assign(cfg_.batt_levels.size(), false);
}

std::vector<Event> EventDetector::tick(const obd::Snapshot& s) {
    std::vector<Event> out;
    const int64_t now = s.now_ms;
    auto emit = [&](EventType t, int sev, int icon, std::string text, double value) {
        if (cfg_.mask != -1 && !(cfg_.mask & (1 << t))) return;                 // -1 = every event; any other value is a bit mask (a mask with high bits set is negative too)
        if ((t == EV_PRECOND_STARTED || t == EV_PRECOND_DONE) && !cfg_.precond) return;
        Event e; e.type = t; e.severity = sev; e.icon = icon; e.text = std::move(text); e.value = value; e.mono_ms = now; out.push_back(std::move(e));
    };
    auto fmt = [](const char* f, double a) { char b[96]; std::snprintf(b, sizeof b, f, a); return std::string(b); };
    const bool state_ok = s.chg_state.fresh(now, 30000);
    const double speed = s.speed_mps.fresh(now, 5000) ? s.speed_mps.v : 0.0;
    const bool pre_now = s.vehicle_awake && speed < 1.0 && !s.charging() && s.preconditioning();      // thermal modes also run while driving and while fast charging: not "preconditioning"

    if (!baseline_) {                                   // the first sample with a charge state only records where things stand
        if (!state_ok) return out;
        plugged_ = s.plugged(); charging_ = s.charging(); pre_ = pre_now;
        if (s.t_max.fresh(now, 40000) && s.t_max.v > cfg_.pack_temp_hi_c) hot_armed_ = false;
        if (s.lv_v.fresh(now, 10000) && s.lv_v.v < cfg_.lv_low_v) lv_armed_ = false;
        if (s.chg_state.fresh(now, 30000) && (int)s.chg_state.v == obd::CHG_FAULT) fault_armed_ = false;
        if (s.soc.fresh(now, 10000)) for (size_t i = 0; i < cfg_.batt_levels.size(); ++i) level_fired_[i] = s.soc.v <= cfg_.batt_levels[i];
        baseline_ = true;
        return out;
    }

    if (state_ok) {
        // ---- plugged / unplugged
        const bool plug = s.plugged();
        if (!plugged_ && plug_on_.held(plug, now, 5000)) { plugged_ = true; plug_off_.clear(); emit(EV_PLUGGED, 0, 1, "Plugged in", 0); }
        else if (plugged_ && plug_off_.held(!plug, now, 10000)) { plugged_ = false; plug_on_.clear(); emit(EV_UNPLUGGED, 0, 1, "Unplugged", 0); }
        // ---- charging started / complete
        const bool chg = s.charging();
        if (!charging_ && chg_on_.held(chg, now, 10000)) {
            charging_ = true; chg_off_.clear();
            const double kw = s.pack_kw.fresh(now, 5000) ? std::fabs(s.pack_kw.v) : 0.0;
            emit(EV_CHARGE_STARTED, 0, 1, kw > 0.5 ? fmt("Charging  %.1f kW", kw) : std::string("Charging started"), kw);
        } else if (charging_ && chg_off_.held(!chg, now, 5000)) {
            charging_ = false; chg_on_.clear();
            const bool done = ((int)s.chg_state.v == obd::CHG_DONE) || (s.soc.fresh(now, 10000) && s.soc_target.fresh(now, 120000) && s.soc.v >= s.soc_target.v - 1.0);
            if (done) emit(EV_CHARGE_COMPLETE, 0, 1, s.soc.fresh(now, 10000) ? fmt("Charging complete  %.0f%%", s.soc.v) : std::string("Charging complete"), s.soc.v);
        }
        // ---- charge fault (fires once per fault; re-arms after a minute without one)
        const bool fault = (int)s.chg_state.v == obd::CHG_FAULT;
        if (fault_armed_ && fault_on_.held(fault, now, 5000)) { fault_armed_ = false; fault_off_.clear(); emit(EV_CHARGE_FAULT, 2, 3, "Charging fault", 0); }
        else if (!fault_armed_ && fault_off_.held(!fault, now, 60000)) { fault_armed_ = true; fault_on_.clear(); }
        // ---- preconditioning
        if (!pre_ && pre_on_.held(pre_now, now, 20000)) { pre_ = true; pre_off_.clear(); emit(EV_PRECOND_STARTED, 0, 2, "Preconditioning battery", 0); }
        else if (pre_ && pre_off_.held(!pre_now, now, 20000)) { pre_ = false; pre_on_.clear(); emit(EV_PRECOND_DONE, 0, 2, "Preconditioning done", 0); }
    }
    // ---- battery hot (the hottest module, not the single pack sensor)
    if (s.t_max.fresh(now, 40000)) {
        const bool hot = s.t_max.v > cfg_.pack_temp_hi_c;
        if (hot_armed_ && hot_.held(hot, now, 10000)) { hot_armed_ = false; emit(EV_HIGH_PACK_TEMP, 1, 3, fmt("Battery hot  %.0f\xc2\xb0" "F", s.t_max.v * 9.0 / 5.0 + 32.0), s.t_max.v); }
        else if (!hot_armed_ && s.t_max.v < cfg_.pack_temp_rearm_c) { hot_armed_ = true; hot_.clear(); }
    }
    // ---- 12 V battery low (only meaningful while awake and not charging: it sags at start-up and rises while charging)
    if (s.lv_v.fresh(now, 10000) && s.vehicle_awake && !charging_) {
        const bool low = s.lv_v.v < cfg_.lv_low_v;
        if (lv_armed_ && lv_.held(low, now, (int64_t)cfg_.lv_hold_s * 1000)) { lv_armed_ = false; emit(EV_LOW_LV, 1, 3, fmt("12 V battery low  %.1f V", s.lv_v.v), s.lv_v.v); }
        else if (!lv_armed_ && s.lv_v.v > cfg_.lv_rearm_v) { lv_armed_ = true; lv_.clear(); }
    } else lv_.clear();
    // ---- battery level while unplugged: each level fires once per drive; a jump past several announces only the lowest
    if (s.soc.fresh(now, 10000)) {
        int lowest = -1;
        for (size_t i = 0; i < cfg_.batt_levels.size(); ++i) {
            const double lv = cfg_.batt_levels[i];
            if (level_fired_[i] && s.soc.v >= lv + 3.0) level_fired_[i] = false;                    // hysteresis: re-arms once clearly above (also while charging)
            else if (!level_fired_[i] && s.soc.v <= lv && s.soc.v > 0.0) { level_fired_[i] = true; if (!plugged_) lowest = (int)i; }
        }
        if (lowest >= 0) emit(EV_LOW_BATTERY, cfg_.batt_levels[lowest] <= 10 ? 1 : 0, 3, fmt("Battery  %.0f%%", s.soc.v), s.soc.v);
    }
    return out;
}

}  // namespace trip
