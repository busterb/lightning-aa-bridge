#include "viz/VizPlayer.h"
#include <gst/app/gstappsink.h>
#include <gst/video/video.h>
#include <gst/gst.h>
#include <algorithm>
#include <chrono>
#include <dirent.h>
#include <iostream>
#include <cstring>
#include <ctime>
#include <random>

namespace viz {

std::vector<VizPlayer::Clip> VizPlayer::listClips(const std::string& dir) {
    std::vector<Clip> v;
    if (DIR* d = opendir(dir.c_str())) {
        while (const dirent* e = readdir(d)) {
            const std::string n = e->d_name; if (n.size() <= 4 || n.compare(n.size() - 4, 4, ".mp4") != 0) continue;
            const size_t hp = n.find("-hour-");
            v.push_back({dir + "/" + n, hp != std::string::npos ? kHour : n.find("-midnight-") != std::string::npos ? kMidnight : n.find("-night-") != std::string::npos ? kNight : kDay,
                         hp != std::string::npos ? std::atoi(n.c_str() + hp + 6) : -1});
        }
        closedir(d);
    }
    std::sort(v.begin(), v.end(), [](const Clip& a, const Clip& b) { return a.path < b.path; }); return v;
}

VizPlayer::VizPlayer(std::string dir, int w, int h, Frame cb) : dir_(std::move(dir)), w_(w & ~1), h_(h & ~1), cb_(std::move(cb)), clips_(listClips(dir_)) {
    hour_ = [] { const std::time_t t = std::time(nullptr); std::tm tm{}; localtime_r(&t, &tm); return tm.tm_hour; };
}

size_t VizPlayer::pickHour(int h) const {
    std::vector<size_t> pool; for (size_t i = 0; i < clips_.size(); ++i) if (clips_[i].kind == kHour && clips_[i].hour == h) pool.push_back(i);
    static thread_local std::mt19937 rng(std::random_device{}());
    return pool.empty() ? clips_.size() : pool[rng() % pool.size()];
}

size_t VizPlayer::pick(size_t last) const {
    const Mood m = mood_; std::vector<size_t> pool;
    for (size_t i = 0; i < clips_.size(); ++i) {
        const Kind k = clips_[i].kind;
        if (m == Mood::Dance ? k == kDay : m == Mood::Night ? k == kNight : (k == kNight || k == kMidnight)) pool.push_back(i);
    }
    if (pool.empty()) for (size_t i = 0; i < clips_.size(); ++i) if (clips_[i].kind != kHour) pool.push_back(i);   // this folder has no clips of that mood: play what there is (not the specials)
    if (pool.empty()) for (size_t i = 0; i < clips_.size(); ++i) pool.push_back(i);
    static thread_local std::mt19937 rng(std::random_device{}());
    size_t i = pool[rng() % pool.size()]; if (pool.size() > 1 && i == last) i = pool[(std::find(pool.begin(), pool.end(), i) - pool.begin() + 1) % pool.size()];
    return i;
}

void VizPlayer::start() { if (run_.exchange(true) || clips_.empty()) { if (clips_.empty()) run_ = false; return; } th_ = std::thread([this] { run(); }); }
void VizPlayer::stop() { run_ = false; if (th_.joinable()) th_.join(); }

void VizPlayer::run() {
    using clk = std::chrono::steady_clock;
    size_t last = clips_.size(); int played_hour = hour_();            // starting mid-hour: that hour's special has been missed, it is not owed
    clk::time_point due = clk::now();
    while (run_) {
        size_t i = clips_.size(); const int h = hour_(); bool special = false;
        if (h != played_hour) { played_hour = h; i = pickHour(h); special = i < clips_.size(); }     // the hour changed: its special plays now (the clip before it has just ended)
        if (!special) i = pick(last);
        last = i; special_hour_ = special ? clips_[i].hour : -1;
        // pixel-aspect-ratio=1/1 is what makes add-borders work: without it the scaler just picks a PAR that fills the pane and the clip is stretched (no black bars).
        const std::string desc = "filesrc location=\"" + clips_[i].path + "\" ! qtdemux ! h264parse ! avdec_h264 ! videoconvertscale add-borders=true ! video/x-raw,format=I420,width=" +
            std::to_string(w_) + ",height=" + std::to_string(h_) + ",pixel-aspect-ratio=1/1 ! appsink name=sink sync=false max-buffers=4";
        GError* err = nullptr; GstElement* pipe = gst_parse_launch(desc.c_str(), &err);
        if (!pipe) { std::cout << "[Viz] cannot open " << clips_[i].path << ": " << (err ? err->message : "?") << std::endl; if (err) g_error_free(err); std::this_thread::sleep_for(std::chrono::milliseconds(500)); continue; }
        if (err) g_error_free(err);
        GstElement* sink = gst_bin_get_by_name(GST_BIN(pipe), "sink");
        gst_element_set_state(pipe, GST_STATE_PLAYING);
        GstClockTime prev_pts = GST_CLOCK_TIME_NONE; double dur_s = 1.0 / 15;      // the clip's own frame spacing (Uniqlock: 12 or 15 fps)
        while (run_) {
            GstSample* s = gst_app_sink_try_pull_sample(GST_APP_SINK(sink), 100 * GST_MSECOND);
            if (!s) { if (gst_app_sink_is_eos(GST_APP_SINK(sink))) break; if (GST_STATE(pipe) == GST_STATE_NULL) break; continue; }   // timeout: keep waiting while the decoder warms up
            GstBuffer* b = gst_sample_get_buffer(s); GstVideoInfo vi; GstVideoFrame vf; GstCaps* caps = gst_sample_get_caps(s);
            if (GST_BUFFER_PTS_IS_VALID(b)) { if (prev_pts != GST_CLOCK_TIME_NONE && GST_BUFFER_PTS(b) > prev_pts) dur_s = (GST_BUFFER_PTS(b) - prev_pts) / 1e9; prev_pts = GST_BUFFER_PTS(b); }
            // Rows are padded (I420 strides round up to 4 bytes: a 1042 px window has a 1044 byte luma row), so copy plane by plane into a tight w*h picture.
            if (caps && gst_video_info_from_caps(&vi, caps) && vi.width == w_ && vi.height == h_ && gst_video_frame_map(&vf, &vi, b, GST_MAP_READ)) {
                tight_.resize((size_t)w_ * h_ * 3 / 2); size_t off = 0;
                for (int p = 0; p < 3; ++p) {
                    const int pw = GST_VIDEO_FRAME_COMP_WIDTH(&vf, p), ph = GST_VIDEO_FRAME_COMP_HEIGHT(&vf, p), st = GST_VIDEO_FRAME_PLANE_STRIDE(&vf, p);
                    const uint8_t* src = (const uint8_t*)GST_VIDEO_FRAME_PLANE_DATA(&vf, p);
                    for (int r = 0; r < ph; ++r) std::memcpy(tight_.data() + off + (size_t)r * pw, src + (size_t)r * st, pw);
                    off += (size_t)pw * ph;
                }
                gst_video_frame_unmap(&vf);
                std::this_thread::sleep_until(due);
                if (run_) { cb_(tight_.data()); ++shown_; }
                const auto now = clk::now(); due += std::chrono::duration_cast<clk::duration>(std::chrono::duration<double>(dur_s / (special ? 1.0f : (float)rate_)));
                if (now - due > std::chrono::milliseconds(200)) due = now;     // fell behind (decoder stall, load): do not rush to catch up
            }
            gst_sample_unref(s);
        }
        gst_element_set_state(pipe, GST_STATE_NULL); gst_object_unref(sink); gst_object_unref(pipe);
    }
}

}  // namespace viz
