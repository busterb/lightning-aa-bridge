// Settings > Wi-Fi: the nmcli parsing, the page, the password keyboard and what happens to the password. Built by CMake as wifi-test.
// A fake WifiConnector stands in for NetworkManager; UiController needs GStreamer only because it takes a Compositor (never started).
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>
#include <gst/gst.h>
#include "../src/Config.h"
#include "../src/compositor/Compositor.h"
#include "../src/headunit/NmWifi.h"
#include "../src/ui/UiController.h"
using namespace ui;
static int fails = 0;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL line %d: %s\n", __LINE__, #c); ++fails; } } while (0)
static void wait(int ms) { std::this_thread::sleep_for(std::chrono::milliseconds(ms)); }
static void put(const std::string& p, const std::string& s) { std::ofstream f(p, std::ios::binary); f << s; }

struct FakeWifi : WifiConnector {
    std::mutex m; WifiState st; int scans = 0; std::vector<std::pair<std::string, std::string>> connects; std::vector<std::string> forgot;
    void scan() override { std::lock_guard<std::mutex> l(m); ++scans; st.phase = WifiState::Scanning; st.message = "Searching"; ++st.serial; }
    void connect(const std::string& s, const std::string& pw) override { std::lock_guard<std::mutex> l(m); connects.push_back({s, pw}); st.phase = WifiState::Connecting; ++st.serial; }
    void forget(const std::string& s) override { std::lock_guard<std::mutex> l(m); forgot.push_back(s); ++st.serial; }
    WifiState state() override { std::lock_guard<std::mutex> l(m); return st; }
    void nets(std::vector<WifiNet> n, const std::string& cur) { std::lock_guard<std::mutex> l(m); st.nets = std::move(n); st.current = cur; st.phase = WifiState::Idle; ++st.serial; }
};

static void tap(UiController& ui, int id) {
    const Rect r = ui.buttonRect(id);
    if (r.w <= 0) { std::printf("  (no button %d)\n", id); ++fails; return; }
    const int x = r.x + r.w / 2, y = r.y + r.h / 2;
    ui.onTouch(x, y, 0); wait(120); ui.onTouch(x, y, 1); wait(350);
}
static void dump(const std::string& path, Canvas& c) { FILE* f = fopen(path.c_str(), "wb"); if (!f) return; fprintf(f, "P6\n%d %d\n255\n", c.w(), c.h()); for (int i = 0; i < c.w() * c.h(); ++i) fwrite(c.data() + i * 4, 1, 3, f); fclose(f); }
static void type(UiController& ui, const std::string& s) { for (char ch : s) tap(ui, ID_KEY0 + (unsigned char)ch); }

int main(int argc, char** argv) {
    gst_init(&argc, &argv);
    // ---- nmcli parsing (terse mode escapes ':' and '\')
    CHECK((NmWifi::splitTerse("*:Cafe\\: 5G:67:WPA2") == std::vector<std::string>{"*", "Cafe: 5G", "67", "WPA2"}));
    CHECK((NmWifi::splitTerse("a\\\\b:c") == std::vector<std::string>{"a\\b", "c"}));
    {   auto v = NmWifi::parseList(" :Cafe:40:WPA2\n*:uno:67:WPA2 WPA3\n :uno:80:WPA2 WPA3\n :open-one:55:\n :hidden-in-name:30:--\n ::90:WPA2\nnonsense\n :Strong:101:WPA2\n");
        CHECK(v.size() == 5);                                                  // the nameless (hidden) network and the junk line are dropped
        CHECK(v[1].ssid == "uno" && v[1].signal == 80 && v[1].active && v[1].secured);   // two access points, one row: strongest signal, active if any is
        CHECK(v[2].ssid == "open-one" && !v[2].secured && v[3].ssid == "hidden-in-name" && !v[3].secured);
        CHECK(v[4].signal == 100);                                             // clamped
        v[0].saved = false; v[4].saved = true;
        NmWifi::sortNets(v);
        CHECK(v[0].ssid == "uno" && v[1].ssid == "Strong" && v[2].ssid == "open-one" && v[3].ssid == "Cafe" && v[4].ssid == "hidden-in-name"); }   // active, saved, then the strongest

    if (const char* shots = getenv("WIFI_TEST_SHOTS")) {   // look at the pages: WIFI_TEST_SHOTS=<dir>
        for (int W : {1280, 1920}) {
            const int H = W * 9 / 16; Canvas c(W, H);
            Model m; m.wifi_available = true; m.wifi_current = "uno"; m.build = "test"; m.wifi_msg = "Tap Connect next to a network";
            m.wifi_nets = {{"uno", 67, true, true, true}, {"Truck Hotspot", 55, true, false, false}, {"Saved Cafe", 40, true, true, false}, {"Open Cafe", 30, false, false, false}, {"A rather long network name 5G", 22, true, false, false}};
            { Menu mn(W, H); mn.setScreen(Screen::Wifi); mn.render(c, m, 1000); dump(std::string(shots) + "/wifi-list-" + std::to_string(W) + ".ppm", c); }
            for (int layer = 0; layer < 3; ++layer) {
                Menu mn(W, H); mn.setScreen(Screen::WifiKey); m.wifi_target = "Truck Hotspot"; m.wifi_layer = layer; m.wifi_pw_text = layer == 0 ? "" : "*********"; m.wifi_pw_ok = layer != 0;
                mn.render(c, m, 1000); dump(std::string(shots) + "/wifi-key" + std::to_string(layer) + "-" + std::to_string(W) + ".ppm", c);
            }
        }
    }
    const std::string cf = "/tmp/wifi-test.conf", pf = "/tmp/wifi-test-prefs.conf";
    put(cf, "camera_enable=0\nobd_enable=0\n"); put(pf, "start_mode=aa\n");
    Config c = Config::load(cf); c.prefs_path = pf;
    {   // ---- no connector: no row
        UiController ui(c, std::make_shared<Compositor>(c)); ui.start();
        ui.command("menu settings"); wait(300); tap(ui, ID_CONNECTIONS); wait(150);
        CHECK(ui.buttonRect(ID_WIFI_OPEN).w == 0);
        ui.stop();
    }
    auto ui = std::make_shared<UiController>(c, std::make_shared<Compositor>(c));
    auto fake = std::make_shared<FakeWifi>();
    ui->setWifi(fake); ui->start();
    ui->command("menu settings"); wait(300); tap(*ui, ID_CONNECTIONS); wait(150);
    CHECK(ui->buttonRect(ID_WIFI_OPEN).w > 0);                                  // the row is there even without the OBD adapter or a camera
    tap(*ui, ID_WIFI_OPEN);
    CHECK(ui->screen() == Screen::Wifi && fake->scans == 1);
    fake->nets({{"uno", 67, true, true, true}, {"Truck Hotspot", 55, true, false, false}, {"Saved Cafe", 40, true, true, false}, {"Open Cafe", 30, false, false, false}}, "uno");
    wait(300);
    CHECK(ui->buttonRect(ID_WIFI_NET0).w > 0 && ui->buttonRect(ID_WIFI_NET0 + 3).w > 0 && ui->buttonRect(ID_WIFI_NET0 + 4).w == 0);
    CHECK(ui->buttonRect(ID_WIFI_FORGET0).w == 0);                              // no Forget for the connection in use (it could cut the Pi off)
    CHECK(ui->buttonRect(ID_WIFI_FORGET0 + 2).w > 0 && ui->buttonRect(ID_WIFI_FORGET0 + 1).w == 0);   // Forget only where there is a saved profile
    tap(*ui, ID_WIFI_NET0);
    CHECK(fake->connects.empty() && ui->screen() == Screen::Wifi);              // the active row does nothing
    tap(*ui, ID_WIFI_NET0 + 2);
    CHECK(fake->connects.size() == 1 && fake->connects[0].first == "Saved Cafe" && fake->connects[0].second.empty() && ui->screen() == Screen::Wifi);   // saved: no password asked
    fake->nets({{"uno", 67, true, true, true}, {"Truck Hotspot", 55, true, false, false}, {"Saved Cafe", 40, true, true, false}, {"Open Cafe", 30, false, false, false}}, "uno"); wait(300);
    tap(*ui, ID_WIFI_NET0 + 3);
    CHECK(fake->connects.size() == 2 && fake->connects[1].first == "Open Cafe" && fake->connects[1].second.empty());   // open: no password asked
    fake->nets({{"uno", 67, true, true, true}, {"Truck Hotspot", 55, true, false, false}, {"Saved Cafe", 40, true, true, false}, {"Open Cafe", 30, false, false, false}}, "uno"); wait(300);
    tap(*ui, ID_WIFI_FORGET0 + 2);
    CHECK(fake->forgot.size() == 1 && fake->forgot[0] == "Saved Cafe");

    // ---- the keyboard
    tap(*ui, ID_WIFI_NET0 + 1);
    CHECK(ui->screen() == Screen::WifiKey && fake->connects.size() == 2);       // secured and new: ask first
    CHECK(ui->modelSnapshot().wifi_target == "Truck Hotspot" && !ui->modelSnapshot().wifi_pw_ok);
    tap(*ui, ID_KEY_GO);
    CHECK(fake->connects.size() == 2 && ui->screen() == Screen::WifiKey);       // Connect is off until there are 8 characters
    type(*ui, "abc"); tap(*ui, ID_KEY_BKSP); type(*ui, "d"); tap(*ui, ID_KEY_SHIFT); type(*ui, "E");
    CHECK(ui->modelSnapshot().wifi_pw_text == "****");                          // masked by default
    tap(*ui, ID_KEY_SHOW);
    CHECK(ui->modelSnapshot().wifi_pw_text == "abdE");
    tap(*ui, ID_KEY_SHIFT); type(*ui, "Q"); type(*ui, "q");
    CHECK(ui->modelSnapshot().wifi_pw_text == "abdEQq");                        // Shift is one-shot: back to lower case after one letter
    tap(*ui, ID_KEY_SYM); type(*ui, "!\\"); tap(*ui, ID_KEY_SYM); tap(*ui, ID_KEY0 + ' ');
    CHECK(ui->modelSnapshot().wifi_pw_text == "abdEQq!\\ ");
    tap(*ui, ID_KEY_BKSP); tap(*ui, ID_KEY_BKSP); type(*ui, "9");
    CHECK(ui->modelSnapshot().wifi_pw_text == "abdEQq!9" && ui->modelSnapshot().wifi_pw_ok);
    tap(*ui, ID_KEY_GO);
    CHECK(fake->connects.size() == 3 && fake->connects[2].first == "Truck Hotspot" && fake->connects[2].second == "abdEQq!9");
    CHECK(ui->screen() == Screen::Wifi && ui->modelSnapshot().wifi_pw_text.empty());   // back on the list, the password is gone from here

    // ---- Back from the keyboard throws the typed text away; so does leaving the page another way
    fake->nets({{"Truck Hotspot", 55, true, false, false}}, ""); wait(300);
    tap(*ui, ID_WIFI_NET0); type(*ui, "secret12");
    tap(*ui, ID_BACK);
    CHECK(ui->screen() == Screen::Wifi); tap(*ui, ID_WIFI_NET0);
    CHECK(ui->screen() == Screen::WifiKey && ui->modelSnapshot().wifi_pw_text.empty() && fake->connects.size() == 3);
    type(*ui, "secret12"); ui->command("menu close"); wait(300);
    CHECK(ui->screen() == Screen::Hidden); ui->command("menu settings"); wait(300); tap(*ui, ID_CONNECTIONS); wait(150);
    tap(*ui, ID_WIFI_OPEN); fake->nets({{"Truck Hotspot", 55, true, false, false}}, ""); wait(300); tap(*ui, ID_WIFI_NET0);
    CHECK(ui->screen() == Screen::WifiKey && ui->modelSnapshot().wifi_pw_text.empty());
    type(*ui, std::string(70, 'x'));
    { const auto t = ui->modelSnapshot().wifi_pw_text; CHECK(t.size() == 63); }   // a WPA passphrase is at most 63 characters
    ui->stop();
    std::printf(fails ? "WIFI TEST FAILED (%d)\n" : "WIFI TEST PASSED (ALL PASSED)\n", fails);
    return fails ? 1 : 0;
}
