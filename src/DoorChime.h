#pragma once
// The two-note chime that announces a door opening (rising) or closing (falling) on the truck's speakers: 48 kHz mono s16le, the format of the vehicle's guidance sink.
// Soft sine notes with a 10 ms fade in and a decaying tail, so it neither clicks nor startles. gain_pct is clamped to 5..100 (100 = 70% of full scale).
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <string>

inline std::string doorChime(bool opening, int gain_pct = 50, int rate = 48000) {
    const double f1 = opening ? 659.26 : 880.0, f2 = opening ? 880.0 : 659.26;           // E5 -> A5 up, A5 -> E5 down
    const int note = rate * 18 / 100, n = 2 * note, fade = rate / 100;
    const double amp = 32767.0 * 0.7 * std::clamp(gain_pct, 5, 100) / 100.0;
    std::string out((size_t)n * 2, '\0');
    double phase = 0;
    for (int i = 0; i < n; ++i) {
        const int k = i % note; const double f = i < note ? f1 : f2;
        phase += 2 * M_PI * f / rate;
        double env = std::exp(-3.0 * k / note) * std::min(1.0, k / (double)fade);          // decays within each note
        if (i >= n - fade) env *= (n - 1 - i) / (double)fade;                                // and ends at zero
        const int16_t v = (int16_t)std::lround(amp * env * (std::sin(phase) + 0.25 * std::sin(2 * phase)) / 1.25);
        out[(size_t)i * 2] = (char)(v & 0xff); out[(size_t)i * 2 + 1] = (char)((v >> 8) & 0xff);
    }
    return out;
}
