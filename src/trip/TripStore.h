#pragma once
#include <cmath>
// The trip log: one SQLite file, <dir>/trips.db. Finished trips and charge sessions (SI units, '.' numbers whatever the locale), the in-progress checkpoint,
// and the GPS tracks (plus the "not uploaded yet" flag) of records the user's server should get. SQLite's journal makes every write atomic, so a power cut
// leaves the last committed state: no torn lines, no temp files, no rotation. Export to CSV: see BUILDING.md. Safe to call from a worker thread; the UI reads the
// newest records from an in-memory cache under the same mutex.
//
// Telemetry gating (privacy): a record is queued for upload (up=0) only while /etc/aa-bridge/telemetry.conf exists and does not say pause=1, and its GPS track is
// written to the database only when include_track is on too. Otherwise the track lives in memory for the Trips tab and is gone after a restart.
// scripts/aa-bridge-upload.py reads the queue, sets up=1 (or 2: the server rejected it) and deletes the track rows.
#include <cstdint>
#include <mutex>
#include <string>
#include <vector>
#include "TripLog.h"

struct sqlite3;

namespace trip {

struct TelemetryFlags { bool enabled = false, paused = false, include_track = true, live = false; };   // live: live_url= is set (the position sender is configured)
struct LivePoint { int64_t mono_ms = 0, wall_s = 0; double lat = 0, lon = 0, alt_m = NAN, kph = NAN, bearing = NAN, soc = NAN, kwh = NAN; };   // NAN = unknown; wall_s 0 = the clock was not set
TelemetryFlags readTelemetryFlags(const std::string& conf_path);   // enabled = the file exists; only pause=, include_track= and whether live_url= is set are read (never the token or the URLs)

class TripStore {
public:
    TripStore(std::string dir, std::string telemetry_conf, size_t cache_n = 40);
    ~TripStore();
    bool init();                                            // create the directory and database, read the newest records back; false if unusable (a corrupt file is set aside as trips.db.bad)
    bool ready() const { return db_ != nullptr; }
    // A record that continues the newest one (same kind, starts within `s` seconds of its end: canMerge) is merged into it instead of being added: one trip for a day of
    // short stops, one charge for a session that a restart split. Never into a record the uploader already sent (the server keeps the first copy of an id). 0 = off.
    void setMergeGap(int s) { std::lock_guard<std::mutex> l(m_); merge_gap_s_ = s; }
    bool append(Record r);                                  // assigns r.seq; false on a write error (the record stays in the cache)
    std::vector<Record> recent(size_t n, bool with_tracks = false) const;   // newest first, trips and charges together
    bool track(const std::string& id, std::vector<Point>& out) const;       // the GPS track of a record: from memory, else from the queue in the database
    bool appendPoint(const std::string& boot_id, const LivePoint& p);      // a position for scripts/aa-bridge-live.py; only while telemetry is on, not paused, include_track is on and live_url is set (the sender deletes rows it delivered)
    bool writeCheckpoint(const std::string& text);          // an empty text removes the checkpoint
    std::string readCheckpoint() const;                     // "" if none
    const std::string& dir() const { return dir_; }
    std::string dbPath() const { return dir_ + "/trips.db"; }

private:
    std::string dir_, conf_; size_t cache_n_; int merge_gap_s_ = 0;
    sqlite3* db_ = nullptr;
    mutable std::mutex m_; std::vector<Record> cache_; int64_t seq_ = 0;
    bool open();
    bool trackLocked(const std::string& id, std::vector<Point>& out) const;   // track(): the caller holds m_
    bool exec(const char* sql);
};

}  // namespace trip
