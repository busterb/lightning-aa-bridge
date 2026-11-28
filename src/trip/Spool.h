#pragma once
// The telemetry spool: finished trip/charge records (a trip carries its GPS track), written as one JSON file each under <dir>/spool/ until the uploader
// (scripts/aa-bridge-upload.py) gets a 2xx from the server and deletes them. The bridge never talks to the network.
//
// Gating (privacy): nothing is spooled unless /etc/aa-bridge/telemetry.conf exists; `pause=1` there stops spooling; `include_track=0` there means no GPS
// track is ever written. Files are written atomically (tmp + fsync + rename + directory fsync); a leftover *.tmp from a power cut is ignored and removed.
// Every file has a unique `id` (the server's idempotency key). The spool is capped: past max_mb the oldest files go first.
#include <cstdint>
#include <mutex>
#include <string>
#include <vector>
#include "TripLog.h"

namespace trip {

struct TelemetryFlags { bool enabled = false, paused = false, include_track = true; };
TelemetryFlags readTelemetryFlags(const std::string& conf_path);   // enabled = the file exists; only pause= and include_track= are read (never the token)

class Spool {
public:
    Spool(std::string dir, int max_mb, std::string conf_path, std::string device = "aa-bridge");
    bool init();                                                    // create <dir>/spool and remove stale tmp files
    bool active() const;                                            // telemetry configured and not paused (checked each call: the user can create the file at any time)
    int enqueue(const Record& r);                                   // one record file (a trip with its track unless include_track=0); returns files written (0 when gated off or on error)
    struct Stat { size_t files = 0; uint64_t bytes = 0; };
    Stat stat() const;
    void enforceCap();
    std::string spoolDir() const { return dir_ + "/spool"; }

    static std::string recordJson(const Record& r, const std::string& device, bool with_track = false);

private:
    std::string dir_, conf_, device_; int max_mb_; mutable std::mutex m_;
    bool writeFile(const std::string& name, const std::string& body);
};

}  // namespace trip
