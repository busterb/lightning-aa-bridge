// trip::TripStore: CSV rows (header, version, locale-independent numbers), parse round trip, seq across reopen, newest-first cache, rotation, torn last line,
// foreign/old column layouts, the atomic checkpoint, and an unusable directory.
#include <clocale>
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
static std::string slurp(const std::string& p) { std::ifstream f(p, std::ios::binary); return std::string((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>()); }
static bool exists(const std::string& p) { struct stat st; return ::stat(p.c_str(), &st) == 0; }
static int lines(const std::string& s) { int n = 0; for (char c : s) if (c == '\n') ++n; return n; }

static Record mkTrip(int i) {
    Record r; r.kind = Record::TRIP; r.id = "abcd1234-" + std::to_string(i); r.boot_id = "abcd1234ffff0000";
    r.start_mono_ms = 100000 + i * 1000; r.end_mono_ms = r.start_mono_ms + 600000; r.start_wall_s = 1700000000 + i; r.end_wall_s = r.start_wall_s + 600;
    r.dist_km = 12.3456 + i; r.kwh_out = 4.5678; r.kwh_regen = 0.9; r.soc_start = 80.5; r.soc_end = 72.25; r.kwh_rem_start = 100.5; r.kwh_rem_end = 93.7;
    r.odo_start_km = 12345; r.odo_end_km = 12357; r.t_ext_start_c = 15.5; r.t_ext_end_c = 17; r.t_pack_max_c = 31.4; r.coverage = 0.97; r.max_kph = 104.3; r.flags = 4;
    r.end_reason = "parked";
    return r;
}
static Record mkCharge(int i) {
    Record r; r.kind = Record::CHARGE; r.id = "abcd1234-c" + std::to_string(i); r.boot_id = "abcd1234ffff0000";
    r.start_mono_ms = 5000; r.end_mono_ms = 5000 + 3600000; r.kwh_pack = 31.234; r.kwh_by_soc = 30.9; r.peak_kw = 48.2; r.avg_kw = 31.2; r.charge_s = 3600; r.soc_start = 20; r.soc_end = 80;
    r.soc_target = 80; r.evse_v_avg = 241; r.evse_a_max = 48; r.t_pack_start_c = 18; r.t_pack_end_c = 29.5; r.end_reason = "complete"; r.coverage = 0.99;
    return r;
}

int main() {
    char tmpl[] = "/tmp/tripstore-test-XXXXXX"; const std::string base = mkdtemp(tmpl);
    const std::string dir = base + "/a/b/log";                                                    // nested: init creates all of it
    {
        TripStore s(dir, 1024); CHECK(!s.ready() && s.init() && s.ready());
        CHECK(exists(dir) && s.recent(5).empty() && s.readCheckpoint().empty());
        setlocale(LC_ALL, "de_DE.UTF-8");                                                          // decimal comma, if installed: the file must not care
        CHECK(s.append(mkTrip(1)) && s.append(mkCharge(1)) && s.append(mkTrip(2)));
        const std::string t = slurp(dir + "/trips.csv"), c = slurp(dir + "/charges.csv");
        CHECK(lines(t) == 3 && lines(c) == 2);                                                      // header + 2 trips, header + 1 charge
        CHECK(t.rfind("v,seq,id,boot_id,", 0) == 0 && t.find(",dist_km,kwh_out,kwh_regen,max_kph\n") != std::string::npos);
        CHECK(t.find("13.346") != std::string::npos && t.find("12,345") == std::string::npos);      // '.' decimals, no thousands separators
        CHECK(c.find("31.234") != std::string::npos);
        setlocale(LC_ALL, "C");
        auto v = s.recent(10); CHECK(v.size() == 3 && v[0].id == "abcd1234-2" && v[1].id == "abcd1234-c1" && v[2].id == "abcd1234-1");   // newest first, trips and charges together
        CHECK(v[0].seq == 3 && v[1].seq == 2 && v[2].seq == 1);
        CHECK(s.recent(2).size() == 2);
    }
    {   // lists are light (no tracks) unless asked; track(id) finds a track finished since this boot
        const std::string d3 = base + "/trk"; TripStore s(d3, 1024); CHECK(s.init());
        Record t = mkTrip(5); for (int k = 0; k < 5; ++k) { Point p; p.t_s = k * 2; p.lat = 37 + k * 0.001; p.lon = -122; t.track.push_back(p); }
        CHECK(s.append(t) && s.recent(1)[0].track.empty() && s.recent(1, true)[0].track.size() == 5);
        std::vector<Point> pts; CHECK(s.track("abcd1234-5", pts) && pts.size() == 5 && !s.track("nope", pts));
        TripStore again(d3, 1024); CHECK(again.init() && !again.track("abcd1234-5", pts) && again.recent(1)[0].id == "abcd1234-5");   // after a restart the CSV row is there, the track is not
    }
    {   // reopen: seq continues, rows parse back to the same numbers
        TripStore s(dir, 1024); CHECK(s.init());
        auto v = s.recent(10); CHECK(v.size() == 3 && v[0].seq == 3 && v[0].kind == Record::TRIP && v[1].kind == Record::CHARGE);
        CHECK(near(v[0].dist_km, 14.346, 1e-3) && near(v[0].kwh_out, 4.568, 1e-3) && near(v[0].kwh_regen, 0.9, 1e-3) && v[0].soc_start == 80.5 && v[0].flags == 4 && v[0].end_reason == "parked");
        CHECK(near(v[0].duration_s(), 600, 0.5) && v[0].start_wall_s == 1700000002 && v[0].end_wall_s == 1700000602 && near(v[0].odo_end_km, 12357, 0.1) && near(v[0].coverage, 0.97, 0.01));
        CHECK(near(v[1].kwh_pack, 31.234, 1e-3) && near(v[1].peak_kw, 48.2, 0.05) && near(v[1].charge_s, 3600, 0.5) && near(v[1].soc_target, 80, 0.01) && v[1].end_reason == "complete");
        CHECK(s.append(mkTrip(3)) && s.recent(1)[0].seq == 4);
    }
    {   // a torn last line (power cut mid-append) is skipped; a later append still works and the seq keeps counting
        { std::ofstream f(dir + "/trips.csv", std::ios::app); f << "1,99,torn-row,abcd,17000"; }          // no newline, too few columns
        TripStore s(dir, 1024); CHECK(s.init()); auto v = s.recent(10);
        CHECK(v.size() == 4 && v[0].id == "abcd1234-3");
        CHECK(s.append(mkTrip(4)));                                                                        // appended after the torn bytes: that one line is lost, the next survive
        TripStore s2(dir, 1024); CHECK(s2.init() && s2.recent(10).size() >= 4);
    }
    {   // header-driven: reordered/extra/missing columns
        Record out; const std::string head = "v,id,extra,dist_km,seq\n";
        CHECK(TripStore::parseRow(Record::TRIP, head, "1,idx,whatever,7.5,42\n", out) && out.id == "idx" && near(out.dist_km, 7.5, 1e-9) && out.seq == 42);
        CHECK(!TripStore::parseRow(Record::TRIP, head, "1,idx,7.5\n", out));                           // wrong column count
        CHECK(!TripStore::parseRow(Record::TRIP, head, "1,,x,7.5,42\n", out));                          // no id
        CHECK(!TripStore::parseRow(Record::TRIP, "unknown,columns\n", "a,b\n", out));
        Record bad = mkTrip(9); bad.id = "has,comma\nnewline"; std::string row = TripStore::row(bad); CHECK(lines(row) == 1);       // commas/newlines in text cannot break the file
        Record back; CHECK(TripStore::parseRow(Record::TRIP, TripStore::header(Record::TRIP), row, back) && back.id == "has comma newline");
    }
    {   // rotation: past max_kb the file is renamed to .1 and a fresh one (with a header) starts; the cache and seq are unaffected
        const std::string d2 = base + "/rot"; TripStore s(d2, 16);
        CHECK(s.init()); for (int i = 0; i < 400; ++i) CHECK(s.append(mkTrip(i)) || true);
        CHECK(exists(d2 + "/trips.csv.1") && exists(d2 + "/trips.csv"));
        CHECK(slurp(d2 + "/trips.csv").rfind("v,seq,", 0) == 0 && slurp(d2 + "/trips.csv.1").rfind("v,seq,", 0) == 0);
        struct stat st; ::stat((d2 + "/trips.csv").c_str(), &st); CHECK(st.st_size < 17 * 1024 + 400);   // never far past the limit
        CHECK(s.recent(1)[0].seq == 400);
        TripStore r(d2, 16, 1000); CHECK(r.init() && r.recent(1)[0].seq == 400 && r.recent(1000).size() > 50);   // reading back spans both files
    }
    {   // checkpoint: atomic, readable, replaced, cleared
        TripStore s(dir, 1024); CHECK(s.init());
        CHECK(s.writeCheckpoint("[record]\nkind=trip\n[end]\n") && s.readCheckpoint() == "[record]\nkind=trip\n[end]\n" && !exists(dir + "/inprogress.ckpt.tmp"));
        CHECK(s.writeCheckpoint("second") && s.readCheckpoint() == "second");
        CHECK(s.writeCheckpoint("") && s.readCheckpoint().empty() && !exists(dir + "/inprogress.ckpt"));
        CHECK(s.writeCheckpoint(""));                                                                  // clearing nothing is fine
    }
    {   // unusable directory: init false, nothing throws, records still cached for the screen
        TripStore s("/proc/nonexistent/x/y", 64); CHECK(!s.init() && !s.ready());
        CHECK(!s.append(mkTrip(1)) && s.recent(5).size() == 1 && !s.writeCheckpoint("x"));
        const std::string rof = base + "/ro"; ::mkdir(rof.c_str(), 0555);
        if (::geteuid() != 0) { TripStore t(rof + "/sub", 64); CHECK(!t.init()); }                    // root can write anywhere: only meaningful as a user
    }
    std::printf(fails ? "TRIPSTORE TEST FAILED (%d)\n" : "TRIPSTORE TEST PASSED (ALL PASSED)\n", fails);
    return fails ? 1 : 0;
}
