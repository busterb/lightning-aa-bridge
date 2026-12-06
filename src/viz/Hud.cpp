#include "viz/Hud.h"
#include <algorithm>
#include "ui/Gfx.h"

namespace viz {

void Hud::set(const std::string& text, int px) {
    std::lock_guard<std::mutex> l(m_);
    if (text.empty()) { w_ = h_ = 0; return; }
    px = std::max(10, px);
    ui::Canvas probe(1, 1);
    const int pad = px / 2, w = ((probe.textWidth(text, px) + 2 * pad) + 1) & ~1, h = ((px * 2) + 1) & ~1;
    ui::Canvas c(w, h);
    c.fillRoundRect({0, 0, w, h}, h / 4.0, {0, 0, 0, 150});                      // dark, see-through
    c.text(pad, h / 2, text, px, {255, 255, 255, 255});
    const uint8_t* p = c.data(); w_ = w; h_ = h;
    y_.assign((size_t)w * h, 0); ay_.assign((size_t)w * h, 0); u_.assign((size_t)w / 2 * (h / 2), 128); v_.assign((size_t)w / 2 * (h / 2), 128); ac_.assign((size_t)w / 2 * (h / 2), 0);
    for (int r = 0; r < h; ++r) for (int q = 0; q < w; ++q) {
        const uint8_t* s = p + ((size_t)r * w + q) * 4;                         // straight-alpha RGBA -> limited-range BT.601 luma
        y_[(size_t)r * w + q] = (uint8_t)(16 + (66 * s[0] + 129 * s[1] + 25 * s[2]) / 256); ay_[(size_t)r * w + q] = s[3];
    }
    for (int r = 0; r < h / 2; ++r) for (int q = 0; q < w / 2; ++q) {           // chroma from the 2x2 block's average
        int R = 0, G = 0, B = 0, A = 0;
        for (int dy = 0; dy < 2; ++dy) for (int dx = 0; dx < 2; ++dx) { const uint8_t* s = p + ((size_t)(2 * r + dy) * w + 2 * q + dx) * 4; R += s[0]; G += s[1]; B += s[2]; A += s[3]; }
        R /= 4; G /= 4; B /= 4; A /= 4; const size_t i = (size_t)r * (w / 2) + q;
        u_[i] = (uint8_t)std::clamp(128 + (-38 * R - 74 * G + 112 * B) / 256, 0, 255); v_[i] = (uint8_t)std::clamp(128 + (112 * R - 94 * G - 18 * B) / 256, 0, 255); ac_[i] = (uint8_t)A;
    }
}

void Hud::blend(uint8_t* f, int W, int H, int x, int y) const {
    std::lock_guard<std::mutex> l(m_);
    if (w_ == 0 || x < 0 || y < 0) return;
    const int w = std::min(w_, W - x), h = std::min(h_, H - y); if (w <= 0 || h <= 0) return;
    uint8_t* Y = f; uint8_t* U = f + (size_t)W * H; uint8_t* V = U + (size_t)W * H / 4;
    for (int r = 0; r < h; ++r) for (int q = 0; q < w; ++q) {
        uint8_t& d = Y[(size_t)(y + r) * W + x + q]; const int a = ay_[(size_t)r * w_ + q];
        d = (uint8_t)((d * (255 - a) + y_[(size_t)r * w_ + q] * a) / 255);
    }
    for (int r = 0; r < h / 2; ++r) for (int q = 0; q < w / 2; ++q) {
        const size_t i = (size_t)r * (w_ / 2) + q, o = (size_t)(y / 2 + r) * (W / 2) + x / 2 + q; const int a = ac_[i];
        U[o] = (uint8_t)((U[o] * (255 - a) + u_[i] * a) / 255); V[o] = (uint8_t)((V[o] * (255 - a) + v_[i] * a) / 255);
    }
}

}  // namespace viz
