// Hud: a small text badge (translucent dark rounded box, light text) drawn into the visualiser's I420 frames. set() renders the text once (when it changes, about once a
// second); blend() lays the finished patch over a frame with per-pixel alpha, which is cheap enough to do for every frame. Thread safe: the UI sets, the player's thread blends.
#pragma once
#include <cstdint>
#include <mutex>
#include <string>
#include <vector>

namespace viz {

class Hud {
public:
    void set(const std::string& text, int px);                        // px = text height; "" removes the badge
    void blend(uint8_t* i420, int W, int H, int x, int y) const;       // top-left at (x,y) in a W*H frame (x,y even); clipped to the frame
    int height() const { std::lock_guard<std::mutex> l(m_); return h_; }
    bool empty() const { std::lock_guard<std::mutex> l(m_); return w_ == 0; }
private:
    mutable std::mutex m_;
    int w_ = 0, h_ = 0;                                                // even
    std::vector<uint8_t> y_, ay_, u_, v_, ac_;                         // luma + alpha at full size; chroma + alpha at half size
};

}  // namespace viz
