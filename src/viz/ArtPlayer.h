// ArtPlayer: the art gallery. Shows the pictures (JPEG or PNG) in a folder as a slideshow, one every `hold` seconds with a cross-fade, in random order (every picture once before any
// repeats). Each picture is fitted into the w*h window with black bars; frames go to `cb` as one full w*h I420 picture, like VizPlayer's. caption() is the picture's title, taken
// from its file name ("12-Kono Bairei.jpg" -> "Kono Bairei": a leading number and dash are dropped). A picture that cannot be decoded is skipped. Runs only between start() and stop().
#pragma once
#include <atomic>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace viz {

class ArtPlayer {
public:
    using Frame = std::function<void(const uint8_t* i420)>;
    ArtPlayer(std::string dir, int w, int h, Frame cb, double hold_s = 20.0, double fade_s = 1.2);
    ~ArtPlayer() { stop(); }
    static bool hasImages(const std::string& dir) { return !listImages(dir).empty(); }
    static std::string captionOf(const std::string& path);
    void start();
    void stop();
    long framesShown() const { return shown_; }
    std::string caption() const { std::lock_guard<std::mutex> l(m_); return caption_; }       // "" until the first picture is up
private:
    static std::vector<std::string> listImages(const std::string& dir);
    std::vector<uint8_t> render(const std::string& path) const;              // the picture as a w*h I420 frame, or empty when it cannot be read
    void run();
    std::string dir_; int w_, h_; Frame cb_; double hold_s_, fade_s_; std::vector<std::string> files_;
    mutable std::mutex m_; std::string caption_;
    std::atomic<bool> run_{false}; std::atomic<long> shown_{0}; std::thread th_;
};

}  // namespace viz
