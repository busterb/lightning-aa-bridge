// ArtPlayer: the folder listing, captions from file names, black bars around a picture of another shape, cross-fade between pictures, every picture shown before any repeats,
// a corrupt file skipped. Built by CMake as art-player-test.
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <mutex>
#include <set>
#include <thread>
#include <unistd.h>
#include "../src/viz/ArtPlayer.h"
#include "png_fixture.h"
using namespace viz;
static int fails = 0;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL line %d: %s\n", __LINE__, #c); ++fails; } } while (0)
static void wait(int ms) { std::this_thread::sleep_for(std::chrono::milliseconds(ms)); }

int main() {
    char tmpl[] = "/tmp/art-player-test-XXXXXX"; const std::string dir = mkdtemp(tmpl);
    CHECK(!ArtPlayer::hasImages(dir));
    CHECK(ArtPlayer::captionOf("/x/12-Kono Bairei.jpg") == "Kono Bairei" && ArtPlayer::captionOf("1 Tropical.jpg") == "Tropical");
    CHECK(ArtPlayer::captionOf("Rembrandt van Rijn.JPG") == "Rembrandt van Rijn" && ArtPlayer::captionOf("2024.png") == "2024");

    CHECK(writePng(dir + "/1-Red One.png", 64, 36, 255, 0, 0));
    CHECK(writePng(dir + "/2 Blue.PNG", 64, 36, 0, 0, 255));
    { std::ofstream f(dir + "/3-Broken.jpg"); f << "not a picture"; }
    { std::ofstream f(dir + "/notes.txt"); f << "x"; }
    CHECK(ArtPlayer::hasImages(dir));

    std::mutex m; int frames = 0, red = 0, blue = 0, mixed = 0, bars = 0;
    auto cb = [&](const uint8_t* f) {                       // 64 x 64 window: the 64 x 36 pictures leave 14 black rows above and below
        std::lock_guard<std::mutex> l(m); ++frames;
        const int mid = f[32 * 64 + 32]; if (mid > 75 && mid < 90) ++red; else if (mid > 35 && mid < 48) ++blue; else ++mixed;
        if (f[0] == 16 && f[63 * 64 + 63] == 16) ++bars;
    };
    ArtPlayer p(dir, 64, 64, cb, 0.4, 0.3);                  // each picture 0.4 s, cross-fade 0.3 s
    p.start(); std::vector<std::string> seq;
    for (int i = 0; i < 160; ++i) { wait(20); const std::string c = p.caption(); if (!c.empty() && (seq.empty() || seq.back() != c)) seq.push_back(c); }
    p.stop();
    {   std::lock_guard<std::mutex> l(m);
        CHECK(frames > 8 && frames == (int)p.framesShown());
        CHECK(red > 0 && blue > 0);                           // both pictures were shown whole
        CHECK(mixed > 0);                                     // and the cross-fade passed through in-between frames
        CHECK(bars == frames);                                // black above and below, always
    }
    CHECK(seq.size() >= 3);
    std::set<std::string> seen(seq.begin(), seq.end()); CHECK(seen == std::set<std::string>({"Red One", "Blue"}));   // the broken file never became a caption
    for (size_t i = 1; i < seq.size(); ++i) CHECK(seq[i] != seq[i - 1]);                                             // never the same picture twice in a row (two pictures: they alternate)
    const long n = p.framesShown(); wait(200); CHECK(p.framesShown() == n);                                         // stopped: no more frames
    ArtPlayer q(dir + "/none", 64, 64, cb); q.start(); wait(100); CHECK(q.framesShown() == 0);                      // nothing to show: no thread, no frames
    for (const char* n2 : {"/1-Red One.png", "/2 Blue.PNG", "/3-Broken.jpg", "/notes.txt"}) std::remove((dir + n2).c_str());
    rmdir(dir.c_str());
    if (fails == 0) std::puts("ALL PASSED");
    return fails ? 1 : 0;
}
