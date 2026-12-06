// trip::TripStore (SQLite): record round trip (unknown values stay unknown), seq across reopen, newest-first cache, the telemetry gates (no telemetry.conf -> not queued,
// pause=1 -> not queued, include_track=0 -> queued without GPS points), tracks from memory and from the database, the queued-track cap, the checkpoint, a corrupt
// file, and an unusable directory. With a directory argument it also leaves a ready database there for tests/upload_test.py (the real schema).
#include <sqlite3.h>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <sys/stat.h>
#include <unistd.h>
#include <string>
#include "../src/trip/TripStore.h"
using namespace trip;
static int fails = 0;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL line %d: %s\n", __LINE__, #c); ++fails; } } while (0)
static bool near(double a, double b, double tol) { return std::fabs(a - b) <= tol; }
static void put(const std::string& p, const std::string& s) { std::ofstream f(p, std::ios::binary); f << s; }
static bool exists(const std::string& p) { struct stat st; return ::stat(p.c_str(), &st) == 0; }
// One value out of the database, as text ("NULL" for NULL), so the test sees what the uploader will see.
static std::string q(const std::string& db, const std::string& sql) {
    sqlite3* h = nullptr; std::string out = "ERR"; if (sqlite3_open_v2(db.c_str(), &h, SQLITE_OPEN_READONLY, nullptr) != SQLITE_OK) return out;
    sqlite3_stmt* st = nullptr; if (sqlite3_prepare_v2(h, sql.c_str(), -1, &st, nullptr) == SQLITE_OK && sqlite3_step(st) == SQLITE_ROW) { const unsigned char* t = sqlite3_column_text(st, 0); out = t ? (const char*)t : "NULL"; }
    sqlite3_finalize(st); sqlite3_close(h); return out;
}

static void run(const std::string& db, const std::string& sql) { sqlite3* h = nullptr; if (sqlite3_open(db.c_str(), &h) == SQLITE_OK) sqlite3_exec(h, sql.c_str(), nullptr, nullptr, nullptr); sqlite3_close(h); }
static Record mkTrip(int i, int points = 0) {
    Record r; r.kind = Record::TRIP; r.id = "abcd1234-" + std::to_string(i); r.boot_id = "abcd1234ffff0000";
    r.start_mono_ms = 100000 + i * 1000; r.end_mono_ms = r.start_mono_ms + 600000; r.start_wall_s = 1700000000 + i; r.end_wall_s = r.start_wall_s + 600;
    r.dist_km = 12.3456 + i; r.kwh_out = 4.5678; r.kwh_regen = 0.9; r.soc_start = 80.5; r.soc_end = 72.25; r.kwh_rem_start = 100.5; r.kwh_rem_end = 93.7;
    r.odo_start_km = 12345; r.odo_end_km = 12357; r.t_ext_start_c = 15.5; r.t_ext_end_c = 17; r.t_pack_max_c = 31.4; r.coverage = 0.97; r.max_kph = 104.3; r.flags = 4;
    r.end_reason = "parked";
    for (int k = 0; k < points; ++k) { Point p; p.t_s = k * 2; p.lat = 37.0 + k * 1e-5; p.lon = -122.0 - k * 1e-5; p.alt_m = 12.3; p.kph = 50.5; p.hdg = 90; r.track.push_back(p); }
    return r;
}
static Record mkCharge(int i) {
    Record r; r.kind = Record::CHARGE; r.id = "abcd1234-c" + std::to_string(i); r.boot_id = "abcd1234ffff0000";
    r.start_mono_ms = 5000; r.end_mono_ms = 5000 + 3600000; r.kwh_pack = 31.234; r.kwh_by_soc = 30.9; r.peak_kw = 48.2; r.avg_kw = 31.2; r.charge_s = 3600; r.soc_start = 20; r.soc_end = 80;
    r.soc_target = 80; r.evse_v_avg = 240; r.evse_a_max = 32; r.t_pack_start_c = 20; r.t_pack_end_c = 27; r.coverage = 1; r.end_reason = "complete";
    return r;
}

int main(int argc, char** argv) {
    char tmpl[] = "/tmp/tripstore-test-XXXXXX"; const std::string base = mkdtemp(tmpl); const std::string conf = base + "/telemetry.conf";
    {   // ---- records round trip, seq, newest first, the cache limit
        const std::string d = base + "/a";
        {
            TripStore s(d, conf, 3); CHECK(s.init() && s.ready() && exists(d + "/trips.db"));
            CHECK(s.append(mkTrip(1)) && s.append(mkCharge(1)));
            Record unk = mkTrip(2); unk.soc_start = -1; unk.t_ext_start_c = -999; unk.start_wall_s = 0; unk.end_wall_s = 0; unk.flags = F_POWER_LOSS | F_SIGN_SUSPECT; s.append(unk);
            s.append(mkTrip(3)); auto v = s.recent(10); CHECK(v.size() == 3 && v[0].id == "abcd1234-3" && v[2].id == "abcd1234-c1" && v[0].seq == 4);   // cache keeps 3, newest first
            CHECK(s.recent(2).size() == 2);
        }
        TripStore s(d, conf, 40); CHECK(s.init());
        auto v = s.recent(10); CHECK(v.size() == 4 && v[0].id == "abcd1234-3" && v[3].id == "abcd1234-1");                 // reopened: all four, newest first
        const Record& t = v[3]; CHECK(t.kind == Record::TRIP && near(t.dist_km, 13.3456, 1e-9) && near(t.soc_start, 80.5, 1e-9) && near(t.kwh_rem_end, 93.7, 1e-9) && t.start_wall_s == 1700000001 && t.flags == 4 && t.end_reason == "parked");
        CHECK(near(t.duration_s(), 600, 1e-9) && t.boot_id == "abcd1234ffff0000" && t.seq == 1);
        const Record& u = v[1]; CHECK(u.id == "abcd1234-2" && u.soc_start == -1 && u.t_ext_start_c == -999 && u.start_wall_s == 0 && u.flags == (F_POWER_LOSS | F_SIGN_SUSPECT));   // unknown stays unknown
        CHECK(q(d + "/trips.db", "SELECT soc_start FROM records WHERE id='abcd1234-2'") == "NULL" && q(d + "/trips.db", "SELECT wall_start FROM records WHERE id='abcd1234-2'") == "NULL");
        const Record& c = v[2]; CHECK(c.kind == Record::CHARGE && near(c.kwh_pack, 31.234, 1e-9) && near(c.soc_target, 80, 1e-9) && near(c.evse_v_avg, 240, 1e-9) && c.end_reason == "complete");
        s.append(mkTrip(9)); CHECK(s.recent(1)[0].seq == 5);                                                                 // seq continues across the reopen
        CHECK(!s.append(mkTrip(9)) && s.recent(1)[0].seq == 6);                                                              // a duplicate id is refused by the database, the record is still shown
    }
    {   // ---- live positions: stored only with telemetry on, not paused, include_track on and live_url set; unknown stays NULL; the oldest rows are capped
        const std::string d = base + "/e"; TripStore s(d, conf, 40); CHECK(s.init());
        LivePoint p; p.mono_ms = 5000; p.wall_s = 1800000000; p.lat = 37.5; p.lon = -122.25; p.kph = 74.08; p.soc = 95.5;
        auto n = [&]() { return q(d + "/trips.db", "SELECT count(*) FROM points"); };
        std::remove(conf.c_str()); CHECK(!s.appendPoint("bootA", p) && n() == "0");                                        // no telemetry.conf
        put(conf, "url=x\ntoken=T\n"); CHECK(!s.appendPoint("bootA", p) && n() == "0");                                    // telemetry on, no live_url
        put(conf, "url=x\nlive_url=https://t.example/\npause=1\n"); CHECK(!s.appendPoint("bootA", p) && n() == "0");      // paused
        put(conf, "url=x\nlive_url=https://t.example/\ninclude_track=0\n"); CHECK(!s.appendPoint("bootA", p) && n() == "0");
        put(conf, "url=x\nlive_url=https://t.example/\nlive_id=abc\n"); CHECK(s.appendPoint("bootA", p) && n() == "1");
        CHECK(q(d + "/trips.db", "SELECT boot_id||'|'||mono_ms||'|'||wall_s||'|'||lat||'|'||lon||'|'||kph||'|'||soc FROM points") == "bootA|5000|1800000000|37.5|-122.25|74.08|95.5");
        CHECK(q(d + "/trips.db", "SELECT alt_m IS NULL AND bearing IS NULL AND kwh IS NULL FROM points") == "1");
        p.wall_s = 0; CHECK(s.appendPoint("bootA", p) && q(d + "/trips.db", "SELECT count(*) FROM points WHERE wall_s IS NULL") == "1");   // clock not set: NULL
        std::remove(conf.c_str());                                                                                          // the next block starts without a telemetry.conf
    }
    {   // ---- telemetry gates and tracks
        const std::string d = base + "/b"; TripStore s(d, conf, 40); CHECK(s.init());
        s.append(mkTrip(1, 10));                                                                                               // no telemetry.conf
        CHECK(q(d + "/trips.db", "SELECT up FROM records WHERE id='abcd1234-1'") == "NULL" && q(d + "/trips.db", "SELECT count(*) FROM track") == "0");
        std::vector<Point> tr; CHECK(s.track("abcd1234-1", tr) && tr.size() == 10);                                            // the Trips tab still has the track (memory only)
        put(conf, "url=https://example.invalid/x\ntoken=SECRET\n");
        const TelemetryFlags f = readTelemetryFlags(conf); CHECK(f.enabled && !f.paused && f.include_track);
        s.append(mkTrip(2, 10));
        CHECK(q(d + "/trips.db", "SELECT up FROM records WHERE id='abcd1234-2'") == "0" && q(d + "/trips.db", "SELECT count(*) FROM track WHERE seq=2") == "10" && q(d + "/trips.db", "SELECT track_points FROM records WHERE id='abcd1234-2'") == "10");
        std::ifstream dbf(d + "/trips.db", std::ios::binary); const std::string raw((std::istreambuf_iterator<char>(dbf)), std::istreambuf_iterator<char>());
        CHECK(raw.find("SECRET") == std::string::npos && raw.find("example.invalid") == std::string::npos);                 // the token never reaches the database
        put(conf, "url=x\ninclude_track=0\n"); s.append(mkTrip(3, 10));
        CHECK(q(d + "/trips.db", "SELECT up FROM records WHERE id='abcd1234-3'") == "0" && q(d + "/trips.db", "SELECT count(*) FROM track WHERE seq=3") == "0");     // queued, but no GPS at all
        put(conf, "url=x\npause=1\n"); s.append(mkTrip(4, 10)); CHECK(q(d + "/trips.db", "SELECT up FROM records WHERE id='abcd1234-4'") == "NULL");
        put(conf, "# a comment\n  pause = 0 \r\n  include_track = 1\r\n"); s.append(mkCharge(5)); CHECK(q(d + "/trips.db", "SELECT up FROM records WHERE id='abcd1234-c5'") == "0");   // whitespace and CRLF tolerated
        TripStore again(d, conf, 40); CHECK(again.init());
        CHECK(again.track("abcd1234-2", tr) && tr.size() == 10 && near(tr[3].lat, 37.00003, 1e-9) && tr[3].t_s == 6 && !again.track("abcd1234-3", tr));   // after a restart the queued track comes from the database
    }
    {   // ---- the queued-track cap: the oldest track goes first, the records stay
        const std::string d = base + "/c"; put(conf, "url=x\n"); TripStore s(d, conf, 40); CHECK(s.init());
        s.append(mkTrip(1, 200000)); s.append(mkTrip(2, 200000)); s.append(mkTrip(3, 200000));
        CHECK(q(d + "/trips.db", "SELECT count(*) FROM track WHERE seq=1") == "0" && q(d + "/trips.db", "SELECT count(*) FROM track WHERE seq=3") == "200000" && q(d + "/trips.db", "SELECT count(*) FROM records") == "3");
    }
    {   // ---- the checkpoint
        const std::string d = base + "/d"; { TripStore s(d, conf, 40); CHECK(s.init() && s.readCheckpoint().empty()); CHECK(s.writeCheckpoint("a=1\nb=2\n") && s.readCheckpoint() == "a=1\nb=2\n"); CHECK(s.writeCheckpoint("c=3\n") && s.readCheckpoint() == "c=3\n"); }
        TripStore s(d, conf, 40); CHECK(s.init() && s.readCheckpoint() == "c=3\n"); CHECK(s.writeCheckpoint("") && s.readCheckpoint().empty());
    }
    {   // ---- a corrupt file is set aside, a fresh one started; an unusable directory is reported
        const std::string d = base + "/e"; mkdir(d.c_str(), 0755); put(d + "/trips.db", std::string(5000, 'x'));
        TripStore s(d, conf, 40); CHECK(s.init() && exists(d + "/trips.db.bad") && s.append(mkTrip(1)) && s.recent(5).size() == 1);
        CHECK(!TripStore("/proc/nonexistent/x", conf, 40).init());
        TripStore n("/proc/nonexistent/x", conf, 40); CHECK(!n.init() && !n.ready() && !n.append(mkTrip(1)) && n.recent(5).size() == 1);                      // not saved, still shown
    }
    {   // ---- merging: a record that continues the newest one of its kind (within the gap) replaces it; never into a record already uploaded
        const std::string d = base + "/m"; put(conf, "url=https://example.invalid/x\ntoken=T\n");
        auto at = [](Record r, int64_t start, int64_t end) { r.start_wall_s = start; r.end_wall_s = end; return r; };
        auto rows = [&](const std::string& what) { return q(d + "/trips.db", "SELECT count(*) FROM records" + what); };
        {
            TripStore s(d, conf, 40); s.setMergeGap(14400); CHECK(s.init());
            s.append(at(mkTrip(1, 10), 1700000000, 1700000600));
            s.append(at(mkTrip(2, 10), 1700001800, 1700002400));                                                                // starts 20 min after the first one ended: one trip
            auto v = s.recent(10); CHECK(v.size() == 1 && v[0].id == "abcd1234-1" && near(v[0].dist_km, 13.3456 + 14.3456, 1e-9) && v[0].end_wall_s == 1700002400 && v[0].start_wall_s == 1700000000);
            CHECK(rows("") == "1" && q(d + "/trips.db", "SELECT up FROM records") == "0" && q(d + "/trips.db", "SELECT track_points FROM records") == "20" && q(d + "/trips.db", "SELECT count(*) FROM track") == "20");
            std::vector<Point> tr; CHECK(s.track("abcd1234-1", tr) && tr.size() == 20 && tr[10].t_s >= 1800);                       // the second part's points are on the first one's timeline
            s.append(at(mkCharge(1), 1700002500, 1700006100)); s.append(at(mkCharge(2), 1700006200, 1700009800));                 // a charge, then another charge 100 s later: one charge
            v = s.recent(10); CHECK(v.size() == 2 && v[0].kind == Record::CHARGE && v[0].id == "abcd1234-c1" && near(v[0].kwh_pack, 2 * 31.234, 1e-9) && v[1].kind == Record::TRIP && rows("") == "2");
            s.append(at(mkTrip(3), 1700010000, 1700010600));                                                                       // the newest record is a charge: a trip does not merge across it
            CHECK(rows("") == "3" && s.recent(10).size() == 3);
            s.append(at(mkTrip(4), 1700100000, 1700100600));                                                                       // a day later: a new trip
            CHECK(rows("") == "4");
        }
        {   // after a restart the cache has no tracks: the queued one is read back from the database and carried into the merge
            TripStore s(d, conf, 40); s.setMergeGap(14400); CHECK(s.init());
            Record p = at(mkTrip(5, 6), 1700100900, 1700101500); s.append(p);
            std::vector<Point> tr; CHECK(rows("") == "4" && s.recent(1)[0].id == "abcd1234-4" && near(s.recent(1)[0].dist_km, 16.3456 + 17.3456, 1e-9));   // mkTrip(4) had no points, 5 has 6
            CHECK(s.track("abcd1234-4", tr) && tr.size() == 6);
        }
        {   // a record the uploader already sent is never changed (the server keeps the first copy of an id)
            run(d + "/trips.db", "UPDATE records SET up = 1 WHERE id = 'abcd1234-4'");
            TripStore s(d, conf, 40); s.setMergeGap(14400); CHECK(s.init());
            s.append(at(mkTrip(6), 1700101800, 1700102400));
            CHECK(rows("") == "5" && s.recent(1)[0].id == "abcd1234-6" && s.recent(2)[1].id == "abcd1234-4");
        }
        {   // off (0): nothing merges
            const std::string d2 = base + "/m2"; TripStore s(d2, conf, 40); CHECK(s.init());
            s.append(at(mkTrip(1), 1700000000, 1700000600)); s.append(at(mkTrip(2), 1700000700, 1700001300)); CHECK(s.recent(10).size() == 2);
        }
        std::remove(conf.c_str());
    }
    if (argc > 1) {   // ---- a database for the uploader test: the real schema, queued rows, one with a track
        const std::string d = argv[1]; system(("rm -rf '" + d + "' && mkdir -p '" + d + "'").c_str()); put(d + "/telemetry.conf", "url=https://example.invalid\ntoken=T\n");
        TripStore s(d, d + "/telemetry.conf", 40); CHECK(s.init());
        Record unk = mkTrip(2); unk.soc_start = -1; unk.start_wall_s = 0; s.append(mkTrip(1, 5)); s.append(unk); s.append(mkCharge(1));
    }
    std::printf(fails ? "TRIPSTORE TEST FAILED (%d)\n" : "TRIPSTORE TEST PASSED (ALL PASSED)\n", fails);
    return fails ? 1 : 0;
}
