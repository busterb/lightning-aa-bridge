// BpmTracker: a click track lands on its tempo folded into 60..120, silence and steady noise read as "no beat".
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <vector>
#include "ui/Bpm.h"

static int fails = 0;
#define CHECK(c) do { if (!(c)) { std::cout << "FAIL line " << __LINE__ << ": " #c << std::endl; ++fails; } } while (0)

// seconds of 48 kHz stereo: a 40 ms decaying 80 Hz thump at each beat over low-level noise (noise only when bpm == 0)
static void feed(ui::BpmTracker& t, double bpm, double secs, double noise = 0.02) {
    const int frames = (int)(secs * 48000); const double period = bpm > 0 ? 60.0 * 48000 / bpm : 1e18;
    std::vector<int16_t> b(frames * 2); srand(7);
    for (int i = 0; i < frames; ++i) {
        const double since = std::fmod(i, period) / 48000; double v = since < 0.04 ? 0.8 * std::sin(2 * 3.14159265358979 * 80 * since) * (1 - since / 0.04) : 0;
        v += noise * ((rand() / (double)RAND_MAX) * 2 - 1);
        b[2 * i] = b[2 * i + 1] = (int16_t)std::lround(v * 32767);
    }
    for (size_t o = 0; o < b.size(); o += 1920) t.feed((const uint8_t*)b.data() + o * 2, std::min<size_t>(1920, b.size() - o) * 2);   // 20 ms chunks like the phone sends
}

int main() {
    CHECK(ui::BpmTracker::fold(140) == 70 && ui::BpmTracker::fold(128) == 64 && ui::BpmTracker::fold(45) == 90 && ui::BpmTracker::fold(100) == 100 && ui::BpmTracker::fold(0) == 0);
    for (auto [in, want] : {std::pair{100.0, 100.0}, {128.0, 64.0}, {140.0, 70.0}, {75.0, 75.0}, {170.0, 85.0}}) {
        ui::BpmTracker t; feed(t, in, 12);
        std::cout << in << " -> " << t.bpm() << " (conf " << t.confidence() << ")" << std::endl;
        CHECK(std::fabs(t.bpm() - want) < 2.0);
    }
    { ui::BpmTracker t; feed(t, 0, 12, 0.3); CHECK(t.bpm() == 0); }                 // noise only
    { ui::BpmTracker t; feed(t, 0, 12, 0.0); CHECK(t.bpm() == 0); }                 // digital silence
    { ui::BpmTracker t; CHECK(t.bpm() == 0); }                                      // nothing yet
    std::cout << (fails ? "FAILED" : "ALL PASSED") << std::endl; return fails != 0;
}
