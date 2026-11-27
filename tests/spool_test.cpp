// trip::Json, trip::Spool: escaping and number format, golden record/track/event JSON, track chunking, the privacy gates (no telemetry.conf -> nothing,
// pause=1 -> nothing, include_track=0 -> no tracks), atomic files and stale tmp cleanup, the size cap's eviction order, and the Latest-wins file names.
#include <clocale>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <dirent.h>
#include <fstream>
#include <set>
#include <string>
#include <sys/stat.h>
#include <unistd.h>
#include <utime.h>
#include "../src/trip/Json.h"
#include "../src/trip/Spool.h"
using namespace trip;
static int fails = 0;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL line %d: %s\n", __LINE__, #c); ++fails; } } while (0)
static std::string slurp(const std::string& p) { std::ifstream f(p, std::ios::binary); return std::string((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>()); }
static void put(const std::string& p, const std::string& s) { std::ofstream f(p, std::ios::binary); f << s; }
static bool exists(const std::string& p) { struct stat st; return ::stat(p.c_str(), &st) == 0; }
static std::set<std::string> ls(const std::string& d) { std::set<std::string> s; if (DIR* dd = opendir(d.c_str())) { while (dirent* e = readdir(dd)) { std::string n = e->d_name; if (n != "." && n != "..") s.insert(n); } closedir(dd); } return s; }
static bool has(const std::string& hay, const std::string& needle) { return hay.find(needle) != std::string::npos; }

static Record mkTrip(int n, int points) {
    Record r; r.kind = Record::TRIP; r.seq = n; r.id = "abcd1234-" + std::to_string(n); r.boot_id = "abcd1234ffff0000";
    r.start_mono_ms = 100000; r.end_mono_ms = 700000; r.start_wall_s = 1764000000; r.end_wall_s = 1764000600;
    r.dist_km = 12.3456; r.kwh_out = 4.5678; r.kwh_regen = 0.9; r.soc_start = 80.5; r.soc_end = 72.25; r.kwh_rem_start = 100.5; r.kwh_rem_end = 93.7; r.odo_start_km = 12345; r.odo_end_km = 12357;
    r.t_ext_start_c = 15.5; r.t_ext_end_c = 17; r.t_pack_max_c = 31.4; r.coverage = 0.97; r.max_kph = 104.3; r.end_reason = "parked";
    for (int i = 0; i < points; ++i) { Point p; p.t_s = i * 2; p.lat = 37.0 + i * 1e-5; p.lon = -122.0 - i * 1e-5; p.alt_m = 12.34; p.kph = 50.5; p.hdg = 90; r.track.push_back(p); }
    return r;
}

int main() {
    {   // ---- Json
        Json j; j.obj().kv("s", "a\"b\\c\nd\te\x01 \xc3\xa9 \xff!").kv("i", 5).kv("b", true).kv("big", (int64_t)1764000000).kv("d", 12.3456, 2).kv("nan", std::nan(""), 2);
        j.key("arr").arr().val(1).val("x").arr().val(2).endArr().endArr().key("o").obj().kv("k", "v").endObj().key("n").null().endObj();
        const std::string& s = j.str();
        CHECK(s == "{\"s\":\"a\\\"b\\\\c\\nd\\te\\u0001 \xc3\xa9 \xef\xbf\xbd!\",\"i\":5,\"b\":true,\"big\":1764000000,\"d\":12.35,\"nan\":null,\"arr\":[1,\"x\",[2]],\"o\":{\"k\":\"v\"},\"n\":null}");
        setlocale(LC_ALL, "de_DE.UTF-8"); Json k; k.obj().kv("d", 3.14159, 3).endObj(); CHECK(k.str() == "{\"d\":3.142}"); setlocale(LC_ALL, "C");   // never a decimal comma
    }
    {   // ---- golden record, track and event JSON
        const Record r = mkTrip(7, 5); const std::string js = Spool::recordJson(r, "truck");
        CHECK(js == "{\"v\":1,\"id\":\"abcd1234-7\",\"kind\":\"trip\",\"device\":\"truck\",\"boot_id\":\"abcd1234ffff0000\",\"seq\":7,\"units\":\"si\",\"start_mono_s\":100,\"duration_s\":600,"
                    "\"wall_start\":1764000000,\"wall_end\":1764000600,\"wall_est\":false,\"truncated\":false,\"sign_suspect\":false,\"flags\":0,\"end_reason\":\"parked\","
                    "\"data\":{\"coverage\":0.97,\"soc_start\":80.50,\"soc_end\":72.25,\"kwh_remaining_start\":100.50,\"kwh_remaining_end\":93.70,\"odo_start_km\":12345.0,\"odo_end_km\":12357.0,"
                    "\"t_ext_start_c\":15.5,\"t_ext_end_c\":17.0,\"distance_km\":12.346,\"kwh_out\":4.568,\"kwh_regen\":0.900,\"max_kph\":104.3,\"t_pack_max_c\":31.4,\"track_points\":5}}\n");
        Record u = r; u.start_wall_s = 0; u.end_wall_s = 0; u.flags = F_POWER_LOSS | F_SIGN_SUSPECT; u.soc_start = -1; const std::string ju = Spool::recordJson(u, "truck");
        CHECK(has(ju, "\"wall_start\":null,\"wall_end\":null") && has(ju, "\"truncated\":true,\"sign_suspect\":true") && has(ju, "\"soc_start\":null"));   // unknown stays null, never a made-up number
        Record c; c.kind = Record::CHARGE; c.id = "abcd1234-c1"; c.boot_id = "b"; c.kwh_pack = 31.234; c.peak_kw = 48.2; c.charge_s = 3600; c.soc_target = 80; c.end_reason = "complete";
        const std::string jc = Spool::recordJson(c, "truck"); CHECK(has(jc, "\"kind\":\"charge\"") && has(jc, "\"kwh_pack\":31.234") && has(jc, "\"soc_target\":80.0") && has(jc, "\"evse_v_avg\":null"));
        const auto ch = Spool::trackJson(mkTrip(7, 4500), "truck", 2000);
        CHECK(ch.size() == 3 && has(ch[0], "\"id\":\"abcd1234-7-t0\"") && has(ch[2], "\"id\":\"abcd1234-7-t2\"") && has(ch[0], "\"chunks\":3") && has(ch[2], "\"points_in_chunk\":500") && has(ch[0], "\"trip_id\":\"abcd1234-7\""));
        CHECK(has(ch[0], "\"columns\":[\"t_s\",\"lat\",\"lon\",\"alt_m\",\"kph\",\"heading\"]") && has(ch[0], "\"points\":[[0,37.0000000,-122.0000000,12.3,50.5,90],[2,37.0000100,-122.0000100,12.3,50.5,90]"));
        CHECK(Spool::trackJson(mkTrip(1, 0), "x").empty());
        Event e; e.type = EV_CHARGE_STARTED; e.text = "Charging  23.7 kW"; e.value = 23.7; e.mono_ms = 5000000; e.severity = 0;
        CHECK(Spool::eventJson(e, 0, "abcd1234ffff0000", "abcd1234-e1", "truck") == "{\"v\":1,\"id\":\"abcd1234-e1\",\"kind\":\"event\",\"device\":\"truck\",\"boot_id\":\"abcd1234ffff0000\",\"event\":\"charge-started\",\"severity\":0,\"text\":\"Charging  23.7 kW\",\"value\":23.700,\"mono_s\":5000,\"wall\":null}\n");
    }
    char tmpl[] = "/tmp/spool-test-XXXXXX"; const std::string base = mkdtemp(tmpl); const std::string conf = base + "/telemetry.conf";
    {   // ---- the privacy gates
        Spool s(base + "/a", 50, conf); CHECK(s.init() && exists(base + "/a/spool"));
        CHECK(!s.active() && s.enqueue(mkTrip(1, 10)) == 0 && ls(s.spoolDir()).empty());                  // no telemetry.conf: nothing is written
        put(conf, "url=https://example.invalid/x\ntoken=SECRET\n");
        const TelemetryFlags f = readTelemetryFlags(conf); CHECK(f.enabled && !f.paused && f.include_track);
        CHECK(s.active() && s.enqueue(mkTrip(1, 10)) == 2);                                              // one track chunk + the record
        CHECK(ls(s.spoolDir()) == std::set<std::string>({"track-abcd1234-1-t0.json", "trip-abcd1234-1.json"}));
        const std::string all = slurp(s.spoolDir() + "/trip-abcd1234-1.json") + slurp(s.spoolDir() + "/track-abcd1234-1-t0.json"); CHECK(!has(all, "SECRET") && !has(all, "example.invalid"));   // the token never reaches the spool
        put(conf, "url=x\ninclude_track=0\n"); CHECK(s.enqueue(mkTrip(2, 10)) == 1 && ls(s.spoolDir()).count("track-abcd1234-2-t0.json") == 0 && ls(s.spoolDir()).count("trip-abcd1234-2.json") == 1);   // no GPS at all
        put(conf, "url=x\npause=1\n"); CHECK(!s.active() && s.enqueue(mkTrip(3, 10)) == 0 && s.enqueueEvent(Event(), 0, "abcd1234ffff0000") == 0);
        put(conf, "# a comment\n  pause = 0 \r\n  include_track = 1\r\n"); CHECK(s.active() && readTelemetryFlags(conf).include_track);   // whitespace and CRLF tolerated
        Record ch; ch.kind = Record::CHARGE; ch.id = "abcd1234-c9"; ch.boot_id = "b"; ch.charge_s = 100; CHECK(s.enqueue(ch) == 1 && exists(s.spoolDir() + "/charge-abcd1234-c9.json"));
        Event ev; ev.type = EV_PLUGGED; ev.text = "Plugged in"; CHECK(s.enqueueEvent(ev, 1764000000, "abcd1234ffff0000") == 1 && s.enqueueEvent(ev, 0, "abcd1234ffff0000") == 1);
        CHECK(ls(s.spoolDir()).count("event-abcd1234-e1.json") == 1 && ls(s.spoolDir()).count("event-abcd1234-e2.json") == 1);
        Record weird = mkTrip(5, 0); weird.id = "../../etc/passwd"; CHECK(s.enqueue(weird) == 1 && exists(s.spoolDir() + "/trip-______etc_passwd.json") && !exists(base + "/etc"));   // a hostile id cannot escape the spool
        Spool::Stat st = s.stat(); CHECK(st.files >= 6 && st.bytes > 500);
    }
    {   // ---- atomic files and stale tmp cleanup
        const std::string d = base + "/b"; Spool s(d, 50, conf); CHECK(s.init());
        put(d + "/spool/trip-half.json.tmp", "{\"v\":1,\"id\":\"half"); put(d + "/spool/trip-ok.json", "{}");
        Spool again(d, 50, conf); CHECK(again.init() && !exists(d + "/spool/trip-half.json.tmp") && exists(d + "/spool/trip-ok.json"));   // a torn write from a power cut is removed
        CHECK(again.enqueue(mkTrip(1, 0)) == 1); for (const auto& n : ls(again.spoolDir())) CHECK(n.size() < 5 || n.compare(n.size() - 4, 4, ".tmp") != 0);
        CHECK(!Spool("/proc/nonexistent/x", 50, conf).init());                                          // unusable directory: init false, no crash
    }
    {   // ---- the cap: tracks go first (oldest first), then events, then records; the newest record survives
        const std::string d = base + "/c"; Spool s(d, 1, conf); CHECK(s.init());
        auto touch = [&](const std::string& n, long age_s, size_t bytes) { const std::string p = s.spoolDir() + "/" + n; put(p, std::string(bytes, 'x')); struct utimbuf t; t.actime = t.modtime = time(nullptr) - age_s; utime(p.c_str(), &t); };
        touch("trip-old.json", 900, 1000); touch("event-old.json", 800, 1000); touch("track-a-t0.json", 700, 400 * 1024); touch("track-b-t0.json", 600, 400 * 1024); touch("track-c-t0.json", 500, 400 * 1024);
        touch("trip-new.json", 10, 1000);
        s.enforceCap();                                                                                // 1.2 MB of tracks + small files against a 1 MB cap
        auto left = ls(s.spoolDir()); CHECK(left.count("track-a-t0.json") == 0 && left.count("track-b-t0.json") == 1 && left.count("track-c-t0.json") == 1 && left.count("trip-old.json") == 1 && left.count("trip-new.json") == 1);   // only the oldest track went
        touch("track-d-t0.json", 400, 900 * 1024); s.enforceCap(); left = ls(s.spoolDir());
        CHECK(left.count("track-b-t0.json") == 0 && left.count("track-c-t0.json") == 0 && left.count("event-old.json") == 1 && left.count("trip-new.json") == 1);   // tracks before events and records
        touch("track-e-t0.json", 300, 1200 * 1024); s.enforceCap(); left = ls(s.spoolDir()); CHECK(left.count("trip-new.json") == 1 && s.stat().bytes <= 1024 * 1024 + 4096);
        for (int i = 0; i < 6; ++i) touch("trip-" + std::to_string(i) + ".json", 200 - i, 300 * 1024); s.enforceCap();
        left = ls(s.spoolDir()); CHECK(s.stat().bytes <= 1024 * 1024 && left.count("trip-5.json") == 1 && left.count("trip-old.json") == 0 && left.count("event-old.json") == 0);   // finally records, oldest first
    }
    std::printf(fails ? "SPOOL TEST FAILED (%d)\n" : "SPOOL TEST PASSED (ALL PASSED)\n", fails);
    return fails ? 1 : 0;
}
