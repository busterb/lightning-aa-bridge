// VizPlayer: plays dance clips (H.264 .mp4 files in a folder) as the full-screen visualiser. It decodes with the plugins the bridge already bundles
// (qtdemux, h264parse, avdec_h264, videoconvertscale, appsink) and paces the frames itself: every frame is shown 1/rate of its own duration after the
// last one, so setRate() (tempo / 120 for the Uniqlock clips) takes effect on the very next frame, with no seek. Frames go to `cb` as one full w*h I420
// picture (black bars when the clip's shape differs). Clips are chosen at random, never the same one twice in a row, from the pool the mood asks for; a new mood
// takes effect at the end of the clip that is playing. Runs only between start() and stop().
// Clip names carry the kind (s2-night-010.mp4): day, night, midnight; any other name counts as day. An "hour" clip (s5-hour-14.mp4) is a top-of-the-hour special: it plays only
// when the local hour changes to its number (once the clip that is playing ends), at normal speed whatever the tempo, then the rotation goes on. It never joins a mood's pool.
#pragma once
#include <atomic>
#include <functional>
#include <string>
#include <thread>
#include <vector>

namespace viz {

class VizPlayer {
public:
    using Frame = std::function<void(const uint8_t* i420)>;
    VizPlayer(std::string dir, int w, int h, Frame cb);
    ~VizPlayer() { stop(); }
    enum class Mood { Dance, Night, Sleep };                     // Dance: day clips. Night: night clips (dancing after dark). Sleep: midnight + night clips (the dancers asleep)
    void setMood(Mood m) { mood_ = m; }
    void setHourSource(std::function<int()> f) { hour_ = std::move(f); }   // the local hour 0..23 (tests); call before start()
    static bool hasClips(const std::string& dir) { return !listClips(dir).empty(); }
    bool available() const { return !clips_.empty(); }          // the folder holds at least one clip
    void start();
    void stop();
    void setRate(float r) { rate_ = r < 0.25f ? 0.25f : r > 4.0f ? 4.0f : r; }
    float rate() const { return rate_; }
    long framesShown() const { return shown_; }
    int specialHour() const { return special_hour_; }            // the hour of the special that is playing, or -1
private:
    enum Kind { kDay, kNight, kMidnight, kHour };
    struct Clip { std::string path; Kind kind; int hour; };           // hour: the hour a kHour clip belongs to
    static std::vector<Clip> listClips(const std::string& dir);
    size_t pickHour(int h) const;                                 // a random special for hour h, or clips_.size() if there is none
    size_t pick(size_t last) const;                               // a random clip of the current mood's pool (every clip if that pool is empty), not `last`
    void run();
    std::string dir_; int w_, h_; Frame cb_; std::vector<Clip> clips_; std::atomic<Mood> mood_{Mood::Dance}; std::function<int()> hour_;
    std::vector<uint8_t> tight_;                                // one frame, rows packed (the decoder's buffer has padded rows)
    std::atomic<float> rate_{1.0f}; std::atomic<bool> run_{false}; std::atomic<long> shown_{0}; std::atomic<int> special_hour_{-1}; std::thread th_;
};

}  // namespace viz
