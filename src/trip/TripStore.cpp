#include "TripStore.h"
#include <sqlite3.h>
#include <sys/stat.h>
#include <unistd.h>
#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <fstream>

namespace trip {

namespace {
// One REAL column per numeric Record field: the column name (also the JSON key the uploader sends), the member, and the value at or below which "unknown" is stored as NULL.
struct DCol { const char* name; double Record::* p; double none; };
const DCol DCOLS[] = {
    {"coverage", &Record::coverage, -1e300}, {"soc_start", &Record::soc_start, -0.5}, {"soc_end", &Record::soc_end, -0.5},
    {"kwh_remaining_start", &Record::kwh_rem_start, -0.5}, {"kwh_remaining_end", &Record::kwh_rem_end, -0.5}, {"odo_start_km", &Record::odo_start_km, -0.5}, {"odo_end_km", &Record::odo_end_km, -0.5},
    {"t_ext_start_c", &Record::t_ext_start_c, -900}, {"t_ext_end_c", &Record::t_ext_end_c, -900},
    {"distance_km", &Record::dist_km, -1e300}, {"kwh_out", &Record::kwh_out, -1e300}, {"kwh_regen", &Record::kwh_regen, -1e300}, {"max_kph", &Record::max_kph, -1e300}, {"t_pack_max_c", &Record::t_pack_max_c, -900},
    {"kwh_pack", &Record::kwh_pack, -1e300}, {"kwh_by_counter", &Record::kwh_by_soc, -1e300}, {"peak_kw", &Record::peak_kw, -1e300}, {"avg_kw", &Record::avg_kw, -1e300},
    {"charge_s", &Record::charge_s, -1e300}, {"precond_s", &Record::precond_s, -1e300}, {"soc_target", &Record::soc_target, 0}, {"evse_v_avg", &Record::evse_v_avg, 0}, {"evse_a_max", &Record::evse_a_max, 0},
    {"t_pack_start_c", &Record::t_pack_start_c, -900}, {"t_pack_end_c", &Record::t_pack_end_c, -900},
};
constexpr int MAX_LIVE_POINTS = 100000;                        // ~6 days at one point per 5 s; the oldest are dropped past this
constexpr int MAX_TRACK_POINTS = 500000;                       // ~25 MB of stored GPS points (the trips' maps); past this the oldest tracks are dropped

const std::string& fixedCols() { static const std::string s = "id,kind,boot_id,start_mono_ms,end_mono_ms,wall_start,wall_end,wall_est,flags,end_reason,track_points"; return s; }
std::string dcolList() { std::string s; for (const DCol& c : DCOLS) s += std::string(",") + c.name; return s; }

std::string text(sqlite3_stmt* st, int i) { const unsigned char* t = sqlite3_column_text(st, i); return t ? (const char*)t : ""; }
void bindOpt(sqlite3_stmt* st, int i, int64_t v) { if (v > 0) sqlite3_bind_int64(st, i, v); else sqlite3_bind_null(st, i); }   // 0 = unknown wall time

struct Stmt {
    sqlite3_stmt* s = nullptr;
    Stmt(sqlite3* db, const std::string& sql) { if (sqlite3_prepare_v2(db, sql.c_str(), -1, &s, nullptr) != SQLITE_OK) s = nullptr; }
    ~Stmt() { sqlite3_finalize(s); }
    operator sqlite3_stmt*() const { return s; }
};
}  // namespace

TelemetryFlags readTelemetryFlags(const std::string& path) {
    TelemetryFlags f; std::ifstream in(path); if (!in) return f;
    f.enabled = true; std::string line;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        const size_t eq = line.find('='); if (eq == std::string::npos || line[0] == '#') continue;
        std::string k = line.substr(0, eq), v = line.substr(eq + 1);
        auto trim = [](std::string& s) { while (!s.empty() && (s.front() == ' ' || s.front() == '\t')) s.erase(s.begin()); while (!s.empty() && (s.back() == ' ' || s.back() == '\t')) s.pop_back(); };
        trim(k); trim(v);
        const bool on = v == "1" || v == "true" || v == "yes";
        if (k == "pause") f.paused = on; else if (k == "include_track") f.include_track = on; else if (k == "live_url") f.live = !v.empty();
    }
    return f;
}

TripStore::TripStore(std::string dir, std::string conf, size_t cache_n) : dir_(std::move(dir)), conf_(std::move(conf)), cache_n_(cache_n) {}
TripStore::~TripStore() { if (db_) sqlite3_close(db_); }

bool TripStore::exec(const char* sql) { return sqlite3_exec(db_, sql, nullptr, nullptr, nullptr) == SQLITE_OK; }

bool TripStore::open() {
    if (sqlite3_open_v2(dbPath().c_str(), &db_, SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE | SQLITE_OPEN_FULLMUTEX, nullptr) != SQLITE_OK) return false;
    sqlite3_busy_timeout(db_, 5000);                           // the uploader may hold the file for a moment
    ::chmod(dbPath().c_str(), 0640);                           // locations: not world-readable
    std::string schema = "CREATE TABLE IF NOT EXISTS records(seq INTEGER PRIMARY KEY AUTOINCREMENT, id TEXT UNIQUE NOT NULL, kind TEXT NOT NULL, boot_id TEXT,"
                         "start_mono_ms INTEGER, end_mono_ms INTEGER, wall_start INTEGER, wall_end INTEGER, wall_est INTEGER, flags INTEGER, end_reason TEXT, track_points INTEGER";
    for (const DCol& c : DCOLS) schema += std::string(", ") + c.name + " REAL";
    schema += ", up INTEGER);"                                // NULL: not queued for upload, 0: waiting, 1: sent, 2: rejected by the server
              "CREATE TABLE IF NOT EXISTS track(seq INTEGER NOT NULL, i INTEGER NOT NULL, t_s INTEGER, lat REAL, lon REAL, alt_m REAL, kph REAL, heading REAL, PRIMARY KEY(seq, i)) WITHOUT ROWID;"
              "CREATE TABLE IF NOT EXISTS points(seq INTEGER PRIMARY KEY AUTOINCREMENT, boot_id TEXT, mono_ms INTEGER, wall_s INTEGER, lat REAL, lon REAL, alt_m REAL, kph REAL, bearing REAL, soc REAL, kwh REAL);"
              "CREATE TABLE IF NOT EXISTS ckpt(id INTEGER PRIMARY KEY CHECK(id = 1), text TEXT);";
    return exec(schema.c_str());
}

bool TripStore::init() {
    std::lock_guard<std::mutex> l(m_);
    std::string p;                                                                          // mkdir -p
    for (size_t i = 0; i <= dir_.size(); ++i) {
        if (i == dir_.size() || dir_[i] == '/') { if (!p.empty() && p != "/") { if (::mkdir(p.c_str(), 0755) != 0 && errno != EEXIST) return false; } }
        if (i < dir_.size()) p += dir_[i];
    }
    if (::access(dir_.c_str(), W_OK) != 0) return false;
    if (!open()) {                                                                          // unreadable or corrupt: keep it for a look and start fresh
        if (db_) { sqlite3_close(db_); db_ = nullptr; }
        ::rename(dbPath().c_str(), (dbPath() + ".bad").c_str());
        if (!open()) { if (db_) { sqlite3_close(db_); db_ = nullptr; } return false; }
    }
    Stmt st(db_, "SELECT seq," + fixedCols() + dcolList() + " FROM records ORDER BY seq DESC LIMIT " + std::to_string(cache_n_));
    while (st && sqlite3_step(st) == SQLITE_ROW) {
        Record r; int i = 0;
        r.seq = sqlite3_column_int64(st, i++); r.id = text(st, i++); r.kind = text(st, i++) == "charge" ? Record::CHARGE : Record::TRIP; r.boot_id = text(st, i++);
        r.start_mono_ms = sqlite3_column_int64(st, i++); r.end_mono_ms = sqlite3_column_int64(st, i++); r.start_wall_s = sqlite3_column_int64(st, i++); r.end_wall_s = sqlite3_column_int64(st, i++);
        r.wall_est = sqlite3_column_int(st, i++) != 0; r.flags = (unsigned)sqlite3_column_int(st, i++); r.end_reason = text(st, i++); ++i;      // track_points: only the uploader needs it
        for (const DCol& c : DCOLS) { if (sqlite3_column_type(st, i) != SQLITE_NULL) r.*(c.p) = sqlite3_column_double(st, i); ++i; }          // NULL keeps the "unknown" default
        seq_ = std::max(seq_, r.seq);
        cache_.insert(cache_.begin(), std::move(r));
    }
    Stmt mx(db_, "SELECT coalesce(max(seq), 0) FROM records");
    if (mx && sqlite3_step(mx) == SQLITE_ROW) seq_ = std::max<int64_t>(seq_, sqlite3_column_int64(mx, 0));
    return true;
}

bool TripStore::appendPoint(const std::string& boot_id, const LivePoint& p) {
    std::lock_guard<std::mutex> l(m_);
    const TelemetryFlags f = readTelemetryFlags(conf_);
    if (!db_ || !f.enabled || f.paused || !f.include_track || !f.live) return false;
    Stmt st(db_, "INSERT INTO points(boot_id,mono_ms,wall_s,lat,lon,alt_m,kph,bearing,soc,kwh) VALUES(?,?,?,?,?,?,?,?,?,?)");
    if (!st) return false;
    auto num = [&](int i, double v) { if (std::isnan(v)) sqlite3_bind_null(st, i); else sqlite3_bind_double(st, i, v); };
    sqlite3_bind_text(st, 1, boot_id.c_str(), -1, SQLITE_TRANSIENT); sqlite3_bind_int64(st, 2, p.mono_ms);
    if (p.wall_s > 0) sqlite3_bind_int64(st, 3, p.wall_s); else sqlite3_bind_null(st, 3);
    num(4, p.lat); num(5, p.lon); num(6, p.alt_m); num(7, p.kph); num(8, p.bearing); num(9, p.soc); num(10, p.kwh);
    if (sqlite3_step(st) != SQLITE_DONE) return false;
    exec(("DELETE FROM points WHERE seq <= " + std::to_string(sqlite3_last_insert_rowid(db_) - MAX_LIVE_POINTS)).c_str());
    return true;
}

bool TripStore::append(Record r) {
    std::lock_guard<std::mutex> l(m_);
    int64_t merged_seq = 0;                                    // the row this record continues: replaced by the merged record below
    if (merge_gap_s_ > 0 && !cache_.empty() && canMerge(cache_.back(), r, merge_gap_s_)) {
        bool sent = false;
        if (db_) { Stmt q(db_, "SELECT up FROM records WHERE seq = ?"); if (q) { sqlite3_bind_int64(q, 1, cache_.back().seq); sent = sqlite3_step(q) == SQLITE_ROW && (sqlite3_column_int(q, 0) == 1 || sqlite3_column_int(q, 0) == 2) && sqlite3_column_type(q, 0) != SQLITE_NULL; } }
        if (!sent) {
            Record prev = std::move(cache_.back()); cache_.pop_back();
            if (prev.kind == Record::TRIP && prev.track.empty()) trackLocked(prev.id, prev.track);   // after a restart the cache has no tracks: the queued ones are in the database
            merged_seq = prev.seq; r = mergeRecords(prev, r);
        }
    }
    const TelemetryFlags f = readTelemetryFlags(conf_);
    const bool queue = f.enabled && !f.paused, with_track = f.include_track && r.kind == Record::TRIP && !r.track.empty();   // the track is kept for the trip's map whether or not it is uploaded (include_track=0 turns location off altogether)
    bool ok = false;
    if (db_ && exec("BEGIN IMMEDIATE")) {
        if (merged_seq) { exec(("DELETE FROM track WHERE seq = " + std::to_string(merged_seq)).c_str()); exec(("DELETE FROM records WHERE seq = " + std::to_string(merged_seq)).c_str()); }
        const std::string cols = fixedCols() + dcolList() + ",up";
        std::string qs = "?"; for (size_t n = std::count(cols.begin(), cols.end(), ','); n > 0; --n) qs += ",?";
        {
            Stmt st(db_, "INSERT INTO records(" + cols + ") VALUES(" + qs + ")");
            if (st) {
                int i = 1;
                sqlite3_bind_text(st, i++, r.id.c_str(), -1, SQLITE_TRANSIENT); sqlite3_bind_text(st, i++, r.kind == Record::CHARGE ? "charge" : "trip", -1, SQLITE_STATIC);
                sqlite3_bind_text(st, i++, r.boot_id.c_str(), -1, SQLITE_TRANSIENT);
                sqlite3_bind_int64(st, i++, r.start_mono_ms); sqlite3_bind_int64(st, i++, r.end_mono_ms); bindOpt(st, i++, r.start_wall_s); bindOpt(st, i++, r.end_wall_s);
                sqlite3_bind_int(st, i++, r.wall_est ? 1 : 0); sqlite3_bind_int(st, i++, (int)r.flags); sqlite3_bind_text(st, i++, r.end_reason.c_str(), -1, SQLITE_TRANSIENT);
                sqlite3_bind_int64(st, i++, (int64_t)r.track.size());
                for (const DCol& c : DCOLS) { const double v = r.*(c.p); if (v <= c.none) sqlite3_bind_null(st, i++); else sqlite3_bind_double(st, i++, v); }
                if (queue) sqlite3_bind_int(st, i++, 0); else sqlite3_bind_null(st, i++);
                ok = sqlite3_step(st) == SQLITE_DONE;
            }
        }
        if (ok) r.seq = sqlite3_last_insert_rowid(db_);
        if (ok && with_track) {
            Stmt tp(db_, "INSERT INTO track(seq,i,t_s,lat,lon,alt_m,kph,heading) VALUES(?,?,?,?,?,?,?,?)");
            ok = tp != nullptr;
            for (size_t k = 0; ok && k < r.track.size(); ++k) {
                const Point& p = r.track[k]; sqlite3_reset(tp);
                sqlite3_bind_int64(tp, 1, r.seq); sqlite3_bind_int64(tp, 2, (int64_t)k); sqlite3_bind_int(tp, 3, p.t_s); sqlite3_bind_double(tp, 4, p.lat); sqlite3_bind_double(tp, 5, p.lon);
                sqlite3_bind_double(tp, 6, p.alt_m); sqlite3_bind_double(tp, 7, p.kph); sqlite3_bind_double(tp, 8, p.hdg);
                ok = sqlite3_step(tp) == SQLITE_DONE;
            }
        }
        ok = ok && exec("COMMIT");
        if (!ok) exec("ROLLBACK");
    }
    if (ok) {                                                  // keep the stored GPS points bounded: the oldest track goes first
        for (;;) {
            Stmt c(db_, "SELECT count(*) FROM track");
            if (!c || sqlite3_step(c) != SQLITE_ROW || sqlite3_column_int(c, 0) <= MAX_TRACK_POINTS) break;
            if (!exec("DELETE FROM track WHERE seq = (SELECT min(seq) FROM track)")) break;
        }
    }
    r.seq = ok ? r.seq : ++seq_;
    seq_ = std::max(seq_, r.seq);
    cache_.push_back(std::move(r));
    if (cache_.size() > cache_n_) cache_.erase(cache_.begin(), cache_.end() - (long)cache_n_);
    return ok;
}

std::vector<Record> TripStore::recent(size_t n, bool with_tracks) const {
    std::lock_guard<std::mutex> l(m_);
    std::vector<Record> v; v.reserve(std::min(n, cache_.size()));
    for (auto it = cache_.rbegin(); it != cache_.rend() && v.size() < n; ++it) { v.push_back(*it); if (!with_tracks) v.back().track.clear(); }
    return v;
}

bool TripStore::track(const std::string& id, std::vector<Point>& out) const { std::lock_guard<std::mutex> l(m_); return trackLocked(id, out); }

bool TripStore::trackLocked(const std::string& id, std::vector<Point>& out) const {
    for (const Record& r : cache_) if (r.id == id && !r.track.empty()) { out = r.track; return true; }
    if (!db_) return false;
    Stmt st(db_, "SELECT t_s,lat,lon,alt_m,kph,heading FROM track WHERE seq = (SELECT seq FROM records WHERE id = ?) ORDER BY i");
    if (!st) return false;
    sqlite3_bind_text(st, 1, id.c_str(), -1, SQLITE_TRANSIENT);
    out.clear();
    while (sqlite3_step(st) == SQLITE_ROW) { Point p; p.t_s = sqlite3_column_int(st, 0); p.lat = sqlite3_column_double(st, 1); p.lon = sqlite3_column_double(st, 2); p.alt_m = sqlite3_column_double(st, 3); p.kph = sqlite3_column_double(st, 4); p.hdg = sqlite3_column_double(st, 5); out.push_back(p); }
    return !out.empty();
}

bool TripStore::writeCheckpoint(const std::string& text) {
    std::lock_guard<std::mutex> l(m_);
    if (!db_) return false;
    if (text.empty()) return exec("DELETE FROM ckpt");
    Stmt st(db_, "INSERT OR REPLACE INTO ckpt(id, text) VALUES(1, ?)");
    if (!st) return false;
    sqlite3_bind_text(st, 1, text.c_str(), (int)text.size(), SQLITE_TRANSIENT);
    return sqlite3_step(st) == SQLITE_DONE;
}

std::string TripStore::readCheckpoint() const {
    std::lock_guard<std::mutex> l(m_);
    if (!db_) return "";
    Stmt st(db_, "SELECT text FROM ckpt WHERE id = 1");
    return st && sqlite3_step(st) == SQLITE_ROW ? text(st, 0) : "";
}

}  // namespace trip
