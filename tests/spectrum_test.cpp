// Spectrum: a sine lands in the band that holds its frequency (and nowhere near the far bands), silence reads as "no audio", and stale input falls silent.
#include <cmath>
#include <iostream>
#include <thread>
#include "ui/AudioLevels.h"

static int fails = 0;
#define CHECK(c) do { if (!(c)) { std::cout << "FAIL line " << __LINE__ << ": " #c << std::endl; ++fails; } } while (0)

static void feedSine(ui::Spectrum& sp, double hz, double amp, int frames) {
    std::vector<int16_t> b(frames * 2);
    for (int i = 0; i < frames; ++i) b[2 * i] = b[2 * i + 1] = (int16_t)std::lround(amp * 32767 * std::sin(2 * 3.14159265358979 * hz * i / 48000));
    sp.feed((const uint8_t*)b.data(), b.size() * 2);
}

int main() {
    for (double hz : {100.0, 1000.0, 8000.0}) {
        ui::Spectrum sp; float v[ui::kBands] = {};
        feedSine(sp, hz, 0.5, 8192);
        CHECK(sp.levels(v));
        int top = 0; for (int i = 1; i < ui::kBands; ++i) if (v[i] > v[top]) top = i;
        const int want = (int)std::floor(std::log(hz / 60.0) / std::log(16000.0 / 60.0) * ui::kBands);
        CHECK(std::abs(top - want) <= 1 && v[top] > 0.7f);
        CHECK(v[ui::kBands - 1] < 0.2f || hz > 5000);
    }
    { ui::Spectrum sp; float v[ui::kBands] = {}; feedSine(sp, 1000, 0.0, 4096); CHECK(sp.levels(v)); float mx = 0; for (float x : v) mx = std::max(mx, x); CHECK(mx == 0.0f); }   // silence: flat bars
    { ui::Spectrum sp; float v[ui::kBands]; CHECK(!sp.levels(v)); feedSine(sp, 440, 0.5, 2048); CHECK(sp.levels(v)); std::this_thread::sleep_for(std::chrono::milliseconds(300)); CHECK(!sp.levels(v)); }
    std::cout << (fails ? "FAILED" : "ALL PASSED") << std::endl; return fails != 0;
}
