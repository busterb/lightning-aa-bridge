#pragma once
// Files for the trip log: trips.csv and charges.csv (one row per finished record, a version column and a header, SI units on disk, '.' decimals whatever the
// locale), rotation (the file is renamed to .1 and a fresh one started when it passes max_kb), the in-progress checkpoint (tmp + fsync + rename + directory
// fsync, like the prefs file), and an in-memory cache of the newest records for the on-screen Trips tab. Safe to call from a worker thread; a read of the
// cache from the UI thread takes the same mutex. A torn last line (power cut mid-append) is simply skipped when loading.
#include <cstdint>
#include <mutex>
#include <string>
#include <vector>
#include "TripLog.h"

namespace trip {

class TripStore {
public:
    TripStore(std::string dir, int max_kb, size_t cache_n = 40);
    bool init();                                            // create the directory, read the newest records (and the highest seq) back; false if unusable
    bool ready() const { return ready_; }
    bool append(Record r);                                  // assigns r.seq, writes the CSV row, caches it; false on a write error (the record stays cached)
    std::vector<Record> recent(size_t n, bool with_tracks = false) const;   // newest first, trips and charges together; tracks exist only for records finished since this boot
    bool track(const std::string& id, std::vector<Point>& out) const;       // the GPS track of a record finished since this boot (the CSV rows do not hold tracks)
    bool writeCheckpoint(const std::string& text);          // atomic; an empty text removes the checkpoint
    std::string readCheckpoint() const;                     // "" if none
    const std::string& dir() const { return dir_; }

    static std::string header(Record::Kind k);
    static std::string row(const Record& r);                // one CSV line (with the newline)
    static bool parseRow(Record::Kind k, const std::string& header, const std::string& line, Record& out);   // header-driven: tolerates added/reordered columns

private:
    std::string dir_; int max_kb_; size_t cache_n_; bool ready_ = false;
    mutable std::mutex m_; std::vector<Record> cache_; int64_t seq_ = 0;
    bool appendLine(const std::string& file, const std::string& head, const std::string& line);
    void loadFile(const std::string& path, Record::Kind k, std::vector<Record>& out) const;
};

}  // namespace trip
