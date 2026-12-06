// RadioPlayer: format and pacing of the PCM it hands out, start/stop pairing, reconnect after the stream dies, a station switch, the title tag, and that only
// http(s) URLs are accepted. No network: a GStreamer test source stands in for the stream (RadioPlayer::test_head).
// Built by CMake as radio-player-test (needs only GStreamer). Prints ALL PASSED.
#include <atomic>
#include <cstdlib>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <string>
#include <thread>
#include <vector>
#include <gst/gst.h>
#include "../src/radio/RadioPlayer.h"
#include "../src/radio/StreamUrl.h"
using radio::RadioPlayer;
static int fails = 0;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL line %d: %s\n", __LINE__, #c); ++fails; } } while (0)
static void sleepMs(int ms) { std::this_thread::sleep_for(std::chrono::milliseconds(ms)); }

struct Probe {
    std::atomic<int> starts{0}, stops{0}, chunks{0}, bad{0};
    std::mutex m; std::string title; std::string states;
    void wire(RadioPlayer& p) {
        p.hooks.start = [this] { ++starts; };
        p.hooks.stop = [this] { ++stops; };
        p.hooks.pcm = [this](const uint8_t*, size_t n) { if (n != RadioPlayer::kChunkBytes) ++bad; ++chunks; };
        p.hooks.title = [this](const std::string& t) { std::lock_guard<std::mutex> l(m); if (!t.empty()) title = t; };
        if (std::getenv("RADIO_TEST_LOG")) p.hooks.log = [](const std::string& t) { std::printf("  [log] %s\n", t.c_str()); };
        p.hooks.state = [this](RadioPlayer::State s) { std::lock_guard<std::mutex> l(m); states += RadioPlayer::stateName(s); states += ','; };
    }
    std::string st() { std::lock_guard<std::mutex> l(m); return states; }
    std::string ti() { std::lock_guard<std::mutex> l(m); return title; }
};
static const char* kLive = "audiotestsrc is-live=true wave=sine freq=440";

int main(int argc, char** argv) {
    gst_init(&argc, &argv);

    // URL validation: only http(s) with a host
    CHECK(RadioPlayer::validUrl("http://example.com/stream"));
    CHECK(RadioPlayer::validUrl("https://example.com:8000/live.mp3?x=1"));
    CHECK(!RadioPlayer::validUrl(""));
    CHECK(!RadioPlayer::validUrl("file:///etc/passwd"));
    CHECK(!RadioPlayer::validUrl("rtsp://example.com/x"));
    CHECK(!RadioPlayer::validUrl("http://"));
    CHECK(!RadioPlayer::validUrl("https:///nohost"));
    CHECK(!RadioPlayer::validUrl("http://exa mple.com/"));
    CHECK(!RadioPlayer::validUrl("http://example.com/\nx"));
    CHECK(!RadioPlayer::validUrl("/dev/urandom"));

    // A live source: 20 ms chunks of the right size, at about real time, one start; stop() pairs it and silences the output
    {
        RadioPlayer p; Probe pr; pr.wire(p); p.test_head = kLive;
        p.play("test");
        sleepMs(1500);
        CHECK(p.state() == RadioPlayer::State::Playing);
        const int c0 = pr.chunks;
        sleepMs(1000);
        const int rate = pr.chunks - c0;                                         // chunks in one second: 50 at real time
        std::printf("chunks per second: %d\n", rate);
        CHECK(rate >= 40 && rate <= 60);
        CHECK(pr.bad == 0 && pr.starts == 1 && pr.stops == 0);
        p.stop();
        CHECK(pr.stops == 1 && p.state() == RadioPlayer::State::Idle);
        const int c1 = pr.chunks; sleepMs(300);
        CHECK(pr.chunks == c1);
        CHECK(pr.st().find("connecting,playing") != std::string::npos);
    }

    // The stream dies (end of stream after 5 buffers): the player reports it, backs off, reconnects, and every start has its stop
    {
        RadioPlayer p; Probe pr; pr.wire(p); p.retry_min_ms = 100; p.retry_max_ms = 200;
        p.test_head = "audiotestsrc num-buffers=8 samplesperbuffer=4800 wave=sine";   // 8 x 100 ms (played at real time: sync=true), then end of stream
        p.play("test");
        sleepMs(3000);
        std::printf("reconnect starts: %d stops: %d\n", pr.starts.load(), pr.stops.load());
        CHECK(pr.starts >= 2);
        CHECK(pr.stops >= pr.starts - 1 && pr.stops <= pr.starts);
        CHECK(pr.st().find("error") != std::string::npos);
        p.stop();
        CHECK(pr.stops == pr.starts);
    }

    // Switching station: the new stream starts at once (no backoff) and the truck's stream is NOT closed between the two (one stop, when the radio stops: reopening it stalled the truck)
    {
        RadioPlayer p; Probe pr; pr.wire(p); p.test_head = kLive;
        p.play("test");
        sleepMs(800);
        CHECK(pr.starts == 1);
        p.play("test2");
        sleepMs(1200);
        CHECK(pr.starts == 2 && pr.stops == 0 && p.state() == RadioPlayer::State::Playing);
        CHECK(p.url() == "test2");
        p.stop();
        CHECK(pr.stops == 1);
    }

    // The stream title from the tags reaches the title hook, and is cleared by stop()
    {
        RadioPlayer p; Probe pr; pr.wire(p); p.test_head = std::string(kLive) + " ! taginject tags=\"title=TestSong\"";
        p.play("test");
        sleepMs(1500);
        CHECK(pr.ti() == "TestSong");
        CHECK(p.title() == "TestSong");
        p.stop();
        CHECK(p.title().empty());
    }

    // A URL that is not http(s) is refused and never starts anything (default source, no test head)
    {
        RadioPlayer p; Probe pr; pr.wire(p);
        p.play("file:///etc/passwd");
        sleepMs(300);
        CHECK(p.state() == RadioPlayer::State::Error && pr.starts == 0 && pr.chunks == 0);
        p.stop();
        CHECK(p.state() == RadioPlayer::State::Idle);
    }

    // stop() with nothing playing, twice, and destroying a player that is mid-connect: no hang, no crash
    {
        RadioPlayer p; p.stop(); p.stop();
        RadioPlayer q; q.test_head = kLive; q.play("test"); sleepMs(50);
    }

    // The Uniqlock station: the fixed token is a valid station URL (a path is not); tracks are listed, night/day/special are told apart; the player plays one local
    // track after another from music_dir (the files here are short WAV data named .mp3: the decoder goes by content), keeping the truck's stream open between them.
    {
        CHECK(RadioPlayer::validUrl(radio::kUniqlockUrl) && !RadioPlayer::validUrl("uniqlock://other") && !RadioPlayer::validUrl("uniqlock:///etc/passwd"));
        char tmpl[] = "/tmp/uniqlock-test-XXXXXX"; const std::string dir = mkdtemp(tmpl);
        for (const char* n : {"00 - Season 1", "01 - Season 1", "Night - 01 - Season 2", "Special - Hour - Season 2"}) {
            FILE* f = std::fopen((dir + "/" + n + ".mp3").c_str(), "wb"); CHECK(f);
            const uint32_t data = 48000 * 4, riff = 36 + data, fmt = 16, rate = 48000, brate = 48000 * 4; const uint16_t pcm = 1, ch = 2, align = 4, bits = 16;   // 1 s of 48 kHz stereo
            std::fwrite("RIFF", 1, 4, f); std::fwrite(&riff, 4, 1, f); std::fwrite("WAVEfmt ", 1, 8, f); std::fwrite(&fmt, 4, 1, f); std::fwrite(&pcm, 2, 1, f); std::fwrite(&ch, 2, 1, f);
            std::fwrite(&rate, 4, 1, f); std::fwrite(&brate, 4, 1, f); std::fwrite(&align, 2, 1, f); std::fwrite(&bits, 2, 1, f); std::fwrite("data", 1, 4, f); std::fwrite(&data, 4, 1, f);
            std::vector<int16_t> z(48000 * 2, 1000); std::fwrite(z.data(), 2, z.size(), f); std::fclose(f);
        }
        const auto t = RadioPlayer::listTracks(dir); CHECK(t.size() == 4);
        std::string last; bool day_ok = true, night_ok = true, alt = true;
        for (int i = 0; i < 40; ++i) {
            const std::string d = RadioPlayer::pickTrack(t, false, last), n = RadioPlayer::pickTrack(t, true, "");
            day_ok = day_ok && d.find("Season 1") != std::string::npos; night_ok = night_ok && n.find("Night - 01") != std::string::npos; alt = alt && d != last; last = d;
        }
        CHECK(day_ok && night_ok && alt);                                                  // day = plain tracks only, never "Special"; no immediate repeat
        CHECK(RadioPlayer::pickTrack({}, false, "").empty());
        // plan(): a minute track from the clock's second to its end; in the first 30 s of an hour the jingle; night and day pools
        {
            auto g = RadioPlayer::plan(t, 14, 7, 23.5, ""); CHECK(g.path.find("Season 1") != std::string::npos && g.start == 23.5 && g.stop == 60.0);
            g = RadioPlayer::plan(t, 14, 0, 4.25, ""); CHECK(g.path.find("Special") != std::string::npos && g.start == 4.25 && g.stop == RadioPlayer::kJingleEnd);
            g = RadioPlayer::plan(t, 14, 0, 31.0, ""); CHECK(g.path.find("Special") == std::string::npos && g.start == 31.0);     // the jingle is over: back to the minute music
            g = RadioPlayer::plan(t, 14, 30, 2.0, ""); CHECK(g.path.find("Special") == std::string::npos);                       // only at minute 0
            g = RadioPlayer::plan(t, 23, 5, 10.0, ""); CHECK(g.path.find("Night") != std::string::npos);
            g = RadioPlayer::plan(t, 5, 59, 59.9, ""); CHECK(g.path.find("Night") != std::string::npos && g.start < 60.0);
            g = RadioPlayer::plan({}, 14, 7, 1.0, ""); CHECK(g.path.empty());
            std::vector<std::string> day{"/x/00 - Season 1.mp3"}; g = RadioPlayer::plan(day, 0, 0, 3.0, ""); CHECK(g.path == day[0]);   // no jingle installed: plain music
        }
        Probe pr; RadioPlayer p; pr.wire(p); p.music_dir = dir; p.clock_sync = false; p.play(radio::kUniqlockUrl);
        for (int i = 0; i < 400 && pr.chunks < 160; ++i) sleepMs(20);                      // real time: 160 chunks = 3.2 s = three 1 s tracks
        CHECK(pr.chunks >= 160);
        CHECK(pr.starts >= 3 && pr.stops == 0);                                            // a new start per track (as for a station switch), but the stream is never closed between them
        CHECK(pr.bad == 0 && pr.ti().rfind("Uniqlock: ", 0) == 0);
        p.stop(); CHECK(pr.stops == 1);
        std::system(("rm -rf '" + dir + "'").c_str());
    }

    std::printf(fails ? "FAILED: %d\n" : "ALL PASSED\n", fails);
    return fails ? 1 : 0;
}
