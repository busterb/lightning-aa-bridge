// The Radio pane and page through UiController with a fake radio: what the pane shows, Play/Stop, Next/Prev (wrapping), the page's station buttons and paging,
// Nearby, that the last station is saved, and that nothing radio appears without a radio. Built by CMake as radio-ui-test.
#include <chrono>
#include <cstdio>
#include <fstream>
#include <functional>
#include <memory>
#include <mutex>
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
static std::string slurp(const std::string& p) { std::ifstream f(p); return std::string((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>()); }
static void tap(UiController& ui, int id) { const Rect r = ui.buttonRect(id); if (r.w <= 0) { std::printf("  (no button %d)\n", id); return; } const int x = r.x + r.w / 2, y = r.y + r.h / 2; ui.onTouch(x, y, 0); wait(120); ui.onTouch(x, y, 1); wait(350); }

struct FakeRadio : RadioControl {
    std::mutex m; RadioState st; std::vector<std::string> plays; int stops = 0, nearbys = 0;
    void play(const std::string& u) override { std::lock_guard<std::mutex> l(m); plays.push_back(u); st.url = u; st.phase = RadioState::Playing; st.title = "Song at " + u.substr(8, 1); ++st.serial; }
    void stop() override { std::lock_guard<std::mutex> l(m); ++stops; st.phase = RadioState::Idle; st.title.clear(); ++st.serial; }
    void refreshNearby() override { std::lock_guard<std::mutex> l(m); ++nearbys; st.message = "Searching..."; st.searching = true; ++st.serial; }
    RadioState state() override { std::lock_guard<std::mutex> l(m); return st; }
    unsigned serial() override { std::lock_guard<std::mutex> l(m); return st.serial; }
    void set(const std::vector<RadioStation>& s) { std::lock_guard<std::mutex> l(m); st.stations = s; ++st.serial; }
    std::string lastPlay() { std::lock_guard<std::mutex> l(m); return plays.empty() ? "" : plays.back(); }
};
static std::string U(char c) { return std::string("https://") + c + ".example/s"; }

int main(int argc, char** argv) {
    gst_init(&argc, &argv);
    const std::string pf = "/tmp/radio-ui-test-prefs.conf"; put(pf, "start_mode=pip\n");
    Config cfg; cfg.camera_enable = false; cfg.obd_enable = false; cfg.radio_enable = true; cfg.prefs_path = pf;

    {   // no radio object: no radio controls, no Settings row
        auto ui = std::make_shared<UiController>(cfg, std::make_shared<Compositor>(cfg));
        ui->start(); wait(300);
        Model m = ui->modelSnapshot(); CHECK(!m.radio_available && m.pane_radio && ui->buttonRect(ID_RADIO_PLAY).w == 0 && ui->buttonRect(ID_RADIO_LIST).w == 0);
        ui->stop();
    }

    auto ui = std::make_shared<UiController>(cfg, std::make_shared<Compositor>(cfg));
    auto fake = std::make_shared<FakeRadio>();
    fake->set({{"Alpha", U('a')}, {"Bravo", U('b')}, {"Charlie", U('c')}});
    ui->setRadio(fake); ui->start(); wait(400);
    CHECK(ui->mode() == Mode::Pip && ui->paneContent() == PaneContent::Radio);
    {   // the pane: nothing selected yet; the controls are there (there is no Fav any more)
        Model m = ui->modelSnapshot();
        CHECK(m.radio_available && m.pane_radio && m.radio_phase == 0 && m.radio_name.empty() && m.radio_has_station && m.radio_pages == 1);
        CHECK(ui->buttonRect(ID_RADIO_PLAY).w > 0 && ui->buttonRect(ID_RADIO_LIST).w > 0);
        { const Rect r = m.layout.camera.rect; CHECK(r.w > 0 && r.w * 2 >= r.h * 7); }                       // the window with the radio is short: at least 3.5 : 1 (half the height of a 16:9 window)
    }
    // Play with nothing selected starts the first station, and remembers it
    tap(*ui, ID_RADIO_PLAY); CHECK(fake->lastPlay() == U('a'));
    { Model m = ui->modelSnapshot(); CHECK(m.radio_phase == 2 && m.radio_name == "Alpha" && m.radio_title == "Song at a"); }
    CHECK(ui->prefs().radio_last == U('a'));
    // steering-wheel Next / Prev while the radio plays: next / previous station in list order, wrapping
    CHECK(ui->radioStep(1)); CHECK(fake->lastPlay() == U('b'));
    CHECK(ui->radioStep(1)); CHECK(fake->lastPlay() == U('c'));
    CHECK(ui->radioStep(1)); CHECK(fake->lastPlay() == U('a'));
    CHECK(ui->radioStep(-1)); CHECK(fake->lastPlay() == U('c'));
    // Stop: while playing the same button stops it; with the radio off the wheel keys are the phone's again
    { const int stops0 = fake->stops; tap(*ui, ID_RADIO_PLAY); CHECK(fake->stops == stops0 + 1); Model m = ui->modelSnapshot(); CHECK(m.radio_phase == 0 && m.radio_name == "Charlie"); CHECK(!ui->radioStep(1)); }
    // Play again resumes the selected station, not the first one
    tap(*ui, ID_RADIO_PLAY); CHECK(fake->lastPlay() == U('c'));

    // a failure shows in the pane
    { std::lock_guard<std::mutex> l(fake->m); fake->st.phase = RadioState::Error; fake->st.message = "Stream not available"; ++fake->st.serial; }
    wait(300); { Model m = ui->modelSnapshot(); CHECK(m.radio_phase == 3 && m.radio_msg == "Stream not available" && m.radio_title.empty()); }

    // the page: Max opens it; 14 stations = a page of 12 (two columns of six) and a page of 2; tapping a button plays that station; Nearby calls the radio
    { std::vector<RadioStation> s; for (char c = 'a'; c <= 'n'; ++c) s.push_back({std::string("Station ") + (char)(c - 32), U(c)}); fake->set(s); }
    tap(*ui, ID_PANE_MAX);
    CHECK(ui->screen() == Screen::Radio);
    { Model m = ui->modelSnapshot(); CHECK(m.radio_pages == 2 && m.radio_page == 0 && m.radio_rows.size() == (size_t)kRadioPerPage && m.radio_rows[0].name == "Station A"); }
    tap(*ui, ID_RADIO_ROW0 + 1); CHECK(fake->lastPlay() == U('b'));
    tap(*ui, ID_RADIO_ROW0 + 11); CHECK(fake->lastPlay() == U('l'));
    tap(*ui, ID_RADIO_PAGE_NEXT);
    { Model m = ui->modelSnapshot(); CHECK(m.radio_page == 1 && m.radio_rows.size() == 2); }
    tap(*ui, ID_RADIO_ROW0); CHECK(fake->lastPlay() == U('m'));                                                  // page 2, first button = the 13th station
    tap(*ui, ID_RADIO_PAGE_PREV);
    { Model m = ui->modelSnapshot(); CHECK(m.radio_page == 0); }
    tap(*ui, ID_RADIO_NEARBY); CHECK(fake->nearbys == 1);
    { Model m = ui->modelSnapshot(); CHECK(m.radio_searching && m.radio_msg == "Searching..."); }
    tap(*ui, ID_BACK); CHECK(ui->screen() != Screen::Radio);
    tap(*ui, ID_RADIO_LIST); CHECK(ui->screen() == Screen::Radio);                       // the pane's List button opens the page
    tap(*ui, ID_BACK); CHECK(ui->screen() != Screen::Radio);

    // the last station survives a restart
    ui->stop(); wait(300);
    { const std::string s = slurp(pf); CHECK(s.find("radio_last=" + U('m')) != std::string::npos && s.find("radio_fav") == std::string::npos); }
    { auto ui2 = std::make_shared<UiController>(cfg, std::make_shared<Compositor>(cfg)); CHECK(ui2->prefs().radio_last == U('m')); }

    {   // Settings > Phone Bluetooth: two taps start the reset (in the background), the outcome is shown, and nothing is offered without a reset function
        auto none = std::make_shared<UiController>(cfg, std::make_shared<Compositor>(cfg)); none->start(); wait(300);
        tap(*none, ID_SETTINGS); CHECK(none->screen() == Screen::Settings && none->buttonRect(ID_PHONES_FORGET).w == 0); none->stop();
        auto pu = std::make_shared<UiController>(cfg, std::make_shared<Compositor>(cfg));
        int calls = 0; std::function<void(int)> finish; pu->setPhoneReset([&](std::function<void(int)> done) { ++calls; finish = std::move(done); });
        pu->start(); wait(300); tap(*pu, ID_SETTINGS);
        CHECK(pu->screen() == Screen::Settings && pu->buttonRect(ID_PHONES_FORGET).w > 0);
        tap(*pu, ID_PHONES_FORGET); CHECK(calls == 0);                                    // the first tap only arms
        tap(*pu, ID_PHONES_FORGET); CHECK(calls == 1 && pu->modelSnapshot().phones_msg.find("Forgetting") == 0);
        tap(*pu, ID_PHONES_FORGET); tap(*pu, ID_PHONES_FORGET); CHECK(calls == 1);          // one reset at a time
        finish(2); wait(100); CHECK(pu->modelSnapshot().phones_msg.find("Forgot 2 phones") == 0);
        tap(*pu, ID_PHONES_FORGET); tap(*pu, ID_PHONES_FORGET); CHECK(calls == 2); finish(-1); wait(100); CHECK(pu->modelSnapshot().phones_msg == "Could not reach Bluetooth");
        pu->stop();
    }

    {   // Energy and Radio both available, Window mode: the pill's radio icon turns the Radio panel on next to Energy (stacked) and stays in Window mode; the Energy icon then turns Energy off
        const std::string pf2 = "/tmp/radio-ui-test-prefs2.conf"; put(pf2, "start_mode=pip\n");
        Config c2 = cfg; c2.obd_enable = true; c2.prefs_path = pf2;
        auto u2 = std::make_shared<UiController>(c2, std::make_shared<Compositor>(c2)); auto f2 = std::make_shared<FakeRadio>(); f2->set({{"Alpha", U('a')}});
        u2->setRadio(f2); u2->start(); wait(400);
        CHECK(u2->mode() == Mode::Pip && u2->paneContent() == PaneContent::Energy);                          // automatic: Energy while OBD is on
        u2->onTouch(10, 10, 0); wait(80); u2->onTouch(10, 10, 1); wait(300);                               // wake the pill
        tap(*u2, ID_RADIO_OPEN);
        CHECK(u2->mode() == Mode::Pip && u2->paneContent() == PaneContent::Both && u2->screen() != Screen::Radio);
        { Model b = u2->modelSnapshot(); CHECK(b.pane_energy && b.pane_radio); }
        tap(*u2, ID_MODE_ENERGY);
        CHECK(u2->mode() == Mode::Pip && u2->paneContent() == PaneContent::Radio);
        tap(*u2, ID_RADIO_OPEN);                                                                             // last panel off: no camera here, so back to Android Auto
        CHECK(u2->mode() == Mode::FullAA);
        u2->stop();
    }

    {   // the gate countdown prompt: `door gate 2` on the control FIFO shows it with a Cancel button; Cancel writes the marker the watcher reads; it times out by itself
        const std::string cancel = "/tmp/radio-ui-test-door-cancel"; std::remove(cancel.c_str());
        Config c3 = cfg; c3.door_cancel_path = cancel;
        auto u3 = std::make_shared<UiController>(c3, std::make_shared<Compositor>(c3)); u3->start(); wait(300);
        CHECK(!u3->modelSnapshot().door_on && u3->buttonRect(ID_DOOR_CANCEL).w == 0);
        u3->command("door gate 0"); u3->command("door gate x"); CHECK(!u3->modelSnapshot().door_on);                  // bad commands: no prompt
        u3->command("door gate 3"); wait(300);
        { Model m = u3->modelSnapshot(); CHECK(m.door_on && m.door_text.rfind("Opening gate in ", 0) == 0 && m.door_text.find(" s") != std::string::npos); }
        CHECK(u3->buttonRect(ID_DOOR_CANCEL).w > 0);
        tap(*u3, ID_DOOR_CANCEL);
        CHECK(!u3->modelSnapshot().door_on && slurp(cancel) == "gate\n");
        u3->command("door taylor_gdo 5 closing"); wait(200); { Model m = u3->modelSnapshot(); CHECK(m.door_on && m.door_text.rfind("Closing taylor gdo in ", 0) == 0); }   // underscores read as spaces   // the verb
        u3->command("door clear");
        u3->command("door gate 1"); wait(1500); CHECK(!u3->modelSnapshot().door_on && u3->buttonRect(ID_DOOR_CANCEL).w == 0);   // runs out: gone, nothing written
        std::remove(cancel.c_str()); u3->command("door gate 5"); u3->command("door clear"); CHECK(!u3->modelSnapshot().door_on);
        u3->stop();
    }

    std::printf(fails ? "%d FAILED\n" : "ALL PASSED\n", fails);
    return fails != 0;
}
