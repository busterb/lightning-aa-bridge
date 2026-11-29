// The Radio pane and page through UiController with a fake radio: what the pane shows, Play/Stop, Next/Prev (wrapping, favorites first), Fav, the page's rows and paging,
// Nearby, that the last station and the favorites are saved, and that nothing radio appears without a radio. Built by CMake as radio-ui-test.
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
        Model m = ui->modelSnapshot(); CHECK(!m.radio_available && m.pane_radio && ui->buttonRect(ID_RADIO_PLAY).w == 0 && ui->buttonRect(ID_RADIO_NEXT).w == 0);
        ui->stop();
    }

    auto ui = std::make_shared<UiController>(cfg, std::make_shared<Compositor>(cfg));
    auto fake = std::make_shared<FakeRadio>();
    fake->set({{"Alpha", U('a')}, {"Bravo", U('b')}, {"Charlie", U('c')}});
    ui->setRadio(fake); ui->start(); wait(400);
    CHECK(ui->mode() == Mode::Pip && ui->paneContent() == PaneContent::Radio);
    {   // the pane: nothing selected yet; controls are there; Fav has nothing to act on
        Model m = ui->modelSnapshot();
        CHECK(m.radio_available && m.pane_radio && m.radio_phase == 0 && m.radio_name.empty() && m.radio_has_station && m.radio_pages == 1);
        CHECK(ui->buttonRect(ID_RADIO_PLAY).w > 0 && ui->buttonRect(ID_RADIO_PREV).w > 0 && ui->buttonRect(ID_RADIO_NEXT).w > 0 && ui->buttonRect(ID_RADIO_FAV).w > 0);
    }
    // Play with nothing selected starts the first station, and remembers it
    tap(*ui, ID_RADIO_PLAY); CHECK(fake->lastPlay() == U('a'));
    { Model m = ui->modelSnapshot(); CHECK(m.radio_phase == 2 && m.radio_name == "Alpha" && m.radio_title == "Song at a" && !m.radio_fav_now); }
    CHECK(ui->prefs().radio_last == U('a'));
    // Next / Prev walk the list and wrap
    tap(*ui, ID_RADIO_NEXT); CHECK(fake->lastPlay() == U('b'));
    tap(*ui, ID_RADIO_NEXT); CHECK(fake->lastPlay() == U('c'));
    tap(*ui, ID_RADIO_NEXT); CHECK(fake->lastPlay() == U('a'));
    tap(*ui, ID_RADIO_PREV); CHECK(fake->lastPlay() == U('c'));
    // Fav: the current station moves to the front of the list and is saved; Next then goes by the new order (Charlie, Alpha, Bravo)
    tap(*ui, ID_RADIO_FAV);
    { Model m = ui->modelSnapshot(); CHECK(m.radio_fav_now && m.radio_name == "Charlie"); CHECK(ui->prefs().radio_fav.size() == 1 && ui->prefs().radio_fav[0] == U('c')); }
    tap(*ui, ID_RADIO_NEXT); CHECK(fake->lastPlay() == U('a'));
    tap(*ui, ID_RADIO_NEXT); CHECK(fake->lastPlay() == U('b'));
    tap(*ui, ID_RADIO_NEXT); CHECK(fake->lastPlay() == U('c'));                                                  // wrapped to the favorite at the front
    // Stop: while playing the same button stops it
    { const int stops0 = fake->stops; tap(*ui, ID_RADIO_PLAY); CHECK(fake->stops == stops0 + 1); Model m = ui->modelSnapshot(); CHECK(m.radio_phase == 0 && m.radio_name == "Charlie"); }
    // Play again resumes the selected station, not the first one
    tap(*ui, ID_RADIO_PLAY); CHECK(fake->lastPlay() == U('c'));
    // Un-favorite
    tap(*ui, ID_RADIO_FAV); CHECK(ui->prefs().radio_fav.empty());

    // a failure shows in the pane
    { std::lock_guard<std::mutex> l(fake->m); fake->st.phase = RadioState::Error; fake->st.message = "Stream not available"; ++fake->st.serial; }
    wait(300); { Model m = ui->modelSnapshot(); CHECK(m.radio_phase == 3 && m.radio_msg == "Stream not available" && m.radio_title.empty()); }

    // the page: Max opens it; 7 stations = 2 pages of 5; rows act on what is shown; Nearby calls the radio
    { std::vector<RadioStation> s; for (char c = 'a'; c <= 'g'; ++c) s.push_back({std::string("Station ") + (char)(c - 32), U(c)}); fake->set(s); }
    tap(*ui, ID_RADIO_FAV);                                                                                      // (current is Charlie again, in the list as 'Station C')
    tap(*ui, ID_PANE_MAX);
    CHECK(ui->screen() == Screen::Radio);
    { Model m = ui->modelSnapshot(); CHECK(m.radio_pages == 2 && m.radio_page == 0 && m.radio_rows.size() == 5);
      CHECK(!m.radio_rows.empty() && m.radio_rows[0].fav && m.radio_rows[0].name == "Station C" && !m.radio_rows[1].fav); }                       // the favorite leads
    tap(*ui, ID_RADIO_ROW0 + 1); CHECK(fake->lastPlay() == U('a'));                                              // second row = first non-favorite
    tap(*ui, ID_RADIO_FAVROW0 + 2);                                                                              // third row = Station B
    CHECK(ui->prefs().radio_fav.size() == 2 && ui->prefs().radio_fav[1] == U('b'));
    tap(*ui, ID_RADIO_PAGE_NEXT);
    { Model m = ui->modelSnapshot(); CHECK(m.radio_page == 1 && m.radio_rows.size() == 2); }
    tap(*ui, ID_RADIO_ROW0); CHECK(fake->lastPlay() == U('f'));                                                  // page 2, row 1: favorites C and B, then a d e -> f is the 6th
    tap(*ui, ID_RADIO_PAGE_PREV);
    { Model m = ui->modelSnapshot(); CHECK(m.radio_page == 0); }
    tap(*ui, ID_RADIO_NEARBY); CHECK(fake->nearbys == 1);
    { Model m = ui->modelSnapshot(); CHECK(m.radio_searching && m.radio_msg == "Searching..."); }
    tap(*ui, ID_BACK); CHECK(ui->screen() != Screen::Radio);
    tap(*ui, ID_RADIO_LIST); CHECK(ui->screen() == Screen::Radio);                       // the pane's List button opens the page
    tap(*ui, ID_BACK); CHECK(ui->screen() != Screen::Radio);

    // everything the user chose survives a restart
    ui->stop(); wait(300);
    { const std::string s = slurp(pf); CHECK(s.find("radio_fav=" + U('c')) != std::string::npos && s.find("radio_fav=" + U('b')) != std::string::npos && s.find("radio_last=" + U('f')) != std::string::npos); }
    { auto ui2 = std::make_shared<UiController>(cfg, std::make_shared<Compositor>(cfg)); CHECK(ui2->prefs().radio_last == U('f') && ui2->prefs().radio_fav.size() == 2); }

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

    {   // Energy and Radio both available, Window mode: the pill's radio icon swaps the pane to Radio and stays in Window mode (the Settings row for this is gone)
        const std::string pf2 = "/tmp/radio-ui-test-prefs2.conf"; put(pf2, "start_mode=pip\n");
        Config c2 = cfg; c2.obd_enable = true; c2.prefs_path = pf2;
        auto u2 = std::make_shared<UiController>(c2, std::make_shared<Compositor>(c2)); auto f2 = std::make_shared<FakeRadio>(); f2->set({{"Alpha", U('a')}});
        u2->setRadio(f2); u2->start(); wait(400);
        CHECK(u2->mode() == Mode::Pip && u2->paneContent() == PaneContent::Energy);                          // automatic: Energy while OBD is on
        u2->onTouch(10, 10, 0); wait(80); u2->onTouch(10, 10, 1); wait(300);                               // wake the pill
        tap(*u2, ID_RADIO_OPEN);
        CHECK(u2->mode() == Mode::Pip && u2->paneContent() == PaneContent::Radio && u2->screen() != Screen::Radio);
        u2->stop();
    }

    std::printf(fails ? "%d FAILED\n" : "ALL PASSED\n", fails);
    return fails != 0;
}
