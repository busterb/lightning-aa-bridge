#pragma once
// Everything the truck reports on the Android Auto SENSOR CHANNEL, merged over time. One batch from the truck carries only some of these, so MdSession keeps
// one Snapshot, overwrites the fields a batch contains and hands out copies. Like obd::Snapshot every value carries the time it was last updated (steady clock,
// same origin, milliseconds) so a page can show a dash for a value that is gone stale instead of a frozen number.
#include <cstdint>
#include <mutex>
#include <string>
#include <vector>

namespace vehicle {

template <class T>
struct Val {
    T v{};
    int64_t at_ms = 0;      // steady-clock ms of the last update; 0 = never
    bool ok = false;
    void set(T x, int64_t now_ms) { v = x; at_ms = now_ms; ok = true; }
    bool fresh(int64_t now_ms, int max_age_ms) const { return ok && now_ms - at_ms <= max_age_ms; }
};

// One value found by the generic wire-format walker (sensor types our protobuf library has no schema for: 23 and 24 on a Lightning).
struct RawItem {
    std::string path;       // field numbers from the top: "1.2.1"
    char kind = 'v';        // 'v' varint, 'f' 32-bit (f holds it as a float, i the raw bits), 'd' 64-bit (f as a double, i the raw bits), 'b' length-delimited leaf (i = its length)
    int64_t i = 0;
    double f = 0;
};

struct Snapshot {
    int64_t now_ms = 0;                     // when this copy was taken

    // type 3 speed
    Val<double> speed_mps;
    Val<bool> cruise_engaged;
    Val<double> cruise_set_mps;
    // type 8 gear (the enum value as sent: 0 neutral, 100 drive, 101 park, 102 reverse), type 7 parking brake, type 10 night mode, type 13 driving status mask
    Val<int> gear;
    Val<bool> parking_brake;
    Val<bool> night;
    Val<int> driving_status;
    // type 6 fuel (on an EV: the battery level the truck declares). range as sent, metres by the protocol; confirm against the dashboard
    Val<double> fuel_level;
    Val<double> range_m;
    Val<bool> low_fuel;
    // type 1 location
    Val<double> lat, lon;                   // degrees
    Val<double> alt_m, accuracy_m;
    Val<double> loc_speed_mps, bearing_deg;
    Val<uint64_t> gps_time;                 // the protocol's timestamp field if the truck fills it (the field is marked deprecated, so often absent)
    // type 21 GPS satellites
    Val<int> sats_in_use, sats_in_view;
    // types the protobuf library does not know: the last payloads and what the walker found in them
    Val<std::string> raw23, raw24;
    std::vector<RawItem> items23, items24;
};

// The newest snapshot, written by the truck-session thread and read by the 1 Hz tick (trip log) and the UI.
class Latest {
public:
    void set(const Snapshot& s) { std::lock_guard<std::mutex> l(m_); s_ = s; have_ = true; }
    Snapshot get() const { std::lock_guard<std::mutex> l(m_); return s_; }
    bool have() const { std::lock_guard<std::mutex> l(m_); return have_; }
private:
    mutable std::mutex m_; Snapshot s_; bool have_ = false;
};

}  // namespace vehicle
