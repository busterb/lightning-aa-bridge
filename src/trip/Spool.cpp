#include "Spool.h"
#include <dirent.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <sstream>
#include "Json.h"

namespace trip {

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
        if (k == "pause") f.paused = on; else if (k == "include_track") f.include_track = on;
    }
    return f;
}

Spool::Spool(std::string dir, int max_mb, std::string conf, std::string device) : dir_(std::move(dir)), conf_(std::move(conf)), device_(std::move(device)), max_mb_(std::max(1, max_mb)) {}

bool Spool::init() {
    std::lock_guard<std::mutex> l(m_);
    std::string p; const std::string target = dir_ + "/spool";                 // mkdir -p
    for (size_t i = 0; i <= target.size(); ++i) {
        if (i == target.size() || target[i] == '/') { if (!p.empty() && p != "/") { if (::mkdir(p.c_str(), i == target.size() ? 0750 : 0755) != 0 && errno != EEXIST) return false; } }
        if (i < target.size()) p += target[i];
    }
    if (DIR* d = opendir(target.c_str())) {                                    // a power cut between write and rename leaves a .tmp: drop it
        while (dirent* e = readdir(d)) { const std::string n = e->d_name; if (n.size() > 4 && n.compare(n.size() - 4, 4, ".tmp") == 0) ::unlink((target + "/" + n).c_str()); }
        closedir(d);
    }
    return ::access(target.c_str(), W_OK) == 0;
}

bool Spool::active() const { const TelemetryFlags f = readTelemetryFlags(conf_); return f.enabled && !f.paused; }

bool Spool::writeFile(const std::string& name, const std::string& body) {
    const std::string path = spoolDir() + "/" + name, tmp = path + ".tmp";
    const int fd = ::open(tmp.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0640);
    if (fd < 0) return false;
    const bool ok = ::write(fd, body.data(), body.size()) == (ssize_t)body.size() && ::fsync(fd) == 0;
    ::close(fd);
    if (!ok || ::rename(tmp.c_str(), path.c_str()) != 0) { ::unlink(tmp.c_str()); return false; }
    const int dfd = ::open(spoolDir().c_str(), O_RDONLY); if (dfd >= 0) { ::fsync(dfd); ::close(dfd); }
    return true;
}

static std::string safeName(const std::string& s) { std::string o; for (char c : s) o += (isalnum((unsigned char)c) || c == '-' || c == '_') ? c : '_'; return o; }

// ---- JSON ---------------------------------------------------------------------------------------------------------------------------------------------
std::string Spool::recordJson(const Record& r, const std::string& device) {
    Json j; j.obj();
    j.kv("v", 1).kv("id", r.id).kv("kind", r.kind == Record::TRIP ? "trip" : "charge").kv("device", device).kv("boot_id", r.boot_id).kv("seq", (int64_t)r.seq);
    j.kv("units", "si").kv("start_mono_s", (int64_t)(r.start_mono_ms / 1000)).kv("duration_s", r.duration_s(), 0);
    j.key("wall_start"); if (r.start_wall_s > 0) j.val((int64_t)r.start_wall_s); else j.null();
    j.key("wall_end"); if (r.end_wall_s > 0) j.val((int64_t)r.end_wall_s); else j.null();
    j.kv("wall_est", r.wall_est).kv("truncated", (r.flags & F_POWER_LOSS) != 0).kv("sign_suspect", (r.flags & F_SIGN_SUSPECT) != 0).kv("flags", r.flags).kv("end_reason", r.end_reason);
    j.key("data").obj();
    auto opt = [&](const char* k, double v, double none, int dec) { j.key(k); if (v <= none) j.null(); else j.val(v, dec); };
    j.kv("coverage", r.coverage, 2);
    opt("soc_start", r.soc_start, -0.5, 2); opt("soc_end", r.soc_end, -0.5, 2); opt("kwh_remaining_start", r.kwh_rem_start, -0.5, 2); opt("kwh_remaining_end", r.kwh_rem_end, -0.5, 2);
    opt("odo_start_km", r.odo_start_km, -0.5, 1); opt("odo_end_km", r.odo_end_km, -0.5, 1); opt("t_ext_start_c", r.t_ext_start_c, -900, 1); opt("t_ext_end_c", r.t_ext_end_c, -900, 1);
    if (r.kind == Record::TRIP) {
        j.kv("distance_km", r.dist_km, 3).kv("kwh_out", r.kwh_out, 3).kv("kwh_regen", r.kwh_regen, 3).kv("max_kph", r.max_kph, 1); opt("t_pack_max_c", r.t_pack_max_c, -900, 1);
        j.key("track_points").val((int64_t)r.track.size());
    } else {
        j.kv("kwh_pack", r.kwh_pack, 3).kv("kwh_by_counter", r.kwh_by_soc, 3).kv("peak_kw", r.peak_kw, 1).kv("avg_kw", r.avg_kw, 1).kv("charge_s", r.charge_s, 0).kv("precond_s", r.precond_s, 0);
        opt("soc_target", r.soc_target, 0, 1); opt("evse_v_avg", r.evse_v_avg, 0, 0); opt("evse_a_max", r.evse_a_max, 0, 1); opt("t_pack_start_c", r.t_pack_start_c, -900, 1); opt("t_pack_end_c", r.t_pack_end_c, -900, 1);
    }
    j.endObj().endObj();
    return j.str() + "\n";
}

std::vector<std::string> Spool::trackJson(const Record& r, const std::string& device, size_t chunk) {
    std::vector<std::string> out; if (r.track.empty() || chunk == 0) return out;
    const size_t n = (r.track.size() + chunk - 1) / chunk;
    for (size_t c = 0; c < n; ++c) {
        const size_t a = c * chunk, b = std::min(r.track.size(), a + chunk);
        Json j; j.obj().kv("v", 1).kv("id", r.id + "-t" + std::to_string(c)).kv("kind", "track").kv("device", device).kv("trip_id", r.id).kv("boot_id", r.boot_id)
            .kv("chunk", (int64_t)c).kv("chunks", (int64_t)n).kv("points_in_chunk", (int64_t)(b - a));
        j.key("start_wall"); if (r.start_wall_s > 0) j.val((int64_t)r.start_wall_s); else j.null();
        j.key("columns").arr().val("t_s").val("lat").val("lon").val("alt_m").val("kph").val("heading").endArr();
        j.key("points").arr();
        for (size_t i = a; i < b; ++i) { const Point& p = r.track[i]; j.arr().val(p.t_s).val(p.lat, 7).val(p.lon, 7).val(p.alt_m, 1).val(p.kph, 1).val(p.hdg, 0).endArr(); }
        j.endArr().endObj();
        out.push_back(j.str() + "\n");
    }
    return out;
}

std::string Spool::eventJson(const Event& e, int64_t wall_s, const std::string& boot_id, const std::string& id, const std::string& device) {
    Json j; j.obj().kv("v", 1).kv("id", id).kv("kind", "event").kv("device", device).kv("boot_id", boot_id).kv("event", eventName(e.type)).kv("severity", e.severity)
        .kv("text", e.text).kv("value", e.value, 3).kv("mono_s", (int64_t)(e.mono_ms / 1000));
    j.key("wall"); if (wall_s > 0) j.val((int64_t)wall_s); else j.null();
    j.endObj();
    return j.str() + "\n";
}

// ---- enqueue / cap ------------------------------------------------------------------------------------------------------------------------------------
int Spool::enqueue(const Record& r) {
    const TelemetryFlags f = readTelemetryFlags(conf_);
    if (!f.enabled || f.paused) return 0;
    int n = 0;
    {
        std::lock_guard<std::mutex> l(m_);
        const std::string base = safeName(r.id);
        if (r.kind == Record::TRIP && f.include_track) {
            const auto chunks = trackJson(r, device_);
            for (size_t c = 0; c < chunks.size(); ++c) if (writeFile("track-" + base + "-t" + std::to_string(c) + ".json", chunks[c])) ++n;
        }
        if (writeFile((r.kind == Record::TRIP ? "trip-" : "charge-") + base + ".json", recordJson(r, device_))) ++n;     // the record last: the server gets the tracks first
    }
    enforceCap();
    return n;
}

int Spool::enqueueEvent(const Event& e, int64_t wall_s, const std::string& boot_id) {
    const TelemetryFlags f = readTelemetryFlags(conf_);
    if (!f.enabled || f.paused) return 0;
    std::lock_guard<std::mutex> l(m_);
    const std::string id = boot_id.substr(0, 8) + "-e" + std::to_string(++ev_seq_);
    return writeFile("event-" + safeName(id) + ".json", eventJson(e, wall_s, boot_id, id, device_)) ? 1 : 0;
}

Spool::Stat Spool::stat() const {
    Stat s; DIR* d = opendir(spoolDir().c_str()); if (!d) return s;
    while (dirent* e = readdir(d)) {
        const std::string n = e->d_name; if (n.size() < 6 || n.compare(n.size() - 5, 5, ".json") != 0) continue;
        struct stat st; if (::stat((spoolDir() + "/" + n).c_str(), &st) == 0) { ++s.files; s.bytes += (uint64_t)st.st_size; }
    }
    closedir(d); return s;
}

void Spool::enforceCap() {
    std::lock_guard<std::mutex> l(m_);
    struct F { std::string name; time_t mt; off_t sz; int rank; };
    std::vector<F> files; uint64_t total = 0;
    if (DIR* d = opendir(spoolDir().c_str())) {
        while (dirent* e = readdir(d)) {
            const std::string n = e->d_name; if (n.size() < 6 || n.compare(n.size() - 5, 5, ".json") != 0) continue;
            struct stat st; if (::stat((spoolDir() + "/" + n).c_str(), &st) != 0) continue;
            files.push_back({n, st.st_mtime, st.st_size, n.rfind("track-", 0) == 0 ? 0 : n.rfind("event-", 0) == 0 ? 1 : 2}); total += (uint64_t)st.st_size;
        }
        closedir(d);
    }
    const uint64_t cap = (uint64_t)max_mb_ * 1024 * 1024;
    if (total <= cap) return;
    std::sort(files.begin(), files.end(), [](const F& a, const F& b) { return a.rank != b.rank ? a.rank < b.rank : a.mt != b.mt ? a.mt < b.mt : a.name < b.name; });   // tracks first, then events, then records; oldest first
    for (const F& f : files) { if (total <= cap) break; if (::unlink((spoolDir() + "/" + f.name).c_str()) == 0) total -= (uint64_t)f.sz; }
}

}  // namespace trip
