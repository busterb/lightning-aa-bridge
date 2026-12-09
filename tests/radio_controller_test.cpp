// RadioController: player + AvRelay gate + station lists + the Nearby helper process, against a fake vehicle session, a GStreamer test source and fake helper scripts.
// What is checked: the vehicle is told focus-then-start, gets 20 ms audio, and is released on stop; the vehicle taking focus away stops the radio; a missing vehicle session is
// reported; the station list merges the user's file and the Nearby file; the lookup runs as a child (exit codes -> messages, the list reloads, a hung helper being killed is not
// tested here); and a lookup with nothing configured never starts a process. No network. Built by CMake as radio-controller-test; prints ALL PASSED.
#include <sys/stat.h>
#include <unistd.h>
#include <chrono>
#include <cstdio>
#include <fstream>
#include <string>
#include <thread>
#include <vector>
#include <gst/gst.h>
#include "../src/radio/RadioController.h"
using namespace radio;
static int fails = 0;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL line %d: %s\n", __LINE__, #c); ++fails; } } while (0)
static void wait(int ms) { std::this_thread::sleep_for(std::chrono::milliseconds(ms)); }
static void put(const std::string& p, const std::string& s, int mode = 0644) { std::ofstream f(p, std::ios::binary); f << s; f.close(); ::chmod(p.c_str(), mode); }
static bool until(int ms, const std::function<bool()>& f) { for (int t = 0; t < ms; t += 25) { if (f()) return true; wait(25); } return f(); }

struct Truck {
    std::mutex m; std::vector<std::string> ev; int data = 0;
    void attach(AvRelay& r) {
        r.setTruck([this](int s, int) { std::lock_guard<std::mutex> l(m); ev.push_back("start " + std::to_string(s)); },
                   [this](int s) { std::lock_guard<std::mutex> l(m); ev.push_back("stop " + std::to_string(s)); },
                   [this](int, uint64_t, const uint8_t*, size_t n) { std::lock_guard<std::mutex> l(m); if (n == RadioPlayer::kChunkBytes) ++data; },
                   [](bool) {},
                   [this](uint16_t id, const std::string& b) { std::lock_guard<std::mutex> l(m); ev.push_back("ctl " + std::to_string(id) + " " + AvRelay::focusName(b)); });
    }
    std::string joined() { std::lock_guard<std::mutex> l(m); std::string s; for (auto& e : ev) s += (s.empty() ? "" : "|") + e; return s; }
    int chunks() { std::lock_guard<std::mutex> l(m); return data; }
};

int main(int argc, char** argv) {
    gst_init(&argc, &argv);
    const std::string d = "/tmp/radio-controller-test"; ::mkdir(d.c_str(), 0755);
    Config cfg; cfg.radio_enable = true; cfg.radio_stations = d + "/stations.conf"; cfg.radio_nearby = d + "/stations.nearby"; cfg.radio_helper = d + "/helper.sh";
    std::remove(cfg.radio_nearby.c_str());
    put(cfg.radio_stations, "# mine\nAlpha | https://a.example/s\nBravo | https://b.example/s\n");

    {   // station list: the user's file first, then the Nearby file, each URL once
        put(cfg.radio_nearby, "Bravo again | https://b.example/s\nZed | https://z.example/s\n");
        auto av = std::make_shared<AvRelay>(); RadioController rc(cfg, av);
        auto s = rc.state(); CHECK(s.stations.size() == 3 && s.stations[0].name == "Alpha" && s.stations[1].name == "Bravo" && s.stations[2].name == "Zed");
        std::remove(cfg.radio_nearby.c_str());
        const unsigned sn = rc.serial(); rc.reloadStations(); CHECK(rc.serial() != sn && rc.state().stations.size() == 2);
    }
    {   // play: focus request, then the stream start, then audio; stop: stream stop, then the focus given back
        auto av = std::make_shared<AvRelay>(); Truck t; t.attach(*av); RadioController rc(cfg, av);
        rc.player().test_head = "audiotestsrc is-live=true wave=sine freq=440"; rc.player().retry_min_ms = 100; rc.player().retry_max_ms = 200;
        const unsigned sn = rc.serial();
        rc.play("https://a.example/s");
        CHECK(rc.state().phase == ui::RadioState::Connecting && rc.state().url == "https://a.example/s" && rc.serial() != sn);
        CHECK(until(3000, [&] { return rc.state().phase == ui::RadioState::Playing && t.chunks() > 10; }));
        CHECK(t.joined() == "ctl 18 GAIN|start 0" && av->radioActive());
        rc.stop();
        CHECK(rc.state().phase == ui::RadioState::Idle && !av->radioActive());
        CHECK(until(2000, [&] { return t.joined() == "ctl 18 GAIN|start 0|stop 0|ctl 18 RELEASE"; }));   // the RELEASE is held for focus_hold_ms first
        const int c1 = t.chunks(); wait(200); CHECK(t.chunks() == c1);
        const std::string before = t.joined();
        rc.play("file:///etc/passwd"); wait(200); CHECK(rc.state().phase == ui::RadioState::Idle && t.joined() == before);                // refused: nothing happens
    }
    {   // the radio and the phone's player take turns: PAUSE (127) when a station starts over a phone that is playing, PLAY (126) when the radio stops - and nothing if it was not playing
        auto av = std::make_shared<AvRelay>(); Truck t; t.attach(*av); RadioController rc(cfg, av);
        rc.player().test_head = "audiotestsrc is-live=true wave=sine freq=440";
        std::vector<int> keys; rc.setPhoneKeys([&](int k) { keys.push_back(k); });
        av->phoneAudioStart(AvRelay::MEDIA, 7);                                                   // the phone is playing music
        rc.play("https://a.example/s"); CHECK(keys == std::vector<int>{127});
        rc.play("https://b.example/s"); CHECK(keys == std::vector<int>{127});                     // switching stations: still paused, no second key
        rc.stop(); CHECK(keys == std::vector<int>({127, 126}));
        rc.stop(); CHECK(keys.size() == 2);                                                       // stopping again does not resume twice
        av->phoneAudioStop(AvRelay::MEDIA); keys.clear();                                         // the phone is silent: leave it alone both ways
        rc.play("https://a.example/s"); rc.stop(); CHECK(keys.empty());
// Pause: the station goes quiet, the radio stays the source and the phone stays paused (no PLAY); Play starts the station again; stop() then gives the phone back
av->phoneAudioStart(AvRelay::MEDIA, 7); keys.clear();
rc.play("https://a.example/s"); CHECK(keys == std::vector<int>{127});
rc.pause(); CHECK(keys == std::vector<int>{127} && rc.state().phase == ui::RadioState::Idle && rc.state().paused && rc.state().url == "https://a.example/s");
rc.play("https://a.example/s"); CHECK(keys == std::vector<int>{127} && !rc.state().paused);                // playing again: no second PAUSE
rc.pause(); rc.stop(); CHECK(keys == std::vector<int>({127, 126}) && !rc.state().paused);               // leaving the radio: the phone plays again
    }
    {   // the user starts the phone's player while a station plays: the radio stops and does NOT send PLAY back; a flicker right after our own PAUSE is ignored
        auto av = std::make_shared<AvRelay>(); Truck t; t.attach(*av); RadioController rc(cfg, av);
        rc.player().test_head = "audiotestsrc is-live=true wave=sine freq=440";
        std::vector<int> keys; rc.setPhoneKeys([&](int k) { keys.push_back(k); });
        av->phoneAudioStart(AvRelay::MEDIA, 7);
        rc.play("https://a.example/s"); CHECK(keys == std::vector<int>{127});
        av->phoneAudioStop(AvRelay::MEDIA); av->phoneAudioStart(AvRelay::MEDIA, 7);               // flicker straight after our PAUSE: not the user
        wait(300); CHECK(rc.state().phase != ui::RadioState::Idle);
        wait(1500);
        av->phoneAudioStop(AvRelay::MEDIA); av->phoneAudioStart(AvRelay::MEDIA, 7);               // later: the user pressed play on the phone
        CHECK(until(3000, [&] { return rc.state().phase == ui::RadioState::Idle; }));
        CHECK(rc.state().message == "Phone music started" && keys == std::vector<int>{127});      // no PLAY: the phone is already playing
        rc.play("https://a.example/s"); CHECK(keys == std::vector<int>({127, 127}));              // and the next station pauses it again
        rc.stop();
    }
    {   // the vehicle's cluster: while a station is on it shows the station / stream title, not the phone; afterwards the phone's latest again
        auto av = std::make_shared<AvRelay>(); Truck t; t.attach(*av); RadioController rc(cfg, av);
        rc.player().test_head = "audiotestsrc is-live=true wave=sine freq=440";
        auto mr = std::make_shared<RawRelay>("Media"); std::vector<std::pair<int, std::string>> sent;
        mr->setTruckSend([&](uint16_t id, const std::string& b) { sent.emplace_back(id, b); }); rc.setMediaRelay(mr);
        mr->fromPhone(0x8003, "PHONE-META"); CHECK(sent.size() == 1 && sent[0].second == "PHONE-META");        // radio off: relayed as before
        sent.clear(); rc.play("https://a.example/s");
        CHECK(sent.size() == 2 && sent[0].first == 0x8001 && sent[0].second.find("\x08\x02") == 0 && sent[1].first == 0x8003 && sent[1].second.find("Alpha") != std::string::npos);   // PLAYING + the station
        sent.clear(); rc.player().hooks.title("Sunday Baroque");                                                                                  // fits the cluster: the song line is the title
        CHECK(sent.size() == 2 && sent[1].second.find("Sunday Baroque") == 2 && sent[1].second.find("Alpha") != std::string::npos);
        sent.clear(); rc.player().hooks.title("THIS STATION WILL CONTINUE AFTER THIS BREAK");                                                     // too long for the cluster: the song line is the station
        CHECK(sent.size() == 2 && sent[1].second.find("Alpha") == 2);
        // pages: the station first, then the title in word pieces, one every page_ms, wrapping; a title that fits stays still
        rc.page_ms = 80; sent.clear(); rc.player().hooks.title("THIS STATION WILL CONTINUE AFTER THIS BREAK");
        wait(700); { std::string all; for (auto& m : sent) all += m.second + "|"; CHECK(all.find("Alpha") != std::string::npos && all.find("THIS STATION WILL") != std::string::npos && all.find("CONTINUE AFTER THIS") != std::string::npos && all.find("BREAK") != std::string::npos); }
        sent.clear(); rc.player().hooks.title("Sunday Baroque"); sent.clear(); wait(400); CHECK(sent.empty());   // fits: no more pages
        rc.page_ms = 3000;
        sent.clear(); mr->fromPhone(0x8001, "PHONE-STATUS"); mr->fromPhone(0x8003, "PHONE-META2"); CHECK(sent.empty());                          // the phone is held back
        rc.stop();
        CHECK(sent.size() == 2 && sent[0].second == "PHONE-STATUS" && sent[1].second == "PHONE-META2");        // the phone's latest, back on the cluster
        sent.clear(); mr->fromPhone(0x8003, "PHONE-META3"); CHECK(sent.size() == 1);                           // and relayed again
    }
    {   // the vehicle takes the audio away: the radio stops by itself and says why; a gain notification does not stop it
        auto av = std::make_shared<AvRelay>(); Truck t; t.attach(*av); RadioController rc(cfg, av);
        rc.player().test_head = "audiotestsrc is-live=true wave=sine freq=440";
        rc.play("https://a.example/s");
        CHECK(until(3000, [&] { return rc.state().phase == ui::RadioState::Playing; }));
        av->controlFromTruck(19, std::string("\x08\x01", 2)); wait(300); CHECK(rc.state().phase == ui::RadioState::Playing);        // the answer to our request (GAIN)
        av->controlFromTruck(19, std::string("\x08\x04", 2)); wait(300); CHECK(rc.state().phase == ui::RadioState::Playing);        // ducking: the vehicle's business
        av->controlFromTruck(19, std::string("\x08\x03", 2));                                                                         // LOSS
        CHECK(until(3000, [&] { return rc.state().phase == ui::RadioState::Idle && !av->radioActive(); }));
        CHECK(rc.state().message == "The truck took the audio");
        CHECK(t.joined().find("stop 0") != std::string::npos);
    }
    {   // no vehicle session: the player runs but the radio says it is not connected to the truck
        auto av = std::make_shared<AvRelay>(); RadioController rc(cfg, av);
        rc.player().test_head = "audiotestsrc is-live=true wave=sine freq=440";
        rc.play("https://a.example/s");
        CHECK(until(3000, [&] { return rc.state().message == "Not connected to the truck"; }));
        rc.stop();
    }
    // Nearby: nothing configured -> no process; the helper's exit codes become messages; success reloads the list
    {
        const std::string mark = d + "/helper-ran"; std::remove(mark.c_str());
        put(cfg.radio_helper, "#!/bin/sh\ntouch " + mark + "\nexit 0\n", 0755);
        auto av = std::make_shared<AvRelay>(); Config c0 = cfg; c0.radio_country.clear(); c0.radio_region.clear();
        RadioController rc(c0, av); rc.refreshNearby(); wait(300);
        CHECK(rc.state().message == "Set radio_country and radio_region in the config file" && !rc.state().searching && access(mark.c_str(), F_OK) != 0);
    }
    struct Case { int code; const char* want; };
    for (const Case& k : {Case{1, "No internet, or the station directory did not answer"}, Case{3, "No stations found for Texas"}, Case{2, "Check radio_country (two letters) and radio_region in the config file"}, Case{9, "The station lookup failed"}}) {
        put(cfg.radio_helper, "#!/bin/sh\nexit " + std::to_string(k.code) + "\n", 0755);
        auto av = std::make_shared<AvRelay>(); Config c1 = cfg; c1.radio_country = "US"; c1.radio_region = "Texas";
        RadioController rc(c1, av); rc.refreshNearby();
        CHECK(rc.state().searching && rc.state().message == "Searching for stations...");
        CHECK(until(5000, [&] { return !rc.state().searching; }));
        CHECK(rc.state().message == k.want);
    }
    {   // success: the helper got the right arguments (no shell), wrote the Nearby file, and the list now includes it
        const std::string args = d + "/helper-args"; std::remove(args.c_str()); std::remove(cfg.radio_nearby.c_str());
        put(cfg.radio_helper, "#!/bin/sh\nprintf '%s\\n' \"$@\" > " + args + "\nprintf 'Zed | https://z.example/s\\nAlpha dup | https://a.example/s\\n' > " + cfg.radio_nearby + "\nexit 0\n", 0755);
        auto av = std::make_shared<AvRelay>(); Config c2 = cfg; c2.radio_country = "US"; c2.radio_region = "New York; touch /tmp/pwned";
        RadioController rc(c2, av); rc.refreshNearby(); rc.refreshNearby();                                     // a second tap while one runs does nothing
        CHECK(until(5000, [&] { return !rc.state().searching; }));
        auto s = rc.state(); CHECK(s.message == "Found 2 stations" && s.stations.size() == 3 && s.stations.back().name == "Zed");
        std::ifstream f(args); std::string all((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
        CHECK(all == "--country\nUS\n--region\nNew York; touch /tmp/pwned\n--out\n" + cfg.radio_nearby + "\n--limit\n40\n");                  // one argument each, verbatim: never a command line
        CHECK(access("/tmp/pwned", F_OK) != 0);
        put(cfg.radio_helper, "#!/bin/sh\nexit 0\n", 0755); std::remove(cfg.radio_nearby.c_str());
    }
    {   // helper missing
        auto av = std::make_shared<AvRelay>(); Config c3 = cfg; c3.radio_country = "US"; c3.radio_helper = d + "/no-such-helper";
        RadioController rc(c3, av); rc.refreshNearby(); CHECK(until(5000, [&] { return !rc.state().searching; })); CHECK(rc.state().message == "The station lookup is not installed");
    }
    std::printf(fails ? "FAILED: %d\n" : "ALL PASSED\n", fails);
    return fails ? 1 : 0;
}
