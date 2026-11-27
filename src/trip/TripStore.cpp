#include "TripStore.h"
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#include <algorithm>
#include <cerrno>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <functional>
#include <sstream>

namespace trip {

namespace {
struct Col { const char* name; std::function<std::string(const Record&)> get; std::function<void(Record&, const std::string&)> set; };
std::string num(double x, const char* f = "%.4f") { char b[48]; std::snprintf(b, sizeof b, f, x); return b; }
std::string i64s(int64_t x) { return std::to_string((long long)x); }
double dbl(const std::string& s) { return std::strtod(s.c_str(), nullptr); }
int64_t i64(const std::string& s) { return (int64_t)std::strtoll(s.c_str(), nullptr, 10); }
std::string esc(const std::string& s) { std::string o; for (char c : s) o += (c == ',' || c == '\n' || c == '\r') ? ' ' : c; return o; }

#define D(field, fmt) {#field, [](const Record& r) { return num(r.field, fmt); }, [](Record& r, const std::string& v) { r.field = dbl(v); }}
const std::vector<Col>& cols(Record::Kind k) {
    static const std::vector<Col> common = {
        {"v", [](const Record&) { return std::string("1"); }, [](Record&, const std::string&) {}},
        {"seq", [](const Record& r) { return i64s(r.seq); }, [](Record& r, const std::string& v) { r.seq = i64(v); }},
        {"id", [](const Record& r) { return esc(r.id); }, [](Record& r, const std::string& v) { r.id = v; }},
        {"boot_id", [](const Record& r) { return esc(r.boot_id); }, [](Record& r, const std::string& v) { r.boot_id = v; }},
        {"start_wall_s", [](const Record& r) { return i64s(r.start_wall_s); }, [](Record& r, const std::string& v) { r.start_wall_s = i64(v); }},
        {"end_wall_s", [](const Record& r) { return i64s(r.end_wall_s); }, [](Record& r, const std::string& v) { r.end_wall_s = i64(v); }},
        {"wall_est", [](const Record& r) { return std::string(r.wall_est ? "1" : "0"); }, [](Record& r, const std::string& v) { r.wall_est = v == "1"; }},
        {"start_mono_s", [](const Record& r) { return i64s(r.start_mono_ms / 1000); }, [](Record& r, const std::string& v) { r.start_mono_ms = i64(v) * 1000; }},
        {"duration_s", [](const Record& r) { return num(r.duration_s(), "%.0f"); }, [](Record& r, const std::string& v) { r.end_mono_ms = r.start_mono_ms + (int64_t)(dbl(v) * 1000); }},
        D(soc_start, "%.2f"), D(soc_end, "%.2f"), D(kwh_rem_start, "%.2f"), D(kwh_rem_end, "%.2f"), D(odo_start_km, "%.1f"), D(odo_end_km, "%.1f"),
        D(t_ext_start_c, "%.1f"), D(t_ext_end_c, "%.1f"), D(t_pack_max_c, "%.1f"), D(coverage, "%.2f"),
        {"flags", [](const Record& r) { return std::to_string(r.flags); }, [](Record& r, const std::string& v) { r.flags = (unsigned)i64(v); }},
        {"end_reason", [](const Record& r) { return esc(r.end_reason); }, [](Record& r, const std::string& v) { r.end_reason = v; }},
    };
    static const std::vector<Col> trips = [] { std::vector<Col> c = common; c.insert(c.end(), {D(dist_km, "%.3f"), D(kwh_out, "%.3f"), D(kwh_regen, "%.3f"), D(max_kph, "%.1f")}); return c; }();
    static const std::vector<Col> charges = [] { std::vector<Col> c = common; c.insert(c.end(), {D(kwh_pack, "%.3f"), D(kwh_by_soc, "%.3f"), D(peak_kw, "%.1f"), D(avg_kw, "%.1f"), D(charge_s, "%.0f"),
        D(precond_s, "%.0f"), D(soc_target, "%.1f"), D(evse_v_avg, "%.0f"), D(evse_a_max, "%.1f"), D(t_pack_start_c, "%.1f"), D(t_pack_end_c, "%.1f")}); return c; }();
    return k == Record::TRIP ? trips : charges;
}
#undef D

std::vector<std::string> split(const std::string& line) { std::vector<std::string> v; std::stringstream ss(line); std::string t; while (std::getline(ss, t, ',')) v.push_back(t); if (!line.empty() && line.back() == ',') v.push_back(""); return v; }
}  // namespace

TripStore::TripStore(std::string dir, int max_kb, size_t cache_n) : dir_(std::move(dir)), max_kb_(std::max(16, max_kb)), cache_n_(cache_n) {}

std::string TripStore::header(Record::Kind k) { std::string h; for (const Col& c : cols(k)) { if (!h.empty()) h += ','; h += c.name; } return h + "\n"; }
std::string TripStore::row(const Record& r) { std::string o; for (const Col& c : cols(r.kind)) { if (!o.empty()) o += ','; o += c.get(r); } return o + "\n"; }

bool TripStore::parseRow(Record::Kind k, const std::string& head, const std::string& line, Record& out) {
    std::string h = head; while (!h.empty() && (h.back() == '\n' || h.back() == '\r')) h.pop_back();
    std::string l = line; while (!l.empty() && (l.back() == '\n' || l.back() == '\r')) l.pop_back();
    const std::vector<std::string> names = split(h), vals = split(l);
    if (names.empty() || vals.size() != names.size()) return false;                        // a torn or foreign line
    Record r; r.kind = k; bool any = false;
    for (size_t i = 0; i < names.size(); ++i) for (const Col& c : cols(k)) if (names[i] == c.name) { c.set(r, vals[i]); any = true; break; }
    if (!any || r.id.empty()) return false;
    out = std::move(r);
    return true;
}

void TripStore::loadFile(const std::string& path, Record::Kind k, std::vector<Record>& out) const {
    std::ifstream f(path); std::string head, line; if (!std::getline(f, head)) return;
    while (std::getline(f, line)) { Record r; if (parseRow(k, head, line, r)) out.push_back(std::move(r)); }
}

bool TripStore::init() {
    std::lock_guard<std::mutex> l(m_);
    std::string p;                                                                          // mkdir -p
    for (size_t i = 0; i <= dir_.size(); ++i) {
        if (i == dir_.size() || dir_[i] == '/') { if (!p.empty() && p != "/") { if (::mkdir(p.c_str(), 0755) != 0 && errno != EEXIST) return ready_ = false; } }
        if (i < dir_.size()) p += dir_[i];
    }
    if (::access(dir_.c_str(), W_OK) != 0) return ready_ = false;
    std::vector<Record> all;
    for (Record::Kind k : {Record::TRIP, Record::CHARGE}) {
        const std::string base = dir_ + (k == Record::TRIP ? "/trips.csv" : "/charges.csv");
        loadFile(base + ".1", k, all); loadFile(base, k, all);
    }
    std::sort(all.begin(), all.end(), [](const Record& a, const Record& b) { return a.seq < b.seq; });
    for (const Record& r : all) seq_ = std::max(seq_, r.seq);
    if (all.size() > cache_n_) all.erase(all.begin(), all.end() - (long)cache_n_);
    cache_ = std::move(all);
    return ready_ = true;
}

bool TripStore::appendLine(const std::string& file, const std::string& head, const std::string& line) {
    struct stat st;
    if (::stat(file.c_str(), &st) == 0 && st.st_size > (off_t)max_kb_ * 1024) ::rename(file.c_str(), (file + ".1").c_str());   // rotate: the older part stays as .1
    const bool fresh = ::stat(file.c_str(), &st) != 0 || st.st_size == 0;
    const int fd = ::open(file.c_str(), O_WRONLY | O_APPEND | O_CREAT, 0644);
    if (fd < 0) return false;
    const std::string data = (fresh ? head : std::string()) + line;                         // one write(): a power cut leaves a whole line or a torn last line, never interleaving
    const bool ok = ::write(fd, data.data(), data.size()) == (ssize_t)data.size();
    ::fsync(fd); ::close(fd);
    return ok;
}

bool TripStore::append(Record r) {
    std::lock_guard<std::mutex> l(m_);
    r.seq = ++seq_;
    const bool ok = ready_ && appendLine(dir_ + (r.kind == Record::TRIP ? "/trips.csv" : "/charges.csv"), header(r.kind), row(r));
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

bool TripStore::track(const std::string& id, std::vector<Point>& out) const {
    std::lock_guard<std::mutex> l(m_);
    for (const Record& r : cache_) if (r.id == id && !r.track.empty()) { out = r.track; return true; }
    return false;
}

bool TripStore::writeCheckpoint(const std::string& text) {
    std::lock_guard<std::mutex> l(m_);
    if (!ready_) return false;
    const std::string path = dir_ + "/inprogress.ckpt", tmp = path + ".tmp";
    if (text.empty()) { ::unlink(path.c_str()); ::unlink(tmp.c_str()); return true; }
    const int fd = ::open(tmp.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd < 0) return false;
    const bool ok = ::write(fd, text.data(), text.size()) == (ssize_t)text.size() && ::fsync(fd) == 0;
    ::close(fd);
    if (!ok || ::rename(tmp.c_str(), path.c_str()) != 0) { ::unlink(tmp.c_str()); return false; }
    const int dfd = ::open(dir_.c_str(), O_RDONLY); if (dfd >= 0) { ::fsync(dfd); ::close(dfd); }
    return true;
}

std::string TripStore::readCheckpoint() const {
    std::ifstream f(dir_ + "/inprogress.ckpt", std::ios::binary);
    return f ? std::string((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>()) : std::string();
}

}  // namespace trip
