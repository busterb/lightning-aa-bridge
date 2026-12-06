#pragma once
// Trip and charge-session statistics computed from the live OBD samples (1 Hz) and the truck's sensor channel. Pure logic: no files, no threads, no clock of
// its own (time is Snapshot::now_ms, the wall clock is handed in and may be "unknown"). TripStore does the files.
//
// Nothing is recorded while the wall clock is unknown (wall_s 0 in tick()): the bridge only passes a time once NTP has synced it, so every record has real start and
// end times and the gap between two records can be measured, whatever happened in between (restarts, power cycles).
// Trip: starts after a few seconds of movement while not plugged in, ends after park_s without movement (or the cable going in, or the truck going to sleep).
// Charge: starts when charging has held for 10 s, ends when unplugged, done or faulted. The two never overlap.
// Energy is the integral of pack power over NEW samples only (Field::at_ms advances), split into discharge and regen; an OBD dropout is a gap, not a guess.
// Distance is the integral of speed (the odometer is whole km and is only a cross-check). The pack-power sign is the unverified one: ev_pack_sign flips it and a
// session whose numbers look backwards is flagged F_SIGN_SUSPECT instead of being trusted.
#include <cstdint>
#include <string>
#include <vector>
#include "../obd/Obd.h"
#include "../vehicle/VehicleSnapshot.h"

namespace trip {

struct Point { int t_s = 0; double lat = 0, lon = 0, alt_m = 0, kph = 0, hdg = 0; };

enum Flag : unsigned { F_SIGN_SUSPECT = 1, F_POWER_LOSS = 2, F_DIST_MISMATCH = 4, F_TRACK_CUT = 8, F_LOW_COVERAGE = 16 };

struct Record {
    enum Kind { TRIP = 0, CHARGE = 1 } kind = TRIP;
    int64_t seq = 0;                    // global order across boots (assigned by TripStore); 0 until stored
    std::string id;                     // "<boot8>-<n>": unique, the idempotency key for the server
    std::string boot_id;
    int64_t start_mono_ms = 0, end_mono_ms = 0;   // steady clock of the boot it happened in
    int64_t start_wall_s = 0, end_wall_s = 0;     // 0 = unknown (the Pi has no RTC); wall_est = start derived from the end
    bool wall_est = false;
    double dist_km = 0, odo_start_km = -1, odo_end_km = -1;
    double kwh_out = 0, kwh_regen = 0;            // trip: discharge and regen (kWh, positive numbers)
    double kwh_pack = 0, kwh_by_soc = 0;          // charge: energy into the pack (integral) and the change of the truck's energy_kwh counter
    double soc_start = -1, soc_end = -1, soc_target = -1;
    double kwh_rem_start = -1, kwh_rem_end = -1;
    double max_kph = 0, peak_kw = 0, avg_kw = 0, charge_s = 0, precond_s = 0;
    double evse_v_avg = 0, evse_a_max = 0;
    double t_ext_start_c = -999, t_ext_end_c = -999, t_pack_start_c = -999, t_pack_end_c = -999, t_pack_max_c = -999;
    double coverage = 0;                          // fraction of the time with fresh pack power
    unsigned flags = 0;
    std::string end_reason;                       // trip: parked | plugged | asleep | power-loss; charge: complete | unplugged | fault | power-loss
    std::vector<Point> track;                     // trips: about one point per track_interval_s
    double duration_s() const { return (end_mono_ms - start_mono_ms) / 1000.0; }
    double net_kwh() const { return kwh_out - kwh_regen; }
    double mi_per_kwh() const;                    // 0 when it cannot be computed (no net energy)
};

class TripLog {
public:
    struct Cfg {
        int park_s = 120;               // a trip ends after this long without movement
        int min_trip_m = 200;           // shorter trips are discarded
        double pack_sign = 1.0;         // +1: pack_a positive = discharge (assumed)
        int track_interval_s = 2;
        int max_gap_ms = 5000;          // longer gaps between power samples are not integrated
        size_t max_track_points = 20000;
        std::string boot_id;            // identifies this boot (record ids, and which checkpoint belongs to whom)
    };
    explicit TripLog(Cfg c);

    // Call once per second with ONE snapshot. v may be null. wall_s is the wall clock, 0 if it cannot be trusted.
    void tick(const obd::Snapshot& s, const vehicle::Snapshot* v, int64_t wall_s);

    std::vector<Record> drain();                // finished records since the last call (oldest first)
    bool tripOpen() const { return trip_.active; }
    bool chargeOpen() const { return charge_.active; }
    Record currentTrip() const;                 // live statistics (a copy without the track); only meaningful while tripOpen()
    Record currentCharge() const;

    std::string checkpoint() const;             // text form of whatever is open ("" if nothing)
    bool restore(const std::string& text);      // an open record from before a power loss is finished as POWER_LOSS and queued for drain(); true if there was one
    void flush(int64_t wall_s);                 // clean shutdown: finish what is open

private:
    struct Open {
        bool active = false; Record r;
        int64_t last_pack_at = 0, last_tick_ms = 0, covered_ms = 0, last_move_ms = 0, last_point_ms = 0, chg_ms = 0, pre_ms = 0;
        double last_kw = 0, dist_m = 0, net_kwh_in = 0, evse_v_sum = 0; int64_t evse_v_n = 0;
    };
    Cfg cfg_;
    Open trip_, charge_;
    std::vector<Record> done_;
    int64_t last_now_ = 0, wall_valid_start_ = 0;
    // start candidates (debounce)
    int move_ticks_ = 0; int64_t chg_cand_since_ = 0; bool chg_cand_ = false;
    double cand_soc_ = -1, cand_kwh_ = -1, cand_tpack_ = -999, cand_odo_ = -1, cand_text_ = -999; int64_t cand_wall_ = 0;
    int64_t plug_since_ = 0, unplug_since_ = 0, done_since_ = 0, fault_since_ = 0, asleep_since_ = 0;

    Record live(const Open& o, bool with_track) const;          // the record as it stands now, derived fields filled in
    void startTrip(const obd::Snapshot& s, int64_t wall_s);
    void startCharge(const obd::Snapshot& s, int64_t wall_s);
    void feed(Open& o, const obd::Snapshot& s, bool charge);
    void finish(Open& o, const obd::Snapshot* s, int64_t wall_s, const char* reason, int64_t end_mono_ms);
    // Unique across service restarts within one boot: the start time (monotonic ms since boot) cannot repeat. A per-run counter did repeat: after a restart the next trip was
    // "<boot>-1" again, the unique id in trips.db refused it and the whole trip was silently lost.
    std::string newId(char kind, int64_t start_mono_ms) { return cfg_.boot_id.substr(0, 8) + "-" + kind + std::to_string(start_mono_ms); }
};

// Consecutive records of one kind that are close in time are one record ("from start", like a car's trip counter): canMerge says whether `b` (the newer) continues `a`
// when its start is at most gap_s after the end of `a` on the wall clock (both must be known); mergeRecords sums the energies and distances, keeps a's start and b's end,
// shifts b's GPS track onto a's timeline, and recomputes the flags that depend on the totals.
bool canMerge(const Record& a, const Record& b, int gap_s);
Record mergeRecords(const Record& a, const Record& b);

std::string serializeRecord(const Record& r);                // key=value lines (the checkpoint format)
bool parseRecord(const std::string& text, Record& r);

}  // namespace trip
