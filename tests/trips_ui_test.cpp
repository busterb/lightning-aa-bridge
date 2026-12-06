// The Trips tab: list pages (live trip/charge first, newest first), paging, tap-through detail with every statistic, GPS mini-map, flags, empty state.
// Set TRIPS_UI_SHOTS=<dir> for PPM screenshots (list, detail with map, charge detail, in both themes). Built by CMake as trips-ui-test.
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <memory>
#include <string>
#include <thread>
#include <gst/gst.h>
#include "../src/Config.h"
#include "../src/compositor/Compositor.h"
#include "../src/ui/UiController.h"
using namespace ui;
static int fails = 0;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL line %d: %s\n", __LINE__, #c); ++fails; } } while (0)
static void wait(int ms) { std::this_thread::sleep_for(std::chrono::milliseconds(ms)); }
static void put(const std::string& p, const std::string& s) { std::ofstream f(p, std::ios::binary); f << s; }
static void tap(UiController& ui, int id) { const Rect r = ui.buttonRect(id); if (r.w <= 0) return; const int x = r.x + r.w / 2, y = r.y + r.h / 2; ui.onTouch(x, y, 0); wait(20); ui.onTouch(x, y, 1); wait(40); }
static void dump(const std::string& path, Canvas& c) { FILE* f = fopen(path.c_str(), "wb"); if (!f) return; fprintf(f, "P6\n%d %d\n255\n", c.w(), c.h()); for (int i = 0; i < c.w() * c.h(); ++i) fwrite(c.data() + i * 4, 1, 3, f); fclose(f); }
static const Model::EnergyRow* row(const Model& m, const std::string& label) { for (const auto& r : m.energy_rows) if (r.label == label) return &r; return nullptr; }

static trip::Record mkTrip(int n, bool flagged = false) {
    trip::Record r; r.kind = trip::Record::TRIP; r.seq = n; r.id = "t" + std::to_string(n); r.boot_id = "b";
    r.start_mono_ms = 1000000 + n * 100; r.end_mono_ms = r.start_mono_ms + 1560000; r.start_wall_s = 1764000000 + n * 7200; r.end_wall_s = r.start_wall_s + 1560;   // late Nov 2025
    r.dist_km = 12.0 + n; r.kwh_out = 4.6 + 0.1 * n; r.kwh_regen = 0.9; r.soc_start = 80 - n; r.soc_end = 74 - n; r.kwh_rem_start = 100.5; r.kwh_rem_end = 94.5;
    r.max_kph = 105; r.odo_start_km = 12000; r.odo_end_km = 12000 + r.dist_km; r.t_ext_start_c = 5; r.t_ext_end_c = 8; r.t_pack_max_c = 31; r.coverage = 0.97; r.end_reason = "parked";
    if (flagged) { r.flags = trip::F_SIGN_SUSPECT | trip::F_LOW_COVERAGE; r.coverage = 0.4; }
    return r;
}
static trip::Record mkCharge(int n) {
    trip::Record r; r.kind = trip::Record::CHARGE; r.seq = n; r.id = "c" + std::to_string(n); r.boot_id = "b";
    r.start_mono_ms = 2000000; r.end_mono_ms = r.start_mono_ms + 3700000; r.start_wall_s = 1764000000 + n * 7200; r.kwh_pack = 31.2; r.kwh_by_soc = 30.9; r.peak_kw = 48.2; r.avg_kw = 30.5;
    r.charge_s = 3700; r.soc_start = 20; r.soc_end = 80; r.soc_target = 80; r.evse_v_avg = 241; r.evse_a_max = 48; r.t_pack_start_c = 18; r.t_pack_end_c = 29.5; r.coverage = 0.99; r.end_reason = "complete";
    return r;
}

int main(int argc, char** argv) {
    gst_init(&argc, &argv);
    const char* shots = getenv("TRIPS_UI_SHOTS");
    const std::string pf = "/tmp/trips-ui-test-prefs.conf"; put(pf, "start_mode=aa\n");
    Config cfg; cfg.camera_enable = false; cfg.obd_enable = true; cfg.prefs_path = pf;
    auto ui = std::make_shared<UiController>(cfg, std::make_shared<Compositor>(cfg));
    ui->start(); ui->command("mode energy"); wait(300);
    tap(*ui, ID_ETAB0 + 2); CHECK(ui->energyTab() == 2);

    {   // empty state
        Model m = ui->modelSnapshot();
        CHECK(m.energy_tab == 2 && m.trip_rows.empty() && !m.trip_detail && m.trip_pages == 1 && m.energy_big_a == "\xe2\x80\x94" && m.energy_link == "Trip log: starting");
        CHECK(ui->buttonRect(ID_TRIP_ROW0).w == 0 && ui->buttonRect(ID_TRIP_NEXT).w == 0);             // nothing to tap, no paging
    }
    // 2 live + 12 finished = 14 items = 3 pages of 6
    trip::TripView tv; tv.have = true; tv.trip_open = tv.charge_open = true;
    tv.cur_trip = mkTrip(99); tv.cur_trip.dist_km = 3.2; tv.cur_trip.kwh_out = 1.0; tv.cur_trip.kwh_regen = 0.1; tv.cur_trip.id = "live-trip"; tv.cur_trip.seq = 0;
    tv.cur_charge = mkCharge(98); tv.cur_charge.id = "live-charge"; tv.cur_charge.seq = 0;
    for (int i = 12; i >= 1; --i) tv.recent.push_back(i % 5 == 0 ? mkCharge(i) : mkTrip(i, i == 11));
    {   // a track for one of the finished trips, served through the lookup
        ui->setTrackLookup([](const std::string& id, std::vector<trip::Point>& out) {
            if (id != "t12") return false;
            for (int k = 0; k < 400; ++k) { trip::Point p; p.t_s = k * 2; const double a = k / 400.0 * 6.0; p.lat = 37.40 + 0.02 * std::sin(a) + k * 1e-5; p.lon = -122.08 + 0.03 * std::sin(a * 0.7) + 0.02 * a / 6.0; out.push_back(p); }
            return true; });
        ui->setTripView(tv); wait(1200);
    }
    int per = 0;
    {   // page 1: the live trip and charge first, accented; six rows; paging forward only
        Model m = ui->modelSnapshot();
        per = (int)m.trip_rows.size(); CHECK(per >= 6 && m.trip_page == 0 && m.trip_pages == (14 + per - 1) / per && !m.trip_detail && m.trip_rows[0].cols.size() == 5);
        CHECK(m.trip_rows[0].level == 1 && m.trip_rows[0].title == "Trip  Now" && m.trip_rows[0].kind == 0);
        CHECK(m.trip_rows[1].level == 1 && m.trip_rows[1].title == "Charge  Now" && m.trip_rows[1].kind == 1 && m.trip_rows[1].summary.find("+31.2 kWh") == 0);
        CHECK(m.trip_rows[2].title.rfind("Trip  ", 0) == 0 && m.trip_rows[2].title.find("Now") == std::string::npos && m.trip_rows[2].summary.find("mi") != std::string::npos);
        CHECK(m.trip_rows[2].summary.find("mi/kWh") != std::string::npos && m.trip_rows[2].summary.find("\xe2\x86\x92") != std::string::npos);        // distance, efficiency, battery change
        CHECK(m.energy_big_a_label == "Distance  (this trip)" && m.energy_big_a == "2.0 mi" && m.energy_big_b_label == "Efficiency" && m.energy_big_b.find(" mi/kWh") != std::string::npos);
        CHECK(m.energy_link == "14 records");
        CHECK(ui->buttonRect(ID_TRIP_ROW0).w > 0 && ui->buttonRect(ID_TRIP_ROW0 + per - 1).w > 0 && ui->buttonRect(ID_TRIP_NEXT).w > 0 && ui->buttonRect(ID_TRIP_PREV).w > 0);
        const Rect r0 = ui->buttonRect(ID_TRIP_ROW0), r1 = ui->buttonRect(ID_TRIP_ROW0 + 1), nx = ui->buttonRect(ID_TRIP_NEXT); const int strip = 0;
        CHECK(r1.y >= r0.y + r0.h && r0.x + r0.w <= 1280 - strip && nx.y + nx.h <= 720);                  // rows stack, stay left of the pill, buttons are on screen
    }
    {   // paging
        tap(*ui, ID_TRIP_PREV); CHECK(ui->modelSnapshot().trip_page == 0);                                // disabled at the start
        const int pages = (14 + per - 1) / per, last = 14 - (pages - 1) * per;                              // the rows per page depend on the window; 14 records
        for (int p = 1; p < pages; ++p) tap(*ui, ID_TRIP_NEXT);
        Model m = ui->modelSnapshot(); CHECK(m.trip_page == pages - 1 && (int)m.trip_rows.size() == last);
        tap(*ui, ID_TRIP_NEXT); CHECK(ui->modelSnapshot().trip_page == pages - 1);                          // disabled at the end
        CHECK(ui->buttonRect(ID_TRIP_ROW0 + last).w == 0);                                                  // only `last` rows on the last page
        for (int p = 1; p < pages; ++p) tap(*ui, ID_TRIP_PREV);
        CHECK(ui->modelSnapshot().trip_page == 0);
    }
    {   // detail of a finished trip with a GPS track
        tap(*ui, ID_TRIP_NEXT); tap(*ui, ID_TRIP_ROW0);                                                    // page 2, first row
        Model m = ui->modelSnapshot(); CHECK(m.trip_detail && m.trip_rows.empty());
        CHECK(ui->buttonRect(ID_TRIP_BACK).w > 0 && ui->buttonRect(ID_TRIP_ROW0).w == 0 && ui->buttonRect(ID_TRIP_NEXT).w == 0);
        tap(*ui, ID_TRIP_BACK); m = ui->modelSnapshot(); CHECK(!m.trip_detail && m.trip_page == 1);     // back keeps the page
        tap(*ui, ID_TRIP_PREV); CHECK(ui->modelSnapshot().trip_page == 0);
        tap(*ui, ID_TRIP_ROW0 + 2);                                                                         // recent[0] = trip 12 (it has the track)
        m = ui->modelSnapshot(); CHECK(m.trip_detail && m.energy_big_b_label == "Efficiency" && m.energy_big_a == "14.9 mi");
        CHECK(row(m, "Driving time") && row(m, "Driving time")->value == "26 min");
        CHECK(row(m, "Used / regen") && row(m, "Used / regen")->value == "5.80 / 0.90" && row(m, "Avg / top speed") && row(m, "Avg / top speed")->value == "34 / 65");
        CHECK(row(m, "Battery") && row(m, "Battery")->value == "68 \xe2\x86\x92 62" && row(m, "Remaining") && row(m, "Pack max"));
        CHECK(row(m, "Outside") && row(m, "Outside")->value == "41 \xe2\x86\x92 46" && row(m, "Ended") && row(m, "Ended")->value == "parked  \xc2\xb7  data 97%" && row(m, "Notes") == nullptr);
        CHECK(m.energy_rows.size() <= 9);                                                                  // all of them fit beside the map
        CHECK(m.trip_track.size() >= 100 && m.trip_track.size() <= 310);                                    // thinned to ~300 points for drawing
        if (shots) for (int W : {1920, 1280}) for (int light = 0; light < 2; ++light) { Model sm = m; sm.light = light; sm.build = "aa-bridge test"; const int H = W * 9 / 16; Menu mn(W, H); Canvas c(W, H); mn.render(c, sm, 5000); dump(std::string(shots) + "/trip-detail-" + std::to_string(W) + (light ? "-light" : "-dark") + ".ppm", c); }
        if (shots) { Model sm = m; sm.build = "aa-bridge test"; Menu mn(700, 720); Canvas c(700, 720); mn.render(c, sm, 5000); dump(std::string(shots) + "/trip-detail-narrow.ppm", c); }   // the Sync 4 window: labels and values must not overlap
        if (shots) { Model nl; nl.mode = Mode::Energy; nl.energy_shown = true; nl.camera_enabled = false; nl.energy_tabs = {"Energy", "Charging", "Trips", "Vehicle"}; nl.energy_tab = 2; nl.energy_big_a_label = "Last trip"; nl.energy_big_a = "2.2 mi"; nl.energy_big_b_label = "mi/kWh"; nl.energy_big_b = "3.0"; nl.build = "aa-bridge test";
          nl.trip_rows = {{"Charge  Now", "+0.7 kWh   peak 10 kW   83 \xe2\x86\x92 83%", 1, 1}, {"Charge  Nov 28 11:37", "+1.0 kWh   peak 10 kW   82 \xe2\x86\x92 83%", 1, 0}, {"Trip  Nov 28 10:52", "2.2 mi   3.0 mi/kWh   84 \xe2\x86\x92 83%", 0, 0}}; nl.trip_pages = 1;
          Menu mn(700, 720); Canvas c(700, 720); mn.render(c, nl, 5000); dump(std::string(shots) + "/trips-list-narrow.ppm", c); }   // the Sync 4 window: titles and summaries must not overlap
        tap(*ui, ID_TRIP_BACK);
    }
    {   // a flagged trip shows its notes; a charge shows its own stats; a live item is detailed too
        tap(*ui, ID_TRIP_NEXT); tap(*ui, ID_TRIP_ROW0 + 2);                                                 // page 2: items 6..11 -> row 2 = item 8 = recent[6] = trip 6? find by content instead
        Model m = ui->modelSnapshot(); (void)m; tap(*ui, ID_TRIP_BACK); tap(*ui, ID_TRIP_PREV);
        // trip 11 is flagged and sits at recent[1] = item 3 = page 0 row 3
        tap(*ui, ID_TRIP_ROW0 + 3); m = ui->modelSnapshot();
        CHECK(m.trip_detail && row(m, "Notes") && row(m, "Notes")->level == 2 && row(m, "Notes")->value.find("energy sign unverified") != std::string::npos && row(m, "Ended")->level == 2);                  // coverage < 50% (the flagged fixture has gaps) is highlighted
        tap(*ui, ID_TRIP_BACK);
        tap(*ui, ID_TRIP_ROW0 + 1); m = ui->modelSnapshot();                                                // the live charge
        CHECK(m.trip_detail && m.energy_big_a.find("+31.2 kWh") == 0 && row(m, "Avg / peak power") && row(m, "Avg / peak power")->value == "30.5 / 48.2" && row(m, "By pack counter") && row(m, "Target") && row(m, "Charger") && row(m, "Charger")->value == "241 V, up to 48 A");
        CHECK(row(m, "Ended") && row(m, "Ended")->value.find("in progress") == 0 && m.trip_track.empty());
        if (shots) for (int light = 0; light < 2; ++light) { Model sm = m; sm.light = light; sm.build = "aa-bridge test"; Menu mn(1920, 1080); Canvas c(1920, 1080); mn.render(c, sm, 5000); dump(std::string(shots) + "/charge-detail-1920" + (light ? "-light" : "-dark") + ".ppm", c); }
        tap(*ui, ID_TRIP_BACK);
        tap(*ui, ID_TRIP_ROW0); m = ui->modelSnapshot();                                                    // the live trip
        CHECK(m.trip_detail && m.energy_big_a_label == "Distance" && row(m, "Started")->value == "Now" && row(m, "Ended")->value.find("in progress") == 0);
        CHECK(m.trip_track.empty() && m.trip_map_note == "Map appears when the trip ends");                         // the map's place is kept, and it says why it is empty
        if (shots) { Model sm = m; sm.build = "aa-bridge test"; Menu mn(700, 720); Canvas c(700, 720); mn.render(c, sm, 5000); dump(std::string(shots) + "/trip-live-narrow.ppm", c); }   // the map note must wrap inside its box
        tap(*ui, ID_TRIP_BACK);
        tap(*ui, ID_TRIP_ROW0 + 3); m = ui->modelSnapshot();                                                    // an older trip that has no track
        CHECK(m.trip_detail && m.trip_track.empty() && m.trip_map_note == "No GPS track for this trip");
        tap(*ui, ID_TRIP_BACK);
    }
    {   // the selection survives the 1 Hz refresh, and goes away when the user leaves the tab
        tap(*ui, ID_TRIP_ROW0 + 2); CHECK(ui->modelSnapshot().trip_detail);
        for (int i = 0; i < 3; ++i) { ui->setTripView(tv); wait(400); }
        CHECK(ui->modelSnapshot().trip_detail);
        tap(*ui, ID_ETAB0); tap(*ui, ID_ETAB0 + 2); Model m = ui->modelSnapshot(); CHECK(!m.trip_detail && m.trip_page == 0 && m.trip_rows.size() == (size_t)std::min(per, 13));
        // the live trip ends: its record moves into the finished list and the live rows disappear
        trip::TripView done = tv; done.trip_open = done.charge_open = false; trip::Record fin = tv.cur_trip; fin.end_reason = "parked"; fin.seq = 13; done.recent.insert(done.recent.begin(), fin);
        ui->setTripView(done); wait(1100); m = ui->modelSnapshot(); CHECK(m.trip_rows.size() == (size_t)std::min(per, 13) && m.trip_rows[0].level == 0 && m.energy_big_a_label == "Distance  (last trip)" && m.energy_link == "13 records");
        if (shots) for (int W : {1920, 1280}) for (int light = 0; light < 2; ++light) { ui->setTripView(tv); wait(1100); Model sm = ui->modelSnapshot(); sm.light = light; sm.build = "aa-bridge test"; const int H = W * 9 / 16; Menu mn(W, H); Canvas c(W, H); mn.render(c, sm, 5000); dump(std::string(shots) + "/trip-list-" + std::to_string(W) + (light ? "-light" : "-dark") + ".ppm", c); }
    }
    ui->stop();
    std::printf(fails ? "TRIPS UI TEST FAILED (%d)\n" : "TRIPS UI TEST PASSED (ALL PASSED)\n", fails);
    return fails ? 1 : 0;
}
