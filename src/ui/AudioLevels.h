// AudioLevels: a small spectrum analyser for the audio the truck is playing (phone music or the radio), for the visualiser on the panes.
// Spectrum::feed() takes 48 kHz stereo s16le (the MEDIA stream's format, whoever the source is) from the audio thread; levels() hands the UI kBands values in 0..1,
// low to high frequency, that fall away smoothly; it reports false when nothing has played for a moment (the UI then draws nothing and stops redrawing).
#pragma once
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <complex>
#include <cstdint>
#include <mutex>
#include <vector>

namespace ui {

constexpr int kBands = 16;

class AudioLevels {
public:
    virtual ~AudioLevels() = default;
    virtual bool levels(float* out) = 0;                       // kBands values, 0..1; false = silent
};

class Spectrum : public AudioLevels {
public:
    static constexpr int N = 1024;                             // 21 ms of audio per transform
    static constexpr int kRate = 48000;
    Spectrum() : win_(N), lvl_{} {
        for (int i = 0; i < N; ++i) win_[i] = 0.5f - 0.5f * std::cos(2.0f * 3.14159265f * i / (N - 1));
        for (int b = 0; b <= kBands; ++b) edge_[b] = std::clamp((int)std::lround(std::pow(16000.0 / 60.0, (double)b / kBands) * 60.0 * N / kRate), 1, N / 2);   // log spaced 60 Hz .. 16 kHz, in bins
        for (int b = 1; b <= kBands; ++b) if (edge_[b] <= edge_[b - 1]) edge_[b] = std::min(edge_[b - 1] + 1, N / 2);
    }
    void setEnabled(bool on) { enabled_ = on; }
    void feed(const uint8_t* p, size_t n) {
        if (!enabled_) return;
        const int16_t* s = reinterpret_cast<const int16_t*>(p); const size_t frames = n / 4;
        std::lock_guard<std::mutex> l(m_);
        for (size_t i = 0; i < frames; ++i) {
            buf_[fill_++] = (s[2 * i] + s[2 * i + 1]) * (0.5f / 32768.0f);
            if (fill_ == N) { transform(); fill_ = 0; }
        }
        last_ = std::chrono::steady_clock::now();
    }
    bool levels(float* out) override {
        std::lock_guard<std::mutex> l(m_);
        if (std::chrono::steady_clock::now() - last_ > std::chrono::milliseconds(250)) { lvl_.fill(0); fill_ = 0; return false; }
        std::copy(lvl_.begin(), lvl_.end(), out); return true;
    }
private:
    void transform() {
        std::complex<float> x[N];
        for (int i = 0; i < N; ++i) x[i] = buf_[i] * win_[i];
        for (int i = 1, j = 0; i < N; ++i) { int bit = N >> 1; for (; j & bit; bit >>= 1) j ^= bit; j ^= bit; if (i < j) std::swap(x[i], x[j]); }   // radix-2, in place
        for (int len = 2; len <= N; len <<= 1) {
            const std::complex<float> w(std::cos(-2.0f * 3.14159265f / len), std::sin(-2.0f * 3.14159265f / len));
            for (int i = 0; i < N; i += len) { std::complex<float> t(1, 0); for (int k = 0; k < len / 2; ++k, t *= w) { const auto u = x[i + k], v = x[i + k + len / 2] * t; x[i + k] = u + v; x[i + k + len / 2] = u - v; } }
        }
        for (int b = 0; b < kBands; ++b) {
            float peak = 0; for (int k = edge_[b]; k < std::max(edge_[b + 1], edge_[b] + 1); ++k) peak = std::max(peak, std::abs(x[k]));
            const float db = 20.0f * std::log10(std::max(peak / (N / 4.0f), 1e-6f));      // a full-scale sine reads about 0 dB
            const float v = std::clamp((db + 70.0f) / 50.0f, 0.0f, 1.0f);                 // -70 dB .. -20 dB
            lvl_[b] = std::max(v, lvl_[b] * 0.82f);                                       // quick attack, ~100 ms fall
        }
    }
    std::atomic<bool> enabled_{true};
    std::mutex m_; std::vector<float> win_; float buf_[N] = {}; int fill_ = 0; int edge_[kBands + 1] = {};
    std::array<float, kBands> lvl_; std::chrono::steady_clock::time_point last_{};
};

}  // namespace ui
