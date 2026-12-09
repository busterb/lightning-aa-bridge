// The Radio pane and page through UiController with a fake radio: what the pane shows, Play/Stop, Next/Prev (wrapping), the page's station buttons and paging,
// Nearby, that the last station is saved, and that nothing radio appears without a radio. Built by CMake as radio-ui-test.
#include <atomic>
#include <chrono>
#include <cstdio>
#include <fstream>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>
#include <poll.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>
#include <gst/gst.h>
#include "../src/Config.h"
#include "../src/compositor/Compositor.h"
#include "../src/ui/UiController.h"
#include "../src/ui/Image.h"
using namespace ui;
static int fails = 0;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL line %d: %s\n", __LINE__, #c); ++fails; } } while (0)
static void wait(int ms) { std::this_thread::sleep_for(std::chrono::milliseconds(ms)); }
static void put(const std::string& p, const std::string& s) { std::ofstream f(p, std::ios::binary); f << s; }
// aa-bridge-door, as the bridge sees it: connects to the bridge's door socket, pushes "near" lines, and reads the "<verb> <door>" lines the buttons send back.
struct FakeDoor {
    int fd = -1;
    ~FakeDoor() { drop(); }
    bool connect(const std::string& path) {
        for (int i = 0; i < 60 && fd < 0; ++i) {
            const int s = ::socket(AF_UNIX, SOCK_STREAM, 0); sockaddr_un a{}; a.sun_family = AF_UNIX; std::snprintf(a.sun_path, sizeof a.sun_path, "%s", path.c_str());
            if (::connect(s, (sockaddr*)&a, sizeof a) == 0) fd = s; else { ::close(s); wait(50); }
        }
        return fd >= 0;
    }
    void send(const std::string& l) { if (fd >= 0) (void)::send(fd, l.data(), l.size(), MSG_NOSIGNAL); }
    void near(const char* name, const char* label, const char* state, const char* dist, const char* au = "") { send(std::string("near\t") + name + "\t" + label + "\t" + state + "\t" + au + "\t" + dist + "\n"); }
    void none() { send("near\n"); }
    std::string recv(int ms) {                       // what arrives within ms (returns as soon as something has)
        pollfd p{fd, POLLIN, 0}; std::string out; char tmp[256];
        if (fd >= 0 && ::poll(&p, 1, ms) > 0) { const ssize_t n = ::read(fd, tmp, sizeof tmp); if (n > 0) out.assign(tmp, (size_t)n); }
        return out;
    }
    void drop() { if (fd >= 0) { ::close(fd); fd = -1; } }
};
static std::string slurp(const std::string& p) { std::ifstream f(p); return std::string((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>()); }
static void tap(UiController& ui, int id) { const Rect r = ui.buttonRect(id); if (r.w <= 0) { std::printf("  (no button %d)\n", id); return; } const int x = r.x + r.w / 2, y = r.y + r.h / 2; ui.onTouch(x, y, 0); wait(20); ui.onTouch(x, y, 1); wait(40); }

struct FakeRadio : RadioControl {
    std::mutex m; RadioState st; std::vector<std::string> plays; int stops = 0, pauses = 0, nearbys = 0;
    void play(const std::string& u) override { std::lock_guard<std::mutex> l(m); plays.push_back(u); st.url = u; st.paused = false; st.phase = RadioState::Playing; st.title = "Song at " + u.substr(8, 1); ++st.serial; }
    void stop() override { std::lock_guard<std::mutex> l(m); ++stops; st.phase = RadioState::Idle; st.paused = false; st.title.clear(); ++st.serial; }
    void pause() override { std::lock_guard<std::mutex> l(m); ++pauses; st.phase = RadioState::Idle; st.paused = true; st.title.clear(); ++st.serial; }
    void refreshNearby() override { std::lock_guard<std::mutex> l(m); ++nearbys; st.message = "Searching..."; st.searching = true; ++st.serial; }
    RadioState state() override { std::lock_guard<std::mutex> l(m); return st; }
    unsigned serial() override { std::lock_guard<std::mutex> l(m); return st.serial; }
    void set(const std::vector<RadioStation>& s) { std::lock_guard<std::mutex> l(m); st.stations = s; ++st.serial; }
    std::string lastPlay() { std::lock_guard<std::mutex> l(m); return plays.empty() ? "" : plays.back(); }
};
struct FakeMedia : MediaControl {
    std::mutex m; PhoneMedia pm; std::vector<int> keys;
    PhoneMedia now() override { std::lock_guard<std::mutex> l(m); return pm; }
    unsigned serial() override { std::lock_guard<std::mutex> l(m); return pm.serial; }
    void key(int k) override { std::lock_guard<std::mutex> l(m); keys.push_back(k); }
    void set(const std::string& song, const std::string& artist, int state) { std::lock_guard<std::mutex> l(m); pm.song = song; pm.artist = artist; pm.album = "Album"; pm.state = state; ++pm.serial; }
    int lastKey() { std::lock_guard<std::mutex> l(m); return keys.empty() ? 0 : keys.back(); }
};
static std::string U(char c) { return std::string("https://") + c + ".example/s"; }

int main(int argc, char** argv) {
    gst_init(&argc, &argv);
    if (const char* f = getenv("RADIO_UI_FONTS")) setFallbackFonts({f});                                                   // screenshots with a real CJK / emoji font
    const std::string pf = "/tmp/radio-ui-test-prefs.conf"; put(pf, "start_mode=pip\n");
    Config cfg; cfg.camera_enable = false; cfg.obd_enable = false; cfg.radio_enable = true; cfg.prefs_path = pf; cfg.door_socket_path = "";   // (the door tests below give theirs)

    {   // no radio object: no radio controls, no Settings row
        auto ui = std::make_shared<UiController>(cfg, std::make_shared<Compositor>(cfg));
        ui->start(); wait(300);
        Model m = ui->modelSnapshot(); CHECK(!m.radio_available && m.pane_radio && ui->buttonRect(ID_MEDIA_PLAY).w == 0 && ui->buttonRect(ID_MEDIA_SWITCH).w == 0);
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
        CHECK(ui->buttonRect(ID_MEDIA_PLAY).w > 0 && ui->buttonRect(ID_MEDIA_SWITCH).w > 0 && ui->buttonRect(ID_MEDIA_PREV).w > 0 && ui->buttonRect(ID_MEDIA_NEXT).w > 0 && ui->buttonRect(ID_RADIO_LIST).w == 0);   // the window has room for all four, no List button
        { const Rect r = m.layout.camera.rect; CHECK(r.w > 0 && r.w * 2 >= r.h * 7); }                       // the window with the radio is short: at least 3.5 : 1 (half the height of a 16:9 window)
    }
    // Play with nothing selected starts the first station, and remembers it
    tap(*ui, ID_MEDIA_PLAY); CHECK(fake->lastPlay() == U('a'));
    { Model m = ui->modelSnapshot(); CHECK(m.radio_phase == 2 && m.radio_name == "Alpha" && m.radio_title == "Song at a"); }
    CHECK(ui->prefs().radio_last == U('a'));
    // steering-wheel Next / Prev while the radio plays: next / previous station in list order, wrapping
    CHECK(ui->radioStep(1)); CHECK(fake->lastPlay() == U('b'));
    CHECK(ui->radioStep(1)); CHECK(fake->lastPlay() == U('c'));
    CHECK(ui->radioStep(1)); CHECK(fake->lastPlay() == U('a'));
    CHECK(ui->radioStep(-1)); CHECK(fake->lastPlay() == U('c'));
    // Pause: while playing the same button pauses it (the radio stays the source, the phone stays paused); the Switch button hands back to the phone
    { const int stops0 = fake->stops, pauses0 = fake->pauses; tap(*ui, ID_MEDIA_PLAY); CHECK(fake->pauses == pauses0 + 1 && fake->stops == stops0);      // pause, not stop: the radio stays the source
      Model m = ui->modelSnapshot(); CHECK(m.radio_phase == 0 && m.radio_paused && !m.phone_media && m.radio_name == "Charlie"); }
    // Play again resumes the selected station, not the first one
    tap(*ui, ID_MEDIA_PLAY); CHECK(fake->lastPlay() == U('c'));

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
    { const Rect pr = ui->modelSnapshot().layout.camera.rect; const int x = pr.x + pr.w / 8, y = pr.y + pr.h / 4; ui->onTouch(x, y, 0); wait(120); ui->onTouch(x, y, 1); wait(200); CHECK(ui->screen() == Screen::Radio); }   // a tap on the station logo opens the page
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
        {   // default (door_prompt off): no card, but the chime still plays, rising for opening and falling for closing
            auto ud = std::make_shared<UiController>(cfg, std::make_shared<Compositor>(cfg)); ud->start(); wait(200);
            std::vector<bool> heard; ud->setDoorSound([&](bool opening) { heard.push_back(opening); });
            ud->command("door gate 0 opening"); ud->command("door gate 1 closing"); ud->command("door gate x"); wait(200);          // 0 s: the normal case now (chime, no countdown)
            CHECK(heard.size() == 2 && heard[0] && !heard[1] && !ud->modelSnapshot().door_on && ud->buttonRect(ID_DOOR_CANCEL).w == 0);
            ud->stop();
        }
        Config c3 = cfg; c3.door_socket_path = "/tmp/radio-ui-test-door3.sock"; c3.door_prompt = true;
        auto u3 = std::make_shared<UiController>(c3, std::make_shared<Compositor>(c3)); u3->start(); FakeDoor d3; CHECK(d3.connect(c3.door_socket_path)); wait(100);
        CHECK(!u3->modelSnapshot().door_on && u3->buttonRect(ID_DOOR_CANCEL).w == 0);
        u3->command("door gate 0"); u3->command("door gate x"); CHECK(!u3->modelSnapshot().door_on);                  // bad commands: no prompt
        u3->command("door gate 3"); wait(300);
        { Model m = u3->modelSnapshot(); CHECK(m.door_on && m.door_text.rfind("Opening gate in ", 0) == 0 && m.door_text.find(" s") != std::string::npos); }
        CHECK(u3->buttonRect(ID_DOOR_CANCEL).w > 0);
        tap(*u3, ID_DOOR_CANCEL);
        CHECK(!u3->modelSnapshot().door_on && d3.recv(1000) == "cancel gate\n");
        u3->command("door home_garage 5 closing"); wait(200); { Model m = u3->modelSnapshot(); CHECK(m.door_on && m.door_text.rfind("Closing home garage in ", 0) == 0); }   // underscores read as spaces   // the verb
        u3->command("door clear"); u3->command("door home_garage 5 opening Home Garage"); wait(200); { Model m = u3->modelSnapshot(); CHECK(m.door_on && m.door_text.rfind("Opening Home Garage in ", 0) == 0); }   // the label, as written
        u3->command("door clear");
        u3->command("door gate 1"); wait(1500); CHECK(!u3->modelSnapshot().door_on && u3->buttonRect(ID_DOOR_CANCEL).w == 0);   // runs out: gone, nothing sent
        u3->command("door gate 5"); u3->command("door clear"); CHECK(!u3->modelSnapshot().door_on);
        u3->stop();
    }

    {   // the combined Split pane (Energy + Radio): the nearest door as aa-bridge-door pushes it over the door socket, and the buttons that ask it to open / close / skip
        const std::string pf4 = "/tmp/radio-ui-test-prefs4.conf";
        put(pf4, "start_mode=split\npane_content=3\n");
        Config c4 = cfg; c4.obd_enable = true; c4.prefs_path = pf4; c4.door_socket_path = "/tmp/radio-ui-test-door4.sock";
        auto u4 = std::make_shared<UiController>(c4, std::make_shared<Compositor>(c4)); auto f4 = std::make_shared<FakeRadio>(); f4->set({{"Alpha", U('a')}});
        u4->setRadio(f4); u4->start(); FakeDoor d4; CHECK(d4.connect(c4.door_socket_path));
        d4.near("home_garage", "Home Garage", "closed", "25.0"); wait(600);
        CHECK(u4->mode() == Mode::Split && u4->paneContent() == PaneContent::Both);
        { Model m = u4->modelSnapshot(); CHECK(m.door_have && m.door_name == "home_garage" && m.door_label == "Home Garage" && m.door_state == "closed" && m.door_ft >= 81 && m.door_ft <= 83); }
        u4->onTouch(10, 10, 0); wait(80); u4->onTouch(10, 10, 1); wait(200);                       // wake the window buttons
        CHECK(u4->buttonRect(ID_DOOR_TOGGLE).w > 0);
        tap(*u4, ID_DOOR_TOGGLE);
        CHECK(d4.recv(500) == "open home_garage\n");                                               // the request the service acts on, at once
        CHECK(u4->modelSnapshot().door_state == "working");                                         // until the service reports the new state
        d4.near("home_garage", "Home Garage", "open", "24.0"); wait(300);
        { Model m = u4->modelSnapshot(); CHECK(m.door_state == "open"); }
        u4->command("truck 3 100"); d4.near("home_garage", "Home Garage", "closed", "30.0", "open"); wait(300);   // in Drive, an automatic open pending: Skip takes the button
        CHECK(u4->modelSnapshot().door_auto == "open" && u4->buttonRect(ID_DOOR_SKIP).w > 0 && u4->buttonRect(ID_DOOR_TOGGLE).w == 0);
        tap(*u4, ID_DOOR_SKIP); CHECK(d4.recv(500) == "skip home_garage\n" && u4->modelSnapshot().door_auto == "skipped");   // at once, before the service has answered
        d4.near("home_garage", "Home Garage", "closed", "28.0", "open"); wait(300); CHECK(u4->modelSnapshot().door_auto == "skipped");   // (a push that crossed the press does not undo it within a moment)
        wait(1500); d4.near("home_garage", "Home Garage", "closed", "28.0", "skipped"); wait(300); CHECK(u4->modelSnapshot().door_auto == "skipped");
        tap(*u4, ID_DOOR_SKIP); CHECK(d4.recv(500) == "unskip home_garage\n");                       // tap again: re-enabled
        wait(1700); d4.near("home_garage", "Home Garage", "open", "24.0"); wait(300); CHECK(u4->modelSnapshot().door_auto.empty() && u4->buttonRect(ID_DOOR_SKIP).w == 0 && u4->buttonRect(ID_DOOR_TOGGLE).w == 0);   // in Drive, nothing pending: no button
        u4->command("truck 3 101"); wait(300); CHECK(u4->modelSnapshot().in_park && u4->buttonRect(ID_DOOR_TOGGLE).w > 0);                    // in Park: Open / Close
        tap(*u4, ID_DOOR_TOGGLE); CHECK(d4.recv(500) == "close home_garage\n");
        d4.none(); wait(300); CHECK(!u4->modelSnapshot().door_have && u4->buttonRect(ID_DOOR_TOGGLE).w == 0);      // no door near any more
        d4.near("home_garage", "Home Garage", "open", "24.0"); wait(300); CHECK(u4->modelSnapshot().door_have);
        d4.drop(); wait(300);                                                                       // the service went away (stopped or crashed): nothing shown, at once
        CHECK(!u4->modelSnapshot().door_have && u4->buttonRect(ID_DOOR_TOGGLE).w == 0);
        FakeDoor d4b; CHECK(d4b.connect(c4.door_socket_path)); d4b.near("home_garage", "Home Garage", "open", "24.0"); wait(300);   // and a restarted one is picked up
        CHECK(u4->modelSnapshot().door_have);
        d4b.send("near\tx\n" "garbage\n"); wait(200); CHECK(!u4->modelSnapshot().door_have);       // a malformed line shows nothing and does not break the link
        d4b.near("home_garage", "Home Garage", "open", "24.0"); wait(300); CHECK(u4->modelSnapshot().door_have);
        u4->stop();
        CHECK(::access(c4.door_socket_path.c_str(), F_OK) != 0);                                     // the socket file is removed on a clean stop
    }

    {   // the truck's position goes to the door service every 0.5 s while it is fresh (its geofence needs nothing else), and not before there is one
        Config c6 = cfg; c6.door_socket_path = "/tmp/radio-ui-test-door6.sock";
        auto ug = std::make_shared<UiController>(c6, std::make_shared<Compositor>(c6)); ug->start();
        FakeDoor dg; CHECK(dg.connect(c6.door_socket_path));
        CHECK(dg.recv(1200).empty());                                                                 // no position known yet: nothing sent
        vehicle::Snapshot vs; const int64_t t = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
        vs.lat.set(30.1234567, t); vs.lon.set(-97.7654321, t); ug->setVehicleSnapshot(vs);
        CHECK(dg.recv(1500) == "fix\t30.1234567\t-97.7654321\n");
        CHECK(dg.recv(300).empty());                                                                 // not again before 0.5 s
        ug->stop();
    }

    {   // in Park the filesystem is synced at once (then every 30 s); never for an unknown gear, and again after the truck has been driven
        std::atomic<int> syncs{0};
        auto us = std::make_shared<UiController>(cfg, std::make_shared<Compositor>(cfg)); us->setSyncFn([&] { ++syncs; }); us->start(); wait(300);
        CHECK(syncs == 0 && us->modelSnapshot().in_park);                                          // no gear reported yet: parked if not moving, but nothing is synced
        us->command("truck 3 101"); wait(1200); CHECK(syncs == 1);                                 // Park: at once
        wait(1500); CHECK(syncs == 1);                                                             // not again before 30 s
        us->command("truck 3 100"); wait(300); CHECK(!us->modelSnapshot().in_park);                // Drive: nothing, and the timer resets
        us->command("truck 3 101"); wait(1200); CHECK(syncs == 2);                                 // Park again: at once again
        us->stop();
    }

    {   // Split with Energy + Radio and a camera: the door card replaces the camera picture while a door is near; when the door goes the compositor must get the camera again (truck: it stayed black until a tap)
        const std::string pf7 = "/tmp/radio-ui-test-prefs7.conf"; put(pf7, "start_mode=split\npane_content=3\n");
        Config c7 = cfg; c7.camera_enable = true; c7.obd_enable = true; c7.prefs_path = pf7; c7.door_socket_path = "/tmp/radio-ui-test-door7.sock";
        auto u7 = std::make_shared<UiController>(c7, std::make_shared<Compositor>(c7)); u7->setRadio(std::make_shared<FakeRadio>()); u7->start(); FakeDoor d7; CHECK(d7.connect(c7.door_socket_path));
        u7->setPhonePresent(true); d7.near("home_garage", "Home Garage", "closed", "25.0"); wait(600); u7->setCameraPresent(true); wait(200);
        CHECK(u7->mode() == Mode::Split && u7->modelSnapshot().door_have && !u7->liveLayoutApplied().camera.live);               // the card covers the camera: none for the compositor
        d7.none(); wait(400);
        CHECK(!u7->modelSnapshot().door_have && u7->liveLayoutApplied().camera.live && !u7->liveLayoutApplied().camera.rect.empty());   // the door is gone: the camera shows at once
        u7->stop();
    }
    {   // the Energy + Radio window with the door strip (config door_widget): the same push and button; without the setting no strip and no button
        const std::string pf5 = "/tmp/radio-ui-test-prefs5.conf";
        put(pf5, "start_mode=pip\npane_content=3\n");
        for (int on = 1; on >= 0; --on) {
            Config c5 = cfg; c5.obd_enable = true; c5.prefs_path = pf5; c5.door_socket_path = "/tmp/radio-ui-test-door5.sock"; c5.door_widget = on;
            auto u5 = std::make_shared<UiController>(c5, std::make_shared<Compositor>(c5)); auto f5 = std::make_shared<FakeRadio>(); f5->set({{"Alpha", U('a')}});
            u5->setRadio(f5); u5->start(); FakeDoor d5; CHECK(d5.connect(c5.door_socket_path)); d5.near("cabin_garage", "", "open", "60"); wait(700);
            CHECK(u5->mode() == Mode::Pip && u5->paneContent() == PaneContent::Both);
            Model m = u5->modelSnapshot(); CHECK(m.door_strip == (on == 1) && m.door_have == (on == 1));
            u5->onTouch(10, 10, 0); wait(80); u5->onTouch(10, 10, 1); wait(200);
            CHECK((u5->buttonRect(ID_DOOR_TOGGLE).w > 0) == (on == 1));
            if (on) { tap(*u5, ID_DOOR_TOGGLE); CHECK(d5.recv(500) == "close cabin_garage\n"); }
            u5->stop();
        }
    }

    {   // the phone is the source: radio idle + the phone playing -> its track, artist and transport replace the station; Radio goes back to the last station
        auto fm = std::make_shared<FakeMedia>(); fake->stop(); wait(100);
        auto u6 = std::make_shared<UiController>(cfg, std::make_shared<Compositor>(cfg)); u6->setRadio(fake); u6->setMedia(fm); u6->start(); wait(400);
        u6->command("mode split"); wait(400);                                                                                                           // Split: the pane has all four buttons
        Model m = u6->modelSnapshot(); CHECK(!m.phone_media && u6->buttonRect(ID_MEDIA_PLAY).w > 0);      // the phone has said nothing: the station view
        fm->set("Phone Song", "The Artist", PhoneMedia::Playing); wait(1300);
        m = u6->modelSnapshot(); CHECK(m.phone_media && m.pm_song == "Phone Song" && m.pm_artist == "The Artist" && m.pm_state == 2);
        CHECK(u6->buttonRect(ID_MEDIA_PREV).w > 0 && u6->buttonRect(ID_MEDIA_PLAY).w > 0 && u6->buttonRect(ID_MEDIA_NEXT).w > 0 && u6->buttonRect(ID_MEDIA_SWITCH).w > 0);
        tap(*u6, ID_MEDIA_PLAY); CHECK(fm->lastKey() == 127);                                                                                         // playing: the button pauses
        tap(*u6, ID_MEDIA_NEXT); CHECK(fm->lastKey() == 87); tap(*u6, ID_MEDIA_PREV); CHECK(fm->lastKey() == 88);
        if (const char* shots = getenv("RADIO_UI_SHOTS")) {                                                                                          // screenshots: the pane and the Drive tab, with a made-up cover
            auto cover = std::make_shared<Bitmap>(); cover->w = cover->h = 200; cover->rgba.resize(200 * 200 * 4);
            for (int y = 0; y < 200; ++y) for (int x = 0; x < 200; ++x) { uint8_t* p = &cover->rgba[(y * 200 + x) * 4]; p[0] = (uint8_t)x; p[1] = (uint8_t)y; p[2] = 160; p[3] = 255; }
            auto dump = [&](const std::string& f, const Canvas& c, int W, int H) { std::ofstream o(f, std::ios::binary); o << "P6\n" << W << " " << H << "\n255\n"; const uint8_t* d = c.data(); for (int i = 0; i < W * H; ++i) { o.put((char)d[i * 4]); o.put((char)d[i * 4 + 1]); o.put((char)d[i * 4 + 2]); } };
            Model sm = u6->modelSnapshot(); sm.pm_art = cover; sm.pm_song = "Tsunami \xE6\x97\xA5\xE6\x9C\xAC\xE8\xAA\x9E \xED\x95\x9C\xEA\xB5\xAD\xEC\x96\xB4 \xF0\x9F\x8E\xB5 Long Track"; sm.build = "aa-bridge test";
            { Menu mn(1280, 720); Canvas c(1280, 720); mn.render(c, sm, 5000); dump(std::string(shots) + "/media-pane.ppm", c, 1280, 720); }
            { Model rm = sm; rm.phone_media = false; rm.radio_phase = 2; rm.radio_name = "KUT 90.5"; rm.radio_title = "Morning Edition"; rm.media_available = true;
              rm.viz_pane = true; for (int i = 0; i < 16; ++i) { rm.viz[i] = i < 12 ? 0.15f + 0.8f * std::abs(std::sin(i * 0.7f)) : 0.0f; rm.viz_peak[i] = std::min(1.0f, rm.viz[i] + 0.2f); }
              { Menu mn(1280, 720); Canvas c(1280, 720); mn.render(c, rm, 5000); dump(std::string(shots) + "/radio-pane.ppm", c, 1280, 720); }
              { Model w = rm; w.mode = Mode::Pip; w.layout.camera.rect = {600, 30, 660, 190}; Menu mn(1280, 720); Canvas c(1280, 720); mn.render(c, w, 5000); dump(std::string(shots) + "/radio-win.ppm", c, 1280, 720); }
              Model e = rm; e.mode = Mode::Energy; e.energy_shown = true; e.camera_enabled = false; e.energy_tabs = {"Drive", "Charging", "Trips"}; e.energy_tab = 0; e.energy_big_a_label = "Power"; e.energy_big_a = "12.3 kW"; e.energy_big_b_label = "Wh/mi (30 s)"; e.energy_big_b = "412";
              Menu mn(1280, 720); Canvas c(1280, 720); mn.render(c, e, 5000); dump(std::string(shots) + "/radio-drive.ppm", c, 1280, 720); }
            for (int W : {1280, 700}) { const int H = W == 700 ? 720 : 720; Model e = sm; e.mode = Mode::Energy; e.energy_shown = true; e.camera_enabled = false; e.energy_tabs = {"Drive", "Charging", "Trips"}; e.energy_tab = 0;
                e.energy_big_a_label = "Power"; e.energy_big_a = "12.3 kW"; e.energy_big_b_label = "Wh/mi (30 s)"; e.energy_big_b = "412";
                for (const char* l : {"Battery", "Energy remaining", "Pack temperature", "12 V battery", "Odometer"}) { Model::EnergyRow r; r.label = l; r.value = "54"; r.unit = "%"; e.energy_rows.push_back(r); }
                Menu mn(W, H); Canvas c(W, H); mn.render(c, e, 5000); dump(std::string(shots) + "/media-drive-" + std::to_string(W) + ".ppm", c, W, H); }
        }
        fm->set("Phone Song", "The Artist", PhoneMedia::Paused); wait(1300); tap(*u6, ID_MEDIA_PLAY); CHECK(fm->lastKey() == 126);                     // paused: the button plays
        fm->set("Phone Song", "The Artist", PhoneMedia::Playing); wait(1300);
        const std::string last = fake->state().url; CHECK(!last.empty());
        { const Rect hr = handleRect(1280, 720), r = u6->buttonRect(ID_MEDIA_SWITCH); CHECK(r.x + r.w <= hr.x || r.y >= hr.y + hr.h || r.y + r.h <= hr.y); }   // the edge strip never covers a transport button
        tap(*u6, ID_MEDIA_SWITCH);
        CHECK(fake->lastPlay() == last && u6->modelSnapshot().radio_phase == 2 && !u6->modelSnapshot().phone_media);       // back to the last station; the station view returns
        { const size_t pn = fake->plays.size(); tap(*u6, ID_MEDIA_NEXT); CHECK(fake->plays.size() == pn + 1 && fake->lastPlay() != last); }                  // the radio's transport: next station
        tap(*u6, ID_MEDIA_SWITCH); wait(300); CHECK(fake->state().phase == RadioState::Idle && fm->lastKey() == 126);                                    // Switch: to the phone (the station stops, the phone plays)
        fake->stop(); wait(1300); CHECK(u6->modelSnapshot().phone_media);                                                                              // the radio stops: the phone's player shows again
        fm->set("", "", PhoneMedia::Stopped); wait(1300); CHECK(!u6->modelSnapshot().phone_media);                                                     // a stopped phone: back to the station
        u6->stop();
    }

    std::printf(fails ? "%d FAILED\n" : "ALL PASSED\n", fails);
    return fails != 0;
}
