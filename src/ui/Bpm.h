// BpmTracker: tempo of the audio the truck is playing. feed() takes 48 kHz stereo s16le (the MEDIA stream's format, phone or radio) from the audio thread.
// It keeps an onset envelope (rise in log energy per 512-sample hop) for the last ~8 s and autocorrelates it once a second; bpm() reports the strongest period
// folded by octaves into 60..120 (the legal turn-signal rate, and it hides half/double-time mistakes). It reports 0 when the beat is weak or nothing has played for a moment.
#pragma once
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <mutex>

namespace ui {

class BpmTracker {
public:
    static constexpr int kRate = 48000, kHop = 512, kHist = 750;      // 93.75 envelope values per second, 8 s of them
    static constexpr float kEnvRate = (float)kRate / kHop;
    static constexpr int kMinLag = 23, kMaxLag = 94;                  // 240 .. 60 BPM
    static float fold(float b) { if (b <= 0) return 0; while (b > 120) b *= 0.5f; while (b < 60) b *= 2; return b; }
    void feed(const uint8_t* p, size_t n) {
        const int16_t* s = reinterpret_cast<const int16_t*>(p); const size_t frames = n / 4;
        std::lock_guard<std::mutex> l(m_);
        for (size_t i = 0; i < frames; ++i) {
            const float x = (s[2 * i] + s[2 * i + 1]) * (0.5f / 32768.0f);
            lo_ += 0.0195f * (x - lo_); mid_ += 0.2f * (x - mid_);                 // one-pole low-passes at ~150 Hz and ~1.9 kHz
            const float hi = x - mid_; accL_ += lo_ * lo_; accH_ += hi * hi;       // bass band (kick) and top band (snare, hats)
            if (++fill_ == kHop) { hop(accL_ / kHop, accH_ / kHop); accL_ = accH_ = 0; fill_ = 0; }
        }
        last_ = std::chrono::steady_clock::now();
    }
    float bpm() const {                                                // folded BPM, 0 = no steady beat
        std::lock_guard<std::mutex> l(m_);
        if (std::chrono::steady_clock::now() - last_ > std::chrono::milliseconds(1500)) return 0;
        return shown_;
    }
    float rawBpm() const { std::lock_guard<std::mutex> l(m_); return bpm_; }   // last estimate whatever its confidence (for tuning / the Debug page)
    float confidence() const { std::lock_guard<std::mutex> l(m_); return conf_; }
private:
    static constexpr int kLocal = 47;
    static constexpr float kMinConf = 0.08f;                  // real music peaks far lower than a click track, so one estimate is never trusted alone
    static constexpr int kVotes = 7, kNeed = 4;               // shown = the tempo at least 4 of the last 7 once-a-second estimates agree on (within 3 BPM) static constexpr int kLocal = 47;
    void hop(float eL, float eH) {
        const float lL = std::log10(eL + 1e-9f), lH = std::log10(eH + 1e-9f);
        const float d = std::max(0.0f, lL - prevL_) + std::max(0.0f, lH - prevH_); prevL_ = lL; prevH_ = lH;   // onset = rise in either band
        env_[head_] = d; head_ = (head_ + 1) % kHist; if (count_ < kHist) ++count_;
        if (count_ >= kHist / 2 && ++since_ >= (int)kEnvRate) { since_ = 0; analyse(); }
    }
    void analyse() {
        float o[kHist]; const int n = count_;                          // oldest first
        for (int i = 0; i < n; ++i) o[i] = env_[(head_ - n + i + kHist) % kHist];
        float sm[kHist]; float run = 0;                                // local mean over ~0.5 s: keep only what stands out from its surroundings
        for (int i = 0; i < n; ++i) { run += o[i]; if (i >= kLocal) run -= o[i - kLocal]; sm[i] = run / std::min(i + 1, kLocal); }
        for (int i = 0; i < n; ++i) o[i] = std::max(0.0f, o[i] - sm[i]);
        float mean = 0; for (int i = 0; i < n; ++i) mean += o[i]; mean /= n;
        for (int i = 0; i < n; ++i) o[i] -= mean;
        float r0 = 0; for (int i = 0; i < n; ++i) r0 += o[i] * o[i];
        if (r0 < 1e-6f) { conf_ = 0; vote(0); return; }                         // silence or a flat tone
        float r[kMaxLag + 2] = {}; int best = kMinLag;
        for (int L = kMinLag - 1; L <= kMaxLag + 1; ++L) { float a = 0; for (int i = 0; i + L < n; ++i) a += o[i] * o[i + L]; r[L] = a / (n - L) / (r0 / n); if (L >= kMinLag && L <= kMaxLag && r[L] > r[best]) best = L; }
        const float a = r[best - 1], b = r[best], c = r[best + 1], den = a - 2 * b + c;
        const float lag = best + (den < 0 ? std::clamp(0.5f * (a - c) / den, -0.5f, 0.5f) : 0.0f);   // parabolic peak
        const float raw = 60.0f * kEnvRate / lag;
        conf_ = std::max(0.0f, b);
        vote(conf_ >= kMinConf ? fold(raw) : 0);
        bpm_ = bpm_ > 0 && std::fabs(fold(raw) - bpm_) < 6 ? 0.7f * bpm_ + 0.3f * fold(raw) : fold(raw);   // smooth while steady, jump when the song changes
    }
    void vote(float f) {
        votes_[nv_++ % kVotes] = f; float best = 0; int most = 0;
        for (int j = 0; j < kVotes; ++j) { if (votes_[j] <= 0) continue; int k = 0; float sum = 0; for (int i = 0; i < kVotes; ++i) if (votes_[i] > 0 && std::fabs(votes_[i] - votes_[j]) < 3) { ++k; sum += votes_[i]; } if (k > most) { most = k; best = sum / k; } }
        shown_ = most >= kNeed ? best : 0;
    }
    mutable std::mutex m_; float env_[kHist] = {}; int head_ = 0, count_ = 0, fill_ = 0, since_ = 0, nv_ = 0; float votes_[kVotes] = {}, shown_ = 0;
    float lo_ = 0, mid_ = 0, accL_ = 0, accH_ = 0, prevL_ = -9, prevH_ = -9, bpm_ = 0, conf_ = 0; std::chrono::steady_clock::time_point last_{};
};

}  // namespace ui
