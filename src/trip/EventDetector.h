#pragma once
// Turns the 1 Hz stream of OBD snapshots into discrete events (charge started/complete/fault, plugged/unplugged, battery hot, 12 V low, battery low,
// preconditioning) for the on-screen toasts and, later, the trip log. Pure: no I/O, no clock of its own (time is Snapshot::now_ms).
// Rules: every transition must hold for a few seconds (debounce) and noisy thresholds have hysteresis (fire once, re-arm well away from the limit);
// nothing fires from a stale field; the first sample only sets the baseline (booting while already plugged in announces nothing); a rule never repeats
// for the same condition.
#include <cstdint>
#include <string>
#include <vector>
#include "../Config.h"
#include "../obd/Obd.h"

namespace trip {

enum EventType { EV_CHARGE_STARTED = 0, EV_CHARGE_COMPLETE, EV_CHARGE_FAULT, EV_PLUGGED, EV_UNPLUGGED, EV_HIGH_PACK_TEMP, EV_LOW_LV, EV_LOW_BATTERY,
                 EV_PRECOND_STARTED, EV_PRECOND_DONE, EV_COUNT };
const char* eventName(EventType t);

struct Event {
    EventType type = EV_PLUGGED;
    int severity = 0;           // 0 info, 1 warning, 2 fault
    int icon = 0;               // hint for the toast: 0 none, 1 bolt, 2 preconditioning, 3 warning
    std::string text;           // one line, ready to show
    double value = 0;           // the number behind it (kW, degrees C, volts, percent)
    int64_t mono_ms = 0;        // Snapshot::now_ms when it fired
};

struct EventConfig {
    double pack_temp_hi_c = 45, pack_temp_rearm_c = 40;
    double lv_low_v = 11.8, lv_rearm_v = 12.3; int lv_hold_s = 30;
    std::vector<int> batt_levels = {20, 10, 5};
    bool precond = true;
    int mask = -1;              // bit per EventType; -1 = all
    static EventConfig from(const Config& c);
};

std::vector<int> parseLevels(const std::string& s);     // "20,10,5" -> {20,10,5}: 1..99, unique, high to low, junk ignored

class EventDetector {
public:
    explicit EventDetector(EventConfig c = EventConfig());
    std::vector<Event> tick(const obd::Snapshot& s);
    void reset();               // forget the baseline (a new adapter, a new session)
private:
    struct Hold {               // true once `cond` has been continuously true for ms
        bool cand = false; int64_t since = 0;
        bool held(bool cond, int64_t now, int64_t ms) { if (cond != cand) { cand = cond; since = now; } return cand && now - since >= ms; }
        void clear() { cand = false; since = 0; }
    };
    EventConfig cfg_;
    bool baseline_ = false;
    bool plugged_ = false, charging_ = false, pre_ = false;
    Hold plug_on_, plug_off_, chg_on_, chg_off_, fault_on_, fault_off_, hot_, lv_, pre_on_, pre_off_;
    bool fault_armed_ = true, hot_armed_ = true, lv_armed_ = true;
    std::vector<bool> level_fired_;
};

}  // namespace trip
