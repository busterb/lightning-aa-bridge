// The tabbed Energy page: tab strip geometry and intents (Menu), what each tab shows (Drive / Charging / Trips), and the Charging auto-switch rules
// (UiController). Set ENERGY_TABS_SHOTS=<dir> to also write a PPM screenshot of every tab. Built by CMake as energy-tabs-test.
#include <chrono>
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
static int64_t steadyMs() { return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count(); }
static void put(const std::string& p, const std::string& s) { std::ofstream f(p, std::ios::binary); f << s; }
static void tap(UiController& ui, int id) { const Rect r = ui.buttonRect(id); if (r.w <= 0) return; const int x = r.x + r.w / 2, y = r.y + r.h / 2; ui.onTouch(x, y, 0); wait(120); ui.onTouch(x, y, 1); wait(350); }
static void dump(const std::string& path, Canvas& c) { FILE* f = fopen(path.c_str(), "wb"); if (!f) return; fprintf(f, "P6\n%d %d\n255\n", c.w(), c.h()); for (int i = 0; i < c.w() * c.h(); ++i) fwrite(c.data() + i * 4, 1, 3, f); fclose(f); }
static const Model::EnergyRow* row(const Model& m, const std::string& label) { for (const auto& r : m.energy_rows) if (r.label == label) return &r; return nullptr; }
// OBD snapshot, plugged in and charging (or not), stamped now
static obd::Snapshot snap(bool plugged) {
    obd::Snapshot s; s.now_ms = steadyMs(); s.vehicle_awake = true; s.port_present = s.adapter_ok = true;
    auto set = [&](obd::Field& f, double v) { f.v = v; f.at_ms = s.now_ms; f.ok = true; };
    set(s.soc, 54.0); set(s.energy_kwh, 62.0); set(s.t_pack, 24.0); set(s.lv_v, 13.9); set(s.pack_v, 395.0);
    if (plugged) { set(s.chg_state, obd::CHG_CHARGING); set(s.pack_a, -60.0); set(s.pack_kw, -23.7); set(s.soc_target, 80.0); set(s.evse_v, 240.0); set(s.evse_a, 48.0); set(s.pilot_duty, 80.0); set(s.chg_power_limit_kw, 150.0); set(s.chg_out_a, 58.0); }
    if (!plugged) { set(s.chg_state, obd::CHG_NOT_READY); set(s.prox_status, 0); }                // a real adapter answers "not plugged in"
    return s;
}
static void feed(UiController& ui, bool plugged, int ms) { for (int t = 0; t < ms; t += 250) { ui.setEnergy(snap(plugged)); wait(250); } }

int main(int argc, char** argv) {
    gst_init(&argc, &argv);
    const char* shots = getenv("ENERGY_TABS_SHOTS");

    if (shots) {   // the Sync 4's narrow, tall window: the long tile text ("Not plugged in") must fit its tile (look at charging-narrow.ppm)
        Menu mn(700, 720); Canvas c(700, 720);
        Model m; m.mode = Mode::Energy; m.energy_shown = true; m.camera_enabled = false; m.energy_tabs = {"Drive", "Charging", "Trips"}; m.energy_tab = 1;
        m.energy_big_a_label = "Charging"; m.energy_big_a = "Not plugged in"; m.energy_big_b_label = "Battery"; m.energy_big_b = "84%";
        mn.render(c, m, 1000); dump(std::string(shots) + "/charging-narrow.ppm", c);
    }
    if (shots) {   // the Wh/mi graph with its legend in the narrow window (no title, one-line legend; look at whmi-narrow.ppm)
        Menu mn(700, 720); Canvas c(700, 720);
        Model m; m.mode = Mode::Energy; m.energy_shown = true; m.camera_enabled = false; m.energy_tabs = {"Drive", "Charging", "Trips"}; m.energy_tab = 0;
        m.energy_big_a_label = "Power"; m.energy_big_a = "42.1 kW"; m.energy_big_b_label = "Wh/mi (30 s)"; m.energy_big_b = "512";
        for (int i = 0; i < 30; ++i) m.wh_bars.push_back(i % 9 == 0 ? -120.f : 380.f + (i * 37) % 260); m.wh_avg = 470;
        mn.render(c, m, 1000); dump(std::string(shots) + "/whmi-narrow.ppm", c);
    }
    if (shots) {   // one big spike and a little regen: the zero line is near the bottom, the scale labels must not sit on each other (whmi-spike.ppm)
        Menu mn(700, 720); Canvas c(700, 720);
        Model m; m.mode = Mode::Energy; m.energy_shown = true; m.camera_enabled = false; m.energy_tabs = {"Drive", "Charging", "Trips"}; m.energy_tab = 0;
        m.energy_big_a_label = "Power"; m.energy_big_a = "42.1 kW"; m.energy_big_b_label = "Wh/mi (30 s)"; m.energy_big_b = "512";
        for (int i = 0; i < 12; ++i) m.wh_bars.push_back(i == 3 ? 1100.f : i == 8 ? -60.f : 420.f); m.wh_avg = 424;
        mn.render(c, m, 1000); dump(std::string(shots) + "/whmi-spike.ppm", c);
    }
    {   // ---- Wh/mi graph: renders on the Energy tab at both sizes (look at the screenshots with ENERGY_TABS_SHOTS=dir)
        for (int W : {1280, 1920}) {
            const int H = W * 9 / 16; Menu mn(W, H); Canvas c(W, H);
            Model m; m.mode = Mode::Energy; m.energy_shown = true; m.camera_enabled = false; m.energy_tabs = {"Drive", "Charging", "Trips"}; m.energy_tab = 0;
            m.energy_big_a_label = "Power"; m.energy_big_a = "42.1 kW"; m.energy_big_b_label = "Wh/mi (30 s)"; m.energy_big_b = "512";
            for (int i = 0; i < 44; ++i) m.wh_bars.push_back(i % 9 == 0 ? -120.f : 380.f + (i * 37) % 260); m.wh_avg = 470;
            for (const char* l : {"Average, last 5 mi", "Average, last 15 mi", "Battery", "Energy remaining"}) { Model::EnergyRow r; r.label = l; r.value = "470"; r.unit = "Wh/mi"; m.energy_rows.push_back(r); }
            mn.render(c, m, 1000);
            if (shots) dump(std::string(shots) + "/whmi-" + std::to_string(W) + ".ppm", c);
        }
    }
    // ---- Menu: tab strip geometry and intents (no controller)
    for (int W : {1280, 1920}) {
        const int H = W * 9 / 16;
        Menu mn(W, H); Canvas c(W, H);
        Model m; m.mode = Mode::Energy; m.energy_shown = true; m.camera_enabled = false; m.energy_tabs = {"Drive", "Charging", "Trips"}; m.energy_tab = 1; m.energy_dot_tab = 1;
        mn.render(c, m, 1000);
        const Rect strip{W, 0, 0, H};   // no right-edge strip any more: the control bar is at the top
        int found = 0; Rect prev{};
        for (int i = 0; i < 3; ++i) {
            const UiButton* b = nullptr; for (const auto& x : mn.buttons()) if (x.id == ID_ETAB0 + i) b = &x;
            CHECK(b != nullptr); if (!b) continue; ++found;
            CHECK(b->rect.x >= 0 && b->rect.y >= 0 && b->rect.x + b->rect.w <= strip.x && b->rect.h >= 40);   // inside the page, left of the pill strip, tappable size
            if (i) CHECK(b->rect.x >= prev.x + prev.w);                                                          // in order, not overlapping
            prev = b->rect;
            Intent it = mn.activate(ID_ETAB0 + i, m); CHECK(it.kind == Intent::SetEnergyTab && it.i == i);
            mn.render(c, m, 1000);
        }
        CHECK(found == 3);
        Model other = m; other.mode = Mode::FullAA; mn.render(c, other, 2000);
        bool any = false; for (const auto& x : mn.buttons()) if (x.id >= ID_ETAB0 && x.id < ID_ETAB0 + 5) any = true;
        CHECK(!any);                                                                                              // no tab strip outside the Energy page
        Model none = m; none.energy_tabs.clear(); mn.render(c, none, 3000);
        any = false; for (const auto& x : mn.buttons()) if (x.id >= ID_ETAB0 && x.id < ID_ETAB0 + 5) any = true;
        CHECK(!any);                                                                                              // an empty tab list means no strip
    }

    // ---- UiController: contents of each tab and the auto-switch rules
    const std::string pf = "/tmp/energy-tabs-test-prefs.conf";
    put(pf, "start_mode=aa\n");
    Config cfg; cfg.camera_enable = false; cfg.obd_enable = true; cfg.prefs_path = pf; cfg.charge_switch_s = 1; cfg.unplug_clear_s = 2;
    auto ui = std::make_shared<UiController>(cfg, std::make_shared<Compositor>(cfg));
    ui->start();
    ui->command("mode energy"); wait(300);
    CHECK(ui->mode() == Mode::Energy && ui->energyTab() == 0);
    { ui->setEnergy(snap(false)); wait(200); const Model e0 = ui->modelSnapshot();     // OBD data but no pack-power history yet: the Wh/mi tile says so (it never uses the truck\'s energy sensor)
      CHECK(e0.energy_big_b_label.find("Wh/mi") == 0 && e0.energy_big_b == "No data" && e0.wh_bars.empty()); }
    CHECK(ui->buttonRect(ID_ETAB0).w > 0 && ui->buttonRect(ID_ETAB0 + 1).w > 0 && ui->buttonRect(ID_ETAB0 + 2).w > 0 && ui->buttonRect(ID_ETAB0 + 3).w == 0);   // three tabs even before any OBD data
    {   // the 1 Hz live refresh redraws only when what the page shows has changed (a drawing costs ~65 ms of the UI thread on the Pi)
        for (int i = 0; i < 3; ++i) { ui->setEnergy(snap(false)); wait(700); }
        const unsigned r0 = ui->overlayRenders();
        for (int i = 0; i < 6; ++i) { ui->setEnergy(snap(false)); wait(700); }                  // fresh snapshots, identical values: ~4 s
        CHECK(ui->overlayRenders() - r0 <= 1);
        obd::Snapshot ch = snap(false); ch.soc.v = 61.5; ui->setEnergy(ch); const unsigned r1 = ui->overlayRenders(); wait(1800);   // a value changed: it is drawn
        CHECK(ui->overlayRenders() > r1);
    }
    {   // Drive tab: OBD rows plus what the truck's sensor channel adds (speed, cruise, range, GPS); stale values leave their rows out
        vehicle::Snapshot v; v.now_ms = steadyMs();
        auto set = [&](auto& f, auto x, int64_t age = 0) { f.set(x, v.now_ms - age); };
        set(v.speed_mps, 13.4112); set(v.gear, 101); set(v.parking_brake, true); set(v.night, false); set(v.driving_status, 26); set(v.range_m, 312000.0); set(v.low_fuel, false);
        set(v.alt_m, 12.34); set(v.bearing_deg, 90.0); set(v.sats_in_use, 7); set(v.sats_in_view, 11);
        set(v.cruise_engaged, true); set(v.cruise_set_mps, 29.0576);
        ui->setVehicleSnapshot(v);
        tap(*ui, ID_ETAB0); CHECK(ui->energyTab() == 0);
        Model m = ui->modelSnapshot();
        CHECK(m.energy_tab == 0 && m.energy_tabs.size() == 3 && m.energy_tabs[0] == "Drive" && m.energy_big_a_label == "Power");
        CHECK(m.truck_on && m.truck_gear == 101 && m.truck_brake == 1);                       // gear and parking brake are on the drawing, not repeated as rows
        CHECK(!row(m, "Gear") && !row(m, "Parking brake") && !row(m, "Driving status") && !row(m, "Low battery warning"));
        const auto* sp = row(m, "Speed"); CHECK(sp && sp->value == "30" && sp->unit == "mph");
        const auto* hd = row(m, "Heading"); CHECK(hd && hd->value.find("90") == 0 && hd->value.find("E") != std::string::npos);
        CHECK(!row(m, "Range (truck)"));                                                      // the truck range is not shown
        const auto* cr = row(m, "Cruise control"); CHECK(cr && cr->value == "set 65 mph");
        CHECK(ui->buttonRect(ID_ETAB0 + 3).w == 0);                                           // no fourth tab
        vehicle::Snapshot old = v; old.now_ms = steadyMs();
        old.speed_mps.at_ms -= 30000; old.sats_in_use.at_ms -= 30000; old.gear.at_ms -= 90000;
        ui->setVehicleSnapshot(old); Model ms = ui->modelSnapshot();
        CHECK(!row(ms, "Speed") && !row(ms, "GPS satellites") && ms.truck_gear == -1);       // stale: no row, unknown gear on the drawing
        ui->setVehicleSnapshot(v);
    }
    {   // Charging tab content, unplugged and plugged
        tap(*ui, ID_ETAB0 + 1);
        ui->setEnergy(snap(false)); wait(200); Model m = ui->modelSnapshot();
        CHECK(m.energy_tab == 1 && m.energy_big_a == "Not plugged in" && m.energy_big_b == "54%" && m.energy_dot_tab == -1);
        { obd::Snapshot u = snap(false); u.chg_state = obd::Field(); u.prox_status = obd::Field(); ui->setEnergy(u); wait(200); Model mu = ui->modelSnapshot();      // no charge data at all (no adapter): do not claim "not plugged in"
          CHECK(mu.energy_big_a == "No data" && mu.energy_big_b == "54%" && mu.energy_link.find("OBD: ") == 0 && mu.energy_link.find("replies/s") != std::string::npos && mu.energy_link.find("plugged") == std::string::npos); ui->setEnergy(snap(false)); wait(200); }
        ui->setEnergy(snap(true)); wait(200); m = ui->modelSnapshot();
        CHECK(m.energy_big_a_label == "Charging" && row(m, "Charge state") && row(m, "Pack allows") && m.energy_dot_tab == 1);
        if (shots) {   // screenshots of the three tabs (plugged in) at 1920x1080 and 1280x720
            for (int W : {1920, 1280}) for (int t = 0; t < 3; ++t) for (int light = 0; light < 2; ++light) {
                ui->setEnergy(snap(true)); tap(*ui, ID_ETAB0 + t); Model sm = ui->modelSnapshot(); const int H = W * 9 / 16;
                Menu mn(W, H); Canvas c(W, H); sm.build = "aa-bridge test"; sm.light = light; mn.render(c, sm, 5000);
                dump(std::string(shots) + "/tab" + std::to_string(t) + "-" + std::to_string(W) + (light ? "-light" : "-dark") + ".ppm", c);
            }
        }
    }
    {   // auto-switch: the Energy page is open on the Energy tab. A short plug-in blip does nothing; a real plug-in switches once
        tap(*ui, ID_ETAB0); CHECK(ui->energyTab() == 0);                         // (a manual tap counts as the user's choice for this plug-in)
        feed(*ui, false, 3500);                                                  // unplugged longer than unplug_clear_s: re-armed
        feed(*ui, true, 500); feed(*ui, false, 800);                             // blip shorter than charge_switch_s
        CHECK(ui->energyTab() == 0);
        feed(*ui, true, 2500);                                                   // a real plug-in
        CHECK(ui->energyTab() == 1);
        tap(*ui, ID_ETAB0); CHECK(ui->energyTab() == 0);                         // the user goes back...
        feed(*ui, true, 2500); CHECK(ui->energyTab() == 0);                      // ...and we never switch again during this plug-in
        feed(*ui, false, 3500);                                                  // unplug: re-armed
        feed(*ui, true, 2500); CHECK(ui->energyTab() == 1);                      // next plug-in switches again
    }
    {   // the page is not open at plug-in time: no switch, even when it is opened later
        ui->command("mode aa"); tap(*ui, ID_ETAB0);                              // (not on the page: no button, the tap does nothing)
        feed(*ui, false, 3500); ui->command("mode aa");
        // reset the tab to Energy through the page itself
        ui->command("mode energy"); wait(300); tap(*ui, ID_ETAB0); ui->command("mode aa"); wait(200);
        feed(*ui, false, 3500);                                                  // unplugged long enough to re-arm (the manual tap above disarmed it)
        feed(*ui, true, 2500);                                                   // plugged in while Android Auto is full-screen
        ui->command("mode energy"); wait(400);
        CHECK(ui->energyTab() == 0);                                             // not pulled to Charging: that plug-in's one switch was spent while the page was closed
        Model m = ui->modelSnapshot(); CHECK(m.energy_dot_tab == 1);             // the Charging tab carries a dot instead
    }
    ui->stop();
    std::printf(fails ? "ENERGY TABS TEST FAILED (%d)\n" : "ENERGY TABS TEST PASSED (ALL PASSED)\n", fails);
    return fails ? 1 : 0;
}
